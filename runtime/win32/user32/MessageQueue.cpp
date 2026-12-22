// Description: Message loop, get/peek/dispatch message, send/post message APIs
#include "user32_internal.hpp"
#include "DialogSubclass.h"
#include "Common/IpcPerf.h"
#include <mutex>
#include <set>
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>
#include <mutex>
#include <map>
#include <atomic>

// Guest-posted (0,0) WM_MOUSEMOVE messages still pending dispatch. Real Windows
// sends WM_NCHITTEST/WM_SETCURSOR only for hardware mouse input, never for a
// posted move. Allegro's WM_SETCURSOR handler posts WM_MOUSEMOVE to itself, so
// synthesizing WM_SETCURSOR for that post makes a message ping-pong that keeps
// the window thread's PeekMessage loop from ever returning to
// MsgWaitForMultipleObjects, starving the DirectInput keyboard event.
namespace User32 {
static std::atomic<int> s_guestPostedMouseMoves{0};

// True if this dispatch is the guest's own posted move; consumes that marker.
static bool ConsumeGuestPostedMove(uint32_t msg, uint32_t wParam, uint32_t lParam) {
    if (msg != 0x0200 || wParam != 0 || lParam != 0) return false;
    int pending = s_guestPostedMouseMoves.load();
    while (pending > 0 &&
           !s_guestPostedMouseMoves.compare_exchange_weak(pending, pending - 1)) {}
    return pending > 0;
}

// Client and non-client mouse messages that USER32 precedes with
// WM_NCHITTEST and WM_SETCURSOR when they come from the mouse.
static bool IsHardwareMouseMessage(uint32_t msg) {
    return (msg >= 0x0200 && msg <= 0x020A) || (msg >= 0x00A0 && msg <= 0x00A3);
}

static void FireGetMessageHook(uint32_t msgAddr, bool removed) {
    if (!msgAddr) return;
    const uint32_t tid = GetCurrentThreadId();
    WindowHook hook{};
    {
        std::lock_guard<std::mutex> lock(s_hooksMutex);
        for (const auto& entry : s_hooks) {
            const auto& candidate = entry.second;
            if (candidate.hookType == 3 && candidate.hookFunc &&
                (candidate.threadId == 0 || candidate.threadId == tid) &&
                candidate.handle > hook.handle) hook = candidate;
        }
    }
    if (!hook.hookFunc) return;

    // A hook that peeks at the queue re-enters this call. Windows stops calling
    // hooks past a fixed nesting depth on the thread, so the recursion ends
    // instead of running the guest stack out.
    static thread_local int s_depth = 0;
    constexpr int kMaxHookDepth = 25;
    if (s_depth >= kMaxHookDepth) return;
    ++s_depth;
    guest::call(hook.hookFunc, {0, removed ? 1u : 0u, msgAddr});
    --s_depth;
}

// ============================================================
// QS_* wake-mask constants (Win32 docs: GetQueueStatus,
// MsgWaitForMultipleObjects).  Values match canonical Win32 headers.
// Used by GetMessage/PeekMessage/WaitMessage/MsgWaitForMultipleObjects/
// GetQueueStatus to describe what's pending in a thread's queue.
// Prefixed MQ_ to avoid collision with windows.h QS_* macros (which are
// defined as preprocessor macros and would otherwise redefine these).
constexpr uint32_t MQ_QS_KEY         = 0x0001;
constexpr uint32_t MQ_QS_MOUSEMOVE   = 0x0002;
constexpr uint32_t MQ_QS_MOUSEBUTTON = 0x0004;
constexpr uint32_t MQ_QS_MOUSE       = MQ_QS_MOUSEMOVE | MQ_QS_MOUSEBUTTON;
constexpr uint32_t MQ_QS_POSTMESSAGE = 0x0008;
constexpr uint32_t MQ_QS_TIMER       = 0x0010;
constexpr uint32_t MQ_QS_PAINT       = 0x0020;
constexpr uint32_t MQ_QS_SENDMESSAGE = 0x0040;
constexpr uint32_t MQ_QS_HOTKEY      = 0x0080;
constexpr uint32_t MQ_QS_INPUT       = MQ_QS_KEY | MQ_QS_MOUSE;
constexpr uint32_t MQ_QS_ALLEVENTS   = MQ_QS_INPUT | MQ_QS_POSTMESSAGE | MQ_QS_TIMER | MQ_QS_PAINT | MQ_QS_HOTKEY;
constexpr uint32_t MQ_QS_ALLINPUT    = MQ_QS_ALLEVENTS | MQ_QS_SENDMESSAGE;

// Per-thread "last seen" wake mask for GetQueueStatus lo-word semantics
// (reference: lo-word = types added since last GetQueueStatus/GetMessage/PeekMessage
// and still in queue).  Guarded by its own mutex to avoid nested-lock issues
// with s_msgQueueMutex.
static std::map<uint32_t, uint32_t> s_lastSeenWakeMask;
static std::mutex s_lastSeenWakeMutex;

// ============================================================

// Internal helper: walks parent chain to check if childHwnd descends from parentHwnd
static bool IsChildWindow(uint32_t parentHwnd, uint32_t childHwnd) {
    Desktop* desktop = GetDesktop();
    if (!desktop || parentHwnd == 0 || childHwnd == 0 || parentHwnd == childHwnd)
        return false;
    VirtualWindow* win = desktop->GetWindow(childHwnd);
    while (win && win->parentHandle != 0) {
        if (win->parentHandle == parentHwnd) return true;
        win = desktop->GetWindow(win->parentHandle);
    }
    return false;
}

// HWNDs are global on Windows, so a process may be handed another process's
// window as a number (a command line, shared memory). In a child process a
// handle with no local window is taken as one of the host desktop's windows.
static uint32_t ResolveForeignHwnd(uint32_t hwnd) {
    Desktop* d = s_desktop;
    if (!d || !d->IsRemote() || !hwnd || hwnd == 0x10001u || hwnd == 0xFFFFu || hwnd == 0xFFFFFFFFu ||
        Desktop::IsRemoteHwnd(hwnd) || d->GetWindow(hwnd))
        return hwnd;
    return hwnd | Desktop::kRemoteHwndTag;
}

bool IsDialogWindow(uint32_t hwnd) {
    return s_dialogFuncs.count(hwnd) != 0 ||
           (s_windowToClass.count(hwnd) &&
            s_windowClasses[s_windowToClass[hwnd]].isDialog);
}

uint32_t GetDialogProc(uint32_t hwnd) {
    auto it = s_dialogFuncs.find(hwnd);
    return (it != s_dialogFuncs.end()) ? it->second : 0;
}

// LB_*/CB_* carry guest string pointers and return indices, so posting them
// from inside a WndProc loses both (Unreal's subclassed WListBox LB_ADDSTRING).
// Whether WM_SETTEXT reaches guest code: a guest window procedure, or a dialog
// (its dialog procedure sees the message before DefDlgProc).

// Moves a single-selection list box's selection and caret to index as the list
// box class does: an owner-drawn list repaints only the items that change (caret
// off, old item deselected, new item selected, caret on), and the change is
// announced with EVENT_OBJECT_FOCUS and EVENT_OBJECT_SELECTION. A combo box's
// own list is not announced.
static void ListBoxSetSelection(uint32_t hwnd, int index) {
    Desktop* desktop = s_desktop;
    VirtualWindow* w = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!w) return;
    const int oldSel = w->listSelection;
    const int oldCaret = w->listCaretIndex;
    const bool focused = GetFocusedWindow() == hwnd;
    const bool ownerDraw = (w->style & 0x0030u /* LBS_OWNERDRAW* */) != 0;
    const bool caretMoves = oldCaret != index;
    if (ownerDraw && focused && caretMoves) {
        DrawOwnerDrawListItem(hwnd, oldCaret, 4 /* ODA_FOCUS */, 0);
        if (!(w = desktop->GetWindow(hwnd))) return;
    }
    w->listSelection = index;
    w->listCaretIndex = index;
    if (ownerDraw) {
        if (oldSel != index) {
            DrawOwnerDrawListItem(hwnd, oldSel, 2 /* ODA_SELECT */, 0);
            DrawOwnerDrawListItem(hwnd, index, 2 /* ODA_SELECT */,
                                  focused && !caretMoves ? 0x0010u /* ODS_FOCUS */ : 0u);
        }
        if (focused && caretMoves) DrawOwnerDrawListItem(hwnd, index, 4 /* ODA_FOCUS */, 0x0010u /* ODS_FOCUS */);
        if (!(w = desktop->GetWindow(hwnd))) return;
    }
    if (!(w->style & 0x8000u /* LBS_COMBOBOX */) && (oldSel != index || caretMoves)) {
        NotifyWinEvent(0x8005 /* EVENT_OBJECT_FOCUS */, (HWND)(uintptr_t)hwnd,
                                    -4 /* OBJID_CLIENT */, (uint32_t)index + 1);
        NotifyWinEvent(0x8006 /* EVENT_OBJECT_SELECTION */, (HWND)(uintptr_t)hwnd,
                                    -4 /* OBJID_CLIENT */, (uint32_t)index + 1);
    }
}

// A list box gaining or losing focus shows or hides the caret on its caret item
// (owner-drawn: ODA_FOCUS) and, with LBS_NOTIFY, tells its parent.
void ListBoxFocusChanged(uint32_t hwnd, bool gained) {
    Desktop* desktop = s_desktop;
    VirtualWindow* w = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!w) return;
    const int caret = w->listCaretIndex;
    const bool hasItem = caret >= 0 && caret < (int)w->listItems.size();
    if ((w->style & 0x0030u /* LBS_OWNERDRAW* */) && hasItem) {
        DrawOwnerDrawListItem(hwnd, caret, 4 /* ODA_FOCUS */, gained ? 0x0010u /* ODS_FOCUS */ : 0u);
        if (!(w = desktop->GetWindow(hwnd))) return;
    }
    if ((w->style & 0x0001u /* LBS_NOTIFY */) && w->parentHandle) {
        const uint32_t code = gained ? 4u /* LBN_SETFOCUS */ : 5u /* LBN_KILLFOCUS */;
        SendMessageA((void*)(uintptr_t)w->parentHandle, 0x0111 /* WM_COMMAND */,
                                  (code << 16) | (w->controlId & 0xFFFF), (int32_t)hwnd);
        if (!(w = desktop->GetWindow(hwnd))) return;
    }
    if (gained && hasItem && !(w->style & 0x8000u /* LBS_COMBOBOX */))
        NotifyWinEvent(0x8005 /* EVENT_OBJECT_FOCUS */, (HWND)(uintptr_t)hwnd,
                                    -4 /* OBJID_CLIENT */, (uint32_t)caret + 1);
}

static bool HasGuestTextHandler(uint32_t hwnd) {
    const uint32_t wndProc = GetWindowProc(hwnd);
    return (wndProc != 0 && wndProc < 0xF0000000u) || s_dialogFuncs.count(hwnd) != 0;
}

static bool MustSendSynchronously(uint32_t msg) {
    return msg == 0x0001 || msg == 0x0005 || msg == 0x000B || msg == 0x0013 || msg == 0x0081 || // WM_CREATE / WM_SIZE / WM_SETREDRAW / WM_QUERYOPEN / WM_NCCREATE
           msg == 0x000C || // WM_SETTEXT: the string lives only for the call
           msg == 0x007E || // WM_DISPLAYCHANGE: SetDisplayMode expects the window to process the new mode before returning
           msg == 0x0020 || // WM_SETCURSOR: DefWindowProc forwards child -> parent and checks TRUE return
           msg == 0x0024 || msg == 0x0083 || // WM_GETMINMAXINFO / WM_NCCALCSIZE: caller-owned layout buffers
           msg == 0x0021 || // WM_MOUSEACTIVATE: DefWindowProc forwards child -> parent and returns MA_*
           msg == 0x004E || // WM_NOTIFY: the NMHDR lives only for the call and the result matters
                            // (a tree view's NM_CLICK, posted, reached 3DMark after the click had moved on)
           msg == 0x0112 || // WM_SYSCOMMAND: DefWindowProc(WM_SYSCHAR) sends SC_KEYMENU synchronously
           msg == 0x0319 || // WM_APPCOMMAND: DefWindowProc(WM_NCXBUTTONUP) sends synchronously
           msg == 0x002B || msg == 0x002C || // WM_DRAWITEM / WM_MEASUREITEM: lParam and DC only live for the call
           (msg >= 0x0132 && msg <= 0x0138) || // WM_CTLCOLOR*: returns HBRUSH synchronously for painting
           msg == 0x0019 ||                    // WM_CTLCOLOR (the 3.x form): same, sent from a control's WM_PAINT
           (msg >= 0x0200 && msg <= 0x0209) || // forwarded mouse messages (e.g. parent -> CWMenuPopup before closing it)
           (msg >= 0x0220 && msg <= 0x0222) || msg == 0x0229 || // MDI creation and state
           (msg >= 0x0400 && msg <= 0x04FF) || // WM_USER..WM_USER+255 (incl. PSM_*, custom popups)
           (msg >= 0x0800 && msg <= 0x08FF) || // MCI_* / MCIWnd messages (e.g. 0x0804 MCI_CLOSE before open, 0x0806 MCI_PLAY)
           (msg >= 0x1100 && msg <= 0x1130) || // TVM_*: a tree view's parent queries it (TVM_HITTEST,
                                               // TVM_GETITEM...) from inside the control's own WM_NOTIFY
           (msg >= 0x1300 && msg <= 0x133F) || // TCM_*: TCN_SELCHANGE handlers ask the tab for
                                               // TCM_GETCURSEL/TCM_GETITEM to pick the page to show
           (msg >= 0x1200 && msg <= 0x121F) || // HDM_*: header notifications query the header back
           (msg >= 0x1000 && msg <= 0x10FF) || // LVM_*/DTM_*/MCM_*: same pattern for list views,
                                               // date pickers and month calendars
           (msg >= 0x00B0 && msg <= 0x00DA) || // EM_GETSEL..EM_GETIMESTATUS: caller pointers & sync queries
           (msg >= 0x0140 && msg <= 0x0166) || // CB_GETEDITSEL..CB_GETCOMBOBOXINFO
           (msg >= 0x0180 && msg <= 0x01B3) || // LB_ADDSTRING..LB_GETLISTBOXINFO
           msg == 0x03E0 || msg == 0x03E4;     // WM_DDE_INITIATE and its WM_DDE_ACK: the only sent DDE
                                               // messages. A client broadcasts the initiate from its own
                                               // window procedure and checks for the ack when the send
                                               // returns; a posted ack came too late, so setup programs
                                               // decided Program Manager was not running.
}

// Dialog messages in progress through a subclass. CallWindowProc with the
// dialog sentinel (the subclass chaining to the original dialog procedure)
// marks the innermost matching one: the dialog procedure and DefDlgProc have
// then already run, so the subclass's result is the answer, even 0.
std::vector<DialogSubclassCall> g_dialogSubclassCalls;

uint32_t CallDialogMessage(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    uint32_t subclassProc = GetWindowProc(hwnd);
    uint32_t dlgProc = GetDialogProc(hwnd);

    if (subclassProc) {
        g_dialogSubclassCalls.push_back({hwnd, msg, false});
        uint32_t result = guest::call(subclassProc, {hwnd, msg, wParam, lParam});
        const bool chained = !g_dialogSubclassCalls.empty() && g_dialogSubclassCalls.back().chained;
        if (!g_dialogSubclassCalls.empty()) g_dialogSubclassCalls.pop_back();
        // A second pass would repeat what the default already did: WM_NCCALCSIZE
        // took the frame off the client rect twice and cut the dialog short.
        if (result != 0 || chained) return result;
    }

    if (dlgProc && dlgProc != subclassProc) {
        uint32_t result = guest::call(dlgProc, {hwnd, msg, wParam, lParam});
        if (result != 0) {
            // DefDlgProc: a dialog proc's TRUE means "handled", and the message's answer
            // is in DWL_MSGRESULT, except for the messages whose return value is passed
            // through. Doom95's page answered PSN_KILLACTIVE with DWL_MSGRESULT=FALSE;
            // its raw TRUE read as "stay on this page" and OK never closed the sheet.
            const bool direct = msg == 0x0110 ||                    // WM_INITDIALOG
                                (msg >= 0x0132 && msg <= 0x0138) || // WM_CTLCOLOR*
                                msg == 0x0039 || msg == 0x002E ||   // WM_COMPAREITEM / WM_VKEYTOITEM
                                msg == 0x002F || msg == 0x0037;     // WM_CHARTOITEM / WM_QUERYDRAGICON
            return direct ? result : (uint32_t)GetWindowLongA((void*)(uintptr_t)hwnd, 0);
        }
    }

    return DefDlgProcA((HWND)(uintptr_t)hwnd, msg, wParam, lParam);
}

static void GetGuestScreenMousePos(int32_t& x, int32_t& y) {
    x = 0;
    y = 0;
    if (!s_desktop) return;

    x = s_desktop->GetMouseX();
    y = s_desktop->GetMouseY();
    s_desktop->MapHostToGuest(x, y, x, y);
}

static bool IsFocusOrMouseMessage(uint32_t msg) {
    switch (msg) {
        case 0x0006: // WM_ACTIVATE
        case 0x0007: // WM_SETFOCUS
        case 0x0008: // WM_KILLFOCUS
        case 0x001C: // WM_ACTIVATEAPP
        case 0x0020: // WM_SETCURSOR
        case 0x0215: // WM_CAPTURECHANGED
        case 0x0200: // WM_MOUSEMOVE
        case 0x0201: // WM_LBUTTONDOWN
        case 0x0202: // WM_LBUTTONUP
        case 0x0204: // WM_RBUTTONDOWN
        case 0x0205: // WM_RBUTTONUP
            return true;
        default:
            return false;
    }
}

static void LogGuestMsgEvent(const char* tag, uint32_t hwnd, uint32_t message, uint32_t wParam, uint32_t lParam, size_t queueSize = 0) {
    if (!IsFocusOrMouseMessage(message)) return;

    if (message == 0x0200) {
        static uint32_t s_lastMouseLogTick = 0;
        uint32_t now = SDL_GetTicks();
        if (now - s_lastMouseLogTick < 250) return;
        s_lastMouseLogTick = now;
    }

    int x = (int16_t)(lParam & 0xFFFF);
    int y = (int16_t)((lParam >> 16) & 0xFFFF);
    LOG_INFO << "[GuestMsg] " << tag
             << " hwnd=0x" << std::hex << hwnd
             << " msg=0x" << message
             << " wParam=0x" << wParam
             << " lParam=0x" << lParam
             << std::dec
             << " pos=(" << x << "," << y << ")"
             << " q=" << queueSize
             << " focus=0x" << std::hex << GetFocusedWindow()
             << " capture=0x" << GetCaptureWindow()
             << std::dec << std::endl;
}

// Dialog-template owner-draw buttons have no guest class, so the class-window
// scan below never sees them; look under each class window (dialogs included).
// Threads that have looked for WM_PAINT, i.e. run a message loop of their own.
static std::mutex s_paintPumpMutex;
static std::set<uint32_t> s_paintPumpThreads;

// WM_PAINT belongs to the thread that created the window. Skip windows whose
// owner is alive and pumps its own messages: Unreal's splash thread otherwise
// painted a wizard button the main thread was destroying (hWnd assert). Owners
// that never pump (Win9x games pumping on a second thread) keep the old
// any-thread behaviour.
static std::set<uint32_t> s_systemWorkerThreads;

void NoteSystemWorkerThread(uint32_t tid) {
    std::lock_guard<std::mutex> lock(s_paintPumpMutex);
    s_systemWorkerThreads.insert(tid);
}

static bool PaintBelongsToOtherThread(const VirtualWindow* win, uint32_t tid) {
    if (!win || win->ownerThreadId == 0 || win->ownerThreadId == tid) return false;
    uint32_t owner = win->ownerThreadId;
    {
        std::lock_guard<std::mutex> lock(s_paintPumpMutex);
        // A system DLL's worker (quartz's filter-graph thread) has a queue of its
        // own on Windows. Taking the game's messages there ran the game's window
        // procedure on that thread while the game thread waited on it: deadlock.
        if (s_systemWorkerThreads.count(tid)) return true;
        if (!s_paintPumpThreads.count(owner)) return false;
    }
    // MyGetCurrentThreadId maps engine thread handle h to FlGuestThreadId(h).
    const uint32_t ownerHandle = FlGuestThreadHandle(owner);
    if (!ownerHandle) return false;
    return guest::thread_active(ownerHandle);
}

static void NotePumpThread(uint32_t tid) {
    std::lock_guard<std::mutex> lock(s_paintPumpMutex);
    s_paintPumpThreads.insert(tid);
}

// Window messages are queued for any thread (threadId 0) so Win9x games that pump
// on a second thread still see them. When the window's creator runs its own
// message loop, only it may take them: Rune's splash thread sat in GetMessageA
// and ate most of the main thread's mouse clicks and key presses.
bool WindowMessageBelongsToOtherThread(uint32_t msgThreadId, uint32_t hwnd, uint32_t tid) {
    if (msgThreadId != 0 || hwnd == 0) return false;
    Desktop* desktop = GetDesktop();
    return desktop && PaintBelongsToOtherThread(desktop->GetWindow(hwnd), tid);
}

static uint32_t FindOwnerDrawButtonNeedingPaint(uint32_t tid = 0) {
    Desktop* desktop = GetDesktop();
    if (!desktop) return 0;
    for (const auto& kv : s_windowToClass) {
        VirtualWindow* parent = desktop->GetWindow(kv.first);
        if (!parent || !parent->visible) continue;
        std::vector<uint32_t> children = parent->children;
        for (uint32_t child : children) {
            VirtualWindow* win = desktop->GetWindow(child);
            if (win && win->parentHandle == kv.first &&
                IsWindowVisible((void*)(uintptr_t)child) &&
                win->needsRepaint && IsOwnerDrawButton(win) &&
                (tid == 0 || !PaintBelongsToOtherThread(win, tid))) {
                return child;
            }
        }
    }
    return 0;
}

// Find a window needing repaint.  Replaces the previous static-iterator
// version which was not thread-safe and could starve windows at the head of
// s_windowToClass.  Linear scan is O(n) but n is small (guest window count).
// Stage 2 will filter by owning thread once per-thread queues exist.
// The window whose WM_PAINT the thread would get now: dirty, visible, and not
// pumped by another live thread. QS_PAINT uses the same test, so a wait that
// reports paint pending always finds the WM_PAINT in PeekMessage (a dirty
// hidden window set QS_PAINT forever and win.c's wait_for_message spun).
static uint32_t FindPaintHWndForThread(uint32_t tid) {
    if (s_windowToClass.empty()) return 0;
    Desktop* desktop = GetDesktop();
    if (!desktop) return 0;
    for (const auto& kv : s_windowToClass) {
        uint32_t hwnd = kv.first;
        if (desktop->DoesWindowNeedRepaint(hwnd)) {
            // A hidden ancestor hides the window: Windows sends no WM_PAINT to
            // the MDI children of a frame that was never shown. A VCL app with
            // auto-created MDI children draws game state from their OnPaint
            // before that state exists, and only shows the frame once it does.
            VirtualWindow* win = desktop->GetWindow(hwnd);
            if (win && IsWindowVisible((void*)(uintptr_t)hwnd) &&
                !PaintBelongsToOtherThread(win, tid) && !desktop->IsCoveredFromAbove(hwnd)) return hwnd;
        }
    }
    return FindOwnerDrawButtonNeedingPaint(tid);
}

static uint32_t GetNextPaintHWndForThread(uint32_t tid) {
    {
        std::lock_guard<std::mutex> lock(s_paintPumpMutex);
        s_paintPumpThreads.insert(tid);
    }
    DestroyWindowsOfExitedThreads();
    return FindPaintHWndForThread(tid);
}

void DispatchPendingPaintsForCurrentThread() {
    if (!s_desktop) return;
    const uint32_t tid = GetCurrentThreadId();
    std::set<uint32_t> painted; // each window once per call, so one that never validates can't spin
    for (;;) {
        const uint32_t hwnd = GetNextPaintHWndForThread(tid);
        if (!hwnd || !painted.insert(hwnd).second) break;
        LOG_INFO << "[User32] Modal loop WM_PAINT hwnd=0x" << std::hex << hwnd << std::dec << std::endl;
        SendMessageA((void*)(uintptr_t)hwnd, 0x000F, 0, 0);
    }
}

// Compute the QS_* wake mask for a thread by scanning the shared queue,
// timers, and dirty windows.  Per the Win32 docs for GetQueueStatus and
// queued messages: WM_PAINT and WM_TIMER are "in the queue" in the QS
// sense even though they're synthesized rather than stored.  Win9x shared
// queue: messages with threadId==0 are visible to all threads.
uint32_t ComputeThreadWakeMask(uint32_t tid) {
    uint32_t mask = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
        for (const auto& msg : s_msgQueue) {
            if (msg.threadId != 0 && msg.threadId != tid) continue;
            if (WindowMessageBelongsToOtherThread(msg.threadId, msg.hwnd, tid)) continue;
            uint32_t m = msg.message;
            if (m == 0x0100 || m == 0x0101 || m == 0x0104 || m == 0x0105)
                mask |= QS_KEY;
            else if (m == 0x0200)
                mask |= QS_MOUSEMOVE;
            else if (m >= 0x0201 && m <= 0x020A)
                mask |= QS_MOUSEBUTTON;
            else  // a posted message; Windows reports it as both (COM's modal loop waits on QS_ALLPOSTMESSAGE)
                mask |= QS_POSTMESSAGE | 0x0100 /* QS_ALLPOSTMESSAGE */;
        }
    }
    {
        std::lock_guard<std::recursive_mutex> lock(s_timerMutex);
        for (const auto& t : s_timers) {
            if (!t.pendingMessage) continue;
            if (WindowMessageBelongsToOtherThread(0, t.windowHandle, tid)) continue;
            mask |= QS_TIMER;
            break;
        }
    }
    if (FindPaintHWndForThread(tid)) mask |= QS_PAINT;
    if (HasIncomingSentMessages(tid)) mask |= 0x0040; // QS_SENDMESSAGE
    return mask;
}

// Try to synthesize a WM_TIMER for the current thread.  Per
// the Win32 docs on queued messages, WM_TIMER never enters the queue —
// it's synthesized only when no other messages are pending.  Returns true
// and writes the MSG if a pending timer matches the filters; false otherwise.
// `remove` mirrors PM_REMOVE (clears pendingMessage) vs PM_NOREMOVE.
static bool SynthesizeTimerMessage(void* lpMsg,
                                   bool filterByHwnd, uint32_t targetHwnd,
                                   bool threadMsgOnly,
                                   uint32_t wMsgFilterMin, uint32_t wMsgFilterMax,
                                   bool remove) {
    if (!lpMsg) return false;
    uint32_t tid = GetCurrentThreadId();
    std::lock_guard<std::recursive_mutex> lock(s_timerMutex);
    for (auto& timer : s_timers) {
        if (!timer.pendingMessage) continue;
        if (WindowMessageBelongsToOtherThread(0, timer.windowHandle, tid)) continue;
        if (threadMsgOnly) continue;  // WM_TIMER always has a hwnd, never a thread msg
        if (filterByHwnd) {
            if (timer.windowHandle != targetHwnd &&
                !IsChildWindow(targetHwnd, timer.windowHandle))
                continue;
        }
        if ((wMsgFilterMin != 0 || wMsgFilterMax != 0) &&
            (0x0113 < wMsgFilterMin || 0x0113 > wMsgFilterMax))
            continue;
        uint64_t msgAddr = (uint64_t)(uintptr_t)lpMsg;
        guest::wr32(msgAddr + 0,  timer.windowHandle);
        guest::wr32(msgAddr + 4,  0x0113);  // WM_TIMER
        guest::wr32(msgAddr + 8,  timer.id);
        guest::wr32(msgAddr + 12, timer.timerFunc);
        guest::wr32(msgAddr + 16, GetGuestTickCount());
        int32_t ptX = 0, ptY = 0;
        GetGuestScreenMousePos(ptX, ptY);
        guest::wr32(msgAddr + 20, (uint32_t)ptX);
        guest::wr32(msgAddr + 24, (uint32_t)ptY);
        if (remove) timer.pendingMessage = false;
        LOG_INFO << "[Timer] Synth WM_TIMER id=" << timer.id
                 << " hwnd=0x" << std::hex << timer.windowHandle
                 << " remove=" << remove << std::dec << std::endl;
        return true;
    }
    return false;
}

// Update the per-thread "last seen" wake mask.  Called at the top of
// GetMessage/PeekMessage/GetQueueStatus so the lo-word of the next
// GetQueueStatus return reflects only newly-arrived types.
static void UpdateLastSeenWakeMask(uint32_t tid) {
    std::lock_guard<std::mutex> lock(s_lastSeenWakeMutex);
    s_lastSeenWakeMask[tid] = ComputeThreadWakeMask(tid);
}

bool HasPendingMessagesForCurrentThread() {
    return HasPendingMessagesForThread(GetCurrentThreadId());
}

bool HasPendingMessagesForThread(uint32_t tid) {
    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    for (auto& msg : s_msgQueue) {
        if ((msg.threadId == 0 || msg.threadId == tid) &&
            !WindowMessageBelongsToOtherThread(msg.threadId, msg.hwnd, tid))
            return true;
    }
    return false;
}

int GetMessageA(void* lpMsg, HWND hWnd, uint32_t wMsgFilterMin, uint32_t wMsgFilterMax) {
    SentTrapScope sentScope;
    if (DeliverSentMessages(sentScope, {"user32.dll", "GetMessageA", (void*)GetMessageA, 4})) return 1;
    // Build hWnd filter set: if hWnd is non-NULL, only return messages for that
    // window or its children. hWnd == HWND(-1) means thread messages (hwnd==NULL).
    uint32_t targetHwnd = 0;
    bool filterByHwnd = false;
    bool threadMsgOnly = false;
    if (hWnd != NULL) {
        uint32_t hw = (uint32_t)(uintptr_t)hWnd;
        if (hw == 0xFFFFFFFF || hw == 0xFFFF || hw == 1) {
            threadMsgOnly = true;
        } else {
            if (!IsWindow(hWnd)) {
                // A pending WM_QUIT still ends a loop that filters on a window
                // destroyed while handling the message before it.
                GuestMsg quit{};
                bool haveQuit = false;
                {
                    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
                    const uint32_t tid = GetCurrentThreadId();
                    auto it = std::find_if(s_msgQueue.begin(), s_msgQueue.end(), [&](const GuestMsg& q) {
                        return q.postedQuit && (q.threadId == 0 || q.threadId == tid);
                    });
                    if (it != s_msgQueue.end()) {
                        quit = *it;
                        s_msgQueue.erase(it);
                        haveQuit = true;
                    }
                }
                if (haveQuit && lpMsg) {
                    const uint32_t a = (uint32_t)(uintptr_t)lpMsg;
                    guest::wr32(a + 0, 0);
                    guest::wr32(a + 4, 0x0012);
                    guest::wr32(a + 8, quit.wParam);
                    guest::wr32(a + 12, quit.lParam);
                    guest::wr32(a + 16, quit.dwTime);
                    guest::wr32(a + 20, (uint32_t)quit.pt_x);
                    guest::wr32(a + 24, (uint32_t)quit.pt_y);
                    return 0;
                }
                guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
                return -1;
            }
            targetHwnd = hw;
            filterByHwnd = true;
        }
    }

    // ── threadId filter ──────────────────────────────────────────────────
    // CRITICAL: Messages posted to a specific thread (e.g. window owner)
    // must NOT be visible to other threads. Without this filter, GetMessage
    // on thread A can consume messages meant for thread B, causing:
    //   - Lost window messages (WM_PAINT, WM_SIZE, timer expirations)
    //   - Cross-thread message corruption in Allegro/AGS message loops
    //   - Deadlocks when one thread waits for a message another already ate
    // Do NOT remove this filter — see commit 74df840 fallout.
    auto messagePassesFilter = [&](const GuestMsg& msg) -> bool {
        uint32_t currentThreadId = GetCurrentThreadId();
        if (msg.threadId != 0 && msg.threadId != currentThreadId)
            return false;
        if (WindowMessageBelongsToOtherThread(msg.threadId, msg.hwnd, currentThreadId))
            return false;
        // A posted WM_QUIT comes back whatever window or range is asked for.
        if (msg.postedQuit) return true;
        // hWnd filter: -1 means only hwnd==NULL messages
        if (threadMsgOnly && msg.hwnd != 0)
            return false;
        if (filterByHwnd) {
            // Match target window or its children
            if (msg.hwnd != targetHwnd && !IsChildWindow(targetHwnd, msg.hwnd))
                return false;
        }
        // Message range filter (inclusive, 0/0 means no filter)
        if (wMsgFilterMin != 0 || wMsgFilterMax != 0) {
            if (msg.message < wMsgFilterMin || msg.message > wMsgFilterMax)
                return false;
        }
        return true;
    };

    auto findQueuedMessageForCurrentThread = [&]() {
        auto ordinary = std::find_if(s_msgQueue.begin(), s_msgQueue.end(), [&](const GuestMsg& msg) {
            return !msg.postedQuit && messagePassesFilter(msg);
        });
        return ordinary != s_msgQueue.end() ? ordinary :
            std::find_if(s_msgQueue.begin(), s_msgQueue.end(), messagePassesFilter);
    };

    // Some games block on GetMessage and never call PeekMessage.
    // Pump host events here so keyboard state continues to advance.
    if (GetInstance()) {
        PumpSDLEvents();
    }

    // Process Timers (advances lastTick, sets pendingMessage when due).
    ProcessTimers();

    // Refresh per-thread wake mask so GetQueueStatus lo-word is correct.
    UpdateLastSeenWakeMask(GetCurrentThreadId());
    NotePumpThread(GetCurrentThreadId());
    EnsureThreadKeyState(GetCurrentThreadId());

    // ── 1. Pop a real queued message (highest priority) ───────────────
    bool popped = false;
    GuestMsg m;
    {
        std::unique_lock<std::recursive_mutex> lock(s_msgQueueMutex);
        auto msgIt = findQueuedMessageForCurrentThread();
        if (msgIt != s_msgQueue.end()) {
            m = *msgIt;
            bool eraseIt = true;
            if (m.message == 0x0100 || m.message == 0x0101 || m.message == 0x0104 || m.message == 0x0105) {
                bool isRepeat = (m.message == 0x0100 || m.message == 0x0104) && ((m.lParam & (1u << 30)) != 0);
                int hookRes = 0;
                if (!isRepeat) {
                    lock.unlock();
                    hookRes = FireKeyboardHook(0, m.wParam, m.lParam);
                    lock.lock();
                    // Re-evaluate msgIt because s_msgQueue might have changed!
                    msgIt = findQueuedMessageForCurrentThread();
                    if (msgIt == s_msgQueue.end() || msgIt->message != m.message || msgIt->lParam != m.lParam) {
                        // Defer and yield to retry
                        {
                            guest::defer_return();
                            guest::yield_thread();
                        }
                        return 1;
                    }
                }
                if (hookRes != 0) {
                    s_msgQueue.erase(msgIt);
                    eraseIt = false;
                }
            } else if (!m.guestPosted && m.message >= 0x0200 && m.message <= 0x020D) {
                lock.unlock();
                int hookRes = FireMouseHook(0 /*HC_ACTION*/, m.message, m.hwnd, m.pt_x, m.pt_y);
                lock.lock();
                msgIt = findQueuedMessageForCurrentThread();
                if (msgIt == s_msgQueue.end() || msgIt->message != m.message || msgIt->lParam != m.lParam) {
                    {
                        guest::defer_return();
                        guest::yield_thread();
                    }
                    return 1;
                }
                if (hookRes != 0) {
                    s_msgQueue.erase(msgIt);
                    eraseIt = false;
                }
            }
            if (eraseIt) {
                LOG_INFO << "[GetMessage] Queue size before pop: " << s_msgQueue.size()
                         << " threadHandle=" << (guest::current_thread_handle())
                         << " threadId=" << GetCurrentThreadId() << std::endl;
                s_msgQueue.erase(msgIt);
                LOG_INFO << "[GetMessage] Queue size after pop: " << s_msgQueue.size() << std::endl;
                LogGuestMsgEvent("GetMessage pop", m.hwnd, m.message, m.wParam, m.lParam, s_msgQueue.size());
                UpdateThreadKeyStateOnDequeue(GetCurrentThreadId(), m);
                popped = true;
            }
        }
    }

    if (popped) {
        if (lpMsg) {
            uint64_t msgAddr = (uint64_t)(uintptr_t)lpMsg;
            guest::wr32(msgAddr + 0, m.hwnd);
            guest::wr32(msgAddr + 4, m.message);
            guest::wr32(msgAddr + 8, m.wParam);
            guest::wr32(msgAddr + 12, m.lParam);
            guest::wr32(msgAddr + 16, m.dwTime);
            guest::wr32(msgAddr + 20, (uint32_t)m.pt_x);
            guest::wr32(msgAddr + 24, (uint32_t)m.pt_y);
            s_lastMessageTime = m.dwTime;
            s_lastMessagePosX = m.pt_x;
            s_lastMessagePosY = m.pt_y;
            FireGetMessageHook((uint32_t)msgAddr, true);
            return guest::rd32(msgAddr + 4) != 0x0012; // WM_QUIT returns 0
        }
        return 1;
    }

    // ── 2. No queued message — synthesize WM_TIMER (never queued, per
    //        the Win32 docs on queued messages).  Only when queue empty.
    if (SynthesizeTimerMessage(lpMsg, filterByHwnd, targetHwnd, threadMsgOnly,
                               wMsgFilterMin, wMsgFilterMax, /*remove=*/true)) {
        FireGetMessageHook((uint32_t)(uintptr_t)lpMsg, true);
        return 1;
    }

    // ── 3. No timer — synthesize WM_PAINT for a dirty window.  WM_PAINT
    //        is also synthesized (not queued) and only when nothing else
    //        is pending.  Coalesced by Desktop's single dirty flag.
    //        Like any message it must pass the caller's filter range.
    if (lpMsg && s_desktop &&
        ((wMsgFilterMin == 0 && wMsgFilterMax == 0) ||
         (wMsgFilterMin <= 0x000F && 0x000F <= wMsgFilterMax))) {
        uint32_t paintHwnd = GetNextPaintHWndForThread(GetCurrentThreadId());
        if (hWnd != NULL && (uint32_t)(uintptr_t)hWnd != 0) {
            paintHwnd = (uint32_t)(uintptr_t)hWnd;
        }
        if (paintHwnd != 0 && IsWindowVisible((void*)(uintptr_t)paintHwnd) &&
            s_desktop->DoesWindowNeedRepaint(paintHwnd) &&
            !s_desktop->IsCoveredFromAbove(paintHwnd)) {
            uint64_t msgAddr = (uint64_t)(uintptr_t)lpMsg;
            guest::wr32(msgAddr + 0, paintHwnd);
            guest::wr32(msgAddr + 4, 0x000F);  // WM_PAINT
            guest::wr32(msgAddr + 8, 0);
            guest::wr32(msgAddr + 12, 0);
            guest::wr32(msgAddr + 16, GetGuestTickCount());
            int32_t ptX = 0, ptY = 0;
            GetGuestScreenMousePos(ptX, ptY);
            guest::wr32(msgAddr + 20, (uint32_t)ptX);
            guest::wr32(msgAddr + 24, (uint32_t)ptY);
            LOG_INFO << "[GetMessage] Synth WM_PAINT hwnd=0x" << std::hex << paintHwnd << std::dec << std::endl;
            FireGetMessageHook((uint32_t)msgAddr, true);
            return 1;
        }
    }

    // ── 4. Nothing to return — block. ─────────────────────────────────
    // Per the Win32 docs for GetMessage: GetMessage blocks until a
    // message is available.  The previous implementation returned a
    // zeroed MSG with ret=1 (the "fake message" hack), which caused the
    // guest to dispatch garbage (hwnd=0, msg=0) and made any YieldThread
    // timing tweak break games — the root of the reported fragility.
    //
    // Two modes:
    //  (a) presentOnGetMessage override: present a frame and return a
    //      zeroed MSG so a game's idle loop body can run. Pace the empty
    //      path so it cannot become a hot trap loop.
    //  (b) default: briefly block the guest thread, then re-pump.
    //      Never return a fake message.  The guest stays
    //      blocked in GetMessage (correct) until real input/timer/paint
    //      arrives.  A short timed block lets other guest threads run and
    //      avoids a tight trap/retry loop with a single guest thread.
    if (GetInstance()) {
        const auto& gs = GetInstance()->GetGameSettings();
        if (gs.presentOnGetMessage) {
            if (DDraw::CooperativeWindow() != 0) {
                s_presentAllowedByGameOverride = true;
                DDraw::RenderDirectDrawFrame();
                s_presentAllowedByGameOverride = false;
            }
            if (lpMsg) {
                uint64_t msgAddr = (uint64_t)(uintptr_t)lpMsg;
                guest::wr32(msgAddr + 0, 0);
                guest::wr32(msgAddr + 4, 0);
                guest::wr32(msgAddr + 8, 0);
                guest::wr32(msgAddr + 12, 0);
                guest::wr32(msgAddr + 16, GetGuestTickCount());
                guest::wr32(msgAddr + 20, 0);
                guest::wr32(msgAddr + 24, 0);
            }
            guest::block_current_thread(16);
            return 1;
        }
    }

    // Default blocking path: defer and retry after a short host wait.
    {
        guest::defer_return();
        guest::block_current_thread(2);
    }
    return 1;
}

bool HostModalGetMessage(uint32_t msgAddr, bool* quit) {
    if (quit) *quit = false;
    if (!msgAddr) return false;
    // Claims the enclosing API's trap so GetMessage below won't redirect it;
    // what other threads sent is delivered here in the host.
    SentTrapScope sentScope;
    DeliverSentMessagesInline();
    // MyGetMessageA's blocking path defers the API trap's return so the guest
    // re-issues GetMessage, and leaves lpMsg untouched. A host modal loop has
    // no guest call to re-issue: without undoing the deferral it would
    // redispatch the previous message forever, and the outer API (e.g.
    // DialogBoxParamA) would be re-executed when it finally returns.
    guest::wr32(msgAddr + 0, 0);
    guest::wr32(msgAddr + 4, 0);
    int ret = GetMessageA((void*)(uintptr_t)msgAddr, 0, 0, 0);
    if (guest::consume_deferred_return()) {
        if (!guest::service_other_threads()) {
            SDL_Delay(1);
        }
        return false;
    }
    if (ret == 0) { // WM_QUIT
        if (quit) *quit = true;
        return false;
    }
    // presentOnGetMessage idle path returns a zeroed MSG.
    return guest::rd32(msgAddr + 0) != 0 || guest::rd32(msgAddr + 4) != 0;
}

int GetMessageW(void* lpMsg, HWND hWnd, uint32_t wMsgFilterMin, uint32_t wMsgFilterMax) {
    SentTrapScope sentScope;
    if (DeliverSentMessages(sentScope, {"user32.dll", "GetMessageW", (void*)GetMessageW, 4})) return 1;
    return GetMessageA(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax);
}

// TimeDate.cpp: rests the host thread during a busy-poll streak.
void ThrottleBusyPoll();

int PeekMessageA(void* lpMsg, HWND hWnd, uint32_t wMsgFilterMin, 
    uint32_t wMsgFilterMax, uint32_t wRemoveMsg) {
    SentTrapScope sentScope;
    if (DeliverSentMessages(sentScope, {"user32.dll", "PeekMessageA", (void*)PeekMessageA, 5})) return 0;
    const uint32_t qsFlags = (wRemoveMsg >> 16) & 0xFFFFu;
    if (qsFlags == 0x0040u) return 0; // PM_QS_SENDMESSAGE only (already delivered above)
    // Build hWnd filter set (same logic as GetMessageA)
    uint32_t targetHwnd = 0;
    bool filterByHwnd = false;
    bool threadMsgOnly = false;
    if (hWnd != NULL) {
        uint32_t hw = (uint32_t)(uintptr_t)hWnd;
        if (hw == 0xFFFFFFFF || hw == 0xFFFF || hw == 1) {
            threadMsgOnly = true;
        } else {
            if (!IsWindow(hWnd)) {
                guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
                return 0;
            }
            targetHwnd = hw;
            filterByHwnd = true;
        }
    }

    // ── threadId filter (same as GetMessageA above) ────────────────────
    // CRITICAL: Do NOT remove. Prevents cross-thread message stealing.
    auto messagePassesFilter = [&](const GuestMsg& msg) -> bool {
        uint32_t currentThreadId = GetCurrentThreadId();
        if (msg.threadId != 0 && msg.threadId != currentThreadId)
            return false;
        if (WindowMessageBelongsToOtherThread(msg.threadId, msg.hwnd, currentThreadId))
            return false;
        // A posted WM_QUIT comes back whatever window or range is asked for.
        if (msg.postedQuit) return true;
        if (threadMsgOnly && msg.hwnd != 0)
            return false;
        if (filterByHwnd) {
            if (msg.hwnd != targetHwnd && !IsChildWindow(targetHwnd, msg.hwnd))
                return false;
        }
        if (wMsgFilterMin != 0 || wMsgFilterMax != 0) {
            if (msg.message < wMsgFilterMin || msg.message > wMsgFilterMax)
                return false;
        }
        if (qsFlags != 0) {
            const uint32_t m = msg.message;
            if (m == 0x000F) {
                if (!(qsFlags & 0x0020u /* QS_PAINT */)) return false;
            } else if (m == 0x0113) {
                if (!(qsFlags & 0x0010u /* QS_TIMER */)) return false;
            } else if (m == 0x0100 || m == 0x0101 || m == 0x0104 || m == 0x0105) {
                if (!(qsFlags & 0x0001u /* QS_KEY */)) return false;
            } else if (m == 0x0200) {
                if (!(qsFlags & 0x0002u /* QS_MOUSEMOVE */)) return false;
            } else if (m >= 0x0201 && m <= 0x020A) {
                if (!(qsFlags & 0x0004u /* QS_MOUSEBUTTON */)) return false;
            } else {
                if (!(qsFlags & 0x0108u /* QS_POSTMESSAGE | QS_ALLPOSTMESSAGE */)) return false;
            }
        }
        return true;
    };

    auto findQueuedMessageForCurrentThread = [&]() {
        auto ordinary = std::find_if(s_msgQueue.begin(), s_msgQueue.end(), [&](const GuestMsg& msg) {
            return !msg.postedQuit && messagePassesFilter(msg);
        });
        return ordinary != s_msgQueue.end() ? ordinary :
            std::find_if(s_msgQueue.begin(), s_msgQueue.end(), messagePassesFilter);
    };
    
    EnsureThreadKeyState(GetCurrentThreadId());

    // Ensure the app thinks it is activated (important for PeekMessage loops)
    EnsureActivationMessages();

    // Process Timers
    ProcessTimers();
    CheckTrackMouseEventForThread(GetCurrentThreadId());

    // Refresh per-thread wake mask so GetQueueStatus lo-word is correct.
    UpdateLastSeenWakeMask(GetCurrentThreadId());
    NotePumpThread(GetCurrentThreadId());
    EnsureThreadKeyState(GetCurrentThreadId());

    // Only synthesize WM_PAINT when the posted message queue is empty.
    // Real Windows does not let WM_PAINT jump ahead of posted messages like WM_SIZE/WM_SHOWWINDOW.
    // Also: delay PumpSDLEvents until queue is empty, so existing posted messages
    // drain first without refilling. Otherwise the idle render path (after PeekMessage
    // returns 0) is starved — critical for games like Daytona USA.
    bool queueEmpty = false;
    {
        std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
        queueEmpty = findQueuedMessageForCurrentThread() == s_msgQueue.end();
    }
    if (queueEmpty) {
        // Pump SDL events now that the posted queue is drained.
        // This matches real Windows: posted messages are processed before
        // new input is pumped, allowing the idle render path to be reached.
        if (GetInstance()) {
            PumpSDLEvents();
        }
        // Re-check queue after pumping (SDL events may have added messages)
        {
            std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
            queueEmpty = findQueuedMessageForCurrentThread() == s_msgQueue.end();
        }
    }
    // WM_PAINT obeys the message filter like any other message. Exile flushes
    // input with PeekMessage(0x100..0x108 / 0x200..0x209, PM_REMOVE) loops; an
    // unfiltered WM_PAINT either got swallowed there (its start menu never
    // drew) or, left pending, kept the flush loop spinning forever.
    const bool paintPassesFilter = ((wMsgFilterMin == 0 && wMsgFilterMax == 0) ||
                                    (wMsgFilterMin <= 0x000F && 0x000F <= wMsgFilterMax)) &&
                                   (qsFlags == 0 || (qsFlags & 0x0020u /* QS_PAINT */));
    if (lpMsg && queueEmpty && paintPassesFilter) {
        uint32_t paintHwnd = GetNextPaintHWndForThread(GetCurrentThreadId());
        if (hWnd != NULL && (uint32_t)(uintptr_t)hWnd != 0) {
            paintHwnd = (uint32_t)(uintptr_t)hWnd;
        }

        // Generate paint when a visible window actually needs repaint
        VirtualWindow* pw = (paintHwnd != 0 && s_desktop) ? s_desktop->GetWindow(paintHwnd) : nullptr;
        if (pw && IsWindowVisible((void*)(uintptr_t)paintHwnd) &&
            s_desktop->DoesWindowNeedRepaint(paintHwnd) &&
            !s_desktop->IsCoveredFromAbove(paintHwnd)) {
            // PeekMessage never removes WM_PAINT, PM_REMOVE or not: the window
            // stays invalid until it is validated (BeginPaint/EndPaint,
            // ValidateRect), which DispatchMessage does below for the paint
            // we hand out. Exile's splash loop peeks with PM_REMOVE without
            // dispatching; validating here lost the paint that draws its
            // start menu, leaving the splash picture on screen.

            uint8_t* ptr = guest::ptr((uint64_t)(uintptr_t)lpMsg);
            if (ptr) {
                struct MSG32 {
                    uint32_t hwnd, message, wParam, lParam, dwTime;
                    int32_t pt_x, pt_y;
                };
                MSG32* m = (MSG32*)ptr;
                m->hwnd = paintHwnd;
                m->message = 0x000F; // WM_PAINT
                m->wParam = 0;
                m->lParam = 0;
                m->dwTime = GetGuestTickCount();
                m->pt_x = 0;
                m->pt_y = 0;
                LOG_INFO << "[PeekMessage] Synthesizing WM_PAINT for hwnd=0x" << std::hex << paintHwnd << std::dec << std::endl;
                FireGetMessageHook((uint32_t)(uintptr_t)lpMsg, (wRemoveMsg & 1) != 0);
                return 1;
            }
        }
    }
    
    // Check message queue
    bool foundMsg = false;
    GuestMsg msg;
    bool shouldRecurse = false;
    {
        std::unique_lock<std::recursive_mutex> lock(s_msgQueueMutex);
        auto msgIt = findQueuedMessageForCurrentThread();
        if (msgIt != s_msgQueue.end() && lpMsg) {
            msg = *msgIt;
            bool eraseIt = false;
            const int hookCode = (wRemoveMsg & 1) ? 0 /*HC_ACTION*/ : 3 /*HC_NOREMOVE*/;
            if (msg.message == 0x0100 || msg.message == 0x0101 || msg.message == 0x0104 || msg.message == 0x0105) {
                bool isRepeat = (msg.message == 0x0100 || msg.message == 0x0104) && ((msg.lParam & (1u << 30)) != 0);
                int hookRes = 0;
                if (!isRepeat) {
                    lock.unlock();
                    hookRes = FireKeyboardHook(hookCode, msg.wParam, msg.lParam);
                    lock.lock();
                    // Re-evaluate msgIt
                    msgIt = findQueuedMessageForCurrentThread();
                    if (msgIt == s_msgQueue.end() || msgIt->message != msg.message || msgIt->lParam != msg.lParam) {
                        return PeekMessageA(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
                    }
                }
                if (hookRes != 0) {
                    s_msgQueue.erase(msgIt);
                    shouldRecurse = true;
                }
            } else if (!msg.guestPosted && msg.message >= 0x0200 && msg.message <= 0x020D) {
                lock.unlock();
                int hookRes = FireMouseHook(hookCode, msg.message, msg.hwnd, msg.pt_x, msg.pt_y);
                lock.lock();
                msgIt = findQueuedMessageForCurrentThread();
                if (msgIt == s_msgQueue.end() || msgIt->message != msg.message || msgIt->lParam != msg.lParam) {
                    return PeekMessageA(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
                }
                if (hookRes != 0) {
                    s_msgQueue.erase(msgIt);
                    shouldRecurse = true;
                }
            }
            if (!shouldRecurse) {
                LogGuestMsgEvent((wRemoveMsg & 1) ? "PeekMessage remove" : "PeekMessage peek",
                                 msg.hwnd, msg.message, msg.wParam, msg.lParam, s_msgQueue.size());
                // PM_REMOVE never removes WM_PAINT: it stays until BeginPaint or
                // ValidateRect clears the window (DropQueuedPaint). Director 4
                // peeks WM_PAINT with PM_REMOVE, then fetches it again with
                // GetMessage, which blocked forever once the peek consumed it.
                // It goes to the back of the queue, since Windows hands out
                // WM_PAINT only when nothing else is pending.
                if (wRemoveMsg & 1) { // PM_REMOVE
                    s_msgQueue.erase(msgIt);
                    if (msg.message == 0x000F) s_msgQueue.push_back(msg);
                    UpdateThreadKeyStateOnDequeue(GetCurrentThreadId(), msg);
                }
                foundMsg = true;
            }
        }
    }

    if (shouldRecurse) {
        return PeekMessageA(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
    }

    if (foundMsg) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpMsg);
        if (ptr) {
            struct MSG32 {
                uint32_t hwnd, message, wParam, lParam, dwTime;
                int32_t pt_x, pt_y;
            };
            MSG32* m = (MSG32*)ptr;
            m->hwnd = msg.hwnd;
            m->message = msg.message;
            m->wParam = msg.wParam;
            m->lParam = msg.lParam;
            m->dwTime = msg.dwTime;
            m->pt_x = msg.pt_x;
            m->pt_y = msg.pt_y;
            s_lastMessageTime = msg.dwTime;
            s_lastMessagePosX = msg.pt_x;
            s_lastMessagePosY = msg.pt_y;
            
            LOG_INFO << "[PeekMessage] Message 0x" << std::hex << msg.message << std::dec 
                      << " wRemoveMsg=" << wRemoveMsg;
            
            if (wRemoveMsg & 1) { // PM_REMOVE
                LOG_INFO << " REMOVED" << std::endl;
            } else {
                LOG_INFO << " PEEKED (not removed)" << std::endl;
            }
            FireGetMessageHook((uint32_t)(uintptr_t)lpMsg, (wRemoveMsg & 1) != 0);
            return 1;
        }
    }
    // Synthesize WM_TIMER on-demand (real Windows never stores WM_TIMER in the queue).
    // Only deliver when the real queue is empty so it never blocks the render path.
    // PM_NOREMOVE leaves pendingMessage set so GetMessage can still retrieve it.
    if ((qsFlags == 0 || (qsFlags & 0x0010u /* QS_TIMER */)) &&
        SynthesizeTimerMessage(lpMsg, filterByHwnd, targetHwnd, threadMsgOnly,
                               wMsgFilterMin, wMsgFilterMax,
                               /*remove=*/(wRemoveMsg & 1) != 0)) {
        LOG_INFO << "[PeekMessage] Synth WM_TIMER wRemoveMsg=" << wRemoveMsg
                 << ((wRemoveMsg & 1) ? " REMOVED" : " PEEKED") << std::endl;
        FireGetMessageHook((uint32_t)(uintptr_t)lpMsg, (wRemoveMsg & 1) != 0);
        return 1;
    }

    // presentOnPeekMessage: only present when queue is empty (return-0),
    // so the game has finished drawing its frame before we snapshot.
    // Avoids catching mid-transition palette/BltFast partial states.
    if (GetInstance()) {
        const auto& gs = GetInstance()->GetGameSettings();
        if (gs.presentOnPeekMessage) {
            s_presentAllowedByGameOverride = true;
            DDraw::RenderDirectDrawFrame();
            s_presentAllowedByGameOverride = false;
        }
    }

    ThrottleBusyPoll(); // empty queue: a tight PeekMessage loop is waiting on the clock
    return 0;
}

int PeekMessageW(void* lpMsg, HWND hWnd, uint32_t wMsgFilterMin, uint32_t wMsgFilterMax, uint32_t wRemoveMsg) {
    SentTrapScope sentScope;
    if (DeliverSentMessages(sentScope, {"user32.dll", "PeekMessageW", (void*)PeekMessageW, 5})) return 0;
    // For now, redirect to ANSI version
    return PeekMessageA(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
}

int WaitMessage() {
    SentTrapScope sentScope;
    if (DeliverSentMessages(sentScope, {"user32.dll", "WaitMessage", (void*)WaitMessage, 0})) return 1;
    // WaitMessage blocks until a message is available (Win32 docs on
    // queued messages: "suspend the thread and do not return until a new
    // message is placed in the thread's message queue").  Must not inject
    // synthetic input like mouse clicks/keys (steals focus from controls).
    EnsureActivationMessages();

    auto hasQueuedMessageForCurrentThread = [&]() {
        uint32_t currentThreadId = GetCurrentThreadId();
        std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
        for (const auto& msg : s_msgQueue) {
            if (msg.threadId == 0 || msg.threadId == currentThreadId) {
                return true;
            }
        }
        return false;
    };

    auto hasPendingTimer = [&]() {
        std::lock_guard<std::recursive_mutex> lock(s_timerMutex);
        for (const auto& timer : s_timers) {
            if (timer.pendingMessage) return true;
        }
        return false;
    };

    auto hasPendingPaint = [&]() {
        if (!s_desktop) return false;
        for (const auto& kv : s_windowToClass) {
            if (s_desktop->DoesWindowNeedRepaint(kv.first)) return true;
        }
        return false;
    };

    // Block until something arrives.  Same cooperative-yield pattern as the
    // rewritten GetMessage: pump SDL, process timers, check queue/timer/paint,
    // else YieldThread + small sleep + loop.  Never return until a wake
    // condition is true.  The previous code yielded once and returned 1
    // immediately (spurious wake), which defeated the purpose of WaitMessage.
    for (;;) {
        if (GetInstance()) {
            PumpSDLEvents();
        }
        ProcessTimers();

        if (hasQueuedMessageForCurrentThread()) return 1;
        if (hasPendingTimer()) return 1;
        if (hasPendingPaint()) return 1;

        // Nothing pending — yield to other guest threads, then recheck.
        guest::yield_thread();
        SDL_Delay(1);
    }
}

uint32_t GetQueueStatus(uint32_t flags) {
    // Win32 docs, GetQueueStatus:
    //   hi-word = types currently in queue
    //   lo-word = types added since last GetQueueStatus/GetMessage/PeekMessage
    //             AND still in queue
    // The lo-word lets a caller detect newly-arrived input types.  We track
    // per-thread "last seen" mask; the delta (current & ~lastSeen) gives the
    // new-and-still-present set.  GetMessage/PeekMessage refresh lastSeen at
    // their top so the next GetQueueStatus sees only post-call arrivals.
    uint32_t tid = GetCurrentThreadId();
    uint32_t current = ComputeThreadWakeMask(tid) & flags;
    uint32_t lastSeen;
    {
        std::lock_guard<std::mutex> lock(s_lastSeenWakeMutex);
        lastSeen = s_lastSeenWakeMask[tid];
        s_lastSeenWakeMask[tid] = current;
    }
    uint32_t newSince = current & ~lastSeen;
    return ((current & 0xFFFF) << 16) | (newSince & 0xFFFF);
}

static void PushMessageFront(uint32_t hwnd, uint32_t message, uint32_t wParam, uint32_t lParam, uint32_t threadId) {
    GuestMsg msg;
    msg.hwnd = hwnd;
    msg.message = message;
    msg.wParam = wParam;
    msg.lParam = lParam;
    msg.dwTime = GetGuestTickCount();
    msg.pt_x = s_lastMessagePosX;
    msg.pt_y = s_lastMessagePosY;
    msg.threadId = threadId;
    msg.guestPosted = true;
    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    s_msgQueue.push_front(msg);
}

int TranslateMessage(const void* lpMsg) {
    // Real Windows: reads MSG, if WM_KEYDOWN/WM_SYSKEYDOWN, calls ToAscii
    // and posts WM_CHAR/WM_SYSCHAR/WM_DEADCHAR. Returns non-zero if translated.
    if (!lpMsg) return 0;

    uint32_t hwnd    = guest::rd32((uintptr_t)lpMsg + 0);
    uint32_t message = guest::rd32((uintptr_t)lpMsg + 4);
    uint32_t wParam  = guest::rd32((uintptr_t)lpMsg + 8);
    uint32_t lParam  = guest::rd32((uintptr_t)lpMsg + 12);

    if (message != 0x0100 && message != 0x0104) // WM_KEYDOWN, WM_SYSKEYDOWN
        return 0;

    // Build 256-byte key state array from the calling thread's synchronous state
    // (falling back to global async state if the thread has no key-state table yet).
    uint8_t keyState[256] = {0};
    {
        const uint32_t tid = GetCurrentThreadId();
        std::lock_guard<std::mutex> lock(s_threadKeyStatesMutex);
        auto it = s_threadKeyStates.find(tid);
        if (it != s_threadKeyStates.end()) {
            std::memcpy(keyState, it->second.keys, 256);
        } else {
            std::lock_guard<std::mutex> alock(s_keyStatesMutex);
            for (auto& kv : s_keyStates) {
                if (kv.first >= 0 && kv.first < 256)
                    keyState[kv.first] = kv.second ? 0x80 : 0x00;
            }
        }
    }

    // Lock keys report their toggle in bit 0 (Caps Lock flips letter case).
    const uint32_t toggles = CurrentKeyToggles();
    if (toggles & 1) keyState[0x14] |= 0x01;
    if (toggles & 2) keyState[0x90] |= 0x01;
    if (toggles & 4) keyState[0x91] |= 0x01;
    // The parent also has SDL's live modifier state.
    if (!s_haveForwardedKeyToggles.load() && (SDL_GetModState() & SDL_KMOD_SHIFT))
        keyState[0x10] |= 0x80;

    // Call host ToAscii to translate virtual key -> character
    uint16_t chars[2] = {0};
    uint32_t scanCode = (lParam >> 16) & 0xFF;
    int result = FlToAscii((UINT)wParam, keyState, chars);

    if (result > 0) {
        // Post WM_CHAR (translate keydown) or WM_SYSCHAR (translate syskeydown)
        // ahead of any queued WM_KEYUP so character messages precede key release.
        uint32_t charMsg = (message == 0x0104) ? 0x0106 : 0x0102; // WM_SYSCHAR : WM_CHAR
        uint32_t tid = GetCurrentThreadId();
        if (result > 1)
            PushMessageFront(hwnd, charMsg, chars[1], lParam, tid);
        PushMessageFront(hwnd, charMsg, chars[0], lParam, tid);
        return 1;
    }
    if (result == -1) {
        // Dead character — post WM_DEADCHAR
        PushMessageFront(hwnd, 0x0103, chars[0], lParam, GetCurrentThreadId()); // WM_DEADCHAR
        return 1;
    }
    return 0;
}

// Aggregate mouse dispatch time instead of logging each movement. This also
// separates the extra hit-test/cursor callbacks from the actual move handler.
struct MouseDispatchTiming {
    bool enabled;
    uint64_t start;
    uint64_t callbacks = 0;
    explicit MouseDispatchTiming(uint32_t msg)
        : enabled(msg == 0x0200), start(enabled ? SDL_GetPerformanceCounter() : 0) {}
    ~MouseDispatchTiming() {
        if (!enabled) return;
        static thread_local uint64_t since = start, total = 0, extra = 0, worst = 0;
        static thread_local uint32_t count = 0;
        const uint64_t now = SDL_GetPerformanceCounter();
        const uint64_t elapsed = now - start;
        total += elapsed;
        extra += callbacks;
        worst = std::max(worst, elapsed);
        ++count;
        const uint64_t frequency = SDL_GetPerformanceFrequency();
        if (now - since < frequency) return;
        const double ms = 1000.0 / frequency;
        LOG_INFO << "[InputPerf] intervalMs=" << (now - since) * ms
                 << " moves=" << count << " dispatchMs=" << total * ms
                 << " hitCursorMs=" << extra * ms << " worstMs=" << worst * ms << std::endl;
        since = now;
        total = extra = worst = 0;
        count = 0;
    }
};

namespace {
uint32_t s_timerDispatchThunk = 0;
uint32_t s_timerDispatchCleanup = 0;

// DispatchMessage suppresses exceptions escaping TimerProc. A host C++ catch
// cannot catch guest SEH: install a registration on the guest's own stack, so
// the callback's handlers still get the first chance to handle an exception.
uint32_t __cdecl TimerDispatchException(uint32_t record, uint32_t frame, uint32_t, uint32_t) {
    if (guest::rd32(record + 4) & 0x6) return 1; // unwind: ExceptionContinueSearch
    RtlUnwind((void*)(uintptr_t)frame, nullptr, (void*)(uintptr_t)record, nullptr);
    guest::defer_return();
    throw std::logic_error("Timer SEH cleanup requires runtime-generated x86 (unreachable without inline stubs)");
    return 0;
}

uint32_t TimerDispatchThunk() {
    if (s_timerDispatchThunk) return s_timerDispatchThunk;
    const uint32_t handler = guest::register_stub("user32.dll", "__TimerDispatchException",
                                                  (void*)TimerDispatchException, 4, true);
    if (!handler) return 0;
    // Entry: (callback, hwnd, message, id, tick). Save nonvolatile registers
    // above the SEH frame; both normal return and exception unwind restore them.
    std::vector<uint8_t> code = {
        0x55, 0x53, 0x56, 0x57,             // push ebp, ebx, esi, edi
        0x68, 0, 0, 0, 0,                  // push handler
        0x64, 0xFF, 0x35, 0, 0, 0, 0,       // push fs:[0] (previous frame)
        0x64, 0x89, 0x25, 0, 0, 0, 0,       // mov fs:[0], esp
        0x89, 0xE2,                         // mov edx, esp (registration frame)
        0xFF, 0x72, 0x2C,                   // push tick
        0xFF, 0x72, 0x28,                   // push id
        0xFF, 0x72, 0x24,                   // push message
        0xFF, 0x72, 0x20,                   // push hwnd
        0xFF, 0x52, 0x1C,                   // call callback (stdcall, pops 16)
    };
    memcpy(code.data() + 5, &handler, sizeof(handler));
    const uint32_t cleanupOffset = (uint32_t)code.size();
    code.insert(code.end(), {
        0x58,                               // pop eax (previous frame)
        0x64, 0xA3, 0, 0, 0, 0,             // mov fs:[0], eax
        0x83, 0xC4, 0x04,                   // discard handler
        0x5F, 0x5E, 0x5B, 0x5D,             // pop edi, esi, ebx, ebp
        0x31, 0xC0,                         // xor eax, eax (TimerProc is void)
        0xC2, 0x14, 0,                      // ret 20
    });
    s_timerDispatchThunk = guest::register_inline_stub("user32.dll", "__TimerDispatch", code, 20);
    if (s_timerDispatchThunk) s_timerDispatchCleanup = s_timerDispatchThunk + cleanupOffset;
    return s_timerDispatchThunk;
}
} // namespace

int DispatchMessageA(const void* lpMsg) {
    if (!lpMsg || !s_desktop) return 0;
    
    // RAII guard: track nested InvokeGuest to prevent WHPX re-entrancy freeze
    struct WndProcGuard { ~WndProcGuard() { s_inGuestWndProc = false; } };
    WndProcGuard guard;
    s_inGuestWndProc = true;
    
    // lpMsg points to a MSG structure in guest memory
    uint32_t hwnd = guest::rd32((uintptr_t)lpMsg + 0);
    uint32_t msg = guest::rd32((uintptr_t)lpMsg + 4);
    MouseDispatchTiming mouseTiming(msg);
    uint32_t wParam = guest::rd32((uintptr_t)lpMsg + 8);
    uint32_t lParam = guest::rd32((uintptr_t)lpMsg + 12);
    size_t qsz = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
        qsz = s_msgQueue.size();
    }
    LogGuestMsgEvent("DispatchMessage", hwnd, msg, wParam, lParam, qsz);

    // Log important messages
    if (msg == 0x0111) { // WM_COMMAND
        uint16_t id = (uint16_t)(wParam & 0xFFFF);
        uint16_t notify = (uint16_t)(wParam >> 16);
        LOG_INFO << "[DispatchMessage] WM_COMMAND to HWND " << hwnd 
                  << " ID=" << id << " Notify=" << notify << " lParam=" << std::hex << lParam << std::dec << std::endl;
    } else if (msg == 0x0110) { // WM_INITDIALOG
        LOG_INFO << "[DispatchMessage] WM_INITDIALOG to HWND " << hwnd << " lParam=" << std::hex << lParam << std::dec << std::endl;
    } else if (msg == 0x0001 || msg == 0x000F || msg == 0x0014) {  // WM_CREATE, WM_PAINT, WM_ERASEBKGND
        const char* msgName = (msg == 0x0001) ? "WM_CREATE" : (msg == 0x000F ? "WM_PAINT" : "WM_ERASEBKGND");
        LOG_INFO << "[DispatchMessage] " << msgName << " to HWND " << hwnd << std::endl;
        if (msg == 0x000F && hwnd) {
            std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
            s_msgQueue.erase(std::remove_if(s_msgQueue.begin(), s_msgQueue.end(),
                [hwnd](const GuestMsg& queued) {
                    return queued.hwnd == hwnd && queued.message == 0x000F;
                }), s_msgQueue.end());
        }
    } else if (msg == 0x0201 || msg == 0x0202) { // WM_LBUTTONDOWN/UP
        const char* msgName = (msg == 0x0201) ? "WM_LBUTTONDOWN" : "WM_LBUTTONUP";
        LOG_INFO << "[DispatchMessage] " << msgName << " to HWND " << hwnd << " lParam=" << std::hex << lParam << std::dec << std::endl;
    }
    
    // 0x0113 = WM_TIMER. If lParam is non-zero, it is a TimerProc callback.
    if (msg == 0x0113 && lParam != 0) {
        // void CALLBACK TimerProc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime);
        uint32_t currentTick = GetGuestTickCount();
        LOG_INFO << "[DispatchMessage] Calling TimerProc 0x" << std::hex << lParam 
                  << " hwnd=" << hwnd << " id=" << wParam << " time=" << currentTick << std::dec << std::endl;
        try {
            if (const uint32_t thunk = TimerDispatchThunk())
                return guest::call(thunk, {lParam, hwnd, msg, wParam, currentTick});
            return guest::call(lParam, {hwnd, msg, wParam, currentTick});
        } catch (...) {
            LOG_ERROR << "[DispatchMessage] Exception in TimerProc 0x" << std::hex << lParam << std::dec << std::endl;
            return 0;
        }
    }

    // Thread messages have no window procedure; callback timers were handled above.
    if (hwnd == 0) return 0;

    // Built-in controls run in the host, so the guest-procedure and dialog
    // routes below never precede their mouse input with WM_SETCURSOR. A
    // pointer an application blanked with SetCursor(NULL) then stays invisible
    // while it moves over them. Send it through DefWindowProc, which offers it
    // to the parent first and otherwise installs the class arrow.
    if (IsHardwareMouseMessage(msg) && !IsDialogWindow(hwnd) &&
        !(GetCaptureWindow() != 0 && s_currentCursorHandle != 0)) {
        const uint32_t proc = GetWindowProc(hwnd);
        if ((proc == 0 || proc >= 0xF0000000u) && !ConsumeGuestPostedMove(msg, wParam, lParam)) {
            try {
                DefWindowProcA((HWND)(uintptr_t)hwnd, 0x0020, hwnd, ((uint32_t)msg << 16) | 1u /* HTCLIENT */);
            } catch (...) {
            }
        }
    }

    if (hwnd != 0) {
        // Intercept Input for Virtual Controls (ComboBox/ListBox)
        if (s_desktop) {
            VirtualWindow* win = s_desktop->GetWindow(hwnd);
            if (win && (win->className == "ListBox" || win->className == "ComboBox" || 
                        win->className == "LISTBOX" || win->className == "COMBOBOX" ||
                        win->className == "atom:32771" || win->className == "atom:32773")) {
                
                bool isComboBox = (win->className == "ComboBox" || win->className == "COMBOBOX" || win->className == "atom:32773");

                // LB_SETTOPINDEX from the parent Desktop: it scrolled the list
                // box / combo dropdown it draws for this process (see ForwardMessageToClient).
                if (msg == 0x0197) {
                    const int count = (int)win->listItems.size();
                    win->listTopIndex = std::clamp((int)wParam, 0, std::max(0, count - 1));
                    return 0;
                }
                if (msg == 0x014F && isComboBox) { // CB_SHOWDROPDOWN
                    SetComboDropdownState(hwnd, wParam != 0);
                    return 1;
                }

                if (isComboBox && (win->style & 3) == 2 && msg == 0x0102) { // editable combo, WM_CHAR
                    std::string text = win->title;
                    if (wParam == 8) {
                        if (!text.empty()) text.pop_back();
                    } else if (wParam >= 32 && wParam < 127) {
                        text.push_back((char)wParam);
                    } else {
                        return 0;
                    }
                    win->listSelection = -1;
                    s_desktop->SetWindowTitle(hwnd, text);
                    s_desktop->InvalidateWindow(hwnd);
                    if (win->parentHandle)
                        PushMessage(win->parentHandle, 0x0111,
                            (5u << 16) | (win->controlId & 0xffff), hwnd); // CBN_EDITCHANGE
                    return 0;
                }
                
                // Keyboard Support (Arrow Keys and Enter)
                if (msg == 0x0100) { // WM_KEYDOWN
                    int prevSel = win->listSelection;
                    if (wParam == 0x26) { // VK_UP
                        if (win->listSelection > 0) win->listSelection--;
                    } else if (wParam == 0x28) { // VK_DOWN
                        if (win->listSelection < (int)win->listItems.size() - 1) win->listSelection++;
                    } else if (wParam == 0x0D && isComboBox && win->comboBoxOpen) { // VK_RETURN
                        win->comboBoxOpen = false;
                        s_desktop->InvalidateWindow(hwnd);
                        return 0;
                    }
                    
                    if (win->listSelection != prevSel) {
                        if (isComboBox && (win->style & 3) == 2)
                            s_desktop->SetWindowTitle(hwnd, win->listItems[win->listSelection]);
                        s_desktop->InvalidateWindow(hwnd);
                        // Send notification to parent
                        if (win->parentHandle != 0) {
                            uint32_t notifyCode = 1; // LBN_SELCHANGE or CBN_SELCHANGE
                            uint32_t wParam_cmd = (notifyCode << 16) | (win->controlId & 0xFFFF);
                            PushMessage(win->parentHandle, 0x0111, wParam_cmd, hwnd);
                        }
                    }
                    return 0;
                }

                // Mouse Input
                if (msg == 0x0201 || msg == 0x0202) { // WM_LBUTTONDOWN or WM_LBUTTONUP
                    // Extract Y coordinate from lParam (high 16 bits)
                    int yPos = (int)((lParam >> 16) & 0xFFFF);
                    if (yPos & 0x8000) yPos |= 0xFFFF0000; // Sign extend

                    // For ComboBox: handle open/close on LBUTTONDOWN in header area (0-22)
                    if (isComboBox && msg == 0x0201) { 
                        if (yPos < win->ComboHeaderHeight()) {
                            win->comboBoxOpen = !win->comboBoxOpen;
                            if (win->comboBoxOpen) win->comboBoxJustOpened = true;
                            LOG_INFO << "[ComboBox] Toggle dropdown hwnd=" << hwnd << " open=" << win->comboBoxOpen << std::endl;
                            s_desktop->InvalidateWindow(hwnd);
                            return 0;
                        }
                    }
                    
                    // Item selection area
                    int itemStartY = isComboBox ? win->ComboHeaderHeight() : 2;
                    int itemsPerPage;
                    if (isComboBox) {
                        if (!win->comboBoxOpen) return 0; // Ignore clicks if closed
                        int maxVisible = 10;
                        itemsPerPage = std::min((int)win->listItems.size() - win->listTopIndex, maxVisible);
                        if (itemsPerPage < 1) itemsPerPage = 1;
                        
                        // Handle scroll arrow clicks (only on LBUTTONDOWN)
                        bool needsScroll = (int)win->listItems.size() > maxVisible;
                        if (needsScroll && msg == 0x0201) {
                            int scrollBarW = 16;
                            int xPos = (int)(lParam & 0xFFFF);
                            if (xPos & 0x8000) xPos |= 0xFFFF0000;
                            int dropdownH = itemsPerPage * win->listItemHeight + 4;
                            if (xPos >= win->rect.w - scrollBarW) {
                                // Click is in scroll bar column
                                if (yPos >= win->ComboHeaderHeight() && yPos < win->ComboHeaderHeight() + scrollBarW) {
                                    // Up arrow
                                    win->listTopIndex = std::max(0, win->listTopIndex - 1);
                                    if (s_desktop) s_desktop->InvalidateWindow(hwnd);
                                    return 0;
                                }
                                if (yPos >= win->ComboHeaderHeight() + dropdownH - scrollBarW && yPos < win->ComboHeaderHeight() + dropdownH) {
                                    // Down arrow
                                    int maxTop = (int)win->listItems.size() - maxVisible;
                                    win->listTopIndex = std::min(maxTop, win->listTopIndex + 1);
                                    if (s_desktop) s_desktop->InvalidateWindow(hwnd);
                                    return 0;
                                }
                            }
                        }
                    } else {
                        int displayHeight = win->rect.h;
                        itemsPerPage = (displayHeight - itemStartY) / win->listItemHeight;
                        if (itemsPerPage < 1) itemsPerPage = 1;
                    }
                    
                    // Find which item was clicked
                    int clickedIndex = -1;
                    int currentItemY = itemStartY + 2;
                    for (int i = win->listTopIndex; i < (int)win->listItems.size() && i < win->listTopIndex + itemsPerPage; i++) {
                        if (yPos >= currentItemY && yPos < currentItemY + win->listItemHeight) {
                            clickedIndex = i;
                            break;
                        }
                        currentItemY += win->listItemHeight;
                    }
                    
                    // On mouse up, select the clicked item
                    if (msg == 0x0202) { 
                        if (isComboBox && win->comboBoxJustOpened) {
                            win->comboBoxJustOpened = false;
                            return 0;
                        }
                        
                        if (clickedIndex >= 0) {
                            win->listSelection = clickedIndex;
                            if (isComboBox && (win->style & 3) == 2)
                                s_desktop->SetWindowTitle(hwnd, win->listItems[clickedIndex]);
                            if (isComboBox) win->comboBoxOpen = false;
                            
                            s_desktop->InvalidateWindow(hwnd);
                            
                            if (win->parentHandle != 0) {
                                uint32_t notifyCode = 1; // LBN_SELCHANGE or CBN_SELCHANGE
                                uint32_t wParam_cmd = (notifyCode << 16) | (win->controlId & 0xFFFF);
                                PushMessage(win->parentHandle, 0x0111, wParam_cmd, hwnd);
                            }
                        }
                    }
                    return 0; // Handled
                }
            }
        }

        uint32_t wndProc = GetWindowProc(hwnd);
        bool isDialog = IsDialogWindow(hwnd);

        if (isDialog) {
            LOG_INFO << "[DispatchMessage] Synchronously calling dialog route hwnd=" << hwnd
                     << " subclass=0x" << std::hex << wndProc
                     << " dlgproc=0x" << GetDialogProc(hwnd)
                     << " msg=0x" << msg << std::dec << std::endl;
            // Hardware mouse input over a dialog gets WM_NCHITTEST and
            // WM_SETCURSOR first, as for any window. Without them the dialog
            // never installs its class arrow, so a pointer the owner window
            // blanked with SetCursor(NULL) stays invisible over the dialog.
            if (IsHardwareMouseMessage(msg) && !ConsumeGuestPostedMove(msg, wParam, lParam) &&
                !(GetCaptureWindow() != 0 && s_currentCursorHandle != 0)) {
                try {
                    const uint32_t hit = CallDialogMessage(hwnd, 0x0084, 0, lParam);
                    CallDialogMessage(hwnd, 0x0020, hwnd, ((uint32_t)msg << 16) | (hit ? (hit & 0xFFFF) : 1));
                } catch (...) {
                }
            }
            try {
                return CallDialogMessage(hwnd, msg, wParam, lParam);
            } catch (const std::exception& e) {
                LOG_ERROR << "[DispatchMessage] Exception in dialog route: " << e.what() << std::endl;
                return DefDlgProcA((HWND)(uintptr_t)hwnd, msg, wParam, lParam);
            } catch (...) {
                LOG_ERROR << "[DispatchMessage] Unknown exception in dialog route" << std::endl;
                return DefDlgProcA((HWND)(uintptr_t)hwnd, msg, wParam, lParam);
            }
        }

        if (wndProc != 0 && wndProc < 0xF0000000u) {
            // System Class Handling (Still keep special handlers for now)
            if (s_windowToClass.count(hwnd) && s_windowToClass[hwnd] == kEditClassAtom) { // Edit
                 return EditWndProc(hwnd, msg, wParam, lParam);
            }

            // Real Windows updates global message state before dispatch
            s_lastMessageTime = GetGuestTickCount();
            s_lastMessagePosX = 0;
            s_lastMessagePosY = 0;
            if (lpMsg) {
                uint8_t* ptr = guest::ptr((uintptr_t)lpMsg);
                if (ptr) {
                    struct MSG32 { uint32_t hwnd, message, wParam, lParam, dwTime; int32_t pt_x, pt_y; };
                    MSG32* m = (MSG32*)ptr;
                    s_lastMessagePosX = m->pt_x;
                    s_lastMessagePosY = m->pt_y;
                }
            }
            if (s_lastMessagePosX == 0 && s_lastMessagePosY == 0) {
                GetGuestScreenMousePos(s_lastMessagePosX, s_lastMessagePosY);
            }

            if (msg == 0x0200 || msg == 0x0201 || msg == 0x0202 || msg == 0x0204 || msg == 0x0205) {
                int mx = (int16_t)(lParam & 0xFFFF);
                int my = (int16_t)((lParam >> 16) & 0xFFFF);
                LOG_DEBUG << "[DispatchMessage] mouse msg=0x" << std::hex << msg
                          << std::dec << " hwnd=0x" << std::hex << hwnd
                          << " x=" << mx << " y=" << my
                          << " lParam=0x" << std::hex << lParam << std::dec
                          << " pt=(" << s_lastMessagePosX << "," << s_lastMessagePosY << ")"
                          << " wndProc=0x" << std::hex << wndProc << std::dec << std::endl;
            }

            // For mouse messages, synthesize WM_NCHITTEST and WM_SETCURSOR
            // synchronously (real Windows sends these, they never enter the queue).
            const bool guestPostedMove = ConsumeGuestPostedMove(msg, wParam, lParam);
            // While a window holds mouse capture, Windows routes mouse input
            // straight to it without hit-testing or WM_SETCURSOR. Sending
            // WM_SETCURSOR anyway lets DefWindowProc restore the class cursor
            // over a game's blank one (Frankenstein's Director projector holds
            // capture, hides the pointer, and draws a hand sprite instead).
            // Only skip once a cursor is current, though: SQ4 calls SetCapture
            // in WM_CREATE, before the pointer ever entered its window, and
            // relies on WM_SETCURSOR installing its class cursor (handle 1,
            // whose shape it rewrites via LockResource). On real Windows the
            // pointer already shows a cursor at that point; here it is null.
            const bool mouseCaptured = GetCaptureWindow() != 0 && s_currentCursorHandle != 0;
            VirtualWindow* ncWin = (s_desktop && msg >= 0x0200 && msg <= 0x0209) ? s_desktop->GetWindow(hwnd) : nullptr;
            const bool customNcTop = ncWin && ncWin->ncCustom && ncWin->parentHandle == 0 &&
                                     (!ncWin->fullscreen || ncWin->hostFullscreenOverride) &&
                                     GetCaptureWindow() == 0;
            if (!guestPostedMove && !mouseCaptured && IsHardwareMouseMessage(msg)) {
                const uint64_t callbacksStart = mouseTiming.enabled ? SDL_GetPerformanceCounter() : 0;
                int mx = (int16_t)(lParam & 0xFFFF);
                int my = (int16_t)((lParam >> 16) & 0xFFFF);
                uint32_t nchitLparam = (uint32_t)((my << 16) | (mx & 0xFFFF));
                if (customNcTop) {
                    const SDL_Point off = s_desktop->TopLevelClientOffsets(*ncWin);
                    const int sx = ncWin->rect.x + off.x + mx;
                    const int sy = ncWin->rect.y + off.y + my;
                    nchitLparam = (uint32_t)((sy << 16) | (sx & 0xFFFF));
                }
                uint32_t nchitResult = 0;
                try {
                    nchitResult = guest::call(wndProc, {hwnd, 0x0084, 0, nchitLparam});
                } catch (...) {
                    nchitResult = 0;
                }
                if (customNcTop && nchitResult != 1 && nchitResult != 0 && (int32_t)nchitResult > 0) {
                    msg = 0x00A0u + (msg - 0x0200u); // WM_NC*
                    wParam = nchitResult;
                    lParam = nchitLparam;
                }
                uint32_t setCursorLparam = (uint32_t)(((uint32_t)msg << 16) | (uint32_t)(nchitResult ? nchitResult : 1));
                try {
                    guest::call(wndProc, {hwnd, 0x0020, hwnd, setCursorLparam});
                } catch (...) {
                }
                if (mouseTiming.enabled)
                    mouseTiming.callbacks += SDL_GetPerformanceCounter() - callbacksStart;
            }

            LOG_DEBUG << "[DispatchMessage] Synchronously calling WndProc at 0x" << std::hex << wndProc
                      << " hwnd=" << hwnd << " msg=0x" << msg
                      << " wParam=0x" << wParam
                      << " lParam=0x" << lParam
                      << " lParam.x=" << (int16_t)(lParam & 0xFFFF)
                      << " lParam.y=" << (int16_t)((lParam >> 16) & 0xFFFF)
                      << std::dec << std::endl;
            try {
                if (msg == 0x0003 && s_desktop) { // WM_MOVE from Desktop window drag
                    VirtualWindow* moveWin = s_desktop->GetWindow(hwnd);
                    if (moveWin && moveWin->parentHandle == 0 && moveWin->ncCustom) {
                        extern void SendGuestWindowPosChanged(uint32_t hwnd, uint32_t insertAfter, uint32_t flags);
                        SendGuestWindowPosChanged(hwnd, 0, 0x0015u /* SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE */);
                        return 0;
                    }
                }
                // A built-in control whose guest procedure answers WM_PAINT without
                // reaching the built-in procedure paints its own content.
                VirtualWindow* paintWin = (msg == 0x000F && s_desktop) ? s_desktop->GetWindow(hwnd) : nullptr;
                if (!paintWin || !paintWin->parentHandle)
                    return guest::call(wndProc, {hwnd, msg, wParam, lParam});
                extern uint32_t g_paintProbeHwnd;
                extern bool g_paintProbeForwarded;
                const uint32_t savedHwnd = g_paintProbeHwnd;
                const bool savedForwarded = g_paintProbeForwarded;
                g_paintProbeHwnd = hwnd;
                g_paintProbeForwarded = false;
                const uint32_t paintResult = guest::call(wndProc, {hwnd, msg, wParam, lParam});
                if (VirtualWindow* after = s_desktop->GetWindow(hwnd)) {
                    if (after->guestPaintsContent == g_paintProbeForwarded) {
                        after->needsRepaint = true;
                        LOG_INFO << "[DispatchMessage] hwnd=" << hwnd << " class='" << after->className
                                 << "' WM_PAINT " << (g_paintProbeForwarded ? "reached the built-in procedure"
                                                                            : "painted by its own procedure")
                                 << std::endl;
                    }
                    after->guestPaintsContent = !g_paintProbeForwarded;
                }
                g_paintProbeHwnd = savedHwnd;
                g_paintProbeForwarded = savedForwarded;
                return paintResult;
            } catch (const std::exception& e) {
                LOG_ERROR << "[DispatchMessage] Exception in WndProc: " << e.what() << std::endl;
                return 0;
            } catch (...) {
                LOG_ERROR << "[DispatchMessage] Unknown exception in WndProc" << std::endl;
                return 0;
            }
        } else if (s_desktop) {
            // Fallback for dialog child controls created via CreateVirtualWindow
            // These are not in s_windowToClass but have className set.
            // Also catch predefined class atoms that may not have a guest wndproc.
            VirtualWindow* win = s_desktop->GetWindow(hwnd);
            if (win && !win->className.empty()) {
                if (win->className == "Edit") {
                    return EditWndProc(hwnd, msg, wParam, lParam);
                }
            }
            if (s_windowToClass.count(hwnd) && s_windowToClass[hwnd] == kEditClassAtom) { // Edit
                return EditWndProc(hwnd, msg, wParam, lParam);
            }
            // Owner-draw buttons paint through their parent (WM_DRAWITEM), and
            // windows without a guest WndProc fall back to DefWindowProc so
            // WM_PAINT validates their update region.
            if (msg == 0x000F) {
                return DefWindowProcW((HWND)(uintptr_t)hwnd, msg, wParam, lParam);
            }
        }
    }
    return 0;
}

int DispatchMessageW(const void* lpMsg) {
    return DispatchMessageA(lpMsg);
}

void PostQuitMessage(int nExitCode) {
    LOG_INFO << "[User32] PostQuitMessage " << nExitCode << std::endl;
    PushMessage(0, 0x0012, nExitCode, 0, GetCurrentThreadId(), true); // WM_QUIT
}

// A registered message broadcast to HWND_BROADCAST is how separate programs
// signal each other (a setup stub waits for its engine's). The parent process
// hosts its own guest's windows, so hand it the broadcast too.
static void ForwardBroadcastToParent(uint32_t msg, uint32_t wParam, uint32_t lParam) {
    if (msg >= 0xC000 && msg <= 0xFFFF && s_desktop && s_desktop->IsRemote())
        s_desktop->ForwardMessageToParent(kForwardBroadcastHandle, msg, wParam, lParam);
}

static std::vector<std::pair<uint32_t, uint32_t>> CollectBroadcastTargets(Desktop* desktop) {
    std::vector<std::pair<uint32_t, uint32_t>> targets;
    if (!desktop) return targets;
    DestroyWindowsOfExitedThreads();
    std::function<void(uint32_t)> walk = [&](uint32_t hw) {
        VirtualWindow* w = desktop->GetWindow(hw);
        if (!w || w->parentHandle == 0xFFFFFFFDu) return;
        if (w->ownerThreadId != 0 && (!(w->style & 0x40000000u) || (w->style & 0x80000000u))) {
            targets.push_back({hw, w->ownerThreadId});
        }
        std::vector<uint32_t> kids = w->children;
        for (uint32_t child : kids) {
            walk(child);
        }
    };
    for (uint32_t top : desktop->GetTopLevelWindows()) {
        walk(top);
    }
    return targets;
}

int PostMessageA(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    if (IsSyncOnlyMessage(Msg, wParam)) {
        guest::set_last_error(1159); // ERROR_MESSAGE_SYNC_ONLY
        return 0;
    }
    uint32_t hw = (uint32_t)(uintptr_t)hWnd;
    if (hw == 0xFFFF || hw == 0xFFFFFFFF) {
        if (Msg < 0x0400 || Msg >= 0xC000) {
            s_guestPostingMessage = true;
            for (const auto& target : CollectBroadcastTargets(s_desktop)) {
                PushMessage(target.first, Msg, wParam, lParam, target.second);
            }
            s_guestPostingMessage = false;
            ForwardBroadcastToParent(Msg, wParam, lParam);
        }
        return 1;
    }
    // The desktop window belongs to another process on Windows, so a post to it
    // never reaches this queue. Nothing here pumps it; queued, such posts pile up
    // and every PeekMessage scans past them (dinput's activity notification).
    if (hw == 0x10001) return 1;
    hw = ResolveForeignHwnd(hw);
    if (Desktop::IsRemoteHwnd(hw) && s_desktop && s_desktop->IsRemote()) {
        return s_desktop->ForwardMessageToParent(hw, Msg, wParam, lParam) ? 1 : 0;
    }
    if (Msg == 0x0200 && wParam == 0 && lParam == 0) s_guestPostedMouseMoves.store(1); // coalesced with any pending move, so a flag not a count
    s_guestPostingMessage = true;
    PushMessage(hw, Msg, wParam, lParam);
    s_guestPostingMessage = false;
    // DIAG: trace ALL custom messages (0xC000-0xC002) through the queue
    if (Msg >= 0xC000 && Msg <= 0xC002) {
        uint32_t curThreadId = GetCurrentThreadId();
        uint32_t qsz = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
            qsz = (uint32_t)s_msgQueue.size();
        }
        uint32_t owner = 0;
        if (s_desktop) {
            VirtualWindow* win = s_desktop->GetWindow(hw);
            if (win) owner = win->ownerThreadId;
        }
        LOG_INFO << "[PostMessageA] DIAG msg=0x" << std::hex << Msg << std::dec
                 << " hwnd=" << hw << " callerThreadId=" << curThreadId
                 << " queue=" << qsz << " ownerThreadId=" << owner << std::endl;
    }
    return 1;
}

int PostMessageW(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    if (IsSyncOnlyMessage(Msg, wParam)) {
        guest::set_last_error(1159); // ERROR_MESSAGE_SYNC_ONLY
        return 0;
    }
    uint32_t hw = (uint32_t)(uintptr_t)hWnd;
    if (hw == 0xFFFF || hw == 0xFFFFFFFF) {
        if (Msg < 0x0400 || Msg >= 0xC000) {
            s_guestPostingMessage = true;
            for (const auto& target : CollectBroadcastTargets(s_desktop)) {
                PushMessage(target.first, Msg, wParam, lParam, target.second);
            }
            s_guestPostingMessage = false;
            ForwardBroadcastToParent(Msg, wParam, lParam);
        }
        return 1;
    }
    if (hw == 0x10001) return 1;
    hw = ResolveForeignHwnd(hw);
    if (Desktop::IsRemoteHwnd(hw) && s_desktop && s_desktop->IsRemote()) {
        return s_desktop->ForwardMessageToParent(hw, Msg, wParam, lParam) ? 1 : 0;
    } // GetDesktopWindow(): see MyPostMessageA
    if (Msg != 0x0113) // WM_TIMER - too spammy
        LOG_INFO << "[User32] PostMessageW Msg=" << std::hex << Msg << std::dec << std::endl;

    s_guestPostingMessage = true;
    PushMessage(hw, Msg, wParam, lParam);
    s_guestPostingMessage = false;
    return 1;
}

int PostThreadMessageA(uint32_t idThread, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    if (IsSyncOnlyMessage(Msg, wParam)) {
        guest::set_last_error(1159); // ERROR_MESSAGE_SYNC_ONLY
        return 0;
    }
    // Post to the thread's message queue (HWND=0/NULL usually for thread messages)
    // We treat all messages as going to the main thread queue for now since we are single threaded mostly
    LOG_INFO << "[User32] PostThreadMessageA Thread=" << idThread << " Msg=" << std::hex << Msg << std::dec << std::endl;
    
    // HWND 0 is often used for thread messages (no specific window)
    // But GetMessage retrieves them if hwnd param is NULL.
    s_guestPostingMessage = true;
    PushMessage(0, Msg, wParam, lParam, idThread);
    s_guestPostingMessage = false;
    return 1;
}

// Thread messages carry no strings, so W posts exactly like A. The old no-op
// stub dropped Unreal's ExitSplash WM_QUIT: the splash thread never destroyed
// its window (black box over the Vulkan-presented game).
int PostThreadMessageW(uint32_t idThread, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    return PostThreadMessageA(idThread, Msg, wParam, lParam);
}

// Plain text of an RTF document, as a RichEdit shows it: groups that are
// destinations (\fonttbl, \info, \stylesheet, anything starting with \*) are
// skipped, \par/\line/\tab become characters, \'xx is a byte in the document's
// code page and \uN is a Unicode character followed by \ucN fallback bytes.
static std::string RtfToPlainText(const std::string& rtf) {
    static const char* const kSkipDestinations[] = {
        "fonttbl", "colortbl", "stylesheet", "info", "pict", "object", "header", "footer",
        "headerl", "headerr", "headerf", "footerl", "footerr", "footerf", "listtable",
        "listoverridetable", "rsidtbl", "revtbl", "filetbl", "fldinst", "themedata",
        "colorschememapping", "datastore", "latentstyles", "xmlnstbl", "mmathPr", "generator",
        "pgdsctbl", "bkmkstart", "bkmkend", "footnote", "annotation", "nonshppict", "shp"};
    struct Group { bool skip; int uc; };
    std::vector<Group> stack{{false, 1}};
    std::string out;
    int pendingSkip = 0;        // fallback bytes still to drop after a \uN
    bool groupStart = false;    // just after '{': the next word may name a destination
    auto emit = [&](char c) {
        if (stack.back().skip) return;
        if (pendingSkip > 0) { pendingSkip--; return; }
        out += c;
    };
    const size_t n = rtf.size();
    for (size_t i = 0; i < n; i++) {
        const char c = rtf[i];
        if (c == '{') { stack.push_back(stack.back()); groupStart = true; continue; }
        if (c == '}') { if (stack.size() > 1) stack.pop_back(); groupStart = false; pendingSkip = 0; continue; }
        if (c == '\r' || c == '\n') continue; // raw line breaks are not text in RTF
        if (c != '\\') { emit(c); groupStart = false; continue; }
        if (i + 1 >= n) break;
        const char d = rtf[i + 1];
        if (d == '\\' || d == '{' || d == '}') { emit(d); i++; groupStart = false; continue; }
        if (d == '*') { stack.back().skip = true; i++; continue; } // ignorable destination
        if (d == '\'') {
            if (i + 3 < n) {
                const char hex[3] = {rtf[i + 2], rtf[i + 3], 0};
                emit((char)strtol(hex, nullptr, 16));
            }
            i += 3;
            groupStart = false;
            continue;
        }
        if (d == '~') { emit((char)0xA0); i++; continue; }   // non-breaking space
        if (d == '_') { emit('-'); i++; continue; }          // non-breaking hyphen
        if (d == '\r' || d == '\n') { emit('\n'); i++; continue; } // \<newline> = \par
        if (!std::isalpha((unsigned char)d)) { i++; continue; } // other control symbols (\-, \|, \:)
        // Control word: letters, optional signed number, optional space delimiter.
        size_t j = i + 1;
        while (j < n && std::isalpha((unsigned char)rtf[j])) j++;
        const std::string word = rtf.substr(i + 1, j - i - 1);
        bool hasNum = false;
        long num = 0;
        size_t k = j;
        if (k < n && (rtf[k] == '-' || std::isdigit((unsigned char)rtf[k]))) {
            size_t m = k + 1;
            while (m < n && std::isdigit((unsigned char)rtf[m])) m++;
            num = std::strtol(rtf.substr(k, m - k).c_str(), nullptr, 10);
            hasNum = true;
            k = m;
        }
        if (k < n && rtf[k] == ' ') k++;
        i = k - 1;
        if (groupStart) {
            for (const char* dst : kSkipDestinations)
                if (word == dst) { stack.back().skip = true; break; }
        }
        groupStart = false;
        if (word == "par" || word == "line" || word == "sect" || word == "page") emit('\n');
        else if (word == "tab") emit('\t');
        else if (word == "uc" && hasNum) stack.back().uc = (int)num;
        else if (word == "u" && hasNum) {
            const uint32_t cp = (uint32_t)(num < 0 ? num + 65536 : num);
            emit(cp < 0x100 ? (char)cp : '?');
            if (!stack.back().skip) pendingSkip = stack.back().uc;
        } else if (word == "bin" && hasNum && num > 0) {
            i += (size_t)num; // binary data
        }
    }
    // Trim surrounding blank lines/space like a single-paragraph edit shows them.
    const size_t a = out.find_first_not_of(" \t\n");
    const size_t b = out.find_last_not_of(" \t\n");
    return a == std::string::npos ? std::string() : out.substr(a, b - a + 1);
}

static int InsertListControlString(Desktop* desktop, uint32_t hwnd, uint32_t wParam,
                                   std::string item, const char* logTag) {
    VirtualWindow* win = desktop->GetWindow(hwnd);
    if (!win) return -1;
    const int requested = (int)(int32_t)wParam;
    const int count = (int)win->listItems.size();
    const int index = (requested < 0 || requested > count) ? count : requested;
    win->listItems.insert(win->listItems.begin() + index, std::move(item));
    win->listItemData.insert(win->listItemData.begin() + index, 0);
    if (win->listSelection >= index) ++win->listSelection;
    if (desktop->IsRemote())
        desktop->ForwardListBoxInsertString(hwnd, index, win->listItems[index]);
    LOG_INFO << logTag << " hwnd=" << hwnd << " index=" << index
             << " item='" << win->listItems[index] << "'" << std::endl;
    desktop->InvalidateWindow(hwnd);
    return index;
}

struct BroadcastSendState {
    std::vector<std::pair<uint32_t, uint32_t>> targets;
    size_t nextIdx = 0;
};
static std::unordered_map<uint32_t, BroadcastSendState> s_broadcastSendStates;
static std::mutex s_broadcastSendMutex;

static void BroadcastSendMessage(uint32_t Msg, uint32_t wParam, int32_t lParam, bool wide) {
    if (Msg >= 0x0400 && Msg < 0xC000) return;
    const uint32_t tid = GetCurrentThreadId();
    for (;;) {
        uint32_t targetHwnd = 0;
        {
            std::lock_guard<std::mutex> lock(s_broadcastSendMutex);
            auto it = s_broadcastSendStates.find(tid);
            if (it == s_broadcastSendStates.end()) {
                BroadcastSendState st;
                st.targets = CollectBroadcastTargets(s_desktop);
                it = s_broadcastSendStates.emplace(tid, std::move(st)).first;
            }
            if (it->second.nextIdx >= it->second.targets.size()) {
                s_broadcastSendStates.erase(it);
                break;
            }
            targetHwnd = it->second.targets[it->second.nextIdx].first;
        }
        s_lastCrossThreadSendDeferred = false;
        if (s_desktop && s_desktop->IsWindowOpen(targetHwnd)) {
            if (wide) SendMessageW((void*)(uintptr_t)targetHwnd, Msg, wParam, lParam);
            else SendMessageA((void*)(uintptr_t)targetHwnd, Msg, wParam, lParam);
        }
        if (s_lastCrossThreadSendDeferred) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(s_broadcastSendMutex);
            auto it = s_broadcastSendStates.find(tid);
            if (it != s_broadcastSendStates.end()) {
                it->second.nextIdx++;
            }
        }
    }
    ForwardBroadcastToParent(Msg, wParam, (uint32_t)lParam);
}

bool HandleListBoxMessageA(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, int& result) {
    if (!s_desktop) return false;
    VirtualWindow* w = s_desktop->GetWindow(hwnd);
    if (!w) return false;
    std::string cls = w->className;
    for (char& c : cls) c = (char)std::tolower((unsigned char)c);
    if (cls != "listbox" && cls != "atom:32771") return false;
    if (!((Msg >= 0x180 && Msg <= 0x1a1) || Msg == 0x1a7)) return false;

    if (Msg == 0x180) { // LB_ADDSTRING
        const bool ownerDraw = (w->style & 0x0030u /* LBS_OWNERDRAW* */) != 0;
        const bool hasStrings = (w->style & 0x0040u /* LBS_HASSTRINGS */) || !ownerDraw;
        std::string text = hasStrings ? guest::read_string((const char*)(uintptr_t)lParam) : std::string();
        const uint32_t parent = w->parentHandle;
        const uint32_t ctlId = w->controlId;
        int idx = (int)w->listItems.size();
        if ((w->style & 0x0002u /* LBS_SORT */) && idx > 0) {
            // Where the new item sorts: > 0 when existing item i belongs after it.
            // Without strings the parent decides through WM_COMPAREITEM; with them
            // the list compares the text itself, ignoring case.
            std::function<int(int)> compare;
            static thread_local uint32_t s_cmpAddr = 0;
            if (!hasStrings) {
                if (!s_cmpAddr) s_cmpAddr = guest::alloc(32);
                compare = [&](int i) -> int {
                    VirtualWindow* cur = s_desktop->GetWindow(hwnd);
                    if (!cur || !parent || !s_cmpAddr || i >= (int)cur->listItemData.size()) return 1;
                    // COMPAREITEMSTRUCT: CtlType, CtlID, hwndItem, itemID1, itemData1, itemID2, itemData2, dwLocaleId.
                    const uint32_t cis[8] = {2 /* ODT_LISTBOX */, ctlId, hwnd, (uint32_t)i, cur->listItemData[(size_t)i],
                                             0xFFFFFFFFu, lParam, 0};
                    guest::write(s_cmpAddr, cis, sizeof(cis));
                    return (int)SendMessageA((void*)(uintptr_t)parent, 0x0039 /* WM_COMPAREITEM */,
                                                          ctlId, (int32_t)s_cmpAddr);
                };
            } else {
                compare = [&](int i) -> int {
                    VirtualWindow* cur = s_desktop->GetWindow(hwnd);
                    if (!cur || i >= (int)cur->listItems.size()) return 1;
                    const std::string& a = cur->listItems[(size_t)i];
                    for (size_t k = 0; k < a.size() && k < text.size(); ++k) {
                        const int ca = std::tolower((unsigned char)a[k]), cb = std::tolower((unsigned char)text[k]);
                        if (ca != cb) return ca - cb;
                    }
                    return (int)a.size() - (int)text.size();
                };
            }
            // Halve the range, then one comparison against the last candidate
            // decides before or after it.
            int lo = 0, hi = idx - 1;
            bool exact = false;
            while (lo != hi) {
                const int mid = (lo + hi) / 2;
                const int res = compare(mid);
                if (res == 0) { lo = mid; exact = true; break; }
                if (res > 0) hi = mid; else lo = mid + 1;
            }
            idx = (exact || compare(lo) > 0) ? lo : lo + 1;
            w = s_desktop->GetWindow(hwnd);
            if (!w) { result = -1; return true; }
            idx = std::clamp(idx, 0, (int)w->listItems.size());
        }
        const bool append = idx == (int)w->listItems.size();
        w->listItems.insert(w->listItems.begin() + idx, text);
        w->listItemData.insert(w->listItemData.begin() + idx, (ownerDraw && !hasStrings) ? lParam : 0u);
        if (!append && w->listSelection >= idx) ++w->listSelection;
        if (s_desktop->IsRemote()) {
            if (append) s_desktop->ForwardListBoxAddString(hwnd, text);
            else s_desktop->ForwardListBoxInsertString(hwnd, idx, text);
        }
        if ((w->style & 0x0020u /* LBS_OWNERDRAWVARIABLE */) && parent) {
            static thread_local uint32_t s_measureAddr = 0;
            if (!s_measureAddr) s_measureAddr = guest::alloc(24);
            // With strings, itemData points at the list's own (UTF-16) copy of the
            // text rather than the caller's buffer. ANSI bytes widen one to one.
            static thread_local uint32_t s_textAddr = 0;
            constexpr uint32_t kTextChars = 512;
            uint32_t itemData = lParam;
            if (hasStrings) {
                if (!s_textAddr) s_textAddr = guest::alloc(kTextChars * 2);
                if (s_textAddr) {
                    std::vector<uint16_t> wide;
                    for (size_t k = 0; k < text.size() && k + 1 < kTextChars; ++k)
                        wide.push_back((uint8_t)text[k]);
                    wide.push_back(0);
                    guest::write(s_textAddr, wide.data(), (uint32_t)(wide.size() * 2));
                    itemData = s_textAddr;
                }
            }
            if (s_measureAddr) {
                // MEASUREITEMSTRUCT: CtlType, CtlID, itemID, itemWidth, itemHeight, itemData.
                const uint32_t mis[6] = {2 /* ODT_LISTBOX */, ctlId, (uint32_t)idx, 0,
                                         (uint32_t)w->listItemHeight, itemData};
                guest::write(s_measureAddr, mis, sizeof(mis));
                SendMessageA((void*)(uintptr_t)parent, 0x002C /* WM_MEASUREITEM */,
                                          ctlId, (int32_t)s_measureAddr);
            }
        }
        NotifyWinEvent(0x8000 /* EVENT_OBJECT_CREATE */, (HWND)(uintptr_t)hwnd,
                                    -4 /* OBJID_CLIENT */, (uint32_t)idx + 1);
        s_desktop->InvalidateWindow(hwnd);
        result = idx;
        return true;
    }
    if (Msg == 0x181) { // LB_INSERTSTRING
        result = InsertListControlString(s_desktop, hwnd, wParam,
            guest::read_string((const char*)(uintptr_t)lParam), "[ListBox] LB_INSERTSTRING");
        return true;
    }
    if (Msg == 0x182) { // LB_DELETESTRING
        int index = (int)wParam;
        if (index < 0 || index >= (int)w->listItems.size()) { result = -1; return true; }
        w->listItems.erase(w->listItems.begin() + index);
        w->listItemData.erase(w->listItemData.begin() + index);
        if (w->listSelection == index) w->listSelection = -1;
        else if (w->listSelection > index) w->listSelection--;
        int maxTop = 0;
        if (!w->listItems.empty()) {
            int viewH = w->rect.h - 2 * ClassicNc::ControlBorder(w->style, w->extStyle);
            int totalItemH = (int)w->listItems.size() * w->listItemHeight;
            if (totalItemH > viewH) maxTop = (totalItemH - viewH) / w->listItemHeight;
        }
        if (w->listCaretIndex == index && w->listCaretIndex > 0) w->listCaretIndex--;
        else if (w->listCaretIndex > index) w->listCaretIndex--;
        if (w->listCaretIndex >= (int)w->listItems.size())
            w->listCaretIndex = std::max(0, (int)w->listItems.size() - 1);
        if (w->listTopIndex > maxTop) w->listTopIndex = maxTop;
        NotifyWinEvent(0x8001 /* EVENT_OBJECT_DESTROY */, (HWND)(uintptr_t)hwnd,
                                    -4 /* OBJID_CLIENT */, (uint32_t)index + 1);
        s_desktop->InvalidateWindow(hwnd);
        result = (int)w->listItems.size();
        return true;
    }
    if (Msg == 0x184) { // LB_RESETCONTENT
        w->listItems.clear();
        w->listItemData.clear();
        w->listSelection = -1;
        w->listCaretIndex = 0;
        if (s_desktop->IsRemote()) s_desktop->ForwardListBoxResetContent(hwnd);
        s_desktop->InvalidateWindow(hwnd);
        result = 0;
        return true;
    }
    if (Msg == 0x185) { // LB_SETSEL
        int index = (int)(int32_t)lParam;
        bool select = (wParam != 0);
        if (index >= 0 && index < (int)w->listItems.size()) {
            if (select) w->listSelection = index;
            else if (w->listSelection == index) w->listSelection = -1;
            s_desktop->InvalidateWindow(hwnd);
        }
        result = 0;
        return true;
    }
    if (Msg == 0x186) { // LB_SETCURSEL
        int index = (int)(int32_t)wParam;
        if (index == -1) {
            w->listSelection = -1;
        w->listCaretIndex = 0;
            if (s_desktop->IsRemote()) s_desktop->ForwardListBoxSetCurSel(hwnd, -1);
            s_desktop->InvalidateWindow(hwnd);
            result = -1;
            return true;
        }
        if (index >= 0 && index < (int)w->listItems.size()) {
            if (s_desktop->IsRemote()) s_desktop->ForwardListBoxSetCurSel(hwnd, index);
            const bool ownerDraw = (w->style & 0x0030u /* LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE */) != 0;
            if (!ownerDraw && w->parentHandle) {
                void* hdc = GetDC((void*)(uintptr_t)hwnd);
                SendMessageA((void*)(uintptr_t)w->parentHandle, 0x0134 /* WM_CTLCOLORLISTBOX */,
                                          (uint32_t)(uintptr_t)hdc, (int32_t)hwnd);
                if (hdc) ReleaseDC((void*)(uintptr_t)hwnd, hdc);
            }
            // An owner-drawn list repaints the changed items itself; no WM_PAINT follows.
            ListBoxSetSelection(hwnd, index);
            if (!ownerDraw) s_desktop->InvalidateWindow(hwnd);
            result = index;
            return true;
        }
        result = -1;
        return true;
    }
    if (Msg == 0x188) { result = w->listSelection; return true; } // LB_GETCURSEL
    if (Msg == 0x18e) { result = w->listTopIndex; return true; } // LB_GETTOPINDEX
    if (Msg == 0x189) { // LB_GETTEXT
        int index = (int)(int32_t)wParam;
        if (index >= 0 && index < (int)w->listItems.size()) {
            const std::string& item = w->listItems[index];
            uint8_t* buf = guest::ptr((uintptr_t)lParam);
            if (buf) memcpy(buf, item.c_str(), item.size() + 1);
            result = (int)item.size();
            return true;
        }
        result = -1;
        return true;
    }
    if (Msg == 0x18a) { // LB_GETTEXTLEN
        int index = (int)(int32_t)wParam;
        result = (index >= 0 && index < (int)w->listItems.size()) ? (int)w->listItems[index].size() : -1;
        return true;
    }
    if (Msg == 0x18b) { result = (int)w->listItems.size(); return true; } // LB_GETCOUNT
    if (Msg == 0x18c || Msg == 0x18f) { // LB_SELECTSTRING / LB_FINDSTRING
        if (lParam && !w->listItems.empty()) {
            std::string prefix = guest::read_string((const char*)(uintptr_t)lParam);
            int startAfter = (int)(int32_t)wParam;
            int count = (int)w->listItems.size();
            for (int i = 0; i < count; i++) {
                int idx = (startAfter + 1 + i) % count;
                if (_strnicmp(w->listItems[idx].c_str(), prefix.c_str(), prefix.size()) == 0) {
                    if (Msg == 0x18c) { w->listSelection = idx; s_desktop->InvalidateWindow(hwnd); }
                    result = idx;
                    return true;
                }
            }
        }
        result = -1;
        return true;
    }
    if (Msg == 0x198) { // LB_GETITEMRECT
        if (!lParam) { result = -1; return true; }
        const int index = (int)(int32_t)wParam;
        const int count = (int)w->listItems.size();
        if (index < 0 || (index >= count && index != 0)) { result = -1; return true; }
        const int itemH = std::max(1, w->listItemHeight);
        const int border = ClassicNc::ControlBorder(w->style, w->extStyle);
        const bool hasScroll = (w->style & 0x00200000) && count * itemH > w->rect.h - 2 * border;
        const int clientW = std::max(0, w->rect.w - 2 * border - (hasScroll ? 16 : 0));
        const int top = (index - w->listTopIndex) * itemH;
        const int32_t rc[4] = {0, top, clientW, top + itemH};
        guest::write((uintptr_t)lParam, rc, sizeof(rc));
        result = 1;
        return true;
    }
    if (Msg == 0x199) { // LB_GETITEMDATA
        int index = (int)(int32_t)wParam;
        result = (index >= 0 && index < (int)w->listItemData.size()) ? (int)w->listItemData[index] : -1;
        return true;
    }
    if (Msg == 0x19a) { // LB_SETITEMDATA
        int index = (int)(int32_t)wParam;
        if (index >= 0 && index < (int)w->listItemData.size()) {
            w->listItemData[index] = (uint32_t)lParam;
            result = (int)(uint32_t)lParam;
            return true;
        }
        result = -1;
        return true;
    }
    if (Msg == 0x19e) { // LB_SETCARETINDEX
        int index = (int)(int32_t)wParam;
        if (index >= 0 && index < (int)w->listItems.size()) {
            w->listCaretIndex = index;
            result = 0;
            return true;
        }
        result = -1;
        return true;
    }
    if (Msg == 0x19f) { result = w->listCaretIndex; return true; } // LB_GETCARETINDEX
    if (Msg == 0x1a0 || Msg == 0x1a1) { // LB_SETITEMHEIGHT / LB_GETITEMHEIGHT
        if (Msg == 0x1a1) { result = w->listItemHeight; return true; }
        const int h = (int)(lParam & 0xFFFF);
        if (h <= 0 || h > 255) { result = -1; return true; }
        w->listItemHeight = h;
        w->ownerDrawMeasured = true;
        w->needsRepaint = true;
        result = 0;
        return true;
    }
    if (Msg == 0x1a7) { // LB_SETCOUNT
        if (!(w->style & 0x2000u /* LBS_NODATA */)) { result = -1; return true; }
        const size_t count = (size_t)wParam;
        w->listItems.resize(count);
        w->listItemData.resize(count, 0);
        if (!(w->style & 0x1000u /* LBS_DISABLENOSCROLL */)) {
            const int border = ClassicNc::ControlBorder(w->style, w->extStyle);
            const int pageItems = std::max(1, (w->rect.h - 2 * border) / std::max(1, w->listItemHeight));
            const bool needV = count > (size_t)pageItems;
            const bool hasV = (w->style & 0x00200000u) != 0;
            if (needV != hasV)
                SetFrameStyleBits(hwnd, needV ? 0x00200000u : 0u, needV ? 0u : 0x00200000u); // WS_VSCROLL
        }
        if (s_desktop->GetWindow(hwnd)) s_desktop->InvalidateWindow(hwnd);
        result = 0;
        return true;
    }
    return false;
}

bool HandleComboBoxMessageA(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, int& result) {
    if (!s_desktop || Msg < 0x143 || Msg > 0x151) return false;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return false;
    std::string cls = win->className;
    for (char& c : cls) c = (char)std::tolower((unsigned char)c);
    if (cls != "combobox" && cls != "atom:32773") return false;

    if (Msg == 0x143) { // CB_ADDSTRING
        std::string text = guest::read_string((const char*)(uintptr_t)lParam);
        win->listItems.push_back(text);
        win->listItemData.push_back(0);
        if (s_desktop->IsRemote()) s_desktop->ForwardListBoxAddString(hwnd, text);
        s_desktop->InvalidateWindow(hwnd);
        result = (int)(win->listItems.size() - 1);
        return true;
    }
    if (Msg == 0x14a) { // CB_INSERTSTRING
        result = InsertListControlString(
            s_desktop, hwnd, wParam,
            guest::read_string((const char*)(uintptr_t)lParam),
            "[ComboBox] CB_INSERTSTRING");
        return true;
    }
    if (Msg == 0x144) { // CB_DELETESTRING
        int index = (int)(int32_t)wParam;
        if (index < 0 || index >= (int)win->listItems.size()) { result = -1; return true; }
        win->listItems.erase(win->listItems.begin() + index);
        if (index < (int)win->listItemData.size()) win->listItemData.erase(win->listItemData.begin() + index);
        if (win->listSelection == index) win->listSelection = -1;
        else if (win->listSelection > index) win->listSelection--;
        if (win->listTopIndex > 0 && win->listTopIndex >= (int)win->listItems.size())
            win->listTopIndex = std::max(0, (int)win->listItems.size() - 1);
        s_desktop->InvalidateWindow(hwnd);
        result = (int)win->listItems.size();
        return true;
    }
    if (Msg == 0x146) { result = (int)win->listItems.size(); return true; } // CB_GETCOUNT
    if (Msg == 0x147) { result = win->listSelection; return true; } // CB_GETCURSEL
    if (Msg == 0x148) { // CB_GETLBTEXT
        int index = (int)(int32_t)wParam;
        if (index >= 0 && index < (int)win->listItems.size()) {
            const std::string& item = win->listItems[index];
            uint8_t* buf = guest::ptr((uintptr_t)lParam);
            if (buf) memcpy(buf, item.c_str(), item.size() + 1);
            result = (int)item.size();
            return true;
        }
        result = -1;
        return true;
    }
    if (Msg == 0x149) { // CB_GETLBTEXTLEN
        int index = (int)(int32_t)wParam;
        result = (index >= 0 && index < (int)win->listItems.size()) ? (int)win->listItems[index].size() : -1;
        return true;
    }
    if (Msg == 0x14b) { // CB_RESETCONTENT
        win->listItems.clear();
        win->listItemData.clear();
        win->listSelection = -1;
        if (s_desktop->IsRemote()) s_desktop->ForwardListBoxResetContent(hwnd);
        s_desktop->InvalidateWindow(hwnd);
        result = 0;
        return true;
    }
    if (Msg == 0x14c) { // CB_FINDSTRING
        if (lParam && !win->listItems.empty()) {
            std::string prefix = guest::read_string((const char*)(uintptr_t)lParam);
            int startAfter = (int)(int32_t)wParam;
            int count = (int)win->listItems.size();
            for (int i = 0; i < count; i++) {
                int idx = (startAfter + 1 + i) % count;
                if (_strnicmp(win->listItems[idx].c_str(), prefix.c_str(), prefix.size()) == 0) {
                    result = idx;
                    return true;
                }
            }
        }
        result = -1;
        return true;
    }
    if (Msg == 0x14e) { // CB_SETCURSEL
        int index = (int)(int32_t)wParam;
        if (index == -1) {
            win->listSelection = -1;
            if (win->comboListWindow)
                SendMessageA((void*)(uintptr_t)win->comboListWindow, 0x0186 /* LB_SETCURSEL */, (uint32_t)-1, 0);
            if (win->comboEditWindow)
                SetWindowTextA((void*)(uintptr_t)win->comboEditWindow, "");
            if (s_desktop->IsRemote()) s_desktop->ForwardListBoxSetCurSel(hwnd, -1);
            s_desktop->InvalidateWindow(hwnd);
            result = -1;
            return true;
        }
        if (index >= 0 && index < (int)win->listItems.size()) {
            win->listSelection = index;
            const std::string itemText = win->listItems[index];
            if ((win->style & 3) == 2) s_desktop->SetWindowTitle(hwnd, itemText);
            if (win->comboListWindow) {
                SendMessageA((void*)(uintptr_t)win->comboListWindow, 0x0186 /* LB_SETCURSEL */, (uint32_t)index, 0);
                SendMessageA((void*)(uintptr_t)win->comboListWindow, 0x0197 /* LB_SETTOPINDEX */, (uint32_t)index, 0);
            }
            if (win->comboEditWindow) {
                uint32_t addr = guest::alloc((uint32_t)itemText.size() + 1);
                if (addr) {
                    guest::write(addr, itemText.c_str(), itemText.size() + 1);
                    SendMessageA((void*)(uintptr_t)win->comboEditWindow, 0x000C /* WM_SETTEXT */, 0, (int32_t)addr);
                }
            }
            if (s_desktop->IsRemote()) s_desktop->ForwardListBoxSetCurSel(hwnd, index);
            s_desktop->InvalidateWindow(hwnd);
            result = index;
            return true;
        }
        result = -1;
        return true;
    }
    if (Msg == 0x14f) { // CB_SHOWDROPDOWN
        SetComboDropdownState(hwnd, wParam != 0);
        result = 1;
        return true;
    }
    if (Msg == 0x150) { // CB_GETITEMDATA
        int index = (int)(int32_t)wParam;
        result = (index >= 0 && index < (int)win->listItemData.size()) ? (int)win->listItemData[index] : -1;
        return true;
    }
    if (Msg == 0x151) { // CB_SETITEMDATA
        int index = (int)(int32_t)wParam;
        if (index >= 0 && index < (int)win->listItemData.size()) {
            win->listItemData[index] = (uint32_t)lParam;
            result = (int)(uint32_t)lParam;
            return true;
        }
        result = -1;
        return true;
    }
    return false;
}

bool HandleListComboMouseA(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, int& result) {
    (void)wParam;
    if (!s_desktop || (Msg != 0x0201 && Msg != 0x0202)) return false;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return false;
    std::string cls = win->className;
    for (char& c : cls) c = (char)std::tolower((unsigned char)c);
    const bool isComboBox = cls == "combobox" || cls == "atom:32773";
    const bool isListBox = cls == "listbox" || cls == "atom:32771";
    if (!isListBox && !isComboBox) return false;

    if (isComboBox && Msg == 0x0201) {
        if (!win->comboBoxOpen) {
            SetComboDropdownState(hwnd, true);
            win->comboBoxJustOpened = true;
            s_desktop->InvalidateWindow(hwnd);
            result = 1;
            return true;
        }
    }

    const int border = isComboBox ? 2 : ClassicNc::ControlBorder(win->style, win->extStyle);
    int itemsPerPage = (win->rect.h - 2 * border) / std::max(1, win->listItemHeight);
    if (itemsPerPage < 1) itemsPerPage = 1;
    int yPos = (int)(int16_t)((lParam >> 16) & 0xFFFF);
    int itemY = border;
    int clickedIndex = -1;
    for (int i = win->listTopIndex; i < (int)win->listItems.size() && i < win->listTopIndex + itemsPerPage; i++) {
        if (yPos >= itemY && yPos < itemY + win->listItemHeight) {
            clickedIndex = i;
            break;
        }
        itemY += win->listItemHeight;
    }

    if (isListBox && Msg == 0x0201) {
        if (GetFocusedWindow() != hwnd)
            SetFocusFromGuest((void*)(uintptr_t)hwnd);
        if (clickedIndex >= 0) {
            if ((win->style & 0x0001u /* LBS_NOTIFY */) && win->parentHandle) {
                SendMessageA((void*)(uintptr_t)win->parentHandle, 0x0131 /* WM_LBTRACKPOINT */,
                                          (uint32_t)clickedIndex, (int32_t)lParam);
            }
            SetCapture((void*)(uintptr_t)hwnd);
            ListBoxSetSelection(hwnd, clickedIndex);
            win = s_desktop->GetWindow(hwnd);
            if (win && !(win->style & 0x0030u /* LBS_OWNERDRAW* */)) s_desktop->InvalidateWindow(hwnd);
        }
        result = 0;
        return true;
    }

    if (Msg == 0x0202 && isListBox && (win->style & 0x8001u) == 0x0001u /* LBS_NOTIFY, not LBS_COMBOBOX */) {
        // The button-down already selected; releasing the capture it took ends
        // the click, and the parent hears LBN_SELCHANGE before this returns.
        const bool captured = (uint32_t)(uintptr_t)GetCapture() == hwnd;
        if (captured) ReleaseCapture();
        win = s_desktop->GetWindow(hwnd);
        if (win && clickedIndex >= 0 && clickedIndex != win->listSelection) {
            ListBoxSetSelection(hwnd, clickedIndex);
            win = s_desktop->GetWindow(hwnd);
            if (win && !(win->style & 0x0030u /* LBS_OWNERDRAW* */)) s_desktop->InvalidateWindow(hwnd);
        }
        if (captured && win && win->parentHandle) {
            SendMessageA((void*)(uintptr_t)win->parentHandle, 0x0111 /* WM_COMMAND */,
                                      (1u /* LBN_SELCHANGE */ << 16) | (win->controlId & 0xFFFF), (int32_t)hwnd);
        }
        result = 0;
        return true;
    }

    if (Msg == 0x0202) {
        if (isComboBox && win->comboBoxJustOpened) {
            win->comboBoxJustOpened = false;
            result = 0;
            return true;
        }
        if (isListBox) ReleaseCapture();
        if (clickedIndex >= 0) {
            win->listSelection = clickedIndex;
            if (isListBox) win->listCaretIndex = clickedIndex;
            if (isComboBox) win->comboBoxOpen = false;
            s_desktop->InvalidateWindow(hwnd);
            if (win->parentHandle != 0) {
                uint32_t wParam_cmd = (1u << 16) | (win->controlId & 0xFFFF);
                PushMessage(win->parentHandle, 0x0111, wParam_cmd, hwnd);
            }
        }
    }
    result = 0;
    return true;
}

int SendMessageA(void* hWnd, uint32_t Msg, uint32_t wParam, int32_t lParam) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (hwnd == 0xFFFF || hwnd == 0xFFFFFFFF) {
        BroadcastSendMessage(Msg, wParam, lParam, false);
        return 1;
    }
    SentTrapScope sentScope;
    {
        uint32_t sentResult = 0;
        if (CrossThreadSendMessage(sentScope, {"user32.dll", "SendMessageA", (void*)SendMessageA, 4},
                                   hwnd, Msg, wParam, (uint32_t)lParam, false, sentResult))
            return (int)sentResult;
    }
    InlineSentWakeGuard inlineWake(hwnd);
    
    // Log all SendMessage calls for debugging
    LOG_INFO << "[SendMessageA] hwnd=" << hwnd << " Msg=0x" << std::hex << Msg << std::dec << " wParam=" << wParam << " lParam=" << lParam << std::endl;
    
    if (hwnd == 0) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    hwnd = ResolveForeignHwnd(hwnd);
    // Another process's window (a child process's, mirrored here): its own
    // process runs the window procedure.
    if (s_desktop && !s_desktop->IsRemote() && s_desktop->ForwardMessageToClient(hwnd, Msg, wParam, (uint32_t)lParam))
        return 0;
    if (Desktop::IsRemoteHwnd(hwnd) && s_desktop && s_desktop->IsRemote()) {
        s_desktop->ForwardMessageToParent(hwnd, Msg, wParam, (uint32_t)lParam);
        return 0;
    }
    FireCallWndProcHook(hwnd, Msg, wParam, (uint32_t)lParam);

    // WM_SETICON
    if (Msg == 0x0080 && s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (win) {
            uint32_t oldIcon = (wParam == 0) ? win->windowIconBig : win->windowIconSmall; // ICON_BIG=0, ICON_SMALL/SMALL2!=0
            if (wParam == 0) {
                win->windowIconBig = (uint32_t)lParam;
            } else {
                win->windowIconSmall = (uint32_t)lParam;
            }
            s_desktop->InvalidateWindow(hwnd);
            return oldIcon;
        }
        return 0;
    }

    // Status bar (msctls_statusbar32) message handling
    if (s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        bool isStatusBar = win && (win->className == "msctls_statusbar32");
        if (isStatusBar) {
            const uint32_t SB_SETTEXTA = 0x0401;
            const uint32_t SB_SETPARTS = 0x0404;
            const uint32_t SB_GETPARTS = 0x0406;
            const uint32_t SB_GETRECT = 0x040A;
            const uint32_t SB_SETTEXTW = 0x040B;
            const uint32_t SB_SIMPLE = 0x0409;
            const uint32_t kWmSize = 0x0005;

            if (Msg == kWmSize) {
                int clientW = (int)(lParam & 0xFFFF);
                int clientH = (int)((lParam >> 16) & 0xFFFF);
                LOG_INFO << "[SendMessageW] StatusBar WM_SIZE enter hwnd=" << hwnd
                         << " client=" << clientW << "x" << clientH
                         << " parent=" << win->parentHandle << std::endl;

                if (clientW <= 0 || clientH <= 0) {
                    LOG_INFO << "[SendMessageW] StatusBar WM_SIZE zero-size no-op hwnd=" << hwnd << std::endl;
                    return 0;
                }

                int statusH = (win->rect.h > 0) ? win->rect.h : 22;
                win->rect.x = 0;
                win->rect.w = clientW;
                win->rect.y = std::max(0, clientH - statusH);
                win->needsRepaint = true;
                LOG_INFO << "[SendMessageW] StatusBar WM_SIZE applied hwnd=" << hwnd
                         << " rect=(" << win->rect.x << "," << win->rect.y
                         << "," << win->rect.w << "x" << win->rect.h << ")"
                         << std::endl;
                LOG_INFO << "[SendMessageW] StatusBar WM_SIZE return hwnd=" << hwnd << std::endl;
                return 0;
            }

            if (Msg == SB_SETPARTS) {
                int partCount = (int)wParam;
                if (partCount < 0) partCount = 0;
                LOG_INFO << "[SendMessageW] StatusBar SB_SETPARTS hwnd=" << hwnd
                         << " parts=" << partCount
                         << " edgesPtr=0x" << std::hex << lParam << std::dec << std::endl;

                std::vector<int32_t> edges;
                if (partCount > 0) {
                    edges.resize((size_t)partCount, win->rect.w);
                    if (lParam != 0) {
                        int32_t* guestEdges = (int32_t*)guest::ptr((uintptr_t)lParam);
                        LOG_INFO << "[SendMessageW] StatusBar SB_SETPARTS guestEdges=" << (void*)guestEdges << std::endl;
                        if (guestEdges) {
                            for (int i = 0; i < partCount; ++i) {
                                int32_t edge = guestEdges[i];
                                if (edge < 0) edge = win->rect.w; // -1 means right edge of control
                                edges[(size_t)i] = edge;
                            }
                        }
                    }
                }

                win->statusPartRightEdges = std::move(edges);
                size_t textCount = win->statusPartRightEdges.empty() ? 1 : win->statusPartRightEdges.size();
                win->statusPartTexts.resize(textCount);
                win->needsRepaint = true;
                LOG_INFO << "[SendMessageW] StatusBar SB_SETPARTS return hwnd=" << hwnd
                         << " textSlots=" << textCount << std::endl;
                return 1;
            }

            if (Msg == SB_GETPARTS) {
                int partCount = win->statusPartRightEdges.empty() ? 1 : (int)win->statusPartRightEdges.size();
                if (wParam > 0 && lParam != 0) {
                    int32_t* guestEdges = (int32_t*)guest::ptr((uintptr_t)lParam);
                    if (guestEdges) {
                        int copyCount = std::min((int)wParam, partCount);
                        for (int i = 0; i < copyCount; ++i) {
                            int32_t edge = (i < (int)win->statusPartRightEdges.size()) ? win->statusPartRightEdges[(size_t)i] : win->rect.w;
                            guestEdges[i] = edge;
                        }
                    }
                }
                return partCount;
            }

            if (Msg == SB_SIMPLE) {
                win->statusSimpleMode = (wParam != 0);
                win->needsRepaint = true;
                return 1;
            }

            if (Msg == SB_GETRECT) {
                if (lParam == 0) return 0;
                int part = (int)wParam;
                int partCount = win->statusPartRightEdges.empty() ? 1 : (int)win->statusPartRightEdges.size();
                if (part < 0 || part >= partCount) return 0;

                int32_t* rc = (int32_t*)guest::ptr((uintptr_t)lParam); // RECT: left, top, right, bottom
                if (!rc) return 0;

                int left = 0;
                int right = win->rect.w;
                if (!win->statusSimpleMode && !win->statusPartRightEdges.empty()) {
                    left = (part == 0) ? 0 : win->statusPartRightEdges[(size_t)(part - 1)];
                    right = win->statusPartRightEdges[(size_t)part];
                }
                rc[0] = left;
                rc[1] = 0;
                rc[2] = right;
                rc[3] = win->rect.h;
                return 1;
            }

            if (Msg == SB_SETTEXTA || Msg == SB_SETTEXTW) {
                uint32_t part = (wParam & 0xFF);
                std::string text;
                if (lParam != 0 && (uintptr_t)lParam >= 0x10000) {
                    if (Msg == SB_SETTEXTW) {
                        std::wstring textW = guest::read_wstring((const wchar_t*)(uintptr_t)lParam);
                        text.assign(textW.begin(), textW.end());
                    } else {
                        text = guest::read_string((const char*)(uintptr_t)lParam);
                    }
                }

                if (part == 0xFF) {
                    win->statusSimpleText = text;
                    win->title = text;
                } else {
                    size_t idx = (size_t)part;
                    size_t textCount = win->statusPartRightEdges.empty() ? 1 : win->statusPartRightEdges.size();
                    if (idx >= textCount) {
                        textCount = idx + 1;
                    }
                    if (win->statusPartTexts.size() < textCount) {
                        win->statusPartTexts.resize(textCount);
                    }
                    win->statusPartTexts[idx] = text;
                    if (idx == 0) {
                        win->title = text;
                    }
                }

                win->needsRepaint = true;
                return 1;
            }
        }
    }

    // STM_SETIMAGE (0x172) - unified handler
    if (Msg == 0x0172 && s_desktop) { // was split across two handlers; now unified
        uint32_t hBitmap = (uint32_t)lParam;
        LOG_INFO << "[SendMessageA] STM_SETIMAGE hwnd=" << hwnd << " type=" << wParam << " handle=" << hBitmap << std::endl;
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (win) {
            uint32_t oldImage = win->imageHandle;
            // imageType==0 means "no image" in render checks; use 3 as sentinel for IMAGE_BITMAP (wParam==0)
            win->imageType   = (wParam == 0) ? 3 : wParam;
            win->imageHandle = hBitmap;
            // For IMAGE_BITMAP: push pixels to framebuffer (BGRA already stored by LoadBitmapA)
            // Only Static controls should receive STM_SETIMAGE bitmaps. If this lands on a dialog/top-level
            // window, attaching a framebuffer would overlay and black out the entire client area.
            bool isStaticClass = (win->className == "Static" || win->className == "STATIC" || win->className == "atom:32772");
            if (wParam == 0 && Gdi32::s_bitmaps.count(hBitmap)) {
                if (isStaticClass) {
                    const Gdi32::GdiBitmap& bmp = Gdi32::s_bitmaps[hBitmap];
                    PR::IpcPerf::FrameSite site("user32.stm_setimage");
                    s_desktop->SetFramebuffer(hwnd, s_desktop->GetRenderer(), bmp.pixels.data(), bmp.width, bmp.height);
                    // A bitmap Static takes the image's size unless SS_CENTERIMAGE (the
                    // image is centered in the control as laid out) or SS_REALSIZECONTROL
                    // (the image is scaled to the control) keeps the control's size.
                    constexpr uint32_t kSsRealSizeControl = 0x40, kSsCenterImage = 0x200;
                    if (win->style & (kSsRealSizeControl | kSsCenterImage)) {
                        LOG_INFO << "[SendMessageA] STM_SETIMAGE keeps Static hwnd=" << hwnd << " at "
                                 << win->rect.w << "x" << win->rect.h << " (style 0x" << std::hex << win->style
                                 << std::dec << ")" << std::endl;
                        s_desktop->InvalidateWindow(hwnd);
                        return oldImage;
                    }
                    s_desktop->SetWindowRect(hwnd, win->rect.x, win->rect.y, bmp.width, bmp.height);
                    LOG_INFO << "[SendMessageA] STM_SETIMAGE resized Static hwnd=" << hwnd 
                             << " to bitmap size " << bmp.width << "x" << bmp.height << std::endl;
                    
                    // Also resize the parent window if the bitmap is larger than the parent's client area
                    if (win->parentHandle != 0) {
                        VirtualWindow* parentWin = s_desktop->GetWindow(win->parentHandle);
                        if (parentWin) {
                            // Check if parent is borderless (no WS_CAPTION and no WS_BORDER)
                            bool isBorderless = !(parentWin->style & (WS_CAPTION | WS_BORDER));
                            
                            int newParentWidth = bmp.width;
                            int newParentHeight = bmp.height;
                            
                            if (parentWin->rect.w < newParentWidth || parentWin->rect.h < newParentHeight) {
                                s_desktop->SetWindowRect(win->parentHandle, parentWin->rect.x, parentWin->rect.y, 
                                                        newParentWidth, newParentHeight);
                                LOG_INFO << "[SendMessageA] STM_SETIMAGE resized parent dialog hwnd=" << win->parentHandle 
                                         << " (borderless=" << isBorderless << ") to " << newParentWidth << "x" << newParentHeight << std::endl;
                            }
                        }
                    }
                } else {
                    LOG_INFO << "[SendMessageA] STM_SETIMAGE bitmap ignored for non-static class '"
                             << win->className << "' hwnd=" << hwnd << std::endl;
                }
            }
            s_desktop->InvalidateWindow(hwnd);
            return oldImage;
        }
    }
    
    // STM_SETICON (0x170)
    if (Msg == 0x0170 && s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (win) {
            uint32_t oldIcon = win->imageHandle;
            win->imageHandle = wParam;
            win->imageType = 1; // IMAGE_ICON
            LOG_INFO << "[SendMessageA] STM_SETICON hwnd=" << hwnd << " hIcon=" << wParam << std::endl;
            s_desktop->InvalidateWindow(hwnd);
            return oldIcon;
        }
    }

    // EM_STREAMIN (0x0449) - RICHEDIT text streaming
    if (Msg == 0x0449) {
        LOG_INFO << "[SendMessageA] EM_STREAMIN hwnd=" << hwnd << " format=" << wParam << std::endl;

        // EDITSTREAM structure: dwCookie (4), dwError (4), pfnCallback (4)
        uint8_t* esPtr = guest::ptr((uintptr_t)lParam);
        if (esPtr) {
            uint32_t dwCookie = *(uint32_t*)(esPtr);
            uint32_t pfnCallback = *(uint32_t*)(esPtr + 8);

            LOG_INFO << "[SendMessageA] EM_STREAMIN callback=0x" << std::hex << pfnCallback << std::dec << std::endl;

            // Allocate a buffer in guest memory for the callback
            std::string rtfData;
            const int bufSize = 1024;
            uint32_t bufAddr = guest::alloc(bufSize + 4); // buffer + pcb
            if (bufAddr) {
                uint8_t* buf = guest::ptr(bufAddr);
                uint32_t pcbAddr = bufAddr + bufSize;

                bool done = false;
                while (!done && rtfData.length() < 65536) {
                    // Call the callback: DWORD callback(dwCookie, pbBuff, cb, pcb)
                    uint32_t result = guest::call(pfnCallback, {dwCookie, bufAddr, bufSize, pcbAddr});

                    uint32_t bytesRead = *(uint32_t*)guest::ptr(pcbAddr);
                    if (result != 0 || bytesRead == 0) {
                        done = true;
                    } else {
                        rtfData.append((char*)buf, bytesRead);
                    }
                }

                // Note: Not freeing bufAddr - small leak but acceptable for this use case

                const std::string plainText = RtfToPlainText(rtfData);

                LOG_INFO << "[SendMessageA] EM_STREAMIN extracted text: '" << plainText.substr(0, 100) << "'" << std::endl;

                if (s_desktop && !plainText.empty()) {
                    s_desktop->SetWindowTitle(hwnd, plainText);
                }
            }
        }
        return 0;
    }

    if (Msg == 0x000C) { // WM_SETTEXT
        std::string text = guest::read_string((const char*)(uintptr_t)lParam);
        LOG_INFO << "[SendMessageA] WM_SETTEXT hwnd=" << hwnd << " text='" << text << "'" << std::endl;
        // A window with its own procedure gets the message too: controls that draw
        // their own caption redraw it from WM_SETTEXT (a DirectDraw UI library's
        // buttons kept showing their template placeholder text).
        if (!HasGuestTextHandler(hwnd)) return DefWindowProcA((HWND)(uintptr_t)hwnd, Msg, wParam, (uint32_t)lParam);
    }
    // A button without a procedure of its own gets the Button class's handling
    // here; one with a procedure (subclassed or superclassed) gets the message
    // and reaches the same handling through CallWindowProc/DefWindowProc.
    if (((Msg >= 0x00F0 && Msg <= 0x00F7) || Msg == 0x0087) && !HasGuestTextHandler(hwnd)) {
        long buttonResult = 0;
        if (HandleButtonMessage(hwnd, Msg, wParam, (uint32_t)lParam, buttonResult)) return (int)buttonResult;
    }
    if (Msg == 0x00C2) { // EM_REPLACESEL - used to insert/append text in edit controls
        std::string text = guest::read_string((const char*)(uintptr_t)lParam);
        LOG_INFO << "[SendMessageA] EM_REPLACESEL hwnd=" << hwnd << " text='" << text.substr(0, 100) << "'" << std::endl;
        if (s_desktop) {
            VirtualWindow* win = s_desktop->GetWindow(hwnd);
            if (win) {
                // Append to existing text (simplified - ignores selection)
                std::string newText = win->title + text;
                s_desktop->SetWindowTitle(hwnd, newText);
            }
        }
        return 0;
    }
    if (Msg == 0x000D) { // WM_GETTEXT
        return GetWindowTextA(hWnd, (char*)(uintptr_t)lParam, (int)wParam);
    }
    if (Msg == 0x000E) { // WM_GETTEXTLENGTH
        if (!s_desktop) return 0;
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        return win ? (int)win->title.length() : 0;
    }

    if (((Msg >= 0x180 && Msg <= 0x1a1) || Msg == 0x1a7) && !HasGuestTextHandler(hwnd)) {
        int lbResult = 0;
        if (HandleListBoxMessageA(hwnd, Msg, wParam, (uint32_t)lParam, lbResult)) return lbResult;
    }

    if (Msg >= 0x143 && Msg <= 0x151 && !HasGuestTextHandler(hwnd)) {
        int cbResult = 0;
        if (HandleComboBoxMessageA(hwnd, Msg, wParam, (uint32_t)lParam, cbResult)) return cbResult;
    }

    if ((Msg == 0x0201 || Msg == 0x0202) && s_desktop && !HasGuestTextHandler(hwnd)) { // WM_LBUTTONDOWN or WM_LBUTTONUP
        int mouseResult = 0;
        if (HandleListComboMouseA(hwnd, Msg, wParam, (uint32_t)lParam, mouseResult)) return mouseResult;
    }

    // Synchronous call if it's a guest window
    {
        uint32_t wndProc = GetWindowProc(hwnd);
        bool isDialog = IsDialogWindow(hwnd);

        if (isDialog) {
            if (s_inGuestWndProc && !MustSendSynchronously(Msg)) {
                LOG_INFO << "[SendMessageA] Re-entrant dialog call to hwnd=" << hwnd
                         << " Msg=0x" << std::hex << Msg << std::dec << " - posting instead" << std::endl;
                PushMessage(hwnd, Msg, wParam, (uint32_t)lParam);
                return 0;
            }
            LOG_INFO << "[User32] SendMessageA dialog route hwnd=" << hwnd
                     << " subclass=0x" << std::hex << wndProc
                     << " dlgproc=0x" << GetDialogProc(hwnd) << std::dec << std::endl;
            return (int)CallDialogMessage(hwnd, Msg, wParam, (uint32_t)lParam);
        }

        if (wndProc != 0 && wndProc < 0xF0000000u) {
            // Guard against re-entrant InvokeGuest (same freeze issue as SendMessageW)
            if (s_inGuestWndProc && !MustSendSynchronously(Msg)) {
                LOG_INFO << "[SendMessageA] Re-entrant call to hwnd=" << hwnd
                         << " Msg=0x" << std::hex << Msg << std::dec << " — posting instead" << std::endl;
                PushMessage(hwnd, Msg, wParam, (uint32_t)lParam);
                return 0;
            }
            LOG_INFO << "[User32] SendMessageA invoking guest WndProc at 0x" << std::hex << wndProc << std::dec << " hwnd=" << hwnd << std::endl;
            uint32_t result = guest::call(wndProc, {hwnd, Msg, wParam, (uint32_t)lParam});
            if (Msg == 0x000F || Msg == 0x0014) {
                LOG_INFO << "[SendMessageA] guest WndProc result hwnd=" << hwnd
                         << " msg=0x" << std::hex << Msg
                         << " -> 0x" << result << std::dec << std::endl;
            }
            return (int)result;
        } else {
            // No WndProc found - this might be a system class (like 'mdiclient')
            // Fall back to DefWindowProcA to handle basic messages
            // A host edit control takes its EM_* messages here too (those without
            // strings; EditWndProc reads text parameters as UTF-16).
            if (Msg >= 0x00B0 && Msg <= 0x00DA && Msg != 0x00C2 /* EM_REPLACESEL */ && Msg != 0x00C4 /* EM_GETLINE */ &&
                s_desktop) {
                VirtualWindow* ew = s_desktop->GetWindow(hwnd);
                if ((ew && ew->className == "Edit") ||
                    (s_windowToClass.count(hwnd) && s_windowToClass[hwnd] == kEditClassAtom))
                    return EditWndProc(hwnd, Msg, wParam, (uint32_t)lParam);
            }
            LOG_INFO << "[SendMessageA] No WndProc for hwnd=" << hwnd << ", using DefWindowProcA" << std::endl;
            return DefWindowProcA((HWND)(uintptr_t)hwnd, Msg, wParam, lParam);
        }
    }

    // Fallback for when engine is not available
    return DefWindowProcA((HWND)(uintptr_t)hwnd, Msg, wParam, lParam);

}

int SendMessageW(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (hwnd == 0xFFFF || hwnd == 0xFFFFFFFF) {
        BroadcastSendMessage(Msg, wParam, lParam, true);
        return 1;
    }
    if (hwnd == 0) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    hwnd = ResolveForeignHwnd(hwnd);
    // Another process's window (a child process's, mirrored here): its own
    // process runs the window procedure.
    if (s_desktop && !s_desktop->IsRemote() && s_desktop->ForwardMessageToClient(hwnd, Msg, wParam, (uint32_t)lParam))
        return 0;
    if (Desktop::IsRemoteHwnd(hwnd) && s_desktop && s_desktop->IsRemote()) {
        s_desktop->ForwardMessageToParent(hwnd, Msg, wParam, lParam);
        return 0;
    }
    SentTrapScope sentScope;
    {
        uint32_t sentResult = 0;
        if (CrossThreadSendMessage(sentScope, {"user32.dll", "SendMessageW", (void*)SendMessageW, 4},
                                   hwnd, Msg, wParam, lParam, true, sentResult))
            return (int)sentResult;
    }
    InlineSentWakeGuard inlineWake(hwnd);
    FireCallWndProcHook(hwnd, Msg, wParam, lParam);
    LOG_INFO << "[SendMessageW] hwnd=" << hwnd << " Msg=0x" << std::hex << Msg << std::dec
             << " wParam=" << wParam << " lParam=" << lParam << std::endl;

    // Host-rendered common controls do not need synchronous zero-size WM_SIZE handling.
    // Some apps send this during parent WM_SIZE and WHPX stalls if we do extra routing here.
    if (Msg == 0x0005 && lParam == 0 && s_desktop) { // WM_SIZE
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (win && (win->className == "msctls_statusbar32" || win->className == "ToolbarWindow32")) {
            LOG_INFO << "[SendMessageW] Early zero-size WM_SIZE no-op hwnd=" << hwnd
                     << " class='" << win->className << "'" << std::endl;
            return 0;
        }
    }

    if (Msg == 0x0404 && s_desktop) { // SB_SETPARTS
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (win && win->className == "msctls_statusbar32") {
            int partCount = (int)wParam;
            if (partCount < 0) partCount = 0;
            win->statusPartRightEdges.assign((size_t)partCount, win->rect.w);
            win->statusPartTexts.resize(partCount > 0 ? (size_t)partCount : 1);
            win->needsRepaint = true;
            LOG_INFO << "[SendMessageW] Early SB_SETPARTS no-op hwnd=" << hwnd
                     << " parts=" << partCount << std::endl;
            return 1;
        }
    }

    // WM_SETICON
    if (Msg == 0x0080 && s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (win) {
            uint32_t oldIcon = (wParam == 0) ? win->windowIconBig : win->windowIconSmall; // ICON_BIG=0, ICON_SMALL/SMALL2!=0
            if (wParam == 0) {
                win->windowIconBig = lParam;
            } else {
                win->windowIconSmall = lParam;
            }
            s_desktop->InvalidateWindow(hwnd);
            return oldIcon;
        }
        return 0;
    }

    // Status bar (msctls_statusbar32) message handling
    if (s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        bool isStatusBar = win && (win->className == "msctls_statusbar32");
        bool isToolbar = win && (win->className == "ToolbarWindow32");

        if (Msg == 0x0005) { // WM_SIZE
            uint32_t wndProc = GetWindowProc(hwnd);
            LOG_INFO << "[SendMessageW] WM_SIZE target hwnd=" << hwnd
                     << " class='" << (win ? win->className : std::string())
                     << "' wndProc=0x" << std::hex << wndProc << std::dec
                     << " inGuestWndProc=" << (s_inGuestWndProc ? 1 : 0)
                     << std::endl;
        }

        if (isStatusBar) {
            const uint32_t SB_SETTEXTA = 0x0401;
            const uint32_t SB_SETPARTS = 0x0404;
            const uint32_t SB_GETPARTS = 0x0406;
            const uint32_t SB_GETRECT = 0x040A;
            const uint32_t SB_SETTEXTW = 0x040B;
            const uint32_t SB_SIMPLE = 0x0409;
            const uint32_t kWmSize = 0x0005;

            if (Msg == kWmSize) {
                int clientW = (int)(lParam & 0xFFFF);
                int clientH = (int)((lParam >> 16) & 0xFFFF);

                if ((clientW <= 0 || clientH <= 0) && win->parentHandle != 0) {
                    VirtualWindow* parent = s_desktop->GetWindow(win->parentHandle);
                    if (parent) s_desktop->GetGuestClientSize(*parent, clientW, clientH);
                }

                if (clientW > 0 && clientH > 0) {
                    int statusH = (win->rect.h > 0) ? win->rect.h : 22;
                    win->rect.x = 0;
                    win->rect.w = clientW;
                    win->rect.y = std::max(0, clientH - statusH);
                    s_desktop->InvalidateWindow(hwnd);
                }
                return 0;
            }

            if (Msg == SB_SETPARTS) {
                int partCount = (int)wParam;
                if (partCount < 0) partCount = 0;

                std::vector<int32_t> edges;
                if (partCount > 0) {
                    edges.resize((size_t)partCount, win->rect.w);
                    if (lParam != 0) {
                        int32_t* guestEdges = (int32_t*)guest::ptr((uintptr_t)lParam);
                        if (guestEdges) {
                            for (int i = 0; i < partCount; ++i) {
                                int32_t edge = guestEdges[i];
                                if (edge < 0) edge = win->rect.w; // -1 means right edge of control
                                edges[(size_t)i] = edge;
                            }
                        }
                    }
                }

                win->statusPartRightEdges = std::move(edges);
                size_t textCount = win->statusPartRightEdges.empty() ? 1 : win->statusPartRightEdges.size();
                win->statusPartTexts.resize(textCount);
                s_desktop->InvalidateWindow(hwnd);
                return 1;
            }

            if (Msg == SB_GETPARTS) {
                int partCount = win->statusPartRightEdges.empty() ? 1 : (int)win->statusPartRightEdges.size();
                if (wParam > 0 && lParam != 0) {
                    int32_t* guestEdges = (int32_t*)guest::ptr((uintptr_t)lParam);
                    if (guestEdges) {
                        int copyCount = std::min((int)wParam, partCount);
                        for (int i = 0; i < copyCount; ++i) {
                            int32_t edge = (i < (int)win->statusPartRightEdges.size()) ? win->statusPartRightEdges[(size_t)i] : win->rect.w;
                            guestEdges[i] = edge;
                        }
                    }
                }
                return partCount;
            }

            if (Msg == SB_SIMPLE) {
                win->statusSimpleMode = (wParam != 0);
                s_desktop->InvalidateWindow(hwnd);
                return 1;
            }

            if (Msg == SB_GETRECT) {
                if (lParam == 0) return 0;
                int part = (int)wParam;
                int partCount = win->statusPartRightEdges.empty() ? 1 : (int)win->statusPartRightEdges.size();
                if (part < 0 || part >= partCount) return 0;

                int32_t* rc = (int32_t*)guest::ptr((uintptr_t)lParam); // RECT: left, top, right, bottom
                if (!rc) return 0;

                int left = 0;
                int right = win->rect.w;
                if (!win->statusSimpleMode && !win->statusPartRightEdges.empty()) {
                    left = (part == 0) ? 0 : win->statusPartRightEdges[(size_t)(part - 1)];
                    right = win->statusPartRightEdges[(size_t)part];
                }
                rc[0] = left;
                rc[1] = 0;
                rc[2] = right;
                rc[3] = win->rect.h;
                return 1;
            }

            if (Msg == SB_SETTEXTA || Msg == SB_SETTEXTW) {
                uint32_t part = (wParam & 0xFF);
                std::string text;
                if (lParam != 0 && (uintptr_t)lParam >= 0x10000) {
                    if (Msg == SB_SETTEXTW) {
                        std::wstring textW = guest::read_wstring((const wchar_t*)(uintptr_t)lParam);
                        text.assign(textW.begin(), textW.end());
                    } else {
                        text = guest::read_string((const char*)(uintptr_t)lParam);
                    }
                }

                if (part == 0xFF) {
                    win->statusSimpleText = text;
                    win->title = text;
                } else {
                    size_t idx = (size_t)part;
                    size_t textCount = win->statusPartRightEdges.empty() ? 1 : win->statusPartRightEdges.size();
                    if (idx >= textCount) {
                        textCount = idx + 1;
                    }
                    if (win->statusPartTexts.size() < textCount) {
                        win->statusPartTexts.resize(textCount);
                    }
                    win->statusPartTexts[idx] = text;
                    if (idx == 0) {
                        win->title = text;
                    }
                }

                s_desktop->InvalidateWindow(hwnd);
                return 1;
            }
        }

        if (isToolbar && Msg == 0x0005) { // WM_SIZE
            int clientW = (int)(lParam & 0xFFFF);
            int clientH = (int)((lParam >> 16) & 0xFFFF);
            LOG_INFO << "[SendMessageW] Toolbar WM_SIZE enter hwnd=" << hwnd
                     << " client=" << clientW << "x" << clientH
                     << " parent=" << win->parentHandle << std::endl;

            if (clientW <= 0 || clientH <= 0) {
                LOG_INFO << "[SendMessageW] Toolbar WM_SIZE zero-size no-op hwnd=" << hwnd << std::endl;
                return 0;
            }

            int toolbarH = (win->rect.h > 0) ? win->rect.h : 28;
            win->rect.x = 0;
            win->rect.y = 0;
            win->rect.w = clientW;
            win->rect.h = toolbarH;
            win->needsRepaint = true;
            LOG_INFO << "[SendMessageW] Toolbar WM_SIZE applied hwnd=" << hwnd
                     << " rect=(" << win->rect.x << "," << win->rect.y
                     << "," << win->rect.w << "x" << win->rect.h << ")"
                     << std::endl;
            LOG_INFO << "[SendMessageW] Toolbar WM_SIZE return hwnd=" << hwnd << std::endl;
            return 0;
        }
    }

    // Static/button messages without string payloads: same host handling as
    // SendMessageA. Unreal (Unicode) sets its logo bitmaps with STM_SETIMAGE.
    if (Msg == 0x0170 || Msg == 0x0172 || (Msg >= 0x00F0 && Msg <= 0x00F3)) {
        VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
        std::string cls = win ? win->className : std::string();
        std::transform(cls.begin(), cls.end(), cls.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        if (cls == "static" || cls == "atom:32772" || cls == "button" || cls == "atom:32768") {
            return SendMessageA(hWnd, Msg, wParam, (int32_t)lParam);
        }
    }

    if (Msg == 0x000C) { // WM_SETTEXT
        std::wstring textW = guest::read_wstring((const wchar_t*)(uintptr_t)lParam);
        std::string text(textW.begin(), textW.end());
        LOG_INFO << "[SendMessageW] WM_SETTEXT hwnd=" << hwnd << " text='" << text << "'" << std::endl;
        if (!HasGuestTextHandler(hwnd)) return DefWindowProcW((HWND)(uintptr_t)hwnd, Msg, wParam, lParam);
    }
    if (Msg == 0x000D) { // WM_GETTEXT
        if (!s_desktop) return 0;
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (!win) return 0;
        return WriteGuestUtf16(lParam, win->title, (size_t)wParam);
    }
    if (Msg == 0x000E) { // WM_GETTEXTLENGTH
        if (!s_desktop) return 0;
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        return win ? (int)win->title.length() : 0;
    }
      
    // Synchronous call if it's a guest window
    {
        uint32_t wndProc = GetWindowProc(hwnd);
        bool isDialog = IsDialogWindow(hwnd);

        // Guard against re-entrant InvokeGuest: if we're already inside a guest WndProc
        // (called from DispatchMessage), post the message instead of nesting.
        // WHPX doesn't handle nested InvokeGuest reliably.
        if (s_inGuestWndProc && (wndProc != 0 || isDialog) && !MustSendSynchronously(Msg)) {
            LOG_INFO << "[SendMessageW] Re-entrant call to hwnd=" << hwnd
                     << " Msg=0x" << std::hex << Msg << std::dec << " — posting instead of nesting" << std::endl;
            PushMessage(hwnd, Msg, wParam, lParam);
            return 0;
        }

        if (isDialog) {
            LOG_INFO << "[User32] SendMessageW dialog route hwnd=" << hwnd
                     << " subclass=0x" << std::hex << wndProc
                     << " dlgproc=0x" << GetDialogProc(hwnd) << std::dec << std::endl;
            return (int)CallDialogMessage(hwnd, Msg, wParam, lParam);
        }

        if (wndProc != 0 && wndProc < 0xF0000000u) {
            LOG_INFO << "[User32] SendMessageW invoking guest WndProc at 0x" << std::hex << wndProc << std::dec << " hwnd=" << hwnd << std::endl;
            uint32_t result = guest::call(wndProc, {hwnd, Msg, wParam, lParam});
            return (int)result;
        } else {
            // No guest WndProc (common for predefined controls like Edit/Button/Static).
            // Route known host-rendered controls through their host wndproc first.
            if (s_windowToClass.count(hwnd) && s_windowToClass[hwnd] == kEditClassAtom) { // Edit
                LOG_INFO << "[SendMessageW] No guest WndProc for Edit hwnd=" << hwnd
                         << ", using EditWndProc" << std::endl;
                return EditWndProc(hwnd, Msg, wParam, lParam);
            }
            if (s_desktop) {
                VirtualWindow* win = s_desktop->GetWindow(hwnd);
                if (win && win->className == "Edit") {
                    LOG_INFO << "[SendMessageW] No guest WndProc for class Edit hwnd=" << hwnd
                             << ", using EditWndProc" << std::endl;
                    return EditWndProc(hwnd, Msg, wParam, lParam);
                }
            }

            // Otherwise use default handling.
            LOG_INFO << "[SendMessageW] No WndProc for hwnd=" << hwnd << ", using DefWindowProcW" << std::endl;
            return (int)DefWindowProcW((HWND)(uintptr_t)hwnd, Msg, wParam, lParam);
        }
    }

    // Fallback for when engine is not available
    return (int)DefWindowProcW((HWND)(uintptr_t)hwnd, Msg, wParam, lParam);
}

uint32_t SendMessageTimeoutA(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, uint32_t fuFlags, uint32_t uTimeout, uint32_t* lpdwResult) {
    (void)fuFlags; (void)uTimeout;
    const uint32_t hw = (uint32_t)(uintptr_t)hWnd;
    if (hw != 0xFFFF && hw != 0xFFFFFFFF && !IsWindow(hWnd)) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        if (lpdwResult) guest::wr32((uintptr_t)lpdwResult, 0);
        return 0;
    }
    int res = SendMessageA(hWnd, Msg, wParam, (int32_t)lParam);
    if (lpdwResult) guest::wr32((uintptr_t)lpdwResult, (uint32_t)res);
    return 1;
}


struct PendingMsgWait {
    std::vector<uint32_t> handles;
    uint32_t timeoutMs = 0;
    uint32_t startTick = 0;
    uint32_t wakeMask = 0;
};
static std::map<uint32_t, PendingMsgWait> s_pendingMsgWaits;
static std::mutex s_pendingMsgWaitMutex;

uint32_t MsgWaitForMultipleObjects(uint32_t nCount, const void* pHandles, int fWaitAll, uint32_t dwMilliseconds, uint32_t dwWakeMask) {
    SentTrapScope sentScope;
    if (DeliverSentMessages(sentScope, {"user32.dll", "MsgWaitForMultipleObjects", (void*)MsgWaitForMultipleObjects, 5})) return 0;
    if (ConsumeSentMessageWake(sentScope) || ConsumeInlineSentWake(GetCurrentThreadId(), dwWakeMask)) {
        std::lock_guard<std::mutex> lock(s_pendingMsgWaitMutex);
        s_pendingMsgWaits.erase(GetCurrentThreadId());
        return nCount;
    }
    // Win32 docs, MsgWaitForMultipleObjects:
    //   Returns when any/all handles signaled OR input of dwWakeMask type
    //   arrives OR timeout elapses.
    //   Return WAIT_OBJECT_0..+nCount-1 for handle[index], WAIT_OBJECT_0+nCount
    //   for input, WAIT_TIMEOUT for timeout, 0xFFFFFFFF on error.
    //
    // Replaces the previous Allegro-specific alternation hack (returning 0/1
    // in sequence) with a proper implementation that honors dwWakeMask,
    // fWaitAll, and dwMilliseconds. A successful wait claims the selected
    // mutex or semaphore, just like WaitForMultipleObjects.
    static int s_msgWaitEntryLogBudget = 0;
    if (s_msgWaitEntryLogBudget < 8) {
        s_msgWaitEntryLogBudget++;
        LOG_INFO << "[User32] MsgWaitForMultipleObjects nCount=" << nCount
                 << " fWaitAll=" << fWaitAll
                 << " ms=" << dwMilliseconds
                 << " dwWakeMask=0x" << std::hex << dwWakeMask << std::dec << std::endl;
    }

    const uint32_t tid = GetCurrentThreadId();
    const uint32_t kernelThread = guest::current_thread_handle();
    const bool infinite = (dwMilliseconds == 0xFFFFFFFF);

    // Read handle array from guest memory.
    std::vector<uint32_t> handles;
    handles.reserve(nCount);
    if (pHandles) {
        for (uint32_t i = 0; i < nCount; ++i) {
            handles.push_back(guest::rd32((uintptr_t)pHandles + i * 4));
        }
    }

    uint32_t startTick = 0;
    if (!infinite) {
        std::lock_guard<std::mutex> lock(s_pendingMsgWaitMutex);
        auto it = s_pendingMsgWaits.find(tid);
        if (it == s_pendingMsgWaits.end() ||
            it->second.handles != handles ||
            it->second.timeoutMs != dwMilliseconds ||
            it->second.wakeMask != dwWakeMask) {

            PendingMsgWait wait;
            wait.handles = handles;
            wait.timeoutMs = dwMilliseconds;
            wait.startTick = GetGuestTickCount();
            wait.wakeMask = dwWakeMask;
            s_pendingMsgWaits[tid] = wait;
            startTick = wait.startTick;
        } else {
            startTick = it->second.startTick;
        }
    }

    auto clearPendingWait = [&]() {
        if (!infinite) {
            std::lock_guard<std::mutex> lock(s_pendingMsgWaitMutex);
            s_pendingMsgWaits.erase(tid);
        }
    };

    // Test whether a single handle is in a signaled state (read-only, no claim).
    auto isHandleSignaled = [&](uint32_t handle) -> bool {
        return nt_object_signaled(handle, kernelThread);
    };

    auto anyHandleSignaled = [&]() -> int {
        for (uint32_t i = 0; i < handles.size(); ++i)
            if (isHandleSignaled(handles[i])) return (int)i;
        return -1;
    };
    auto allHandlesSignaled = [&]() -> bool {
        for (uint32_t i = 0; i < handles.size(); ++i)
            if (!isHandleSignaled(handles[i])) return false;
        return true;
    };

    auto consumeHandle = [&](uint32_t handle) {
        nt_object_consume(handle, kernelThread);
    };

    // Service host events + timers so the SDL window stays responsive and
    // WM_TIMER delivery can advance.
    if (s_instance) PumpSDLEvents();
    ProcessTimers();

    // 1. Handle signaling.
    if (fWaitAll) {
        if (!handles.empty() && allHandlesSignaled()) {
            LOG_INFO << "[User32] MsgWait: all handles signaled" << std::endl;
            for (uint32_t h : handles) {
                consumeHandle(h);
            }
            clearPendingWait();
            return 0; // WAIT_OBJECT_0
        }
    } else {
        int idx = anyHandleSignaled();
        if (idx >= 0) {
            LOG_INFO << "[User32] MsgWait: handle[" << idx << "] signaled" << std::endl;
            consumeHandle(handles[idx]);
            clearPendingWait();
            return (uint32_t)idx; // WAIT_OBJECT_0 + idx
        }
    }

    // 2. Input wake mask.  Per doc, MsgWait does not return for pre-existing
    //    input — only new input.  In practice, callers drain the queue via
    //    PeekMessage before re-entering MsgWait, so input present at call
    //    time IS new from the caller's perspective.  We return for any
    //    matching input currently pending.
    uint32_t wake = ComputeThreadWakeMask(tid) & dwWakeMask;
    if (wake != 0) {
        LOG_INFO << "[User32] MsgWait: input available wake=0x"
                 << std::hex << wake << " -> WAIT_OBJECT_0+" << nCount << std::dec << std::endl;
        clearPendingWait();
        return nCount; // WAIT_OBJECT_0 + nCount
    }

    // 3. Timeout check.
    if (!infinite) {
        uint32_t elapsed = GetGuestTickCount() - startTick;
        if (elapsed >= dwMilliseconds) {
            clearPendingWait();
            return 0x102; // WAIT_TIMEOUT
        }
    }

    // 4. Nothing ready: park the thread and re-run the call. A bare yield made it
    //    a busy poll (Tribes' input thread, MsgWait(0 handles, 100 ms), ran it
    //    ~165,000 times a second, starving the renderer of the one vCPU). Posts
    //    and SetEvent don't wake a parked thread, so park 1 ms at a time.
    {
        guest::defer_return();
        guest::block_current_thread(1);
    }
    return 0x102; // WAIT_TIMEOUT
}

uint32_t MsgWaitForMultipleObjectsEx(uint32_t nCount, void* pHandles, uint32_t dwMilliseconds, uint32_t dwWakeMask, uint32_t dwFlags) {
    SentTrapScope sentScope;
    if (DeliverSentMessages(sentScope, {"user32.dll", "MsgWaitForMultipleObjectsEx", (void*)MsgWaitForMultipleObjectsEx, 5})) return 0;
    if (ConsumeSentMessageWake(sentScope) || ConsumeInlineSentWake(GetCurrentThreadId(), dwWakeMask)) {
        std::lock_guard<std::mutex> lock(s_pendingMsgWaitMutex);
        s_pendingMsgWaits.erase(GetCurrentThreadId());
        return nCount;
    }
    // MWMO_ALERTABLE and MWMO_INPUTAVAILABLE not yet specially handled —
    // delegate to the non-Ex implementation.  MWMO_INPUTAVAILABLE (return
    // immediately if input already in queue) is already the behaviour of the
    // non-Ex path; MWMO_ALERTABLE (APC delivery) is a no-op in our emu.
    return MsgWaitForMultipleObjects(nCount, pHandles, /*fWaitAll=*/FALSE,
                                       dwMilliseconds, dwWakeMask);
}

uint32_t GetMessageExtraInfo() { return 0; }

uint32_t GetMessagePos() {
    LOG_INFO << "[User32] GetMessagePos x=" << s_lastMessagePosX << " y=" << s_lastMessagePosY << std::endl;
    return (uint32_t)((s_lastMessagePosY << 16) | (s_lastMessagePosX & 0xFFFF));
}

uint32_t GetMessageTime() {
    LOG_INFO << "[User32] GetMessageTime -> " << s_lastMessageTime << std::endl;
    return s_lastMessageTime;
}

void EnsureActivationMessages() {
    if (s_activationMessagesSent) return;
    
    // Try to target the focused window, or fallback to 1
    uint32_t targetHwnd = s_focusedWindow;
    if (targetHwnd == 0) targetHwnd = 1;

    s_activationMessagesSent = true;

    LOG_INFO << "[User32] EnsureActivationMessages: Sending initial activation messages to hwnd=" << targetHwnd << std::endl;

    // WM_ACTIVATEAPP (0x1C)
    GuestMsg activateMsg;
    activateMsg.hwnd = targetHwnd;
    activateMsg.message = 0x001C; // WM_ACTIVATEAPP
    activateMsg.wParam = 1;       // TRUE = activated
    activateMsg.lParam = 0;
    activateMsg.threadId = GetCurrentThreadId();
    activateMsg.dwTime = GetGuestTickCount();
    // Outside the queue lock: this takes the Desktop mutex (see PushMessage).
    GetGuestScreenMousePos(activateMsg.pt_x, activateMsg.pt_y);

    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    s_msgQueue.push_back(activateMsg);
    
    // WM_SETFOCUS (0x07)
    GuestMsg focusMsg;
    focusMsg.hwnd = targetHwnd;
    focusMsg.message = 0x0007; // WM_SETFOCUS
    focusMsg.wParam = 0;
    focusMsg.lParam = 0;
    focusMsg.threadId = activateMsg.threadId;
    focusMsg.dwTime = activateMsg.dwTime;
    focusMsg.pt_x = activateMsg.pt_x;
    focusMsg.pt_y = activateMsg.pt_y;
    s_msgQueue.push_back(focusMsg);
    
    // WM_ACTIVATE (0x06)
    GuestMsg activateWndMsg;
    activateWndMsg.hwnd = targetHwnd;
    activateWndMsg.message = 0x0006; // WM_ACTIVATE
    activateWndMsg.wParam = 1;       // WA_ACTIVE
    activateWndMsg.lParam = 0;
    activateWndMsg.threadId = activateMsg.threadId;
    activateWndMsg.dwTime = activateMsg.dwTime;
    activateWndMsg.pt_x = activateMsg.pt_x;
    activateWndMsg.pt_y = activateMsg.pt_y;
    s_msgQueue.push_back(activateWndMsg);
}
} // namespace User32
