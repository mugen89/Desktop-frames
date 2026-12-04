#include "explorer_addin.h"
#include "addin_protocol.h"
#include "config.h"
#include "resource.h"
#include <bcrypt.h>

namespace explorer_addin {

namespace {

HANDLE g_map = nullptr;
addin::Header* g_hdr = nullptr;
HMODULE g_dll = nullptr;
HHOOK g_hook = nullptr;
HWND g_list = nullptr;
bool g_started = false;
std::wstring g_note;
UINT g_msgAttach = 0, g_msgUpdate = 0, g_msgDetach = 0, g_msgProbe = 0;

void RegisterMessages() {
    if (g_msgAttach) return;
    g_msgAttach = RegisterWindowMessageW(addin::kMsgAttach);
    g_msgUpdate = RegisterWindowMessageW(addin::kMsgUpdate);
    g_msgDetach = RegisterWindowMessageW(addin::kMsgDetach);
    g_msgProbe = RegisterWindowMessageW(addin::kMsgProbe);
}

std::wstring Sha256Hex8(const void* data, DWORD size) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    UCHAR digest[32] = {};
    std::wstring out;
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
        BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0)) &&
        BCRYPT_SUCCESS(BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(data)), size, 0)) &&
        BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0))) {
        wchar_t buf[9];
        swprintf_s(buf, L"%02x%02x%02x%02x", digest[0], digest[1], digest[2], digest[3]);
        out = buf;
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return out;
}

std::wstring AddinDir() { return Config::Directory() + L"\\addin"; }

}   // namespace

std::wstring ExtractDll() {
    HMODULE self = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(IDR_ADDIN_DLL), RT_RCDATA);
    HGLOBAL g = res ? LoadResource(self, res) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    const DWORD size = res ? SizeofResource(self, res) : 0;
    if (!data || size < 1024) {
        g_note = L"DeskFrames.exe carries no Explorer add-in";
        return std::wstring();
    }
    const std::wstring hash = Sha256Hex8(data, size);
    if (hash.empty()) return std::wstring();
    const std::wstring dir = AddinDir();
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const std::wstring path = dir + L"\\DeskFramesExplorer-" DF_VERSION_STR L"-" + hash + L".dll";
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeHigh == 0 && fad.nFileSizeLow == size)
        return path;   // (written earlier - Explorer may even have it loaded)
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        g_note = L"the add-in could not be written to " + dir;
        return std::wstring();
    }
    DWORD written = 0;
    const bool ok = WriteFile(h, data, size, &written, nullptr) && written == size;
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        g_note = L"the add-in could not be written to " + dir;
        return std::wstring();
    }
    return path;
}

void DeleteOldCopies() {
    const std::wstring dir = AddinDir();
    const std::wstring current = ExtractDll();
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\DeskFramesExplorer-*.dll*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring p = dir + L"\\" + fd.cFileName;
        if (_wcsicmp(p.c_str(), current.c_str()) != 0) DeleteFileW(p.c_str());   // (a copy Explorer has loaded stays: fine)
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool Start(HWND listView, const std::wstring& dllPath, bool log) {
    Stop();
    RegisterMessages();
    g_note.clear();
    DWORD pid = 0;
    const DWORD tid = listView ? GetWindowThreadProcessId(listView, &pid) : 0;
    if (!tid || dllPath.empty()) {
        g_note = dllPath.empty() ? L"no add-in file" : L"no desktop list view";
        return false;
    }
    const std::wstring name = std::wstring(addin::kMappingPrefix) + std::to_wstring(GetCurrentProcessId());
    g_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, addin::kMappingSize, name.c_str());
    g_hdr = g_map ? static_cast<addin::Header*>(MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, addin::kMappingSize)) : nullptr;
    if (!g_hdr) {
        g_note = L"the shared memory block could not be made";
        Stop();
        return false;
    }
    ZeroMemory(g_hdr, sizeof(addin::Header));
    g_hdr->magic = addin::kMagic;
    g_hdr->abi = addin::kAbi;
    g_hdr->controllerPid = GetCurrentProcessId();
    g_hdr->flags = log ? addin::FlagLog : 0;
    g_hdr->seq = 1;   // the first set: nothing held yet
    g_dll = LoadLibraryExW(dllPath.c_str(), nullptr, 0);
    HOOKPROC proc = g_dll ? reinterpret_cast<HOOKPROC>(GetProcAddress(g_dll, "DfGetMsgProc")) : nullptr;
    g_hook = proc ? SetWindowsHookExW(WH_GETMESSAGE, proc, g_dll, tid) : nullptr;
    if (!g_hook) {
        g_note = L"the add-in could not be loaded (" + std::to_wstring(GetLastError()) + L")";
        Stop();
        return false;
    }
    g_list = listView;
    PostMessageW(listView, g_msgAttach, GetCurrentProcessId(), 0);
    const ULONGLONG until = GetTickCount64() + 2500;
    while (g_hdr->status == addin::StatusNone && GetTickCount64() < until) Sleep(15);
    if (g_hdr->status != addin::StatusAttached) {
        g_note = g_hdr->note[0] ? std::wstring(g_hdr->note) : std::wstring(L"Explorer did not answer");
        Log(L"addin: not attached - %s (step %ld)", g_note.c_str(), g_hdr->error);
        Stop();
        return false;
    }
    g_started = true;
    g_note = g_hdr->note;
    Log(L"addin: attached to the desktop list view %p (Explorer thread %lu)", (void*)listView, tid);
    return true;
}

void Stop() {
    if (g_list && IsWindow(g_list) && g_hdr && g_hdr->status == addin::StatusAttached) {
        DWORD_PTR r = 0;
        SendMessageTimeoutW(g_list, g_msgDetach, 0, 0, SMTO_ABORTIFHUNG, 2000, &r);
        Log(L"addin: detached");
    }
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    if (g_dll) { FreeLibrary(g_dll); g_dll = nullptr; }
    if (g_hdr) { UnmapViewOfFile(g_hdr); g_hdr = nullptr; }
    if (g_map) { CloseHandle(g_map); g_map = nullptr; }
    g_list = nullptr;
    g_started = false;
}

bool Update(const std::vector<std::wstring>& held) {
    if (!Attached()) return false;
    wchar_t* out = addin::Names(g_hdr);
    const DWORD maxChars = addin::MaxNameBytes() / sizeof(wchar_t);
    DWORD used = 0, count = 0;
    for (const auto& n : held) {
        if (n.empty() || used + n.size() + 1 > maxChars) continue;
        memcpy(out + used, n.c_str(), (n.size() + 1) * sizeof(wchar_t));
        used += (DWORD)n.size() + 1;
        ++count;
    }
    g_hdr->count = count;
    g_hdr->bytes = used * (DWORD)sizeof(wchar_t);
    const LONG seq = InterlockedIncrement(&g_hdr->seq);
    DWORD_PTR r = 0;
    const bool answered = SendMessageTimeoutW(g_list, g_msgUpdate, (WPARAM)seq, 0, SMTO_ABORTIFHUNG, 3000, &r) != 0;
    const bool ok = answered && (LONG)r == seq && g_hdr->status == addin::StatusAttached;
    if (!ok) {
        g_note = g_hdr->note[0] ? std::wstring(g_hdr->note) : std::wstring(L"Explorer did not answer");
        Log(L"addin: update %ld not applied - %s", seq, g_note.c_str());
    }
    return ok;
}

bool Attached() { return g_started && g_hdr && g_hdr->status == addin::StatusAttached && g_list && IsWindow(g_list); }

HWND ListView() { return g_list; }

std::wstring Note() {
    if (g_hdr && g_hdr->note[0]) return g_hdr->note;
    return g_note;
}

LRESULT Probe(WPARAM command) {
    if (!Attached()) return -1;
    DWORD_PTR r = 0;
    if (!SendMessageTimeoutW(g_list, g_msgProbe, command, 0, SMTO_ABORTIFHUNG, 5000, &r)) return -1;
    return (LRESULT)r;
}

}   // namespace explorer_addin
