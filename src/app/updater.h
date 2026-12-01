// Update check and update download from the project's GitHub releases.
//
// A check reads https://api.github.com/repos/<owner>/<repo>/releases/latest (the newest published,
// non-draft, non-prerelease release). Its tag ("v1.3.0") is compared with this version. A newer release
// that has DeskFramesSetup*.exe attached can be installed from Settings → About: the setup is downloaded
// to %TEMP%\DeskFrames-update, checked (size, SHA-256 digest from GitHub, version resource) and started
// with "/update /launch"; DeskFrames then closes, the setup replaces it and starts the new version.
//
// Network work runs on a worker thread; every result is posted to the notify window as WM_DF_UPDATE,
// which must be forwarded to Updater::OnMessage() (UI thread). Nothing but the version check and the
// download is sent: no identifiers, no settings.
#pragma once
#include "common.h"

class UpdaterTest;   // scripted tests (tests\update_test.cpp)

namespace update {

struct Version {
    int part[4] = {0, 0, 0, 0};
    bool valid = false;
};
// "v1.3.0", "1.3", "1.4.0-beta.2" -> 1.3.0.0 / 1.3.0.0 / 1.4.0.0. Anything else is invalid.
Version ParseVersion(const std::wstring& text);
int CompareVersions(const Version& a, const Version& b);   // <0, 0 or >0
std::wstring VersionText(const Version& v);                // "1.3.0" (4th part only when not 0)
Version CurrentVersion();                                  // this build (or the test override)

struct Release {
    std::wstring tag, name, pageUrl, notes, published;     // published: "2026-12-01T10:00:00Z"
    Version version;
    std::wstring assetName, assetUrl;                      // the attached setup (empty: none attached)
    uint64_t assetSize = 0;
    std::wstring sha256;                                   // lowercase hex from the asset's digest, or empty
};
// Reads a GitHub release object. False (and a reason) for malformed JSON or a tag that is not a version.
bool ParseRelease(const std::string& json, Release& out, std::wstring& error);
// Markdown release notes as plain text for the settings window (bullets kept, at most maxChars).
std::wstring PlainNotes(const std::wstring& markdown, size_t maxChars = 900);
// "2026-12-01T10:00:00Z" -> local short date ("01.12.2026"); empty if unreadable.
std::wstring ShortDate(const std::wstring& iso8601);

std::wstring CacheDir();     // %TEMP%\DeskFrames-update (downloaded setups)
void CleanupCache();         // removes what earlier updates left there (files in use are skipped)

enum class State {
    Idle,          // not checked yet in this session
    Checking,
    UpToDate,
    Available,     // Latest() is newer than this version (Error() set: the last download failed)
    NoRelease,     // the project has no published release yet
    Failed,        // the check failed: Error() says why
    Downloading,   // Received() of Total() bytes
    Starting,      // the setup was started; DeskFrames closes so that it can be replaced
};

enum class Change {
    State,           // state changed (or a download stopped)
    Progress,        // download progress
    CheckDone,       // a check finished (State is UpToDate, Available, NoRelease or Failed)
    SetupStarted,    // the setup runs now: DeskFrames should save and exit
};

class Updater {
public:
    static Updater& Get();
    void Init(HWND notify, std::function<void(Change)> onChange);
    void Shutdown();                  // stops a running check/download (waits a moment for it)

    void Check(bool userInitiated);   // ignored while busy
    void DownloadAndInstall();        // Available with a setup attached: download, verify, start it
    void Cancel();                    // stops a download (back to Available)
    void OnMessage(WPARAM wp, LPARAM lp);

    State GetState() const { return m_state; }
    bool Busy() const { return m_state == State::Checking || m_state == State::Downloading || m_state == State::Starting; }
    bool UserInitiated() const { return m_userInitiated; }
    bool CanInstall() const { return m_state == State::Available && !m_latest.assetUrl.empty(); }
    const Release& Latest() const { return m_latest; }
    const std::wstring& Error() const { return m_error; }
    uint64_t Received() const { return m_received; }
    uint64_t Total() const { return m_total; }
    const std::wstring& DownloadedFile() const { return m_file; }

    // Tests: another endpoint (http allowed, any host), another "current" version, another download
    // folder, and stopping after the download was verified instead of starting the setup.
    struct TestOptions {
        std::wstring apiUrl;
        std::wstring currentVersion;
        std::wstring downloadDir;
        bool dontStartSetup = false;
    };
    static void SetTestOptions(const TestOptions& options);

private:
    friend class ::UpdaterTest;
    Updater() = default;
    void SetState(State s, Change c = Change::State);
    bool StartTask(int kind);

    HWND m_notify = nullptr;
    std::function<void(Change)> m_onChange;
    State m_state = State::Idle;
    bool m_userInitiated = false;
    Release m_latest;
    std::wstring m_error, m_file;
    uint64_t m_received = 0, m_total = 0;
    unsigned m_generation = 0;
    std::shared_ptr<struct Task> m_task;
    HANDLE m_thread = nullptr;
};

} // namespace update
