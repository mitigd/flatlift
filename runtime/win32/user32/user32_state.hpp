// USER32 internal records (menus, messages, hooks, timers, window classes).
// Originally generated; now maintained by hand.
#pragma once
#include "graphics_settings.hpp"

namespace User32 {

// Menu system structures (must be public for Desktop access)
struct MenuItem {
    uint32_t id = 0;          // Command ID (wID)
    std::wstring text;        // Full item text as the app gave it, e.g. "E&xit\tAlt+F4"
    uint32_t flags = 0;       // MF_* flags (separator, checked, disabled, popup, etc.)
    uint32_t subMenuHandle = 0; // Handle to submenu (if MF_POPUP)
    uint32_t bitmap = 0;
    uint32_t checkedBitmap = 0;
    uint32_t uncheckedBitmap = 0;
    uint32_t itemData = 0;
    int ownerDrawW = 0;
    int ownerDrawH = 0;
    std::vector<uint8_t> ownerDrawPixels;
    std::vector<uint8_t> ownerDrawSelectedPixels;

    // Display split of text: the label, and the accelerator that follows a
    // tab (or Win16's \b right-align mark), drawn in its own column.
    std::wstring Label() const { return text.substr(0, AccelPos()); }
    std::wstring Accelerator() const {
        size_t pos = AccelPos();
        return pos < text.size() ? text.substr(pos + 1) : std::wstring();
    }
    size_t AccelPos() const {
        size_t pos = text.find_first_of(L"\t\b");
        return pos == std::wstring::npos ? text.size() : pos;
    }
};


struct Menu {
    uint32_t handle;                  // Menu handle (HMENU)
    std::vector<MenuItem> items;      // Menu items
    bool isPopup;                     // True if popup menu, false if menu bar
    uint32_t style = 0;
    uint32_t maxHeight = 0;
    uint32_t background = 0;
    uint32_t helpId = 0;
    uint32_t menuData = 0;
};


struct GuestMsg {
    uint32_t hwnd;
    uint32_t message;
    uint32_t wParam;
    uint32_t lParam;
    uint32_t threadId;
    uint32_t dwTime;
    int32_t pt_x;
    int32_t pt_y;
    bool postedQuit = false;
    bool guestPosted = false;
};


struct WindowHook {

    uint32_t handle;       // Hook handle

    int hookType;          // WH_KEYBOARD, WH_MOUSE, etc.

    uint32_t hookFunc;     // Address of hook function

    uint32_t moduleHandle; // Module handle

    uint32_t threadId;     // Thread ID (may be 0 for global)

};

// ImageList tracking
struct ImageListInfo {
    int cx;
    int cy;
    uint32_t flags;
    int cGrow;
    int count;
    int maxImages;
    // Each image stored as BGRA 32bpp pixels (cx*cy*4 bytes)
    std::vector<std::vector<uint8_t>> images;
    std::vector<std::vector<uint8_t>> masks; // per-pixel alpha mask (cx*cy bytes, 0=opaque, 255=transparent)
};


struct Timer {



    uint32_t id;

            uint32_t windowHandle;

            uint32_t interval;

            uint32_t timerFunc;     // Callback address (if any)

            uint32_t lastTick;      // Last time fired

            bool pendingMessage = false; // Timer fired but WM_TIMER not yet delivered

        };

// DirectInput structures
struct DInputEvent {
    uint32_t dwOfs;
    uint32_t dwData;
    uint32_t dwTimeStamp;
    uint32_t dwSequence;
};


struct DInputDeviceState {
    enum { UNACQUIRED = 0, ACQUIRED = 1, UNPLUGGED = 2 };
    uint32_t bufferSize = 0;
    std::deque<DInputEvent> eventBuffer;
    uint32_t sequence = 0;
    bool isMouse = false;
    bool isKeyboard = false;
    bool isJoystick = false;
    int joystickIndex = 0; // Which controller slot this maps to
    bool di8 = false;      // created by an IDirectInput8: report DI8DEVTYPE_* codes
    uint32_t ref = 1;      // COM refcount; the device's guest block is freed at 0
    uint32_t eventHandle = 0;
    uint32_t status = UNACQUIRED;
    uint32_t coopLevel = 0;
    uint32_t coopWindow = 0;
    int32_t accumulatedDx = 0;
    int32_t accumulatedDy = 0;
    int32_t accumulatedDz = 0; // wheel, 120 per notch (DIMOFS_Z)
    // DIPROP_AXISMODE: mice default to relative. In absolute mode the X/Y
    // axes report a running mickey total instead of per-poll deltas.
    bool axisAbsolute = false;
    int32_t absX = 0;
    int32_t absY = 0;
    // Joystick DIPROP_RANGE: whole device (DIPH_DEVICE) and per axis offset
    // (DIPH_BYOFFSET). Windows' default joystick range is 0..65535.
    int32_t rangeMin = 0, rangeMax = 65535;
    std::unordered_map<uint32_t, std::pair<int32_t, int32_t>> axisRange;

    // Data format tracking (S7)
    struct FormatObject {
        uint32_t dwOfs;   // offset in the app's data format
        uint32_t dwType;
        // Device object (standard DIMOFS_* offset) this entry is bound to,
        // or 0xFFFFFFFF if none. Mice only; other devices use dwOfs.
        uint32_t devOfs = 0xFFFFFFFF;
    };
    uint32_t formatDataSize = 0;
    std::vector<FormatObject> formatObjects;
};

using GameSettings = Graphics::Settings;

// The host process, as USER32 sees it: the shared host instance held
// the game settings.
struct Host {
    GameSettings& m_gameSettings = Graphics::settings;
    const GameSettings& GetGameSettings() const { return m_gameSettings; }
};
inline Host s_host;
inline Host* const s_instance = &s_host;
inline Host* GetInstance() { return s_instance; }


struct WindowClassInfo {
    uint32_t style = 0;
    uint32_t lpfnWndProc;  // Guest address of window procedure
    std::wstring className;
    int cbClsExtra = 0;
    int cbWndExtra = 0;
    bool isDialog = false;
    uint32_t hInstance = 0;
    uint32_t hbrBackground = 0;
    uint32_t hCursor = 0;
    uint32_t hIcon = 0;
    uint32_t hIconSm = 0;
    std::wstring menuName;
    // Built-in control class this one superclasses (e.g. L"BUTTON"), or empty.
    std::wstring baseClassName;
    // cbClsExtra bytes (GetClassLong/SetClassLong with an index >= 0),
    // sized on first use.
    std::vector<uint8_t> classExtra;
};

inline const uint16_t kButtonClassAtom = 0x8000;
inline const uint16_t kEditClassAtom   = 0x8001;
inline const uint16_t kDialogClassAtom = 0x8002;
inline const uint16_t kStaticClassAtom = 0x8004;
extern uint32_t s_activeWindow;
extern std::atomic<uint64_t> s_asyncKeySeq[256];
extern uint32_t s_captureWindow;
extern uint32_t s_currentCursorHandle;
extern int s_cursorClipBottom;
extern int s_cursorClipLeft;
extern int s_cursorClipRight;
extern int s_cursorClipTop;
extern int s_cursorDisplayCount;
extern Desktop* s_desktop;
extern std::unordered_map<void*, DInputDeviceState> s_dinputDevices;
extern std::mutex s_dinputMutex;
extern uint32_t s_focusedWindow;
inline std::atomic<bool> s_guestMouseLookRequested{false};
// Set while the guest's own PostMessage/PostThreadMessage queues a message:
// what it posts itself is never treated as user input.
extern thread_local bool s_guestPostingMessage;
extern bool s_hasCursorClip;
extern std::unordered_map<uint32_t, WindowHook> s_hooks;
// Hooks may be installed from a guest thread while host input dispatches
// callbacks on another thread.  Never iterate s_hooks without this lock.
extern std::mutex s_hooksMutex;
extern std::unordered_map<uint32_t, ImageListInfo> s_imageLists;
extern bool s_inGuestWndProc;
extern std::map<int, bool> s_keyEdgePressed;
extern std::map<int, bool> s_keyStates;
extern std::mutex s_keyStatesMutex;
extern int32_t s_lastMessagePosX;
extern int32_t s_lastMessagePosY;
extern uint32_t s_lastMessageTime;
extern uint32_t s_mainThreadId;
// SetDisplayMode resize request (thread-safe communication from guest to main thread)
extern int s_pendingDisplayModeWidth;
extern int s_pendingDisplayModeHeight;
extern std::deque<GuestMsg> s_msgQueue;
extern std::condition_variable_any s_msgQueueCond;
extern std::recursive_mutex s_msgQueueMutex;
extern uint32_t s_nextHookHandle;
extern uint32_t s_nextTimerId;
// Authorisation flag for presentOnPeekMessage/presentOnGetMessage.
// Set to true by PeekMessageA/GetMessageA before their authorised
// RenderDirectDrawFrame call, cleared after.  RenderDirectDrawFrame
// bails early when a game override is active but this flag is false,
// catching stray presents from Blt, Lock/Unlock, Flip, GDI, palette,
// etc. that would show the intermediate cursor-less frame.
extern bool s_presentAllowedByGameOverride;
extern bool s_sdlQuitRequested;
extern std::unordered_map<int, uint32_t> s_sysColorBrushCache;
extern std::recursive_mutex s_timerMutex;
extern std::vector<Timer> s_timers;
extern bool s_userReleasedMouse;
extern std::map<uint32_t, std::map<int, long>> s_windowLongs;
// Window property storage (SetProp/GetProp)
extern std::unordered_map<uint32_t, std::unordered_map<std::string, uint32_t>> s_windowProps;
// MessageBox synchronization
extern std::map<uint32_t, int> s_messageBoxResults;
extern std::condition_variable s_msgBoxCv;
extern std::mutex s_msgBoxMutex;
// Prevent guest from ever seeing focus loss.  All focus-query APIs return valid
// handles, keyboard state is never zeroed by host focus events, and deactivation
// messages are not sent.  Triggered by the restrictFocusLoss game override.
extern bool s_activationMessagesSent;
// Child process: guest screen cursor position derived from the mouse
// messages the parent forwards (the child sees no host mouse motion).
extern bool s_forwardedCursorValid;
extern int s_forwardedCursorX, s_forwardedCursorY;
extern std::string s_guestExePath;
extern std::map<uint32_t, Menu> s_menus;
extern uint32_t s_nextMenuHandle;
extern std::map<uint32_t, uint32_t> s_windowMenus;
extern std::map<uint32_t, uint32_t> s_dialogFuncs;
extern uint16_t s_nextClassAtom;
extern std::map<uint16_t, WindowClassInfo> s_windowClasses;
extern std::map<uint32_t, uint16_t> s_windowToClass;
inline Desktop* GetDesktop() { return s_desktop; }
inline uint32_t GetActiveWindowHandle() { return s_activeWindow; }
inline uint32_t GetFocusedWindow() { return s_focusedWindow; }
inline uint32_t GetCaptureWindow() { return s_captureWindow; }
extern std::atomic<bool> s_hostInputSuppressed;
inline void SetHostInputSuppressed(bool suppressed) {
    s_hostInputSuppressed.store(suppressed, std::memory_order_release);
}
inline bool IsHostInputSuppressed() {
    return s_hostInputSuppressed.load(std::memory_order_acquire);
}
inline uint32_t GetDirectDrawWindowHandle() { return DDraw::CooperativeWindow(); }
// Host dialogs own the displayed pointer while guest callbacks continue
// changing their cursor. Also consumed by remote desktop cursor sync.
inline std::atomic<uint32_t> s_dialogCursorOverride{0};
// Lock-key toggles (bit 0 Caps Lock, bit 1 Num Lock, bit 2 Scroll Lock)
// for GetKeyState and TranslateMessage. A child process sees no host key
// events, so the parent sends its toggles with every forwarded message.
inline std::atomic<uint32_t> s_forwardedKeyToggles{0};
inline std::atomic<bool> s_haveForwardedKeyToggles{false};
inline uint32_t GetCurrentCursorHandle() {
    const uint32_t dialogCursor = s_dialogCursorOverride.load();
    return dialogCursor ? dialogCursor : s_currentCursorHandle;
}
inline std::atomic<bool> s_cursorClearedByGuest{false};
inline bool IsCursorVisible() { return s_dialogCursorOverride.load() != 0 || s_cursorDisplayCount >= 0; }
inline bool IsCursorCleared() {
    return s_dialogCursorOverride.load() == 0 && s_cursorClearedByGuest.load(std::memory_order_relaxed);
}
inline bool HasCursorClip() { return s_hasCursorClip; }
// Set around Desktop::HandleEvent by event loops that already pushed this
// SDL motion event to DirectInput, so Desktop doesn't push it a second time.
inline bool s_dinputMotionPushed = false;

extern std::atomic<bool> s_presentOverrideActive;
} // namespace User32
