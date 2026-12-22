// Description: Window lifecycle, state, and query methods (ctor, dtor, CreateVirtualWindow, AddDrawCmd, CloseWindow, GetWindow, SetWindowRect, SetFullscreen, SetResolution, CycleTopLevelWindow, ResolveTopLevelWindow, etc.)
#include "user32_internal.hpp"
#ifdef _WIN32
#include "host/host_platform.h"
#endif
#include "../Common/FontPath.h"
#include "gdi32/Rop2.h"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <cstring>
#include <vector>
#include <functional>
#include <chrono>
#include <cstring>
#ifndef _WIN32
#include <unistd.h>
#endif

// ============================================================

#include <iostream>
#include <algorithm>
#include <utility>
#include <cstring>
#include <filesystem>
#include <sstream>

#include "user32_internal.hpp"


namespace User32 {
Desktop::Desktop(int screenWidth, int screenHeight)
    : m_screenWidth(screenWidth), m_screenHeight(screenHeight) {
  // Default min window to initial size (can be overridden by config)
  m_minWindowWidth = screenWidth;
  m_minWindowHeight = screenHeight;
  lastCursorActivityTick = SDL_GetTicks();

  if (!TTF_WasInit() && TTF_Init() == -1) {
    LOG_ERROR << "[Desktop] Failed init TTF: " << SDL_GetError() << std::endl;
  } else {
    const std::string& fontPath = FindSystemFontPath();
    if (!fontPath.empty()) {
        s_font = TTF_OpenFont(fontPath.c_str(), 14);
        if (s_font) {
            LOG_INFO << "[Desktop] Successfully loaded font from: " << fontPath << std::endl;
        }
    }

    if (!s_font)
      LOG_ERROR << "[Desktop] Failed to load any font! Text rendering will be disabled." << std::endl;
  }
}

TTF_Font* Desktop::GetScaledUiFont(float scale) const {
  if (!s_font || scale <= 1.01f) return s_font;
  const int targetPx = std::max(14, (int)lroundf(14.0f * scale));
  static TTF_Font* s_scaledUiFont = nullptr;
  static int s_scaledUiFontPx = 0;
  if (!s_scaledUiFont || s_scaledUiFontPx != targetPx) {
    const std::string& fontPath = FindSystemFontPath();
    if (!fontPath.empty()) {
      TTF_Font* f = TTF_OpenFont(fontPath.c_str(), targetPx);
      if (f) {
        if (s_scaledUiFont) TTF_CloseFont(s_scaledUiFont);
        s_scaledUiFont = f;
        s_scaledUiFontPx = targetPx;
      }
    }
  }
  return s_scaledUiFont ? s_scaledUiFont : s_font;
}

Desktop::~Desktop() {
  if (s_font)
    TTF_CloseFont(s_font);
  s_font = nullptr;
  
#ifdef _WIN32
  if (m_pipe != FL_IPC_INVALID) {
      OnPipeClosed(m_pipe);
      fl_host_close_handle(m_pipe);
      m_pipe = FL_IPC_INVALID;
  }
#else
  if (m_pipe != FL_IPC_INVALID) {
      OnPipeClosed(m_pipe);
      close(m_pipe);
      m_pipe = FL_IPC_INVALID;
  }
#endif
}

uint32_t Desktop::CreateVirtualWindow(const std::string &title, int x, int y,
                                      int w, int h, uint32_t parentHandle,
                                      uint32_t controlId, uint32_t style, uint32_t extStyle,
                                      const std::string& className) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);

  const int CW_USEDEFAULT_VALUE = (int)0x80000000;

  VirtualWindow win;
  win.handle = m_forcedNextHandle ? m_forcedNextHandle : nextHandle++;
  m_forcedNextHandle = 0;
  win.title = title;
  win.rect = {x, y, w, h};
  const bool hasWsVisible = (style & 0x10000000) != 0;
  const bool isZeroSize =
      win.rect.w <= 0 && win.rect.w != CW_USEDEFAULT_VALUE &&
      win.rect.h <= 0 && win.rect.h != CW_USEDEFAULT_VALUE;
  // A window parked entirely off-screen is hidden on purpose, e.g. MacroMix's
  // 1x1 'WorldCupFever' timer window at (-1000,-1000) in Director 4 projectors.
  const bool isOffScreen =
      win.rect.x != CW_USEDEFAULT_VALUE && win.rect.y != CW_USEDEFAULT_VALUE &&
      win.rect.w != CW_USEDEFAULT_VALUE && win.rect.h != CW_USEDEFAULT_VALUE &&
      ((win.rect.x < 0 && win.rect.x + win.rect.w <= 0) ||
       (win.rect.y < 0 && win.rect.y + win.rect.h <= 0));
  const bool isHiddenHelperTopLevel =
      parentHandle == 0 && !hasWsVisible && (isZeroSize || isOffScreen);
  // Visible application-owner windows can also deliberately have no area
  // (for example Delphi's TApplication). WS_VISIBLE must not give them a
  // default-sized surface behind the application's real form.
  const bool isZeroSizeTopLevel = parentHandle == 0 && isZeroSize;
  // Many games create their real top-level window without WS_VISIBLE and rely on later
  // ShowWindow/SetWindowPos/fullscreen setup. Only obvious 0x0 or off-screen
  // helper/message windows should start hidden.
  win.visible = hasWsVisible || !isHiddenHelperTopLevel;
  win.enabled = (style & 0x08000000u) == 0;
  win.parentHandle = parentHandle;
  win.controlId = controlId;
  // A top-level overlapped window always gets a caption at creation (CreateWindowEx
  // refines this after HCBT_CREATEWND; ClassicNc::CreationStyle).
  win.style = (parentHandle == 0 && !(style & (ClassicNc::kWsChild | ClassicNc::kWsPopup)))
                  ? (style | ClassicNc::kWsCaption) : style;
  win.extStyle = extStyle;
  win.className = className;
  if (GetInstance()) {
    win.ownerThreadId = guest::on_other_thread() ? 0 : GetCurrentThreadId();
  }

  // Logic common to both Local and Remote (to maintain state)
  // Size defaults + fullscreen override run for all parentless windows,
  // even those created without WS_VISIBLE (many apps create hidden then
  // ShowWindow). Only visibility itself is gated on WS_VISIBLE.
  if (parentHandle == 0 && !isHiddenHelperTopLevel && !isZeroSizeTopLevel) {
    if (win.rect.w <= 0) win.rect.w = 640;
    if (win.rect.h <= 0) win.rect.h = 480;

    if (win.rect.x == CW_USEDEFAULT_VALUE || win.rect.x == -1 ||
        (win.rect.x < 0 && win.rect.x >= -1000 && parentHandle == 0)) {
      win.rect.x = (m_screenWidth - win.rect.w) / 2;
    }
    if (win.rect.y == CW_USEDEFAULT_VALUE || win.rect.y == -1 ||
        (win.rect.y < 0 && win.rect.y >= -1000 && parentHandle == 0)) {
      win.rect.y = (m_screenHeight - win.rect.h) / 2;
    }

    if (win.rect.x == (m_screenWidth - win.rect.w) / 2 && win.rect.y == (m_screenHeight - win.rect.h) / 2) {
      // Add a slight cascade only if not explicitly centering? 
      // Actually, if they pass -1 -1 they WANT centering.
      // If it's USEDEFAULT, maybe cascade.
      if (win.rect.x == CW_USEDEFAULT_VALUE) {
        int offset = (int)windows.size() * 30;
        win.rect.x += offset;
        win.rect.y += offset;
      }
    }

    // Game-specific override: force the first top-level window fullscreen.
    if (GetInstance()) {
      const auto& settings = GetInstance()->GetGameSettings();
      const bool skipLockedConsole = settings.forceTopLevelFullscreenLock &&
                                     win.className == "ConsoleWindowClass";
      if (settings.forceTopLevelFullscreen && !skipLockedConsole) {
        bool hasExistingTopLevel = false;
        for (const auto& existing : windows) {
          if (existing.parentHandle == 0 && existing.visible &&
              existing.rect.w >= 100 && existing.rect.h >= 100) {
            hasExistingTopLevel = true;
            break;
          }
        }
        if (!hasExistingTopLevel) {
          // Only apply fullscreen override to reasonably-sized windows (likely the main game window).
          // Skip for small windows like dialogs and message boxes.
          // Allow smaller legacy GDI game windows like Arkanoid (262x275).
          // 0x0 hidden helper windows are already filtered above.
          const int MIN_GAME_WIDTH = 100;
          const int MIN_GAME_HEIGHT = 100;
          
          if (win.rect.w >= MIN_GAME_WIDTH && win.rect.h >= MIN_GAME_HEIGHT) {
            // Set a display override so we render at full screen size,
            // but keep win.rect at the game's original size so BitBlt/GDI
            // draw into a correctly-sized framebuffer.
            win.fullscreen = true;
            win.hostFullscreenOverride = true;
            win.displayOverride = {0, 0, m_screenWidth, m_screenHeight};
            LOG_INFO << "[Desktop] Applied game override: forcing first top-level window fullscreen (game size: "
                     << win.rect.w << "x" << win.rect.h << " -> display: "
                     << m_screenWidth << "x" << m_screenHeight << ")" << std::endl;
          }
        }
      }
    }
    ApplyGuestModeFullscreen(win);
  } else {
    // Parent window children tracking. Non-child windows created via
    // CreateWindowExA/W with a parent (owner) already have effectiveParent=0
    // set by the caller, so they never reach here. Direct CreateVirtualWindow
    // callers (ComDlg32, Dialog.cpp, ComCtl32) always pass parentHandle for
    // real child controls — add them regardless of WS_CHILD style.
    for (auto &parent : windows) {
      if (parent.handle == parentHandle) {
        // Windows inserts new child windows at the bottom of the parent's Z-order.
        parent.children.insert(parent.children.begin(), win.handle);
        break;
      }
    }
  }

  // Post startup WM_COMMAND if the game needs one (e.g. "Full Screen" menu item)
  // to switch from GDI mode to DirectDraw.  This is independent of the fullscreen
  // override — the game needs the command whether fullscreen or not.
  if (parentHandle == 0 && !isHiddenHelperTopLevel && GetInstance()) {
      const auto& settings = GetInstance()->GetGameSettings();
      if (settings.startupWmCommand != 0) {
          PushMessage(win.handle, 0x0111, settings.startupWmCommand, 0);
          LOG_INFO << "[Desktop] Pushed startup WM_COMMAND id=" << settings.startupWmCommand << std::endl;
      }
  }

  // Hidden helper/message windows should preserve guest-requested 0x0 geometry.
  if (!isHiddenHelperTopLevel && !isZeroSizeTopLevel) {
    // Safety clamp (reduced from 100 to 5 to avoid control misalignment)
    if (win.rect.w <= 0) win.rect.w = 5;
    if (win.rect.h <= 0) win.rect.h = 5;
  }
  
  // Store locally (non-topmost top-level windows go below any WS_EX_TOPMOST ones).
  if (parentHandle == 0 && !(win.extStyle & 0x00000008u)) {
    size_t insertPos = windows.size();
    for (size_t i = 0; i < windows.size(); ++i) {
      if (windows[i].parentHandle == 0 && (windows[i].extStyle & 0x00000008u)) {
        insertPos = i;
        break;
      }
    }
    windows.insert(windows.begin() + (ptrdiff_t)insertPos, win);
  } else {
    windows.push_back(win);
  }
  KeepLockedFullscreenOnTop();

  if (m_isRemote) {
      CreateWinReq req;
      req.handle = win.handle;
      req.x = win.rect.x; req.y = win.rect.y; req.w = win.rect.w; req.h = win.rect.h;
      req.parentHandle = parentHandle;
      req.controlId = controlId;
      req.style = style;
      req.extStyle = extStyle;
      strncpy(req.title, title.c_str(), 63); req.title[63] = 0;
      strncpy(req.className, className.c_str(), 63); req.className[63] = 0;
      
      PacketHeader header = {DesktopOp::CreateWindow, sizeof(req)};
      uint8_t buffer[sizeof(header) + sizeof(req)];
      std::memcpy(buffer, &header, sizeof(header));
      std::memcpy(buffer + sizeof(header), &req, sizeof(req));
      SendPacket(m_pipe, buffer, sizeof(buffer));
  }

  if (parentHandle == 0 && !isHiddenHelperTopLevel)
    FollowGuestCaption(win.handle, title);

  LOG_INFO << "[Desktop] Created window '" << title
            << "' handle=" << win.handle << " parent=" << parentHandle
            << " class='" << className << "'"
            << " at (" << win.rect.x << "," << win.rect.y << ") size "
            << win.rect.w << "x" << win.rect.h << " style=0x" << std::hex << win.style << std::dec
            << " [Open: " << windows.size()
            << "]" << std::endl;

  return win.handle;
}

void Desktop::AddDrawCmd(uint32_t handle, const DrawCmd &cmd, bool nonClient) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);

  if (m_isRemote) {
      DrawCmdReq req = {};
      req.handle = handle;
      req.type = (uint8_t)cmd.type;
      req.x = cmd.x; req.y = cmd.y; req.w = cmd.w; req.h = cmd.h;
      req.color = cmd.color;
      req.textLen = (uint32_t)cmd.text.size();
      req.bitmapWidth = cmd.bitmapWidth;
      req.bitmapHeight = cmd.bitmapHeight;
      req.bitmapLen = (uint32_t)cmd.bitmapData.size();
      req.fontHeight = cmd.fontHeight;
      req.overlay = cmd.overlay ? 1 : 0;
      req.nonClient = nonClient ? 1 : 0;
      SendRemote(DesktopOp::AddDrawCmd, &req, sizeof(req),
                 cmd.text.data(), cmd.text.size(),
                 cmd.bitmapData.data(), cmd.bitmapData.size());
      return; // Remote doesn't store draw cmds locally to save memory
  }
  
  VirtualWindow *win = GetWindow(handle);
  if (win) {
    auto& targetCmds = nonClient ? win->ncCommands
                                 : (win->paintBatchActive ? win->paintBatch : win->commands);
    if (cmd.type == DrawCmd::BITMAP && !cmd.bitmapData.empty() && !cmd.overlay) {
      auto blitIntoBitmapCmd = [&](DrawCmd& dst) -> bool {
        if (dst.type != DrawCmd::BITMAP || dst.bitmapData.empty()) return false;
        if (dst.bitmapWidth <= 0 || dst.bitmapHeight <= 0) return false;
        if (cmd.bitmapWidth <= 0 || cmd.bitmapHeight <= 0) return false;

        const int relX = cmd.x - dst.x;
        const int relY = cmd.y - dst.y;
        if (relX < 0 || relY < 0) return false;
        if (relX + cmd.bitmapWidth > dst.bitmapWidth) return false;
        if (relY + cmd.bitmapHeight > dst.bitmapHeight) return false;

        for (int y = 0; y < cmd.bitmapHeight; ++y) {
          uint8_t* dstRow = dst.bitmapData.data() + ((relY + y) * dst.bitmapWidth + relX) * 4;
          const uint8_t* srcRow = cmd.bitmapData.data() + (y * cmd.bitmapWidth) * 4;
          std::memcpy(dstRow, srcRow, (size_t)cmd.bitmapWidth * 4);
        }
        return true;
      };

      for (auto& existing : (nonClient ? win->ncCommands : win->commands)) {
        if (existing.type != DrawCmd::BITMAP) continue;

        // Exact replacement for same destination rect.
        if (existing.x == cmd.x && existing.y == cmd.y &&
            existing.bitmapWidth == cmd.bitmapWidth &&
            existing.bitmapHeight == cmd.bitmapHeight) {
          LOG_INFO << "[Desktop] AddDrawCmd BITMAP replace hwnd=" << handle
                   << " pos=(" << cmd.x << "," << cmd.y << ")"
                   << " size=" << cmd.w << "x" << cmd.h
                   << " bmp=" << cmd.bitmapWidth << "x" << cmd.bitmapHeight
                   << std::endl;
          existing = cmd;
          return;
        }

        // Partial repaint into retained full-window bitmap.
        if (blitIntoBitmapCmd(existing)) {
          LOG_INFO << "[Desktop] AddDrawCmd BITMAP merge hwnd=" << handle
                   << " pos=(" << cmd.x << "," << cmd.y << ")"
                   << " size=" << cmd.w << "x" << cmd.h
                   << " bmp=" << cmd.bitmapWidth << "x" << cmd.bitmapHeight
                   << " into=(" << existing.x << "," << existing.y << ")"
                   << " baseBmp=" << existing.bitmapWidth << "x" << existing.bitmapHeight
                   << std::endl;
          return;
        }
      }
    }

    // Limit logging to avoid flood
    if (targetCmds.size() < 10) {
        LOG_INFO << "[Desktop] AddDrawCmd: Type=" << (int)cmd.type
                 << " Color=" << std::hex << cmd.color << std::dec
                 << " Count=" << targetCmds.size();
        if (cmd.type == DrawCmd::BITMAP) {
            LOG_INFO << " pos=(" << cmd.x << "," << cmd.y << ")"
                     << " size=" << cmd.w << "x" << cmd.h
                     << " bmp=" << cmd.bitmapWidth << "x" << cmd.bitmapHeight
                     << " bytes=" << cmd.bitmapData.size();
        }
        LOG_INFO << std::endl;
    }
    // Text is rendered after every non-text command, so a later opaque
    // background RECT can't hide text already queued under it. Drop that text
    // here instead (3D Maze redraws "Warmer"/"No Change" at the same spot).
    if (cmd.type == DrawCmd::RECT) {
        targetCmds.erase(std::remove_if(targetCmds.begin(), targetCmds.end(), [&](const DrawCmd& c) {
            return c.type == DrawCmd::TEXT &&
                   c.x >= cmd.x && c.x < cmd.x + cmd.w &&
                   c.y >= cmd.y && c.y < cmd.y + cmd.h;
        }), targetCmds.end());
    }
    targetCmds.push_back(cmd);
    if (nonClient) return;
    // Drawing updates the host's retained image only; the renderer redraws
    // every frame. Marking the guest window invalid here turned any drawing
    // through GetDC into a synthesized WM_PAINT, whose handler drew again:
    // Tetris erased and re-tiled its whole background (and its bevels) in an
    // endless loop, so the frames flashed. See BlitToGdiAccum.

    // Immediate-mode GDI can emit thousands of tiny PatBlt rectangles. Keep
    // exact accumulated pixels, including trails, but periodically flatten
    // rectangle-only history so render cost stays bounded.
    // Large rectangles cost the renderer their area every frame, so they also
    // flatten once their total area passes a few window areas: 3D Flower Box
    // FillRects a 587x587 square each frame to erase its bouncing view, and a
    // thousand of those took the desktop readback from 30 ms to 190 ms.
    constexpr size_t kRectFlattenThreshold = 1024;
    constexpr uint64_t kRectFlattenAreaWindows = 4;
    auto rectHistoryArea = [&]() -> uint64_t {
      uint64_t area = 0;
      for (const DrawCmd& c : win->commands) {
        if (c.type != DrawCmd::RECT) continue;
        const int left = std::max(0, c.x), top = std::max(0, c.y);
        const int right = std::min(win->rect.w, c.x + c.w), bottom = std::min(win->rect.h, c.y + c.h);
        if (right > left && bottom > top) area += (uint64_t)(right - left) * (uint64_t)(bottom - top);
      }
      return area;
    };
    if (!win->paintBatchActive && cmd.type == DrawCmd::RECT &&
        win->rect.w > 0 && win->rect.h > 0 && win->commands.size() >= 2 &&
        (win->commands.size() >= kRectFlattenThreshold ||
         rectHistoryArea() >= kRectFlattenAreaWindows * (uint64_t)win->rect.w * (uint64_t)win->rect.h)) {
      const int canvasW = win->rect.w;
      const int canvasH = win->rect.h;
      std::vector<uint8_t> canvas((size_t)canvasW * canvasH * 4, 0);
      size_t firstRect = 0;
      bool canFlatten = true;

      if (!win->commands.empty() && win->commands[0].type == DrawCmd::BITMAP) {
        const DrawCmd& base = win->commands[0];
        if (base.x == 0 && base.y == 0 &&
            base.bitmapWidth == canvasW && base.bitmapHeight == canvasH &&
            base.bitmapData.size() == canvas.size()) {
          canvas = base.bitmapData;
          firstRect = 1;
        } else {
          canFlatten = false;
        }
      }

      for (size_t i = firstRect; canFlatten && i < win->commands.size(); ++i) {
        if (win->commands[i].type != DrawCmd::RECT) {
          canFlatten = false;
          break;
        }

        const DrawCmd& rect = win->commands[i];
        const int left = std::max(0, rect.x);
        const int top = std::max(0, rect.y);
        const int right = std::min(canvasW, rect.x + rect.w);
        const int bottom = std::min(canvasH, rect.y + rect.h);
        const uint8_t r = (uint8_t)(rect.color & 0xFF);
        const uint8_t g = (uint8_t)((rect.color >> 8) & 0xFF);
        const uint8_t b = (uint8_t)((rect.color >> 16) & 0xFF);

        for (int y = top; y < bottom; ++y) {
          for (int x = left; x < right; ++x) {
            uint8_t* pixel = canvas.data() + ((size_t)y * canvasW + x) * 4;
            pixel[0] = b;
            pixel[1] = g;
            pixel[2] = r;
            pixel[3] = 255;
          }
        }
      }

      if (canFlatten) {
        DrawCmd flattened;
        flattened.type = DrawCmd::BITMAP;
        flattened.x = 0;
        flattened.y = 0;
        flattened.w = canvasW;
        flattened.h = canvasH;
        flattened.bitmapWidth = canvasW;
        flattened.bitmapHeight = canvasH;
        flattened.bitmapData = std::move(canvas);
        win->commands.clear();
        win->commands.push_back(std::move(flattened));
      }
    }
  }
}

bool Desktop::HasPendingUpdate(uint32_t handle) {
  std::lock_guard<std::mutex> lock(m_queueMutex);
  return m_pendingUpdates.find(handle) != m_pendingUpdates.end();
}

static void ResizeGdiAccumKeep(std::vector<uint8_t>& accum, int& accumW, int& accumH,
                               bool& accumDirty, int cw, int ch);
using Gdi32::GdiIndexLayerInvalidate;

void Desktop::GdiDrawLineToWindow(uint32_t handle, int x1, int y1, int x2, int y2, uint32_t color,
                                  int rop2, bool skipLast, bool nonClient) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  if (m_isRemote) {
      GdiLineReq req = {handle, x1, y1, x2, y2, color, rop2, (uint8_t)(skipLast ? 1 : 0),
                        (uint8_t)(nonClient ? 1 : 0), {0, 0}};
      SendRemote(DesktopOp::GdiLine, &req, sizeof(req));
  }
  VirtualWindow* win = GetWindow(handle);
  if (!win || win->rect.w <= 0 || win->rect.h <= 0) return;
  int cw = 0, ch = 0;
  if (nonClient) {
    cw = win->rect.w;
    ch = win->rect.h;
  } else {
    GetGuestClientSize(*win, cw, ch);
    if (win->hostFullscreenOverride) {
      if (win->fbWidth > 0 && win->fbHeight > 0) {
        cw = std::max(cw, win->fbWidth);
        ch = std::max(ch, win->fbHeight);
      }
    }
  }
  if (cw <= 0 || ch <= 0) return;
  auto& accum = nonClient ? win->ncGdiAccum : win->gdiAccum;
  int& accumW = nonClient ? win->ncGdiAccumW : win->gdiAccumW;
  int& accumH = nonClient ? win->ncGdiAccumH : win->gdiAccumH;
  bool& accumDirty = nonClient ? win->ncGdiAccumDirty : win->gdiAccumDirty;
  // Realloc if window size changed
  ResizeGdiAccumKeep(accum, accumW, accumH, accumDirty, cw, ch);
  accumDirty = true;
  if (!nonClient) {
    GdiIndexLayerInvalidate(handle, std::min(x1, x2), std::min(y1, y2),
                            std::abs(x2 - x1) + 1, std::abs(y2 - y1) + 1);
  }
  uint8_t r = (color >> 16) & 0xFF;
  uint8_t g = (color >> 8) & 0xFF;
  uint8_t b = color & 0xFF;
  uint8_t* pixels = accum.data();
  int pitch = cw * 4;
  // Bresenham
  int dx = abs(x2 - x1), sx = x1 < x2 ? 1 : -1;
  int dy = -abs(y2 - y1), sy = y1 < y2 ? 1 : -1;
  int err = dx + dy, e2;
  int cx = x1, cy = y1;
  if (rop2 < 1 || rop2 > 16) rop2 = Gdi32::kR2CopyPen;
  const bool copy = rop2 == Gdi32::kR2CopyPen;
  // BGR of the topmost RECT/BITMAP command covering (x, y); black when none.
  auto underlying = [&](int x, int y, uint8_t* out) {
    out[0] = out[1] = out[2] = 0;
    auto search = [&](const std::vector<DrawCmd>& cmds) {
      for (auto c = cmds.rbegin(); c != cmds.rend(); ++c) {
        if (x < c->x || y < c->y || x >= c->x + c->w || y >= c->y + c->h) continue;
        if (c->type == DrawCmd::RECT) {
          out[0] = (uint8_t)((c->color >> 16) & 0xFF);
          out[1] = (uint8_t)((c->color >> 8) & 0xFF);
          out[2] = (uint8_t)(c->color & 0xFF);
          return true;
        }
        if (c->type == DrawCmd::BITMAP) {
          const int bx = x - c->x, by = y - c->y;
          if (bx >= c->bitmapWidth || by >= c->bitmapHeight) continue;
          const size_t at = ((size_t)by * c->bitmapWidth + bx) * 4;
          if (at + 3 >= c->bitmapData.size()) continue;
          out[0] = c->bitmapData[at];
          out[1] = c->bitmapData[at + 1];
          out[2] = c->bitmapData[at + 2];
          return true;
        }
      }
      return false;
    };
    if (nonClient) search(win->ncCommands);
    else if (!search(win->paintBatch)) search(win->commands);
  };
  for (;;) {
    const bool last = cx == x2 && cy == y2;
    if (last && skipLast) break;
    if ((uint32_t)cx < (uint32_t)cw && (uint32_t)cy < (uint32_t)ch) {
      uint8_t* p = pixels + cy * pitch + cx * 4;
      if (copy) {
        p[0] = b; p[1] = g; p[2] = r;
      } else {
        // R2_NOT / R2_XORPEN rubber-band lines: drawing the same line again
        // must restore what was under it. A pixel GDI has not painted yet
        // shows the draw commands beneath the accumulator (the erase fill),
        // so the ROP reads that color, not transparent black.
        if (p[3] == 0) underlying(cx, cy, p);
        p[0] = Gdi32::ApplyRop2(rop2, b, p[0]);
        p[1] = Gdi32::ApplyRop2(rop2, g, p[1]);
        p[2] = Gdi32::ApplyRop2(rop2, r, p[2]);
      }
      p[3] = 255;
    }
    if (last) break;
    e2 = 2 * err;
    if (e2 >= dy) { err += dy; cx += sx; }
    if (e2 <= dx) { err += dx; cy += sy; }
  }
}

void Desktop::SetGlExclusivePresent(uint32_t handle, bool exclusive) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win || win->glExclusivePresent == exclusive) return;
  win->glExclusivePresent = exclusive;
  win->needsRepaint = true;
  LOG_INFO << "[Desktop] GL exclusive present hwnd=" << handle << " -> " << exclusive << std::endl;
}

void Desktop::SetVulkanExclusivePresent(uint32_t handle, bool exclusive) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win || win->vulkanExclusivePresent == exclusive) return;
  win->vulkanExclusivePresent = exclusive;
  needsRepaint = true;
}

void Desktop::OverwriteGdiRegion(uint32_t handle, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  if (m_isRemote) {
    OverwriteGdiRegionReq req{handle, x, y, w, h};
    SendRemote(DesktopOp::OverwriteGdiRegion, &req, sizeof(req));
  }
  VirtualWindow* win = GetWindow(handle);
  if (!win) return;
  int cw = 0, ch = 0;
  GetGuestClientSize(*win, cw, ch);
  const int left = std::max(0, x), top = std::max(0, y);
  const int right = std::min(cw, x + w), bottom = std::min(ch, y + h);
  if (left >= right || top >= bottom) return;
  for (int py = top; py < std::min(bottom, win->gdiAccumH); ++py)
    for (int px = left; px < std::min(right, win->gdiAccumW); ++px)
      win->gdiAccum[((size_t)py * win->gdiAccumW + px) * 4 + 3] = 0;
  win->gdiAccumDirty = true;
  GdiIndexLayerInvalidate(handle, left, top, right - left, bottom - top);
  DropTextUnder(handle, left, top, right - left, bottom - top);
  // A full-client erase command on a movie child must not cover a later
  // primary write. Preserve commands extending outside the overwritten area.
  auto covered = [&](const DrawCmd& c) {
    return c.type != DrawCmd::LINE && c.x >= left && c.y >= top &&
           c.x + c.w <= right && c.y + c.h <= bottom;
  };
  win->commands.erase(std::remove_if(win->commands.begin(), win->commands.end(), covered), win->commands.end());
  win->paintBatch.erase(std::remove_if(win->paintBatch.begin(), win->paintBatch.end(), covered), win->paintBatch.end());
  // DirectDraw's clip region has already accounted for visible windows. Its
  // writes also replace retained child pixels in that screen area.
  for (uint32_t childHandle : win->children) {
    VirtualWindow* child = GetWindow(childHandle);
    if (!child || !child->visible) continue;
    const auto nc = NonClientLayout(*child);
    OverwriteGdiRegion(childHandle, left - child->rect.x - nc.client.left,
                       top - child->rect.y - nc.client.top, right - left, bottom - top);
  }
}

void Desktop::DropTextUnder(uint32_t handle, int x, int y, int w, int h, bool nonClient) {
  if (w <= 0 || h <= 0) return;
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win) return;
  // Covered when the text starts inside the rect horizontally and its first
  // 16px line overlaps the rect by at least half a line. Testing only the
  // origin missed Exile's top console line, whose box starts a few pixels
  // above the background it repaints.
  constexpr int kLineH = 16;
  auto covered = [&](const DrawCmd& c) {
    // Text rasterized as an overlay bitmap is drawn over everything after it, so
    // a label repainted with new text kept showing the old one through its fill.
    if (c.type == DrawCmd::BITMAP && c.overlay)
      return c.x >= x && c.y >= y && c.x + c.w <= x + w && c.y + c.h <= y + h;
    if (c.type != DrawCmd::TEXT && c.type != DrawCmd::TEXT_WRAPPED) return false;
    if (c.x < x || c.x >= x + w) return false;
    const int overlap = std::min(c.y + kLineH, y + h) - std::max(c.y, y);
    return overlap >= kLineH / 2;
  };
  if (nonClient) {
    win->ncCommands.erase(std::remove_if(win->ncCommands.begin(), win->ncCommands.end(), covered),
                          win->ncCommands.end());
    return;
  }
  win->commands.erase(std::remove_if(win->commands.begin(), win->commands.end(), covered),
                      win->commands.end());
  win->paintBatch.erase(std::remove_if(win->paintBatch.begin(), win->paintBatch.end(), covered),
                        win->paintBatch.end());
}

bool Desktop::HasGdiAccum(uint32_t handle, bool nonClient) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win) return false;
  return nonClient ? !win->ncGdiAccum.empty() : !win->gdiAccum.empty();
}

bool Desktop::CopyGdiAccum(uint32_t handle, std::vector<uint8_t>& outBgra, int& outW, int& outH, bool nonClient) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win) return false;
  const auto& accum = nonClient ? win->ncGdiAccum : win->gdiAccum;
  const int w = nonClient ? win->ncGdiAccumW : win->gdiAccumW;
  const int h = nonClient ? win->ncGdiAccumH : win->gdiAccumH;
  if (accum.empty() || w <= 0 || h <= 0) return false;
  outBgra = accum;
  outW = w;
  outH = h;
  return true;
}

bool Desktop::TryGetDirectFullscreenGdiFrame(std::vector<uint8_t>& outBgra, int& outW, int& outH) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  // Log only when the outcome changes: a rejection drops the present to the
  // slow render + full-window readback path.
  auto reject = [](const char* reason, uint32_t handle) {
    static const char* s_lastReason = nullptr;
    static uint32_t s_lastHandle = 0;
    if (reason != s_lastReason || handle != s_lastHandle) {
      LOG_INFO << "[Desktop] Direct fullscreen GDI present rejected: " << reason
               << " hwnd=0x" << std::hex << handle << std::dec << std::endl;
      s_lastReason = reason;
      s_lastHandle = handle;
    }
    return false;
  };
  if (m_isRemote) return reject("remote", 0);
  if (hasActivePopup) return reject("popup menu", 0);

  // Find the topmost visible fullscreen (or borderless screen-covering) top-level window.
  // Windows behind it in z-order are completely obscured; only windows above it
  // (or owned/TOPMOST overlays) require full desktop composition.
  const VirtualWindow* topWin = nullptr;
  auto isFullscreenTop = [&](const VirtualWindow& w) {
    if (w.fullscreen) return true;
    return m_screenWidth > 0 && m_screenHeight > 0 &&
           w.rect.x <= 0 && w.rect.y <= 0 &&
           w.rect.x + w.rect.w >= m_screenWidth &&
           w.rect.y + w.rect.h >= m_screenHeight &&
           (w.style & 0x80000000u) && !(w.style & 0x00C00000u);
  };
  for (const auto& w : windows) {
    if (!w.visible || w.parentHandle != 0 || (w.extStyle & WS_EX_TOOLWINDOW)) continue;
    if (w.rect.w <= 0 || w.rect.h <= 0) continue;
    if (isFullscreenTop(w)) topWin = &w;
  }
  if (!topWin) return reject("not fullscreen", 0);
  bool afterTop = false;
  for (const auto& w : windows) {
    if (&w == topWin) { afterTop = true; continue; }
    if (!w.visible || w.parentHandle != 0 || (w.extStyle & WS_EX_TOOLWINDOW)) continue;
    if (w.rect.w <= 0 || w.rect.h <= 0) continue;
    if (afterTop || w.ownerHandle != 0 ||
        ((w.extStyle & WS_EX_TOPMOST) && !(topWin->extStyle & WS_EX_TOPMOST))) {
      return reject("second visible top-level", w.handle); // e.g. dialog/MessageBox above game
    }
  }
  if (topWin->hasMenu && FullscreenMenuShown(*topWin)) return reject("menu bar visible", topWin->handle);
  if (topWin->vulkanExclusivePresent) {
    if (topWin->gdiAccum.empty() || topWin->gdiAccumW <= 0 || topWin->gdiAccumH <= 0)
      return reject("Vulkan guest presentation", topWin->handle);
    reject("none (direct)", topWin->handle);
    outBgra = topWin->gdiAccum;
    outW = topWin->gdiAccumW;
    outH = topWin->gdiAccumH;
    return true;
  }

  // The caller composes the cursor onto the frame (ComposeCursorAtSource).
  // Rejecting visible cursors sent every windowed game with a pointer down the
  // full-window render + readback path, whose cost grows with the host window
  // (Pandora's Box lagged once maximized).

  // Find the primary GDI accumulation buffer among the top-level window and its visible children.
  const VirtualWindow* best = nullptr;
  int layerCount = 0;
  for (const auto& w : windows) {
    if (!w.visible) continue;
    // Verify w is topWin or a visible descendant of topWin.
    const VirtualWindow* cur = &w;
    bool inTree = (cur == topWin);
    while (!inTree && cur->parentHandle != 0) {
      cur = GetWindow(cur->parentHandle);
      if (!cur || !cur->visible) break;
      if (cur == topWin) inTree = true;
    }
    if (!inTree) continue;
    // Skip windows clipped away entirely by their ancestors (QuickTime parks
    // 13x6 helper windows at x=646 inside Director's 640-wide stage).
    if (&w != topWin) {
      int l = 0, t = 0, r = w.rect.w, b = w.rect.h;
      const VirtualWindow* node = &w;
      while (node != topWin && node->parentHandle != 0) {
        l += node->rect.x; r += node->rect.x;
        t += node->rect.y; b += node->rect.y;
        const VirtualWindow* parent = GetWindow(node->parentHandle);
        if (!parent) break;
        int pw = 0, ph = 0;
        GetGuestClientSize(*parent, pw, ph);
        l = std::max(l, 0); t = std::max(t, 0);
        r = std::min(r, pw); b = std::min(b, ph);
        node = parent;
      }
      if (r <= l || b <= t) continue;
    }
    // Built-in controls are painted by the desktop renderer (ChildControls/ChildDetails),
    // not represented by a GDI accumulation layer.
    if (&w != topWin) {
      std::string cls = w.className;
      std::transform(cls.begin(), cls.end(), cls.begin(),
                     [](unsigned char c) { return (char)std::tolower(c); });
      const bool isHostButton = (cls == "button" || cls == "atom:32768") && (w.style & 0xF) != 0xB;
      const bool isHostStatic = (cls == "dialog" || cls == "#32770" || cls == "atom:32770") ||
                                ((cls == "static" || cls == "atom:32772") &&
                                 (!w.title.empty() || (w.imageType != 0 && w.imageHandle != 0)));
      const bool isHostEdit = (cls == "edit" || cls == "atom:32769" ||
                               cls == "richedit" || cls == "richedit20a" || cls == "richedit20w");
      const bool isHostListOrCombo = (cls == "listbox" || cls == "atom:32771" ||
                                      cls == "combobox" || cls == "atom:32773");
      const bool isHostCommon = !w.guestClassProc &&
                                (cls == "msctls_statusbar32" || cls == "toolbarwindow32" ||
                                 cls == "systabcontrol32" || cls == "systreeview32" ||
                                 cls == "syslistview32");
      if (isHostButton || isHostStatic || isHostEdit || isHostListOrCombo || isHostCommon) {
        return reject("host control requires desktop composition", w.handle);
      }
    }
    if (w.framebuffer != nullptr) return reject("child framebuffer", w.handle);
    if (!w.commands.empty()) {
      // A container whose only non-text drawing is hidden under its own full-client
      // gdiAccum (e.g. WM_ERASEBKGND behind OpenGL SwapBuffers) or under a child
      // covering its whole client contributes nothing visible.
      int cw = 0, chh = 0;
      GetGuestClientSize(w, cw, chh);
      const bool hasText = std::any_of(w.commands.begin(), w.commands.end(), [](const DrawCmd& c) {
        return c.type == DrawCmd::TEXT || c.type == DrawCmd::TEXT_WRAPPED;
      });
      bool covered = !hasText && !w.gdiAccum.empty() && w.gdiAccumW >= cw && w.gdiAccumH >= chh;
      if (!covered) {
        for (uint32_t childHandle : w.children) {
          const VirtualWindow* c = GetWindow(childHandle);
          if (c && c->visible && c->rect.x <= 0 && c->rect.y <= 0 &&
              c->rect.x + c->rect.w >= cw && c->rect.y + c->rect.h >= chh) {
            covered = true;
            break;
          }
        }
      }
      if (!covered) return reject("draw commands", w.handle);
    }
    if (!w.gdiAccum.empty() && w.gdiAccumW > 0 && w.gdiAccumH > 0) {
      ++layerCount;
      if (!best || (w.gdiAccumW * w.gdiAccumH >= best->gdiAccumW * best->gdiAccumH)) {
        best = &w;
      }
    }
  }
  if (!best) return reject("no GDI layer", topWin->handle);

  reject("none (direct)", best->handle);
  if (best == topWin && layerCount == 1) {
    if (!(topWin->fullscreen && topWin->handle == DDraw::CooperativeWindow()) &&
        !topWin->hostFullscreenOverride && m_screenWidth > 0 && m_screenHeight > 0 &&
        (topWin->rect.x < 0 || topWin->rect.y < 0 ||
         topWin->rect.x + best->gdiAccumW > m_screenWidth ||
         topWin->rect.y + best->gdiAccumH > m_screenHeight)) {
      const int srcX = std::max(0, -topWin->rect.x);
      const int srcY = std::max(0, -topWin->rect.y);
      const int copyW = std::min(m_screenWidth, best->gdiAccumW - srcX);
      const int copyH = std::min(m_screenHeight, best->gdiAccumH - srcY);
      if (copyW > 0 && copyH > 0) {
        outW = copyW;
        outH = copyH;
        outBgra.resize((size_t)copyW * copyH * 4);
        for (int y = 0; y < copyH; ++y) {
          memcpy(&outBgra[(size_t)y * copyW * 4],
                 &best->gdiAccum[((size_t)(srcY + y) * best->gdiAccumW + srcX) * 4],
                 (size_t)copyW * 4);
        }
        return true;
      }
    }
    outBgra = best->gdiAccum;
    outW = best->gdiAccumW;
    outH = best->gdiAccumH;
    return true;
  }

  // Composite every visible GDI layer of the tree into what the guest client
  // shows, in the renderer's z-order (children in display order, clipped by
  // their parents). This is the same source the legacy renderer scales to the
  // display: with the host-only fullscreen override, the windowed client
  // (e.g. 634x454 of Director's 640x480 stage). Child layers matter: QuickTime
  // draws movies into its own small child of the stage.
  int clientW = 0, clientH = 0;
  GetGuestClientSize(*topWin, clientW, clientH);
  if (clientW <= 0 || clientH <= 0) return reject("empty top-level client", topWin->handle);
  outW = clientW;
  outH = clientH;
  outBgra.assign((size_t)clientW * clientH * 4, 0);

  std::string layerSig;
  auto blitLayer = [&](const VirtualWindow& w, int absX, int absY, int cl, int ct, int cr, int cb) {
    if (w.gdiAccum.empty() || w.gdiAccumW <= 0 || w.gdiAccumH <= 0) return;
    // Clip to the window itself too: a layer can be larger than its window
    // (allocated before a resize), and the renderer never shows the excess.
    const int visW = (&w == topWin) ? w.gdiAccumW : std::min(w.gdiAccumW, w.rect.w);
    const int visH = (&w == topWin) ? w.gdiAccumH : std::min(w.gdiAccumH, w.rect.h);
    const int x0 = std::max(cl, absX), x1 = std::min(cr, absX + visW);
    const int y0 = std::max(ct, absY), y1 = std::min(cb, absY + visH);
    if (x1 <= x0 || y1 <= y0) return;
    layerSig += " 0x" + [](uint32_t v) { char b[16]; snprintf(b, sizeof b, "%x", v); return std::string(b); }(w.handle) +
                "@(" + std::to_string(x0) + "," + std::to_string(y0) + " " +
                std::to_string(x1 - x0) + "x" + std::to_string(y1 - y0) + ")";
    for (int y = y0; y < y1; ++y) {
      const uint8_t* src = &w.gdiAccum[((size_t)(y - absY) * w.gdiAccumW + (x0 - absX)) * 4];
      uint8_t* dst = &outBgra[((size_t)y * clientW + x0) * 4];
      for (int x = x0; x < x1; ++x, src += 4, dst += 4) {
        const unsigned alpha = src[3];
        if (alpha == 255) std::memcpy(dst, src, 4);
        else if (alpha) {
          for (int c = 0; c < 3; ++c)
            dst[c] = (uint8_t)((src[c] * alpha + dst[c] * (255 - alpha)) / 255);
          dst[3] = (uint8_t)(alpha + (dst[3] * (255 - alpha)) / 255);
        }
      }
    }
  };
  std::function<void(const VirtualWindow&, int, int, int, int, int, int)> compose =
      [&](const VirtualWindow& w, int absX, int absY, int cl, int ct, int cr, int cb) {
        blitLayer(w, absX, absY, cl, ct, cr, cb);
        int cw = 0, chh = 0;
        GetGuestClientSize(w, cw, chh);
        if (&w == topWin) { cw = clientW; chh = clientH; }
        cl = std::max(cl, absX); ct = std::max(ct, absY);
        cr = std::min(cr, absX + cw); cb = std::min(cb, absY + chh);
        if (cr <= cl || cb <= ct) return;
        for (uint32_t childHandle : w.children) {
          const VirtualWindow* c = GetWindow(childHandle);
          if (!c || !c->visible) continue;
          compose(*c, absX + c->rect.x, absY + c->rect.y, cl, ct, cr, cb);
        }
      };
  compose(*topWin, 0, 0, 0, 0, clientW, clientH);
  static std::string s_lastLayerSig;
  if (layerSig != s_lastLayerSig) {
    LOG_INFO << "[Desktop] Direct fullscreen GDI layers:" << layerSig << std::endl;
    s_lastLayerSig = layerSig;
  }
  return true;
}

// Resize the retained GDI layer, keeping what was already drawn. Dirty-rect
// updates must preserve the rest of the image when the target size changes.
static void ResizeGdiAccumKeep(std::vector<uint8_t>& accum, int& accumW, int& accumH,
                               bool& accumDirty, int cw, int ch) {
  if (accumW == cw && accumH == ch) return;
  std::vector<uint8_t> next((size_t)cw * ch * 4, 0);
  const int copyW = std::min(cw, accumW);
  const int copyH = std::min(ch, accumH);
  for (int row = 0; row < copyH; ++row)
    std::memcpy(next.data() + (size_t)row * cw * 4,
                accum.data() + (size_t)row * accumW * 4, (size_t)copyW * 4);
  accum.swap(next);
  accumW = cw;
  accumH = ch;
  accumDirty = true;
}

void Desktop::BlitToGdiAccum(uint32_t handle, const uint8_t* bgraPixels,
                              int dstX, int dstY, int w, int h, bool nonClient) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win || !bgraPixels || w <= 0 || h <= 0) return;
  if (m_isRemote) {
      // Keep the local copy too: CopyGdiAccum reads it for BitBlt from a window DC.
      BlitGdiAccumReq req = {handle, dstX, dstY, w, h, (uint8_t)(nonClient ? 1 : 0), {0, 0, 0}};
      SendRemote(DesktopOp::BlitGdiAccum, &req, sizeof(req), bgraPixels, (size_t)w * h * 4);
  }

  // Realloc gdiAccum if window size changed
  int cw = 0, ch = 0;
  if (nonClient) {
    cw = win->rect.w;
    ch = win->rect.h;
  } else {
    GetGuestClientSize(*win, cw, ch);
    if (win->hostFullscreenOverride) {
      if (win->fbWidth > 0 && win->fbHeight > 0) {
        cw = std::max(cw, win->fbWidth);
        ch = std::max(ch, win->fbHeight);
      }
      if (dstX == 0 && dstY == 0) {
        cw = std::max(cw, w);
        ch = std::max(ch, h);
      }
    }
  }
  if (cw <= 0 || ch <= 0) return;
  auto& accum = nonClient ? win->ncGdiAccum : win->gdiAccum;
  int& accumW = nonClient ? win->ncGdiAccumW : win->gdiAccumW;
  int& accumH = nonClient ? win->ncGdiAccumH : win->gdiAccumH;
  bool& accumDirty = nonClient ? win->ncGdiAccumDirty : win->gdiAccumDirty;
  ResizeGdiAccumKeep(accum, accumW, accumH, accumDirty, cw, ch);
  accumDirty = true;
  if (!nonClient) GdiIndexLayerInvalidate(handle, dstX, dstY, w, h);

  // Without WS_CLIPCHILDREN, a parent's GDI draw can cover pixels previously
  // drawn by its children. Retained child layers must expose those parent
  // pixels until a subsequent child draw replaces them.
  if (!nonClient && !(win->style & 0x02000000u)) {
    const int left = std::max(0, dstX), top = std::max(0, dstY);
    const int right = std::min(cw, dstX + w), bottom = std::min(ch, dstY + h);
    std::function<void(VirtualWindow&, int, int, int, int, int, int)> coverChildren =
        [&](VirtualWindow& parent, int ox, int oy, int l, int t, int r, int b) {
          for (uint32_t childHandle : parent.children) {
            VirtualWindow* child = GetWindow(childHandle);
            if (!child || !child->visible) continue;
            const int x = ox + child->rect.x, y = oy + child->rect.y;
            const int cl = std::max(l, x), ct = std::max(t, y);
            const int cr = std::min(r, x + child->rect.w), cb = std::min(b, y + child->rect.h);
            if (cl >= cr || ct >= cb) continue;
            const int x0 = std::max(0, cl - x), y0 = std::max(0, ct - y);
            const int x1 = std::min(child->gdiAccumW, cr - x), y1 = std::min(child->gdiAccumH, cb - y);
            for (int py = y0; py < y1; ++py)
              for (int px = x0; px < x1; ++px)
                child->gdiAccum[((size_t)py * child->gdiAccumW + px) * 4 + 3] = 0;
            if (x0 < x1 && y0 < y1) {
              child->gdiAccumDirty = true;
              GdiIndexLayerInvalidate(childHandle, x0, y0, x1 - x0, y1 - y0);
            }
            const auto nc = NonClientLayout(*child, true);
            coverChildren(*child, x + nc.client.left, y + nc.client.top, cl, ct, cr, cb);
          }
        };
    if (left < right && top < bottom) coverChildren(*win, 0, 0, left, top, right, bottom);
  }

  // Blit the BGRA pixels into gdiAccum at (dstX, dstY)
  uint8_t* pixels = accum.data();
  int pitch = cw * 4;
  int srcPitch = w * 4;
  for (int row = 0; row < h; row++) {
    int dY = dstY + row;
    if (dY < 0 || dY >= ch) continue;
    const uint8_t* src = bgraPixels + row * srcPitch;
    int srcOff = 0;
    int dX = dstX;
    int copyW = w;
    if (dX < 0) { srcOff = -dX; copyW += dX; dX = 0; }
    if (dX + copyW > cw) copyW = cw - dX;
    if (copyW <= 0) continue;
    uint8_t* dst = pixels + dY * pitch + dX * 4;
    std::memcpy(dst, src + srcOff * 4, (size_t)copyW * 4);
  }
  // Blitting pixels updates the host's retained image. It must not invalidate
  // the guest window: PeekMessage turns needsRepaint into WM_PAINT, whose
  // handler may blit again and create an endless repaint loop.
}

void Desktop::FillMaskToGdiAccum(uint32_t handle, const uint8_t* mask,
                                 int dstX, int dstY, int w, int h, uint32_t colorRgb, bool nonClient) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win || !mask || w <= 0 || h <= 0) return;

  int cw = 0, ch = 0;
  if (nonClient) {
    cw = win->rect.w;
    ch = win->rect.h;
  } else {
    GetGuestClientSize(*win, cw, ch);
  }
  if (cw <= 0 || ch <= 0) return;
  auto& accum = nonClient ? win->ncGdiAccum : win->gdiAccum;
  int& accumW = nonClient ? win->ncGdiAccumW : win->gdiAccumW;
  int& accumH = nonClient ? win->ncGdiAccumH : win->gdiAccumH;
  bool& accumDirty = nonClient ? win->ncGdiAccumDirty : win->gdiAccumDirty;
  ResizeGdiAccumKeep(accum, accumW, accumH, accumDirty, cw, ch);

  // Clip once; the remote side receives the same clipped region as a plain blit.
  const int x0 = std::max(0, dstX), y0 = std::max(0, dstY);
  const int x1 = std::min(cw, dstX + w), y1 = std::min(ch, dstY + h);
  if (x0 >= x1 || y0 >= y1) return;

  const uint8_t r = colorRgb & 0xFF, g = (colorRgb >> 8) & 0xFF, b = (colorRgb >> 16) & 0xFF;
  uint8_t* pixels = accum.data();
  for (int y = y0; y < y1; ++y) {
    const uint8_t* m = mask + (size_t)(y - dstY) * w;
    uint8_t* row = pixels + ((size_t)y * cw) * 4;
    for (int x = x0; x < x1; ++x) {
      if (!m[x - dstX]) continue;
      uint8_t* p = row + (size_t)x * 4;
      p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
    }
  }
  accumDirty = true;
  if (!nonClient) GdiIndexLayerInvalidate(handle, x0, y0, x1 - x0, y1 - y0);

  if (m_isRemote) {
    const int rw = x1 - x0, rh = y1 - y0;
    std::vector<uint8_t> region((size_t)rw * rh * 4);
    for (int y = 0; y < rh; ++y)
      std::memcpy(region.data() + (size_t)y * rw * 4,
                  pixels + ((size_t)(y0 + y) * cw + x0) * 4, (size_t)rw * 4);
    BlitGdiAccumReq req = {handle, x0, y0, rw, rh, (uint8_t)(nonClient ? 1 : 0), {0, 0, 0}};
    SendRemote(DesktopOp::BlitGdiAccum, &req, sizeof(req), region.data(), region.size());
  }
}

void Desktop::CloseWindow(uint32_t handle) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  
  if (m_isRemote) {
      DestroyWinReq req;
      req.handle = handle;
      PacketHeader header = {DesktopOp::DestroyWindow, sizeof(req)};
      uint8_t buffer[sizeof(header) + sizeof(req)];
      std::memcpy(buffer, &header, sizeof(header));
      std::memcpy(buffer + sizeof(header), &req, sizeof(req));
      SendPacket(m_pipe, buffer, sizeof(buffer));
  }
  
  for (auto it = windows.begin(); it != windows.end(); ++it) {
    if (it->handle == handle) {
      // Cleanup GPU textures before destroying the window
      // Cleanup cached GDI bitmap texture
      // SDL's renderer is main-thread only: destroying a texture from the guest
      // thread (Half-Life's EndDialog on its intro-video window) crashed inside SDL.
      const bool onMainThread = s_mainThreadId == 0 ||
                                (uint32_t)SDL_GetCurrentThreadID() == s_mainThreadId;
      for (SDL_Texture** tex : {&it->gdiBmpCache, &it->ncGdiBmpCache, &it->framebuffer, &it->gdiScaleTarget}) {
        if (!*tex) continue;
        if (onMainThread) SDL_DestroyTexture(*tex);
        else m_texturesToDestroy.push_back(*tex);
        *tex = nullptr;
      }
      std::string title = it->title;
      const bool notifyClose = it->parentHandle == 0 && (it->style & 0x40000000) == 0 &&
          !title.empty() && it->className.find("Afx") != 0 &&
          it->className.find("Button") != 0 && it->className.find("Static") != 0 &&
          it->className.find("Edit") != 0;
      const bool closedHostFullscreen = it->hostFullscreenOverride;
      // A destroyed window leaves its parent's child list (GetWindow(GW_CHILD)
      // and the Z order must not see it again).
      if (it->parentHandle) {
        for (auto& p : windows) {
          if (p.handle != it->parentHandle) continue;
          p.children.erase(std::remove(p.children.begin(), p.children.end(), handle), p.children.end());
          break;
        }
      }
      windows.erase(it);
      LOG_INFO << "[Desktop] Closed window " << handle
                << " [Open: " << windows.size() << "]" << std::endl;
      if (closedHostFullscreen && GetInstance() &&
          GetInstance()->GetGameSettings().forceTopLevelFullscreen &&
          !GetInstance()->GetGameSettings().forceTopLevelFullscreenLock) {
        for (auto rit = windows.rbegin(); rit != windows.rend(); ++rit) {
          if (rit->parentHandle == 0 && rit->visible &&
              rit->rect.w >= 100 && rit->rect.h >= 100) {
            PromoteTopLevelFullscreen(rit->handle);
            break;
          }
        }
      }
      if (notifyClose) {
          LOG_INFO << "Closed: " + title << std::endl;
      }
      return;
    }
  }
}

bool Desktop::IsWindowOpen(uint32_t handle) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  return GetWindow(handle) != nullptr;
}

void Desktop::MinimizeWindow(uint32_t handle) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win || win->isMinimized) return;
  
  win->isMinimized = true;
  win->visible = false;
  LOG_INFO << "[Desktop] Minimized window " << handle
            << " [Open: " << windows.size() << "]" << std::endl;
}

void Desktop::RestoreWindow(uint32_t handle) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win || !win->isMinimized) return;
  
  win->isMinimized = false;
  win->visible = true;
  LOG_INFO << "[Desktop] Restored window " << handle
            << " [Open: " << windows.size() << "]" << std::endl;
}

VirtualWindow *Desktop::GetWindow(uint32_t handle) {
  // No lock here - caller must hold lock
  for (auto &win : windows) {
    if (win.handle == handle) {
      return &win;
    }
  }
  return nullptr;
}

bool Desktop::IsFullScreenWindow(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    VirtualWindow* win = GetWindow(handle);
    return win && win->fullscreen;
}

void Desktop::GetFullscreenCanvasSize(const VirtualWindow& win, int& outW, int& outH) const {
  GetGuestClientSize(win, outW, outH);
  // A window larger than the guest's display mode runs off the guest screen;
  // the screen shows only its top-left mode-sized part, not the whole window
  // shrunk to fit. A dialog template laid out bigger than 640x480 (and then
  // moved into a 640x480 layout by its program) mapped clicks off its buttons.
  if (!win.hostFullscreenOverride && win.parentHandle == 0 && m_guestModeWidth > 0 && m_guestModeHeight > 0) {
    outW = std::min(outW, m_guestModeWidth);
    outH = std::min(outH, m_guestModeHeight);
  }
  if (!win.hostFullscreenOverride || win.parentHandle != 0) return;

  // Director can keep a full 640x480 stage child inside a smaller decorated
  // parent client. The host fullscreen canvas must include that stage, or its
  // right/bottom pixels and input coordinates become unreachable.
  auto includeChildren = [&](auto&& self, uint32_t parent, int x, int y, size_t depth) -> void {
    if (depth > windows.size()) return;
    for (const auto& child : windows) {
      if (child.parentHandle != parent || !child.visible) continue;
      const int cx = x + child.rect.x;
      const int cy = y + child.rect.y;
      // Ignore portions outside the guest outer window (tool windows can
      // extend beyond it); retain the stage area hidden by parent chrome.
      outW = std::max(outW, std::min(win.rect.w, cx + child.rect.w));
      outH = std::max(outH, std::min(win.rect.h, cy + child.rect.h));
      self(self, child.handle, cx, cy, depth + 1);
    }
  };
  includeChildren(includeChildren, win.handle, 0, 0, 0);
}

Desktop::NcLayout Desktop::NonClientLayout(const VirtualWindow& win, bool forRender) const {
  NcLayout nc = DefaultNonClientLayout(win, forRender);
  if (!win.ncCustom || win.parentHandle != 0) return nc;
  if (win.fullscreen && !win.hostFullscreenOverride) return nc;
  if (win.style & ClassicNc::kWsMinimize) return nc;
  // The window procedure chose its own client area. What DefWindowProc would
  // paint outside it stays only where it still fits in the non-client area.
  const ClassicNc::Insets in = win.ncInsets;
  nc.client = in;
  const int side = std::min(std::min(in.left, in.right), std::min(in.top, in.bottom));
  if (side < nc.frame) nc.frame = 0;
  if (nc.caption && in.top < nc.captionTop + nc.captionHeight + 1) nc.caption = false;
  if (nc.menuBar && (!nc.caption || in.top < nc.menuTop + ClassicNc::kCyMenu)) nc.menuBar = false;
  if (!nc.caption) nc.captionTop = nc.captionHeight = 0;
  if (!nc.menuBar) nc.menuTop = 0;
  return nc;
}

Desktop::NcLayout Desktop::DefaultNonClientLayout(const VirtualWindow& win, bool forRender) const {
  NcLayout nc;
  // Children get their non-client area in phase 2.
  if (win.parentHandle != 0) {
    const auto parent = std::find_if(windows.begin(), windows.end(),
        [&](const VirtualWindow& candidate) { return candidate.handle == win.parentHandle; });
    if (parent != windows.end() && parent->comboListWindow == win.handle) {
      const int border = ClassicNc::ControlBorder(win.style, win.extStyle);
      nc.client = {border, border, border, border};
    }
    return nc;
  }
  const bool shownFullscreen = forRender ? win.fullscreen : (win.fullscreen && !win.hostFullscreenOverride);
  if (shownFullscreen) {
    // A fullscreen window has no frame; its menu bar shows only when toggled on (Alt+M).
    if (forRender && win.menuHandle != 0 && FullscreenMenuShown(win)) {
      nc.menuBar = true;
      nc.client.top = ClassicNc::kCyMenu;
    }
    return nc;
  }
  // Windows gives an overlapped window WS_CAPTION when it is created
  // (CreateVirtualWindow); a program may take it away later with
  // SetWindowLong(GWL_STYLE), as Winamp's equalizer and playlist do.
  const uint32_t style = win.style;
  const bool menu = win.hasMenu || win.menuHandle != 0;
  nc.client = ClassicNc::ClientInsets(style, win.extStyle, menu);
  nc.frame = ClassicNc::FrameWidth(style, win.extStyle);
  nc.caption = ClassicNc::HasCaption(style);
  nc.smallCaption = (win.extStyle & ClassicNc::kWsExToolWindow) != 0;
  nc.captionTop = nc.frame;
  nc.captionHeight = ClassicNc::CaptionHeight(win.extStyle) - 1;
  nc.menuBar = menu;
  nc.menuTop = nc.frame + (nc.caption ? ClassicNc::CaptionHeight(win.extStyle) : 0);
  return nc;
}

void Desktop::CaptionButtonRects(const VirtualWindow& win, SDL_Rect& close, SDL_Rect& maximize,
                                 SDL_Rect& minimize) const {
  close = maximize = minimize = SDL_Rect{0, 0, 0, 0};
  const NcLayout nc = NonClientLayout(win, true);
  if (!nc.caption || !(win.style & ClassicNc::kWsSysMenu)) return;
  // Classic caption buttons: (caption button width - 2) x (caption height - 4),
  // 2 px from the caption's top and right; the close button stands 2 px apart.
  const int bw = (nc.smallCaption ? ClassicNc::kSmCaptionWidth : ClassicNc::kCaptionWidth) - 2;
  const int bh = nc.captionHeight - 4;
  const int y = nc.captionTop + 2;
  int x = win.rect.w - nc.frame - 2 - bw;
  close = SDL_Rect{x, y, bw, bh};
  if (nc.smallCaption) return; // tool windows have only a close button
  const bool hasMax = (win.style & ClassicNc::kWsMaximizeBox) != 0, hasMin = (win.style & ClassicNc::kWsMinimizeBox) != 0;
  if (!hasMax && !hasMin) return;
  x -= 2 + bw;
  maximize = SDL_Rect{x, y, bw, bh};
  x -= bw;
  minimize = SDL_Rect{x, y, bw, bh};
}

void Desktop::GetGuestClientSize(const VirtualWindow& win, int& outW, int& outH) const {
  // GDI games need the guest-sized client buffer to scale correctly to the
  // virtual display, even when the fullscreen outer window rectangle changes.
  // Match the dimensions returned by GetClientRect for exclusive DirectDraw.
  if (win.fullscreen && !win.hostFullscreenOverride &&
      win.handle == DDraw::CooperativeWindow() &&
      DDraw::s_ddrawWidth > 0 && DDraw::s_ddrawHeight > 0) {
    outW = (int)DDraw::s_ddrawWidth;
    outH = (int)DDraw::s_ddrawHeight;
    return;
  }
  const NcLayout nc = NonClientLayout(win);
  outW = win.rect.w - nc.client.left - nc.client.right;
  outH = win.rect.h - nc.client.top - nc.client.bottom;
  if (outW < 0) outW = 0;
  if (outH < 0) outH = 0;
}

SDL_Rect Desktop::GetWindowRect(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    VirtualWindow* win = GetWindow(handle);
    if (win) return win->rect;
    return {0, 0, 0, 0};
}

bool Desktop::ReparentWindow(uint32_t handle, uint32_t newParent) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    VirtualWindow* win = GetWindow(handle);
    if (!win) return false;
    VirtualWindow* target = newParent ? GetWindow(newParent) : nullptr;
    if (newParent && !target) return false;
    if (win->parentHandle) {
        if (VirtualWindow* old = GetWindow(win->parentHandle)) {
            auto& c = old->children;
            c.erase(std::remove(c.begin(), c.end(), handle), c.end());
        }
    }
    win->parentHandle = newParent;
    if (target) target->children.push_back(handle);
    win->needsRepaint = true;
    return true;
}

std::vector<uint32_t> Desktop::GetTopLevelWindows() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::vector<uint32_t> result;
    for (const auto& win : windows) {
        if (win.parentHandle == 0) {
            result.push_back(win.handle);
        }
    }
    return result;
}

namespace {

std::string TrimCaption(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

} // namespace

void Desktop::SetHostWindow(SDL_Window* window, const std::string& fallbackName, bool lockCaption) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_hostWindow = window;
    m_lockHostCaption = lockCaption;

    std::string name = TrimCaption(fallbackName);
    if (m_hostWindow && !name.empty()) {
        m_pendingCaption = name;
        m_captionPending = true;
    }
    ApplyPendingHostCaption();  // called from the main thread at startup
}

void Desktop::FollowGuestCaption(uint32_t handle, const std::string &title) {
    // m_mutex is already held by every caller.
    if (!m_hostWindow || m_lockHostCaption) return;  // child/remote process or locked profile title

    std::string caption = TrimCaption(title);
    if (caption.empty()) return;

    if (m_captionWindow != 0 && m_captionWindow != handle && GetWindow(m_captionWindow))
        return;  // still following a live window

    m_captionWindow = handle;
    m_pendingCaption = caption;
    m_captionPending = true;  // the guest thread got here; main thread applies it
}

void Desktop::ApplyPendingHostCaption() {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_hostWindow) return;
    if (m_captionPending) {
        m_captionPending = false;
        SDL_SetWindowTitle(m_hostWindow, m_pendingCaption.c_str());
    }

    // Dynamically mirror the guest's top-level window/class icon onto the SDL host window.
    auto resolveWindowIcon = [](const VirtualWindow& win) -> uint32_t {
        if (win.windowIconBig != 0) return win.windowIconBig;
        if (uint32_t clsBig = GetClassIconForWindow(win.handle); clsBig != 0) return clsBig;
        if (win.windowIconSmall != 0) return win.windowIconSmall;
        return GetClassSmallIconForWindow(win.handle);
    };

    uint32_t iconHandle = 0;
    if (m_captionWindow != 0) {
        if (const VirtualWindow* capWin = GetWindow(m_captionWindow)) {
            iconHandle = resolveWindowIcon(*capWin);
        }
    }
    if (iconHandle == 0) {
        for (const auto& win : windows) {
            if (win.parentHandle == 0 && win.visible) {
                iconHandle = resolveWindowIcon(win);
                if (iconHandle != 0) break;
            }
        }
    }
    if (iconHandle != 0 && iconHandle != m_appliedHostIconHandle) {
        const Gdi32::GdiBitmap* bmp = Gdi32::GetGdiBitmap(iconHandle);
        if (bmp && !bmp->pixels.empty() && bmp->width > 0 && bmp->height > 0) {
            SDL_Surface* surf = SDL_CreateSurfaceFrom(
                bmp->width, bmp->height, SDL_PIXELFORMAT_ARGB8888,
                const_cast<uint8_t*>(bmp->pixels.data()), bmp->width * 4);
            if (surf) {
                SDL_SetWindowIcon(m_hostWindow, surf);
                SDL_DestroySurface(surf);
                m_appliedHostIconHandle = iconHandle;
            }
        }
    }
}

void Desktop::SetConsoleTitle(const std::string &title) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    for (const auto& win : windows) {
        if (win.parentHandle == 0 && win.visible) {
            if (m_isRemote) {
                SetTitleReq req;
                req.handle = win.handle;
                strncpy(req.title, title.c_str(), 127); req.title[127] = 0;
                PacketHeader header = {DesktopOp::SetWindowTitle, sizeof(req)};
                uint8_t buffer[sizeof(header) + sizeof(req)];
                std::memcpy(buffer, &header, sizeof(header));
                std::memcpy(buffer + sizeof(header), &req, sizeof(req));
                SendPacket(m_pipe, buffer, sizeof(buffer));
            }
            VirtualWindow* w = GetWindow(win.handle);
            if (w) {
                w->title = title;
                w->needsRepaint = true;
                FollowGuestCaption(w->handle, title);
            }
            return;
        }
    }
}

void Desktop::SetWindowTitle(uint32_t handle, const std::string &title) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  
  if (m_isRemote) {
      SetTitleReq req;
      req.handle = handle;
      strncpy(req.title, title.c_str(), 127); req.title[127] = 0;
      PacketHeader header = {DesktopOp::SetWindowTitle, sizeof(req)};
      uint8_t buffer[sizeof(header) + sizeof(req)];
      std::memcpy(buffer, &header, sizeof(header));
      std::memcpy(buffer + sizeof(header), &req, sizeof(req));
      SendPacket(m_pipe, buffer, sizeof(buffer));
  }
  
  VirtualWindow *win = GetWindow(handle);
  if (win) {
    win->title = title;
    win->needsRepaint = true;  // Mark for redraw (can't call InvalidateWindow - we already hold the mutex)
    if (win->parentHandle == 0)
      FollowGuestCaption(handle, title);
  }
}

void Desktop::SetWindowRect(uint32_t handle, int x, int y, int w, int h) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow *win = GetWindow(handle);
  if (win) {
    const int oldX = win->rect.x;
    const int oldY = win->rect.y;
    const int oldW = win->rect.w;
    const int oldH = win->rect.h;
    int oldClientW = 0, oldClientH = 0;
    GetGuestClientSize(*win, oldClientW, oldClientH);

    // Negative positions are valid (child controls scrolled out of view, forms
    // placed at -1,-1 to hide their border); top-level ones are clamped below.
    win->rect.x = x;
    win->rect.y = y;
    if (w > 0) win->rect.w = w;
    if (h > 0) win->rect.h = h;
    
    // Clamp to screen ONLY for top-level windows. Oversized windows (e.g. DHOOK
    // positioning a 1280x1440 window at y=-480 so the bottom 960px fill 1280x960)
    // keep their negative origin so the visible region stays aligned.
    if (win->parentHandle == 0) {
        const int minX = std::min(0, m_screenWidth - win->rect.w);
        const int maxX = std::max(0, m_screenWidth - win->rect.w);
        const int minY = std::min(0, m_screenHeight - win->rect.h);
        const int maxY = std::max(0, m_screenHeight - win->rect.h);
        win->rect.x = std::max(minX, std::min(win->rect.x, maxX));
        win->rect.y = std::max(minY, std::min(win->rect.y, maxY));

        // Win16 programs can create their main window at 0x0 and size it only
        // after initialization. Apply the same host-only override used at
        // creation once that first top-level window has a usable size.
        Host* host = GetInstance();
        const bool lockSkipConsole = host && host->GetGameSettings().forceTopLevelFullscreenLock &&
                                     win->className == "ConsoleWindowClass";
        if (host && host->GetGameSettings().forceTopLevelFullscreen && !lockSkipConsole &&
            !win->fullscreen && win->rect.w >= 100 && win->rect.h >= 100) {
            bool isFirstTopLevel = true;
            for (const auto& existing : windows) {
                if (existing.parentHandle == 0 && existing.visible &&
                    existing.rect.w >= 100 && existing.rect.h >= 100) {
                    isFirstTopLevel = existing.handle == handle;
                    break;
                }
            }
            if (isFirstTopLevel) {
                win->fullscreen = true;
                win->hostFullscreenOverride = true;
                win->displayOverride = {0, 0, m_screenWidth, m_screenHeight};
                LOG_INFO << "[Desktop] Applied game override after resize: forcing first top-level window fullscreen (game size: "
                         << win->rect.w << "x" << win->rect.h << " -> display: "
                         << m_screenWidth << "x" << m_screenHeight << ")" << std::endl;
                KeepLockedFullscreenOnTop();
            }
        }
        ApplyGuestModeFullscreen(*win);
    }

    if (win->rect.w != oldW || win->rect.h != oldH) {
        // A full-client background from the old size is no longer valid. In
        // particular, DirectDraw windows may never repaint it after resizing.
        auto staleBackground = [&](const DrawCmd& cmd) {
            return oldClientW > 0 && oldClientH > 0 && cmd.type == DrawCmd::RECT &&
                   cmd.x == 0 && cmd.y == 0 && cmd.w == oldClientW && cmd.h == oldClientH;
        };
        win->commands.erase(std::remove_if(win->commands.begin(), win->commands.end(), staleBackground),
                            win->commands.end());
        // Resizing changes the whole client surface. Retained GDI commands from
        // the old layout must be discarded when the next paint begins.
        win->needsRepaint = true;
        win->dirtyRect = {0, 0, 0, 0};
        win->dirtyRectValid = false;
        win->fullInvalidation = true;
        win->updateRects.clear();
        win->erasePending = true;
        // In a child process the parent mirrors this window. Send the new size now:
        // drawing that follows (BlitGdiAccum) is clipped to the parent's copy, and
        // the periodic state sync would deliver the size only after it.
        if (m_isRemote) {
            SyncRemoteWindowState();
            if (win->hostFullscreenOverride) {
                SetFullscreenReq req{handle, 2};
                SendRemote(DesktopOp::SetFullscreen, &req, sizeof(req));
            }
        }
    }

    LOG_INFO << "[Desktop] SetWindowRect hwnd=" << handle
             << " req=(" << x << "," << y << "," << w << "x" << h << ")"
             << " old=(" << oldX << "," << oldY << "," << oldW << "x" << oldH << ")"
             << " new=(" << win->rect.x << "," << win->rect.y << "," << win->rect.w << "x" << win->rect.h << ")"
             << " parent=" << win->parentHandle
             << std::endl;
  }
}

void Desktop::SetFullscreen(uint32_t handle, bool fullscreen) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  
  if (m_isRemote) {
      SetFullscreenReq req;
      req.handle = handle;
      req.fullscreen = fullscreen ? 1 : 0;
      PacketHeader header = {DesktopOp::SetFullscreen, sizeof(req)};
      uint8_t buffer[sizeof(header) + sizeof(req)];
      std::memcpy(buffer, &header, sizeof(header));
      std::memcpy(buffer + sizeof(header), &req, sizeof(req));
      SendPacket(m_pipe, buffer, sizeof(buffer));
  }
  
  VirtualWindow* win = GetWindow(handle);
  if (!win) return;
  
  const bool wasFullscreen = win->fullscreen;
  const int oldW = win->rect.w;
  const int oldH = win->rect.h;
  win->fullscreen = fullscreen;
  win->hostFullscreenOverride = false;
  if (fullscreen) {
    win->visible = true; // Fullscreen window is always visible (games may create without WS_VISIBLE)
  }
  LOG_INFO << "[Desktop] SetFullscreen window=" << handle << " fullscreen=" << fullscreen << std::endl;
  
  if (fullscreen) {
    // Store original position and size before going fullscreen
   // (We could add these fields to VirtualWindow if we want to restore later)
    
    // Make window borderless and fill entire virtual desktop.
    // m_screenWidth/m_screenHeight are already clamped to min when scaling is active.
    win->rect.x = 0;
    win->rect.y = 0;
    win->rect.w = m_screenWidth;
    win->rect.h = m_screenHeight;
    win->displayOverride = {0, 0, m_screenWidth, m_screenHeight};
    win->title = ""; // Hide title when fullscreen

    if (!wasFullscreen || win->rect.w != oldW || win->rect.h != oldH) {
      // Discard pre-fullscreen GDI commands (e.g. an initial WM_ERASEBKGND
      // RECT sized for the non-fullscreen window). Once DirectDraw takes over,
      // no WM_PAINT replaces them, so a stale smaller RECT would draw over
      // the top-left of the fullscreen framebuffer.
      win->commands.clear();
      win->paintBatch.clear();
    }
    
    LOG_INFO << "[Desktop] Window resized to fullscreen: " << m_screenWidth << "x" << m_screenHeight << std::endl;
  }
  // Note: We could add code here to restore original dimensions when exiting fullscreen
  
  win->needsRepaint = true;
}

void Desktop::ToggleMenuVisibility(uint32_t handle) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  
  VirtualWindow* win = GetWindow(handle);
  for (int depth = 0; win && win->parentHandle && depth < 64; ++depth)
    win = GetWindow(win->parentHandle);
  if (!win) return;
  
  // Only toggle menu visibility if window has a menu
  if (win->menuHandle == 0) return;
  
  win->menuVisible = !win->menuVisible;
  LOG_INFO << "[Desktop] Toggled menu visibility for window=" << win->handle 
           << " menuVisible=" << (win->menuVisible ? "ON" : "OFF") << std::endl;
  
  win->needsRepaint = true;
}

bool Desktop::FullscreenMenuShown(const VirtualWindow& win) const {
  if (win.menuVisible) return true;
  if (!win.hostFullscreenOverride) return false;
  const Host* host = GetInstance();
  return host && host->GetGameSettings().forceTopLevelFullscreenMenu;
}

bool Desktop::SetFullscreenMenuVisibility(uint32_t handle, bool visible) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  for (int depth = 0; win && win->parentHandle && depth < 64; ++depth)
    win = GetWindow(win->parentHandle);
  if (!win || !win->hostFullscreenOverride || !win->menuHandle) return false;

  if (win->menuVisible != visible) {
    win->menuVisible = visible;
    win->needsRepaint = true;
    LOG_INFO << "[Desktop] Fullscreen menu " << (visible ? "shown" : "hidden")
             << " for window=" << win->handle << std::endl;
  }
  return true;
}

void Desktop::SyncDisplayOverrideToSdlWindow() {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  
  // Get current SDL window size (always, not just for fullscreen windows)
  SDL_Window* sdlWin = SDL_GetMouseFocus();
  if (!sdlWin) sdlWin = SDL_GetKeyboardFocus();
  int sdlW = 0, sdlH = 0;
  if (sdlWin) SDL_GetWindowSize(sdlWin, &sdlW, &sdlH);
  if (sdlW > 0 && sdlH > 0) {
    m_screenWidth = sdlW;
    m_screenHeight = sdlH;
  }
  
  // Update displayOverride for all fullscreen windows to match new size.
  for (auto& win : windows) {
    if (win.fullscreen && win.parentHandle == 0 && win.visible) {
      if (sdlW > 0 && sdlH > 0) {
        win.displayOverride = {0, 0, sdlW, sdlH};
        LOG_INFO << "[Desktop] SyncDisplayOverride: SDL window "
                 << sdlW << "x" << sdlH << std::endl;
        win.needsRepaint = true;
      }
    }
  }
  needsRepaint = true;
}

void Desktop::SetResolution(int w, int h) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  
  // Clamp virtual desktop size to minimum physical window size so mouse 
  // coordinate inputs (mouseX/mouseY) are not clamped/truncated.
  int clampedW = std::max(w, m_minWindowWidth);
  int clampedH = std::max(h, m_minWindowHeight);
  
  LOG_INFO << "[Desktop] Resizing virtual desktop to " << clampedW << "x" << clampedH << " (guest: " << w << "x" << h << ")" << std::endl;
  m_screenWidth = clampedW;
  m_screenHeight = clampedH;
  for (auto& win : windows) {
    if (win.fullscreen && !win.hostFullscreenOverride) {
      win.rect.x = 0;
      win.rect.y = 0;
      win.rect.w = w;      // Keep guest window rect at guest resolution!
      win.rect.h = h;
      win.displayOverride = {0, 0, clampedW, clampedH};
      win.needsRepaint = true;
    } else if (win.hostFullscreenOverride) {
      win.displayOverride = {0, 0, clampedW, clampedH};
      win.needsRepaint = true;
    }
  }
  needsRepaint = true;
}

void Desktop::SetInternalResolution(int w, int h) {
  if (w <= 0 || h <= 0) return;
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  m_screenWidth = w;
  m_screenHeight = h;
  m_minWindowWidth = w;
  m_minWindowHeight = h;
  for (auto& win : windows) {
    if (win.fullscreen && !win.hostFullscreenOverride) {
      win.rect.x = 0;
      win.rect.y = 0;
      win.rect.w = w;
      win.rect.h = h;
      win.displayOverride = {0, 0, w, h};
      win.needsRepaint = true;
    } else if (win.hostFullscreenOverride) {
      win.displayOverride = {0, 0, w, h};
      win.needsRepaint = true;
    }
  }
  needsRepaint = true;
}

void Desktop::SetGuestDisplayMode(int w, int h) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  const bool scaled = w > 0 && h > 0 && (w < m_screenWidth || h < m_screenHeight);
  m_guestModeWidth = scaled ? w : 0;
  m_guestModeHeight = scaled ? h : 0;
  for (auto& win : windows) ApplyGuestModeFullscreen(win);
}

void Desktop::PromoteTopLevelFullscreen(uint32_t handle) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* target = GetWindow(handle);
  if (!target || target->parentHandle != 0 ||
      target->rect.w < 100 || target->rect.h < 100) {
    return;
  }
  if (target->fullscreen && target->hostFullscreenOverride) {
    return;
  }
  if (GetInstance() &&
      GetInstance()->GetGameSettings().forceTopLevelFullscreenLock) {
    if (target->className == "ConsoleWindowClass") {
      return;
    }
    for (const auto& w : windows) {
      if (w.handle != handle && w.visible && w.hostFullscreenOverride) {
        return;
      }
    }
  }
  for (auto& w : windows) {
    if (w.handle != handle && w.hostFullscreenOverride) {
      w.fullscreen = false;
      w.hostFullscreenOverride = false;
      w.displayOverride = {0, 0, 0, 0};
      w.needsRepaint = true;
    }
  }
  target->fullscreen = true;
  target->hostFullscreenOverride = true;
  target->displayOverride = {0, 0, m_screenWidth, m_screenHeight};
  target->needsRepaint = true;
  KeepLockedFullscreenOnTop();
  if (m_isRemote) {
    SetFullscreenReq req{handle, 2};
    SendRemote(DesktopOp::SetFullscreen, &req, sizeof(req));
  }
  LOG_INFO << "[Desktop] Promoted top-level window " << target->handle
           << " to fullscreen (" << target->rect.w << "x" << target->rect.h
           << " -> display: " << m_screenWidth << "x" << m_screenHeight << ")" << std::endl;
}

void Desktop::DemoteTopLevelFullscreen(uint32_t handle) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win || !win->hostFullscreenOverride) return;
  win->fullscreen = false;
  win->hostFullscreenOverride = false;
  win->displayOverride = {0, 0, 0, 0};
  win->needsRepaint = true;
  needsRepaint = true;
}

void Desktop::KeepLockedFullscreenOnTop() {
  if (!GetInstance()) return;
  const auto& settings = GetInstance()->GetGameSettings();
  if (!settings.forceTopLevelFullscreen || !settings.forceTopLevelFullscreenLock) return;
  for (size_t i = 0; i < windows.size(); ++i) {
    if (windows[i].parentHandle == 0 && windows[i].hostFullscreenOverride) {
      if (i + 1 < windows.size()) {
        VirtualWindow locked = std::move(windows[i]);
        windows.erase(windows.begin() + (ptrdiff_t)i);
        windows.push_back(std::move(locked));
        needsRepaint = true;
      }
      return;
    }
  }
}

void Desktop::ApplyGuestModeFullscreen(VirtualWindow& win) {
  if (m_guestModeWidth <= 0 || m_guestModeHeight <= 0) return;
  if (win.parentHandle != 0 || win.fullscreen || !(win.style & 0x80000000u)) return; // WS_POPUP
  if (win.rect.x != 0 || win.rect.y != 0 ||
      win.rect.w < m_guestModeWidth || win.rect.h < m_guestModeHeight) return;
  // Guest rect stays at the mode's size; only the presentation is scaled.
  win.fullscreen = true;
  win.displayOverride = {0, 0, m_screenWidth, m_screenHeight};
  win.needsRepaint = true;
  LOG_INFO << "[Desktop] Window " << win.handle << " covers guest mode " << m_guestModeWidth << "x"
           << m_guestModeHeight << ": presenting fullscreen at " << m_screenWidth << "x" << m_screenHeight << std::endl;
}

void Desktop::ComputeFramebufferScale(int guestW, int guestH,
                                         int windowW, int windowH,
                                         int& outOffX, int& outOffY,
                                         float& outScaleX, float& outScaleY) const {
    outOffX = 0;
    outOffY = 0;
    outScaleX = 1.0f;
    outScaleY = 1.0f;

    if (guestW <= 0 || guestH <= 0 || windowW <= 0 || windowH <= 0) return;

    switch (m_scaleMode) {
    case ScaleMode::None:
        // 1:1, no scaling.  The window should be the guest size.
        break;

    case ScaleMode::Stretch:
        // Fill the entire window, ignoring aspect ratio.
        outScaleX = (float)windowW / (float)guestW;
        outScaleY = (float)windowH / (float)guestH;
        break;

    case ScaleMode::Integer: {
        // Largest integer scale that fits in the window, centred.
        int sx = windowW / guestW;
        int sy = windowH / guestH;
        int s = std::max(1, std::min(sx, sy));
        outScaleX = (float)s;
        outScaleY = (float)s;
        int scaledW = guestW * s;
        int scaledH = guestH * s;
        outOffX = (windowW - scaledW) / 2;
        outOffY = (windowH - scaledH) / 2;
        break;
    }

    case ScaleMode::Aspect: {
        // Scale to fit while preserving aspect ratio.
        float scaleX = (float)windowW / (float)guestW;
        float scaleY = (float)windowH / (float)guestH;
        float s = std::min(scaleX, scaleY);
        outScaleX = s;
        outScaleY = s;
        int scaledW = (int)(guestW * s);
        int scaledH = (int)(guestH * s);
        outOffX = (windowW - scaledW) / 2;
        outOffY = (windowH - scaledH) / 2;
        break;
    }
    }

    if (m_zoom > 1.0f) {
        // Enlarge about the centre of the drawn picture's window.
        const float cx = windowW * 0.5f, cy = windowH * 0.5f;
        outOffX = (int)(cx - (cx - outOffX) * m_zoom);
        outOffY = (int)(cy - (cy - outOffY) * m_zoom);
        outScaleX *= m_zoom;
        outScaleY *= m_zoom;
    }
}

void Desktop::MapWindowToFramebuffer(int guestW, int guestH,
                                       int windowW, int windowH,
                                       int winX, int winY,
                                       int& outGuestX, int& outGuestY) const {
    int offX, offY;
    float scaleX, scaleY;
    ComputeFramebufferScale(guestW, guestH, windowW, windowH, offX, offY, scaleX, scaleY);

    if (scaleX == 0.0f || scaleY == 0.0f) {
        outGuestX = winX;
        outGuestY = winY;
        return;
    }

    outGuestX = (int)((winX - offX) / scaleX + 1e-4f);
    outGuestY = (int)((winY - offY) / scaleY + 1e-4f);

    // Clamp to guest framebuffer bounds.
    if (outGuestX < 0) outGuestX = 0;
    if (outGuestY < 0) outGuestY = 0;
    if (outGuestX >= guestW) outGuestX = guestW - 1;
    if (outGuestY >= guestH) outGuestY = guestH - 1;
}

void Desktop::UpdateFullscreenWindowSize(uint32_t handle, int width, int height) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow* win = GetWindow(handle);
  if (!win) return;
  
  if (win->fullscreen && !win->hostFullscreenOverride) {
    win->rect.x = 0;
    win->rect.y = 0;
    win->rect.w = width;   // Keep guest window rect at guest resolution!
    win->rect.h = height;
    int physicalW = std::max(width, m_minWindowWidth);
    int physicalH = std::max(height, m_minWindowHeight);
    win->displayOverride = {0, 0, physicalW, physicalH};
    // A display mode change repaints the whole screen, so GDI output drawn
    // before it is gone. gdiAccum composites over the DDraw framebuffer; keeping
    // it leaves a stale pre-mode-switch blit on top (Tribes: black 640x480 DIB
    // over the 800x600 menu).
    if (!win->gdiAccum.empty()) {
      LOG_INFO << "[Desktop] Mode change: dropping stale GDI layer "
               << win->gdiAccumW << "x" << win->gdiAccumH
               << " on window " << handle << std::endl;
      win->gdiAccum.clear();
      win->gdiAccum.shrink_to_fit();
      win->gdiAccumW = 0;
      win->gdiAccumH = 0;
      win->gdiAccumDirty = false;
    }
    if (win->fbWidth > 0 || win->fbHeight > 0) {
      win->fbWidth = 0;
      win->fbHeight = 0;
    }
    LOG_INFO << "[Desktop] Updated fullscreen window " << handle 
             << " virtual rect to " << width << "x" << height 
             << " (displayOverride: " << physicalW << "x" << physicalH << ")" << std::endl;
    win->needsRepaint = true;
  } else if (win->hostFullscreenOverride) {
    // Keep win->rect at the game's original size so client-area DDraw/GDI
    // blits stay at native game resolution while displayOverride scales it.
    int physicalW = std::max(width, m_minWindowWidth);
    int physicalH = std::max(height, m_minWindowHeight);
    win->displayOverride = {0, 0, physicalW, physicalH};
    win->needsRepaint = true;
  }
}

void Desktop::CycleTopLevelWindow(int direction) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);

  if (windows.empty()) return;

  std::vector<size_t> topLevelIdx;
  topLevelIdx.reserve(windows.size());
  for (size_t i = 0; i < windows.size(); ++i) {
    if (windows[i].parentHandle == 0 && windows[i].visible) {
      topLevelIdx.push_back(i);
    }
  }
  if (topLevelIdx.size() < 2) return;

  auto resolveTopLevel = [&](uint32_t hwnd) -> uint32_t {
    if (hwnd == 0) return 0;
    VirtualWindow* w = GetWindow(hwnd);
    while (w && w->parentHandle != 0) {
      w = GetWindow(w->parentHandle);
    }
    return w ? w->handle : 0;
  };

  uint32_t focusedTop = resolveTopLevel(GetFocusedWindow());
  int currentPos = -1;
  for (size_t i = 0; i < topLevelIdx.size(); ++i) {
    if (windows[topLevelIdx[i]].handle == focusedTop) {
      currentPos = (int)i;
      break;
    }
  }
  if (currentPos < 0) {
    uint32_t topmostHandle = 0;
    for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
      if (it->parentHandle == 0 && it->visible) {
        topmostHandle = it->handle;
        break;
      }
    }
    for (size_t i = 0; i < topLevelIdx.size(); ++i) {
      if (windows[topLevelIdx[i]].handle == topmostHandle) {
        currentPos = (int)i;
        break;
      }
    }
    if (currentPos < 0) currentPos = (int)topLevelIdx.size() - 1;
  }

  int step = (direction >= 0) ? 1 : -1;
  int nextPos = (currentPos + step + (int)topLevelIdx.size()) % (int)topLevelIdx.size();
  size_t targetIdx = topLevelIdx[(size_t)nextPos];
  uint32_t targetHandle = windows[targetIdx].handle;

  SetWindowZOrder(targetHandle, 0 /* HWND_TOP */);

  SetActiveWindow((void*)(uintptr_t)targetHandle);
  SetFocus((void*)(uintptr_t)targetHandle);
  needsRepaint = true;

  LOG_INFO << "[Desktop] CycleTopLevelWindow dir=" << direction
           << " -> hwnd=" << targetHandle << std::endl;
}

void Desktop::InvalidateWindow(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    VirtualWindow* win = GetWindow(handle);
    if (!win) return;
    win->needsRepaint = true;
    // Without WS_CLIPCHILDREN, a parent repaint covers its children's retained
    // gdiAccum layers (BlitToGdiAccum::coverChildren), so visible children must
    // also be marked dirty to repaint on top of the parent.
    if (!(win->style & 0x02000000u /* WS_CLIPCHILDREN */) && !win->children.empty()) {
        std::vector<uint32_t> stack = win->children;
        while (!stack.empty()) {
            uint32_t childHandle = stack.back();
            stack.pop_back();
            VirtualWindow* child = GetWindow(childHandle);
            if (!child || !child->visible) continue;
            child->needsRepaint = true;
            if (!(child->style & 0x02000000u /* WS_CLIPCHILDREN */)) {
                for (uint32_t gc : child->children) stack.push_back(gc);
            }
        }
    }
}

void Desktop::ClearWindowCommands(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_isRemote) {
        GenericHandleReq req = {handle};
        SendRemote(DesktopOp::ClearCommands, &req, sizeof(req));
    }
    for (auto& win : windows) {
        if (win.handle == handle) {
            win.commands.clear();
            return;
        }
    }
}

void Desktop::BeginPaintBatch(uint32_t handle, const SDL_Rect* clip) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_isRemote) {
        PaintBatchReq req = {};
        req.handle = handle;
        if (clip) {
            req.x = clip->x; req.y = clip->y; req.w = clip->w; req.h = clip->h;
            req.clipped = 1;
        }
        PacketHeader header = {DesktopOp::BeginPaintBatch, sizeof(req)};
        uint8_t buffer[sizeof(header) + sizeof(req)];
        std::memcpy(buffer, &header, sizeof(header));
        std::memcpy(buffer + sizeof(header), &req, sizeof(req));
        SendPacket(m_pipe, buffer, sizeof(buffer));
        return;
    }
    VirtualWindow* win = GetWindow(handle);
    if (win) {
        win->paintBatch.clear();
        win->paintBatchActive = true;
        win->paintBatchClipped = clip && clip->w > 0 && clip->h > 0;
        win->paintBatchClip = win->paintBatchClipped ? *clip : SDL_Rect{0, 0, 0, 0};
    }
}

namespace {

bool CmdInside(const DrawCmd& c, const SDL_Rect& r) {
    return c.x >= r.x && c.y >= r.y && c.x + c.w <= r.x + r.w && c.y + c.h <= r.y + r.h;
}

// A paint of a partial update region, as Windows clips it: what lies outside
// the region stays as the previous paints left it. The old commands wholly
// inside the region go, the new ones are clipped to it, and a new 1:1 bitmap
// piece is written into an old bitmap that covers it instead of being appended
// (a VCL form redraws its whole background image for each hovered label).
void MergeClippedPaint(std::vector<DrawCmd>& commands, std::vector<DrawCmd>& batch, const SDL_Rect& clip) {
    commands.erase(std::remove_if(commands.begin(), commands.end(),
                                  [&](const DrawCmd& c) { return CmdInside(c, clip); }),
                   commands.end());
    for (DrawCmd& cmd : batch) {
        SDL_Rect r = {cmd.x, cmd.y, cmd.w, cmd.h}, out;
        if (cmd.type == DrawCmd::RECT) {
            if (!SDL_GetRectIntersection(&r, &clip, &out)) continue;
            cmd.x = out.x; cmd.y = out.y; cmd.w = out.w; cmd.h = out.h;
        } else if (cmd.type == DrawCmd::BITMAP && cmd.w == cmd.bitmapWidth && cmd.h == cmd.bitmapHeight &&
                   cmd.bitmapData.size() >= (size_t)cmd.w * cmd.h * 4) {
            if (!SDL_GetRectIntersection(&r, &clip, &out)) continue;
            if (out.w != cmd.w || out.h != cmd.h) {
                std::vector<uint8_t> px((size_t)out.w * out.h * 4);
                for (int y = 0; y < out.h; ++y)
                    std::memcpy(px.data() + (size_t)y * out.w * 4,
                                cmd.bitmapData.data() + ((size_t)(out.y - cmd.y + y) * cmd.w + (out.x - cmd.x)) * 4,
                                (size_t)out.w * 4);
                cmd.bitmapData = std::move(px);
                cmd.x = out.x; cmd.y = out.y; cmd.w = cmd.bitmapWidth = out.w; cmd.h = cmd.bitmapHeight = out.h;
            }
            if (!cmd.overlay) {
                bool merged = false;
                for (DrawCmd& old : commands) {
                    if (old.type != DrawCmd::BITMAP || old.overlay || old.w != old.bitmapWidth ||
                        old.h != old.bitmapHeight || old.bitmapData.size() < (size_t)old.w * old.h * 4)
                        continue;
                    if (!CmdInside(cmd, SDL_Rect{old.x, old.y, old.w, old.h})) continue;
                    for (int y = 0; y < cmd.h; ++y)
                        std::memcpy(old.bitmapData.data() + ((size_t)(cmd.y - old.y + y) * old.w + (cmd.x - old.x)) * 4,
                                    cmd.bitmapData.data() + (size_t)y * cmd.w * 4, (size_t)cmd.w * 4);
                    merged = true;
                    break;
                }
                if (merged) continue;
            }
        }
        commands.push_back(std::move(cmd));
    }
}

} // namespace

void Desktop::EndPaintBatch(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_isRemote) {
        GenericHandleReq req;
        req.handle = handle;
        PacketHeader header = {DesktopOp::EndPaintBatch, sizeof(req)};
        uint8_t buffer[sizeof(header) + sizeof(req)];
        std::memcpy(buffer, &header, sizeof(header));
        std::memcpy(buffer + sizeof(header), &req, sizeof(req));
        SendPacket(m_pipe, buffer, sizeof(buffer));
        return;
    }
    VirtualWindow* win = GetWindow(handle);
    if (win && win->paintBatchActive) {
        // Atomically replace the command list with the batched paint commands.
        // Old commands (from previous paint cycles) are discarded — the new
        // batch is a complete repaint. The render thread sees either all-old
        // or all-new content, never a partial mix that causes flashing.
        if (win->paintBatchClipped)
            MergeClippedPaint(win->commands, win->paintBatch, win->paintBatchClip);
        else
            win->commands = std::move(win->paintBatch);
        win->paintBatch.clear();
        win->paintBatchActive = false;
        win->paintBatchClipped = false;
    }
}

void Desktop::ValidateWindow(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    for (auto& win : windows) {
        if (win.handle == handle) {
            win.needsRepaint = false;
            return;
        }
    }
}

bool Desktop::DoesWindowNeedRepaint(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    for (const auto& win : windows) {
        if (win.handle == handle) {
            return win.needsRepaint;
        }
    }
    return false;
}

bool Desktop::IsCoveredFromAbove(uint32_t handle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    const VirtualWindow* root = GetWindow(handle);
    for (int depth = 0; root && root->parentHandle != 0 && depth < 64; ++depth)
        root = GetWindow(root->parentHandle);
    if (!root || root->rect.w <= 0 || root->rect.h <= 0) return false;
    const SDL_Rect r = root->rect;
    bool above = false;
    for (const auto& w : windows) {  // back to front
        if (w.handle == root->handle) { above = true; continue; }
        if (!above || w.parentHandle != 0 || !w.visible) continue;
        if (w.fullscreen) return true;
        if (w.rect.x <= r.x && w.rect.y <= r.y &&
            w.rect.x + w.rect.w >= r.x + r.w && w.rect.y + w.rect.h >= r.y + r.h)
            return true;
    }
    return false;
}

void Desktop::BringWindowToFront(uint32_t handle) {
    SetWindowZOrder(handle, 0 /* HWND_TOP */);
}

void Desktop::SetWindowZOrder(uint32_t handle, uint32_t insertAfter) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_isRemote && insertAfter == 0) {
        GenericHandleReq req = {handle};
        SendRemote(DesktopOp::BringToFront, &req, sizeof(req));
    }

    VirtualWindow* target = GetWindow(handle);
    if (!target) return;

    // Child window: reorder within parent->children (back() is topmost).
    if (target->parentHandle != 0) {
        VirtualWindow* parent = GetWindow(target->parentHandle);
        if (!parent) return;
        auto& c = parent->children;
        auto it = std::find(c.begin(), c.end(), handle);
        if (it == c.end()) return;
        if (insertAfter == handle) return;
        c.erase(it);
        if (insertAfter == 0 || insertAfter == 0xFFFFFFFFu) {
            c.push_back(handle);
        } else if (insertAfter == 1) {
            c.insert(c.begin(), handle);
        } else if (insertAfter == 0xFFFFFFFEu) {
            c.push_back(handle);
        } else {
            auto afterIt = std::find(c.begin(), c.end(), insertAfter);
            if (afterIt != c.end()) c.insert(afterIt, handle);
            else c.push_back(handle);
        }
        needsRepaint = true;
        return;
    }

    // Top-level window: reorder within windows (back() is topmost).
    // WS_EX_TOPMOST (0x8) windows form a band above non-topmost windows.
    constexpr uint32_t kWsExTopMost = 0x00000008u;
    size_t idx = SIZE_MAX;
    for (size_t i = 0; i < windows.size(); ++i) {
        if (windows[i].handle == handle) { idx = i; break; }
    }
    if (idx == SIZE_MAX) return;
    if (insertAfter == handle) return;
    auto setOwnedBand = [&](uint32_t root, bool topmost) {
        bool changed = false;
        for (auto& w : windows) {
            if (w.parentHandle != 0) continue;
            uint32_t ancestor = w.handle;
            for (size_t guard = 0; ancestor && guard <= windows.size(); ++guard) {
                if (ancestor == root) {
                    const uint32_t ex = topmost ? w.extStyle | kWsExTopMost : w.extStyle & ~kWsExTopMost;
                    changed |= ex != w.extStyle;
                    w.extStyle = ex;
                    break;
                }
                const VirtualWindow* owner = GetWindow(ancestor);
                ancestor = owner ? owner->ownerHandle : 0;
            }
        }
        if (changed) {
            std::stable_partition(windows.begin(), windows.end(), [&](const VirtualWindow& w) {
                return w.parentHandle != 0 || !(w.extStyle & kWsExTopMost);
            });
        }
    };
    // Demoting an owned popup also demotes its topmost owners and their popups.
    uint32_t demoteRoot = handle;
    for (size_t guard = 0; guard <= windows.size(); ++guard) {
        const VirtualWindow* root = GetWindow(demoteRoot);
        const VirtualWindow* owner = root ? GetWindow(root->ownerHandle) : nullptr;
        if (!owner || !(owner->extStyle & kWsExTopMost)) break;
        demoteRoot = owner->handle;
    }
    // HWND_NOTOPMOST has no effect on a window that is already non-topmost
    // itself, but still demotes any topmost popups it owns.
    if (insertAfter == 0xFFFFFFFEu && !(windows[idx].extStyle & kWsExTopMost)) {
        setOwnedBand(demoteRoot, false);
        KeepOwnedAboveOwners();
        needsRepaint = true;
        return;
    }

    const bool wasTopmost = (windows[idx].extStyle & kWsExTopMost) != 0;
    VirtualWindow moved = windows[idx];
    windows.erase(windows.begin() + (ptrdiff_t)idx);

    auto firstTopMostPos = [&]() -> size_t {
        for (size_t i = 0; i < windows.size(); ++i) {
            if (windows[i].parentHandle == 0 && (windows[i].extStyle & kWsExTopMost)) return i;
        }
        return windows.size();
    };

    size_t dest = windows.size();
    if (insertAfter == 0xFFFFFFFFu) { // HWND_TOPMOST
        moved.extStyle |= kWsExTopMost;
        dest = windows.size();
    } else if (insertAfter == 0xFFFFFFFEu) { // HWND_NOTOPMOST
        moved.extStyle &= ~kWsExTopMost;
        dest = firstTopMostPos();
    } else if (insertAfter == 0) { // HWND_TOP
        dest = (moved.extStyle & kWsExTopMost) ? windows.size() : firstTopMostPos();
        // A popup raised to the top must remain above its topmost owner.
        for (size_t i = dest; i < windows.size(); ++i) {
            if (windows[i].handle == moved.ownerHandle) {
                moved.extStyle |= kWsExTopMost;
                dest = i + 1;
                break;
            }
        }
    } else if (insertAfter == 1) { // HWND_BOTTOM
        moved.extStyle &= ~kWsExTopMost;
        dest = 0;
    } else {
        size_t afterIdx = SIZE_MAX;
        for (size_t i = 0; i < windows.size(); ++i) {
            if (windows[i].handle == insertAfter && windows[i].parentHandle == 0) {
                afterIdx = i;
                break;
            }
        }
        if (afterIdx != SIZE_MAX) {
            if (windows[afterIdx].extStyle & kWsExTopMost) {
                // Behind the last topmost window is the boundary between
                // bands: retain the moved window's existing topmost state.
                for (size_t i = afterIdx; i > 0;) {
                    const auto& next = windows[--i];
                    if (next.parentHandle != 0) continue;
                    if (next.extStyle & kWsExTopMost) moved.extStyle |= kWsExTopMost;
                    break;
                }
            } else {
                moved.extStyle &= ~kWsExTopMost;
            }
            dest = afterIdx;
        } else {
            dest = (moved.extStyle & kWsExTopMost) ? windows.size() : firstTopMostPos();
        }
    }

    windows.insert(windows.begin() + (ptrdiff_t)dest, moved);
    if (moved.extStyle & kWsExTopMost) setOwnedBand(handle, true);
    else if (wasTopmost || insertAfter == 1 || insertAfter == 0xFFFFFFFEu)
        setOwnedBand(demoteRoot, false);
    KeepOwnedAboveOwners();
    KeepLockedFullscreenOnTop();
    needsRepaint = true;
}

// Windows keeps an owned window above its owner: raising the owner brings the
// windows it owns up with it, in their order. A topmost owner can't lift a
// non-topmost owned window out of its band.
void Desktop::KeepOwnedAboveOwners() {
    constexpr uint32_t kWsExTopMost = 0x00000008u;
    for (size_t guard = 0; guard <= windows.size(); ++guard) {
        bool changed = false;
        for (size_t o = 0; o < windows.size() && !changed; ++o) {
            if (windows[o].parentHandle != 0) continue;
            const uint32_t owner = windows[o].handle;
            const bool ownerTopMost = (windows[o].extStyle & kWsExTopMost) != 0;
            std::vector<VirtualWindow> below;
            for (size_t i = 0; i < o; ++i) {
                const VirtualWindow& w = windows[i];
                if (w.parentHandle == 0 && w.ownerHandle == owner && ((w.extStyle & kWsExTopMost) != 0) == ownerTopMost)
                {
                    below.push_back(std::move(windows[i]));
                    windows[i].handle = 0; // erased below
                }
            }
            if (below.empty()) continue;
            windows.erase(std::remove_if(windows.begin(), windows.begin() + (ptrdiff_t)o,
                                         [](const VirtualWindow& w) { return w.handle == 0; }),
                          windows.begin() + (ptrdiff_t)o);
            const size_t ownerIdx = o - below.size();
            windows.insert(windows.begin() + (ptrdiff_t)ownerIdx + 1,
                           std::make_move_iterator(below.begin()), std::make_move_iterator(below.end()));
            changed = true;
        }
        if (!changed) return;
    }
}

uint32_t Desktop::ResolveTopLevelWindow(uint32_t ddrawHwnd, uint32_t focusedWindow, bool preferVisible) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
    static uint32_t s_lastResolveTopLevelLogTick = 0;
    static int s_resolveTopLevelLogBudget = 0;
    auto shouldLogResolve = [&]() -> bool {
        if (s_resolveTopLevelLogBudget >= 1) return false;
        uint32_t now = SDL_GetTicks();
        if (now - s_lastResolveTopLevelLogTick < 1000) return false;
        s_lastResolveTopLevelLogTick = now;
        s_resolveTopLevelLogBudget++;
        return true;
    };
    bool logResolve = shouldLogResolve();

    auto getLocalWindow = [&](uint32_t hwnd) -> const VirtualWindow* {
        for (const auto& win : windows) {
            if (win.handle == hwnd) return &win;
        }
        return nullptr;
    };

    auto hasWindow = [&](uint32_t hwnd, bool requireVisible) -> bool {
        if (hwnd == 0) return false;
        const VirtualWindow* win = getLocalWindow(hwnd);
        if (!win) return false;
        if (!requireVisible) return true;
        // IsWindowVisible semantics: a hidden ancestor hides the window. Half-Life
        // hides its launcher dialog in-game, but a static on it kept its own flag,
        // stayed the DirectDraw/keyboard target, and swallowed every key.
        // Only WS_CHILD windows inherit visibility: Half-Life's game view is a
        // WS_POPUP owned by the hidden launcher (parentHandle holds the owner)
        // and stays visible on its own.
        for (size_t depth = 0; win && depth <= windows.size(); ++depth) {
            if (!win->visible) return false;
            if (win->parentHandle == 0 || !(win->style & 0x40000000u /* WS_CHILD */)) return true;
            win = getLocalWindow(win->parentHandle);
        }
        return win != nullptr;
    };

    auto isFallbackDirectDrawWindow = [&](uint32_t hwnd) -> bool {
        const VirtualWindow* win = getLocalWindow(hwnd);
        return win && win->title == "DirectDraw" && win->className == "DirectDraw";
    };

    // Debug: log what the ddrawHwnd window actually looks like
    if (ddrawHwnd != 0) {
        const VirtualWindow* dw = getLocalWindow(ddrawHwnd);
        if (dw) {
            bool isFB = isFallbackDirectDrawWindow(ddrawHwnd);
            if (logResolve) {
                LOG_INFO << "[Desktop] ResolveTopLevelWindow: ddrawHwnd=0x" << std::hex << ddrawHwnd
                         << " title='" << dw->title << "' class='" << dw->className << "'"
                         << " visible=" << dw->visible << " parent=0x" << dw->parentHandle
                         << " isFallback=" << (isFB ? "yes" : "no") << std::dec << std::endl;
            }
        } else {
            if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: ddrawHwnd=0x" << std::hex << ddrawHwnd << " NOT FOUND in windows list" << std::dec << std::endl;
        }
    }
    if (focusedWindow != 0) {
        const VirtualWindow* fw = getLocalWindow(focusedWindow);
        if (fw) {
            bool isFB = isFallbackDirectDrawWindow(focusedWindow);
            if (logResolve) {
                LOG_INFO << "[Desktop] ResolveTopLevelWindow: focusedWindow=0x" << std::hex << focusedWindow
                         << " title='" << fw->title << "' class='" << fw->className << "'"
                         << " visible=" << fw->visible
                         << " isFallback=" << (isFB ? "yes" : "no") << std::dec << std::endl;
            }
        }
    }

    if (hasWindow(ddrawHwnd, preferVisible) && !isFallbackDirectDrawWindow(ddrawHwnd)) {
        if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning ddrawHwnd=0x" << std::hex << ddrawHwnd << std::dec << " (not fallback)" << std::endl;
        return ddrawHwnd;
    }
    if (hasWindow(focusedWindow, preferVisible) && !isFallbackDirectDrawWindow(focusedWindow)) {
        if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning focusedWindow=0x" << std::hex << focusedWindow << std::dec << " (not fallback)" << std::endl;
        return focusedWindow;
    }

    // Grab all top-level windows
    std::vector<uint32_t> tops;
    for (const auto& win : windows) {
        if (win.parentHandle == 0 && win.visible) {
            if (logResolve) {
                LOG_INFO << "[Desktop] ResolveTopLevelWindow: candidate top-level visible hwnd=0x" << std::hex << win.handle
                         << " title='" << win.title << "' class='" << win.className << "'" << std::dec << std::endl;
            }
            tops.push_back(win.handle);
        }
    }

    for (auto it = tops.rbegin(); it != tops.rend(); ++it) {
        const VirtualWindow* w = getLocalWindow(*it);
        bool isFallback = isFallbackDirectDrawWindow(*it);
        if (logResolve) {
            LOG_INFO << "[Desktop] ResolveTopLevelWindow: checking hwnd=0x" << std::hex << *it 
                     << " title='" << (w ? w->title : "?") << "' fallback=" << (isFallback ? "yes" : "no")
                     << std::dec << std::endl;
        }
        if (hasWindow(*it, preferVisible) && !isFallback) return *it;
    }

    if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: no non-fallback visible window found, trying fallbacks" << std::endl;
    if (hasWindow(ddrawHwnd, preferVisible)) {
        if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning ddrawHwnd as fallback=0x" << std::hex << ddrawHwnd << std::dec << std::endl;
        return ddrawHwnd;
    }
    if (hasWindow(focusedWindow, preferVisible)) {
        if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning focusedWindow as fallback=0x" << std::hex << focusedWindow << std::dec << std::endl;
        return focusedWindow;
    }
    for (auto it = tops.rbegin(); it != tops.rend(); ++it) {
        if (hasWindow(*it, preferVisible)) {
            if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning top-level fallback=0x" << std::hex << *it << std::dec << std::endl;
            return *it;
        }
    }

    if (preferVisible) {
        std::vector<uint32_t> allTops;
        for (const auto& win : windows) {
            if (win.parentHandle == 0) {
                allTops.push_back(win.handle);
            }
        }
        for (auto it = allTops.rbegin(); it != allTops.rend(); ++it) {
            if (hasWindow(*it, false) && !isFallbackDirectDrawWindow(*it)) {
                if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning non-visible top-level=0x" << std::hex << *it << std::dec << std::endl;
                return *it;
            }
        }
        if (hasWindow(ddrawHwnd, false)) {
            if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning non-visible ddrawHwnd=0x" << std::hex << ddrawHwnd << std::dec << std::endl;
            return ddrawHwnd;
        }
        if (hasWindow(focusedWindow, false)) {
            if (logResolve) LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning non-visible focusedWindow=0x" << std::hex << focusedWindow << std::dec << std::endl;
            return focusedWindow;
        }
        for (auto it = allTops.rbegin(); it != allTops.rend(); ++it) {
            if (hasWindow(*it, false)) {
                LOG_INFO << "[Desktop] ResolveTopLevelWindow: returning non-visible top-level alt=0x" << std::hex << *it << std::dec << std::endl;
                return *it;
            }
        }
    }
    LOG_INFO << "[Desktop] ResolveTopLevelWindow: NO WINDOW FOUND" << std::endl;
    return 0;
}

uint32_t Desktop::ResolveKeyboardTarget(uint32_t ddrawHwnd, uint32_t focusedWindow) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);

    auto getLocalWindow = [&](uint32_t hwnd) -> const VirtualWindow* {
        for (const auto& win : windows) {
            if (win.handle == hwnd) return &win;
        }
        return nullptr;
    };

    auto hasWindow = [&](uint32_t hwnd, bool requireVisible) -> bool {
        if (hwnd == 0) return false;
        const VirtualWindow* win = getLocalWindow(hwnd);
        if (!win) return false;
        if (!requireVisible) return true;
        // IsWindowVisible semantics: a hidden ancestor hides the window. Half-Life
        // hides its launcher dialog in-game, but a static on it kept its own flag,
        // stayed the DirectDraw/keyboard target, and swallowed every key.
        // Only WS_CHILD windows inherit visibility: Half-Life's game view is a
        // WS_POPUP owned by the hidden launcher (parentHandle holds the owner)
        // and stays visible on its own.
        for (size_t depth = 0; win && depth <= windows.size(); ++depth) {
            if (!win->visible) return false;
            if (win->parentHandle == 0 || !(win->style & 0x40000000u /* WS_CHILD */)) return true;
            win = getLocalWindow(win->parentHandle);
        }
        return win != nullptr;
    };

    // A hidden WS_CHILD whose top-level ancestor is visible (e.g. an MFC CView
    // hidden when DirectDraw takes over) still receives keyboard input via SetFocus,
    // whereas a child of a hidden top-level window (e.g. Half-Life's launcher) does not.
    auto hasVisibleTopAncestor = [&](uint32_t hwnd) -> bool {
        if (hwnd == 0) return false;
        const VirtualWindow* win = getLocalWindow(hwnd);
        for (size_t depth = 0; win && depth <= windows.size(); ++depth) {
            if (win->parentHandle == 0 || !(win->style & 0x40000000u /* WS_CHILD */)) {
                return win->visible;
            }
            win = getLocalWindow(win->parentHandle);
        }
        return false;
    };

    auto isFallbackDirectDrawWindow = [&](uint32_t hwnd) -> bool {
        const VirtualWindow* win = getLocalWindow(hwnd);
        return win && win->title == "DirectDraw" && win->className == "DirectDraw";
    };

    if ((hasWindow(focusedWindow, true) || hasVisibleTopAncestor(focusedWindow)) &&
        !isFallbackDirectDrawWindow(focusedWindow)) {
        return focusedWindow;
    }
    if (hasWindow(ddrawHwnd, true) && !isFallbackDirectDrawWindow(ddrawHwnd)) return ddrawHwnd;

    // Grab all top-level windows
    std::vector<uint32_t> tops;
    for (const auto& win : windows) {
        if (win.parentHandle == 0 && win.visible) {
            tops.push_back(win.handle);
        }
    }

    for (auto it = tops.rbegin(); it != tops.rend(); ++it) {
        if (hasWindow(*it, true) && !isFallbackDirectDrawWindow(*it)) return *it;
    }

    // If no other visible non-fallback window was found, fall back to the actual inputs
    if (hasWindow(ddrawHwnd, true)) return ddrawHwnd;
    if (hasWindow(focusedWindow, true)) return focusedWindow;

    for (auto it = tops.rbegin(); it != tops.rend(); ++it) {
        if (hasWindow(*it, true)) return *it;
    }

    return focusedWindow;
}

uint32_t Desktop::ResolveTextInputTarget(uint32_t focusedHandle) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (focusedHandle == 0) return 0;

    auto isEditClass = [](const std::string& name) -> bool {
        return name == "Edit" || name == "EDIT" || name == "atom:32769" ||
               name == "RICHEDIT" || name == "RichEdit20A" || name == "RichEdit20W";
    };

    std::function<uint32_t(uint32_t)> findEditRecursive = [&](uint32_t rootHwnd) -> uint32_t {
        VirtualWindow* root = GetWindow(rootHwnd);
        if (!root) return 0;
        if (isEditClass(root->className)) return rootHwnd;

        for (auto it = root->children.rbegin(); it != root->children.rend(); ++it) {
            uint32_t childHwnd = *it;
            VirtualWindow* child = GetWindow(childHwnd);
            if (!child || !child->visible) continue;
            uint32_t hit = findEditRecursive(childHwnd);
            if (hit != 0) return hit;
        }
        return 0;
    };

    VirtualWindow* focusWin = GetWindow(focusedHandle);
    if (!focusWin || !focusWin->visible) return focusedHandle;
    if (isEditClass(focusWin->className)) return focusedHandle;

    // If a child control (status bar, button, etc.) has focus, prefer an edit in its parent form.
    if (focusWin->parentHandle != 0) {
        uint32_t inParent = findEditRecursive(focusWin->parentHandle);
        if (inParent != 0) return inParent;
    }

    // Otherwise try within the focused window subtree.
    uint32_t inFocused = findEditRecursive(focusedHandle);
    if (inFocused != 0) return inFocused;

    return focusedHandle;
}

std::string Desktop::GetWindowTitle(uint32_t handle) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  VirtualWindow *win = GetWindow(handle);
  return win ? win->title : "";
}

// DISABLED: InjectFileDrop was buggy in fullscreen (7f633d5). Revisit later.
//void Desktop::InjectFileDrop(uint32_t hwnd, const std::vector<std::string>& files) {
//  if (files.empty()) return;
//  uint32_t totalWchars = 0;
//  for (const auto& f : files) {
//    totalWchars += (uint32_t)f.length() + 1;
//  }
//  totalWchars++;
//  uint32_t totalBytes = sizeof(ShellDropFiles) + totalWchars * sizeof(wchar_t);
//  uint32_t guestAddr = guest::alloc(totalBytes);
//  if (!guestAddr) return;
//  uint8_t* ptr = guest::ptr(guestAddr);
//  if (!ptr) return;
//  memset(ptr, 0, totalBytes);
//  ShellDropFiles* drop = reinterpret_cast<ShellDropFiles*>(ptr);
//  drop->pFiles = sizeof(ShellDropFiles);
//  drop->pt_x = 0;
//  drop->pt_y = 0;
//  drop->fNC = 0;
//  drop->fWide = 1;
//  wchar_t* dst = reinterpret_cast<wchar_t*>(ptr + drop->pFiles);
//  for (const auto& f : files) {
//    size_t len = mbstowcs(nullptr, f.c_str(), 0);
//    if (len == (size_t)-1) len = f.length();
//    wchar_t* buf = new wchar_t[len + 1];
//    mbstowcs(buf, f.c_str(), len + 1);
//    wcscpy(dst, buf);
//    dst += len + 1;
//    delete[] buf;
//  }
//  LOG_INFO << "[Desktop] InjectFileDrop: hwnd=" << hwnd << " files=" << files.size()
//           << " guestAddr=0x" << std::hex << guestAddr << std::dec << std::endl;
//  PushMessage(hwnd, 0x0233, guestAddr, 0);
//}
} // namespace User32
