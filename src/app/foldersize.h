// Folder sizes for the Details view: worked out one after the other on a background thread of their own, at low
// priority, so big folders never hold up icons. A folder is measured for at most a few seconds (and entries); a
// result that stopped early is "at least" that size. Junctions and symbolic links are not followed.
#pragma once
#include "common.h"

namespace foldersize {

// `done` runs on the UI thread (bytes; partial = stopped early). A folder already waiting is not queued twice.
void Request(const std::wstring& path, std::function<void(uint64_t bytes, bool partial)> done);
// Measures right away on the calling thread (tests).
uint64_t Measure(const std::wstring& path, bool& partial, ULONGLONG maxMs = 8000);
void Stop();   // DeskFrames exits

} // namespace foldersize
