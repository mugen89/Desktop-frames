// Small worker pool: COM STA threads that run shell jobs (enumeration, icons, thumbnails)
// off the UI thread and hand results back to the UI thread through the controller window.
#pragma once
#include "common.h"

class Job {
public:
    virtual ~Job() = default;
    virtual void Run() = 0;     // worker thread, COM initialized (STA)
};

class JobResult {
public:
    virtual ~JobResult() = default;
    virtual void Apply() = 0;   // UI thread
};

class WorkerPool {
public:
    bool Start(int threads, HWND notify);
    void Stop();
    void Post(std::unique_ptr<Job> job, bool urgent = false);
    void PostResult(std::unique_ptr<JobResult> result);   // callable from any thread

private:
    static unsigned __stdcall ThreadMain(void* param);
    void Loop();

    std::mutex m_lock;
    std::deque<std::unique_ptr<Job>> m_urgent, m_normal;
    HANDLE m_sem = nullptr;
    std::vector<HANDLE> m_threads;
    std::atomic<bool> m_stop{false};
    HWND m_notify = nullptr;
};
