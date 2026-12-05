// Background jobs used by frames. Results are delivered back to the owning frame (by id) on the UI thread.
#pragma once
#include "common.h"

void PostEnumJob(int frameId, uint32_t navGen, LPCITEMIDLIST folder, bool showHidden, bool fullNames);
// checkBin: also find out whether the item is the Recycle Bin or a shortcut to it (Frame::OnIconResult's `bin`).
void PostIconJob(int frameId, const std::shared_ptr<std::atomic<uint32_t>>& token, uint32_t gen, uint32_t uid,
                 PidlPtr abs, int size, bool thumbnails, bool linkOverlay, bool checkBin);
void PostTitleIconJob(int frameId, uint32_t folderGen, LPCITEMIDLIST folder, int size);
void PostInfoTipJob(int frameId, uint32_t folderGen, uint32_t uid, PidlPtr abs);

// Generic helpers: run a function on a worker thread (COM STA) / back on the UI thread.
void RunOnWorker(std::function<void()> fn, bool urgent = false);
void RunOnUi(std::function<void()> fn);
