#include "dragdrop.h"
#include "frame.h"
#include "desktop.h"
#include "shell.h"
#include "app.h"

// ---------------------------------------------------------------------------------------------
// FrameDropTarget
// ---------------------------------------------------------------------------------------------
FrameDropTarget::FrameDropTarget(Frame* frame) : m_frame(frame) {
    CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_helper));
}

IFACEMETHODIMP FrameDropTarget::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDropTarget) {
        *ppv = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) FrameDropTarget::AddRef() { return (ULONG)InterlockedIncrement(&m_ref); }

IFACEMETHODIMP_(ULONG) FrameDropTarget::Release() {
    const LONG r = InterlockedDecrement(&m_ref);
    if (r == 0) delete this;
    return (ULONG)r;
}

void FrameDropTarget::ReleaseTarget() {
    if (m_target) m_target->DragLeave();
    m_target.Reset();
    m_targetFrame = 0;
    m_targetIndex = -2;
}

void FrameDropTarget::Reset() {
    ReleaseTarget();
    if (m_frame) m_frame->OnDragLeaveFrame();
    m_data.Reset();
    m_deskItems.clear();
    m_own = false;
    m_springTab = 0;
    m_rejFrame = 0;
    m_rejIndex = -2;
}

Frame* FrameDropTarget::TabUnder(POINT pt) const {
    if (!m_frame || !m_frame->IsTabbed()) return nullptr;
    const int id = m_frame->TabIdAt(pt);
    return (id && id != m_frame->Id()) ? App::Get().FindFrame(id) : nullptr;
}

void FrameDropTarget::SpringLoad(Frame* tab) {
    const int id = tab && App::Get().Global().dragOpensTab ? tab->Id() : 0;   // (Settings → Tabs)
    const ULONGLONG now = GetTickCount64();
    if (id != m_springTab) {
        m_springTab = id;
        m_springSince = now;
        return;
    }
    if (id && now - m_springSince >= 700) {
        m_springTab = 0;
        Log(L"drop: opening tab %d (held over its header)", id);
        App::Get().SwitchTab(tab);   // this frame's window goes away; the drag carries on over the tab
    }
}

bool FrameDropTarget::Rejected(const Frame* f, int index) const {
    return f && index >= 0 && m_rejFrame == f->Id() && m_rejIndex == index;
}

DWORD FrameDropTarget::TryItem(Frame* f, int index, DWORD keys, POINTL pt, DWORD allowed) {
    if (Rejected(f, index)) return DROPEFFECT_NONE;
    DWORD effect = DROPEFFECT_NONE;
    if (m_target && m_targetFrame == f->Id() && m_targetIndex == index) {
        effect = allowed;
        if (FAILED(m_target->DragOver(keys, pt, &effect))) effect = DROPEFFECT_NONE;
    } else {
        ReleaseTarget();
        m_own = false;
        if (SUCCEEDED(f->GetDropTarget(index, m_target)) && m_target) {
            m_targetFrame = f->Id();
            m_targetIndex = index;
            effect = allowed;
            if (FAILED(m_target->DragEnter(m_data.Get(), keys, pt, &effect))) effect = DROPEFFECT_NONE;
        }
    }
    if (effect == DROPEFFECT_NONE) {   // it doesn't want this drag: remember that, the background gets it
        ReleaseTarget();
        m_rejFrame = f->Id();
        m_rejIndex = index;
    }
    return effect;
}

DWORD FrameDropTarget::UpdateTarget(DWORD keys, POINTL ptl, DWORD allowed) {
    if (!m_frame) return DROPEFFECT_NONE;
    const POINT pt{ptl.x, ptl.y};
    Frame* tab = TabUnder(pt);   // over another tab's header: the drop goes into that tab
    m_frame->SetDropTab(tab ? tab->Id() : 0);
    Frame* f = tab ? tab : m_frame;
    if (!f->AcceptsDrops()) {
        ReleaseTarget();
        m_own = false;
        m_frame->SetDropHighlight(-2);
        m_frame->SetInsertMark(-1);
        SpringLoad(tab);
        return DROPEFFECT_NONE;
    }
    int index = -1;
    if (!tab) {
        m_frame->DragAutoScroll(pt);
        index = m_frame->DropIndexAt(pt);
    }
    if (index >= 0) {   // over an item that takes drops (a folder, the Recycle Bin, a program, ...)
        const DWORD effect = TryItem(f, index, keys, ptl, allowed);
        if (effect != DROPEFFECT_NONE) {
            m_frame->SetInsertMark(-1);
            m_frame->SetDropHighlight(index);
            SpringLoad(tab);
            return effect;
        }
        index = -1;
    }
    const bool self = !tab && m_frame->IsDropOnSelf(index);
    if (self && m_deskItems.empty() && f->HasOwnFolder() && f->IsManualOrder()) {
        // Its own items dragged inside a frame with a folder of its own: they are arranged (manual order).
        if (m_target) ReleaseTarget();
        m_own = true;
        m_targetFrame = f->Id();
        m_targetIndex = -1;
        int at = -1;
        RECT mark{};
        const bool slot = m_frame->InsertSlotAt(pt, at, mark);
        m_frame->SetInsertMark(slot ? at : -1, mark);
        m_frame->SetDropHighlight(-2);
        SpringLoad(tab);
        return slot ? DROPEFFECT_MOVE : DROPEFFECT_NONE;
    }
    if (!m_deskItems.empty() && f->IsItemsView()) {
        // Desktop icons over a desktop item frame: the frame takes them in itself - in manual order where they are
        // dropped (desktop store: no file operation; own folder: the files move in after the drop); its own icons
        // dragged inside it change their order.
        if (m_target) ReleaseTarget();
        m_own = true;
        m_targetFrame = f->Id();
        m_targetIndex = -1;
        int at = -1;
        RECT mark{};
        const bool slot = !tab && m_frame->IsManualOrder() && m_frame->InsertSlotAt(pt, at, mark);
        const DWORD effect = self ? (slot ? DROPEFFECT_MOVE : DROPEFFECT_NONE)
                           : (allowed & DROPEFFECT_MOVE) ? DROPEFFECT_MOVE
                           : (allowed & DROPEFFECT_COPY) ? DROPEFFECT_COPY : (allowed & DROPEFFECT_LINK);
        m_frame->SetInsertMark(slot && effect != DROPEFFECT_NONE ? at : -1, mark);
        m_frame->SetDropHighlight(effect != DROPEFFECT_NONE && !self && !tab ? -1 : -2);
        SpringLoad(tab);
        return effect;
    }
    m_frame->SetInsertMark(-1);
    if (m_own) {   // (a drag that is no longer taken in by the frame itself)
        m_own = false;
        m_targetFrame = 0;
        m_targetIndex = -2;
    }
    // The background: the shell's drop target of the folder (or, for desktop item frames, the Desktop).
    DWORD effect = DROPEFFECT_NONE;
    if (self) {
        ReleaseTarget();
    } else if (!m_target || m_targetFrame != f->Id() || m_targetIndex != -1) {
        ReleaseTarget();
        if (SUCCEEDED(f->GetDropTarget(-1, m_target)) && m_target) {
            m_targetFrame = f->Id();
            m_targetIndex = -1;
            effect = allowed;
            if (FAILED(m_target->DragEnter(m_data.Get(), keys, ptl, &effect))) {
                ReleaseTarget();
                effect = DROPEFFECT_NONE;
            }
        }
    } else {
        effect = allowed;
        if (FAILED(m_target->DragOver(keys, ptl, &effect))) effect = DROPEFFECT_NONE;
    }
    m_frame->SetDropHighlight(!tab && m_target && effect != DROPEFFECT_NONE ? -1 : -2);
    if (!tab && !self && effect != DROPEFFECT_NONE && f->HasOwnFolder() && f->IsManualOrder()) {
        int at = -1;   // files from elsewhere land where they are dropped
        RECT mark{};
        if (m_frame->InsertSlotAt(pt, at, mark)) m_frame->SetInsertMark(at, mark);
    }
    SpringLoad(tab);   // last: it may switch tabs
    return effect;
}

IFACEMETHODIMP FrameDropTarget::DragEnter(IDataObject* data, DWORD keys, POINTL pt, DWORD* effect) {
    m_data = data;
    m_target.Reset();
    m_targetFrame = 0;
    m_targetIndex = -2;
    m_own = false;
    m_springTab = 0;
    m_rejFrame = 0;
    m_rejIndex = -2;
    m_deskItems.clear();
    if (m_frame && (m_frame->IsDesktopFrame() || m_frame->IsTabbed())) {   // (a tab may be a desktop item frame)
        std::vector<std::wstring> names = shell::ItemNamesFromData(data);
        if (!names.empty() && std::all_of(names.begin(), names.end(), [](const std::wstring& n) { return shell::IsDesktopItem(n); }))
            m_deskItems = std::move(names);
    }
    if (m_frame) m_frame->OnDragEnterFrame();
    const DWORD allowed = *effect;
    *effect = UpdateTarget(keys, pt, allowed);
    if (m_helper && m_frame) {
        POINT p{pt.x, pt.y};
        m_helper->DragEnter(m_frame->Hwnd(), data, &p, *effect);
    }
    return S_OK;
}

IFACEMETHODIMP FrameDropTarget::DragOver(DWORD keys, POINTL pt, DWORD* effect) {
    const DWORD allowed = *effect;
    *effect = UpdateTarget(keys, pt, allowed);
    if (m_helper) {
        POINT p{pt.x, pt.y};
        m_helper->DragOver(&p, *effect);
    }
    return S_OK;
}

IFACEMETHODIMP FrameDropTarget::DragLeave() {
    if (m_helper) m_helper->DragLeave();
    Reset();
    return S_OK;
}

IFACEMETHODIMP FrameDropTarget::Drop(IDataObject* data, DWORD keys, POINTL ptl, DWORD* effect) {
    const DWORD allowed = *effect;
    const POINT pt{ptl.x, ptl.y};
    Frame* tab = TabUnder(pt);
    Frame* f = tab ? tab : m_frame;
    const int tabId = tab ? tab->Id() : 0;
    // Do not re-run DragOver here (the mouse button is already up, which some shell targets
    // treat as "no effect"); just make sure the target under the cursor is the current one.
    if (f && f->AcceptsDrops()) {
        int index = tab ? -1 : m_frame->DropIndexAt(pt);
        if (index >= 0 && !(m_target && m_targetFrame == f->Id() && m_targetIndex == index) &&
            TryItem(f, index, keys | MK_LBUTTON, ptl, allowed) == DROPEFFECT_NONE)
            index = -1;   // that item doesn't want it: the background does
        const bool self = !tab && m_frame->IsDropOnSelf(index);
        if (index < 0 && self && m_deskItems.empty() && f->HasOwnFolder() && f->IsManualOrder()) {
            // A frame with a folder of its own: its items dragged inside it are arranged.
            ReleaseTarget();
            int at = -1;
            RECT mark{};
            const bool slot = m_frame->InsertSlotAt(pt, at, mark);
            Log(L"drop: own items of frame %d %s", f->Id(), slot ? L"rearranged" : L"(ignored)");
            if (slot) m_frame->ArrangeItems(m_frame->SelectedItemNames(), at);
            *effect = DROPEFFECT_NONE;
            if (m_helper) {
                POINT p{pt.x, pt.y};
                m_helper->Drop(data, &p, slot ? DROPEFFECT_MOVE : DROPEFFECT_NONE);
            }
            Reset();
            return S_OK;
        }
        if (index < 0 && !m_deskItems.empty() && f->IsItemsView()) {
            ReleaseTarget();
            int at = -1;
            RECT mark{};
            const bool slot = !tab && m_frame->IsManualOrder() && m_frame->InsertSlotAt(pt, at, mark);
            const std::vector<std::wstring> names = m_deskItems;
            Log(L"drop: %zu desktop item(s) into frame %d at %d%s", names.size(), f->Id(), slot ? at : -1,
                self ? (slot ? L" (rearranged)" : L" (own items, ignored)") : L"");
            if (self) {
                if (slot) m_frame->ArrangeItems(names, at);
            } else if (f->HasOwnFolder()) {
                App::Get().TakeIntoFolder(f, names, slot ? at : -1);   // the files move in after this drop returns
            } else {
                App::Get().AssignDesktopItems(f, names, slot ? at : -1);
            }
            // The source must not do anything: the files stay where they are (and nothing is deleted).
            *effect = DROPEFFECT_NONE;
            if (m_helper) {
                POINT p{pt.x, pt.y};
                m_helper->Drop(data, &p, self && !slot ? DROPEFFECT_NONE : DROPEFFECT_MOVE);
            }
            Reset();
            if (tabId)   // show the tab they went into
                if (Frame* t = App::Get().FindFrame(tabId)) App::Get().SwitchTab(t);
            return S_OK;
        }
        if (index < 0) {
            // Anything else dropped on a desktop item frame lands on the desktop (the shell moves or
            // copies it there) - and the frame keeps it. A frame with a folder of its own: in its folder, where
            // it was dropped.
            if (f->IsItemsView() && f->KeepsFilesOnDesktop()) f->ExpectDroppedFiles(data);
            else if (f->IsItemsView() && f->HasOwnFolder() && !self) {
                int at = -1;
                RECT mark{};
                const bool slot = !tab && m_frame->IsManualOrder() && m_frame->InsertSlotAt(pt, at, mark);
                f->ExpectFilesAt(data, slot ? at : -1);
            }
            if (self) {
                ReleaseTarget();
            } else if (!m_target || m_targetFrame != f->Id() || m_targetIndex != -1) {
                ReleaseTarget();
                if (SUCCEEDED(f->GetDropTarget(-1, m_target)) && m_target) {
                    DWORD e = allowed;
                    if (FAILED(m_target->DragEnter(m_data ? m_data.Get() : data, keys, ptl, &e)) || e == DROPEFFECT_NONE) {
                        m_target.Reset();
                    } else {
                        m_targetFrame = f->Id();
                        m_targetIndex = -1;
                    }
                }
            }
        }
    } else {
        ReleaseTarget();
    }
    DWORD result = DROPEFFECT_NONE;
    if (m_target) {
        result = allowed;
        const HRESULT hr = m_target->Drop(data, keys, ptl, &result);
        Log(L"drop: frame=%d target=%d keys=0x%lx allowed=0x%lx hr=0x%08lx effect=0x%lx", m_targetFrame, m_targetIndex, keys,
            allowed, (unsigned long)hr, result);
        if (FAILED(hr)) result = DROPEFFECT_NONE;
    }
    m_target.Reset();   // (dropped: no DragLeave)
    *effect = result;
    if (m_helper) {
        POINT p{pt.x, pt.y};
        m_helper->Drop(data, &p, result);
    }
    Reset();
    if (tabId && result != DROPEFFECT_NONE)
        if (Frame* t = App::Get().FindFrame(tabId)) App::Get().SwitchTab(t);
    return S_OK;
}

// ---------------------------------------------------------------------------------------------
// FrameDropSource
// ---------------------------------------------------------------------------------------------
IFACEMETHODIMP FrameDropSource::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDropSource) {
        *ppv = static_cast<IDropSource*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) FrameDropSource::AddRef() { return (ULONG)InterlockedIncrement(&m_ref); }

IFACEMETHODIMP_(ULONG) FrameDropSource::Release() {
    const LONG r = InterlockedDecrement(&m_ref);
    if (r == 0) delete this;
    return (ULONG)r;
}

IFACEMETHODIMP FrameDropSource::QueryContinueDrag(BOOL escape, DWORD keys) {
    if (escape) return DRAGDROP_S_CANCEL;
    const DWORD button = m_right ? MK_RBUTTON : MK_LBUTTON;
    const DWORD other = m_right ? MK_LBUTTON : MK_RBUTTON;
    if (keys & other) return DRAGDROP_S_CANCEL;
    if (!(keys & button)) {
        // Icons dragged out of a desktop item frame onto an empty spot of the desktop: the frame puts them
        // there itself. (With Ctrl/Shift/Alt, or onto a desktop icon, Explorer handles the drop as usual.)
        POINT pt{};
        if (m_catch && !(keys & (MK_CONTROL | MK_SHIFT | MK_ALT)) && GetCursorPos(&pt) && IsEmptyDesktopAt(pt)) {
            m_onDesktop = true;
            m_pt = pt;
            return DRAGDROP_S_CANCEL;
        }
        return DRAGDROP_S_DROP;
    }
    return S_OK;
}

IFACEMETHODIMP FrameDropSource::GiveFeedback(DWORD) { return DRAGDROP_S_USEDEFAULTCURSORS; }
