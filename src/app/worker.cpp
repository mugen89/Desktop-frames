#include "worker.h"
#include <process.h>

bool WorkerPool::Start(int threads, HWND notify) {
    m_notify = notify;
    m_stop = false;
    m_sem = CreateSemaphoreW(nullptr, 0, 0x7FFFFFFF, nullptr);
    if (!m_sem) return false;
    for (int i = 0; i < threads; ++i) {
        const uintptr_t h = _beginthreadex(nullptr, 0, &WorkerPool::ThreadMain, this, 0, nullptr);
        if (h) {
            SetThreadPriority((HANDLE)h, THREAD_PRIORITY_BELOW_NORMAL);
            m_threads.push_back((HANDLE)h);
        }
    }
    return !m_threads.empty();
}

void WorkerPool::Stop() {
    if (!m_sem) return;
    m_stop = true;
    {
        std::lock_guard<std::mutex> g(m_lock);
        m_urgent.clear();
        m_normal.clear();
    }
    ReleaseSemaphore(m_sem, (LONG)m_threads.size(), nullptr);
    if (!m_threads.empty()) {
        // A misbehaving shell extension can hang a worker; never block exit for long.
        WaitForMultipleObjects((DWORD)m_threads.size(), m_threads.data(), TRUE, 2000);
        for (HANDLE h : m_threads) CloseHandle(h);
    }
    m_threads.clear();
    CloseHandle(m_sem);
    m_sem = nullptr;
}

void WorkerPool::Post(std::unique_ptr<Job> job, bool urgent) {
    if (!job || !m_sem || m_stop) return;
    {
        std::lock_guard<std::mutex> g(m_lock);
        (urgent ? m_urgent : m_normal).push_back(std::move(job));
    }
    ReleaseSemaphore(m_sem, 1, nullptr);
}

void WorkerPool::PostResult(std::unique_ptr<JobResult> result) {
    if (!result || m_stop) return;
    if (PostMessageW(m_notify, WM_DF_JOBDONE, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
}

unsigned __stdcall WorkerPool::ThreadMain(void* param) {
    static_cast<WorkerPool*>(param)->Loop();
    return 0;
}

void WorkerPool::Loop() {
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        const DWORD w = MsgWaitForMultipleObjectsEx(1, &m_sem, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (w == WAIT_OBJECT_0 + 1) {
            // Some shell extensions rely on a message pump in STA threads.
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            continue;
        }
        if (w != WAIT_OBJECT_0 || m_stop) break;
        std::unique_ptr<Job> job;
        {
            std::lock_guard<std::mutex> g(m_lock);
            if (!m_urgent.empty()) { job = std::move(m_urgent.front()); m_urgent.pop_front(); }
            else if (!m_normal.empty()) { job = std::move(m_normal.front()); m_normal.pop_front(); }
        }
        if (job && !m_stop) job->Run();
    }
    if (SUCCEEDED(hrInit)) CoUninitialize();
}
