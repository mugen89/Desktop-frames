#include "move_menu.h"
#include "fileops.h"
#include "movemenu.h"

namespace move_menu {

namespace {

std::wstring ClsidKey(const std::wstring& root) { return root + L"\\CLSID\\" + movemenu::kClsidText; }
std::wstring HandlerKey(const std::wstring& root) {
    return root + L"\\AllFilesystemObjects\\shellex\\ContextMenuHandlers\\" + movemenu::kHandlerName;
}
constexpr wchar_t kApproved[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved";

bool SetString(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t))) ==
           ERROR_SUCCESS;
}

std::wstring GetString(const std::wstring& key, const wchar_t* name) {
    wchar_t buf[2048] = L"";
    DWORD bytes = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, buf, &bytes) != ERROR_SUCCESS) return std::wstring();
    return buf;
}

}   // namespace

bool Register(const std::wstring& dllPath, const std::wstring& root) {
    if (dllPath.empty()) return false;
    const std::wstring clsid = ClsidKey(root);
    bool ok = SetString(clsid, nullptr, movemenu::kDescription) && SetString(clsid + L"\\InprocServer32", nullptr, dllPath) &&
              SetString(clsid + L"\\InprocServer32", L"ThreadingModel", L"Apartment") &&
              SetString(HandlerKey(root), nullptr, movemenu::kClsidText);
    if (ok && root == kClassesRoot) SetString(kApproved, movemenu::kClsidText, movemenu::kDescription);   // (where policies ask for it)
    Log(L"move menu: %s (%s)", ok ? L"registered" : L"NOT registered", dllPath.c_str());
    return ok;
}

void Unregister(const std::wstring& ownFolder, const std::wstring& root) {
    const std::wstring dll = RegisteredDll(root);
    if (dll.empty() && GetString(HandlerKey(root), nullptr).empty()) return;   // (nothing there)
    if (!ownFolder.empty() && !dll.empty() && !fileops::SamePath(fileops::ParentOf(dll), ownFolder))
        return;   // another copy of DeskFrames registered it (a portable one): left alone
    RegDeleteTreeW(HKEY_CURRENT_USER, HandlerKey(root).c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, HandlerKey(root).c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, ClsidKey(root).c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, ClsidKey(root).c_str());
    if (root == kClassesRoot) RegDeleteKeyValueW(HKEY_CURRENT_USER, kApproved, movemenu::kClsidText);
    Log(L"move menu: registration removed");
}

std::wstring RegisteredDll(const std::wstring& root) {
    if (GetString(HandlerKey(root), nullptr) != movemenu::kClsidText) return std::wstring();
    return GetString(ClsidKey(root) + L"\\InprocServer32", nullptr);
}

}   // namespace move_menu
