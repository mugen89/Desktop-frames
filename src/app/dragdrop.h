// OLE drag & drop: frames accept drops by delegating to the shell's own drop targets
// (so copy/move/link, progress UI and undo behave exactly like Explorer) and act as drag sources.
// Desktop item frames take desktop icons in themselves: no file is moved, the frame just holds them
// (where they are dropped, when the frame keeps its icons in manual order).
// A tabbed frame also takes drops on the headers of its other tabs: the drop goes into that tab, and
// holding the mouse over a tab header for a moment opens that tab.
#pragma once
#include "common.h"

class Frame;

class FrameDropTarget final : public IDropTarget {
public:
    explicit FrameDropTarget(Frame* frame);
    void Detach() { m_frame = nullptr; }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    IFACEMETHODIMP DragEnter(IDataObject* data, DWORD keys, POINTL pt, DWORD* effect) override;
    IFACEMETHODIMP DragOver(DWORD keys, POINTL pt, DWORD* effect) override;
    IFACEMETHODIMP DragLeave() override;
    IFACEMETHODIMP Drop(IDataObject* data, DWORD keys, POINTL pt, DWORD* effect) override;

private:
    ~FrameDropTarget() = default;
    DWORD UpdateTarget(DWORD keys, POINTL pt, DWORD allowed);
    void ReleaseTarget();
    void Reset();                               // after a drop or when the drag leaves
    // The item under the mouse takes the drop (its shell target, kept in m_target)? An item that does
    // not (a document under a dragged file) counts as the background, as on the desktop.
    DWORD TryItem(Frame* f, int index, DWORD keys, POINTL pt, DWORD allowed);
    bool Rejected(const Frame* f, int index) const;
    Frame* TabUnder(POINT pt) const;            // another tab of this frame whose header is under the point
    void SpringLoad(Frame* tab);                // hovering over a tab header opens that tab after a moment

    LONG m_ref = 1;
    Frame* m_frame;
    ComPtr<IDataObject> m_data;
    ComPtr<IDropTarget> m_target;              // the shell's drop target for (m_targetFrame, m_targetIndex)
    int m_targetFrame = 0;                      // frame id (this frame or one of its tabs)
    int m_targetIndex = -2;
    ComPtr<IDropTargetHelper> m_helper;
    std::vector<std::wstring> m_deskItems;     // the drag carries desktop items only (their parsing names)
    bool m_own = false;                         // currently taking the drop ourselves (no shell target)
    int m_springTab = 0;                        // tab header under the mouse, and since when
    ULONGLONG m_springSince = 0;
    int m_rejFrame = 0, m_rejIndex = -2;        // the item that refused this drag last (not asked again)
};

class FrameDropSource final : public IDropSource {
public:
    // catchDesktop: a plain drop on an empty spot of the desktop is not handed to Explorer;
    // DroppedOnDesktop() then reports where it happened (desktop item frames put the icons there).
    FrameDropSource(bool rightButton, bool catchDesktop) : m_right(rightButton), m_catch(catchDesktop) {}
    bool DroppedOnDesktop(POINT& pt) const { pt = m_pt; return m_onDesktop; }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    IFACEMETHODIMP QueryContinueDrag(BOOL escape, DWORD keys) override;
    IFACEMETHODIMP GiveFeedback(DWORD effect) override;

private:
    ~FrameDropSource() = default;
    LONG m_ref = 1;
    bool m_right;
    bool m_catch;
    bool m_onDesktop = false;
    POINT m_pt{};
};
