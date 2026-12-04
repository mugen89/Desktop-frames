#include "foldersize.h"
#include "jobs.h"
#include <condition_variable>
#include <thread>

namespace foldersize {

namespace {

constexpr size_t kMaxEntries = 1000000;

struct Request_ {
    std::wstring path;
    std::function<void(uint64_t, bool)> done;
};

std::mutex g_lock;
std::condition_variable g_wake;
std::deque<Request_> g_queue;
std::thread g_thread;
std::atomic<bool> g_stop{false};

void Loop() {
    SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);   // (also low I/O priority)
    for (;;) {
        Request_ r;
        {
            std::unique_lock<std::mutex> lock(g_lock);
            g_wake.wait(lock, [] { return g_stop.load() || !g_queue.empty(); });
            if (g_stop) return;
            r = std::move(g_queue.front());
            g_queue.pop_front();
        }
        bool partial = false;
        const uint64_t bytes = Measure(r.path, partial);
        if (g_stop) return;
        auto done = std::move(r.done);
        RunOnUi([done, bytes, partial]() { done(bytes, partial); });
    }
}

}   // namespace

uint64_t Measure(const std::wstring& path, bool& partial, ULONGLONG maxMs) {
    partial = false;
    uint64_t bytes = 0;
    size_t entries = 0;
    const ULONGLONG deadline = GetTickCount64() + maxMs;
    std::vector<std::wstring> dirs{path};
    while (!dirs.empty()) {
        if (g_stop || GetTickCount64() > deadline || entries > kMaxEntries) {
            partial = true;
            break;
        }
        const std::wstring dir = std::move(dirs.back());
        dirs.pop_back();
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            ++entries;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;   // junctions / links: no loops, no double counts
                dirs.push_back(dir + L"\\" + fd.cFileName);
            } else {
                bytes += ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return bytes;
}

void Request(const std::wstring& path, std::function<void(uint64_t bytes, bool partial)> done) {
    if (path.empty() || !done || g_stop) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (std::any_of(g_queue.begin(), g_queue.end(), [&](const Request_& r) { return _wcsicmp(r.path.c_str(), path.c_str()) == 0; })) {
        // (already waiting: both answers come from one measurement)
        for (auto& r : g_queue)
            if (_wcsicmp(r.path.c_str(), path.c_str()) == 0) {
                auto first = std::move(r.done);
                r.done = [first, done](uint64_t b, bool p) { first(b, p); done(b, p); };
                break;
            }
        return;
    }
    g_queue.push_back(Request_{path, std::move(done)});
    if (!g_thread.joinable()) g_thread = std::thread(&Loop);
    g_wake.notify_one();
}

void Stop() {
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_stop = true;
        g_queue.clear();
    }
    g_wake.notify_all();
    if (g_thread.joinable()) g_thread.join();
}

} // namespace foldersize
