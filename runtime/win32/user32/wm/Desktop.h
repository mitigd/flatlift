#pragma once
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include "Common/SdlRender.h"
#include <vector>
#include <string>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <cmath>
#include <queue>

// Desktop icon
namespace User32 {
struct DesktopIcon {
    int x, y;
    int w, h;  // icon size
    std::string label;
};
} // namespace User32
#include <unordered_map>
#include <map>
#include "DesktopProtocol.h"
#include "Common/ClassicNonClient.h"
#include "ddraw/present.hpp"
#include "user32_sdk.hpp"
#include "Desktop/MouseFilter.h"

// Parent/child desktop IPC channel: a named pipe on Windows, a Unix socket fd elsewhere.
namespace User32 {
#ifdef _WIN32
// A host HANDLE; host/host_platform.h does the Win32 calls (no <windows.h> here).
using IpcHandle = void*;
#define FL_IPC_INVALID ((void*)(intptr_t)-1)
#else
using IpcHandle = int;
#define FL_IPC_INVALID (-1)
#endif

// DROPFILES struct — was added for Shell32 drag-drop (7f633d5).
// DISABLED: buggy in fullscreen. Revisit later.
//#pragma pack(push, 1)
//struct ShellDropFiles {
//    uint32_t pFiles;
//    int32_t  pt_x;
//    int32_t  pt_y;
//    int32_t  fNC;
//    int32_t  fWide;
//};
//#pragma pack(pop)

struct DrawCmd {
    enum Type { TEXT, RECT, LINE, TEXT_WRAPPED, BITMAP };
    Type type;
    int x, y, w, h;
    std::string text;
    uint32_t color;
    // For TEXT: the selected GDI font's lfHeight (0 = default face size).
    int fontHeight = 0;
    // For BITMAP type
    int bitmapWidth = 0;
    int bitmapHeight = 0;
    std::vector<uint8_t> bitmapData; // BGRA format
    // BITMAP with real alpha drawn over what came before it (text rasterized for a
    // window without a GDI pixel layer). Never merged into or replacing another
    // bitmap, which would move it under later background fills.
    bool overlay = false;
};

struct ToolbarButton {
    int32_t bitmap = -1;
    int32_t command = 0;
    uint8_t state = 0;
    uint8_t style = 0;
    uint32_t data = 0;
    int32_t string = -1;
};

struct ToolbarBitmapStrip {
    int first = 0;
    int count = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels; // BGRA
};

// One node of a SysTreeView32 control (TVITEM). Handles (HTREEITEM) are `id`.
struct TreeViewItem {
    uint32_t id = 0;
    uint32_t parent = 0;               // 0 = a root item
    std::vector<uint32_t> children;    // in display order
    std::string text;
    int image = 0, selectedImage = 0;  // indexes into the normal image list
    uint32_t state = 0;                // TVIS_*
    int cChildren = 0;                 // TVITEM::cChildren hint (items with no children yet)
    uint32_t lParam = 0;
    int textW = 0;                     // label width, measured when last drawn
};

// One row of a SysListView32 control (LVITEM); items are addressed by index.
struct ListViewItem {
    std::string text;                  // column 0
    std::vector<std::string> subItems; // columns 1..n (index 0 = column 1)
    int image = 0;
    uint32_t state = 0;                // LVIS_*
    uint32_t lParam = 0;
};

struct ListViewColumn {
    std::string text;
    int width = 0;
    int fmt = 0;
};

struct VirtualWindow {
    uint32_t handle;
    uint32_t parentHandle = 0;
    uint32_t controlId = 0; // For child windows (buttons), this is the ID sent in WM_COMMAND
    uint32_t userData = 0;  // GWL_USERDATA
    uint32_t extraBytesAddr = 0; // Guest memory address for cbWndExtra bytes
    uint32_t extraBytesSize = 0; // Size of allocated extra bytes
    std::string title;
    std::string className;
    // Bound to a class registered by guest code (its window procedure paints it),
    // so the host does not draw built-in chrome for a matching class name.
    bool guestClassProc = false;
    SDL_Rect rect;
    bool visible;
    // Guest-side WS_VISIBLE state. `visible` is a render heuristic that shows
    // top-level windows created hidden; this stays false until the guest
    // actually shows the window, so UpdateWindow paints nothing before that.
    bool guestShown = true;
    std::vector<DrawCmd> commands;
    std::vector<DrawCmd> paintBatch;   // batched during BeginPaint→EndPaint
    bool             paintBatchActive = false;
    // BeginPaint of a partial update region: the batch repaints only this rect
    // (EndPaintBatch keeps the rest of the old commands and clips the new ones).
    bool             paintBatchClipped = false;
    SDL_Rect         paintBatchClip = {0, 0, 0, 0};
    std::vector<uint32_t> children;
    uint32_t mdiActiveChild = 0;
    uint32_t mdiFirstChildId = 0;
    
    // Window long values storage (for SetWindowLongPtr/GetWindowLongPtr)
    std::unordered_map<int, long> windowLongValues;
    
    // GDI framebuffer for bitmap rendering
    SDL_Texture* framebuffer = nullptr;
    int fbWidth = 0;
    int fbHeight = 0;

    // Cached texture for GDI BITMAP draw commands (avoids Create/Destroy per cmd)
    SDL_Texture* gdiBmpCache = nullptr;
    int gdiBmpCacheW = 0;
    int gdiBmpCacheH = 0;
    
    // Persistent GDI accumulation buffer (host-side BGRA). Lines draw here
    // to avoid unbounded DrawCmd::LINE growth. Texture updated in render loop.
    std::vector<uint8_t> gdiAccum;
    int lastRenderAbsX = 0, lastRenderAbsY = 0; // origin used by the last RenderWindow (click diagnostics)
    // A fullscreen GL context presents here: like a Windows ICD in exclusive fullscreen,
    // its frames cover the window's child windows (OpenGLide over MTM2's MFC frame).
    bool glExclusivePresent = false;
    bool vulkanExclusivePresent = false;
    int gdiAccumW = 0;
    int gdiAccumH = 0;
    bool gdiAccumDirty = false;

    // Non-client surface (GetWindowDC): origin is the window's top-left.
    std::vector<DrawCmd> ncCommands;
    std::vector<uint8_t> ncGdiAccum;
    int ncGdiAccumW = 0;
    int ncGdiAccumH = 0;
    bool ncGdiAccumDirty = false;
    SDL_Texture* ncGdiBmpCache = nullptr;
    int ncGdiBmpCacheW = 0;
    int ncGdiBmpCacheH = 0;
    
    uint32_t style = 0;
    uint32_t extStyle = 0;
    // The client area the window procedure chose in its last WM_NCCALCSIZE, when
    // it did not leave the message to DefWindowProc (Winamp's skinned windows make
    // the whole window client area). ncDefaultSeen: DefWindowProc handled the
    // message being sent.
    bool ncCustom = false;
    bool ncDefaultSeen = false;
    bool ncNeedsPaint = false;
    ClassicNc::Insets ncInsets;
    bool fullscreen = false;
    bool hostFullscreenOverride = false; // Host-only topfullscreen=1; guest metrics stay windowed.
    SDL_Rect displayOverride = {0, 0, -1, -1}; // When w/h > 0, render at this rect instead of win.rect (game fullscreen scaling)
    SDL_Texture* gdiScaleTarget = nullptr;
    int gdiScaleTargetW = 0;
    int gdiScaleTargetH = 0;
    bool needsRepaint = true;
    bool hasMenu = false;
    uint32_t menuHandle = 0; // Handle to the attached menu
    uint32_t systemMenuHandle = 0; // Private copy returned by GetSystemMenu
    bool menuVisible = false; // Whether to render the menu bar (toggled with ALT+M in fullscreen, defaults hidden)
    std::vector<SDL_Rect> menuItemRects; // Clickable regions for each menu item (for click detection)
    
    // Button interaction state
    bool enabled = true;
    bool buttonPressed = false;
    uint32_t buttonBitmap = 0;
    uint32_t buttonIcon = 0;
    // A left press on a built-in button: tracked by the desktop's own input
    // (desktopClick, which completes the click itself), or begun by a
    // WM_LBUTTONDOWN the program sent (msgClickArmed, completed by WM_LBUTTONUP).
    bool desktopClick = false;
    bool msgClickArmed = false;
    bool buttonHovered = false;
    int checkState = 0;  // BM_SETCHECK / BM_GETCHECK value (0=unchecked, 1=checked, 2=indeterminate)
    uint32_t ownerHandle = 0; // For popup/dialog windows: the owning window (parentHandle stays 0)
    uint32_t ownerThreadId = 0; // Guest thread ID that owns this window
    
    // Window state
    bool isMinimized = false;
    bool isMaximized = false;
    bool restoreToMaximized = false;
    bool hasBeenMinimized = false;
    bool needsSizeMove = false;   // created hidden: WM_SIZE/WM_MOVE wait for the first ShowWindow
    SDL_Rect restoreRect = {0, 0, 0, 0};
    SDL_Rect dirtyRect = {0, 0, 0, 0}; // Union of invalidated regions (InvalidateRect)
    bool dirtyRectValid = false;       // dirtyRect contains partial update region
    bool fullInvalidation = true;      // whole client area invalid; next paint should rebuild retained cmds
    // The partial update region as disjoint client-coordinate rectangles; dirtyRect
    // is their bounding box. Meaningful while dirtyRectValid and !fullInvalidation.
    std::vector<SDL_Rect> updateRects;
    // The update region still needs WM_ERASEBKGND. Showing a top-level window
    // erases at once (as Windows does), so DefWindowProc's WM_PAINT does not
    // erase over what the app drew with GetDC before handing the paint on.
    bool erasePending = true;
    // A built-in control (or a superclass of one) whose guest window procedure
    // answered WM_PAINT without passing it to the built-in procedure: it draws its
    // own content, so the desktop must not draw the control's caption over it.
    bool guestPaintsContent = false;
    // What the parent answered to WM_CTLCOLORSTATIC when the built-in static
    // procedure painted: the caption's text color (COLORREF) and whether the
    // background is transparent. Unset: black text.
    bool ctlColorSet = false;
    uint32_t ctlTextColor = 0;
    bool ctlTransparent = false;
    
    // Static control image support (STM_SETICON / STM_SETIMAGE)
    uint32_t imageType = 0;   // 0=None, 1=Icon, 2=Bitmap (matches STM_SETIMAGE types approximately)
    uint32_t imageHandle = 0; // Handle to the image (HICON or HBITMAP)

    // WM_SETFONT / WM_GETFONT (dialog template font or app-assigned HFONT)
    uint32_t fontHandle = 0;
    ControlFont font; // fontHandle's LOGFONT; travels to the parent desktop, where the handle means nothing
    bool modelessDialog = false; // CreateDialog*: DefDlgProc must not EndDialog on IDOK/IDCANCEL
    // What DefDlgProc keeps per dialog. dlgInfo: DefDlgProc has handled this window,
    // so IsDialogMessage treats it as a dialog. dlgDefId: the default push button's
    // ID (DM_SETDEFID, or the template's DEFPUSHBUTTON); 0 = none.
    bool dlgInfo = false;
    uint32_t dlgDefId = 0;
    uint32_t dlgFocus = 0; // the control that had the focus when the dialog was deactivated
    // A MessageBox dialog: DefDlgProc ends it on a button's WM_COMMAND.
    bool msgBox = false;
    uint32_t msgBoxType = 0; // MB_* flags

    // Top-level caption icon support (WM_SETICON)
    uint32_t windowIconBig = 0;    // ICON_BIG
    uint32_t windowIconSmall = 0;  // ICON_SMALL/ICON_SMALL2
    
    // ListBox/ComboBox support
    std::vector<std::string> listItems;     // Items in the listbox/combobox
    std::vector<uint32_t>   listItemData;  // Per-item data (CB_SETITEMDATA / CB_GETITEMDATA)
    int listSelection = -1;                // Currently selected item index (-1 = none)
    int listCaretIndex = 0;                // Focused/caret item index
    int listTopIndex = 0;                  // First visible item in scrolled list
    int listItemHeight = 16;               // Height of each item in pixels
    bool ownerDrawMeasured = false;        // LBS_OWNERDRAW*: WM_MEASUREITEM / LB_SETITEMHEIGHT gave listItemHeight
    bool comboBoxOpen = false;             // For ComboBox only: whether dropdown is open
    bool comboBoxJustOpened = false;       // True if dropdown was opened on this mouse-down (ignore the immediate mouse-up)
    uint32_t comboEditWindow = 0;
    uint32_t comboListWindow = 0;
    int comboDroppedHeight = 100;          // Requested total height before closing the dropdown
    int comboSelectionHeight = 18;
    int comboDroppedWidth = 0;             // Zero follows the control width
    int ComboHeaderHeight() const { return comboListWindow ? comboSelectionHeight + 6 : 22; }

    // StatusBar support (msctls_statusbar32)
    std::vector<int32_t> statusPartRightEdges; // Right edge x for each part (client coords)
    std::vector<std::string> statusPartTexts;  // Text per part
    bool statusSimpleMode = false;             // SB_SIMPLE
    std::string statusSimpleText;              // Text used in simple mode / part 255

    // ToolbarWindow32 state. Buttons use the 20-byte Win32 TBBUTTON layout.
    std::vector<ToolbarButton> toolbarButtons;
    std::vector<ToolbarBitmapStrip> toolbarBitmapStrips;
    int toolbarBitmapCount = 0;
    int toolbarButtonWidth = 24;
    int toolbarButtonHeight = 22;
    int toolbarBitmapCellWidth = 16;
    int toolbarBitmapCellHeight = 15;
    int toolbarPressedIndex = -1;

    // Edit control support
    int editSelStart = 0;
    int editSelEnd = 0;
    uint16_t editImeStatus = 0;
    bool editDialogMode = false;

    // SysTabControl32 support
    std::vector<std::string> tabItems;  // Tab label strings in order
    std::vector<uint32_t> tabItemParams;
    int tabActiveIndex = 0;             // Currently selected tab (0-based)

    // msctls_updown32 support (comctl32 defaults: range 100..0, pos 0)
    int32_t updownMin = 100;
    int32_t updownMax = 0;
    int32_t updownPos = 0;
    uint32_t updownBuddy = 0;
    bool updownBuddyResolved = false;   // UDS_AUTOBUDDY lookup done (or UDM_SETBUDDY sent)

    // SysTreeView32 support
    std::unordered_map<uint32_t, TreeViewItem> treeItems;
    std::vector<uint32_t> treeRoots;
    uint32_t treeNextId = 0x1000;
    uint32_t treeSelected = 0;          // TVGN_CARET
    uint32_t treeNormalImageList = 0;   // TVSIL_NORMAL
    uint32_t treeStateImageList = 0;    // TVSIL_STATE
    int treeIndent = 19;
    int treeItemHeight = 18;
    int treeScrollRow = 0;              // first visible row (TVGN_FIRSTVISIBLE)
    uint32_t treeBkColor = 0xFFFFFFFFu; // COLORREF, or CLR_DEFAULT
    uint32_t treeTextColor = 0xFFFFFFFFu;
    uint32_t treeLastClickTick = 0;     // double-click detection
    uint32_t treeLastClickItem = 0;

    // SysListView32 support
    std::vector<ListViewItem> lvItems;
    std::vector<ListViewColumn> lvColumns;
    uint32_t lvImageNormal = 0;         // LVSIL_NORMAL
    uint32_t lvImageSmall = 0;          // LVSIL_SMALL
    uint32_t lvImageState = 0;          // LVSIL_STATE
    uint32_t lvExStyle = 0;             // LVS_EX_*
    int lvScrollRow = 0;                // first visible row (LVM_GETTOPINDEX)
    int lvSelectionMark = -1;
    uint32_t lvBkColor = 0xFFFFFFFFu;   // COLORREF, or CLR_DEFAULT
    uint32_t lvTextColor = 0xFFFFFFFFu;
    uint32_t lvLastClickTick = 0;       // double-click detection
    int lvLastClickItem = -1;
    int lvSyncedImageW = 0;             // parent-side copy: image size the client lays out with
    int lvSyncedImageH = 0;

    // Scrollbar drag state (listbox/combobox drag-to-scroll)
    bool scrollbarDragging = false;
    int scrollbarDragBaseY = 0;   // Mouse Y (child-relative) at drag start
    int scrollbarDragBaseIndex = 0; // listTopIndex at drag start
};

// How the guest framebuffer is scaled into the SDL window when the window
// is larger than the guest's requested resolution.
enum class ScaleMode {
    None,     // Window resizes to match guest resolution (legacy behaviour)
    Stretch,  // Fill the entire window, ignore aspect ratio
    Integer,  // Scale by the largest integer multiple that fits in the window, centred
    Aspect,   // Fit framebuffer into window preserving aspect ratio, letterboxed
};

// Framebuffer update to be processed on main thread
struct FramebufferUpdate {
    uint64_t producedNs = 0, frameId = 0, queuedNs = 0;
    size_t pixelOffset = 0; // IPC payload retains its request header; pixels follow it.
    uint32_t windowHandle;
    std::vector<uint8_t> pixels;
    int width;
    int height;
};

using VulkanPresenter = ::VulkanPresenter;

class Desktop {
public:
    // Height of the taskbar drawn along the bottom of the screen (hidden while a
    // window is fullscreen). The work area (SPI_GETWORKAREA) excludes it.
    static constexpr int kTaskbarHeight = 28;
    Desktop(int screenWidth = 1280, int screenHeight = 720);
    ~Desktop();

    // IPC Support
    void ConnectToParent(const std::string& pipeName);
    // A Win32 child process numbers its windows from a range of its own; the
    // host creates each mirror window under the same number, so an HWND means
    // the same window in every process, as on Windows.
    void UseProcessHandleRange();
    bool IsRemote() const { return m_isRemote; }
    bool HasRemoteClients() { std::lock_guard<std::recursive_mutex> lock(m_mutex); return !m_clients.empty(); }
    void HandleIPC(); // Called in client main loop to process messages from parent
    void WaitForIPC(int timeoutMs); // Wake on parent input; bounded for periodic state sync
    
    bool IsParentGone() const { return m_parentGone; } // Child: parent socket closed
    // Child: SetCursorPos moved the cursor to a client point of clientHwnd. The
    // parent owns the real pointer, so ask it to move there too.
    void RequestRemoteCursorWarp(uint32_t clientHwnd, int clientX, int clientY);
    // Child: tell the parent this process's guest has exited (see DesktopOp::GuestExited).
    void NotifyParentGuestExited(uint32_t exitCode);
    // Child: a thread the parent watches (ProcRequestKind::WatchThread) ended.
    void NotifyParentThreadExited(uint32_t handle, uint32_t exitCode);
    // Child: true while a warp has not been applied by the parent yet; mouse
    // positions forwarded meanwhile predate the warp.
    bool IsRemoteCursorWarpPending() const { return m_pendingCursorWarps.load() > 0; }

    // Server Support
    void OnClientConnected(IpcHandle pipe);
    void OnClientDisconnected(IpcHandle pipe);
    bool ProcessClientMessage(IpcHandle pipe);
    void ServeClient(IpcHandle pipe); // Blocking read loop for one child; closes the channel on exit
    bool HasClients();
    // Parent: synchronous request to the child on `pipe` (memory read/write, main
    // thread suspend/resume). `data` is the write source or read destination.
    // Returns false if the child is gone, timed out, or refused.
    bool RemoteProcessRequest(IpcHandle pipe, ProcRequestKind kind, uint32_t addr,
                              void* data, uint32_t size, uint32_t* result = nullptr);
    void CloseWindowsNotOwnedByClients(); // Parent guest exited while children still run
    bool ForwardMessageToClient(uint32_t hostHwnd, uint32_t message, uint32_t wParam, uint32_t lParam);
    void ForwardDInputMouseToClient(uint32_t hostHwnd, uint32_t ofs, uint32_t data);
    bool ForwardMessageToParent(uint32_t clientHwnd, uint32_t message, uint32_t wParam, uint32_t lParam);
    void PostBroadcastToLocalWindows(uint32_t message, uint32_t wParam, uint32_t lParam);
    bool ForwardListBoxAddString(uint32_t clientHwnd, const std::string& text);
    bool ForwardListBoxInsertString(uint32_t clientHwnd, int32_t index, const std::string& text);
    bool ForwardListBoxSetCurSel(uint32_t clientHwnd, int32_t index);
    bool ForwardListBoxResetContent(uint32_t clientHwnd);
    // Child: mirror a SysListView32's contents to the parent, which draws it.
    bool ForwardListViewState(const VirtualWindow& win);
    // Parent: the overlay edits this process's settings, but each child process runs
    // its own guest session, so push changes to every child (and to later children).
    void BroadcastGameSetting(RuntimeSetting id, int32_t value);

    uint32_t CreateVirtualWindow(const std::string& title, int x, int y, int w, int h, uint32_t parentHandle = 0, uint32_t controlId = 0, uint32_t style = 0, uint32_t extStyle = 0, const std::string& className = "");
    
    void AddDrawCmd(uint32_t handle, const DrawCmd& cmd, bool nonClient = false);
    void BeginPaintBatch(uint32_t handle, const SDL_Rect* clip = nullptr);
    void EndPaintBatch(uint32_t handle);
    // rop2 is the DC's SetROP2 mode; skipLast leaves out the end point, as
    // LineTo does, so a non-copy line drawn twice restores the pixels exactly.
    void GdiDrawLineToWindow(uint32_t handle, int x1, int y1, int x2, int y2, uint32_t color,
                             int rop2 = 13, bool skipLast = false, bool nonClient = false);
    // Write BGRA pixel data into the window's persistent GDI accumulation buffer.
    // Used by GDI StretchBlt/BitBlt to avoid per-frame SDL texture churn.
    void BlitToGdiAccum(uint32_t handle, const uint8_t* bgraPixels,
                        int dstX, int dstY, int w, int h, bool nonClient = false);
    // Paint `colorRgb` (0x00bbggrr) into gdiAccum wherever `mask` (w*h, top-down)
    // is non-zero, leaving other pixels alone: transparent-mode glyphs.
    void FillMaskToGdiAccum(uint32_t handle, const uint8_t* mask,
                            int dstX, int dstY, int w, int h, uint32_t colorRgb, bool nonClient = false);
    // Drop queued TEXT commands whose origin lies in the rect: an opaque GDI
    // paint there covers them. Text renders above gdiAccum, so without this a
    // console that repaints its background and redraws its lines stacks them.
    void DropTextUnder(uint32_t handle, int x, int y, int w, int h, bool nonClient = false);
    // A primary-surface write replaces older retained GDI in this client rect.
    void OverwriteGdiRegion(uint32_t handle, int x, int y, int w, int h);
    // Copy the window's retained GDI pixels (top-down BGRA) out, so a BitBlt
    // can read from a window DC. False when nothing has been drawn there yet.
    bool HasGdiAccum(uint32_t handle, bool nonClient = false);
    bool CopyGdiAccum(uint32_t handle, std::vector<uint8_t>& outBgra, int& outW, int& outH, bool nonClient = false);
    void SetGlExclusivePresent(uint32_t handle, bool exclusive);
    void SetVulkanExclusivePresent(uint32_t handle, bool exclusive);
    void Render(SDL_Renderer* renderer);
    void RenderGdiSurface(SDL_Renderer* renderer, const std::vector<DrawCmd>& commands,
                          const std::vector<uint8_t>& gdiAccum, int gdiAccumW, int gdiAccumH,
                          bool& gdiAccumDirty, SDL_Texture*& gdiBmpCache,
                          int& gdiBmpCacheW, int& gdiBmpCacheH,
                          int originX, int originY, float scaleX, float scaleY,
                          int vertOff, bool useFramebufferLayer,
                          int guestClientW, int guestClientH);
    void RenderPopups(SDL_Renderer* renderer);
    void HandleEvent(SDL_Event& event);
    void CycleTopLevelWindow(int direction);
    std::string GetWindowTitle(uint32_t handle);
    
    // GDI framebuffer support
    void SetFramebuffer(uint32_t handle, SDL_Renderer* renderer, const uint8_t* pixels, int width, int height);
    void BitBltToFramebuffer(uint32_t handle, int x, int y, int w, int h, const uint8_t* pixels, int srcW);
    SDL_Renderer* GetRenderer() { return cachedRenderer; }
    void SetRenderer(SDL_Renderer* r) { cachedRenderer = r; }
    bool HasPendingUpdate(uint32_t handle);
    
    // Process queued framebuffer updates (call from main thread)
    void ProcessFramebufferQueue(SDL_Renderer* renderer);
    // Main-thread-only fullscreen IPC presentation; restores a skipped texture
    // update to the normal queue whenever eligibility ends.
    bool PrepareIpcFastFrame(bool enabled, int outputWidth, int outputHeight,
                             const char* unavailableReason = nullptr);
    bool PresentIpcFastFrame(VulkanPresenter& presenter);
    // True when the retained direct-path frame has not been presented yet.
    bool HasUnpresentedIpcFastFrame() const { return m_ipcFastFrameActive && m_ipcFastFrameSeq != m_ipcPresentedSeq; }
    bool TryGetDirectFullscreenGdiFrame(std::vector<uint8_t>& outBgra, int& outW, int& outH);
    // Draws the cursor into a BGRA frame that the Vulkan presenter will scale
    // to the desktop with the current scale mode, so the cursor lands where
    // the desktop renderer would draw it.
    bool ComposeCursorAtSource(uint8_t* pixels, int w, int h);
    
    // Fullscreen and resolution support
    void SetFullscreen(uint32_t handle, bool fullscreen);
    void ToggleMenuVisibility(uint32_t handle);  // Toggle menu bar visibility (ALT+M)
    bool SetFullscreenMenuVisibility(uint32_t handle, bool visible);
    // Whether a window's menu bar is drawn: always for a window that is not
    // fullscreen, else when toggled on, or for a Top Fullscreen window whose
    // game keeps it shown (forceTopLevelFullscreenMenu).
    bool FullscreenMenuShown(const VirtualWindow& win) const;
    void SetResolution(int w, int h);
    // Sets the virtual desktop size to the guest's internal resolution while the
    // host SDL window / Vulkan swapchain keeps its larger virtual resolution.
    void SetInternalResolution(int w, int h);
    // A top-level popup at the origin covering the guest display mode set through
    // ChangeDisplaySettings is that mode's screen: scale it to the host desktop.
    void ApplyGuestModeFullscreen(VirtualWindow& win);
    void PromoteTopLevelFullscreen(uint32_t handle);
    void DemoteTopLevelFullscreen(uint32_t handle);
    void KeepLockedFullscreenOnTop();
    void SetGuestDisplayMode(int w, int h); // ChangeDisplaySettings mode; 0x0 clears
    void UpdateFullscreenWindowSize(uint32_t handle, int width, int height);
    
    // Called when the host SDL window toggles fullscreen (Alt+Enter).
    // Updates displayOverride so rendering and mouse mapping use the correct
    // physical window size on the next frame.
    void SyncDisplayOverrideToSdlWindow();

    // Interaction
    bool IsWindowOpen(uint32_t handle);
    bool IsFullScreenWindow(uint32_t handle);
    SDL_Rect GetWindowRect(uint32_t handle);
    void GetGuestClientSize(const VirtualWindow& win, int& outW, int& outH) const;
    // A window's non-client area, Windows Classic theme (Common/ClassicNonClient.h),
    // relative to its window rect. `forRender`: the frame as drawn (none while the
    // window is shown fullscreen, topfullscreen included); otherwise what the guest
    // sees (topfullscreen keeps the windowed frame).
    struct NcLayout {
        ClassicNc::Insets client;  // window rect -> client rect
        int frame = 0;             // outer border, every side
        bool caption = false;
        int captionTop = 0;        // caption bar: captionHeight px, then a 1 px line
        int captionHeight = 0;
        bool smallCaption = false; // WS_EX_TOOLWINDOW
        bool menuBar = false;
        int menuTop = 0;           // menu bar: ClassicNc::kMenuHeight px, then a 1 px line
    };
    NcLayout NonClientLayout(const VirtualWindow& win, bool forRender = false) const;
    // The Classic frame for the window's styles, ignoring a client area the window
    // procedure chose (what DefWindowProc(WM_NCCALCSIZE) returns).
    NcLayout DefaultNonClientLayout(const VirtualWindow& win, bool forRender = false) const;
    // Caption buttons (window-relative), as drawn and hit-tested. Empty rects when absent.
    void CaptionButtonRects(const VirtualWindow& win, SDL_Rect& close, SDL_Rect& maximize, SDL_Rect& minimize) const;
    void GetFullscreenCanvasSize(const VirtualWindow& win, int& outW, int& outH) const;

    void CloseWindow(uint32_t handle);
    void MinimizeWindow(uint32_t handle);
    void RestoreWindow(uint32_t handle);
    static constexpr uint32_t kRemoteHwndTag = 0x80000000u;
    static constexpr uint32_t kProcessHandleRangeBase = 0x01000000u; // UseProcessHandleRange
    static bool IsRemoteHwnd(uint32_t hwnd) { return (hwnd & kRemoteHwndTag) != 0; }
    static uint32_t UnpackRemoteHwnd(uint32_t hwnd) { return hwnd & ~kRemoteHwndTag; }

    VirtualWindow* GetWindow(uint32_t handle);  // For User32 API access
    std::vector<uint32_t> GetTopLevelWindows(); // Get all top-level window handles
    uint32_t RemoteFindWindow(uint32_t parentHandle, uint32_t childAfterHandle,
                              const std::string* cls, const std::string* title);
    // SetParent: moves `handle` under `newParent` (0 = top level), on top of its
    // new siblings. The caller sets the position in the new parent's coordinates.
    bool ReparentWindow(uint32_t handle, uint32_t newParent);
    uint32_t ResolveTopLevelWindow(uint32_t ddrawHwnd, uint32_t focusedWindow, bool preferVisible);
    uint32_t ResolveKeyboardTarget(uint32_t ddrawHwnd, uint32_t focusedWindow);
    void SetWindowTitle(uint32_t handle, const std::string& title);
    void SetConsoleTitle(const std::string& title);

    // Host window caption. The guest names it: whatever the game calls its
    // main window is what the user sees in the taskbar. SetHostWindow also
    // installs the fallback caption used until the guest creates a window.
    void SetHostWindow(SDL_Window* window, const std::string& fallbackName, bool lockCaption = false);
    // Applies a caption the guest thread queued. Main thread only — SDL window
    // calls do not belong on guest threads.
    void ApplyPendingHostCaption();
    void SetWindowRect(uint32_t handle, int x, int y, int w, int h);
    
    // File drag-drop: DISABLED — buggy in fullscreen (7f633d5). Revisit later.
    //void InjectFileDrop(uint32_t hwnd, const std::vector<std::string>& files);
    
    void InvalidateWindow(uint32_t handle);
    void ClearWindowCommands(uint32_t handle);
    void ValidateWindow(uint32_t handle);
    bool DoesWindowNeedRepaint(uint32_t handle);
    // A visible top-level window above the window's top-level ancestor contains
    // it entirely: on Windows its visible region, and so its update region, is
    // empty. Its pending repaint waits until something uncovers it.
    bool IsCoveredFromAbove(uint32_t handle);
    void RequestRepaint() { needsRepaint = true; }
    void BringWindowToFront(uint32_t handle);
    void StartWindowDrag(uint32_t hwnd, int screenX, int screenY);
    void SetWindowZOrder(uint32_t handle, uint32_t insertAfter);
    void KeepOwnedAboveOwners();
    uint32_t ResolveTextInputTarget(uint32_t focusedHandle);

    // The pointer RenderCursor would draw, as a sprite for a presenter that
    // bypasses the desktop renderer (DXVK). False, and out.visible unset, if none.
    int GetMouseX() { return mouseX; }
    int GetMouseY() { return mouseY; }
    uint32_t GetMouseButtonState() const { return mouseButtonState; }
    void ResetHostMouseInput() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        mouseButtonState = 0; mouseDeltaX = mouseDeltaY = 0;
    }
    void ConsumeMouseDelta(int& dx, int& dy) {
        dx = mouseDeltaX;
        dy = mouseDeltaY;
        mouseDeltaX = 0;
        mouseDeltaY = 0;
    }
    void SetMousePos(int x, int y) { mouseX = x; mouseY = y; lastCursorActivityTick = SDL_GetTicks(); }
    void SetCenterReturningMouse(bool enabled);
    bool IsCenterReturningMouse() const { return m_centerReturningMouse; }
    void UpdateCenterReturningMouse();
    void SetMouseSensitivity(float sensitivity) {
        m_mouseFilter.sensitivity = sensitivity;
        m_mouseFilterState.remainderX = 0.0f;
        m_mouseFilterState.remainderY = 0.0f;
    }
    float GetMouseSensitivity() const { return m_mouseFilter.sensitivity; }
    void SetMouseFilter(const MouseFilterSettings& filter) {
        m_mouseFilter = filter;
        m_mouseFilterState.Reset();
    }
    const MouseFilterSettings& GetMouseFilter() const { return m_mouseFilter; }
    int GetScreenWidth() const { return m_screenWidth; }
    int GetScreenHeight() const { return m_screenHeight; }
    // The screen as the guest sees it: the display mode it set when that is
    // smaller than the (scaled) desktop, else the desktop itself. Window
    // geometry the guest reads back (maximize, work area) lives in this space.
    int GetGuestScreenWidth() const { return m_guestModeWidth > 0 ? m_guestModeWidth : m_screenWidth; }
    int GetGuestScreenHeight() const { return m_guestModeHeight > 0 ? m_guestModeHeight : m_screenHeight; }
    
    // Frame-buffer scaling configuration
    void SetScaleMode(ScaleMode mode) { std::lock_guard<std::recursive_mutex> lock(m_mutex); m_scaleMode = mode; }
    ScaleMode GetScaleMode() const { return m_scaleMode; }

    // Taskbar visibility (show_taskbar / taskbar=1): hidden by default, so the
    // work area is the whole screen instead of stopping above it. A game
    // override (GameSettings::showTaskbar) or taskbar=1 draws it again.
    void SetTaskbarHidden(bool hidden) { m_taskbarHidden = hidden; }
    bool IsTaskbarHidden() const { return m_taskbarHidden; }
    int TaskbarHeight() const { return m_taskbarHidden ? 0 : kTaskbarHeight; }

    // Output zoom (1 = off): the presented picture is enlarged about the window
    // centre and the overflow is cropped, on top of the scale mode.
    void SetZoom(float zoom) { std::lock_guard<std::recursive_mutex> lock(m_mutex); m_zoom = zoom < 1.0f ? 1.0f : (zoom > 4.0f ? 4.0f : zoom); }
    float GetZoom() const { return m_zoom; }

    // Windowed GDI scale (1 = off): scales non-fullscreen GDI top-level windows
    // and their controls at presentation/input time while keeping guest metrics 1x.
    void SetGdiScale(float scale) { m_gdiScale = scale < 1.0f ? 1.0f : (scale > 4.0f ? 4.0f : scale); }
    float GetGdiScale() const { return m_gdiScale; }
    float EffectiveGdiScale(const VirtualWindow& win) const {
        return (m_gdiScale > 1.01f && win.parentHandle == 0 && !win.fullscreen && win.displayOverride.w <= 0)
                   ? m_gdiScale
                   : 1.0f;
    }
    TTF_Font* GetScaledUiFont(float scale) const;
    
    // Presentation crop: only this rectangle of the guest desktop is shown, scaled to
    // the window. Mouse positions from the host window are offset by its origin.
    // centered: x/y are an offset from the rectangle centred on the guest screen,
    // so the crop follows a stage the title centres at any resolution.
    void SetCrop(int x, int y, int w, int h, bool centered = false) {
        m_cropX = x; m_cropY = y; m_cropW = w; m_cropH = h; m_cropCentered = centered;
    }
    // Crop clamped to a frame of the given size; false when no crop applies.
    bool GetEffectiveCrop(int frameW, int frameH, SDL_Rect& out) const {
        if (m_cropW <= 0 || m_cropH <= 0 || frameW <= 0 || frameH <= 0) return false;
        int cx = m_cropX, cy = m_cropY;
        if (m_cropCentered) {
            cx += (frameW - m_cropW) / 2;
            cy += (frameH - m_cropH) / 2;
        }
        const int x = cx < 0 ? 0 : (cx >= frameW ? frameW - 1 : cx);
        const int y = cy < 0 ? 0 : (cy >= frameH ? frameH - 1 : cy);
        out = {x, y, m_cropW < frameW - x ? m_cropW : frameW - x,
               m_cropH < frameH - y ? m_cropH : frameH - y};
        return true;
    }
    // Size of the space the host window's pointer events are reported in: the crop
    // when set, else the whole guest screen.
    void GetViewSize(int& w, int& h) const {
        SDL_Rect c;
        if (GetEffectiveCrop(m_screenWidth, m_screenHeight, c)) { w = c.w; h = c.h; }
        else { w = m_screenWidth; h = m_screenHeight; }
    }
    // Minimum window dimensions (prevents tiny windows from guest resolution changes)
    void SetMinWindowSize(int w, int h) { m_minWindowWidth = w; m_minWindowHeight = h; }
    int GetMinWindowWidth() const { return m_minWindowWidth; }
    int GetMinWindowHeight() const { return m_minWindowHeight; }
    
    // Compute source → destination scale factors and offset for the current
    // scale mode.  Returns (offsetX, offsetY, scaleX, scaleY).
    //   guestW/H = framebuffer size, windowW/H = client area size
    void ComputeFramebufferScale(int guestW, int guestH,
                                 int windowW, int windowH,
                                 int& outOffX, int& outOffY,
                                 float& outScaleX, float& outScaleY) const;
    
    // Inverse: map a window/client coordinate back to guest framebuffer space.
    void MapWindowToFramebuffer(int guestW, int guestH,
                                 int windowW, int windowH,
                                 int winX, int winY,
                                 int& outGuestX, int& outGuestY) const;
    
    // Map between host physical window coordinates and guest virtual resolution coordinates
    void MapHostToGuest(int hx, int hy, int& gx, int& gy);
    void MapGuestToHost(int gx, int gy, int& hx, int& hy);
    // Host screen point -> client point of a top-level window (frame, display
    // override and framebuffer scale applied), as WM_MOUSEMOVE reports it.
    SDL_Rect RenderedTopLevelRect(const VirtualWindow& win) const;
    SDL_Point TopLevelClientOffsets(const VirtualWindow& win) const;
    SDL_Point MapScreenToWindowClient(const VirtualWindow& win, int sx, int sy, bool logMapping = true);

    // Middle-click release: when true, mouse can leave the window freely.
    // When false (default), mouseX/Y are clamped to window bounds.
    void SetMouseReleased(bool released) { m_mouseReleased = released; }

    // Popup menu control (called from Win32Host TrackPopupMenu)
    bool HandlePopupMenuKey(uint32_t key);
    void ShowPopupMenu(uint32_t menuHandle, uint32_t ownerWindow, int x, int y, bool returnCmd = false) {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        hasActivePopup = true;
        popupReturnCmd = returnCmd;
        popupSelectedId = 0;
        popupSelectedMenu = 0;
        popupSelectedPos = -1;
        activePopupMenuHandle = menuHandle;
        activePopupOwnerWindow = ownerWindow;
        popupX = x;
        popupY = y;
        popupItemRects.clear();
        popupParents.clear();
        hoveredPopupItem = -1;
    }
    bool HasActivePopup() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        return hasActivePopup;
    }
    uint32_t GetPopupSelectedId() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        return popupSelectedId;
    }
    uint32_t GetPopupSelectedMenu() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        return popupSelectedMenu;
    }
    int GetPopupSelectedPos() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        return popupSelectedPos;
    }
    uint32_t GetActivePopupMenuHandle() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        return activePopupMenuHandle;
    }
    size_t GetPopupDepth() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        return popupParents.size();
    }
    int GetHoveredPopupItem() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        return hoveredPopupItem;
    }
    void ClosePopupMenu() {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        hasActivePopup = false;
    }
    uint32_t WindowOwnerThreadId(uint32_t handle) {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);
        VirtualWindow* win = GetWindow(handle);
        return win ? win->ownerThreadId : 0;
    }
    
private:
    // Push 'title' to the host window caption when it comes from the window
    // we follow: the first top-level window with a real caption, and then
    // that same window as it renames itself. A dialog opened later does not
    // steal the caption, but once the followed window is gone the next one
    // takes over.
    void FollowGuestCaption(uint32_t handle, const std::string& title);

    SDL_Window* m_hostWindow = nullptr;
    bool m_lockHostCaption = false;
    uint32_t m_captionWindow = 0;        // guest window the caption currently follows
    std::string m_pendingCaption;        // queued for the main thread to apply
    bool m_captionPending = false;
    uint32_t m_appliedHostIconHandle = 0;

    std::recursive_mutex m_mutex; // Protects windows vector
    // SDL textures of windows closed off the main thread (EndDialog runs on the
    // guest thread). SDL's renderer is main-thread only, so Render frees them.
    std::vector<SDL_Texture*> m_texturesToDestroy;
    std::vector<VirtualWindow> windows;
    uint32_t nextHandle = 0x10002u;
    uint32_t m_forcedNextHandle = 0; // the next CreateVirtualWindow takes this handle (a client's mirror)
    TTF_Font* font;
    SDL_Renderer* cachedRenderer = nullptr;
    int m_screenWidth;
    int m_screenHeight;
    
    // IPC Members
    bool m_isRemote = false;
    bool m_parentGone = false;
    std::map<uint32_t, int32_t> m_settingOverrides; // overlay-changed settings, replayed to new children
    IpcHandle m_pipe = FL_IPC_INVALID;
    // Parent side: a child's cursor, drawn over the windows that child owns.
    struct RemoteCursor {
        bool valid = false;
        bool visible = true;
        uint32_t ddrawHostHandle = 0;
        int hotspotX = 0, hotspotY = 0, width = 0, height = 0;
        std::vector<uint8_t> pixels; // BGRA; empty = system arrow
    };
    struct ClientSession {
        IpcHandle pipe;
        std::unordered_map<uint32_t, uint32_t> clientToHostHandle; // Client Handle -> Host Handle
        RemoteCursor cursor;
    };
    // Cursor of the child that owns hostHandle, or null for the parent's own windows.
    const RemoteCursor* FindRemoteCursor(uint32_t hostHandle) const;
    std::vector<ClientSession> m_clients;
    void SendPacket(IpcHandle pipe, const void* data, size_t size);
    void QueueFramebufferUpdate(FramebufferUpdate update);
    void SendPacketOwned(IpcHandle pipe, std::vector<uint8_t> packet);
    void SendRemote(DesktopOp op, const void* req, size_t reqSize,
                    const void* tail1 = nullptr, size_t tail1Size = 0,
                    const void* tail2 = nullptr, size_t tail2Size = 0);
    void OnPipeClosed(IpcHandle pipe);
    uint32_t MapClientHandle(IpcHandle pipe, uint32_t clientHandle);

    // Child side: last window state sent to the parent, diffed each IPC tick.
    struct RemoteWindowSnapshot {
        SDL_Rect rect;
        uint32_t style, extStyle;
        bool visible, enabled;
        bool comboBoxOpen;
        int checkState, listSelection, listTopIndex;
        std::string title;
        ControlFont font;
        uint32_t imageType, imageHandle;
        size_t imageBytes; // pixels can be filled in after the handle is set
    };
    std::unordered_map<uint32_t, RemoteWindowSnapshot> m_remoteSnapshots;
    // Child side: last cursor state sent (visible, handle, pixel bytes, DDraw window).
    bool m_sentCursorState = false;
    bool m_sentCursorVisible = false;
    uint32_t m_sentCursorHandle = 0;
    size_t m_sentCursorBytes = 0;
    uint32_t m_sentCursorDDraw = 0;
    std::atomic<int> m_pendingCursorWarps{0};

    // Parent: outstanding cross-process requests, completed by ProcResponse packets.
    struct PendingProcRequest {
        IpcHandle pipe;
        bool done = false;
        bool ok = false;
        uint32_t result = 0;
        std::vector<uint8_t> data;
    };
    std::mutex m_procMutex;
    std::condition_variable m_procCv;
    std::map<uint32_t, PendingProcRequest> m_procPending;
    uint32_t m_nextProcRequestId = 1;
    uint32_t m_childMainSuspendCount = 0; // Child: suspend count requested by the parent

    struct PendingFindWindow {
        bool done = false;
        uint32_t handle = 0;
    };
    std::mutex m_findWindowMutex;
    std::condition_variable m_findWindowCv;
    std::map<uint32_t, PendingFindWindow> m_findWindowPending;
    uint32_t m_nextFindWindowId = 1;
    void HandleProcRequest(const std::vector<uint8_t>& payload);
    void ApplyClientCursorWarp(IpcHandle pipe, uint32_t clientHwnd, int clientX, int clientY);
    void SyncRemoteCursorState();
    void SyncRemoteWindowState();

    // Parent side: static-control images received from children, keyed by the
    // synthetic imageHandle given to the mirrored window (guarded by m_mutex).
    struct MirroredImage {
        int width = 0, height = 0;
        std::vector<uint8_t> pixels;
    };
    std::unordered_map<uint32_t, MirroredImage> m_mirroredImages;
    uint32_t m_nextMirroredImageKey = 0xF0000000u;

    // Repaint state
    bool needsRepaint = true;

    // Tracks virtual mouse state used by USER32 and DirectInput shims.
    uint32_t mouseButtonState = 0;
    int mouseDeltaX = 0;
    int mouseDeltaY = 0;
    
    // Window dragging state
    bool isDragging = false;

    uint32_t draggingWindowHandle = 0;
    // Current press bypassed guest capture (dialog control click); its release must too.
    bool captureBypassPress = false;
    bool menuPressActive = false;
    int dragOffsetX = 0;
    int dragOffsetY = 0;
    
    struct PopupLevel {
        uint32_t handle;
        int x, y;
        std::vector<SDL_Rect> itemRects;
        int hoveredItem;
    };
    std::vector<PopupLevel> popupParents;

    // Popup menu state
    bool hasActivePopup = false;
    bool popupReturnCmd = false;
    uint32_t popupSelectedId = 0;
    uint32_t popupSelectedMenu = 0;
    int popupSelectedPos = -1;
    uint32_t activePopupMenuHandle = 0;
    uint32_t activePopupOwnerWindow = 0;
    int popupX = 0;
    int popupY = 0;
    std::vector<SDL_Rect> popupItemRects; // Clickable regions for popup items
    
    // Mouse hover state
    int mouseX = 0;
    int mouseY = 0;

    // True when user middle-clicked to release mouse from window confinement.
    bool m_mouseReleased = false;
    bool m_centerReturningMouse = false;
    bool m_centerReturnEvent = false;
    uint32_t m_lastCenterReturnTick = 0;
    uint32_t lastCursorActivityTick = 0;
    int hoveredPopupItem = -1; // Index of hovered popup item (-1 = none)
    
    // Desktop icons
    std::vector<DesktopIcon> m_desktopIcons;
    int iconTextH = 14;  // height of icon label text area
    
    // Framebuffer map for thread-safe "latest-only" updates
    std::unordered_map<uint32_t, FramebufferUpdate> m_pendingUpdates;
    FramebufferUpdate m_ipcFastFrame{}; // Main-thread-owned latest source frame.
    std::vector<uint8_t> m_ipcCursorPixels;
    bool m_ipcFastFrameActive = false;
    std::string m_ipcFastFallbackReason;
    // Direct-path frame sequence (independent of perf=1) and first-present tracking.
    uint64_t m_ipcFastFrameSeq = 0, m_ipcPresentedSeq = 0;
    uint64_t m_ipcLastFirstPresentNs = 0, m_ipcLastFirstProducedNs = 0, m_ipcLastFirstFrameId = 0;
    uint32_t m_ipcPresentsOfCurrent = 0;

    // Framebuffer scaling
    float m_zoom = 1.0f;
    float m_gdiScale = 1.0f;
    int m_cropX = 0, m_cropY = 0, m_cropW = 0, m_cropH = 0;
    bool m_cropCentered = false;
    ScaleMode m_scaleMode = ScaleMode::Aspect;  // Default: preserve aspect ratio, window stays large
    bool m_taskbarHidden = true;
    int m_minWindowWidth = 0;  // Set during Desktop construction to initial size
    int m_minWindowHeight = 0;
    int m_guestModeWidth = 0;  // guest display mode smaller than the desktop, 0 = none
    int m_guestModeHeight = 0;
    MouseFilterSettings m_mouseFilter{};
    MouseFilterState m_mouseFilterState{};
    uint64_t m_lastMouseMotionCounter = 0;

    // Cache for GDI bitmaps/icons
    struct TextureCacheEntry {
        SDL_Texture* texture;
        int width, height;
    };
    std::unordered_map<uint32_t, TextureCacheEntry> m_bitmapTextures;
    std::mutex m_queueMutex;
    
    void RenderWindow(SDL_Renderer* renderer, VirtualWindow& win, int x, int y);
    bool RenderCursor(SDL_Renderer* renderer, int originX = 0, int originY = 0);
    
    // Taskbar interaction state
    uint32_t pressedTaskHandle = 0;
    std::vector<std::pair<SDL_Rect, uint32_t>> taskButtons; // Hitboxes for taskbar buttons
};
} // namespace User32
