#pragma once
#include <cstdint>

// The LOGFONT a control draws its own text with (WM_SETFONT, the dialog font).
// face[0] == 0: none set; the control uses the desktop's default face.
namespace User32 {
struct ControlFont {
    int32_t height = 0, weight = 0;
    uint8_t italic = 0, charSet = 0, quality = 0, pitchAndFamily = 0;
    char face[32] = {};
    bool Set() const { return face[0] != 0; }
    bool operator==(const ControlFont& o) const {
        if (height != o.height || weight != o.weight || italic != o.italic || charSet != o.charSet ||
            quality != o.quality || pitchAndFamily != o.pitchAndFamily) return false;
        for (int i = 0; i < 32; ++i) if (face[i] != o.face[i]) return false;
        return true;
    }
    bool operator!=(const ControlFont& o) const { return !(*this == o); }
};

enum class DesktopOp : uint8_t {
    CreateWindow = 1,
    DestroyWindow,
    SetWindowTitle,
    AddDrawCmd,
    SetFramebuffer,
    SetFullscreen,
    // Input events (Server -> Client)
    InputEvent,
    ForwardMessage,

    // Remote ListBox operations (Client -> Server)
    ListBoxAddString,
    ListBoxResetContent,
    ListBoxSetCurSel,

    // Paint batch operations (Client -> Server)
    BeginPaintBatch,
    EndPaintBatch,

    // Window state mirroring (Client -> Server)
    SyncWindow,        // SyncWindowReq + title bytes
    BlitGdiAccum,      // BlitGdiAccumReq + w*h BGRA pixels
    GdiLine,           // GdiLineReq
    BringToFront,      // GenericHandleReq
    ClearCommands,     // GenericHandleReq
    SetStaticImage,    // StaticImageReq + width*height*4 pixels (0x0 clears)

    // Runtime settings (Server -> Client)
    SetGameSetting,    // GameSettingReq: an overlay Compat toggle, applied to the child's session

    // Cursor mirroring (Client -> Server)
    SetCursorState,    // CursorStateReq + width*height*4 BGRA pixels (0x0 = system arrow)
    ListBoxInsertString, // ListBoxInsertStringReq

    // Guest SetCursorPos in a child (Client -> Server), acknowledged by
    // WarpCursorDone (Server -> Client, no payload) once the pointer moved.
    WarpCursor,        // WarpCursorReq
    WarpCursorDone,

    // Cross-process access (ReadProcessMemory & co. on a child's handle).
    ProcRequest,       // Server -> Client: ProcRequestHdr (+ bytes to write)
    ProcResponse,      // Client -> Server: ProcResponseHdr (+ bytes read)

    // The child's guest called ExitProcess (Client -> Server). The host process
    // may live on to relay a grandchild's session, but on Windows the process
    // handle signals now: parents polling GetExitCodeProcess must see the exit.
    GuestExited,       // GuestExitedReq

    // SysListView32 contents (Client -> Server): the parent draws the child's
    // controls, so it needs the list's items, columns and selection.
    ListViewSync,      // ListViewSyncReq + serialized columns and items

    // Cross-process FindWindow / FindWindowEx query.
    FindWindow,        // Client -> Server: FindWindowReq
    FindWindowResp,    // Server -> Client: FindWindowResp
    OverwriteGdiRegion, // Client -> Server: OverwriteGdiRegionReq

    // A thread of the child that the parent holds a handle to (DuplicateHandle
    // out of the child, see ProcRequestKind::WatchThread) ended (Client -> Server).
    RemoteThreadExited  // RemoteThreadExitedReq
};

enum class ProcRequestKind : uint32_t {
    ReadMemory = 1,    // read `size` bytes at `addr`
    WriteMemory,       // write the trailing bytes at `addr`
    SuspendMain,       // suspend the child's main thread; result = previous count
    ResumeMain,        // resume it; result = previous count
    AllocMemory,       // VirtualAlloc in the child: addr/size + {type, protect} payload; result = base
    // addr = a thread handle of the child, which the parent is duplicating into
    // itself. Fails unless it names a thread. result = exit code; the 4 reply
    // bytes are 1 when the thread has already ended. Otherwise the child sends
    // RemoteThreadExited when it does.
    WatchThread
};

struct ProcRequestHdr {
    uint32_t id;
    ProcRequestKind kind;
    uint32_t addr;
    uint32_t size;
};

struct ProcResponseHdr {
    uint32_t id;
    uint32_t ok;       // 1 = success
    uint32_t result;   // bytes transferred, or previous suspend count
};

// Overlay settings a child process mirrors (GameSettingReq::id).
enum class RuntimeSetting : uint32_t {
    CpuTargetMhz = 1,
    DeferredPresent,
    CursorVisible,
    PaletteIndexShift,
    FrameRateLimit,
    DeferredPresentFlushMs,
    GpuProfile,
    VideoMemoryMB,
    GameSpeedPercent,
    CdDisc          // index into the --mount-iso discs now in D:
};

enum class InputEventType : uint8_t {
    MouseMove = 1,
    MouseButtonDown,
    MouseButtonUp,
    KeyDown,
    KeyUp,
    Char,
    DInputMouse
};

struct PacketHeader {
    DesktopOp op;
    uint32_t payloadSize;
};

// Payloads
struct CreateWinReq {
    uint32_t handle; // Client-side handle
    int x, y, w, h;
    uint32_t parentHandle; // Client-side parent handle
    uint32_t controlId;
    uint32_t style;
    uint32_t extStyle;
    char title[64];
    char className[64];
};

struct CreateWinResp {
    uint32_t hostHandle;
};

struct DestroyWinReq {
    uint32_t handle;
};

// Generic single-handle request (BeginPaintBatch, EndPaintBatch, etc.)
struct GenericHandleReq {
    uint32_t handle;
};

// BeginPaintBatch: clipped != 0 limits the paint to x, y, w, h (a partial update region).
struct PaintBatchReq {
    uint32_t handle;
    int32_t x, y, w, h;
    uint8_t clipped;
    uint8_t reserved[3];
};

struct SetTitleReq {
    uint32_t handle;
    char title[128];
};

struct DrawCmdReq {
    uint32_t handle;
    // We flatten the DrawCmd struct
    uint8_t type; // DrawCmd::Type
    int x, y, w, h;
    uint32_t color;
    uint32_t textLen;      // text bytes follow the struct
    int bitmapWidth;
    int bitmapHeight;
    uint32_t bitmapLen;    // BGRA bytes follow the text
    int fontHeight;        // DrawCmd::fontHeight (selected LOGFONT lfHeight, 0 = default)
    uint8_t overlay;       // DrawCmd::overlay
    uint8_t nonClient;     // GetWindowDC non-client surface
};

struct SetFramebufferReq {
    uint64_t producedNs; // Same-host monotonic clock; zero when perf=0.
    uint64_t frameId;
    uint32_t handle;
    int width;
    int height;
    // Pixels follow immediately
};

struct OverwriteGdiRegionReq {
    uint32_t handle;
    int32_t x, y, w, h;
};

struct SetFullscreenReq {
    uint32_t handle;
    uint8_t fullscreen; // 1=true, 0=false
};

struct InputEventReq {
    InputEventType type;
    uint32_t windowHandle; // Client-side handle
    int x, y; // Mouse pos
    int button; // Mouse button or Key code
    int extra;  // Modifiers or scan code
};

struct GameSettingReq {
    uint32_t id;   // RuntimeSetting
    int32_t value; // bools are 0/1
};

struct GuestExitedReq {
    uint32_t exitCode;
};

struct RemoteThreadExitedReq {
    uint32_t handle;   // The thread's handle in the child
    uint32_t exitCode;
};

struct WarpCursorReq {
    uint32_t handle; // Client-side window handle
    int x, y;        // Client-area point of that window, in guest pixels
};

// ForwardMessageReq::handle for a child's HWND_BROADCAST of a registered message.
static constexpr uint32_t kForwardBroadcastHandle = 0xFFFFFFFFu;

struct ForwardMessageReq {
    uint32_t handle; // Client-side window handle
    uint32_t message;
    uint32_t wParam;
    uint32_t lParam;
    uint64_t sentNs; // perf=1: sender's PerfNowNs() at enqueue; 0 otherwise
    uint32_t keyToggles; // parent -> child: CurrentKeyToggles()
};

struct ListBoxAddStringReq {
    uint32_t handle; // Client-side window handle
    char text[256];
};

struct ListBoxInsertStringReq {
    uint32_t handle;
    int32_t index;
    char text[256];
};

struct ListBoxSetCurSelReq {
    uint32_t handle; // Client-side window handle
    int32_t index;
};

// Followed by `dataLen` bytes: per column {i32 width, u16 len, text}, then per
// item {u32 state, i32 image, u16 textCount, textCount x {u16 len, text}} where
// text 0 is the item label and the rest are its sub-items.
struct ListViewSyncReq {
    uint32_t handle;   // Client-side window handle
    uint32_t exStyle;  // LVS_EX_*
    int32_t scrollRow;
    int32_t imageW, imageH; // item image size (image lists stay in the client)
    uint32_t columnCount;
    uint32_t itemCount;
    uint32_t dataLen;
};

struct ListBoxResetContentReq {
    uint32_t handle; // Client-side window handle
};

// Full mirrored state of one client window. Sent whenever any field changes,
// since user32 mutates VirtualWindow fields directly (ShowWindow, SetWindowPos...).
struct SyncWindowReq {
    uint32_t handle; // Client-side window handle
    int x, y, w, h;
    uint32_t style;
    uint32_t extStyle;
    uint8_t visible;
    uint8_t enabled;
    uint8_t comboBoxOpen;
    uint8_t reserved;
    int32_t checkState;
    int32_t listSelection;
    int32_t listTopIndex;
    ControlFont font;
    uint32_t titleLen; // title bytes follow the struct
};

struct BlitGdiAccumReq {
    uint32_t handle; // Client-side window handle
    int x, y, w, h;  // w*h*4 BGRA bytes follow
    uint8_t nonClient;
    uint8_t reserved[3];
};

struct GdiLineReq {
    uint32_t handle; // Client-side window handle
    int x1, y1, x2, y2;
    uint32_t color;
    int32_t rop2;     // SetROP2 mode (R2_COPYPEN = 13)
    uint8_t skipLast; // Leave out the end point, as LineTo does
    uint8_t nonClient;
    uint8_t reserved[2];
};

// A static control's icon/bitmap. HBITMAP/HICON handles only mean something in
// the child process, so the pixels travel instead.
// The child's USER32 cursor, which the parent draws over the child's windows.
struct CursorStateReq {
    uint8_t visible;        // ShowCursor display count >= 0
    uint8_t reserved[3];
    uint32_t ddrawHandle;   // Client-side DirectDraw window (0 = none)
    int hotspotX, hotspotY;
    int width, height;      // width*height*4 BGRA bytes follow; 0x0 = system arrow
};

struct StaticImageReq {
    uint32_t handle;    // Client-side window handle
    uint32_t imageType; // VirtualWindow::imageType
    int width, height;  // width*height*4 bytes follow (VirtualWindow image pixel layout)
};

struct FindWindowReq {
    uint32_t id;
    uint32_t parentHandle;
    uint32_t childAfterHandle;
    uint8_t hasClass;
    uint8_t hasTitle;
    uint8_t reserved[2];
    char className[128];
    char title[128];
};

struct FindWindowResp {
    uint32_t id;
    uint32_t handle; // 0 if not found; local client handle or kRemoteHwndTag | hostHandle
};
} // namespace User32
