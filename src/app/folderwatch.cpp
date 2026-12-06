#include "folderwatch.h"
#include "jobs.h"
#include <condition_variable>
#include <thread>

namespace folderwatch {

namespace {

struct Folder {
    std::wstring path;
    FILETIME stamp{};
    bool known = false;     // read at least once
    bool present = false;   // it was there at the last look
};

struct Entry {
    int frameId = 0;
    uint32_t gen = 0;          // its Watch(): looks taken for an earlier one are dropped
    bool fresh = true;         // not looked at yet: looked at right away
    ULONGLONG listedAt = 0;    // system time (FILETIME as a number)
    std::vector<Folder> folders;
    std::function<void()> changed;
};

// Never freed: a thread that is still waiting for a slow disk when DeskFrames exits is left behind, and must not find
// its state destroyed.
struct State {
    std::mutex lock;
    std::condition_variable wake;
    std::vector<Entry> entries;
    std::thread thread;
    bool stop = false;   // (under lock)
    uint32_t gen = 0;
};

State& S() {
    static State* s = new State();
    return *s;
}

ULONGLONG Num(const FILETIME& t) { return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime; }

bool ReadStamp(const std::wstring& path, FILETIME& out) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) || !(fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    out = fad.ftLastWriteTime;
    return true;
}

void Loop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    State& s = S();
    std::unique_lock<std::mutex> lock(s.lock);
    for (;;) {
        s.wake.wait_for(lock, std::chrono::milliseconds(kIntervalMs), [&] {
            return s.stop || std::any_of(s.entries.begin(), s.entries.end(), [](const Entry& e) { return e.fresh; });
        });
        if (s.stop) return;
        // The folders are read without the lock (a disk that is slow to answer holds up only this thread).
        struct Look {
            int frameId = 0;
            uint32_t gen = 0;
            std::vector<std::wstring> paths;
            std::vector<std::pair<bool, FILETIME>> read;
        };
        std::vector<Look> looks;
        looks.reserve(s.entries.size());
        for (auto& e : s.entries) {
            Look l;
            l.frameId = e.frameId;
            l.gen = e.gen;
            for (const auto& f : e.folders) l.paths.push_back(f.path);
            e.fresh = false;
            looks.push_back(std::move(l));
        }
        lock.unlock();
        for (auto& l : looks)
            for (const auto& p : l.paths) {
                FILETIME t{};
                const bool ok = ReadStamp(p, t);
                l.read.emplace_back(ok, t);
            }
        lock.lock();
        if (s.stop) return;
        for (const auto& l : looks) {
            const auto e = std::find_if(s.entries.begin(), s.entries.end(), [&](const Entry& x) { return x.frameId == l.frameId && x.gen == l.gen; });
            if (e == s.entries.end()) continue;   // (unwatched, or watching other folders now)
            bool changed = false;
            for (size_t i = 0; i < e->folders.size() && i < l.read.size(); ++i) {
                Folder& f = e->folders[i];
                const bool ok = l.read[i].first;
                const FILETIME& t = l.read[i].second;
                if (!f.known) changed |= ok && Num(t) > e->listedAt;   // first look: changed since it was listed?
                else changed |= ok != f.present || (ok && CompareFileTime(&t, &f.stamp) != 0);   // (also: gone, or back)
                f.known = true;
                f.present = ok;
                if (ok) f.stamp = t;
            }
            if (changed && e->changed) RunOnUi(e->changed);
        }
    }
}

}   // namespace

bool Watchable(const std::wstring& folder) {
    // "X:\..." on a local drive (not a network drive, a UNC path or a CD).
    if (folder.size() < 3 || !iswalpha(folder[0]) || folder[1] != L':' || (folder[2] != L'\\' && folder[2] != L'/')) return false;
    const wchar_t root[4] = {folder[0], L':', L'\\', 0};
    const UINT type = GetDriveTypeW(root);
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_RAMDISK;
}

void Watch(int frameId, const std::vector<std::wstring>& folders, const FILETIME& listedAt, std::function<void()> changed) {
    Entry e;
    e.frameId = frameId;
    e.listedAt = Num(listedAt);
    e.changed = std::move(changed);
    for (const auto& f : folders)
        if (Watchable(f) &&
            std::none_of(e.folders.begin(), e.folders.end(), [&](const Folder& x) { return _wcsicmp(x.path.c_str(), f.c_str()) == 0; }))
            e.folders.push_back(Folder{f});
    State& s = S();
    std::lock_guard<std::mutex> lock(s.lock);
    s.entries.erase(std::remove_if(s.entries.begin(), s.entries.end(), [&](const Entry& x) { return x.frameId == frameId; }), s.entries.end());
    if (s.stop || e.folders.empty()) return;
    e.gen = ++s.gen;
    s.entries.push_back(std::move(e));
    if (!s.thread.joinable()) s.thread = std::thread(&Loop);
    s.wake.notify_one();
}

void Unwatch(int frameId) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.lock);
    s.entries.erase(std::remove_if(s.entries.begin(), s.entries.end(), [&](const Entry& x) { return x.frameId == frameId; }), s.entries.end());
}

size_t WatchedCount(int frameId) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.lock);
    for (const auto& e : s.entries)
        if (e.frameId == frameId) return e.folders.size();
    return 0;
}

void Stop() {
    State& s = S();
    {
        std::lock_guard<std::mutex> lock(s.lock);
        s.stop = true;
        s.entries.clear();
    }
    s.wake.notify_all();
    if (!s.thread.joinable()) return;
    // (a disk that takes long to answer never holds up the exit: the thread ends by itself once it is answered)
    if (WaitForSingleObject(s.thread.native_handle(), 1500) == WAIT_OBJECT_0) s.thread.join();
    else s.thread.detach();
}

DWORD RetryWait(int refused) {
    // 3, 3, 6, 12, 24, 48 s, then every minute
    return refused < 3 ? 3000 : std::min<DWORD>(3000u << std::min(refused - 2, 5), 60000);
}

} // namespace folderwatch
