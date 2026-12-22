// === SentMessages.cpp ===
// Description: cross-thread SendMessage, as Windows does it.
//
// A message sent to a window of another guest thread runs on that thread: it is
// queued for the target, which delivers it inside its own GetMessage,
// PeekMessage, MsgWaitForMultipleObjects(Ex), WaitMessage or SendMessage wait.
// The sender's SendMessage blocks (the trap is re-executed) until the reply,
// delivering messages sent to its own thread meanwhile.
//
// Delivery must not nest the window procedure in the host. The engine runs all
// guest callbacks on one host stack and a level can only return when it is
// innermost, so two threads waiting inside each other's handlers deadlock
// (win.c test_smresult). Instead the target's message call is made to return
// into SentDispatch, a guest thunk, the way Windows' KiUserCallbackDispatcher
// runs a callback on the thread's own stack:
//
//     sub  esp, 16          ; room for (hwnd, msg, wParam, lParam)
//     push esp
//     mov  eax, SentBegin   ; fills the four arguments, returns the window proc
//     call eax
//     call eax              ; the window procedure (stdcall, pops 16)
//     sub  esp, 64          ; keep SentEnd's frame below the rebuilt call
//     push eax
//     mov  eax, SentEnd     ; records the result; rebuilds the original call
//     call eax              ; (API address, return address, arguments) and
//     mov  esp, eax         ; returns its address
//     ret                   ; -> re-issues the interrupted message call
//
// so the interrupted call runs again with its own arguments and returns to its
// caller as if nothing had happened. Engines without inline stubs or the trap
// stack pointer keep the old behaviour (the window procedure runs on the
// sender's thread).
#include "user32_internal.hpp"
#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <vector>








namespace User32 {
std::recursive_mutex s_sentMutex;
std::map<uint32_t, SentMessage> s_sentMessages;
std::map<uint32_t, ThreadSendState> s_sendThreads;
uint32_t s_nextSentId = 1;

bool s_dispatchTried = false;
uint32_t s_dispatchThunk = 0;
uint32_t s_defWindowProcStub = 0;
uint32_t s_destroyWindowStub = 0;

uint32_t DestroyWindowOnOwner(uint32_t hwnd, uint32_t, uint32_t, uint32_t) {
    return DestroyWindow((void*)(uintptr_t)hwnd);
}

// MyGetCurrentThreadId maps engine thread handle h to FlGuestThreadId(h).
uint32_t EngineHandleForTid(uint32_t tid) { return FlGuestThreadHandle(tid); }

bool GuestThreadAlive(uint32_t tid) {
    const uint32_t handle = EngineHandleForTid(tid);
    return handle && guest::thread_active(handle);
}

void WakeTid(uint32_t tid) {
    if (const uint32_t handle = EngineHandleForTid(tid))
        guest::wake_thread(handle);
}

uint32_t SentBeginHost(uint32_t area);
uint32_t SentEndHost(uint32_t result);

bool DispatchReady() {
    if (s_dispatchTried) return s_dispatchThunk != 0;
    s_dispatchTried = true;
    // Without trap-return redirection nothing queued for another thread could
    // ever be delivered: its QS_SENDMESSAGE would stay set and every message
    // wait on that thread would return at once. Callers fall back to running
    // the window procedure on the sending thread.
    if (!guest::supports_trap_return_redirect()) return false;
    const uint32_t begin = guest::register_stub("destiny.dll", "SentMessageBegin", (void*)SentBeginHost, 1);
    const uint32_t end = guest::register_stub("destiny.dll", "SentMessageEnd", (void*)SentEndHost, 1);
    s_defWindowProcStub = guest::register_stub("user32.dll", "DefWindowProcA", (void*)DefWindowProcA, 4);
    s_destroyWindowStub = guest::register_stub("destiny.dll", "DestroyWindowOnOwner", (void*)DestroyWindowOnOwner, 4);
    if (!begin || !end) return false;
    auto imm = [](std::vector<uint8_t>& c, uint32_t v) {
        for (int i = 0; i < 4; i++) c.push_back((uint8_t)(v >> (8 * i)));
    };
    std::vector<uint8_t> code = {0x83, 0xEC, 0x10, 0x54, 0xB8};
    imm(code, begin);
    code.insert(code.end(), {0xFF, 0xD0, 0xFF, 0xD0, 0x83, 0xEC, 0x40, 0x50, 0xB8});
    imm(code, end);
    code.insert(code.end(), {0xFF, 0xD0, 0x89, 0xC4, 0xC3});
    s_dispatchThunk = guest::register_inline_stub("destiny.dll", "SentMessageDispatch", code, 0);
    LOG_INFO << "[SentMsg] cross-thread SendMessage "
             << (s_dispatchThunk ? "enabled" : "unavailable (engine has no inline stubs)") << std::endl;
    return s_dispatchThunk != 0;
}

// The owning thread of hwnd when it is another live guest thread, else 0.
uint32_t OtherThreadOwner(uint32_t hwnd) {
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || win->ownerThreadId == 0) return 0;
    if (win->ownerThreadId == GetCurrentThreadId()) return 0;
    return GuestThreadAlive(win->ownerThreadId) ? win->ownerThreadId : 0;
}

// Marks a sent message handled. Notifications are dropped, senders woken.
void FinishSentLocked(uint32_t id, uint32_t result) {
    auto it = s_sentMessages.find(id);
    if (it == s_sentMessages.end()) return;
    SentMessage& m = it->second;
    if (!m.replied) m.result = result;
    m.done = true;
    if (m.callback && !m.callbackCompletion) {
        const uint32_t completionId = s_nextSentId++;
        SentMessage completion;
        completion.senderTid = completion.targetTid = m.senderTid;
        completion.hwnd = m.hwnd; completion.msg = m.msg;
        completion.wParam = m.callbackData; completion.lParam = result;
        completion.callback = m.callback;
        completion.callbackCompletion = completion.notify = true;
        s_sentMessages[completionId] = completion;
        s_sendThreads[m.senderTid].incoming.push_back(completionId);
        WakeTid(m.senderTid);
    }
    if (m.notify) {
        s_sentMessages.erase(it);
        return;
    }
    WakeTid(m.senderTid);
}

// Host delivery on the target thread: built-in controls and dialogs (no guest
// window procedure), host modal loops, and engines without the thunk.
void DeliverInline(uint32_t id) {
    SentMessage m;
    const uint32_t tid = GetCurrentThreadId();
    {
        std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
        auto it = s_sentMessages.find(id);
        if (it == s_sentMessages.end()) return;
        m = it->second;
        Delivery d;
        d.sentId = id;
        s_sendThreads[tid].active.push_back(d);
    }
    uint32_t result = 0;
    if (m.callbackCompletion) {
        guest::call(m.callback, {m.hwnd, m.msg, m.wParam, m.lParam});
    } else if (s_desktop && s_desktop->GetWindow(m.hwnd)) {
        if (m.destroyWindow) result = DestroyWindow((void*)(uintptr_t)m.hwnd);
        else result = m.unicode ? (uint32_t)SendMessageW((void*)(uintptr_t)m.hwnd, m.msg, m.wParam, m.lParam)
                           : (uint32_t)SendMessageA((void*)(uintptr_t)m.hwnd, m.msg, m.wParam, (int32_t)m.lParam);
    }
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    auto& active = s_sendThreads[tid].active;
    if (!active.empty()) active.pop_back();
    FinishSentLocked(id, result);
}

uint32_t SentBeginHost(uint32_t area) {
    const uint32_t tid = GetCurrentThreadId();
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    ThreadSendState& st = s_sendThreads[tid];
    if (st.pending.empty()) { // can't happen: the thunk is only entered by a hijack
        LOG_ERROR << "[SentMsg] SentBegin without a pending delivery" << std::endl;
        for (int i = 0; i < 4; i++) guest::wr32(area + 4 * i, 0);
        st.active.push_back(Delivery{});
        return s_defWindowProcStub;
    }
    Delivery d = st.pending.back();
    st.pending.pop_back();
    st.active.push_back(d);
    uint32_t hwnd = 0, msg = 0, wParam = 0, lParam = 0;
    auto it = s_sentMessages.find(d.sentId);
    if (it != s_sentMessages.end()) {
        hwnd = it->second.hwnd; msg = it->second.msg;
        wParam = it->second.wParam; lParam = it->second.lParam;
    }
    guest::wr32(area + 0, hwnd);
    guest::wr32(area + 4, msg);
    guest::wr32(area + 8, wParam);
    guest::wr32(area + 12, lParam);
    uint32_t proc = hwnd ? GetWindowProc(hwnd) : 0;
    if (it != s_sentMessages.end() && it->second.callbackCompletion) proc = it->second.callback;
    if (it != s_sentMessages.end() && it->second.destroyWindow) proc = s_destroyWindowStub;
    if (!proc) proc = s_defWindowProcStub; // window gone, or its procedure reset meanwhile
    LOG_INFO << "[SentMsg] deliver id=" << d.sentId << " hwnd=" << hwnd << " msg=0x" << std::hex << msg
             << " proc=0x" << proc << std::dec << " thread=" << tid << std::endl;
    return proc;
}

uint32_t SentEndHost(uint32_t result) {
    const uint32_t tid = GetCurrentThreadId();
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    ThreadSendState& st = s_sendThreads[tid];
    Delivery d;
    if (!st.active.empty()) {
        d = st.active.back();
        st.active.pop_back();
    }
    FinishSentLocked(d.sentId, result);
    if (d.resumeOutgoing && !st.outgoing.empty()) st.outgoing.back().second = true;

    // Thunk entry ESP (E0) = this trap's ESP + 72; rebuild the interrupted call
    // in [E0 - 4*(n+2), E0): API address, return address, arguments.
    const uint32_t e0 = guest::stack_pointer() + 72;
    const uint32_t n = (uint32_t)d.args.size();
    const uint32_t x = e0 - 4 * (n + 2);
    if (d.wakeMsgWait) st.sentWakeTrap = x + 4;
    guest::wr32(x, d.apiAddr);
    guest::wr32(x + 4, d.origRet);
    for (uint32_t i = 0; i < n; i++) guest::wr32(x + 8 + 4 * i, d.args[i]);
    return x;
}


// The interrupted message call, for re-issuing it after a delivery.


// A message API's claim on its trap. Host code that calls another message API
// inside the same trap (GetMessageW -> GetMessageA, the modal dialog loop) sees
// the same trap ESP and must not redirect that trap's return.


bool HasIncomingSentMessages(uint32_t tid) {
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    auto it = s_sendThreads.find(tid);
    return it != s_sendThreads.end() && !it->second.incoming.empty();
}

// Delivers what was sent to the calling thread. Built-in windows are handled in
// the host right here. For a guest window procedure the trapped call is made to
// return into SentDispatch and true is returned: the caller must return at once
// (any value), its trap is re-issued after the procedure. Only the trap's
// outermost message API may do that.
bool DeliverSentMessages(const SentTrapScope& scope, const SentReissue& api, bool resumeOutgoing) {
    if (!scope.Outermost()) return false;
    const uint32_t tid = GetCurrentThreadId();
    for (int guard = 0; guard < 64; guard++) {
        uint32_t id = 0;
        bool hijack = false;
        {
            std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
            ThreadSendState& st = s_sendThreads[tid];
            if (st.incoming.empty()) return false;
            id = st.incoming.front();
            st.incoming.pop_front();
            auto it = s_sentMessages.find(id);
            if (it == s_sentMessages.end()) continue;
            const uint32_t hwnd = it->second.hwnd;
            const bool completion = it->second.callbackCompletion;
            if (!completion && (!s_desktop || !s_desktop->GetWindow(hwnd))) {
                FinishSentLocked(id, 0);
                continue;
            }
            hijack = DispatchReady() && (completion || GetWindowProc(hwnd) != 0);
            if (hijack) {
                Delivery d;
                d.sentId = id;
                d.apiAddr = guest::register_stub(api.library, api.function, api.host, api.argCount);
                d.origRet = guest::rd32(scope.Esp());
                for (uint32_t i = 0; i < api.argCount; i++) d.args.push_back(guest::rd32(scope.Esp() + 4 + 4 * i));
                d.resumeOutgoing = resumeOutgoing;
                if (std::string(api.function) == "MsgWaitForMultipleObjects" &&
                    d.args.size() == 5 && (d.args[4] & 0x40)) d.wakeMsgWait = true;
                if (std::string(api.function) == "MsgWaitForMultipleObjectsEx" &&
                    d.args.size() == 5 && (d.args[3] & 0x40)) d.wakeMsgWait = true;
                if (guest::redirect_current_trap_return(s_dispatchThunk)) {
                    st.pending.push_back(d);
                } else {
                    hijack = false; // engine can't: deliver in the host
                }
            }
        }
        if (hijack) return true;
        DeliverInline(id);
    }
    return false;
}

bool ConsumeSentMessageWake(const SentTrapScope& scope) {
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    auto& st = s_sendThreads[GetCurrentThreadId()];
    if (!scope.Outermost() || st.sentWakeTrap != scope.Esp()) return false;
    st.sentWakeTrap = 0;
    return true;
}

void NotifyInlineSentMessageWake(uint32_t hwnd) {
    const uint32_t target = OtherThreadOwner(hwnd);
    if (!target) return;
    {
        std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
        s_sendThreads[target].inlineSentWake = true;
    }
    WakeTid(target);
}

bool ConsumeInlineSentWake(uint32_t tid, uint32_t wakeMask) {
    if ((wakeMask & 0x0040) == 0) return false;
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    auto it = s_sendThreads.find(tid);
    if (it == s_sendThreads.end() || !it->second.inlineSentWake) return false;
    it->second.inlineSentWake = false;
    return true;
}



// Host message loops (modal dialogs) deliver sent messages in place.
void DeliverSentMessagesInline() {
    const uint32_t tid = GetCurrentThreadId();
    for (int guard = 0; guard < 64; guard++) {
        uint32_t id = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
            ThreadSendState& st = s_sendThreads[tid];
            if (st.incoming.empty()) return;
            id = st.incoming.front();
            st.incoming.pop_front();
        }
        DeliverInline(id);
    }
}

// SendMessage to another thread's window. Returns false when the message is not
// cross-thread (the caller handles it locally); else *result is set, or the call
thread_local bool s_lastCrossThreadSendDeferred = false;
// is parked and re-executed until the reply arrives.
bool CrossThreadSendMessage(const SentTrapScope& scope, const SentReissue& api, uint32_t hwnd, uint32_t msg,
                                   uint32_t wParam, uint32_t lParam, bool unicode, uint32_t& result) {
    const uint32_t tid = GetCurrentThreadId();
    uint32_t id = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
        ThreadSendState& st = s_sendThreads[tid];
        if (scope.Outermost() && !st.outgoing.empty() && st.outgoing.back().second) {
            st.outgoing.back().second = false; // the re-executed call of the pending send
            id = st.outgoing.back().first;
        } else {
            if (!scope.Outermost() || !DispatchReady() || !guest::supports_deferred_trap_return()) return false;
            const uint32_t target = OtherThreadOwner(hwnd);
            if (!target) return false;
            id = s_nextSentId++;
            SentMessage& m = s_sentMessages[id];
            m.senderTid = tid;
            m.targetTid = target;
            m.hwnd = hwnd; m.msg = msg; m.wParam = wParam; m.lParam = lParam;
            m.unicode = unicode;
            s_sendThreads[target].incoming.push_back(id);
            st.outgoing.push_back({id, false});
            WakeTid(target);
            LOG_INFO << "[SentMsg] send id=" << id << " hwnd=" << hwnd << " msg=0x" << std::hex << msg << std::dec
                     << " " << tid << " -> " << target << std::endl;
        }
        auto it = s_sentMessages.find(id);
        const bool targetGone = it != s_sentMessages.end() && !it->second.done && !GuestThreadAlive(it->second.targetTid);
        if (it == s_sentMessages.end() || it->second.done || targetGone) {
            result = (it != s_sentMessages.end() && !targetGone) ? it->second.result : 0;
            if (targetGone) {
                auto& in = s_sendThreads[it->second.targetTid].incoming;
                in.erase(std::remove(in.begin(), in.end(), id), in.end());
            }
            if (it != s_sentMessages.end()) s_sentMessages.erase(it);
            st.outgoing.pop_back();
            return true;
        }
    }
    // Waiting: handle what other threads send to this one.
    if (DeliverSentMessages(scope, api, /*resumeOutgoing=*/true)) {
        result = 0;
        return true;
    }
    {
        std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
        ThreadSendState& st = s_sendThreads[tid];
        if (!st.outgoing.empty()) st.outgoing.back().second = true;
    }
    s_lastCrossThreadSendDeferred = true;
    guest::defer_return();
    guest::block_current_thread(5);
    result = 0;
    return true;
}

// SendNotifyMessage to another thread's window: queued, no wait.
bool CrossThreadNotifyMessage(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam, bool unicode,
                                    uint32_t callback, uint32_t callbackData, bool callbackSend) {
    if (!DispatchReady()) return false;
    const uint32_t target = OtherThreadOwner(hwnd);
    if (!target) return false;
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    const uint32_t id = s_nextSentId++;
    SentMessage& m = s_sentMessages[id];
    m.senderTid = GetCurrentThreadId();
    m.targetTid = target;
    m.hwnd = hwnd; m.msg = msg; m.wParam = wParam; m.lParam = lParam;
    m.unicode = unicode;
    m.notify = true;
    m.callback = callback;
    m.callbackData = callbackData;
    m.callbackSend = callbackSend;
    s_sendThreads[target].incoming.push_back(id);
    WakeTid(target);
    return true;
}

// A message the system sends (no guest sender): queued for the window's owner
// thread, the calling thread included, and delivered by its next message call.
bool QueueSystemSentMessage(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    if (!DispatchReady()) return false;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win || !win->ownerThreadId || !GuestThreadAlive(win->ownerThreadId)) return false;
    const uint32_t target = win->ownerThreadId;
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    const uint32_t id = s_nextSentId++;
    SentMessage& m = s_sentMessages[id];
    m.senderTid = 0;
    m.targetTid = target;
    m.hwnd = hwnd; m.msg = msg; m.wParam = wParam; m.lParam = lParam;
    m.notify = true;
    s_sendThreads[target].incoming.push_back(id);
    WakeTid(target);
    return true;
}

// Drive D: changed discs (ntdll/cdrom/drive.cpp, on a guest thread). Windows
// sends WM_DEVICECHANGE to every top-level window with a DEV_BROADCAST_VOLUME
// for D: flagged DBTF_MEDIA; the receiver may keep the pointer, so each
// notification gets its own block.
extern "C" void fl_user32_media_changed(Ctx*, int arrival) {
    if (!s_desktop) return;
    for (uint32_t hwnd : s_desktop->GetTopLevelWindows()) {
        const uint32_t info = guest::alloc(20);
        if (!info) return;
        guest::wr32(info + 0, 20);
        guest::wr32(info + 4, 2);       // DBT_DEVTYP_VOLUME
        guest::wr32(info + 8, 0);
        guest::wr32(info + 12, 1u << 3); // D:
        guest::wr32(info + 16, 1);       // DBTF_MEDIA
        QueueSystemSentMessage(hwnd, 0x0219 /* WM_DEVICECHANGE */,
                               arrival ? 0x8000u /* DBT_DEVICEARRIVAL */ : 0x8004u /* DBT_DEVICEREMOVECOMPLETE */, info);
    }
}

// A parent can destroy children owned by other threads. Keep each HWND alive
// until its owner pumps this request, so WM_DESTROY/WM_NCDESTROY run there.
bool QueueOwnerThreadDestroy(uint32_t hwnd) {
    if (!DispatchReady()) return false;
    const uint32_t target = OtherThreadOwner(hwnd);
    if (!target) return false;
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    const uint32_t id = s_nextSentId++;
    SentMessage& m = s_sentMessages[id];
    m.senderTid = GetCurrentThreadId();
    m.targetTid = target;
    m.hwnd = hwnd;
    m.notify = true;
    m.destroyWindow = true;
    s_sendThreads[target].incoming.push_back(id);
    WakeTid(target);
    return true;
}

int SendNotifyMessageA(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    if (IsSyncOnlyMessage(Msg, wParam)) {
        guest::set_last_error(1159); // ERROR_MESSAGE_SYNC_ONLY
        return 0;
    }
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (!CrossThreadNotifyMessage(hwnd, Msg, wParam, lParam, false))
        SendMessageA(hWnd, Msg, wParam, (int32_t)lParam);
    return 1;
}

int SendNotifyMessageW(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam) {
    if (IsSyncOnlyMessage(Msg, wParam)) {
        guest::set_last_error(1159); // ERROR_MESSAGE_SYNC_ONLY
        return 0;
    }
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (!CrossThreadNotifyMessage(hwnd, Msg, wParam, lParam, true))
        SendMessageW(hWnd, Msg, wParam, lParam);
    return 1;
}

static int SendMessageCallback(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam,
                               uint32_t callback, uint32_t data, bool unicode) {
    if (IsSyncOnlyMessage(msg, wParam)) {
        guest::set_last_error(1159); // ERROR_MESSAGE_SYNC_ONLY
        return 0;
    }
    if (hwnd == 0xffffu) {
        if (s_desktop)
            for (uint32_t target : s_desktop->GetTopLevelWindows())
                SendMessageCallback(target, msg, wParam, lParam, callback, data, unicode);
        return 1;
    }
    if (!s_desktop || !s_desktop->GetWindow(hwnd)) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    if (CrossThreadNotifyMessage(hwnd, msg, wParam, lParam, unicode, callback, data, true)) return 1;
    const uint32_t result = unicode
        ? (uint32_t)SendMessageW((void*)(uintptr_t)hwnd, msg, wParam, lParam)
        : (uint32_t)SendMessageA((void*)(uintptr_t)hwnd, msg, wParam, (int32_t)lParam);
    // Same-thread sends and their callbacks run before the API returns. For a
    // cross-thread send FinishSentLocked queues completion back to this thread.
    if (callback)
        guest::call(callback, {hwnd, msg, data, result});
    return 1;
}

int SendMessageCallbackA(void* hwnd, uint32_t msg, uint32_t wParam,
                                              uint32_t lParam, uint32_t callback, uint32_t data) {
    return SendMessageCallback((uint32_t)(uintptr_t)hwnd, msg, wParam, lParam, callback, data, false);
}

int SendMessageCallbackW(void* hwnd, uint32_t msg, uint32_t wParam,
                                              uint32_t lParam, uint32_t callback, uint32_t data) {
    return SendMessageCallback((uint32_t)(uintptr_t)hwnd, msg, wParam, lParam, callback, data, true);
}

// The message the current thread is handling for another thread, or null.
static SentMessage* CurrentSentMessageLocked() {
    auto it = s_sendThreads.find(GetCurrentThreadId());
    if (it == s_sendThreads.end() || it->second.active.empty()) return nullptr;
    auto m = s_sentMessages.find(it->second.active.back().sentId);
    return m != s_sentMessages.end() && !m->second.callbackCompletion ? &m->second : nullptr;
}

int ReplyMessage(int32_t lResult) {
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    SentMessage* m = CurrentSentMessageLocked();
    if (!m || m->notify || m->replied) return 0;
    m->result = (uint32_t)lResult;
    m->replied = true;
    m->done = true;
    WakeTid(m->senderTid);
    return 1;
}

int InSendMessage() {
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    return CurrentSentMessageLocked() ? 1 : 0;
}

uint32_t InSendMessageEx(void* lpReserved) {
    std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
    SentMessage* m = CurrentSentMessageLocked();
    if (!m) return 0; // ISMEX_NOSEND
    return (m->callbackSend ? 0x4u /* ISMEX_CALLBACK */ :
            m->notify ? 0x2u /* ISMEX_NOTIFY */ : 0x1u /* ISMEX_SEND */) | (m->replied ? 0x8u /* ISMEX_REPLIED */ : 0);
}
} // namespace User32
