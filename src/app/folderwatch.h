// The folders frames show, watched without Explorer. Windows' change notifications (SHChangeNotifyRegister) are
// brokered by Explorer, and it sometimes drops a registration - seen on the developer's PC: registrations refused
// (error 8, "not enough memory") in bursts of up to a minute, and one that never reported anything - and a frame then
// never noticed files deleted or moved out of its folder (round 14). So a
// thread of its own also reads each watched folder's last-write time every couple of seconds: on NTFS it changes
// whenever something in the folder is created, deleted, renamed or moved in or out. No handle stays open (drives can
// still be ejected, folders renamed or deleted); only local drives are read (a slow network server would hold up the
// others, and a CD never changes).
#pragma once
#include "common.h"

namespace folderwatch {

constexpr DWORD kIntervalMs = 2000;

// Watches `folders` (file system paths) for frame `frameId`, replacing what it watched before; `changed` runs on the UI
// thread when one of them changed. `listedAt` (system time): when the frame began to list them - a folder that already
// changed after that when it is first read counts as changed (the listing may have missed it).
void Watch(int frameId, const std::vector<std::wstring>& folders, const FILETIME& listedAt, std::function<void()> changed);
void Unwatch(int frameId);
void Stop();                                    // DeskFrames exits
bool Watchable(const std::wstring& folder);     // a folder on a local drive
size_t WatchedCount(int frameId);               // (tests) how many of its folders are watched

// Windows refused a change notification registration `refused` times in a row: wait this long before the next try.
// A few quick tries (most bursts are short), then less often - at most once a minute (the watch here covers the gap).
DWORD RetryWait(int refused);

} // namespace folderwatch
