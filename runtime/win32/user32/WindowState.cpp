// Description: Window state queries, updates, geometry, and coordinate transforms
#include "user32_internal.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <sstream>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <set>
#include <chrono>
#include <cstring>

// ============================================================

// Parent and owner, as Windows keeps them: every window has a parent (the
// desktop, 0x10001, for a top-level window); only top-level windows have an
// owner. Destiny stores a top-level window's parent as parentHandle 0.
namespace User32 {
static constexpr uint32_t kDesktopHwnd = 0x10001;

static uint32_t WindowParentOf(const VirtualWindow* win) {
    return win->parentHandle ? win->parentHandle : kDesktopHwnd;
}

uint32_t WindowOwnerOf(const VirtualWindow* win) {
    return win->ownerHandle;
}

// GetParent: the owner of a WS_POPUP window, the parent of a WS_CHILD one,
// otherwise NULL.
static uint32_t GetParentAsWindows(uint32_t hwnd) {
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win) return 0;
    if (win->style & 0x80000000u) return WindowOwnerOf(win);                // WS_POPUP
    if (win->style & 0x40000000u) {                                         // WS_CHILD
        return WindowParentOf(win);
    }
    return 0;
}

// The top-level window a window belongs to (itself when top-level).
static uint32_t RootWindowOf(uint32_t hwnd) {
    Desktop* desktop = s_desktop;
    for (int depth = 0; depth < 256; ++depth) {
        VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
        if (!win || win->parentHandle == 0 || win->parentHandle == kDesktopHwnd) return hwnd;
        hwnd = win->parentHandle;
    }
    return hwnd;
}


int GetWindowPlacement(HWND hWnd, void* lpwndpl) {
    if (!lpwndpl) {
        return 0;
    }

    // WINDOWPLACEMENT structure:
    // offset  0: UINT  length (44 bytes expected by caller)
    // offset  4: UINT  flags (0 = normal, WPF_SETMINPOSITION = 1)
    // offset  8: UINT  showCmd (SW_HIDE=0, SW_SHOWNORMAL=1, SW_MAXIMIZE=3, etc)
    // offset 12: INT   ptMinPosition.x
    // offset 16: INT   ptMinPosition.y
    // offset 20: INT   ptMaxPosition.x
    // offset 24: INT   ptMaxPosition.y
    // offset 28: INT   rcNormalPosition.left
    // offset 32: INT   rcNormalPosition.top
    // offset 36: INT   rcNormalPosition.right
    // offset 40: INT   rcNormalPosition.bottom
    // Total: 44 bytes
    
    uint32_t addr = (uintptr_t)lpwndpl;
    
    // Read the length field to verify it's the right size
    uint32_t length = guest::rd32(addr);
    if (length != 44) {
        // Caller expects length to be set to 44 bytes
        guest::wr32(addr, 44);
    }
    
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
    if (!win) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }

    // flags = WPF_RESTORETOMAXIMIZED (2) when a maximized window was minimized
    guest::wr32(addr + 4, win->restoreToMaximized ? 2u : 0u);

    // showCmd: SW_SHOWMINIMIZED (2), SW_SHOWMAXIMIZED (3), or SW_SHOWNORMAL (1)
    uint32_t showCmd = win->isMinimized ? 2u : (win->isMaximized ? 3u : 1u);
    guest::wr32(addr + 8, showCmd);

    // ptMinPosition: (-32000, -32000) once minimized on NT, else (-1, -1)
    int32_t minPos = win->hasBeenMinimized ? -32000 : -1;
    guest::wr32(addr + 12, (uint32_t)minPos);
    guest::wr32(addr + 16, (uint32_t)minPos);

    // ptMaxPosition: (-1, -1)
    guest::wr32(addr + 20, (uint32_t)-1);
    guest::wr32(addr + 24, (uint32_t)-1);

    const SDL_Rect& normRect = ((win->isMinimized || win->isMaximized) && (win->restoreRect.w > 0 || win->restoreRect.h > 0))
                                   ? win->restoreRect
                                   : win->rect;
    guest::wr32(addr + 28, normRect.x);
    guest::wr32(addr + 32, normRect.y);
    guest::wr32(addr + 36, normRect.x + normRect.w);
    guest::wr32(addr + 40, normRect.y + normRect.h);

    LOG_INFO << "[User32] GetWindowPlacement HWND=" << (uintptr_t)hWnd
             << " showCmd=" << showCmd
             << " pos=(" << normRect.x << "," << normRect.y
             << ") size=" << normRect.w << "x" << normRect.h << std::endl;
    return 1;
}

int SetWindowPlacement(HWND hWnd, const void* lpwndpl) {
    if (!lpwndpl) {
        return 0;
    }

    uint32_t addr = (uintptr_t)lpwndpl;
    
    // Read the showCmd from the structure
    uint32_t showCmd = guest::rd32(addr + 8);
    
    // Read the normal position rectangle
    int32_t left = (int32_t)guest::rd32(addr + 28);
    int32_t top = (int32_t)guest::rd32(addr + 32);
    int32_t right = (int32_t)guest::rd32(addr + 36);
    int32_t bottom = (int32_t)guest::rd32(addr + 40);
    
    int width = right - left;
    int height = bottom - top;
    
    LOG_INFO << "[User32] SetWindowPlacement HWND=" << (uintptr_t)hWnd 
              << " pos=(" << left << "," << top << ")"
              << " size=" << width << "x" << height
              << " showCmd=" << showCmd << std::endl;
    
    // Apply the placement to the virtual window if it exists
    if (s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd);
        if (win) {
            // Update the window's position and size
            win->rect.x = left;
            win->rect.y = top;
            win->rect.w = width;
            win->rect.h = height;
            win->needsRepaint = true;
            
            // Handle showCmd
            // SW_HIDE = 0, SW_SHOWNORMAL = 1, SW_MAXIMIZE = 3, SW_MINIMIZE = 6, etc.
            win->guestShown = (showCmd != 0);
            if (showCmd == 3) {  // SW_MAXIMIZE
                win->isMaximized = true;
            } else if (showCmd == 6) {  // SW_MINIMIZE
                // Store restore rect if not already set
                if (win->restoreRect.w == 0) {
                    win->restoreRect = win->rect;
                }
            } else {
                win->isMaximized = false;
            }
        }
    }
    
    return 1;  // TRUE: success
}

int GetWindowTextA(void* hWnd, char* lpString, int nMaxCount) {
    if (!lpString || !s_desktop || nMaxCount <= 0) return 0;
    
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    
    std::string title = win->title;
    size_t len = title.length();
    if (len >= (size_t)nMaxCount) len = nMaxCount - 1;
    
    uint8_t* ptr = guest::ptr((uintptr_t)lpString);
    if (ptr) {
        memcpy(ptr, title.c_str(), len);
        ptr[len] = 0;
        return (int)len;
    }
    return 0;
}

int GetWindowTextW(void* hWnd, wchar_t* lpString, int nMaxCount) {
    if (!lpString || !s_desktop || nMaxCount <= 0) return 0;
    
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    
    return WriteGuestUtf16((uint32_t)(uintptr_t)lpString, win->title, (size_t)nMaxCount);
}

int GetWindowTextLengthA(void* hWnd) {
    if (!s_desktop) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    LOG_INFO << "[User32] GetWindowTextLengthA hWnd=0x" << std::hex << handle << std::dec << " len=" << win->title.length() << std::endl;
    return (int)win->title.length();
}

int GetWindowTextLengthW(void* hWnd) {
    if (!s_desktop) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    LOG_INFO << "[User32] GetWindowTextLengthW hWnd=0x" << std::hex << handle << std::dec << " len=" << win->title.length() << std::endl;
    return (int)win->title.length();
}

int GetClientRect(void* hWnd, void* lpRect) {
    if (!lpRect || !s_desktop) return 0;
    
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    struct RECT32 { int32_t left, top, right, bottom; };
    if (handle == 0x10001 || handle == 0xFFF1) { // GetDesktopWindow() (0xFFF1: Win16 16-bit form): the whole screen
        RECT32* r = (RECT32*)guest::ptr((uintptr_t)lpRect);
        if (!r) return 0;
        *r = {0, 0, User32::display_mode().width, User32::display_mode().height};
        return 1;
    }
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;

    uint8_t* ptr = guest::ptr((uintptr_t)lpRect);
    if (!ptr) return 0;

    RECT32* r = (RECT32*)ptr;
    if (win->style & 0x20000000u /* WS_MINIMIZE */) {
        *r = {0, 0, 0, 0};
        return 1;
    }

    // For the DDraw fullscreen hwnd, always return the DDraw surface dimensions
    // regardless of what win->rect.w/h holds (it may lag until the SDL window resize).
    if (win->fullscreen && !win->hostFullscreenOverride && handle == DDraw::CooperativeWindow() && DDraw::s_ddrawWidth > 0 && DDraw::s_ddrawHeight > 0) {
        r->left = 0; r->top = 0;
        r->right = (int32_t)DDraw::s_ddrawWidth;
        r->bottom = (int32_t)DDraw::s_ddrawHeight;
        LOG_INFO << "[User32] GetClientRect HWND=" << handle << " (DDraw fullscreen) -> "
                 << DDraw::s_ddrawWidth << "x" << DDraw::s_ddrawHeight << std::endl;
        return 1;
    }

    int clientW = 0;
    int clientH = 0;
    s_desktop->GetGuestClientSize(*win, clientW, clientH);

    // Glide2x (rustyglide) queries GetClientRect inside grSstWinOpen before some
    // video drivers (e.g. Midnight Racing's VOODOO.VD) resize their placeholder
    // window from 40x40 to 640x480. Report 640x480 so the swapchain isn't locked
    // to 40x40.
    if (win->parentHandle == 0 && clientW < 100 && clientH < 100) {
        const uint32_t caller = guest::return_address();
        for (uint32_t imageIndex = 0; imageIndex < rn_image_count; ++imageIndex) {
            const auto& mod = rn_images[imageIndex];
            if (mod.size != 0 && caller >= mod.base && caller < mod.base + mod.size) {
                std::string name = mod.name;
                for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (name == "glide2x.dll" || name == "glide3x.dll" || name == "glide.dll") {
                    clientW = 640;
                    clientH = 480;
                }
                break;
            }
        }
    }

    r->left = 0;
    r->top = 0;
    r->right = clientW;
    r->bottom = clientH;
    
    LOG_INFO << "[User32] GetClientRect HWND=" << handle
             << " class='" << win->className << "'"
             << " rect=(" << win->rect.x << "," << win->rect.y
             << "," << win->rect.w << "x" << win->rect.h << ")"
             << " style=0x" << std::hex << win->style << std::dec
             << " menu=" << (win->hasMenu ? 1 : 0)
             << " parent=" << win->parentHandle
             << " -> " << clientW << "x" << clientH << std::endl;
    return 1;
}

int GetClientRectW(void* hWnd, void* lpRect) {
    return GetClientRect(hWnd, lpRect);
}

static void DispatchPendingNcPaint(uint32_t hwnd) {
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || !win->ncNeedsPaint || !CanDeliverActivationNow(hwnd)) return;
    win->ncNeedsPaint = false;
    SendMessageA((void*)(uintptr_t)hwnd, 0x0085 /* WM_NCPAINT */, 1, 0);
}

void ErasePendingWindow(uint32_t hwnd) {
    if (!CanDeliverActivationNow(hwnd)) {
        // A nested SendMessage must not defer/replay the enclosing paint API.
        // Ask the owner to process its pending erase/frame work, without sending
        // an HDC across threads or clearing the pending state on the sender.
        if (OtherThreadOwner(hwnd))
            CrossThreadNotifyMessage(hwnd, 0x0088 /* WM_SYNCPAINT */, 0, 0, false);
        return;
    }
    DispatchPendingNcPaint(hwnd);
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || !win->needsRepaint || !win->erasePending) return;
    // Clear before entering the callback: it can call BeginPaint or RedrawWindow.
    win->erasePending = false;
    void* dc = GetDC((HWND)(uintptr_t)hwnd);
    SendMessageA((void*)(uintptr_t)hwnd, 0x0014 /* WM_ERASEBKGND */,
                              (uint32_t)(uintptr_t)dc, 0);
    if (dc) ReleaseDC((HWND)(uintptr_t)hwnd, dc);
}

// A window's update region. While part of the client area is invalid it is a
// list of disjoint client-coordinate rectangles (updateRects, bounded by
// dirtyRect); fullInvalidation stands for the whole client area. As in
// Windows, invalidating adds only what its ancestors' client areas leave
// visible, validating a part removes just that part, and moving a window
// crops its region (and its descendants') to what is still visible.
static bool UpdRectEmpty(const SDL_Rect& r) { return r.w <= 0 || r.h <= 0; }

static SDL_Rect UpdRectIntersect(const SDL_Rect& a, const SDL_Rect& b) {
    const int x1 = std::max(a.x, b.x), y1 = std::max(a.y, b.y);
    const int x2 = std::min(a.x + a.w, b.x + b.w), y2 = std::min(a.y + a.h, b.y + b.h);
    return SDL_Rect{x1, y1, std::max(0, x2 - x1), std::max(0, y2 - y1)};
}

// rects minus cut, keeping the pieces disjoint.
static void UpdRectsSubtract(std::vector<SDL_Rect>& rects, const SDL_Rect& cut) {
    std::vector<SDL_Rect> out;
    for (const SDL_Rect& r : rects) {
        const SDL_Rect in = UpdRectIntersect(r, cut);
        if (UpdRectEmpty(in)) { out.push_back(r); continue; }
        // Bands above and below the cut, then the parts beside it.
        if (in.y > r.y) out.push_back({r.x, r.y, r.w, in.y - r.y});
        if (in.y + in.h < r.y + r.h) out.push_back({r.x, in.y + in.h, r.w, r.y + r.h - (in.y + in.h)});
        if (in.x > r.x) out.push_back({r.x, in.y, in.x - r.x, in.h});
        if (in.x + in.w < r.x + r.w) out.push_back({in.x + in.w, in.y, r.x + r.w - (in.x + in.w), in.h});
    }
    rects.swap(out);
}

static void UpdRectsAdd(std::vector<SDL_Rect>& rects, const SDL_Rect& r) {
    if (UpdRectEmpty(r)) return;
    std::vector<SDL_Rect> pieces{r};
    for (const SDL_Rect& existing : rects) UpdRectsSubtract(pieces, existing);
    rects.insert(rects.end(), pieces.begin(), pieces.end());
}

// The window's client area, in its own client coordinates, clipped by the
// client areas of its parents.
SDL_Rect VisibleClientRect(uint32_t hwnd) {
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win) return SDL_Rect{0, 0, 0, 0};
    int cw = 0, ch = 0;
    desktop->GetGuestClientSize(*win, cw, ch);
    SDL_Rect vis{0, 0, std::max(0, cw), std::max(0, ch)};
    int ox = 0, oy = 0;
    if (!ClientOriginOnScreen(hwnd, ox, oy)) return vis;
    const VirtualWindow* cur = win;
    for (int depth = 0; cur && (cur->style & 0x40000000u /* WS_CHILD */) && cur->parentHandle && depth < 256; ++depth) {
        const uint32_t parent = cur->parentHandle;
        const VirtualWindow* p = desktop->GetWindow(parent);
        if (!p) break;
        int pw = 0, ph = 0, px = 0, py = 0;
        desktop->GetGuestClientSize(*p, pw, ph);
        if (!ClientOriginOnScreen(parent, px, py)) break;
        vis = UpdRectIntersect(vis, SDL_Rect{px - ox, py - oy, std::max(0, pw), std::max(0, ph)});
        cur = p;
    }
    return vis;
}

static void SyncUpdateBounds(VirtualWindow* win) {
    if (win->updateRects.empty()) {
        win->dirtyRect = {0, 0, 0, 0};
        win->dirtyRectValid = false;
        return;
    }
    int x1 = INT32_MAX, y1 = INT32_MAX, x2 = INT32_MIN, y2 = INT32_MIN;
    for (const SDL_Rect& r : win->updateRects) {
        x1 = std::min(x1, r.x); y1 = std::min(y1, r.y);
        x2 = std::max(x2, r.x + r.w); y2 = std::max(y2, r.y + r.h);
    }
    win->dirtyRect = {x1, y1, x2 - x1, y2 - y1};
    win->dirtyRectValid = true;
}

static void DropQueuedPaint(uint32_t hwnd);

// Nothing left to paint: the window is valid again.
static void FinishValidUpdate(uint32_t hwnd, VirtualWindow* win) {
    win->updateRects.clear();
    win->dirtyRect = {0, 0, 0, 0};
    win->dirtyRectValid = false;
    win->fullInvalidation = false;
    win->needsRepaint = false;
    win->erasePending = false;
    s_desktop->ValidateWindow(hwnd);
    DropQueuedPaint(hwnd);
}

// Removes rects (client coordinates) from the update region.
static void ValidateUpdateRects(uint32_t hwnd, const std::vector<SDL_Rect>& rects) {
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    if (!win || !win->needsRepaint) return;
    if (win->fullInvalidation || !win->dirtyRectValid) {
        win->updateRects = {VisibleClientRect(hwnd)};
        win->fullInvalidation = false;
    }
    for (const SDL_Rect& r : rects) UpdRectsSubtract(win->updateRects, r);
    SyncUpdateBounds(win);
    if (win->updateRects.empty()) FinishValidUpdate(hwnd, win);
}

// After hwnd moved: its partial update region, and its descendants', keep only
// what is still visible.
void CropUpdateRegionsAfterMove(uint32_t hwnd, int depth) {
    Desktop* desktop = s_desktop;
    VirtualWindow* win = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!win || depth > 64) return;
    if (win->needsRepaint && win->dirtyRectValid && !win->fullInvalidation && !win->updateRects.empty()) {
        const SDL_Rect vis = VisibleClientRect(hwnd);
        std::vector<SDL_Rect> kept;
        for (const SDL_Rect& r : win->updateRects) {
            const SDL_Rect in = UpdRectIntersect(r, vis);
            if (!UpdRectEmpty(in)) kept.push_back(in);
        }
        win->updateRects.swap(kept);
        SyncUpdateBounds(win);
        if (win->updateRects.empty()) FinishValidUpdate(hwnd, win);
    }
    win = desktop->GetWindow(hwnd);
    if (!win) return;
    const std::vector<uint32_t> children = win->children;
    for (uint32_t child : children) CropUpdateRegionsAfterMove(child, depth + 1);
}

int GetUpdateRect(void* hWnd, void* lpRect, int bErase) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    // LOG_INFO << "[User32] GetUpdateRect HWND=" << handle << " bErase=" << bErase << std::endl;

    if (!s_desktop) return 0;
    if (bErase) ErasePendingWindow(handle);

    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;

    if (win->needsRepaint || s_desktop->DoesWindowNeedRepaint(handle)) {
        if (lpRect) {
            if (win->dirtyRectValid && win->dirtyRect.w > 0 && win->dirtyRect.h > 0 && !win->fullInvalidation) {
                RECT r{};
                r.left = win->dirtyRect.x;
                r.top = win->dirtyRect.y;
                r.right = win->dirtyRect.x + win->dirtyRect.w;
                r.bottom = win->dirtyRect.y + win->dirtyRect.h;
                uint8_t* ptr = guest::ptr((uintptr_t)lpRect);
                if (ptr) memcpy(ptr, &r, sizeof(r));
            } else {
                GetClientRect(hWnd, lpRect);
            }
        }
        return 1;
    }

    if (lpRect) {
        RECT empty{};
        uint8_t* ptr = guest::ptr((uintptr_t)lpRect);
        if (ptr) memcpy(ptr, &empty, sizeof(empty));
    }
    return 0;
}

int GetUpdateRgn(void* hWnd, void* hRgn, int bErase) {
    if (!hRgn || !s_desktop) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (bErase) ErasePendingWindow(handle);
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;

    if (!(win->needsRepaint || s_desktop->DoesWindowNeedRepaint(handle))) {
        Gdi32::SetRectRgn(hRgn, 0, 0, 0, 0);
        return 1; // NULLREGION
    }

    if (win->dirtyRectValid && win->dirtyRect.w > 0 && win->dirtyRect.h > 0 && !win->fullInvalidation) {
        const std::vector<SDL_Rect> rects = win->updateRects.empty()
            ? std::vector<SDL_Rect>{win->dirtyRect} : win->updateRects;
        Gdi32::SetRectRgn(hRgn, rects[0].x, rects[0].y, rects[0].x + rects[0].w, rects[0].y + rects[0].h);
        for (size_t i = 1; i < rects.size(); ++i) {
            void* piece = Gdi32::CreateRectRgn(rects[i].x, rects[i].y, rects[i].x + rects[i].w, rects[i].y + rects[i].h);
            if (!piece) continue;
            Gdi32::CombineRgn(hRgn, hRgn, piece, 2 /* RGN_OR */);
            Gdi32::DeleteObject(piece);
        }
        return rects.size() > 1 ? 3 /* COMPLEXREGION */ : 2 /* SIMPLEREGION */;
    }

    const SDL_Rect vis = VisibleClientRect(handle);
    if (UpdRectEmpty(vis)) {
        Gdi32::SetRectRgn(hRgn, 0, 0, 0, 0);
        return 1; // NULLREGION
    }
    Gdi32::SetRectRgn(hRgn, vis.x, vis.y, vis.x + vis.w, vis.y + vis.h);
    return 2; // SIMPLEREGION
}

// Validating a window clears its update region, so Windows never delivers a
// WM_PAINT for it afterwards. InvalidateRect posts WM_PAINT into our queue, so
// drop those too: Civ2 ToT's buttons call InvalidateRect(self) at the top of
// WM_PAINT, and the leftover post repainted every button forever.
static void DropQueuedPaint(uint32_t hwnd) {
    std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
    auto& q = s_msgQueue;
    q.erase(std::remove_if(q.begin(), q.end(), [hwnd](const auto& m) {
        return m.hwnd == hwnd && m.message == 0x000F;
    }), q.end());
}

static void MarkWindowInvalidRectImpl(VirtualWindow* win, uint32_t targetHwnd, const RECT* optRect, int bErase, bool includeChildren) {
    if (!win) return;
    if (!win->needsRepaint) {
        // EndPaint/paint dispatch may have validated the window without
        // clearing the stored bounds. A new update starts a fresh region.
        win->dirtyRectValid = false;
        win->fullInvalidation = false;
        win->updateRects.clear();
    }

    if (optRect) {
        // Only the part its ancestors leave visible becomes invalid.
        const SDL_Rect want{optRect->left, optRect->top, optRect->right - optRect->left, optRect->bottom - optRect->top};
        const SDL_Rect r = UpdRectIntersect(want, VisibleClientRect(targetHwnd));
        win = s_desktop ? s_desktop->GetWindow(targetHwnd) : win;
        if (!win || UpdRectEmpty(r)) return;
        if (!win->fullInvalidation) {
            if (!win->dirtyRectValid) win->updateRects.clear();
            UpdRectsAdd(win->updateRects, r);
            SyncUpdateBounds(win);
        }
    } else {
        // NULL rect = invalidate entire client area.
        win->dirtyRect = {0, 0, 0, 0};
        win->dirtyRectValid = false;
        win->fullInvalidation = true;
        win->updateRects.clear();
    }

    win->needsRepaint = true;
    if (bErase) win->erasePending = true;

    LOG_INFO << "[User32] InvalidateRect direct mark hwnd=" << targetHwnd
             << " class='" << win->className << "'" << std::endl;

    // Real Win32 exposes WM_PAINT as a queued paint request. Our synthetic
    // idle-only delivery starves under constant mouse/focus traffic, which
    // Winamp produces while it is building the skin in an offscreen DC.
    bool hasPendingPaint = false;
    {
        std::lock_guard<std::recursive_mutex> lock(s_msgQueueMutex);
        for (const auto& msg : s_msgQueue) {
            if (msg.hwnd == targetHwnd && msg.message == 0x000F) {
                hasPendingPaint = true;
                break;
            }
        }
    }
    if (!hasPendingPaint) {
        PushMessage(targetHwnd, 0x000F, 0, 0);
        LOG_INFO << "[User32] InvalidateRect posted WM_PAINT hwnd=" << targetHwnd << std::endl;
    }

    // Without WS_CLIPCHILDREN, a parent's paint covers its children's
    // retained gdiAccum layers (Desktop::BlitToGdiAccum::coverChildren), so
    // any visible child intersecting the parent's update bounds must also be
    // invalidated to repaint on top of the parent.
    if (includeChildren && !(win->style & 0x02000000u /* WS_CLIPCHILDREN */) &&
        s_desktop && !win->children.empty()) {
        const SDL_Rect parentInv = (!win->fullInvalidation && win->dirtyRectValid)
            ? win->dirtyRect
            : VisibleClientRect(targetHwnd);
        if (!UpdRectEmpty(parentInv)) {
            int px = 0, py = 0;
            const bool haveParentOrigin = ClientOriginOnScreen(targetHwnd, px, py);
            const std::vector<uint32_t> children = win->children;
            for (uint32_t childHandle : children) {
                VirtualWindow* child = s_desktop->GetWindow(childHandle);
                if (!child || !child->visible) continue;
                const SDL_Rect hit = UpdRectIntersect(parentInv, child->rect);
                if (UpdRectEmpty(hit)) continue;
                int cx = 0, cy = 0;
                RECT childRc{};
                if (haveParentOrigin && ClientOriginOnScreen(childHandle, cx, cy)) {
                    childRc = {hit.x + px - cx, hit.y + py - cy,
                               hit.x + hit.w + px - cx, hit.y + hit.h + py - cy};
                } else {
                    childRc = {hit.x - child->rect.x, hit.y - child->rect.y,
                               hit.x + hit.w - child->rect.x, hit.y + hit.h - child->rect.y};
                }
                MarkWindowInvalidRectImpl(child, childHandle, &childRc, bErase, true);
            }
        }
    }
}

void MarkWindowInvalidRect(VirtualWindow* win, uint32_t targetHwnd, const RECT* optRect, int bErase) {
    MarkWindowInvalidRectImpl(win, targetHwnd, optRect, bErase, true);
}

int InvalidateRect(void* hWnd, const void* lpRect, int bErase) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    LOG_INFO << "[User32] InvalidateRect hwnd=" << hwnd
             << " rect=0x" << std::hex << (uintptr_t)lpRect << std::dec
             << " erase=" << bErase << std::endl;

    if (!s_desktop) return 1;

    RECT r{};
    const RECT* optRect = nullptr;
    if (lpRect) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpRect);
        if (ptr) {
            memcpy(&r, ptr, sizeof(RECT));
            optRect = &r;
        }
    }

    if (hwnd == 0) {
        // Win32 treats InvalidateRect(NULL, ...) as invalidating all windows,
        // not as a no-op. Winamp uses this after composing into an offscreen DC.
        return RedrawWindow(nullptr, nullptr, nullptr,
            0x0285u /* RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_ERASENOW */ | 0x0400u /* RDW_FRAME */);
    }

    if (s_desktop && hwnd) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (win) {
            MarkWindowInvalidRect(win, hwnd, optRect, bErase);
            return 1;
        }

        s_desktop->InvalidateWindow(hwnd);
    }
    return 1; // Success
}

int InvalidateRgn(void* hWnd, void* hRgn, int bErase) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (!hwnd || !s_desktop) return 0;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return 0;
    if (!hRgn) {
        MarkWindowInvalidRect(win, hwnd, nullptr, bErase);
        return 1;
    }
    std::vector<int32_t> ltrb;
    if (!Gdi32::GetGdiRegionRects(hRgn, ltrb)) return 0;
    for (size_t i = 0; i + 3 < ltrb.size(); i += 4) {
        RECT rc{ltrb[i], ltrb[i + 1], ltrb[i + 2], ltrb[i + 3]};
        if (rc.right <= rc.left || rc.bottom <= rc.top) continue;
        win = s_desktop->GetWindow(hwnd);
        if (!win) return 1;
        MarkWindowInvalidRect(win, hwnd, &rc, bErase);
    }
    return 1;
}

int ValidateRect(void* hWnd, const void* lpRect) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop || !hwnd) return 1;

    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return 1;

    if (lpRect) {
        if (const uint8_t* ptr = guest::ptr((uintptr_t)lpRect)) {
            RECT r{};
            memcpy(&r, ptr, sizeof(r));
            ValidateUpdateRects(hwnd, {SDL_Rect{r.left, r.top, r.right - r.left, r.bottom - r.top}});
            return 1;
        }
    }
    win->needsRepaint = false;
    win->dirtyRect = {0, 0, 0, 0};
    win->dirtyRectValid = false;
    win->fullInvalidation = false;
    win->updateRects.clear();
    win->erasePending = false;
    DropQueuedPaint(hwnd);
    return 1;
}

int RedrawWindow(void* hWnd, const void* lprcUpdate, void* hrgnUpdate, uint32_t flags) {
    LOG_INFO << "[User32] RedrawWindow flags=" << std::hex << flags << std::dec << std::endl;
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop) return 0;
    if (hwnd == 0 || hwnd == kDesktopHwnd) {
        // The desktop clips its children unless ALLCHILDREN is requested.
        // An empty desktop rectangle never invalidates a top-level window.
        if (!(flags & 0x0080u /* RDW_ALLCHILDREN */)) return 1;
        if (lprcUpdate) {
            const uint8_t* ptr = guest::ptr((uintptr_t)lprcUpdate);
            if (!ptr) return 0;
            RECT rect{};
            memcpy(&rect, ptr, sizeof(rect));
            if (rect.left == rect.right || rect.top == rect.bottom) return 1;
        }
        for (uint32_t top : s_desktop->GetTopLevelWindows())
            RedrawWindow((void*)(uintptr_t)top, nullptr, hrgnUpdate, flags);
        return 1;
    }
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return 0;
    // RedrawWindow orders RECT endpoints; InvalidateRect keeps its own rules.
    RECT ordered{};
    if (lprcUpdate && !hrgnUpdate) {
        const uint8_t* ptr = guest::ptr((uintptr_t)lprcUpdate);
        if (!ptr) return 0;
        memcpy(&ordered, ptr, sizeof(ordered));
        if (ordered.left > ordered.right) std::swap(ordered.left, ordered.right);
        if (ordered.top > ordered.bottom) std::swap(ordered.top, ordered.bottom);
    }
    if ((flags & 0x0001u) && lprcUpdate && !hrgnUpdate &&
        (ordered.left == ordered.right || ordered.top == ordered.bottom)) return 1;
    if ((flags & 0x0001u) && hrgnUpdate) {
        int32_t left, top, right, bottom;
        if (Gdi32::GetGdiRegionBox(hrgnUpdate, left, top, right, bottom) == 1) return 1;
    }
    if (flags & 0x0001u /* RDW_INVALIDATE */) {
        const int erase = (flags & 0x0004u /* RDW_ERASE */) ? 1 : 0;
        if (hrgnUpdate) {
            InvalidateRgn(hWnd, hrgnUpdate, erase);
        } else {
            MarkWindowInvalidRectImpl(win, hwnd, lprcUpdate ? &ordered : nullptr, erase, !(flags & 0x0040u /* RDW_NOCHILDREN */));
        }
    }
    if ((flags & 0x0401u /* RDW_FRAME | RDW_INVALIDATE */) == 0x0401u) {
        win->ncNeedsPaint = true;
        win->needsRepaint = true;
    }
    if (flags & 0x0008u /* RDW_VALIDATE */) {
        if (s_desktop && !lprcUpdate && !hrgnUpdate) {
            uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
            s_desktop->ValidateWindow(hwnd);
            if (VirtualWindow* win = s_desktop->GetWindow(hwnd)) {
                win->fullInvalidation = false;
                win->dirtyRectValid = false;
                win->dirtyRect = {0, 0, 0, 0};
                win->updateRects.clear();
                win->erasePending = false;
            }
            DropQueuedPaint(hwnd);
        } else if (s_desktop) {
            // Validating a rectangle or region removes just that part.
            std::vector<SDL_Rect> parts;
            if (hrgnUpdate) {
                std::vector<int32_t> ltrb;
                Gdi32::GetGdiRegionRects(hrgnUpdate, ltrb);
                for (size_t i = 0; i + 3 < ltrb.size(); i += 4)
                    parts.push_back({ltrb[i], ltrb[i + 1], ltrb[i + 2] - ltrb[i], ltrb[i + 3] - ltrb[i + 1]});
            } else {
                parts.push_back({ordered.left, ordered.top, ordered.right - ordered.left, ordered.bottom - ordered.top});
            }
            ValidateUpdateRects(hwnd, parts);
        }
    }
    win = s_desktop->GetWindow(hwnd);
    if (!win) return 1;
    if (flags & 0x0020u /* RDW_NOERASE */) win->erasePending = false;
    if (flags & 0x0800u /* RDW_NOFRAME */) win->ncNeedsPaint = false;
    // Invalidate descendants before invoking any paint procedure: the parent
    // may validate a child from its own WM_PAINT. Process the parent first.
    std::vector<uint32_t> children;
    if (!lprcUpdate && !hrgnUpdate && !(flags & 0x0040u /* RDW_NOCHILDREN */) &&
        ((flags & 0x0080u /* RDW_ALLCHILDREN */) || !(win->style & 0x02000000u /* WS_CLIPCHILDREN */))) {
        children = win->children;
        for (uint32_t child : children)
            RedrawWindow((void*)(uintptr_t)child, nullptr, nullptr, flags & ~0x0300u);
    }
    // UPDATENOW takes precedence: WM_PAINT enters BeginPaint, which sends
    // pending frame/erase messages from inside the paint callback.
    if ((flags & 0x0100u /* RDW_UPDATENOW */) && CanDeliverActivationNow(hwnd)) UpdateWindow((HWND)hWnd);
    else if (flags & 0x0100u) ErasePendingWindow(hwnd);
    else if (flags & 0x0200u /* RDW_ERASENOW */) ErasePendingWindow(hwnd);
    if (flags & 0x0300u)
        for (uint32_t child : children)
            RedrawWindow((void*)(uintptr_t)child, nullptr, nullptr, flags & (0x0300u | 0x00C0u));
    return 1; // Success
}

int ScrollWindow(void* hWnd, int XAmount, int YAmount, const void* lpRect, const void* lpClipRect) {
    LOG_INFO << "[User32] ScrollWindow hwnd=0x" << std::hex << (uintptr_t)hWnd << std::dec << " dx=" << XAmount << " dy=" << YAmount << std::endl;
    const void* rect = lpClipRect ? lpClipRect : lpRect;
    if (rect) {
        // ScrollWindow uses the window DC's logical coordinates, including a
        // CS_OWNDC viewport origin. ScrollWindowEx takes client coordinates.
        static uint32_t mappedRect = 0;
        if (!mappedRect) mappedRect = guest::alloc(16);
        if (!mappedRect) return 0;
        void* dc = GetDC((HWND)hWnd);
        if (!dc) return 0;
        for (int offset = 0; offset < 16; offset += 4)
            guest::wr32(mappedRect + offset, guest::rd32((uintptr_t)rect + offset));
        Gdi32::LPtoDP(dc, (void*)(uintptr_t)mappedRect, 2);
        ReleaseDC((HWND)hWnd, dc);
        rect = (void*)(uintptr_t)mappedRect;
    }
    InvalidateRect((HWND)hWnd, rect, 1);
    return 1;
}

int ScrollWindowEx(void* hWnd, int dx, int dy, const void* prcScroll, const void* prcClip, void* hrgnUpdate, void* prcUpdate, uint32_t flags) {
    if (flags & 0x0002 /* SW_INVALIDATE */) {
        InvalidateRect((HWND)hWnd, prcClip ? prcClip : prcScroll, (flags & 0x0004 /* SW_ERASE */) ? 1 : 0);
    }
    return 1;
}

// ScrollDC moves the pixels of lprcScroll (default: the whole client area) by
// (dx,dy); only the part landing inside lprcClip (default: client area) is
// changed. What the move uncovers goes to hrgnUpdate and, as its bounding box,
// to lprcUpdate. Titles that pan a scene scroll the window this way and redraw
// only the exposed strip, so a no-op left the old frame in place.
int ScrollDC(void* hDC, int dx, int dy, const void* lprcScroll, const void* lprcClip, void* hrgnUpdate, void* lprcUpdate) {
    struct R { int32_t l, t, r, b; };
    auto empty = [](const R& a) { return a.r <= a.l || a.b <= a.t; };
    auto intersect = [](const R& a, const R& b) {
        return R{std::max(a.l, b.l), std::max(a.t, b.t), std::min(a.r, b.r), std::min(a.b, b.b)};
    };
    auto readRect = [](const void* p, R& out) {
        if (!p) return false;
        GuestPtr<int32_t> rc((uint32_t)(uintptr_t)p);
        out = R{rc[0], rc[1], rc[2], rc[3]};
        return true;
    };

    const uint32_t dc = (uint32_t)(uintptr_t)hDC;
    auto dcIt = Gdi32::s_deviceContexts.find(dc);
    if (dcIt == Gdi32::s_deviceContexts.end()) return 0;

    R client{0, 0, 0, 0};
    if (dcIt->second.targetWindow && s_desktop) {
        if (VirtualWindow* win = s_desktop->GetWindow(dcIt->second.targetWindow)) {
            int w = 0, h = 0;
            s_desktop->GetGuestClientSize(*win, w, h);
            client = R{0, 0, std::max(0, w), std::max(0, h)};
        }
    }
    R scroll = client, clip = client;
    readRect(lprcScroll, scroll);
    readRect(lprcClip, clip);

    // Destination of the moved pixels, limited to the clip rectangle.
    const R area = intersect(scroll, clip);
    const R dest = intersect(R{scroll.l + dx, scroll.t + dy, scroll.r + dx, scroll.b + dy}, clip);
    if (!empty(dest) && (dx || dy)) {
        Gdi32::BitBlt(hDC, dest.l, dest.t, dest.r - dest.l, dest.b - dest.t,
                 hDC, dest.l - dx, dest.t - dy, 0x00CC0020 /* SRCCOPY */);
    }

    // Uncovered part: area minus dest, as a region and its bounding box.
    R update{0, 0, 0, 0};
    if (!empty(area)) {
        const R moved = intersect(area, dest);
        if (empty(moved)) {
            update = area;
        } else {
            // area \ moved is up to two strips: full-width rows above/below
            // the moved band, and columns beside it within that band.
            bool any = false;
            auto add = [&](const R& s) {
                if (empty(s)) return;
                update = any ? R{std::min(update.l, s.l), std::min(update.t, s.t),
                                 std::max(update.r, s.r), std::max(update.b, s.b)} : s;
                any = true;
            };
            add(R{area.l, area.t, area.r, moved.t});
            add(R{area.l, moved.b, area.r, area.b});
            add(R{area.l, moved.t, moved.l, moved.b});
            add(R{moved.r, moved.t, area.r, moved.b});
        }
    }
    if (hrgnUpdate) {
        Gdi32::SetRectRgn(hrgnUpdate, area.l, area.t, area.r, area.b);
        if (!empty(dest)) {
            if (void* movedRgn = Gdi32::CreateRectRgn(dest.l, dest.t, dest.r, dest.b)) {
                Gdi32::CombineRgn(hrgnUpdate, hrgnUpdate, movedRgn, 4 /* RGN_DIFF */);
                Gdi32::DeleteObject(movedRgn);
            }
        }
    }
    if (lprcUpdate) {
        GuestPtr<int32_t> out((uint32_t)(uintptr_t)lprcUpdate);
        out[0] = update.l; out[1] = update.t; out[2] = update.r; out[3] = update.b;
    }
    LOG_DEBUG << "[User32] ScrollDC hdc=0x" << std::hex << dc << std::dec << " d=(" << dx << "," << dy
              << ") scroll=(" << scroll.l << "," << scroll.t << "," << scroll.r << "," << scroll.b
              << ") update=(" << update.l << "," << update.t << "," << update.r << "," << update.b << ")" << std::endl;
    return 1;
}

void* WindowFromPoint(int x, int y) {
    if (!s_desktop) return nullptr;

    uint32_t found = 0;
    auto top = s_desktop->GetTopLevelWindows();
    for (uint32_t h : top) {
        VirtualWindow* win = s_desktop->GetWindow(h);
        if (!win || !win->visible) continue;
        SDL_Rect r = win->rect;
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            found = h;

            // Check children for a more specific hit
            // Recursively search children
            std::function<uint32_t(uint32_t, int, int)> searchChildren = [&](uint32_t parentHwnd, int parentAbsX, int parentAbsY) -> uint32_t {
                VirtualWindow* parent = s_desktop->GetWindow(parentHwnd);
                if (!parent) return 0;

                const SDL_Point off = GuestClientOffset(*parent);
                int clientX = parentAbsX + off.x;
                int clientY = parentAbsY + off.y;

                uint32_t bestChild = 0;
                for (uint32_t childHandle : parent->children) {
                    VirtualWindow* child = s_desktop->GetWindow(childHandle);
                    if (!child || !child->visible) continue;

                    int childAbsX = clientX + child->rect.x;
                    int childAbsY = clientY + child->rect.y;

                    if (x >= childAbsX && x < childAbsX + child->rect.w &&
                        y >= childAbsY && y < childAbsY + child->rect.h) {
                        bestChild = childHandle;
                        // Search deeper
                        uint32_t deeper = searchChildren(childHandle, childAbsX, childAbsY);
                        if (deeper != 0) bestChild = deeper;
                    }
                }
                return bestChild;
            };

            uint32_t childFound = searchChildren(h, r.x, r.y);
            if (childFound != 0) found = childFound;
        }
    }

    LOG_INFO << "[User32] WindowFromPoint (" << x << "," << y << ") -> 0x" << std::hex << found << std::dec << std::endl;
    return (void*)(uintptr_t)found;
}

void* WindowFromDC(void* hDC) {
    auto it = Gdi32::s_deviceContexts.find((uint32_t)(uintptr_t)hDC);
    return it != Gdi32::s_deviceContexts.end() ? (void*)(uintptr_t)it->second.targetWindow : nullptr;
}

void* GetTopWindow(void* hWnd) {
    if (!s_desktop) return nullptr;

    uint32_t parent = (uint32_t)(uintptr_t)hWnd;

    // If parent is NULL or the desktop window, return the topmost top-level window.
    if (parent == 0 || parent == 0x10001) {
        std::vector<uint32_t> tops = s_desktop->GetTopLevelWindows();
        if (!tops.empty()) {
            return (void*)(uintptr_t)tops.back();
        }
        return nullptr;
    }

    VirtualWindow* parentWin = s_desktop->GetWindow(parent);
    if (!parentWin || parentWin->children.empty()) return nullptr;

    // Children are kept in z-order from back to front, so back() is topmost.
    return (void*)(uintptr_t)parentWin->children.back();
}

void* GetActiveWindow() {
    // When restrictFocusLoss is active, the guest must never see a NULL
    // active window.  If s_activeWindow is 0, return the focused window
    // or a safe fallback so the game doesn't think it's been alt-tabbed.
    if (s_instance && s_instance->m_gameSettings.restrictFocusLoss) {
        uint32_t handle = s_activeWindow;
        if (handle == 0) handle = s_focusedWindow;
        if (handle == 0) handle = 1;
        return (void*)(uintptr_t)handle;
    }
    return (void*)(uintptr_t)GetThreadActiveWindow(GetCurrentThreadId());
}

void* GetForegroundWindow() {
    uint32_t hwnd = s_activeWindow;
    if (hwnd == 0) hwnd = s_focusedWindow;
    // When restrictFocusLoss is active, never return NULL — the guest
    // must always see a valid foreground window.
    if (s_instance && s_instance->m_gameSettings.restrictFocusLoss && hwnd == 0) {
        hwnd = 1;
    }
    LOG_INFO << "[User32] GetForegroundWindow -> 0x" << std::hex << hwnd << std::dec << std::endl;
    return (void*)(uintptr_t)hwnd;
}

void* GetDesktopWindow() {
    return (void*)(uintptr_t)0x10001; // Fake desktop handle
}

void* GetWindow(void* hWnd, uint32_t uCmd) {
    if (!s_desktop) return nullptr;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return nullptr;

    switch (uCmd) {
        case 0: // GW_HWNDFIRST (Highest Z-Order)
        {
            std::vector<uint32_t> siblings;
            if (win->parentHandle) {
                VirtualWindow* parent = s_desktop->GetWindow(win->parentHandle);
                if (parent) siblings = parent->children;
            } else {
                siblings = s_desktop->GetTopLevelWindows();
            }
            if (!siblings.empty()) return (void*)(uintptr_t)siblings.back();
            return nullptr;
        }
        case 1: // GW_HWNDLAST (Lowest Z-Order)
        {
            std::vector<uint32_t> siblings;
            if (win->parentHandle) {
                VirtualWindow* parent = s_desktop->GetWindow(win->parentHandle);
                if (parent) siblings = parent->children;
            } else {
                siblings = s_desktop->GetTopLevelWindows();
            }
            if (!siblings.empty()) return (void*)(uintptr_t)siblings.front();
            return nullptr;
        }
        case 2: // GW_HWNDNEXT (Next below in Z-Order)
        {
            if (IsWindowBeforeZOrderLink(handle)) return nullptr; // in HCBT_CREATEWND
            std::vector<uint32_t> siblings;
            if (win->parentHandle) {
                VirtualWindow* parent = s_desktop->GetWindow(win->parentHandle);
                if (parent) siblings = parent->children;
            } else {
                siblings = s_desktop->GetTopLevelWindows();
            }
            
            for (size_t i = 0; i < siblings.size(); i++) {
                if (siblings[i] == handle) {
                    if (i > 0) return (void*)(uintptr_t)siblings[i - 1]; // Go down
                    return nullptr;
                }
            }
            return nullptr;
        }
        case 3: // GW_HWNDPREV (Prev above in Z-Order)
        {
            if (IsWindowBeforeZOrderLink(handle)) return nullptr; // in HCBT_CREATEWND
            std::vector<uint32_t> siblings;
            if (win->parentHandle) {
                VirtualWindow* parent = s_desktop->GetWindow(win->parentHandle);
                if (parent) siblings = parent->children;
            } else {
                siblings = s_desktop->GetTopLevelWindows();
            }
            
            for (size_t i = 0; i < siblings.size(); i++) {
                if (siblings[i] == handle) {
                    if (i + 1 < siblings.size()) return (void*)(uintptr_t)siblings[i + 1]; // Go up
                    return nullptr;
                }
            }
            return nullptr;
        }
        case 4: // GW_OWNER: top-level windows only
            return (void*)(uintptr_t)WindowOwnerOf(win);
            
        case 5: // GW_CHILD (Topmost child)
            if (!win->children.empty()) return (void*)(uintptr_t)win->children.back();
            return nullptr;
            
        default:
            LOG_INFO << "[User32] GetWindow: cmd=" << uCmd << " not implemented" << std::endl;
            return nullptr;
    }
}

// Activation the program itself starts (ShowWindow, SetWindowPos,
// SetActiveWindow) is delivered before the call returns, as Windows does. The
// host's own activations (SDL input, ddraw, message boxes) may run outside the
// guest thread, and a window of another thread can't run here: those post.
bool CanDeliverActivationNow(uint32_t hwnd) {
    if (kWin16Vm || !s_desktop ||
        guest::on_other_thread()) return false;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    return win && (win->ownerThreadId == 0 || win->ownerThreadId == GetCurrentThreadId());
}

uint32_t WindowThreadOf(uint32_t hwnd) {
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(hwnd) : nullptr;
    return win ? win->ownerThreadId : 0;
}

// The window last told it has focus (WM_SETFOCUS posted). CreateWindow seeds
// s_focusedWindow silently, so a guest SetFocus on that window looked like a
// no-op and Unreal's viewport never got WM_SETFOCUS: it ignored every click
// until an alt-tab happened to deliver one.
static uint32_t s_focusNotifiedWindow = 0;


// An activated window takes the focus unless it already holds it or one of its
// children does (DefWindowProc's WM_ACTIVATE).
void FocusActivatedWindow(uint32_t hwnd) {
    Desktop* desktop = s_desktop;
    if (!desktop || !desktop->IsWindowOpen(hwnd)) return;
    uint32_t focusRoot = GetThreadFocusWindow(GetCurrentThreadId());
    for (int depth = 0; focusRoot && depth < 64; ++depth) {
        VirtualWindow* fw = desktop->GetWindow(focusRoot);
        if (!fw || !(fw->style & 0x40000000u /* WS_CHILD */) || !fw->parentHandle) break;
        focusRoot = fw->parentHandle;
    }
    // Focus CreateWindow seeded without telling the window doesn't count.
    const bool silentSeed = s_focusedWindow == hwnd && s_focusNotifiedWindow != hwnd;
    VirtualWindow* nw = desktop->GetWindow(hwnd);
    if ((focusRoot != hwnd || silentSeed) && nw && !nw->isMinimized) SetFocusAsGuest((void*)(uintptr_t)hwnd);
}

// Windows' activation of a top-level window: HCBT_ACTIVATE (a hook can refuse
// it), EVENT_SYSTEM_FOREGROUND, the old window's WM_NCACTIVATE(FALSE) and
// WM_ACTIVATE(WA_INACTIVE), WM_ACTIVATEAPP when the active thread changes, the
// new window's WM_NCACTIVATE(TRUE) and WM_ACTIVATE(WA_ACTIVE), then focus moves
// into the window unless it is already there.
bool ActivateWindowNow(uint32_t hwnd) {
    Desktop* desktop = s_desktop;
    const uint32_t targetTid = GetCurrentThreadId() ? GetCurrentThreadId() : WindowThreadOf(hwnd);
    const uint32_t oldActive = GetThreadActiveWindow(targetTid);
    if (!desktop || !hwnd || oldActive == hwnd) return false;

    static uint32_t s_cbtActivate = 0; // CBTACTIVATESTRUCT { BOOL fMouse; HWND hWndActive; }
    if (!s_cbtActivate) s_cbtActivate = guest::alloc(8);
    if (s_cbtActivate) {
        guest::wr32(s_cbtActivate, 0);
        guest::wr32(s_cbtActivate + 4, oldActive);
        if (!FireCBTHook(5 /* HCBT_ACTIVATE */, hwnd, s_cbtActivate)) return false;
    }

    const bool oldOpen = oldActive && desktop->IsWindowOpen(oldActive);
    const uint32_t oldThread = oldOpen ? WindowThreadOf(oldActive) : 0;
    const uint32_t newThread = WindowThreadOf(hwnd);
    const bool oldNow = oldOpen && CanDeliverActivationNow(oldActive);
    // The old window is told first, before the new one becomes the foreground.
    if (oldOpen) {
        if (oldNow) {
            SendGuestNcActivate(oldActive, false);
            SendMessageToWndProc(oldActive, 0x0006 /* WM_ACTIVATE */, 0 /* WA_INACTIVE */, hwnd);
        } else {
            PushMessage(oldActive, 0x0086, 0, 0);
            PushMessage(oldActive, 0x0006, 0, hwnd);
        }
    }

    SetThreadActiveWindow(targetTid, hwnd);
    s_activeWindow = hwnd;
    s_activationMessagesSent = true; // no extra EnsureActivationMessages round
    DDraw::NotifyActivationChanged(hwnd);
    NotifyWinEvent(0x0003 /* EVENT_SYSTEM_FOREGROUND */, (HWND)(uintptr_t)hwnd, 0, 0);
    if (!oldOpen || oldThread != newThread) {
        if (oldOpen) {
            if (oldNow) SendMessageToWndProc(oldActive, 0x001C /* WM_ACTIVATEAPP */, 0, newThread);
            else PushMessage(oldActive, 0x001C, 0, newThread);
        }
        SendMessageToWndProc(hwnd, 0x001C /* WM_ACTIVATEAPP */, 1, oldThread);
    }
    if (!desktop->IsWindowOpen(hwnd)) return true;
    SendGuestNcActivate(hwnd, true);
    SendMessageToWndProc(hwnd, 0x0006 /* WM_ACTIVATE */, 1 /* WA_ACTIVE */, oldOpen ? oldActive : 0);

    // DefWindowProc(WM_ACTIVATE) normally moved the focus already.
    if (GetThreadActiveWindow(targetTid) == hwnd) FocusActivatedWindow(hwnd);
    return true;
}

int SetActiveWindowFromGuest(void* hWnd) {
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    const uint32_t oldActive = (uint32_t)(uintptr_t)GetActiveWindow();
    if (hwnd && s_desktop && s_desktop->GetWindow(hwnd) && CanDeliverActivationNow(hwnd)) {
        ActivateWindowNow(hwnd);
        return (int)oldActive;
    }
    return SetActiveWindow(hWnd);
}

int SetActiveWindow(void* hWnd) {
    uint32_t newActive = (uint32_t)(uintptr_t)hWnd;
    if (newActive == 0x10001u /* HWND_DESKTOP */) return 0;
    uint32_t targetTid = GetCurrentThreadId();
    uint32_t oldActive = GetThreadActiveWindow(targetTid);
    if (newActive != 0) {
        VirtualWindow* win = s_desktop ? s_desktop->GetWindow(newActive) : nullptr;
        if (!win) {
            guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
            return 0;
        }
        if (win->style & 0x40000000u /* WS_CHILD */) {
            return (int)oldActive;
        }
        if (guest::on_other_thread()) {
            if (win->ownerThreadId != 0) {
                targetTid = win->ownerThreadId;
                oldActive = GetThreadActiveWindow(targetTid);
            }
        } else if (win->ownerThreadId != 0 && !AreThreadsAttached(targetTid, win->ownerThreadId)) {
            return 0;
        }
    }
    LOG_INFO << "[User32] SetActiveWindow new=0x" << std::hex << newActive
             << " old=0x" << oldActive << std::dec << std::endl;
    LogHostInputState("Before MySetActiveWindow");
    if (newActive == oldActive) {
        LogHostInputState("After MySetActiveWindow");
        return (int)oldActive;
    }
    SetThreadActiveWindow(targetTid, newActive);
    s_activeWindow = newActive;
    DDraw::NotifyActivationChanged(newActive);
    // A window destroyed while active gets no WA_INACTIVE: its CWnd is gone, and
    // dispatching to it crashed 3DMark (MFC) after its property sheet closed.
    if (oldActive != 0 && s_desktop && s_desktop->IsWindowOpen(oldActive)) {
        PushMessage(oldActive, 0x0086, 0, 0);         // WM_NCACTIVATE FALSE
        PushMessage(oldActive, 0x0006, 0, newActive); // WM_ACTIVATE WA_INACTIVE
    }
    if (newActive != 0) {
        s_activationMessagesSent = true; // no extra EnsureActivationMessages round
        PushMessage(newActive, 0x001C, 1, 0);         // WM_ACTIVATEAPP TRUE
        PushMessage(newActive, 0x0086, 1, 0);         // WM_NCACTIVATE TRUE
        PushMessage(newActive, 0x0006, 1, oldActive); // WM_ACTIVATE WA_ACTIVE
    }
    LogHostInputState("After MySetActiveWindow");
    return (int)oldActive;
}


// Set while the program itself calls SetFocus. Windows sends WM_KILLFOCUS and
// WM_SETFOCUS before SetFocus returns; the host's own calls (SDL input, ddraw,
// message boxes) may run outside the guest thread, so they keep posting.
static thread_local bool s_guestSetFocusCall = false;

static void DeliverFocusMessage(uint32_t hwnd, uint32_t msg, uint32_t wParam) {
    bool send = s_guestSetFocusCall && s_desktop &&
                !guest::on_other_thread();
    if (send) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        send = win && (win->ownerThreadId == 0 ||
                       win->ownerThreadId == GetCurrentThreadId());
    }
    if (send) SendMessageA((void*)(uintptr_t)hwnd, msg, wParam, 0);
    else PushMessage(hwnd, msg, wParam, 0);
}

static void PostFocusChange(uint32_t oldFocus, uint32_t newFocus) {
    if (oldFocus && oldFocus != newFocus) {
        DeliverFocusMessage(oldFocus, 0x0008, newFocus); // WM_KILLFOCUS
    }
    if (newFocus && s_focusNotifiedWindow != newFocus) {
        s_focusNotifiedWindow = newFocus;
        // EVENT_OBJECT_FOCUS goes out between the two, and only for a new focus.
        NotifyWinEvent(0x8005 /* EVENT_OBJECT_FOCUS */, (HWND)(uintptr_t)newFocus, -4 /* OBJID_CLIENT */, 0);
        DeliverFocusMessage(newFocus, 0x0007, oldFocus == newFocus ? 0 : oldFocus); // WM_SETFOCUS
    }
    // WM_SETFOCUS can redirect focus (the MDI client forwards it to its child).
    // Preserve the notification state established by that nested SetFocus.
    if (s_focusedWindow == newFocus) s_focusNotifiedWindow = newFocus;
}

void* GetFocus() {
    // When restrictFocusLoss is active, the guest must never see NULL focus.
    if (s_instance && s_instance->m_gameSettings.restrictFocusLoss) {
        uint32_t handle = s_focusedWindow;
        if (handle == 0) handle = s_activeWindow;
        if (handle == 0) handle = 1;
        return (void*)(uintptr_t)handle;
    }
    return (void*)(uintptr_t)GetThreadFocusWindow(GetCurrentThreadId());
}

void* SetFocus(void* hWnd) {
    uint32_t newFocus = (uint32_t)(uintptr_t)hWnd;
    if (newFocus == 0x10001u /* HWND_DESKTOP */) {
        guest::set_last_error(5); // ERROR_ACCESS_DENIED
        return nullptr;
    }
    uint32_t targetTid = GetCurrentThreadId();
    if (newFocus != 0) {
        VirtualWindow* win = s_desktop ? s_desktop->GetWindow(newFocus) : nullptr;
        if (!win) {
            guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
            return nullptr;
        }
        if (guest::on_other_thread()) {
            if (win->ownerThreadId != 0) targetTid = win->ownerThreadId;
        } else if (win->ownerThreadId != 0 && !AreThreadsAttached(targetTid, win->ownerThreadId)) {
            guest::set_last_error(5); // ERROR_ACCESS_DENIED
            return nullptr;
        }
    }
    uint32_t oldFocus = GetThreadFocusWindow(targetTid);

    LOG_INFO << "[User32] SetFocus: " << newFocus << " (old: " << oldFocus << ")" << std::endl;
    LogHostInputState("Before MySetFocus");

    // Focusing a window activates its top-level ancestor if no window is active.
    uint32_t topLevel = newFocus;
    if (newFocus != 0 && s_desktop) {
        for (int depth = 0; depth < 64; ++depth) {
            VirtualWindow* w = s_desktop->GetWindow(topLevel);
            if (!w || !(w->style & 0x40000000u /* WS_CHILD */) || !w->parentHandle || w->parentHandle == 0x10001u) break;
            topLevel = w->parentHandle;
        }
    }
    if (newFocus != 0 && GetThreadActiveWindow(targetTid) == 0) {
        SetThreadActiveWindow(targetTid, topLevel);
    }
    if (newFocus != 0 && s_activeWindow == 0) {
        s_activeWindow = topLevel;
    }

    if (newFocus == oldFocus && s_focusNotifiedWindow == newFocus) return (void*)(uintptr_t)oldFocus;

    if (!FireCBTHook(9 /* HCBT_SETFOCUS */, newFocus, oldFocus)) {
        return nullptr;
    }

    SetThreadFocusWindow(targetTid, newFocus);
    s_focusedWindow = newFocus;

    PostFocusChange(oldFocus, newFocus);

    LogHostInputState("After MySetFocus");
    
    return (void*)(uintptr_t)oldFocus;
}

void* SetFocusAsGuest(void* hWnd) { return SetFocusFromGuest(hWnd); }

// SetFocus as the program calls it: the focus messages are sent, not posted.
void* SetFocusFromGuest(void* hWnd) {
    const bool outer = s_guestSetFocusCall;
    s_guestSetFocusCall = true;
    void* ret = SetFocus(hWnd);
    s_guestSetFocusCall = outer;
    return ret;
}

int SetForegroundWindow(void* hWnd) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop) return 0;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    
    LOG_INFO << "[User32] SetForegroundWindow hwnd=" << handle << std::endl;
    
    uint32_t oldActive = s_activeWindow;
    uint32_t oldFocus = s_focusedWindow;
    s_activeWindow = handle;
    s_focusedWindow = handle;
    DDraw::NotifyActivationChanged(handle);
    
    // Post WM_ACTIVATEAPP and WM_ACTIVATE to the window
    if (oldActive != handle) {
        if (oldActive) {
            PushMessage(oldActive, 0x0086, 0, 0); // WM_NCACTIVATE (FALSE)
            PushMessage(oldActive, 0x0006, 0, 0); // WM_ACTIVATE (inactive)
        }
        PushMessage(handle, 0x0086, 1, 0); // WM_NCACTIVATE (TRUE)
        PushMessage(handle, 0x0006, 1, 0); // WM_ACTIVATE (active)
    }
    // Activation gives the window keyboard focus (DefWindowProc's WM_ACTIVATE).
    PostFocusChange(oldFocus, handle);
    
    // XP neither shows a hidden window here (Windows 7 does) nor changes its
    // WS_VISIBLE (ddraw test_window_style); a minimized one is restored.
    if (win->isMinimized) {
        s_desktop->RestoreWindow(handle);
    }
    return 1;
}

int BringWindowToTop(void* hWnd) {
    // LOG_INFO << "[User32] BringWindowToTop: " << hWnd << std::endl;
    return 1;
}

int IsWindow(void* hWnd) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (handle == 0x10001) return 1; // GetDesktopWindow()'s handle is a window too
    if (!s_desktop) return 0;
    if (Desktop::IsRemoteHwnd(handle) && s_desktop->IsRemote()) return 1;
    DestroyWindowsOfExitedThreads();
    return s_desktop->GetWindow(handle) != nullptr ? 1 : 0;
}

// WS_VISIBLE on the window and on every parent up to the top-level window.
// Always answering TRUE hid Director 4's stage: it adds SWP_SHOWWINDOW to its
// SetWindowPos only when IsWindowVisible(stage) is FALSE.
int IsWindowVisible(void* hWnd) {
    if (!s_desktop) return 1;
    VirtualWindow* win = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd);
    if (!win) return 0;
    for (int depth = 0; win && depth < 64; ++depth) {
        if (!(win->style & 0x10000000u /* WS_VISIBLE */)) return 0;
        if (!(win->style & 0x40000000) || win->parentHandle == 0) return 1; // WS_CHILD
        win = s_desktop->GetWindow(win->parentHandle);
    }
    return 1;
}

int IsWindowUnicode(void* hWnd) {
    return 0;
}

int IsIconic(void* hWnd) {
    const VirtualWindow* win = s_desktop ? s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
    return win && (win->style & 0x20000000u /* WS_MINIMIZE */) ? 1 : 0;
}

int IsZoomed(void* hWnd) {
    const VirtualWindow* win = s_desktop ? s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd) : nullptr;
    return win && (win->style & 0x01000000u /* WS_MAXIMIZE */) ? 1 : 0;
}

int EnableWindow(void* hWnd, int bEnable) {
    if (!s_desktop) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    // EnableWindow returns nonzero when the window was disabled before the call.
    int prev = win->enabled ? 0 : 1;
    bool newEnabled = (bEnable != 0);
    bool changed = (win->enabled != newEnabled);
    win->enabled = newEnabled;
    if (newEnabled) win->style &= ~0x08000000u; // ~WS_DISABLED
    else win->style |= 0x08000000u; // WS_DISABLED
    // Disabling the window that has the focus (or contains it) leaves no focus.
    if (!win->enabled && s_focusedWindow &&
        (s_focusedWindow == handle || IsChild(hWnd, (void*)(uintptr_t)s_focusedWindow))) {
        SetFocus(nullptr);
        win = s_desktop->GetWindow(handle);
        if (!win) return prev;
    }
    if (!win->enabled && s_captureWindow != 0 &&
        (s_captureWindow == handle || IsChild(hWnd, (void*)(uintptr_t)s_captureWindow))) {
        ReleaseCapture();
    }
    if (changed) {
        NotifyWinEvent(0x800Au /* EVENT_OBJECT_STATECHANGE */, (HWND)(uintptr_t)handle, 0 /* OBJID_WINDOW */, 0);
        SendMessageA(hWnd, 0x000Au /* WM_ENABLE */, newEnabled ? 1 : 0, 0);
    }
    // TEMP: caller and return-address candidates on the stack, to find which
    // guest code enables or disables a window.
    std::ostringstream callers;
    {
        callers << " ret=0x" << std::hex << guest::return_address() << " stack:";
        uint32_t esp = 0;
        esp = guest::stack_pointer();
        for (uint32_t i = 0; i < 96; ++i) {
            const uint32_t v = guest::rd32(esp + i * 4);
            if ((v >= 0x401000 && v < 0x600000) || (v >= 0x70000000 && v < 0x71000000))
                callers << " [" << std::dec << i * 4 << std::hex << "]=0x" << v;
        }
    }
    LOG_INFO << "[User32] EnableWindow hWnd=0x" << std::hex << handle << std::dec
              << " bEnable=" << bEnable << " wasDisabled=" << prev << callers.str() << std::endl;
    return prev;
}

int IsWindowEnabled(void* hWnd) {
    if (!s_desktop) return 0;
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    int result = (win && win->enabled) ? 1 : 0;
    LOG_INFO << "[User32] IsWindowEnabled hWnd=0x" << std::hex << handle << std::dec
              << " -> " << result << std::endl;
    return result;
}

int IsChild(void* hWndParent, void* hWnd) {
    if (!s_desktop) return 0;
    uint32_t parent = (uint32_t)(uintptr_t)hWndParent;
    uint32_t child = (uint32_t)(uintptr_t)hWnd;
    if (parent == 0 || child == 0) return 0;

    VirtualWindow* win = s_desktop->GetWindow(child);
    for (unsigned depth = 0; win && (win->style & 0x40000000u /* WS_CHILD */) &&
         win->parentHandle != 0 && depth < 256; ++depth) {
        if (win->parentHandle == kDesktopHwnd) break;
        if (win->parentHandle == parent) return 1;
        win = s_desktop->GetWindow(win->parentHandle);
    }
    LOG_INFO << "[User32] IsChild parent=0x" << std::hex << parent << " child=0x" << child << std::dec << " -> 0" << std::endl;
    return 0;
}

void* GetParent(void* hWnd) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop || !s_desktop->GetWindow(handle)) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return nullptr;
    }
    return (void*)(uintptr_t)GetParentAsWindows(handle);
}

void* SetParent(void* hWndChild, void* hWndNewParent) {
    const uint32_t child = (uint32_t)(uintptr_t)hWndChild;
    uint32_t newParent = (uint32_t)(uintptr_t)hWndNewParent;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(child) : nullptr;
    if (!win || child == kDesktopHwnd) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return nullptr;
    }
    if (newParent == kDesktopHwnd || newParent == 0xFFF1) newParent = 0;
    if (newParent && !s_desktop->GetWindow(newParent)) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return nullptr;
    }
    // Not into itself or its own descendants.
    for (uint32_t p = newParent; p; ) {
        if (p == child) {
            guest::set_last_error(87); // ERROR_INVALID_PARAMETER
            return nullptr;
        }
        VirtualWindow* pw = s_desktop->GetWindow(p);
        p = pw ? pw->parentHandle : 0;
    }
    const uint32_t oldParent = WindowParentOf(win);
    // Windows SetParent keeps the window's (x, y) coordinates as-is in the new
    // parent's client space (e.g. a child created at screen coordinates then
    // reparented to the desktop lands at those exact screen coordinates).
    s_desktop->ReparentWindow(child, newParent);
    // SetParent changes the structural parent, preserving any existing owner
    // and the style bits that control GetParent/GA_ROOTOWNER.
    LOG_INFO << "[User32] SetParent hwnd=" << child << " -> " << (newParent ? newParent : kDesktopHwnd)
             << " (was " << oldParent << ")" << std::endl;
    return (void*)(uintptr_t)oldParent;
}

void* GetAncestor(void* hwnd, uint32_t gaFlags) {
    const uint32_t handle = (uint32_t)(uintptr_t)hwnd;
    if (handle == kDesktopHwnd || handle == 0xFFF1) return nullptr;
    VirtualWindow* win = s_desktop ? s_desktop->GetWindow(handle) : nullptr;
    if (!win) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return nullptr;
    }
    switch (gaFlags) {
        case 1: // GA_PARENT
            return (void*)(uintptr_t)WindowParentOf(win);
        case 2: // GA_ROOT
            return (void*)(uintptr_t)RootWindowOf(handle);
        case 3: { // GA_ROOTOWNER follows GetParent, including its style rules.
            uint32_t r = handle;
            for (int depth = 0; depth < 256; ++depth) {
                const uint32_t p = GetParentAsWindows(r);
                if (!p) break;
                r = p;
            }
            return (void*)(uintptr_t)r;
        }
    }
    return nullptr;
}

int AttachThreadInput(uint32_t idAttach, uint32_t idAttachTo, int fAttach) {
    if (idAttach == 0 || idAttachTo == 0 || idAttach == idAttachTo) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    EnsureThreadKeyState(GetCurrentThreadId());
    if (!HasThreadMessageQueue(idAttach) || !HasThreadMessageQueue(idAttachTo)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }

    std::lock_guard<std::mutex> lock(s_threadWindowStatesMutex);
    auto key = std::minmax(idAttach, idAttachTo);
    if (fAttach) {
        int& count = s_attachRefCounts[key];
        count++;
        if (count == 1) {
            auto stFrom = EnsureThreadWindowStateLocked(idAttach);
            auto stTo = EnsureThreadWindowStateLocked(idAttachTo);
            if (stFrom != stTo) {
                auto merged = (stTo->activeWindow != 0 || stTo->focusedWindow != 0) ? stTo : stFrom;
                for (auto& kv : s_threadWindowStates) {
                    if (kv.second == stFrom || kv.second == stTo) {
                        kv.second = merged;
                    }
                }
            }
        }
        return 1;
    }

    auto it = s_attachRefCounts.find(key);
    if (it == s_attachRefCounts.end() || it->second <= 0) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return 0;
    }
    if (--it->second > 0) {
        return 1;
    }
    s_attachRefCounts.erase(it);

    auto oldShared = EnsureThreadWindowStateLocked(idAttach);
    auto compA = CollectAttachedComponentLocked(idAttach);
    if (std::find(compA.begin(), compA.end(), idAttachTo) == compA.end()) {
        auto compB = CollectAttachedComponentLocked(idAttachTo);
        const uint32_t oldActive = oldShared->activeWindow;
        const uint32_t oldFocus = oldShared->focusedWindow;

        auto stA = std::make_shared<ThreadWindowState>();
        stA->activeWindow = IsWindowOwnedByAnyThread(oldActive, compA) ? oldActive : 0;
        stA->focusedWindow = IsWindowOwnedByAnyThread(oldFocus, compA) ? oldFocus : 0;
        for (uint32_t t : compA) s_threadWindowStates[t] = stA;

        auto stB = std::make_shared<ThreadWindowState>();
        stB->activeWindow = IsWindowOwnedByAnyThread(oldActive, compB) ? oldActive : 0;
        stB->focusedWindow = IsWindowOwnedByAnyThread(oldFocus, compB) ? oldFocus : 0;
        for (uint32_t t : compB) s_threadWindowStates[t] = stB;
    }
    return 1;
}

uint32_t GetWindowThreadProcessId(void* hWnd, uint32_t* lpdwProcessId) {
    if (lpdwProcessId) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpdwProcessId);
        if (ptr) {
            // Our windows belong to our process. Tribes compares this with
            // GetCurrentProcessId to tell whether it is in the foreground, and
            // sleeps 100 ms a frame when it thinks it is not.
            *(uint32_t*)ptr = GetCurrentProcessId();
        }
    }
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (s_desktop) {
        if (VirtualWindow* win = s_desktop->GetWindow(handle)) {
            if (win->ownerThreadId != 0) {
                return win->ownerThreadId;
            }
        }
    }
    return FlGuestThreadId(1); // the main thread
}

int GetWindowInfo(void* hwnd, void* pwi) {
    uint32_t h = (uint32_t)(uintptr_t)hwnd;
    if (!pwi || !s_desktop) return 0;
    VirtualWindow* win = s_desktop->GetWindow(h);
    if (!win && h != 0x10001) {
        guest::set_last_error(1400); // ERROR_INVALID_WINDOW_HANDLE
        return 0;
    }
    uint8_t* ptr = guest::ptr((uintptr_t)pwi);
    if (!ptr) return 0;
    memset(ptr, 0, 60);
    *(uint32_t*)(ptr + 0) = 60;
    GetWindowRect(hwnd, (void*)((uintptr_t)pwi + 4));
    GetClientRect(hwnd, (void*)((uintptr_t)pwi + 20));
    MapWindowPoints(hwnd, nullptr, (void*)((uintptr_t)pwi + 20), 2);
    *(uint32_t*)(ptr + 36) = win ? win->style : 0;
    *(uint32_t*)(ptr + 40) = win ? win->extStyle : 0;
    // WS_ACTIVECAPTION: the active window only.
    *(uint32_t*)(ptr + 44) = (h != 0 && (uint32_t)(uintptr_t)GetActiveWindow() == h) ? 1u : 0u;
    *(uint32_t*)(ptr + 48) = 0; // cxWindowBorders
    *(uint32_t*)(ptr + 52) = 0; // cyWindowBorders
    auto clsIt = s_windowToClass.find(h);
    *(uint16_t*)(ptr + 56) = (clsIt != s_windowToClass.end()) ? clsIt->second : 0;
    *(uint16_t*)(ptr + 58) = 0x0400; // wCreatorVersion: XP reports 0x0400 (NT4 through Server 2003)
    return 1;
}

int GetWindowRgn(void* hWnd, void* hRgn) { return 0; }

int SetWindowRgn(void* hWnd, void* hRgn, int bRedraw) { return 1; }

int ShowOwnedPopups(void* hWnd, int fShow) {
    return 1;
}

int OpenIcon(HWND hWnd) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop || !s_desktop->GetWindow(handle)) return 0;

    // OpenIcon gives the window a chance to veto restoration before showing it.
    if (SendMessageA(hWnd, 0x0013 /* WM_QUERYOPEN */, 0, 0) == 0) return 0;
    return ShowWindow(hWnd, 9 /* SW_RESTORE */);
}

uint32_t WaitForInputIdle(void* hProcess, uint32_t dwMilliseconds) {
    (void)dwMilliseconds;
    uint32_t handle = (uint32_t)(uintptr_t)hProcess;
    if (!handle) return 0xFFFFFFFFu; // WAIT_FAILED
    if (handle != 0xFFFFFFFFu && handle != (uint32_t)(uintptr_t)GetCurrentProcess()) {
        if (nt_object_kind(handle) != NT_OBJECT_PROCESS ||
            nt_object_signaled(handle, guest::current_thread_handle())) {
            return 0xFFFFFFFFu; // WAIT_FAILED
        }
    }
    LOG_INFO << "[USER32] WaitForInputIdle (stub: returning idle)" << std::endl;
    return 0; // 0 = input idle
}

// The child of `parent` under (ptX, ptY) in its client coordinates, topmost
// first. NULL when the point is outside the parent's client area; the parent
// itself when no child matches. `real` is RealChildWindowFromPoint: a group box
// of the system Button class (transparent to hit testing) is only returned when
// nothing else is under the point.
static void* ChildWindowAtPoint(void* hWndParent, int ptX, int ptY, uint32_t flags, bool real) {
    Desktop* desktop = s_desktop;
    if (!desktop) return nullptr;
    const uint32_t parent = (uint32_t)(uintptr_t)hWndParent;
    std::vector<uint32_t> children;
    if (parent == 0x10001 || parent == 0xFFF1) {
        if (ptX < 0 || ptY < 0 || ptX >= User32::display_mode().width || ptY >= User32::display_mode().height) return nullptr;
        children = desktop->GetTopLevelWindows();
    } else {
        VirtualWindow* pw = desktop->GetWindow(parent);
        if (!pw) return nullptr;
        int clientW = 0, clientH = 0;
        desktop->GetGuestClientSize(*pw, clientW, clientH);
        if (ptX < 0 || ptY < 0 || ptX >= clientW || ptY >= clientH) return nullptr;
        children = pw->children;
    }
    uint32_t deferred = 0;
    for (auto it = children.rbegin(); it != children.rend(); ++it) { // back() is topmost
        VirtualWindow* cw = desktop->GetWindow(*it);
        if (!cw) continue;
        if (ptX < cw->rect.x || ptY < cw->rect.y ||
            ptX >= cw->rect.x + cw->rect.w || ptY >= cw->rect.y + cw->rect.h) continue;
        if ((flags & 0x1) && !(cw->style & 0x10000000u)) continue;  // CWP_SKIPINVISIBLE / WS_VISIBLE
        if ((flags & 0x2) && (cw->style & 0x08000000u)) continue;   // CWP_SKIPDISABLED / WS_DISABLED
        if ((flags & 0x4) && (cw->extStyle & 0x20u)) continue;      // CWP_SKIPTRANSPARENT / WS_EX_TRANSPARENT
        if (real && (cw->style & 0xFu) == 0x7u /* BS_GROUPBOX */ && _stricmp(cw->className.c_str(), "Button") == 0) {
            // A registered class that superclasses Button has its own class atom.
            auto cls = s_windowToClass.find(*it);
            const bool systemButton = cls == s_windowToClass.end() ||
                                      !s_windowClasses.count(cls->second);
            if (systemButton) { deferred = *it; continue; }
        }
        return (void*)(uintptr_t)*it;
    }
    if (deferred) return (void*)(uintptr_t)deferred;
    return hWndParent;
}

void* ChildWindowFromPointEx(void* hWndParent, int ptX, int ptY, uint32_t flags) {
    void* result = ChildWindowAtPoint(hWndParent, ptX, ptY, flags, false);
    LOG_INFO << "[USER32] ChildWindowFromPointEx parent=0x" << std::hex << (uint32_t)(uintptr_t)hWndParent
             << std::dec << " pt=(" << ptX << "," << ptY << ") flags=0x" << std::hex << flags
             << " -> 0x" << (uint32_t)(uintptr_t)result << std::dec << std::endl;
    return result;
}

void* ChildWindowFromPoint(void* hWndParent, int ptX, int ptY) {
    return ChildWindowFromPointEx(hWndParent, ptX, ptY, 0); // CWP_ALL
}

void* RealChildWindowFromPoint(void* hWndParent, int ptX, int ptY) {
    void* result = ChildWindowAtPoint(hWndParent, ptX, ptY, 0x1 /* CWP_SKIPINVISIBLE */, true);
    LOG_INFO << "[USER32] RealChildWindowFromPoint parent=0x" << std::hex << (uint32_t)(uintptr_t)hWndParent
             << std::dec << " pt=(" << ptX << "," << ptY << ") -> 0x" << std::hex
             << (uint32_t)(uintptr_t)result << std::dec << std::endl;
    return result;
}

int GetWindowContextHelpId(void* hWnd) {
    return 0;
}

int CloseWindow(void* hWnd) {
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    LOG_INFO << "[User32] CloseWindow hwnd=" << handle << std::endl;
    
    if (s_desktop) {
        s_desktop->MinimizeWindow(handle);
    }
    return 1;
}

int RegisterHotKey(void* hWnd, int id, uint32_t fsModifiers, uint32_t vk) {
    LOG_INFO << "[USER32] RegisterHotKey" << std::endl;
    return 1; // TRUE
}

int UnregisterHotKey(void* hWnd, int id) {
    LOG_INFO << "[USER32] UnregisterHotKey" << std::endl;
    return 1; // TRUE
}

// MSGBOXPARAMSW: cbSize, hwndOwner, hInstance, lpszText, lpszCaption, dwStyle, ...
// (lpszIcon, help context/callback and language are not used by the HLE box).
int MessageBoxIndirectW(const void* lpMsgBoxParams) {
    if (!lpMsgBoxParams) return 0;
    const uint32_t base = (uint32_t)(uintptr_t)lpMsgBoxParams;
    const uint32_t hwnd = guest::rd32(base + 4);
    const uint32_t text = guest::rd32(base + 12);
    const uint32_t caption = guest::rd32(base + 16);
    const uint32_t style = guest::rd32(base + 20);
    return MessageBoxW((HWND)(uintptr_t)hwnd, (const wchar_t*)(uintptr_t)text,
                         (const wchar_t*)(uintptr_t)caption, style & ~0x80u); // drop MB_USERICON: no custom icons
}

int MessageBoxIndirectA(const void* lpMsgBoxParams) {
    LOG_INFO << "[USER32] MessageBoxIndirectA" << std::endl;
    return 1; // IDOK
}

// Windows records, on the root of an owner chain, the window of that chain
// activated last; MFC's GetSafeOwner picks a new dialog's owner this way. The
// active window answers when it belongs to hWnd's chain. Otherwise activation
// left the last active popup in front of the others hWnd owns.
void* GetLastActivePopup(void* hWnd) {
    const uint32_t owner = (uint32_t)(uintptr_t)hWnd;
    if (!s_desktop || !s_desktop->GetWindow(owner)) return hWnd;
    auto ownedBy = [](uint32_t hwnd, uint32_t root) {
        for (int depth = 0; hwnd && depth < 64; ++depth) {
            const VirtualWindow* win = s_desktop->GetWindow(hwnd);
            if (!win) return false;
            hwnd = WindowOwnerOf(win);
            if (hwnd == root) return true;
        }
        return false;
    };
    auto visiblePopup = [](uint32_t hwnd) {
        const VirtualWindow* win = s_desktop->GetWindow(hwnd);
        return win && win->visible && win->parentHandle == 0;
    };
    if (s_activeWindow && visiblePopup(s_activeWindow) && ownedBy(s_activeWindow, owner))
        return (void*)(uintptr_t)s_activeWindow;
    const std::vector<uint32_t> tops = s_desktop->GetTopLevelWindows(); // back to front
    for (auto it = tops.rbegin(); it != tops.rend(); ++it) {
        if (visiblePopup(*it) && ownedBy(*it, owner)) return (void*)(uintptr_t)*it;
    }
    return hWnd;
}

void* GetWindowDC(void* hWnd) {
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (hwnd == 0 || hwnd == 0xFFF1 || hwnd == 0x10001) {
        return GetDC((HWND)hWnd);
    }
    if (!s_desktop) return nullptr;
    VirtualWindow* win = s_desktop->GetWindow(hwnd);
    if (!win) return nullptr;
    const uint32_t dcHandle = Gdi32::AllocDCHandle();
    Gdi32::GdiContext ctx;
    ctx.handle = dcHandle;
    ctx.isDisplayDC = true;
    ctx.isWindowDC = true;
    ctx.targetWindow = hwnd;
    ctx.textColor = 0x00000000;
    ctx.bkColor = 0x00FFFFFF;
    ctx.bkMode = 2;             // OPAQUE
    ctx.selectedFont = 0xF00D;  // SYSTEM_FONT
    ctx.selectedBrush = 0xF000; // WHITE_BRUSH
    ctx.selectedPen = 0xF007;   // BLACK_PEN
    if ((win->extStyle & 0x00400000u) != 0) ctx.layout = 1; // LAYOUT_RTL
    Gdi32::s_deviceContexts[dcHandle] = ctx;
    return (void*)(uintptr_t)dcHandle;
}


static Gdi32::GdiContext::VisRegion ParentDCVisibleRegion(uint32_t hwnd) {
    Gdi32::GdiContext::VisRegion visible;
    Desktop* desktop = s_desktop;
    const VirtualWindow* child = desktop ? desktop->GetWindow(hwnd) : nullptr;
    if (!child || !(child->style & 0x40000000u /* WS_CHILD */) ||
        (child->style & 0x06000000u /* WS_CLIPCHILDREN | WS_CLIPSIBLINGS */) ||
        !child->parentHandle || child->parentHandle == 0x10001u) return visible;
    static uint32_t rect = 0;
    if (!rect) rect = guest::alloc(16);
    if (!rect) return visible;
    uint32_t ancestor = child->parentHandle;
    bool first = true;
    for (unsigned depth = 0; ancestor && depth < 64; ++depth) {
        const VirtualWindow* parent = desktop->GetWindow(ancestor);
        if (!parent) break;
        int width = 0, height = 0;
        desktop->GetGuestClientSize(*parent, width, height);
        guest::wr32(rect, 0);
        guest::wr32(rect + 4, 0);
        guest::wr32(rect + 8, width);
        guest::wr32(rect + 12, height);
        MapWindowPoints((void*)(uintptr_t)ancestor, (void*)(uintptr_t)hwnd,
                                     (void*)(uintptr_t)rect, 2);
        const int32_t left = (int32_t)guest::rd32(rect), top = (int32_t)guest::rd32(rect + 4);
        const int32_t right = (int32_t)guest::rd32(rect + 8), bottom = (int32_t)guest::rd32(rect + 12);
        visible.left = first ? left : std::max(visible.left, left);
        visible.top = first ? top : std::max(visible.top, top);
        visible.right = first ? right : std::min(visible.right, right);
        visible.bottom = first ? bottom : std::min(visible.bottom, bottom);
        first = false;
        if (!(parent->style & 0x40000000u /* WS_CHILD */)) break;
        ancestor = parent->parentHandle;
    }
    visible.active = !first;
    if (!IsWindowVisible((void*)(uintptr_t)hwnd))
        visible.left = visible.top = visible.right = visible.bottom = 0;
    visible.right = std::max(visible.left, visible.right);
    visible.bottom = std::max(visible.top, visible.bottom);
    return visible;
}

void* GetDC(HWND hWnd) {
    const uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    bool isRtl = false;
    if (hwnd != 0 && hwnd != 0xFFF1 && hwnd != 0x10001 && s_desktop) {
        VirtualWindow* win = s_desktop->GetWindow(hwnd);
        if (!win) return nullptr;
        isRtl = (win->extStyle & 0x00400000u) != 0; // WS_EX_LAYOUTRTL
    }
    bool privateDC = false;
    bool classDC = false;
    bool parentDC = false;
    uint16_t classAtom = 0;
    auto windowClass = s_windowToClass.find(hwnd);
    if (windowClass != s_windowToClass.end()) {
        classAtom = windowClass->second;
        auto info = s_windowClasses.find(classAtom);
        if (info != s_windowClasses.end()) {
            privateDC = (info->second.style & 0x0020 /* CS_OWNDC */) != 0;
            classDC = !privateDC && (info->second.style & 0x0040 /* CS_CLASSDC */) != 0;
            parentDC = !privateDC && !classDC && (info->second.style & 0x0080 /* CS_PARENTDC */) != 0;
        }
    }
    if (privateDC) {
        for (auto& entry : Gdi32::s_deviceContexts) {
            if (entry.second.privateDisplayDC && entry.second.targetWindow == hwnd) {
                if (isRtl) entry.second.layout = 1; // LAYOUT_RTL
                return (void*)(uintptr_t)entry.first;
            }
        }
    }
    if (classDC) {
        auto it = s_classDCs.find(classAtom);
        if (it != s_classDCs.end()) {
            auto dcIt = Gdi32::s_deviceContexts.find(it->second);
            if (dcIt != Gdi32::s_deviceContexts.end()) {
                uint32_t newTarget = (hwnd == 0xFFF1 || hwnd == 0x10001) ? 0 : hwnd;
                if (dcIt->second.targetWindow != newTarget) {
                    dcIt->second.targetWindow = newTarget;
                    dcIt->second.visRegion.active = false;
                    s_dcOwnedRgns.erase(it->second);
                }
                if (isRtl) dcIt->second.layout = 1; // LAYOUT_RTL
                return (void*)(uintptr_t)it->second;
            }
        }
    }
    uint32_t dcHandle = Gdi32::AllocDCHandle();
    
    Gdi32::GdiContext ctx;
    ctx.handle = dcHandle;
    ctx.privateDisplayDC = privateDC || classDC;
    ctx.isDisplayDC = true;
    if (parentDC) ctx.parentVisRegion = ParentDCVisibleRegion(hwnd);
    ctx.targetWindow = (uint32_t)(uintptr_t)hWnd;
    if (ctx.targetWindow == 0xFFF1 || ctx.targetWindow == 0x10001) ctx.targetWindow = 0; // desktop DC = screen DC
    ctx.textColor = 0x00000000;
    ctx.bkColor = 0x00FFFFFF;
    ctx.bkMode = 2;            // OPAQUE
    ctx.selectedFont = 0xF00D; // SYSTEM_FONT
    ctx.selectedBrush = 0xF000; // WHITE_BRUSH
    ctx.selectedPen = 0xF007; // BLACK_PEN
    if (isRtl) ctx.layout = 1; // LAYOUT_RTL

    // Only bind display DCs to the DDraw primary when this is the active
    // DirectDraw presentation window. Pure GDI apps like SimCity should draw
    // to the desktop window command path instead of a stale primary surface.
    {
        uint32_t primary = DDraw::DDrawSurfaceInternal::GetPrimarySurface();
        if (primary != 0 && (uint32_t)(uintptr_t)hWnd == DDraw::CooperativeWindow() && DDraw::CooperativeWindow() != 0) {
            ctx.ddrawSurfaceAddr = primary;
            LOG_INFO << "[User32] GetDC auto-bound DC 0x" << std::hex << dcHandle
                     << " to DDraw primary surface 0x" << primary << std::dec << std::endl;
        }
    }

    Gdi32::s_deviceContexts[dcHandle] = ctx;
    if (classDC && classAtom) s_classDCs[classAtom] = dcHandle;
    LOG_INFO << "[User32] GetDC hwnd=0x" << std::hex << (uint32_t)(uintptr_t)hWnd
             << " -> dc=0x" << dcHandle << std::dec << std::endl;
    
    return (void*)(uintptr_t)dcHandle;
}

void* GetDCEx(void* hWnd, void* hrgnClip, uint32_t flags) {
    void* hdc = (flags & 0x00000001u /* DCX_WINDOW */) ? GetWindowDC(hWnd) : GetDC((HWND)hWnd);
    if (!hdc) return nullptr;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    uint32_t rgn = (uint32_t)(uintptr_t)hrgnClip;
    if (flags & (0x40u | 0x80u)) { // DCX_EXCLUDERGN | DCX_INTERSECTRGN
        if (!rgn) {
            auto oldRgnIt = s_dcOwnedRgns.find(dcHandle);
            if (oldRgnIt != s_dcOwnedRgns.end()) {
                Gdi32::DeleteObject((void*)(uintptr_t)oldRgnIt->second);
                s_dcOwnedRgns.erase(oldRgnIt);
            }
            auto it = Gdi32::s_deviceContexts.find(dcHandle);
            if (it != Gdi32::s_deviceContexts.end()) it->second.visRegion.active = false;
            return hdc;
        }
        int w = 640, h = 480;
        int32_t wx = 0, wy = 0;
        if (uint32_t rcAddr = (uint32_t)(uintptr_t)LocalAlloc(0x0040, 16)) {
            if (GetClientRect(hWnd, (void*)(uintptr_t)rcAddr)) {
                w = (int)guest::rd32(rcAddr + 8);
                h = (int)guest::rd32(rcAddr + 12);
            }
            guest::wr32(rcAddr, 0);
            guest::wr32(rcAddr + 4, 0);
            MapWindowPoints(hWnd, nullptr, (void*)(uintptr_t)rcAddr, 1);
            wx = (int32_t)guest::rd32(rcAddr);
            wy = (int32_t)guest::rd32(rcAddr + 4);
            LocalFree((void*)(uintptr_t)rcAddr);
        }
        void* visRgn = Gdi32::CreateRectRgn(0, 0, w, h);
        void* tmpRgn = Gdi32::CreateRectRgn(0, 0, 0, 0);
        if (visRgn && tmpRgn) {
            Gdi32::CombineRgn(tmpRgn, hrgnClip, nullptr, 5 /*RGN_COPY*/);
            Gdi32::OffsetRgn(tmpRgn, -wx, -wy);
            Gdi32::CombineRgn(visRgn, visRgn, tmpRgn, (flags & 0x80u) ? 1 /*RGN_AND*/ : 4 /*RGN_DIFF*/);
            auto it = Gdi32::s_deviceContexts.find(dcHandle);
            if (it != Gdi32::s_deviceContexts.end()) {
                it->second.visRgnHandle = (uint32_t)(uintptr_t)visRgn;
                if (uint32_t rcAddr = (uint32_t)(uintptr_t)LocalAlloc(0x0040, 16)) {
                    Gdi32::GetRgnBox(visRgn, (void*)(uintptr_t)rcAddr);
                    it->second.visRegion.active = true;
                    it->second.visRegion.left = (int32_t)guest::rd32(rcAddr + 0);
                    it->second.visRegion.top = (int32_t)guest::rd32(rcAddr + 4);
                    it->second.visRegion.right = (int32_t)guest::rd32(rcAddr + 8);
                    it->second.visRegion.bottom = (int32_t)guest::rd32(rcAddr + 12);
                    LocalFree((void*)(uintptr_t)rcAddr);
                }
            }
        }
        if (tmpRgn) Gdi32::DeleteObject(tmpRgn);
        auto oldRgnIt = s_dcOwnedRgns.find(dcHandle);
        if (oldRgnIt != s_dcOwnedRgns.end() && oldRgnIt->second != rgn) {
            Gdi32::DeleteObject((void*)(uintptr_t)oldRgnIt->second);
        }
        s_dcOwnedRgns[dcHandle] = rgn;
    }
    return hdc;
}

int ReleaseDC(HWND hWnd, void* hDC) {
    uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
    if (hwnd != 0 && hwnd != 0xFFF1 && hwnd != 0x10001 && s_desktop && !s_desktop->GetWindow(hwnd))
        return 0;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hDC;
    LOG_INFO << "[User32] ReleaseDC(hWnd=" << (uint32_t)(uintptr_t)hWnd << ", hDC=" << dcHandle << ")" << std::endl;
    auto dc = Gdi32::s_deviceContexts.find(dcHandle);
    if (dc == Gdi32::s_deviceContexts.end()) return 0;
    if (dc->second.privateDisplayDC) return 1;
    auto rgnIt = s_dcOwnedRgns.find(dcHandle);
    if (rgnIt != s_dcOwnedRgns.end()) {
        Gdi32::DeleteObject((void*)(uintptr_t)rgnIt->second);
        s_dcOwnedRgns.erase(rgnIt);
    }
    // Erase directly from DC map (DeleteDC refuses display DCs)
    Gdi32::s_deviceContexts.erase(dcHandle);
    return 1;
}

void* BeginPaint(HWND hWnd, void* lpPaint) {
    // LOG_INFO << "[User32] BeginPaint" << std::endl; // Reduce log spam
    
    const uint32_t paintHwnd = (uint32_t)(uintptr_t)hWnd;
    DispatchPendingNcPaint(paintHwnd);
    const VirtualWindow* paintWindow = s_desktop ? s_desktop->GetWindow(paintHwnd) : nullptr;
    const bool needsErase = paintWindow && paintWindow->needsRepaint && paintWindow->erasePending;
    if (s_desktop) {
        s_desktop->ValidateWindow((uint32_t)(uintptr_t)hWnd);
        DropQueuedPaint((uint32_t)(uintptr_t)hWnd);
        // Activate paint batching: all FillRect/TextOut/etc. commands during
        // this BeginPaint→EndPaint cycle are collected atomically so the
        // render thread never sees partial paint state (avoids flashing).
        // A partial update region limits what this paint replaces (see EndPaintBatch).
        SDL_Rect clip = {0, 0, 0, 0};
        bool partial = false;
        if (VirtualWindow* w = s_desktop->GetWindow((uint32_t)(uintptr_t)hWnd)) {
            if (w->dirtyRectValid && w->dirtyRect.w > 0 && w->dirtyRect.h > 0 && !w->fullInvalidation) {
                int clientW = 0, clientH = 0;
                s_desktop->GetGuestClientSize(*w, clientW, clientH);
                clip = w->dirtyRect;
                partial = clip.x > 0 || clip.y > 0 || clip.x + clip.w < clientW || clip.y + clip.h < clientH;
            }
        }
        s_desktop->BeginPaintBatch((uint32_t)(uintptr_t)hWnd, partial ? &clip : nullptr);
    }
    // BeginPaint must use the same private DC as GetDC for CS_OWNDC windows.
    // In particular, preserve the viewport origin and selected palette.
    uint32_t dcHandle = (uint32_t)(uintptr_t)GetDC(hWnd);
    LOG_INFO << "[User32] BeginPaint hwnd=0x" << std::hex << (uint32_t)(uintptr_t)hWnd
             << " -> dc=0x" << dcHandle << std::dec << std::endl;
    
    if (lpPaint) {
        uint32_t hwnd = (uint32_t)(uintptr_t)hWnd;
        uint8_t* ptr = guest::ptr((uintptr_t)lpPaint);
        // PAINTSTRUCT layout: hdc(4), fErase(4), rcPaint(16=4x4), fRestore(4), fIncUpdate(4), rgbReserved(32)
        memset(ptr, 0, 64);
        *(uint32_t*)(ptr + 0) = dcHandle;  // hdc
        // rcPaint = client rect
        RECT rc = {};
        bool erased = !needsErase;
        if (s_desktop) {
            VirtualWindow* win = s_desktop->GetWindow(hwnd);
            if (win) {
                // Use partial update region when present; otherwise expose full
                // client rect for whole-window invalidation.
                if (win->dirtyRectValid && win->dirtyRect.w > 0 && win->dirtyRect.h > 0) {
                    rc.left = win->dirtyRect.x;
                    rc.top = win->dirtyRect.y;
                    rc.right = win->dirtyRect.x + win->dirtyRect.w;
                    rc.bottom = win->dirtyRect.y + win->dirtyRect.h;
                    win->dirtyRect = {0, 0, 0, 0};
                    win->dirtyRectValid = false;
                    win->updateRects.clear();
                } else {
                    rc.left = 0; rc.top = 0;
                    int clientW = 0;
                    int clientH = 0;
                    s_desktop->GetGuestClientSize(*win, clientW, clientH);
                    rc.right = clientW;
                    rc.bottom = clientH;
                }
                win->fullInvalidation = false;
                win->erasePending = false; // BeginPaint erases below
                auto dcIt = Gdi32::s_deviceContexts.find(dcHandle);
                if (dcIt != Gdi32::s_deviceContexts.end()) {
                    // XP's parent DC keeps the parent's visible client area
                    // even when BeginPaint is for a tiny child update.
                    dcIt->second.visRegion.active = !dcIt->second.parentVisRegion.active;
                    dcIt->second.visRegion.left = rc.left;
                    dcIt->second.visRegion.top = rc.top;
                    dcIt->second.visRegion.right = rc.right;
                    dcIt->second.visRegion.bottom = rc.bottom;
                }

                // Send WM_ERASEBKGND to the WndProc (with wParam=hdc).
                // If the app handles it (returns non-zero), skip class-brush erase.
                // If the app passes it to DefWindowProc (returns 0), do class-brush erase.
                // Windows clears the update region's erase flag before sending
                // WM_ERASEBKGND, so a BeginPaint nested inside the erase handler
                // does not erase again. Half-Life's launcher paints from its erase
                // handler with BeginPaint; resending recursed until the stack overflowed.
                static std::set<uint32_t> s_erasingWindows;
                const bool nestedInErase = s_erasingWindows.count(hwnd) != 0;
                uint32_t wndProc = GetWindowProc(hwnd);
                uint32_t eraseResult = (nestedInErase || !needsErase) ? 1 : 0;
                if (wndProc && !nestedInErase && needsErase) {
                    s_erasingWindows.insert(hwnd);
                    eraseResult = guest::call(wndProc, {hwnd, 0x0014, dcHandle, 0});
                    s_erasingWindows.erase(hwnd);
                    LOG_INFO << "[User32] BeginPaint WM_ERASEBKGND result=" << eraseResult << std::endl;
                }

                erased = erased || eraseResult != 0;
                if (eraseResult == 0 && needsErase) {
                    // App didn't handle WM_ERASEBKGND — erase with class brush
                    auto classIt = s_windowToClass.find(hwnd);
                    if (classIt != s_windowToClass.end()) {
                        auto classInfoIt = s_windowClasses.find(classIt->second);
                        if (classInfoIt != s_windowClasses.end()) {
                            uint32_t bgBrush = classInfoIt->second.hbrBackground;
                            if (bgBrush != 0) {
                                uint32_t bgColor = 0;
                                if (bgBrush >= 0xF000 && bgBrush <= 0xF018) {
                                    uint32_t stockIdx = bgBrush - 0xF000;
                                    switch (stockIdx) {
                                        case 0: bgColor = 0xFFFFFF; break;  // WHITE_BRUSH
                                        case 4: bgColor = 0x000000; break;  // BLACK_BRUSH
                                        case 5: bgColor = 0xFFFFFFFF; break; // NULL_BRUSH
                                        default: bgColor = 0xC0C0C0; break;
                                    }
                                } else if (bgBrush > 0 && bgBrush <= 32) {
                                    bgColor = GetSysColor(bgBrush - 1);
                                } else {
                                    auto brushIt = Gdi32::s_brushes.find(bgBrush);
                                    if (brushIt != Gdi32::s_brushes.end())
                                        bgColor = Gdi32::ResolveColor(brushIt->second.color, 0);
                                }
                                if (bgColor != 0xFFFFFFFF) { // not NULL_BRUSH
                                    DrawCmd bgCmd;
                                    bgCmd.type = DrawCmd::RECT;
                                    bgCmd.x = rc.left;
                                    bgCmd.y = rc.top;
                                    bgCmd.w = rc.right - rc.left;
                                    bgCmd.h = rc.bottom - rc.top;
                                    bgCmd.color = bgColor;
                                    s_desktop->AddDrawCmd(hwnd, bgCmd);
                                    erased = true;
                                    LOG_INFO << "[User32] BeginPaint erased background hwnd=" << hwnd
                                             << " color=0x" << std::hex << bgColor << std::dec << std::endl;
                                }
                            }
                        }
                    }
                }
            }
        }
        memcpy(ptr + 8, &rc, sizeof(RECT)); // rcPaint
        *(uint32_t*)(ptr + 4) = erased ? 0 : 1;  // fErase (0=already erased, 1=needs erase)
        *(uint32_t*)(ptr + 24) = 1;          // fRestore = TRUE
        *(uint32_t*)(ptr + 28) = 0;          // fIncUpdate
    }

    return (void*)(uintptr_t)dcHandle;
}

int EndPaint(HWND hWnd, const void* lpPaint) {
    // Commit paint batch: atomically replace win->commands with the batch
    // collected during this BeginPaint→EndPaint cycle, so the render thread
    // sees either all-old or all-new content, never partial.
    if (s_desktop) {
        s_desktop->EndPaintBatch((uint32_t)(uintptr_t)hWnd);
    }
    // Release common paint DCs; private DCs retain their state.
    if (lpPaint) {
        uint8_t* ptr = guest::ptr((uintptr_t)lpPaint);
        if (ptr) {
            uint32_t dcHandle = *(uint32_t*)ptr;
            auto dcIt = Gdi32::s_deviceContexts.find(dcHandle);
            if (dcIt != Gdi32::s_deviceContexts.end()) {
                dcIt->second.visRegion.active = false;
            }
            ReleaseDC(hWnd, (void*)(uintptr_t)dcHandle);
        }
    }
    // Validate window after paint completes — clears needsRepaint that
    // AddDrawCmd may have set during WM_ERASEBKGND/WM_PAINT handlers.
    if (s_desktop) {
        s_desktop->ValidateWindow((uint32_t)(uintptr_t)hWnd);
    }
    return 1;
}

int DrawFocusRect(void* hdc, const void* lprc) {
    LOG_INFO << "[User32] DrawFocusRect hdc=0x" << std::hex << (uintptr_t)hdc << std::dec << std::endl;
    return 1;
}

int ExcludeUpdateRgn(void* hdc, void* hwnd) {
    LOG_INFO << "[User32] ExcludeUpdateRgn hdc=0x" << std::hex << (uintptr_t)hdc << " hwnd=0x" << (uintptr_t)hwnd << std::dec << std::endl;
    return 1;
}

int SetRect(void* lprc, int xLeft, int yTop, int xRight, int yBottom) {
    if (lprc) {
        uint8_t* ptr = guest::ptr((uintptr_t)lprc);
        if (ptr) {
            int32_t* r = (int32_t*)ptr;
            r[0] = xLeft;
            r[1] = yTop;
            r[2] = xRight;
            r[3] = yBottom;
            return 1;
        }
    }
    return 0;
}

int SetRectEmpty(void* lprc) {
    LOG_INFO << "[User32] SetRectEmpty" << std::endl;
    if (lprc) {
        guest::wr32((uintptr_t)lprc + 0, 0);
        guest::wr32((uintptr_t)lprc + 4, 0);
        guest::wr32((uintptr_t)lprc + 8, 0);
        guest::wr32((uintptr_t)lprc + 12, 0);
        return 1;
    }
    return 0;
}

int EqualRect(const void* lprc1, const void* lprc2) {
    if (!lprc1 || !lprc2) return 0;
    LOG_INFO << "[User32] EqualRect" << std::endl;
    for (int i = 0; i < 16; i += 4) {
        if (guest::rd32((uintptr_t)lprc1 + i) != guest::rd32((uintptr_t)lprc2 + i)) {
            return 0;
        }
    }
    return 1;
}

int IsRectEmpty(const void* lprc) {
    if (!lprc) return 1;
    int l = (int)guest::rd32((uintptr_t)lprc + 0);
    int t = (int)guest::rd32((uintptr_t)lprc + 4);
    int r = (int)guest::rd32((uintptr_t)lprc + 8);
    int b = (int)guest::rd32((uintptr_t)lprc + 12);
    return (r <= l || b <= t) ? 1 : 0;
}

int UnionRect(void* lprcDst, const void* lprcSrc1, const void* lprcSrc2) {
    if (!lprcDst) return 0;
    auto rd = [&](const void* p, int o) { return (int)guest::rd32((uintptr_t)p + o); };
    auto isZero = [&](const void* p) { return p && rd(p,0)==0 && rd(p,4)==0 && rd(p,8)==0 && rd(p,12)==0; };
    int l1 = lprcSrc1 ? rd(lprcSrc1,0) : 0, t1 = lprcSrc1 ? rd(lprcSrc1,4) : 0;
    int r1 = lprcSrc1 ? rd(lprcSrc1,8) : 0, b1 = lprcSrc1 ? rd(lprcSrc1,12) : 0;
    int l2 = lprcSrc2 ? rd(lprcSrc2,0) : 0, t2 = lprcSrc2 ? rd(lprcSrc2,4) : 0;
    int r2 = lprcSrc2 ? rd(lprcSrc2,8) : 0, b2 = lprcSrc2 ? rd(lprcSrc2,12) : 0;
    bool e1 = isZero(lprcSrc1), e2 = isZero(lprcSrc2);
    int l, t, r, b;
    if (e1 && e2) { l = t = r = b = 0; }
    else if (e1) { l = l2; t = t2; r = r2; b = b2; }
    else if (e2) { l = l1; t = t1; r = r1; b = b1; }
    else { l = std::min(l1,l2); t = std::min(t1,t2); r = std::max(r1,r2); b = std::max(b1,b2); }
    guest::wr32((uintptr_t)lprcDst + 0, (uint32_t)l);
    guest::wr32((uintptr_t)lprcDst + 4, (uint32_t)t);
    guest::wr32((uintptr_t)lprcDst + 8, (uint32_t)r);
    guest::wr32((uintptr_t)lprcDst + 12, (uint32_t)b);
    return (r > l && b > t) ? 1 : 0;
}

// SubtractRect: src1 minus src2, which only shrinks src1 when src2 covers it along a
// whole side; returns FALSE (and an empty rectangle) when nothing is left.
int SubtractRect(void* lprcDst, const void* lprcSrc1, const void* lprcSrc2) {
    if (!lprcDst || !lprcSrc1 || !lprcSrc2) return 0;
    auto rd = [&](const void* p, int o) { return (int)guest::rd32((uintptr_t)p + o); };
    auto put = [&](int l, int t, int r, int b) {
        guest::wr32((uintptr_t)lprcDst + 0, (uint32_t)l);
        guest::wr32((uintptr_t)lprcDst + 4, (uint32_t)t);
        guest::wr32((uintptr_t)lprcDst + 8, (uint32_t)r);
        guest::wr32((uintptr_t)lprcDst + 12, (uint32_t)b);
    };
    int l = rd(lprcSrc1, 0), t = rd(lprcSrc1, 4), r = rd(lprcSrc1, 8), b = rd(lprcSrc1, 12);
    const int l2 = rd(lprcSrc2, 0), t2 = rd(lprcSrc2, 4), r2 = rd(lprcSrc2, 8), b2 = rd(lprcSrc2, 12);
    if (r <= l || b <= t) { put(0, 0, 0, 0); return 0; }
    const int il = std::max(l, l2), it = std::max(t, t2), ir = std::min(r, r2), ib = std::min(b, b2);
    if (il >= ir || it >= ib) { put(l, t, r, b); return 1; }  // no overlap
    if (il == l && it == t && ir == r && ib == b) { put(0, 0, 0, 0); return 0; }
    if (it == t && ib == b) {
        if (il == l) l = ir;
        else if (ir == r) r = il;
    } else if (il == l && ir == r) {
        if (it == t) t = ib;
        else if (ib == b) b = it;
    }
    put(l, t, r, b);
    return 1;
}

int IntersectRect(void* lprcDst, const void* lprcSrc1, const void* lprcSrc2) {
    if (lprcDst && lprcSrc1 && lprcSrc2) {
        int l1 = (int)guest::rd32((uintptr_t)lprcSrc1 + 0);
        int t1 = (int)guest::rd32((uintptr_t)lprcSrc1 + 4);
        int r1 = (int)guest::rd32((uintptr_t)lprcSrc1 + 8);
        int b1 = (int)guest::rd32((uintptr_t)lprcSrc1 + 12);

        int l2 = (int)guest::rd32((uintptr_t)lprcSrc2 + 0);
        int t2 = (int)guest::rd32((uintptr_t)lprcSrc2 + 4);
        int r2 = (int)guest::rd32((uintptr_t)lprcSrc2 + 8);
        int b2 = (int)guest::rd32((uintptr_t)lprcSrc2 + 12);

        int l = std::max(l1, l2);
        int t = std::max(t1, t2);
        int r = std::min(r1, r2);
        int b = std::min(b1, b2);

        if (l < r && t < b) {
            guest::wr32((uintptr_t)lprcDst + 0, (uint32_t)l);
            guest::wr32((uintptr_t)lprcDst + 4, (uint32_t)t);
            guest::wr32((uintptr_t)lprcDst + 8, (uint32_t)r);
            guest::wr32((uintptr_t)lprcDst + 12, (uint32_t)b);
            return 1;
        }
        guest::wr32((uintptr_t)lprcDst + 0, 0);
        guest::wr32((uintptr_t)lprcDst + 4, 0);
        guest::wr32((uintptr_t)lprcDst + 8, 0);
        guest::wr32((uintptr_t)lprcDst + 12, 0);
    }
    return 0;
}

int OffsetRect(void* lprc, int dx, int dy) {
    if (lprc) {
        uint32_t left = guest::rd32((uintptr_t)lprc + 0);
        uint32_t top = guest::rd32((uintptr_t)lprc + 4);
        uint32_t right = guest::rd32((uintptr_t)lprc + 8);
        uint32_t bottom = guest::rd32((uintptr_t)lprc + 12);
        guest::wr32((uintptr_t)lprc + 0, left + dx);
        guest::wr32((uintptr_t)lprc + 4, top + dy);
        guest::wr32((uintptr_t)lprc + 8, right + dx);
        guest::wr32((uintptr_t)lprc + 12, bottom + dy);
    }
    return 1;
}

int InflateRect(void* lprc, int dx, int dy) {
    if (lprc) {
        int l = (int)guest::rd32((uintptr_t)lprc + 0);
        int t = (int)guest::rd32((uintptr_t)lprc + 4);
        int r = (int)guest::rd32((uintptr_t)lprc + 8);
        int b = (int)guest::rd32((uintptr_t)lprc + 12);
        guest::wr32((uintptr_t)lprc + 0, (uint32_t)(l - dx));
        guest::wr32((uintptr_t)lprc + 4, (uint32_t)(t - dy));
        guest::wr32((uintptr_t)lprc + 8, (uint32_t)(r + dx));
        guest::wr32((uintptr_t)lprc + 12, (uint32_t)(b + dy));
        return 1;
    }
    return 0;
}

int CopyRect(void* lprcDst, const void* lprcSrc) {
    if (lprcDst && lprcSrc) {
        for (int i = 0; i < 16; i += 4) {
            guest::wr32((uintptr_t)lprcDst + i, guest::rd32((uintptr_t)lprcSrc + i));
        }
        return 1;
    }
    return 0;
}

int PtInRect(const void* lprc, int32_t x, int32_t y) {
    if (lprc) {
        int l = (int)guest::rd32((uintptr_t)lprc + 0);
        int t = (int)guest::rd32((uintptr_t)lprc + 4);
        int r = (int)guest::rd32((uintptr_t)lprc + 8);
        int b = (int)guest::rd32((uintptr_t)lprc + 12);
        return (x >= l && x < r && y >= t && y < b);
    }
    return 0;
}

static bool s_clientAnchorValid = false;
static uint32_t s_clientAnchorHwnd = 0;
static int s_clientAnchorX = 0;
static int s_clientAnchorY = 0;
static int s_screenAnchorX = 0;
static int s_screenAnchorY = 0;

bool MapRecentClientAnchor(uint32_t hwnd, int screenX, int screenY,
                                      int& clientX, int& clientY) {
    if (!s_clientAnchorValid || hwnd != s_clientAnchorHwnd) return false;
    clientX = s_clientAnchorX + (screenX - s_screenAnchorX);
    clientY = s_clientAnchorY + (screenY - s_screenAnchorY);
    return true;
}

// Client point of hwnd -> guest screen coordinates (host-side ClientToScreen).
bool ClientPointToScreen(uint32_t handle, int& x, int& y) {
    int ox = 0, oy = 0;
    if (!ClientOriginOnScreen(handle, ox, oy)) return false;
    x += ox;
    y += oy;
    return true;
}

int ClientToScreen(void* hWnd, void* lpPoint) {
    if (!lpPoint || !s_desktop) return 0;

    uint32_t handle = (uint32_t)(uintptr_t)hWnd;

    // Read the client coordinates from guest memory
    int32_t x = guest::rd32((uintptr_t)lpPoint);
    int32_t y = guest::rd32((uintptr_t)lpPoint + 4);

    int screenX = x;
    int screenY = y;
    if (!ClientPointToScreen(handle, screenX, screenY)) return 0;

    s_clientAnchorValid = true;
    s_clientAnchorHwnd = handle;
    s_clientAnchorX = x;
    s_clientAnchorY = y;
    s_screenAnchorX = screenX;
    s_screenAnchorY = screenY;
    
    // Write back the screen coordinates
    guest::wr32((uintptr_t)lpPoint, (uint32_t)screenX);
    guest::wr32((uintptr_t)lpPoint + 4, (uint32_t)screenY);
    
    return 1;
}

int ScreenToClient(void* hWnd, POINT* lpPoint) {
    if (!lpPoint || !s_desktop) return 0;
    
    uint32_t handle = (uint32_t)(uintptr_t)hWnd;
    VirtualWindow* win = s_desktop->GetWindow(handle);
    if (!win) return 0;
    
    // Read the screen coordinates from guest memory
    int32_t x = guest::rd32((uintptr_t)lpPoint);
    int32_t y = guest::rd32((uintptr_t)lpPoint + 4);

    int ox = 0, oy = 0;
    ClientOriginOnScreen(handle, ox, oy);
    int clientX = x - ox;
    int clientY = y - oy;
    
    // Write back the client coordinates
    guest::wr32((uintptr_t)lpPoint, (uint32_t)clientX);
    guest::wr32((uintptr_t)lpPoint + 4, (uint32_t)clientY);
    
    return 1;
}

int MapWindowPoints(void* hWndFrom, void* hWndTo, void* lpPoints, uint32_t cPoints) {
    if (!lpPoints || !s_desktop) return 0;
    
    POINT* pts = (POINT*)guest::ptr((uintptr_t)lpPoints);
    if (!pts) return 0;

    auto getClientOrigin = [&](uint32_t hwnd, int& ox, int& oy) {
        ox = oy = 0;
        if (hwnd == 0 || hwnd == 0x10001 || hwnd == 0xFFF1) return;
        ClientOriginOnScreen(hwnd, ox, oy);
    };

    int fromX = 0, fromY = 0;
    int toX = 0, toY = 0;
    
    getClientOrigin((uint32_t)(uintptr_t)hWndFrom, fromX, fromY);
    getClientOrigin((uint32_t)(uintptr_t)hWndTo, toX, toY);

    for (uint32_t i = 0; i < cPoints; i++) {
        int32_t x = guest::rd32((uintptr_t)lpPoints + i * 8);
        int32_t y = guest::rd32((uintptr_t)lpPoints + i * 8 + 4);
        
        // Map: ClientToScreen(From) then ScreenToClient(To)
        x = x + fromX - toX;
        y = y + fromY - toY;
        
        guest::wr32((uintptr_t)lpPoints + i * 8, (uint32_t)x);
        guest::wr32((uintptr_t)lpPoints + i * 8 + 4, (uint32_t)y);
    }

    return (int)(((fromY - toY) << 16) | ((fromX - toX) & 0xFFFF));
}

using Gdi32::ResolveToNearestIndex;

int FillRect(void* hDC, const void* lprc, void* hbr) {
    if (!lprc || !s_desktop) return 0;
    
    // Read RECT structure (left, top, right, bottom)
    GuestPtr<int32_t> rect((uint32_t)(uintptr_t)lprc);
    int32_t left = rect[0];
    int32_t top = rect[1];
    int32_t right = rect[2];
    int32_t bottom = rect[3];
    
    // Lookup DC to get the actual window handle
    uint32_t dcHandle = (uint32_t)(uintptr_t)hDC;
    // The rectangle is logical. VCL paints each TLabel with the form's DC moved
    // by SetWindowOrgEx; filled at the untransformed (0,0), a label's background
    // missed it and its old caption stayed under the new one.
    Gdi32::LogicalPointToDevice(dcHandle, left, top);
    Gdi32::LogicalPointToDevice(dcHandle, right, bottom);
    if (left > right) std::swap(left, right);
    if (top > bottom) std::swap(top, bottom);
    uint32_t hwnd = 0;
    
    auto it = Gdi32::s_deviceContexts.find(dcHandle);
    if (it == Gdi32::s_deviceContexts.end()) return 0; // FillRect fails on an invalid DC
    hwnd = it->second.targetWindow;
    
    // Create fill command
    DrawCmd cmd;
    cmd.type = DrawCmd::RECT;
    cmd.x = left;
    cmd.y = top;
    cmd.w = right - left;
    cmd.h = bottom - top;
    
    // Get color from brush handle (NULL brush means the DC's currently selected brush)
    uint32_t brushHandle = (uint32_t)(uintptr_t)hbr;
    if (!brushHandle && it != Gdi32::s_deviceContexts.end()) {
        brushHandle = it->second.selectedBrush;
    }
    uint32_t color = 0;
    
    // GetStockObject returns handles as 0xF000 + index
    uint32_t stockIndex = (brushHandle >= 0xF000 && brushHandle <= 0xF018) ? (brushHandle - 0xF000) : brushHandle;
    bool isStockBrush = (stockIndex <= 24 && (brushHandle >= 0xF000 || brushHandle <= 24));

    if (isStockBrush) {
        // Stock brushes
        switch(stockIndex) {
            case 0: color = 0xFFFFFF; break; // WHITE_BRUSH
            case 1: color = 0xC0C0C0; break; // LTGRAY_BRUSH
            case 2: color = 0x808080; break; // GRAY_BRUSH
            case 3: color = 0x404040; break; // DKGRAY_BRUSH
            case 4: color = 0x000000; break; // BLACK_BRUSH
            case 5: color = 0xFFFFFFFF; break; // NULL_BRUSH (no fill)
            default: color = 0xC0C0C0; break;
        }
    } else {
        auto brushIt = Gdi32::s_brushes.find(brushHandle);
        if (brushIt != Gdi32::s_brushes.end()) {
            color = brushIt->second.color;
        } else {
            LOG_INFO << "[FillRect] Unknown brush handle 0x" << std::hex << brushHandle << std::dec
                     << ", defaulting to BTNFACE gray" << std::endl;
            color = 0xC0C0C0;
        }
    }

    if (color == 0xFFFFFFFF) {
        // NULL_BRUSH means "don't fill".
        return 1;
    }

    // Brushes made from PALETTEINDEX/PALETTERGB keep the flag byte in their
    // COLORREF; the renderer reads only the low 24 bits, so 0x0100000E drew
    // as near-black (Flying Windows' logos all vanished).
    const uint32_t brushColor = color;
    color = Gdi32::ResolveColor(color, it != Gdi32::s_deviceContexts.end() ? it->second.selectedPalette : 0);

    uint8_t r = color & 0xFF;
    uint8_t g = (color >> 8) & 0xFF;
    uint8_t b = (color >> 16) & 0xFF;

    // Check if drawing to a DirectDraw surface
    if (it != Gdi32::s_deviceContexts.end() && it->second.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(it->second.ddrawSurfaceAddr);
        if (surface) {
            uint32_t pixelsAddr = surface->guestBufferAddr;
            if (pixelsAddr) {
                uint8_t* pixels = guest::ptr(pixelsAddr);
                if (pixels) {
                    for (int y = top; y < bottom; y++) {
                        for (int x = left; x < right; x++) {
                            if (x >= 0 && (uint32_t)x < surface->width && y >= 0 && (uint32_t)y < surface->height) {
                                if (surface->bpp == 16) {
                                    uint16_t c16 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
                                    *(uint16_t*)(pixels + (y * surface->pitch + x * 2)) = c16;
                                } else if (surface->bpp == 32) {
                                    uint8_t* p = pixels + (y * surface->pitch + x * 4);
                                    p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
                                } else if (surface->bpp == 8) {
                                    uint8_t index = ResolveToNearestIndex(color, surface->paletteAddr);
                                    pixels[y * surface->pitch + x] = index;
                                }
                            }
                        }
                    }
                    surface->MarkDirty();
                    // Ensure the primary DirectDraw surface is also marked dirty for presentation
                    uint32_t primaryAddr = DDraw::DDrawSurfaceInternal::GetPrimarySurface();
                    if (primaryAddr != 0) {
                        auto primary = DDraw::DDrawSurfaceInternal::GetSurface(primaryAddr);
                        if (primary) {
                            primary->MarkDirty();
                        }
                    }
                }
            }
        }
        return 1;
    }

    if (it != Gdi32::s_deviceContexts.end() && it->second.selectedBitmap != 0) {
        auto bmpIt = Gdi32::s_bitmaps.find(it->second.selectedBitmap);
        if (bmpIt != Gdi32::s_bitmaps.end()) {
            Gdi32::GdiBitmap& bmp = bmpIt->second;
            int pitch = (bmp.guestBitsAddr != 0) ? (int)bmp.DibPitch() : (bmp.width * (bmp.bpp / 8));
            const Gdi32::GdiBrush* patBrush = nullptr;
            if (!isStockBrush) {
                auto brIt = Gdi32::s_brushes.find(brushHandle);
                if (brIt != Gdi32::s_brushes.end() && brIt->second.style == 3 && !brIt->second.patternPixels.empty()) {
                    patBrush = &brIt->second;
                }
            }
            uint32_t rgb = (b << 16) | (g << 8) | r;
            uint8_t paletteFill = (bmp.bpp == 8) ? (uint8_t)Gdi32::GetNearestPaletteIndex((void*)(uintptr_t)it->second.selectedPalette, rgb) : 0;
            if (bmp.bpp == 8) {
                uint32_t index = 0, resolved = 0;
                if (Gdi32::DibColorToIndex(bmp.handle, dcHandle, brushColor, index, resolved))
                    paletteFill = (uint8_t)index;
            }
            for (int y = top; y < bottom; y++) {
                if (y < 0 || y >= bmp.height) continue;
                uint8_t* row = nullptr;
                if (bmp.guestBitsAddr != 0) {
                    uint32_t yCoord = bmp.topDown ? y : (bmp.height - 1 - y);
                    row = guest::ptr(bmp.guestBitsAddr + yCoord * pitch);
                } else if (!bmp.pixels.empty() && pitch > 0 && (size_t)(y + 1) * pitch <= bmp.pixels.size()) {
                    row = bmp.pixels.data() + y * pitch;
                }
                if (!row) continue;
                for (int x = left; x < right; x++) {
                    if (x < 0 || x >= bmp.width) continue;
                    uint8_t pr = r, pg = g, pb = b;
                    if (patBrush && patBrush->patternW > 0 && patBrush->patternH > 0) {
                        int sx = x % patBrush->patternW;
                        int sy = y % patBrush->patternH;
                        const uint8_t* sp = &patBrush->patternPixels[(sy * patBrush->patternW + sx) * 4];
                        pb = sp[0]; pg = sp[1]; pr = sp[2]; // host DDB pixels are B,G,R,A
                    }
                    if (bmp.bpp == 32) {
                        uint8_t* p = row + x * 4;
                        p[0] = pb; p[1] = pg; p[2] = pr;
                        p[3] = (bmp.guestBitsAddr != 0) ? 0 : 255;
                    } else if (bmp.bpp == 24) {
                        uint8_t* p = row + x * 3;
                        p[0] = pb; p[1] = pg; p[2] = pr;
                    } else if (bmp.bpp == 16) {
                        *(uint16_t*)(row + x * 2) = ((pr >> 3) << 11) | ((pg >> 2) << 5) | (pb >> 3);
                    } else if (bmp.bpp == 8) {
                        uint32_t index = paletteFill, resolved = 0;
                        if (patBrush) {
                            const uint32_t patternColor = (pb << 16) | (pg << 8) | pr;
                            if (!Gdi32::DibColorToIndex(bmp.handle, dcHandle, patternColor, index, resolved))
                                index = Gdi32::GetNearestPaletteIndex((void*)(uintptr_t)it->second.selectedPalette, patternColor);
                        }
                        row[x] = (uint8_t)index;
                    }
                }
            }
        }
        return 1;
    }

    if (s_desktop) {
        // When DDraw is active, don't let GDI FillRect overwrite the DDraw framebuffer for the main window.
        // If the window is a child or dialog (hwnd != DDraw::CooperativeWindow()), we MUST allow GDI FillRect to draw it!
        if (!it->second.isWindowDC && DDraw::s_ddrawBackend != DDraw::RenderBackend::None && DDraw::CooperativeWindow() != 0 && hwnd == DDraw::CooperativeWindow()) {
            return 1;
        }
        const int w = right - left, h = bottom - top;
        if (w > 0 && h > 0 && (int64_t)w * h <= (1 << 24) &&
            s_desktop->HasGdiAccum(hwnd, it->second.isWindowDC)) {
            const uint8_t r = color & 0xFF, g = (color >> 8) & 0xFF, b = (color >> 16) & 0xFF;
            std::vector<uint8_t> fill((size_t)w * h * 4);
            for (size_t i = 0; i < fill.size(); i += 4) {
                fill[i] = b; fill[i + 1] = g; fill[i + 2] = r; fill[i + 3] = 255;
            }
            s_desktop->DropTextUnder(hwnd, left, top, w, h, it->second.isWindowDC);
            s_desktop->BlitToGdiAccum(hwnd, fill.data(), left, top, w, h, it->second.isWindowDC);
            return 1;
        }
        DrawCmd cmd;
        cmd.type = DrawCmd::RECT;
        cmd.x = left;
        cmd.y = top;
        cmd.w = right - left;
        cmd.h = bottom - top;
        cmd.color = color;
        LOG_INFO << "[FillRect] GDI DrawCmd RECT hwnd=" << hwnd
                 << " rect=(" << left << "," << top << "," << (right-left) << "x" << (bottom-top) << ")"
                 << " color=0x" << std::hex << color << std::dec << std::endl;
        s_desktop->AddDrawCmd(hwnd, cmd, it->second.isWindowDC);
    }
    return 1; // Success
}

int FrameRect(void* hDC, const void* lprc, void* hbr) {
    if (!lprc) return 0;

    GuestPtr<int32_t> rect((uint32_t)(uintptr_t)lprc);
    int32_t left = rect[0];
    int32_t top = rect[1];
    int32_t right = rect[2];
    int32_t bottom = rect[3];

    // MyFillRect reads its RECT through a guest pointer, so the edges need guest memory.
    uint32_t guestEdge = guest::alloc(16);
    int32_t* edge = guestEdge ? (int32_t*)guest::ptr(guestEdge) : nullptr;
    if (!edge) return 0;
    auto fillEdge = [&](int32_t l, int32_t t, int32_t r, int32_t b) {
        edge[0] = l; edge[1] = t; edge[2] = r; edge[3] = b;
        FillRect(hDC, (const void*)(uintptr_t)guestEdge, hbr);
    };
    fillEdge(left, top, right, top + 1);
    fillEdge(left, bottom - 1, right, bottom);
    fillEdge(left, top, left + 1, bottom);
    fillEdge(right - 1, top, right, bottom);

    return 1;
}

int InvertRect(void* hDC, const void* lprc) { return 1; }

int SetMessageQueue(int cMessagesMax) {
    // In Win16/early Win32, this allocated space for the message queue
    // Default was 8 messages, apps commonly requested more (e.g., 96)
    // Returns TRUE if successful, FALSE if not enough memory
    LOG_INFO << "[User32] SetMessageQueue(" << cMessagesMax << ")" << std::endl;
    return 1; // Always succeed - our queue isn't size-limited
}

int LockWindowUpdate(void* hWndLock) {
    LOG_INFO << "[User32] LockWindowUpdate(hWndLock=0x" << std::hex << (uint32_t)(uintptr_t)hWndLock << std::dec << ")" << std::endl;
    return 1;
}
} // namespace User32
