// DeskFrames - scripted tests for the updater (links the real app sources, replaces main.cpp).
//
// Usage: update_test.exe <empty work folder> [local|online|ui|all]
//   local (default)  version, JSON and release-notes parsing, and the whole check -> download -> verify
//                    flow against a small HTTP server on 127.0.0.1: redirects, 404 / 403 / 500 answers,
//                    a wrong checksum, wrong sizes, a cut-off transfer, a file that is not a DeskFrames
//                    setup, a setup that is not newer, cancelling. Only <work folder> is written to and no
//                    setup is ever started.
//   online           also asks the real GitHub API (this project, and a public project with releases).
//   ui               starts DeskFrames (isolated config in <work folder>, no frames) and saves pictures of
//                    Settings -> About while an update is offered, downloading, cancelled and failing.
//   all              local + online + ui
#include <winsock2.h>
#include <ws2tcpip.h>
#include "updater.h"
#include "app.h"
#include "config.h"
#include "settings_window.h"
#include <bcrypt.h>
#include <wincodec.h>
#include <cstdio>
#include <cstdarg>
#include <fstream>
#include <map>
#include <thread>

static int g_pass = 0, g_fail = 0;

static void Check(bool ok, const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (ok) ++g_pass; else ++g_fail;
    wprintf(L"  %s %s\n", ok ? L"ok  " : L"FAIL", buf);
    fflush(stdout);
}

static void Pump(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= end) break;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, (DWORD)std::min<ULONGLONG>(15, end - now), QS_ALLINPUT);
    }
}

static bool PumpUntil(const std::function<bool()>& cond, DWORD timeoutMs) {
    const ULONGLONG end = GetTickCount64() + timeoutMs;
    while (GetTickCount64() < end) {
        if (cond()) return true;
        Pump(20);
    }
    return cond();
}

static std::wstring W(const std::string& s) { return std::wstring(s.begin(), s.end()); }   // ASCII only

static bool Contains(const std::wstring& s, const wchar_t* part) { return s.find(part) != std::wstring::npos; }

static std::string ReadAll(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static std::string Sha256Hex(const std::string& data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    UCHAR digest[32] = {};
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0);
    BCryptHashData(hash, (PUCHAR)data.data(), (ULONG)data.size(), 0);
    BCryptFinishHash(hash, digest, sizeof(digest), 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    std::string hex;
    char b[3];
    for (UCHAR c : digest) { sprintf_s(b, "%02x", c); hex += b; }
    return hex;
}

static std::vector<std::wstring> FilesIn(const std::wstring& dir) {
    std::vector<std::wstring> v;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) v.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return v;
}

static void ClearDir(const std::wstring& dir) {
    for (const auto& f : FilesIn(dir)) DeleteFileW((dir + L"\\" + f).c_str());
}

// ---- private access ---------------------------------------------------------------------------
class UpdaterTest {
public:
    static void Reset() {   // "Starting" is final in the app (it exits); tests go on
        update::Updater& u = update::Updater::Get();
        u.m_state = update::State::Idle;
        u.m_error.clear();
        u.m_file.clear();
        u.m_latest = update::Release{};
    }
};

// ---- a tiny HTTP/1.1 server on 127.0.0.1 ---------------------------------------------------------
struct Route {
    int status = 200;
    std::string body;
    std::string extraHeaders;        // "Name: value\r\n" lines
    std::string location;            // set: 302 redirect there
    size_t sendOnly = SIZE_MAX;      // cut the body off after this many bytes (Content-Length stays full)
    int chunkDelayMs = 0;            // slow body: 16 KB, then this pause
};

class Server {
public:
    bool Start() {
        WSADATA w;
        if (WSAStartup(MAKEWORD(2, 2), &w)) return false;
        m_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (m_sock == INVALID_SOCKET || bind(m_sock, (sockaddr*)&a, sizeof(a)) || listen(m_sock, 16)) return false;
        int len = sizeof(a);
        getsockname(m_sock, (sockaddr*)&a, &len);
        m_port = ntohs(a.sin_port);
        m_thread = std::thread([this] { Loop(); });
        return true;
    }
    void Stop() {
        m_stop = true;
        closesocket(m_sock);
        if (m_thread.joinable()) m_thread.join();
        Sleep(300);   // connection threads notice m_stop
        WSACleanup();
    }
    void Set(const std::string& path, Route r) {
        std::lock_guard<std::mutex> g(m_lock);
        m_routes[path] = std::move(r);
    }
    std::string Url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(m_port) + path; }
    int Hits(const std::string& path) {
        std::lock_guard<std::mutex> g(m_lock);
        return m_hits[path];
    }
    std::string LastRequest(const std::string& path) {
        std::lock_guard<std::mutex> g(m_lock);
        return m_last[path];
    }
    std::atomic<int> openConnections{0};

private:
    void Loop() {
        for (;;) {
            SOCKET c = accept(m_sock, nullptr, nullptr);
            if (c == INVALID_SOCKET) {
                if (m_stop) return;
                continue;
            }
            ++openConnections;
            std::thread([this, c] { Serve(c); --openConnections; }).detach();
        }
    }
    static bool SendAll(SOCKET c, const char* p, size_t n) {
        while (n) {
            const int s = send(c, p, (int)std::min<size_t>(n, 1 << 20), 0);
            if (s <= 0) return false;
            p += s;
            n -= (size_t)s;
        }
        return true;
    }
    void Serve(SOCKET c) {
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos && req.size() < 32768) {
            const int n = recv(c, buf, sizeof(buf), 0);
            if (n <= 0) break;
            req.append(buf, (size_t)n);
        }
        std::string path;
        const size_t a = req.find(' '), b = a == std::string::npos ? a : req.find(' ', a + 1);
        if (a != std::string::npos && b != std::string::npos) path = req.substr(a + 1, b - a - 1);
        Route r;
        bool found = false;
        {
            std::lock_guard<std::mutex> g(m_lock);
            auto it = m_routes.find(path);
            if (it != m_routes.end()) { r = it->second; found = true; }
            ++m_hits[path];
            m_last[path] = req;
        }
        if (!found) {
            r.status = 404;
            r.body = "{\"message\":\"Not Found\"}";
        }
        std::string head;
        if (!r.location.empty())
            head = "HTTP/1.1 302 Found\r\nLocation: " + r.location + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        else
            head = "HTTP/1.1 " + std::to_string(r.status) + " Test\r\nContent-Type: application/octet-stream\r\nContent-Length: " +
                   std::to_string(r.body.size()) + "\r\n" + r.extraHeaders + "Connection: close\r\n\r\n";
        bool ok = SendAll(c, head.data(), head.size());
        if (ok && r.location.empty()) {
            const size_t total = std::min(r.body.size(), r.sendOnly);
            size_t off = 0;
            while (ok && off < total && !m_stop) {
                const size_t n = std::min<size_t>(r.chunkDelayMs ? 16384 : 65536, total - off);
                ok = SendAll(c, r.body.data() + off, n);
                off += n;
                if (r.chunkDelayMs) Sleep((DWORD)r.chunkDelayMs);
            }
        }
        shutdown(c, SD_SEND);
        closesocket(c);
    }

    SOCKET m_sock = INVALID_SOCKET;
    int m_port = 0;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::mutex m_lock;
    std::map<std::string, Route> m_routes;
    std::map<std::string, int> m_hits;
    std::map<std::string, std::string> m_last;
};

// ---- release JSON like GitHub's --------------------------------------------------------------------
struct AssetSpec {
    std::string name, url, digest;   // digest: "sha256:<hex>" or empty (field left out)
    uint64_t size = 0;
};

static std::string ReleaseJson(const std::string& tag, const std::vector<AssetSpec>& assets,
                               const std::string& body = "## What's new\\r\\n- Faster \\\"tabs\\\" \\u2014 caf\\u00e9 \\ud83d\\ude80\\r\\n") {
    std::string j = "{\n  \"url\": \"https://api.github.com/repos/o/r/releases/1\", \"html_url\": \"https://github.com/o/r/releases/tag/" +
                    tag + "\",\n  \"id\": 123456789, \"author\": {\"login\": \"someone\", \"id\": 1, \"site_admin\": false, \"x\": [1, 2.5e3, -0.5, null, true]},\n"
                    "  \"node_id\": \"RE_kw\", \"tag_name\": \"" + tag + "\", \"target_commitish\": \"main\", \"name\": \"DeskFrames " + tag +
                    "\",\n  \"draft\": false, \"prerelease\": false, \"created_at\": \"2026-12-01T09:00:00Z\", \"published_at\": \"2026-12-01T10:00:00Z\",\n"
                    "  \"assets\": [";
    for (size_t i = 0; i < assets.size(); ++i) {
        const AssetSpec& a = assets[i];
        j += std::string(i ? "," : "") + "\n    {\"url\": \"https://api.github.com/repos/o/r/releases/assets/" + std::to_string(i + 1) +
             "\", \"id\": " + std::to_string(i + 1) + ", \"name\": \"" + a.name + "\", \"label\": null, \"uploader\": {\"login\": \"someone\"}, "
             "\"content_type\": \"application/x-msdownload\", \"state\": \"uploaded\", \"size\": " + std::to_string(a.size) +
             (a.digest.empty() ? std::string() : ", \"digest\": \"" + a.digest + "\"") +
             ", \"download_count\": 0, \"browser_download_url\": \"" + a.url + "\"}";
    }
    j += "\n  ],\n  \"tarball_url\": \"https://api.github.com/repos/o/r/tarball/" + tag + "\", \"body\": \"" + body + "\"\n}\n";
    return j;
}

// ---- tests ---------------------------------------------------------------------------------------------
static void TestVersions() {
    wprintf(L"\n== versions ==\n");
    using update::ParseVersion;
    auto txt = [](const wchar_t* s) { const auto v = ParseVersion(s); return v.valid ? update::VersionText(v) : std::wstring(L"(invalid)"); };
    Check(txt(L"v1.3.0") == L"1.3.0", L"\"v1.3.0\" -> %s", txt(L"v1.3.0").c_str());
    Check(txt(L"1.3") == L"1.3.0", L"\"1.3\" -> %s", txt(L"1.3").c_str());
    Check(txt(L"V2.0.1.7") == L"2.0.1.7", L"\"V2.0.1.7\" -> %s", txt(L"V2.0.1.7").c_str());
    Check(txt(L"v1.4.0-beta.2") == L"1.4.0", L"\"v1.4.0-beta.2\" -> %s", txt(L"v1.4.0-beta.2").c_str());
    Check(!ParseVersion(L"nightly").valid && !ParseVersion(L"").valid && !ParseVersion(L"release-2026").valid &&
              !ParseVersion(L"v1.x").valid && !ParseVersion(L"1.2.3abc").valid && !ParseVersion(L"v12345678901").valid,
          L"non-versions are rejected (nightly, empty, release-2026, v1.x, 1.2.3abc, too long)");
    Check(update::CompareVersions(ParseVersion(L"1.10.0"), ParseVersion(L"1.9.9")) > 0 &&
              update::CompareVersions(ParseVersion(L"1.3"), ParseVersion(L"1.3.0")) == 0 &&
              update::CompareVersions(ParseVersion(L"1.3.0"), ParseVersion(L"1.3.0.1")) < 0,
          L"compare: 1.10.0 > 1.9.9, 1.3 == 1.3.0, 1.3.0 < 1.3.0.1");
    Check(update::VersionText(update::CurrentVersion()) == DF_VERSION_STR, L"current version is %s", DF_VERSION_STR);
}

static void TestParsing() {
    wprintf(L"\n== release JSON ==\n");
    const std::string digest = "sha256:" + std::string(64, 'A');
    update::Release r;
    std::wstring err;
    const std::string json = ReleaseJson("v1.4.0", {{"DeskFrames-1.4.0-portable.zip", "https://x/zip", "", 10},
                                                     {"DeskFramesSetup-arm64.exe", "https://x/arm", "", 20},
                                                     {"DeskFramesSetup.exe", "https://x/setup", digest, 1281024},
                                                     {"checksums.txt", "https://x/sums", "", 30}});
    const bool ok = update::ParseRelease(json, r, err);
    Check(ok, L"a GitHub-style release parses (%s)", err.c_str());
    Check(r.tag == L"v1.4.0" && update::VersionText(r.version) == L"1.4.0" && r.name == L"DeskFrames v1.4.0", L"tag, version and name");
    Check(r.assetName == L"DeskFramesSetup.exe" && r.assetUrl == L"https://x/setup" && r.assetSize == 1281024,
          L"the plain DeskFramesSetup.exe is chosen among 4 assets (%s, %llu bytes)", r.assetName.c_str(), r.assetSize);
    Check(r.sha256 == std::wstring(64, L'a'), L"digest \"sha256:AAA..\" -> lowercase hex");
    Check(r.notes == L"## What's new\r\n- Faster \"tabs\" — café \U0001F680\r\n", L"escapes in the notes: \\\" \\r\\n \\u2014 \\u00e9 and a surrogate pair");
    Check(r.pageUrl == L"https://github.com/o/r/releases/tag/v1.4.0" && r.published == L"2026-12-01T10:00:00Z", L"page URL and date");
    Check(!update::ShortDate(r.published).empty(), L"release date shown as %s", update::ShortDate(r.published).c_str());

    update::Release r2;
    Check(update::ParseRelease(ReleaseJson("v1.4.0", {{"DeskFramesSetup-arm64.exe", "https://x/arm", "sha256:12", 20}}), r2, err) &&
              r2.assetName == L"DeskFramesSetup-arm64.exe" && r2.sha256.empty(),
          L"another DeskFramesSetup*.exe is used when the plain one is missing; a malformed digest is ignored");
    update::Release r3;
    Check(update::ParseRelease(ReleaseJson("v1.4.0", {{"Other.exe", "https://x/o", "", 1}, {"DeskFramesSetup.zip", "https://x/z", "", 1}}), r3, err) &&
              r3.assetUrl.empty(),
          L"no setup attached -> no asset (Other.exe and DeskFramesSetup.zip are not setups)");

    struct Bad { const char* what; std::string json; };
    std::vector<Bad> bad = {
        {"empty", ""},
        {"array root", "[]"},
        {"cut off", json.substr(0, json.size() / 2)},
        {"trailing garbage", json + "x"},
        {"trailing comma", "{\"tag_name\": \"v1.0\",}"},
        {"bad escape", "{\"tag_name\": \"v1\\q\"}"},
        {"control char in string", std::string("{\"tag_name\": \"v1\n\"}")},
        {"lone backslash at end", "{\"tag_name\": \"v1\\"},
        {"nested 100 deep", std::string(100, '[') + std::string(100, ']')},
        {"nested 200000 deep", std::string(200000, '[')},
        {"number without digits", "{\"tag_name\": \"v1\", \"x\": -}"},
        {"bad literal", "{\"tag_name\": \"v1\", \"x\": tru}"},
        {"tag not a version", "{\"tag_name\": \"nightly\"}"},
        {"no tag", "{\"name\": \"x\"}"},
    };
    int rejected = 0;
    for (const auto& b : bad) {
        update::Release x;
        std::wstring e;
        if (!update::ParseRelease(b.json, x, e) && !e.empty()) ++rejected;
        else wprintf(L"       accepted: %S\n", b.what);
    }
    Check(rejected == (int)bad.size(), L"%d of %d malformed answers rejected with a message (incl. 200000 nested brackets)", rejected, (int)bad.size());
    update::Release ok2;
    Check(update::ParseRelease("  {\"tag_name\": \"v2.0\", \"assets\": [], \"body\": null}  ", ok2, err) && update::VersionText(ok2.version) == L"2.0.0",
          L"minimal answer with null body and spaces around it");
}

static void TestNotes() {
    wprintf(L"\n== release notes ==\n");
    const std::wstring md =
        L"<!-- generated -->\r\n## What's Changed\r\n* **Update** from Settings by @someone in https://github.com/o/r/pull/1\r\n"
        L"- Uninstaller asks about `settings`\r\n  - nested item\r\n\r\n---\r\n![shot](https://x/y.png)\r\nSee [the docs](https://x/docs).\r\n";
    const std::wstring p = update::PlainNotes(md);
    const std::wstring want = L"What's Changed\n•  Update from Settings by @someone in https://github.com/o/r/pull/1\n•  Uninstaller asks about settings\n"
                              L"      ◦  nested item\nshot\nSee the docs.";
    Check(p == want, L"markdown -> plain text (headings, bullets, bold, code, links, images, rules, comments)");
    if (p != want) wprintf(L"       got: [%s]\n", p.c_str());
    const std::wstring longNotes = update::PlainNotes(std::wstring(3000, L'x') + L" tail");
    Check(longNotes.size() <= 905 && longNotes.size() > 800 && longNotes.substr(longNotes.size() - 2) == L" …", L"long notes are cut to ~900 characters (%zu)",
          longNotes.size());
}

static update::State g_lastChange;
static int g_checkDone = 0, g_progress = 0, g_setupStarted = 0;

static LRESULT CALLBACK NotifyProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DF_UPDATE) {
        update::Updater::Get().OnMessage(w, l);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static update::State RunCheck() {
    update::Updater& u = update::Updater::Get();
    UpdaterTest::Reset();
    u.Check(true);
    PumpUntil([&] { return !u.Busy(); }, 40000);
    return u.GetState();
}

static update::State RunDownload() {
    update::Updater& u = update::Updater::Get();
    u.DownloadAndInstall();
    PumpUntil([&] { return u.GetState() != update::State::Downloading; }, 40000);
    return u.GetState();
}

static void TestLocalFlow(const std::wstring& work, const std::wstring& setupExe, const std::wstring& appExe) {
    wprintf(L"\n== check and download against a local server ==\n");
    using update::State;
    update::Updater& u = update::Updater::Get();
    Server srv;
    if (!srv.Start()) { Check(false, L"local HTTP server started"); return; }
    const std::wstring dl = work + L"\\downloads";
    update::Updater::TestOptions opt;
    opt.apiUrl = W(srv.Url("/repos/o/r/releases/latest"));
    opt.currentVersion = L"1.2.0";
    opt.downloadDir = dl;
    opt.dontStartSetup = true;
    update::Updater::SetTestOptions(opt);

    const std::string setup = ReadAll(setupExe), app = ReadAll(appExe);
    if (setup.size() < 100000 || app.size() < 100000) { Check(false, L"built setup and app found next to the test"); srv.Stop(); return; }
    const std::string setupDigest = "sha256:" + Sha256Hex(setup);

    // 1. No release published yet (GitHub answers 404)
    Check(RunCheck() == State::NoRelease, L"404 from GitHub -> \"No release has been published yet\" (NoRelease)");
    Check(g_checkDone >= 1, L"the app is told that a check finished");
    const std::string apiReq = srv.LastRequest("/repos/o/r/releases/latest");
    Check(apiReq.find("User-Agent: DeskFrames/" DF_VERSION_STR_A) != std::string::npos &&
              apiReq.find("Accept: application/vnd.github+json") != std::string::npos,
          L"request sends the DeskFrames user agent and GitHub's JSON media type (and nothing personal)");

    // 2. Rate limit, server error, broken answers
    Route rate;
    rate.status = 403;
    rate.body = "{\"message\":\"API rate limit exceeded\"}";
    rate.extraHeaders = "X-RateLimit-Remaining: 0\r\n";
    srv.Set("/repos/o/r/releases/latest", rate);
    // (state first: arguments of Check() are evaluated in no particular order)
    State st = RunCheck();
    Check(st == State::Failed && Contains(u.Error(), L"limiting"), L"403 rate limit -> \"%s\"", u.Error().c_str());
    Route err500;
    err500.status = 500;
    srv.Set("/repos/o/r/releases/latest", err500);
    st = RunCheck();
    Check(st == State::Failed && Contains(u.Error(), L"HTTP 500"), L"500 -> \"%s\"", u.Error().c_str());
    Route garbage;
    garbage.body = "<html>proxy login</html>";
    srv.Set("/repos/o/r/releases/latest", garbage);
    st = RunCheck();
    Check(st == State::Failed && Contains(u.Error(), L"could not be read"), L"not JSON -> \"%s\"", u.Error().c_str());

    // 3. Versions
    auto api = [&](const std::string& json) { Route r; r.body = json; srv.Set("/repos/o/r/releases/latest", r); };
    const std::string setupUrl = srv.Url("/o/r/releases/download/v1.4.0/DeskFramesSetup.exe");
    api(ReleaseJson("v1.2.0", {{"DeskFramesSetup.exe", setupUrl, setupDigest, setup.size()}}));
    Check(RunCheck() == State::UpToDate, L"same version on GitHub -> up to date");
    api(ReleaseJson("v1.1.9", {{"DeskFramesSetup.exe", setupUrl, setupDigest, setup.size()}}));
    Check(RunCheck() == State::UpToDate, L"older version on GitHub -> up to date");
    api(ReleaseJson("v1.4.0", {{"DeskFrames.zip", setupUrl, "", 5}}));
    Check(RunCheck() == State::Available && !u.CanInstall(), L"newer release without a setup -> available, but only the release page is offered");

    // 4. Download through a redirect (as GitHub does), verified and kept
    Route redirect;
    redirect.location = srv.Url("/cdn/abc123");
    srv.Set("/o/r/releases/download/v1.4.0/DeskFramesSetup.exe", redirect);
    Route file;
    file.body = setup;
    srv.Set("/cdn/abc123", file);
    api(ReleaseJson("v1.4.0", {{"DeskFramesSetup.exe", setupUrl, setupDigest, setup.size()}}));
    st = RunCheck();
    Check(st == State::Available && u.CanInstall() && update::VersionText(u.Latest().version) == L"1.4.0", L"newer release with a setup -> \"Update now\"");
    g_progress = 0;
    const State s4 = RunDownload();
    Check(s4 == State::Starting && u.Error().empty(), L"download -> verified -> setup would start now (%s)", u.Error().c_str());
    Check(srv.Hits("/cdn/abc123") == 1, L"the redirect was followed");
    Check(srv.LastRequest("/cdn/abc123").find("Accept: application/octet-stream") != std::string::npos, L"download asks for application/octet-stream");
    const std::wstring got = u.DownloadedFile();
    Check(got == dl + L"\\DeskFramesSetup-1.4.0.exe" && Sha256Hex(ReadAll(got)) == Sha256Hex(setup), L"saved as %s, identical to the served file",
          got.c_str());
    Check(FilesIn(dl).size() == 1, L"no partial files left (%zu files)", FilesIn(dl).size());
    Check(g_progress >= 1, L"progress was reported (%d times)", g_progress);

    // 5. Everything that must be refused - and leave nothing behind
    struct Case { const wchar_t* what; Route route; AssetSpec asset; std::string current; const wchar_t* expect; };
    Route cut;
    cut.body = setup;
    cut.sendOnly = setup.size() / 2;
    Route foreign;
    foreign.body = app;
    std::vector<Case> cases = {
        {L"wrong checksum", file, {"DeskFramesSetup.exe", setupUrl, "sha256:" + std::string(64, '0'), setup.size()}, "1.2.0", L"checksum"},
        {L"size on GitHub differs", file, {"DeskFramesSetup.exe", setupUrl, setupDigest, setup.size() + 10}, "1.2.0", L"incomplete"},
        {L"bigger than announced", file, {"DeskFramesSetup.exe", setupUrl, "", setup.size() - 10}, "1.2.0", L"larger than expected"},
        {L"transfer cut off", cut, {"DeskFramesSetup.exe", setupUrl, "", setup.size()}, "1.2.0", L""},
        {L"not a DeskFrames setup (the app itself)", foreign, {"DeskFramesSetup.exe", setupUrl, "sha256:" + Sha256Hex(app), app.size()}, "1.2.0",
         L"not a DeskFrames setup"},
        {L"setup not newer than this version", file, {"DeskFramesSetup.exe", setupUrl, setupDigest, setup.size()}, DF_VERSION_STR_A, L"not newer"},
    };
    for (auto& c : cases) {
        ClearDir(dl);
        srv.Set("/cdn/abc123", c.route);
        api(ReleaseJson("v99.0.0", {c.asset}));   // (always newer than this build: the setup decides)
        opt.currentVersion = W(c.current);
        update::Updater::SetTestOptions(opt);
        RunCheck();
        const State result = RunDownload();
        const bool refused = result == State::Available && !u.Error().empty() && (!*c.expect || Contains(u.Error(), c.expect));
        Check(refused && FilesIn(dl).empty(), L"%s -> refused: \"%s\" (%zu files left)", c.what, u.Error().c_str(), FilesIn(dl).size());
    }
    opt.currentVersion = L"1.2.0";
    update::Updater::SetTestOptions(opt);

    // 6. No digest from GitHub (older answers): size and version resource still checked
    ClearDir(dl);
    srv.Set("/cdn/abc123", file);
    api(ReleaseJson("v1.4.0", {{"DeskFramesSetup.exe", setupUrl, "", setup.size()}}));
    RunCheck();
    st = RunDownload();
    Check(st == State::Starting, L"without a digest the verified setup is accepted (%s)", u.Error().c_str());

    // 7. Cancel a slow download
    ClearDir(dl);
    Route slow;
    slow.body = std::string(4 << 20, 'x');
    slow.chunkDelayMs = 150;
    srv.Set("/cdn/abc123", slow);
    api(ReleaseJson("v1.4.0", {{"DeskFramesSetup.exe", setupUrl, "", slow.body.size()}}));
    RunCheck();
    g_progress = 0;
    u.DownloadAndInstall();
    PumpUntil([&] { return g_progress >= 2; }, 20000);
    const uint64_t before = u.Received();
    const ULONGLONG t0 = GetTickCount64();
    u.Cancel();
    Check(u.GetState() == State::Available && u.Error().empty() && before > 0 && before < slow.body.size(),
          L"cancel after %llu bytes -> back to \"Update now\" at once", before);
    const bool cleaned = PumpUntil([&] { return FilesIn(dl).empty() && srv.openConnections == 0; }, 5000);
    Check(cleaned, L"partial file removed and connection closed %llu ms after cancel", GetTickCount64() - t0);
    srv.Set("/cdn/abc123", file);
    api(ReleaseJson("v1.4.0", {{"DeskFramesSetup.exe", setupUrl, setupDigest, setup.size()}}));
    RunCheck();
    Check(RunDownload() == State::Starting, L"a new download after cancelling works");

    // 8. Nobody listening
    opt.apiUrl = L"http://127.0.0.1:1/repos/o/r/releases/latest";
    update::Updater::SetTestOptions(opt);
    st = RunCheck();
    Check(st == State::Failed && Contains(u.Error(), L"Could not connect"), L"no server -> \"%s\"", u.Error().c_str());
    srv.Stop();
    ClearDir(dl);
    RemoveDirectoryW(dl.c_str());
}

static void TestOnline(const std::wstring& work) {
    wprintf(L"\n== real GitHub API ==\n");
    using update::State;
    update::Updater& u = update::Updater::Get();
    update::Updater::TestOptions opt;   // default endpoint: this project's releases
    opt.dontStartSetup = true;
    update::Updater::SetTestOptions(opt);
    const State s = RunCheck();
    Check(s == State::NoRelease || s == State::UpToDate || s == State::Available,
          L"this project: %s%s", s == State::NoRelease ? L"no release published yet" : s == State::UpToDate ? L"up to date" : s == State::Available ? L"update available " : L"failed: ",
          s == State::Failed ? u.Error().c_str() : (s == State::Available ? u.Latest().tag.c_str() : L""));
    if (s != State::NoRelease && s != State::Failed) {
        // The published release, exactly as an older installed copy would get it: real redirect to GitHub's
        // file host, the release-URL check, GitHub's checksum and the version resource (the setup is not started).
        const std::wstring dl = work + L"\\online-download";
        opt.currentVersion = L"1.0.0";
        opt.downloadDir = dl;
        update::Updater::SetTestOptions(opt);
        const State s2 = RunCheck();
        Check(s2 == State::Available && u.CanInstall() && !u.Latest().sha256.empty(), L"latest release %s has %s attached (%llu bytes, sha256 %.12s…)",
              u.Latest().tag.c_str(), u.Latest().assetName.c_str(), u.Latest().assetSize, u.Latest().sha256.c_str());
        const State s3 = s2 == State::Available ? RunDownload() : s2;
        Check(s3 == State::Starting && u.Error().empty(), L"downloaded and verified like \"Update now\" does: %s%s", u.DownloadedFile().c_str(),
              u.Error().c_str());
        ClearDir(dl);
        RemoveDirectoryW(dl.c_str());
        opt.currentVersion.clear();
        opt.downloadDir.clear();
    }
    opt.apiUrl = L"https://api.github.com/repos/cli/cli/releases/latest";   // a big real answer over HTTPS
    update::Updater::SetTestOptions(opt);
    const State s2 = RunCheck();
    Check(s2 == State::Available && !u.CanInstall() && u.Latest().version.part[0] >= 2,
          L"cli/cli over HTTPS: version %s parsed from a real answer, no DeskFrames setup in it (%s)", u.Latest().tag.c_str(), u.Error().c_str());
}

// ---- Settings -> About with a real window ------------------------------------------------------------
static bool SavePng(HWND hwnd, const std::wstring& file) {
    RECT r{};
    GetWindowRect(hwnd, &r);
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bmp);
    PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT);
    SelectObject(dc, old);
    if (bits)   // PrintWindow leaves alpha undefined: make every pixel opaque
        for (int i = 0; i < w * h; ++i) static_cast<BYTE*>(bits)[i * 4 + 3] = 255;
    bool ok = false;
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IWICStream> stream;
    if (bits && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h))) {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;   // (PNG keeps this format as it is)
        ok = SUCCEEDED(frame->SetPixelFormat(&fmt)) && IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA) &&
             SUCCEEDED(frame->WritePixels(h, w * 4, w * h * 4, (BYTE*)bits)) &&
             SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    }
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

static void TestSettingsUi(const std::wstring& work, const std::wstring& setupExe) {
    wprintf(L"\n== Settings -> About (pictures in the work folder) ==\n");
    using update::State;
    const std::wstring cfg = work + L"\\config.ini";
    const std::string inert = "[General]\r\nDrawToCreate=0\r\nPushIcons=0\r\nWelcomed=1\r\nCheckForUpdates=1\r\nLastVersion=" DF_VERSION_STR_A
                              "\r\nCleanupSuggestions=0\r\nNotesHotkey=\r\n";
    std::ofstream(cfg, std::ios::binary) << inert;
    Config::SetFilePathOverride(cfg);
    SetInstanceSuffix(L".UPDTEST");
    if (FAILED(OleInitialize(nullptr))) { Check(false, L"OLE"); return; }
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    App& app = App::Get();
    if (!app.Init(GetModuleHandleW(nullptr))) { Check(false, L"DeskFrames started"); OleUninitialize(); return; }

    Server srv;
    srv.Start();
    update::Updater::TestOptions opt;
    opt.apiUrl = W(srv.Url("/repos/o/r/releases/latest"));
    opt.currentVersion = L"1.2.0";
    opt.downloadDir = work + L"\\ui-downloads";
    opt.dontStartSetup = true;
    update::Updater::SetTestOptions(opt);
    const std::string setup = ReadAll(setupExe);
    Route slow;
    slow.body = setup;
    slow.chunkDelayMs = 120;
    srv.Set("/dl/DeskFramesSetup.exe", slow);
    const std::string notes =
        "## What's new in 1.4.0\\r\\n- **Update** DeskFrames from Settings \\u2192 About\\r\\n- The uninstaller can also delete your settings\\r\\n"
        "- Fixes for [tabs](https://github.com/o/r/issues/1)\\r\\n";
    Route rel;
    rel.body = ReleaseJson("v1.4.0", {{"DeskFramesSetup.exe", srv.Url("/dl/DeskFramesSetup.exe"), "", setup.size()}}, notes);
    srv.Set("/repos/o/r/releases/latest", rel);

    update::Updater& u = update::Updater::Get();
    u.Check(true);
    PumpUntil([&] { return !u.Busy(); }, 20000);
    Check(u.GetState() == State::Available && u.CanInstall(), L"update offered through the app's own message handling");
    SettingsWindow::Show(0, SettingsWindow::PageAbout);
    Pump(800);
    HWND win = FindWindowW(L"DeskFrames.Settings", nullptr);
    Check(win != nullptr, L"settings window open on About");
    auto shot = [&](const wchar_t* name) {
        Pump(400);
        const bool ok = win && SavePng(win, work + L"\\" + name + L".png");
        Check(ok, L"picture %s.png", name);
    };
    shot(L"about_available");
    u.DownloadAndInstall();
    PumpUntil([&] { return u.Received() > 200000; }, 20000);
    shot(L"about_downloading");
    u.Cancel();
    shot(L"about_cancelled");
    Route err;
    err.status = 500;
    srv.Set("/repos/o/r/releases/latest", err);
    UpdaterTest::Reset();
    u.Check(true);
    PumpUntil([&] { return !u.Busy(); }, 20000);
    shot(L"about_failed");
    SettingsWindow::Close();
    app.Shutdown();
    srv.Stop();
    OleUninitialize();
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        wprintf(L"usage: update_test <empty work folder> [local|online|ui|all]\n");
        return 2;
    }
    const std::wstring work = argv[1];
    const std::wstring phase = argc > 2 ? argv[2] : L"local";
    SHCreateDirectoryExW(nullptr, work.c_str(), nullptr);
    std::wstring self(MAX_PATH, L'\0');
    self.resize(GetModuleFileNameW(nullptr, self.data(), (DWORD)self.size()));
    const std::wstring buildDir = self.substr(0, self.find_last_of(L'\\')) + L"\\..";   // build\test\.. = build
    const std::wstring setupExe = buildDir + L"\\" DF_SETUP_EXE, appExe = buildDir + L"\\bin\\" DF_APP_EXE;

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = NotifyProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DeskFrames.UpdateTest";
    RegisterClassExW(&wc);
    HWND notify = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    update::Updater::Get().Init(notify, [](update::Change c) {
        if (c == update::Change::CheckDone) ++g_checkDone;
        if (c == update::Change::Progress) ++g_progress;
        if (c == update::Change::SetupStarted) ++g_setupStarted;
    });

    TestVersions();
    TestParsing();
    TestNotes();
    if (phase == L"local" || phase == L"all") TestLocalFlow(work, setupExe, appExe);
    if (phase == L"online" || phase == L"all") TestOnline(work);
    Check(g_setupStarted == 0, L"no setup was started during the tests");
    update::Updater::Get().Shutdown();
    DestroyWindow(notify);
    if (phase == L"ui" || phase == L"all") TestSettingsUi(work, setupExe);   // (re-initializes the updater for the app)
    wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
