// Per-thread input state records shared by USER32 sources (key state, mouse
// tracking). Originally generated; now maintained by hand.
#pragma once
namespace User32 {
struct ThreadKeyState {
    uint8_t keys[256] = {};
    uint64_t seenSeq[256] = {};
    bool hasSetKeyboardState = false;
};

struct TrackMouseState {
    uint32_t hwnd = 0;
    uint32_t flags = 0;
    uint32_t hoverTime = 0;
    uint32_t startTick = 0;
    int32_t hoverX = 0;
    int32_t hoverY = 0;
};

struct ThreadWindowState {
    uint32_t activeWindow = 0;
    uint32_t focusedWindow = 0;
};

struct SentMessage {
    uint32_t senderTid = 0;
    uint32_t targetTid = 0;
    uint32_t hwnd = 0, msg = 0, wParam = 0, lParam = 0;
    bool unicode = false;
    bool notify = false;   // SendNotifyMessage: nobody waits for the result
    uint32_t callback = 0, callbackData = 0;
    bool callbackSend = false;
    bool callbackCompletion = false; // four-argument completion on the sender
    bool destroyWindow = false; // internal owner-thread destruction, never sent to the guest WndProc
    bool done = false;
    bool replied = false;  // ReplyMessage answered before the procedure returned
    uint32_t result = 0;
};

struct Delivery {
    uint32_t sentId = 0;
    uint32_t apiAddr = 0;            // the interrupted call, re-issued by SentEnd
    uint32_t origRet = 0;
    std::vector<uint32_t> args;
    bool resumeOutgoing = false;     // the interrupted call is this thread's own SendMessage wait
    bool wakeMsgWait = false;        // sent input wakes a message wait
};

struct ThreadSendState {
    std::deque<uint32_t> incoming;
    std::vector<std::pair<uint32_t, bool>> outgoing; // sent id, re-execution pending
    std::vector<Delivery> pending;   // hijacked, SentBegin not reached yet
    std::vector<Delivery> active;    // window procedure running (inline ones have apiAddr 0)
    std::vector<uint32_t> claimedTraps;
    uint32_t sentWakeTrap = 0;
    bool inlineSentWake = false;
};

struct SentReissue {
    const char* library;
    const char* function;
    void* host;
    uint32_t argCount;
};

struct PE_IMAGE_RESOURCE_DIRECTORY {
    uint32_t Characteristics; uint32_t TimeDateStamp; uint16_t MajorVersion;
    uint16_t MinorVersion; uint16_t NumberOfNamedEntries; uint16_t NumberOfIdEntries;
};

struct PE_IMAGE_RESOURCE_DIRECTORY_ENTRY {
    uint32_t Name; uint32_t OffsetToData;
};

struct PE_IMAGE_RESOURCE_DATA_ENTRY {
    uint32_t OffsetToData; uint32_t Size; uint32_t CodePage; uint32_t Reserved;
};
class SentTrapScope;
struct InlineSentWakeGuard;
extern uint32_t s_menuCaptureOwner;
extern uint32_t s_menuCaptureThread;
extern std::unordered_map<uint32_t, ThreadKeyState> s_threadKeyStates;
extern std::mutex s_threadKeyStatesMutex;
extern std::unordered_map<uint32_t, TrackMouseState> s_trackMouseStates;
extern std::mutex s_trackMouseMutex;
extern std::unordered_map<uint32_t, std::shared_ptr<ThreadWindowState>> s_threadWindowStates;
extern std::map<std::pair<uint32_t, uint32_t>, int> s_attachRefCounts;
extern std::mutex s_threadWindowStatesMutex;
extern std::set<uint32_t> s_windowsBeforeZOrderLink;
extern std::unordered_map<uint16_t, uint32_t> s_classDCs;
extern std::unordered_map<uint32_t, uint32_t> s_dcOwnedRgns;
extern bool s_inMdiCreate;
extern std::recursive_mutex s_sentMutex;
extern std::map<uint32_t, ThreadSendState> s_sendThreads;
extern thread_local bool s_lastCrossThreadSendDeferred;
extern TTF_Font* s_font;

bool ActivateWindowNow(uint32_t hwnd);
std::string AnsiToUtf8ForTTF(const std::string& s);
void ApplyCursorClip(int& x, int& y);
bool AreThreadsAttached(uint32_t tid1, uint32_t tid2);
void* BeginPaint(HWND hWnd, void* lpPaint);
uint32_t BuildCurrentMouseKeyFlags();
uint32_t BuildMouseKeyFlagsForButtonEvent(const SDL_Event& event);
uint32_t CallDialogMessage(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam);
bool CanDeliverActivationNow(uint32_t hwnd);
char* CharNextA(const char* lpsz);
int CharToOemBuffA(const char* lpszSrc, char* lpszDst, uint32_t cchDstLength);
void CheckTrackMouseEventForThread(uint32_t tid);
void ClearDestroyedWindowFromThreadStates(uint32_t hwnd);
bool ClientOriginOnScreen(uint32_t hwnd, int& x, int& y);
bool ClientPointToScreen(uint32_t handle, int& x, int& y);
int CloseWindow(void* hWnd);
std::vector<uint32_t> CollectAttachedComponentLocked(uint32_t startTid);
uint32_t ComputeThreadWakeMask(uint32_t tid);
bool ConsumeInlineSentWake(uint32_t tid, uint32_t wakeMask);
bool ConsumeSentMessageWake(const SentTrapScope& scope);
int ControlLineSkip(const VirtualWindow& win);
SDL_Surface* ControlRenderText(const VirtualWindow& win, const std::string& ansi, SDL_Color color);
SDL_Surface* ControlRenderTextWrapped(const VirtualWindow& win, const std::string& ansi, SDL_Color color, int wrapWidth);
void ControlTextSize(const VirtualWindow& win, const std::string& ansi, int* w, int* h);
void* CreateWindowExA(
    uint32_t dwExStyle, const char* lpClassName, const char* lpWindowName,
    uint32_t dwStyle, int X, int Y, int nWidth, int nHeight,
    void* hWndParent, void* hMenu, void* hInstance, void* lpParam);
void* CreateWindowExW(
    uint32_t dwExStyle, const wchar_t* lpClassName, const wchar_t* lpWindowName,
    uint32_t dwStyle, int X, int Y, int nWidth, int nHeight,
    void* hWndParent, void* hMenu, void* hInstance, void* lpParam);
void CropUpdateRegionsAfterMove(uint32_t hwnd, int depth = 0);
bool CrossThreadNotifyMessage(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam, bool unicode,
                                    uint32_t callback = 0, uint32_t callbackData = 0, bool callbackSend = false);
bool CrossThreadSendMessage(const SentTrapScope& scope, const SentReissue& api, uint32_t hwnd, uint32_t msg,
                                   uint32_t wParam, uint32_t lParam, bool unicode, uint32_t& result);
uint32_t CurrentKeyToggles();
int DefDlgProcA(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam);
int DefWindowProcA(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam);
long DefWindowProcW(HWND hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam);
bool DeliverSentMessages(const SentTrapScope& scope, const SentReissue& api, bool resumeOutgoing = false);
void DeliverSentMessagesInline();
extern "C" void Desktop_SendButtonClick(uint32_t parentHandle, uint32_t controlId, uint32_t buttonHandle);
int DestroyWindow(void* hWnd);
void DestroyWindowsOfExitedThreads();
bool DialogDefaultMessage(uint32_t hDlg, uint32_t msg, uint32_t wParam, uint32_t lParam, uint32_t& result);
void DiscardQueuedMessages(uint32_t handle);
int DispatchMessageA(const void* lpMsg);
int DispatchMessageW(const void* lpMsg);
void DrawOwnerDrawListItem(uint32_t hwnd, int index, uint32_t action, uint32_t extraState);
int EditWndProc(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam);
int EnableWindow(void* hWnd, int bEnable);
int EndMenu();
int EndPaint(HWND hWnd, const void* lpPaint);
uint16_t EnsureLazyControlClass(const std::wstring& name);
void EnsureThreadKeyState(uint32_t tid);
ThreadKeyState& EnsureThreadKeyStateLocked(uint32_t tid);
std::shared_ptr<ThreadWindowState> EnsureThreadWindowStateLocked(uint32_t tid);
void ErasePendingWindow(uint32_t hwnd);
void FillMdiChildMinMaxInfo(VirtualWindow* win, int32_t* outMaxSizeX, int32_t* outMaxSizeY,
                                   int32_t* outMaxPosX, int32_t* outMaxPosY);
int FillRect(void* hDC, const void* lprc, void* hbr);
uint16_t FindGuestWindowClass(const std::wstring& name);
void* FindResourceEntry(void* hModule, void* hResDir, uint32_t id, bool isIntResource);
const std::string& FindSystemFontPath();
void FireCBTCreateHook(uint32_t hwnd, uint32_t csAddr);
bool FireCBTHook(int nCode, uint32_t wParam, uint32_t lParam);
void FireCallWndProcHook(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam);
int FireKeyboardHook(int nCode, uint32_t wParam, uint32_t lParam);
int FireMouseHook(int nCode, uint32_t message, uint32_t hwnd, int32_t screenX, int32_t screenY);
void FocusActivatedWindow(uint32_t hwnd);
TTF_Font* FontForGdiHeight(int lfHeight);
void FreeClassDC(uint16_t atom);
void* GetActiveWindow();
void* GetCapture();
uint32_t GetClassIconForWindow(uint32_t hwnd);
uint32_t GetClassSmallIconForWindow(uint32_t hwnd);
int GetComboBoxInfo(void* hWnd, void* info);
void* GetDC(HWND hWnd);
uint32_t GetDialogProc(uint32_t hwnd);
void* GetDlgItem(void* hDlg, int nIDDlgItem);
void* GetFocus();
int16_t GetKeyState(int nVirtKey);
const Menu* GetMenuData(uint32_t handle);
void* GetNextDlgGroupItem(void* hDlg, void* hCtl, int bPrevious);
void* GetResourceDirectory(void* hModule);
int GetScrollInfo(void* hWnd, int nBar, void* lpsi);
uint32_t GetSysColor(int nIndex);
void* GetSysColorBrush(int nIndex);
uint32_t GetSystemControlWndProc();
void* GetSystemMenu(void* hWnd, int bRevert);
uint32_t GetSystemMetrics(int nIndex);
uint32_t GetThreadActiveWindow(uint32_t tid);
uint32_t GetThreadFocusWindow(uint32_t tid);
void* GetWindow(void* hWnd, uint32_t uCmd);
long GetWindowLongA(void* hWnd, int nIndex);
uint32_t GetWindowProc(uint32_t hwnd);
int GetWindowRect(void* hWnd, void* lpRect);
int GetWindowTextA(void* hWnd, char* lpString, int nMaxCount);
uint32_t GetWindowThreadProcessId(void* hWnd, uint32_t* lpdwProcessId);
SDL_Point GuestClientOffset(const VirtualWindow& w);
bool GuestThreadAlive(uint32_t tid);
bool HandleButtonMessage(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, long& result);
bool HandleComboBoxMessageA(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, int& result);
bool HandleComboSizingMessage(HWND hWnd, uint32_t msg, uint32_t wp, uint32_t lp, long& result);
bool HandleListBoxMessageA(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, int& result);
bool HandleListComboMouseA(uint32_t hwnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, int& result);
bool HasAcquiredExclusiveMouse();
bool HasAcquiredMouse();
bool HasIncomingSentMessages(uint32_t tid);
bool HasThreadMessageQueue(uint32_t tid);
bool HostModalGetMessage(uint32_t msgAddr, bool* quit);
int InvalidateRect(void* hWnd, const void* lpRect, int bErase);
int IsChild(void* hWndParent, void* hWnd);
bool IsComboWindow(const VirtualWindow* win);
bool IsDialogWindow(uint32_t hwnd);
bool IsOwnerDrawButton(const VirtualWindow* win);
bool IsShellWindowHandle(uint32_t hwnd);
bool IsSyncOnlyMessage(uint32_t msg, uint32_t wParam);
bool IsSystemControlClass(const std::wstring& name);
int IsWindow(void* hWnd);
bool IsWindowBeforeZOrderLink(uint32_t hwnd);
int IsWindowEnabled(void* hWnd);
bool IsWindowOwnedByAnyThread(uint32_t hwnd, const std::vector<uint32_t>& tids);
int IsWindowVisible(void* hWnd);
int IsZoomed(void* hWnd);
void ListBoxFocusChanged(uint32_t hwnd, bool gained);
void* LoadBitmapA(void* hInstance, const char* lpBitmapName);
int LoadCursorA(void* hInstance, const char* lpCursorName);
int LoadIconA(void* hInstance, const char* lpIconName);
void* LoadMenuA(void* hInstance, const char* lpMenuName);
void* LoadMenuW(void* hInstance, const wchar_t* lpMenuName);
void LogHostInputState(const char* tag);
bool MapRecentClientAnchor(uint32_t hwnd, int screenX, int screenY,
                                      int& clientX, int& clientY);
uint32_t MapVirtualKeyA(uint32_t uCode, uint32_t uMapType);
int MapWindowPoints(void* hWndFrom, void* hWndTo, void* lpPoints, uint32_t cPoints);
void MarkWindowInvalidRect(VirtualWindow* win, uint32_t targetHwnd, const RECT* optRect, int bErase);
int MessageBoxW(HWND hWnd, const wchar_t* text, const wchar_t* caption, uint32_t type);
void NotifyInlineSentMessageWake(uint32_t hwnd);
void NotifyWinEvent(uint32_t event, HWND hwnd, int32_t idObject, int32_t idChild);
uint32_t OtherThreadOwner(uint32_t hwnd);
bool PaintEditForDirectDraw(uint32_t hwnd);
bool PaintOwnerDrawListBox(uint32_t hwnd);
int PostMessageA(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam);
int PostMessageW(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam);
void PostQuitMessage(int nExitCode);
void FlInputQueueKeyEvent(uint32_t ofs, uint32_t data);
void FlInputQueueMouseEvent(uint32_t ofs, uint32_t data);
void ProcessTimers();
bool PumpSDLEvents();
void PushDInputEvent(bool isMouse, uint32_t ofs, uint32_t data);
void RawInputDeliverMouse(int32_t dx, int32_t dy, uint16_t buttonFlags = 0, uint16_t buttonData = 0);
void RawInputDeliverKeyboard(uint16_t vKey, uint16_t scanCode, bool pressed, bool extended);
bool RawInputMouseExclusive();
void PushMessage(uint32_t hwnd, uint32_t message, uint32_t wParam, uint32_t lParam, uint32_t targetThreadId, bool postedQuit, bool skipIfPending);
bool QueueOwnerThreadDestroy(uint32_t hwnd);
int RedrawWindow(void* hWnd, const void* lprcUpdate, void* hrgnUpdate, uint32_t flags);
int ReleaseCapture();
int ReleaseDC(HWND hWnd, void* hDC);
void RemoveWindowTimers(uint32_t hwnd);
void RequestDisplayModeResize(int width, int height);
uint32_t ResolveTopLevelWindow(bool preferVisible);
std::string SanitizeForTTF(const std::string& s, int tabWidth = 4);
void SendGuestNcActivate(uint32_t hwnd, bool active);
void SendGuestWindowPosChanged(uint32_t hwnd, uint32_t insertAfter, uint32_t flags);
uint32_t SendInitialGetMinMaxInfo(uint32_t hwnd, uint32_t dwStyle, bool wide, bool forceSend = false);
int SendMessageA(void* hWnd, uint32_t Msg, uint32_t wParam, int32_t lParam);
void SendMessageToWndProc(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam);
int SendMessageW(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam);
int SendNotifyMessageA(void* hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam);
int SetActiveWindow(void* hWnd);
void* SetCapture(void* hWnd);
void SetComboDropdownState(uint32_t hwnd, bool open);
void SetComboFont(uint32_t hwnd, uint32_t font);
void* SetCursor(void* hCursor);
void* SetFocus(void* hWnd);
void* SetFocusAsGuest(void* hWnd);
void* SetFocusFromGuest(void* hWnd);
void SetFrameStyleBits(uint32_t hwnd, uint32_t set, uint32_t clear);
void SetKeyState(int vKey, bool pressed);
int SetMenu(void* hWnd, void* hMenu);
void* SetParent(void* hWndChild, void* hWndNewParent);
int SetScrollInfo(void* hWnd, int nBar, const void* lpsi, int bRedraw);
void SetThreadActiveWindow(uint32_t tid, uint32_t hwnd);
void SetThreadFocusWindow(uint32_t tid, uint32_t hwnd);
void SetWindowFontHandle(VirtualWindow* win, uint32_t hfont);
int SetWindowPos(void* hWnd, void* hWndInsertAfter, int X, int Y, int cx, int cy, uint32_t uFlags);
int SetWindowTextA(void* hWnd, const char* lpString);
int SetWindowTextW(void* hWnd, const wchar_t* lpString);
int ShowWindow(HWND hWnd, int nCmdShow);
std::string StripAmpersands(const std::string& s);
std::string StripMnemonics(const std::string& text);
void SyncHostAbsoluteMouseCapture(bool enable);
void SyncHostCursorToDesktopPos(int x, int y);
void ThrottleBusyPoll();
void TrackMenuBarKey(void* hWnd, uint32_t keyChar);
int TranslateMessage(const void* lpMsg);
void UpdateThreadKeyStateOnDequeue(uint32_t tid, const GuestMsg& msg);
int UpdateWindow(HWND hWnd);
int ValidateRect(void* hWnd, const void* lpRect);
SDL_Rect VisibleClientRect(uint32_t hwnd);
uint32_t VkToDInputOffset(int vk);
void* WindowFromPoint(int x, int y);
bool WindowMessageBelongsToOtherThread(uint32_t msgThreadId, uint32_t hwnd, uint32_t tid);
uint32_t WindowOwnerOf(const VirtualWindow* win);
uint32_t WindowThreadOf(uint32_t hwnd);
int WriteGuestUtf16(uint32_t addr, const std::string& text, size_t maxChars);

class SentTrapScope {
public:
    SentTrapScope() {
        m_esp = guest::stack_pointer();
        m_tid = GetCurrentThreadId();
        std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
        auto& claimed = s_sendThreads[m_tid].claimedTraps;
        m_outermost = m_esp != 0 && std::find(claimed.begin(), claimed.end(), m_esp) == claimed.end();
        claimed.push_back(m_esp);
    }
    ~SentTrapScope() {
        std::lock_guard<std::recursive_mutex> lock(s_sentMutex);
        auto& claimed = s_sendThreads[m_tid].claimedTraps;
        for (auto it = claimed.rbegin(); it != claimed.rend(); ++it) {
            if (*it == m_esp) { claimed.erase(std::next(it).base()); break; }
        }
    }
    SentTrapScope(const SentTrapScope&) = delete;
    SentTrapScope& operator=(const SentTrapScope&) = delete;
    bool Outermost() const { return m_outermost; }
    uint32_t Esp() const { return m_esp; }

private:
    uint32_t m_esp = 0;
    uint32_t m_tid = 0;
    bool m_outermost = false;
};

struct InlineSentWakeGuard {
    uint32_t hwnd = 0;
    bool active = false;
    explicit InlineSentWakeGuard(uint32_t h) : hwnd(h), active(OtherThreadOwner(h) != 0) {}
    ~InlineSentWakeGuard() {
        if (active) NotifyInlineSentMessageWake(hwnd);
    }
};
} // namespace User32
