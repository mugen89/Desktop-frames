#include "updater.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <process.h>
#include <cstdarg>

namespace update {
namespace {

Updater::TestOptions g_test;

enum TaskKind : int { KindCheck = 0, KindDownload };
enum EventKind : int { EvCheck = 0, EvProgress, EvDownload };

constexpr size_t kMaxApiAnswer = 4u << 20;          // a release answer is a few KB
constexpr uint64_t kMaxDownload = 256ull << 20;     // sanity limit for the setup (it is ~1 MB)
constexpr wchar_t kSetupPrefix[] = L"DeskFramesSetup";
constexpr wchar_t kDownloadPrefix[] = DF_HOMEPAGE_URL L"/releases/download/";

// ---- small helpers ----------------------------------------------------------------------------
std::wstring Fmt(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    return buf;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)std::max(0, n), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::wstring SysErr(DWORD code) {
    wchar_t* buf = nullptr;
    HMODULE winhttp = (code >= 12000 && code < 13000) ? GetModuleHandleW(L"winhttp.dll") : nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS |
                        (winhttp ? FORMAT_MESSAGE_FROM_HMODULE : 0);
    const DWORD n = FormatMessageW(flags, winhttp, code, 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::wstring s = (n && buf) ? std::wstring(buf, n) : Fmt(L"Error %lu.", code);
    if (buf) LocalFree(buf);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ')) s.pop_back();
    return s;
}

bool StartsWithI(const std::wstring& s, const wchar_t* prefix) {
    const size_t n = wcslen(prefix);
    return s.size() >= n && _wcsnicmp(s.c_str(), prefix, n) == 0;
}

bool EndsWithI(const std::wstring& s, const wchar_t* suffix) {
    const size_t n = wcslen(suffix);
    return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, suffix) == 0;
}

bool IsHex(const std::wstring& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](wchar_t c) { return iswxdigit(c) != 0; });
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring UserAgent() { return L"DeskFrames/" DF_VERSION_STR L" (+" DF_HOMEPAGE_URL L")"; }

// ---- JSON (just enough for GitHub's answers; strict, depth-limited) --------------------------
struct JValue {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0;
    std::string str;                                      // UTF-8
    std::vector<JValue> items;
    std::vector<std::pair<std::string, JValue>> members;

    const JValue* Member(const char* key) const {
        if (type != Object) return nullptr;
        for (const auto& m : members)
            if (m.first == key) return &m.second;
        return nullptr;
    }
    std::wstring Text(const char* key) const {
        const JValue* v = Member(key);
        return v && v->type == String ? Utf8ToWide(v->str) : std::wstring();
    }
};

class JParser {
public:
    JParser(const char* p, size_t n) : m_p(p), m_end(p + n) {}
    bool Parse(JValue& out) {
        SkipWs();
        if (!Value(out, 0)) return false;
        SkipWs();
        return m_p == m_end;
    }

private:
    static constexpr int kMaxDepth = 64;
    const char* m_p;
    const char* m_end;

    void SkipWs() {
        while (m_p < m_end && (*m_p == ' ' || *m_p == '\t' || *m_p == '\n' || *m_p == '\r')) ++m_p;
    }
    bool Lit(const char* s) {
        const size_t n = strlen(s);
        if ((size_t)(m_end - m_p) < n || memcmp(m_p, s, n) != 0) return false;
        m_p += n;
        return true;
    }
    bool Digit() const { return m_p < m_end && *m_p >= '0' && *m_p <= '9'; }
    bool Value(JValue& v, int depth) {
        if (depth > kMaxDepth || m_p >= m_end) return false;
        switch (*m_p) {
        case '{': return Obj(v, depth);
        case '[': return Arr(v, depth);
        case '"': v.type = JValue::String; return Str(v.str);
        case 't': v.type = JValue::Bool; v.b = true; return Lit("true");
        case 'f': v.type = JValue::Bool; v.b = false; return Lit("false");
        case 'n': v.type = JValue::Null; return Lit("null");
        default: return Num(v);
        }
    }
    bool Obj(JValue& v, int depth) {
        v.type = JValue::Object;
        ++m_p;
        SkipWs();
        if (m_p < m_end && *m_p == '}') { ++m_p; return true; }
        for (;;) {
            SkipWs();
            std::string key;
            if (m_p >= m_end || *m_p != '"' || !Str(key)) return false;
            SkipWs();
            if (m_p >= m_end || *m_p != ':') return false;
            ++m_p;
            SkipWs();
            v.members.emplace_back(std::move(key), JValue{});
            if (!Value(v.members.back().second, depth + 1)) return false;
            SkipWs();
            if (m_p >= m_end) return false;
            if (*m_p == ',') { ++m_p; continue; }
            if (*m_p == '}') { ++m_p; return true; }
            return false;
        }
    }
    bool Arr(JValue& v, int depth) {
        v.type = JValue::Array;
        ++m_p;
        SkipWs();
        if (m_p < m_end && *m_p == ']') { ++m_p; return true; }
        for (;;) {
            SkipWs();
            v.items.emplace_back();
            if (!Value(v.items.back(), depth + 1)) return false;
            SkipWs();
            if (m_p >= m_end) return false;
            if (*m_p == ',') { ++m_p; continue; }
            if (*m_p == ']') { ++m_p; return true; }
            return false;
        }
    }
    static int HexVal(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    bool Hex4(unsigned& u) {
        if (m_end - m_p < 4) return false;
        u = 0;
        for (int i = 0; i < 4; ++i) {
            const int h = HexVal(m_p[i]);
            if (h < 0) return false;
            u = u * 16 + (unsigned)h;
        }
        m_p += 4;
        return true;
    }
    static void PutUtf8(std::string& s, unsigned cp) {
        if (cp < 0x80) {
            s.push_back((char)cp);
        } else if (cp < 0x800) {
            s.push_back((char)(0xC0 | (cp >> 6)));
            s.push_back((char)(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            s.push_back((char)(0xE0 | (cp >> 12)));
            s.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            s.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            s.push_back((char)(0xF0 | (cp >> 18)));
            s.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            s.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            s.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    bool Str(std::string& out) {
        ++m_p;   // opening quote
        while (m_p < m_end) {
            const unsigned char c = (unsigned char)*m_p++;
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') { out.push_back((char)c); continue; }
            if (m_p >= m_end) return false;
            switch (*m_p++) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned u = 0;
                if (!Hex4(u)) return false;
                if (u >= 0xD800 && u <= 0xDBFF) {   // high surrogate: the low half must follow
                    unsigned lo = 0;
                    if (m_end - m_p >= 6 && m_p[0] == '\\' && m_p[1] == 'u') {
                        m_p += 2;
                        if (!Hex4(lo)) return false;
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                        } else {
                            PutUtf8(out, 0xFFFD);
                            u = (lo >= 0xD800 && lo <= 0xDFFF) ? 0xFFFD : lo;
                        }
                    } else {
                        u = 0xFFFD;
                    }
                } else if (u >= 0xDC00 && u <= 0xDFFF) {
                    u = 0xFFFD;
                }
                PutUtf8(out, u);
                break;
            }
            default: return false;
            }
        }
        return false;   // unterminated
    }
    bool Num(JValue& v) {
        const char* start = m_p;
        if (m_p < m_end && *m_p == '-') ++m_p;
        if (!Digit()) return false;
        while (Digit()) ++m_p;
        if (m_p < m_end && *m_p == '.') {
            ++m_p;
            if (!Digit()) return false;
            while (Digit()) ++m_p;
        }
        if (m_p < m_end && (*m_p == 'e' || *m_p == 'E')) {
            ++m_p;
            if (m_p < m_end && (*m_p == '+' || *m_p == '-')) ++m_p;
            if (!Digit()) return false;
            while (Digit()) ++m_p;
        }
        v.type = JValue::Number;
        v.num = strtod(std::string(start, m_p).c_str(), nullptr);
        return true;
    }
};

// ---- SHA-256 (CNG) ----------------------------------------------------------------------------
class Sha256 {
public:
    ~Sha256() {
        if (m_hash) BCryptDestroyHash(m_hash);
        if (m_alg) BCryptCloseAlgorithmProvider(m_alg, 0);
    }
    bool Init() {
        return BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&m_alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
               BCRYPT_SUCCESS(BCryptCreateHash(m_alg, &m_hash, nullptr, 0, nullptr, 0, 0));
    }
    void Update(const void* p, DWORD n) {
        if (m_hash) BCryptHashData(m_hash, (PUCHAR)p, n, 0);
    }
    std::wstring FinishHex() {
        UCHAR digest[32] = {};
        if (!m_hash || !BCRYPT_SUCCESS(BCryptFinishHash(m_hash, digest, sizeof(digest), 0))) return std::wstring();
        std::wstring hex;
        for (UCHAR b : digest) hex += Fmt(L"%02x", b);
        return hex;
    }

private:
    BCRYPT_ALG_HANDLE m_alg = nullptr;
    BCRYPT_HASH_HANDLE m_hash = nullptr;
};

// ---- version resource of a downloaded file ------------------------------------------------------
bool ReadVersionInfo(const std::wstring& file, Version& ver, std::wstring& originalName, std::wstring& product) {
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(file.c_str(), &dummy);
    if (!size) return false;
    std::vector<BYTE> buf(size);
    if (!GetFileVersionInfoW(file.c_str(), 0, size, buf.data())) return false;
    VS_FIXEDFILEINFO* ffi = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&ffi), &len) || !ffi || len < sizeof(VS_FIXEDFILEINFO) ||
        ffi->dwSignature != 0xFEEF04BD)
        return false;
    ver.part[0] = HIWORD(ffi->dwProductVersionMS);
    ver.part[1] = LOWORD(ffi->dwProductVersionMS);
    ver.part[2] = HIWORD(ffi->dwProductVersionLS);
    ver.part[3] = LOWORD(ffi->dwProductVersionLS);
    ver.valid = true;
    struct LangCodePage { WORD lang, codePage; }* tr = nullptr;
    std::wstring block = L"\\StringFileInfo\\040904b0\\";
    if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&tr), &len) && tr &&
        len >= sizeof(LangCodePage))
        block = Fmt(L"\\StringFileInfo\\%04x%04x\\", tr->lang, tr->codePage);
    auto text = [&](const wchar_t* name) {
        wchar_t* p = nullptr;
        UINT n = 0;
        if (VerQueryValueW(buf.data(), (block + name).c_str(), reinterpret_cast<void**>(&p), &n) && p && n)
            return std::wstring(p, wcsnlen(p, n));
        return std::wstring();
    };
    originalName = text(L"OriginalFilename");
    product = text(L"ProductName");
    return true;
}

// ---- tasks (worker thread) ----------------------------------------------------------------------
struct Event {
    int kind = EvCheck;
    bool ok = false, noRelease = false, cancelled = false;
    Release release;
    std::wstring error, file;
    uint64_t received = 0, total = 0;
};

} // namespace

struct Task {
    int kind = KindCheck;
    unsigned generation = 0;
    HWND notify = nullptr;
    std::wstring apiUrl, dir;
    bool anyUrl = false;          // tests: http and any host
    Release release;              // download: what to fetch
    Version current;
    std::atomic<bool> cancel{false};
    std::mutex lock;
    HINTERNET request = nullptr;  // the request in progress; Abort() closes it to end a blocking call

    void Abort() {
        cancel = true;
        std::lock_guard<std::mutex> g(lock);
        if (request) {
            WinHttpCloseHandle(request);
            request = nullptr;
        }
    }
    void Post(Event* e) const {
        if (!notify || !PostMessageW(notify, WM_DF_UPDATE, generation, reinterpret_cast<LPARAM>(e))) delete e;
    }
};

namespace {

struct HttpResponse {
    DWORD status = 0;
    uint64_t length = UINT64_MAX;   // Content-Length (UINT64_MAX: not given)
    bool rateLimited = false;       // X-RateLimit-Remaining: 0
    DWORD error = 0;                // no answer: why (ERROR_CANCELLED when stopped)
};

using Sink = std::function<bool(const char* data, DWORD size)>;   // false: stop reading

// GET url; the body is handed to `sink` only for "200 OK". Redirects are followed (never HTTPS -> HTTP).
bool HttpGet(Task& t, const std::wstring& url, const wchar_t* headers, const Sink& sink, HttpResponse& r) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) { r.error = GetLastError(); return false; }
    const bool https = uc.nScheme == INTERNET_SCHEME_HTTPS;
    if (!https && !t.anyUrl) { r.error = ERROR_WINHTTP_UNRECOGNIZED_SCHEME; return false; }
    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (path.empty()) path = L"/";

    const std::wstring agent = UserAgent();
    HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { r.error = GetLastError(); return false; }
    WinHttpSetTimeouts(session, 15000, 15000, 20000, 30000);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;   // Windows 10: no TLS 1.3 in WinHTTP
        WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    HINTERNET connect = WinHttpConnect(session, host.c_str(), uc.nPort, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, https ? WINHTTP_FLAG_SECURE : 0)
                                : nullptr;
    if (!request) {
        r.error = GetLastError();
        if (connect) WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return false;
    }
    {
        std::lock_guard<std::mutex> g(t.lock);
        t.request = request;
    }
    auto finish = [&]() {
        {
            std::lock_guard<std::mutex> g(t.lock);
            if (t.request == request) WinHttpCloseHandle(request);   // (Abort closed it already otherwise)
            t.request = nullptr;
        }
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return r.error == 0;
    };
    auto failed = [&]() {
        r.error = t.cancel ? ERROR_CANCELLED : GetLastError();
        if (!r.error) r.error = ERROR_WINHTTP_INTERNAL_ERROR;
        return finish();
    };
    if (t.cancel) { r.error = ERROR_CANCELLED; return finish(); }
    if (!WinHttpSendRequest(request, headers, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr))
        return failed();

    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                        &len, WINHTTP_NO_HEADER_INDEX);
    r.status = status;
    wchar_t value[64] = {};
    len = sizeof(value);
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, value, &len, WINHTTP_NO_HEADER_INDEX))
        r.length = _wcstoui64(value, nullptr, 10);
    len = sizeof(value);
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, L"X-RateLimit-Remaining", value, &len, WINHTTP_NO_HEADER_INDEX))
        r.rateLimited = wcstol(value, nullptr, 10) == 0;

    if (status == 200) {
        std::vector<char> chunk(64 * 1024);
        for (;;) {
            DWORD got = 0;
            if (!WinHttpReadData(request, chunk.data(), (DWORD)chunk.size(), &got)) return failed();
            if (got == 0) break;   // end of the body
            if (t.cancel || !sink(chunk.data(), got)) { r.error = ERROR_CANCELLED; break; }
        }
    }
    return finish();
}

std::wstring NetError(DWORD e) {
    switch (e) {
    case ERROR_CANCELLED:
    case ERROR_WINHTTP_OPERATION_CANCELLED:
        return L"Cancelled.";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
    case ERROR_WINHTTP_CANNOT_CONNECT:
    case ERROR_WINHTTP_CONNECTION_ERROR:
        return L"Could not connect to GitHub. Check your internet connection.";
    case ERROR_WINHTTP_TIMEOUT:
        return L"GitHub did not answer in time. Try again later.";
    case ERROR_WINHTTP_SECURE_FAILURE:
        return L"A secure connection to GitHub could not be made.";
    default:
        return L"Network error: " + SysErr(e);
    }
}

void DoCheck(Task& t) {
    auto* e = new Event;
    e->kind = EvCheck;
    std::string body;
    bool tooBig = false;
    HttpResponse r;
    const bool ok = HttpGet(t, t.apiUrl, L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n",
                            [&](const char* p, DWORD n) {
                                if (body.size() + n > kMaxApiAnswer) { tooBig = true; return false; }
                                body.append(p, n);
                                return true;
                            },
                            r);
    if (tooBig) e->error = L"The answer from GitHub was unexpectedly large.";
    else if (!ok) e->error = NetError(r.error);
    else if (r.status == 404) { e->ok = true; e->noRelease = true; }
    else if (r.status == 429 || (r.status == 403 && r.rateLimited))
        e->error = L"GitHub is limiting requests from your network. Try again in an hour.";
    else if (r.status != 200) e->error = Fmt(L"GitHub answered with an error (HTTP %lu). Try again later.", r.status);
    else e->ok = ParseRelease(body, e->release, e->error);
    t.Post(e);
}

void DoDownload(Task& t) {
    auto* e = new Event;
    e->kind = EvDownload;
    auto fail = [&](const std::wstring& msg) {
        e->error = msg;
        e->cancelled = t.cancel;
        t.Post(e);
    };
    const Release& rel = t.release;
    if (!t.anyUrl && !StartsWithI(rel.assetUrl, kDownloadPrefix))
        return fail(L"The download address is not a DeskFrames release on GitHub.");
    SHCreateDirectoryExW(nullptr, t.dir.c_str(), nullptr);
    const std::wstring target = t.dir + L"\\" + kSetupPrefix + L"-" + VersionText(rel.version) + L".exe";
    const std::wstring part = target + Fmt(L".%u.part", t.generation);
    HANDLE file = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return fail(L"The update could not be saved: " + SysErr(GetLastError()));

    Sha256 sha;
    const bool hashing = !rel.sha256.empty() && sha.Init();
    uint64_t received = 0;
    ULONGLONG lastPost = 0;
    bool writeFailed = false, tooBig = false;
    HttpResponse r;
    auto expected = [&]() -> uint64_t { return rel.assetSize ? rel.assetSize : (r.length != UINT64_MAX ? r.length : 0); };
    const bool ok = HttpGet(t, rel.assetUrl, L"Accept: application/octet-stream\r\n",
                            [&](const char* p, DWORD n) {
                                DWORD written = 0;
                                if (!WriteFile(file, p, n, &written, nullptr) || written != n) { writeFailed = true; return false; }
                                if (hashing) sha.Update(p, n);
                                received += n;
                                if (received > kMaxDownload || (expected() && received > expected())) { tooBig = true; return false; }
                                const ULONGLONG now = GetTickCount64();
                                if (now - lastPost >= 120) {
                                    lastPost = now;
                                    auto* pe = new Event;
                                    pe->kind = EvProgress;
                                    pe->received = received;
                                    pe->total = expected();
                                    t.Post(pe);
                                }
                                return true;
                            },
                            r);
    const DWORD writeError = writeFailed ? GetLastError() : 0;
    CloseHandle(file);
    auto discard = [&]() { DeleteFileW(part.c_str()); };
    if (t.cancel) { discard(); return fail(L"Cancelled."); }
    if (writeFailed) { discard(); return fail(L"The update could not be saved: " + SysErr(writeError)); }
    if (tooBig) { discard(); return fail(L"The download is larger than expected. Try again later."); }
    if (!ok) { discard(); return fail(NetError(r.error)); }
    if (r.status == 404) { discard(); return fail(L"The setup is no longer available on GitHub."); }
    if (r.status != 200) { discard(); return fail(Fmt(L"GitHub answered with an error (HTTP %lu). Try again later.", r.status)); }
    if (received == 0 || (expected() && received != expected())) { discard(); return fail(L"The download was incomplete. Try again."); }
    if (hashing && sha.FinishHex() != rel.sha256) {
        discard();
        return fail(L"The download is damaged (checksum mismatch). Try again.");
    }
    // It must be a DeskFrames setup, and newer than this version.
    Version fileVersion;
    std::wstring original, product;
    if (!ReadVersionInfo(part, fileVersion, original, product) || _wcsicmp(product.c_str(), DF_PRODUCT_NAME) != 0 ||
        _wcsicmp(original.c_str(), DF_SETUP_EXE) != 0) {
        discard();
        return fail(L"The downloaded file is not a DeskFrames setup.");
    }
    if (CompareVersions(fileVersion, t.current) <= 0) {
        discard();
        return fail(L"The setup in this release (version " + VersionText(fileVersion) + L") is not newer than yours.");
    }
    BOOL moved = FALSE;
    for (int i = 0; i < 10 && !(moved = MoveFileExW(part.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)); ++i)
        Sleep(200);   // a virus scanner may still be reading the new file
    if (!moved) {
        const DWORD err = GetLastError();
        discard();
        return fail(L"The update could not be saved: " + SysErr(err));
    }
    e->ok = true;
    e->file = target;
    t.Post(e);
}

unsigned __stdcall TaskThread(void* param) {
    std::unique_ptr<std::shared_ptr<Task>> holder(static_cast<std::shared_ptr<Task>*>(param));
    Task& t = **holder;
    if (t.kind == KindCheck) DoCheck(t);
    else DoDownload(t);
    return 0;
}

bool StartSetup(const std::wstring& file, std::wstring& error) {
    const std::wstring dir = file.substr(0, file.find_last_of(L'\\'));
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = file.c_str();
    sei.lpParameters = L"/update /launch";   // update the installed copy, then start it again
    sei.lpDirectory = dir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    AllowSetForegroundWindow(ASFW_ANY);
    if (ShellExecuteExW(&sei)) return true;
    const DWORD e = GetLastError();
    error = e == ERROR_CANCELLED ? std::wstring(L"The installer was not started.") : L"The installer could not be started: " + SysErr(e);
    return false;
}

} // namespace

// =============================================================================================
// Versions, release parsing, notes
// =============================================================================================
Version ParseVersion(const std::wstring& text) {
    Version v;
    size_t i = 0;
    while (i < text.size() && iswspace(text[i])) ++i;
    if (i < text.size() && (text[i] == L'v' || text[i] == L'V')) ++i;
    int n = 0;
    while (n < 4 && i < text.size() && iswdigit(text[i])) {
        long long x = 0;
        size_t digits = 0;
        while (i < text.size() && iswdigit(text[i])) {
            if (++digits > 9) return Version{};
            x = x * 10 + (text[i++] - L'0');
        }
        v.part[n++] = (int)x;
        if (i < text.size() && text[i] == L'.' && i + 1 < text.size() && iswdigit(text[i + 1])) { ++i; continue; }
        break;
    }
    // Allowed after the numbers: nothing, a pre-release / build suffix ("-beta", "+abc") or spaces.
    if (n == 0 || (i < text.size() && text[i] != L'-' && text[i] != L'+' && !iswspace(text[i]))) return Version{};
    v.valid = true;
    return v;
}

int CompareVersions(const Version& a, const Version& b) {
    for (int i = 0; i < 4; ++i)
        if (a.part[i] != b.part[i]) return a.part[i] < b.part[i] ? -1 : 1;
    return 0;
}

std::wstring VersionText(const Version& v) {
    std::wstring s = Fmt(L"%d.%d.%d", v.part[0], v.part[1], v.part[2]);
    if (v.part[3]) s += Fmt(L".%d", v.part[3]);
    return s;
}

Version CurrentVersion() {
    if (!g_test.currentVersion.empty()) return ParseVersion(g_test.currentVersion);
    Version v;
    v.part[0] = DF_VER_MAJOR;
    v.part[1] = DF_VER_MINOR;
    v.part[2] = DF_VER_PATCH;
    v.part[3] = DF_VER_BUILD;
    v.valid = true;
    return v;
}

bool ParseRelease(const std::string& json, Release& out, std::wstring& error) {
    out = Release{};
    JValue root;
    JParser parser(json.data(), json.size());
    if (!parser.Parse(root) || root.type != JValue::Object) {
        error = L"The answer from GitHub could not be read.";
        return false;
    }
    out.tag = root.Text("tag_name");
    out.version = ParseVersion(out.tag);
    if (!out.version.valid) {
        error = L"The newest release's tag is not a version number (\"" + out.tag + L"\").";
        return false;
    }
    out.name = root.Text("name");
    out.pageUrl = root.Text("html_url");
    out.notes = root.Text("body");
    out.published = root.Text("published_at");
    const JValue* assets = root.Member("assets");
    if (assets && assets->type == JValue::Array) {
        const JValue* best = nullptr;
        for (const JValue& a : assets->items) {
            const std::wstring name = a.Text("name");
            const std::wstring state = a.Text("state");
            if (!StartsWithI(name, kSetupPrefix) || !EndsWithI(name, L".exe") || a.Text("browser_download_url").empty()) continue;
            if (!state.empty() && state != L"uploaded") continue;
            if (!best || _wcsicmp(name.c_str(), DF_SETUP_EXE) == 0) best = &a;   // the plain name wins
        }
        if (best) {
            out.assetName = best->Text("name");
            out.assetUrl = best->Text("browser_download_url");
            if (const JValue* size = best->Member("size"); size && size->type == JValue::Number && size->num > 0 && size->num < 1e12)
                out.assetSize = (uint64_t)size->num;
            const std::wstring digest = best->Text("digest");
            if (digest.size() == 71 && StartsWithI(digest, L"sha256:") && IsHex(digest.substr(7))) out.sha256 = Lower(digest.substr(7));
        }
    }
    return true;
}

std::wstring PlainNotes(const std::wstring& markdown, size_t maxChars) {
    std::wstring md = markdown;
    for (size_t a; (a = md.find(L"<!--")) != std::wstring::npos;) {   // comments in generated notes
        const size_t b = md.find(L"-->", a + 4);
        md.erase(a, b == std::wstring::npos ? std::wstring::npos : b + 3 - a);
    }
    auto inlineText = [](const std::wstring& t) {
        std::wstring r;
        for (size_t i = 0; i < t.size();) {
            if (t[i] == L'[' || (t[i] == L'!' && i + 1 < t.size() && t[i + 1] == L'[')) {   // [text](url), ![alt](url)
                const size_t open = t[i] == L'!' ? i + 1 : i;
                const size_t close = t.find(L']', open + 1);
                if (close != std::wstring::npos && close + 1 < t.size() && t[close + 1] == L'(') {
                    const size_t end = t.find(L')', close + 2);
                    if (end != std::wstring::npos) {
                        r += t.substr(open + 1, close - open - 1);
                        i = end + 1;
                        continue;
                    }
                }
            }
            if ((t[i] == L'*' || t[i] == L'_') && i + 1 < t.size() && t[i + 1] == t[i]) { i += 2; continue; }   // **bold**
            if (t[i] == L'`') { ++i; continue; }
            r += t[i++];
        }
        return r;
    };
    std::wstring out;
    size_t pos = 0;
    while (pos < md.size() && out.size() <= maxChars) {
        size_t eol = md.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = md.size();
        std::wstring line = md.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && iswspace(line.back())) line.pop_back();
        size_t indent = 0;
        while (indent < line.size() && (line[indent] == L' ' || line[indent] == L'\t')) ++indent;
        std::wstring t = line.substr(indent);
        if (t.empty() || t == L"---" || t == L"***" || t == L"___") continue;
        bool bullet = false;
        if (t[0] == L'#') {
            t.erase(0, t.find_first_not_of(L'#') == std::wstring::npos ? t.size() : t.find_first_not_of(L'#'));
            while (!t.empty() && t[0] == L' ') t.erase(0, 1);
        } else if (t.size() > 1 && (t[0] == L'-' || t[0] == L'*' || t[0] == L'+') && t[1] == L' ') {
            t = t.substr(2);
            bullet = true;
        }
        t = inlineText(t);
        if (t.empty()) continue;
        if (!out.empty()) out += L"\n";
        if (bullet) out += indent >= 2 ? L"      ◦  " : L"•  ";
        out += t;
    }
    if (out.size() > maxChars) {
        size_t cut = out.find_last_of(L" \n", maxChars);
        if (cut == std::wstring::npos || cut < maxChars / 2) cut = maxChars;
        out = out.substr(0, cut) + L" …";
    }
    return out;
}

std::wstring ShortDate(const std::wstring& iso8601) {
    SYSTEMTIME st{};
    if (swscanf_s(iso8601.c_str(), L"%hu-%hu-%huT%hu:%hu:%hu", &st.wYear, &st.wMonth, &st.wDay, &st.wHour, &st.wMinute,
                  &st.wSecond) < 3)
        return std::wstring();
    SYSTEMTIME local{};
    FILETIME ft{};
    if (!SystemTimeToFileTime(&st, &ft) || !SystemTimeToTzSpecificLocalTime(nullptr, &st, &local)) return std::wstring();
    wchar_t d[64] = {};
    if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr, d, 64, nullptr)) return std::wstring();
    return d;
}

std::wstring CacheDir() {
    if (!g_test.downloadDir.empty()) return g_test.downloadDir;
    wchar_t tmp[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(ARRAYSIZE(tmp), tmp);
    std::wstring dir = (n && n < ARRAYSIZE(tmp)) ? std::wstring(tmp, n) : std::wstring(L".\\");
    if (dir.back() != L'\\') dir += L'\\';
    return dir + DF_UPDATE_CACHE_DIR;
}

void CleanupCache() {
    const std::wstring dir = CacheDir();
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    RemoveDirectoryW(dir.c_str());   // fails (fine) while a setup started from there still runs
}

// =============================================================================================
// Updater
// =============================================================================================
Updater& Updater::Get() {
    static Updater u;
    return u;
}

void Updater::SetTestOptions(const TestOptions& options) { g_test = options; }

void Updater::Init(HWND notify, std::function<void(Change)> onChange) {
    m_notify = notify;
    m_onChange = std::move(onChange);
}

void Updater::Shutdown() {
    m_onChange = nullptr;
    if (m_task) m_task->Abort();
    ++m_generation;   // late results are ignored
    if (m_thread) {
        WaitForSingleObject(m_thread, 2000);
        CloseHandle(m_thread);
        m_thread = nullptr;
    }
    m_task.reset();
    m_notify = nullptr;
}

void Updater::SetState(State s, Change c) {
    m_state = s;
    if (m_onChange) m_onChange(c);
}

bool Updater::StartTask(int kind) {
    if (m_thread) {   // an earlier (cancelled) task: it ends right away once aborted
        if (m_task) m_task->Abort();
        WaitForSingleObject(m_thread, 3000);
        CloseHandle(m_thread);
        m_thread = nullptr;
    }
    auto t = std::make_shared<Task>();
    t->kind = kind;
    t->generation = ++m_generation;
    t->notify = m_notify;
    t->apiUrl = g_test.apiUrl.empty() ? std::wstring(DF_UPDATE_API_URL) : g_test.apiUrl;
    t->anyUrl = !g_test.apiUrl.empty();
    t->release = m_latest;
    t->current = CurrentVersion();
    t->dir = CacheDir();
    auto* arg = new std::shared_ptr<Task>(t);
    const uintptr_t h = _beginthreadex(nullptr, 0, &TaskThread, arg, 0, nullptr);
    if (!h) {
        delete arg;
        return false;
    }
    m_task = std::move(t);
    m_thread = reinterpret_cast<HANDLE>(h);
    return true;
}

void Updater::Check(bool userInitiated) {
    if (Busy() || !m_notify) return;
    m_userInitiated = userInitiated;
    m_error.clear();
    if (!StartTask(KindCheck)) {
        m_error = L"The update check could not be started.";
        SetState(State::Failed, Change::CheckDone);
        return;
    }
    SetState(State::Checking);
}

void Updater::DownloadAndInstall() {
    if (!CanInstall() || !m_notify) return;
    m_error.clear();
    m_file.clear();
    m_received = 0;
    m_total = m_latest.assetSize;
    if (!StartTask(KindDownload)) {
        m_error = L"The download could not be started.";
        SetState(State::Available);
        return;
    }
    SetState(State::Downloading);
}

void Updater::Cancel() {
    if (m_state != State::Downloading) return;
    if (m_task) m_task->Abort();
    ++m_generation;   // its results are ignored from now on
    m_error.clear();
    SetState(State::Available);
}

void Updater::OnMessage(WPARAM wp, LPARAM lp) {
    std::unique_ptr<Event> e(reinterpret_cast<Event*>(lp));
    if (!e || (unsigned)wp != m_generation) return;   // from a task that was cancelled or replaced
    switch (e->kind) {
    case EvCheck:
        if (!e->ok) {
            m_error = e->error;
            SetState(State::Failed, Change::CheckDone);
        } else if (e->noRelease) {
            m_error.clear();
            SetState(State::NoRelease, Change::CheckDone);
        } else {
            m_latest = std::move(e->release);
            m_error.clear();
            SetState(CompareVersions(m_latest.version, CurrentVersion()) > 0 ? State::Available : State::UpToDate, Change::CheckDone);
        }
        break;
    case EvProgress:
        if (m_state != State::Downloading) return;
        m_received = e->received;
        m_total = e->total;
        if (m_onChange) m_onChange(Change::Progress);
        break;
    case EvDownload: {
        if (!e->ok) {
            m_error = e->cancelled ? std::wstring() : e->error;
            SetState(State::Available);
            break;
        }
        m_file = e->file;
        m_received = m_total = 0;
        if (g_test.dontStartSetup) {
            SetState(State::Starting);
            break;
        }
        std::wstring err;
        if (!StartSetup(m_file, err)) {
            m_error = err;
            SetState(State::Available);
            break;
        }
        SetState(State::Starting, Change::SetupStarted);
        break;
    }
    default:
        break;
    }
}

} // namespace update
