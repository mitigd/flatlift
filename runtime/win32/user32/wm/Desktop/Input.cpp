// Description: Event handling (HandleEvent â€” mouse, keyboard, input dispatch)
#include "user32_internal.hpp"
#include "TreeView.h"
#include "ListView.h"
#include <SDL3/SDL.h>
#include "sdl/relative_mouse.h"
#include <string>
#include <cstdlib>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>
#include <cmath>

// ============================================================

namespace User32 {
bool Desktop::HandlePopupMenuKey(uint32_t key) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!hasActivePopup) return false;
    if (key != 0x26 && key != 0x28 && key != 0x25 && key != 0x27 &&
        key != 0x0D && key != 0x1B) return false;

    if (key == 0x25 || key == 0x1B) { // VK_LEFT / VK_ESCAPE
        if (popupParents.empty()) {
            if (key == 0x1B) hasActivePopup = false;
        } else {
            auto parent = std::move(popupParents.back());
            popupParents.pop_back();
            activePopupMenuHandle = parent.handle;
            popupX = parent.x;
            popupY = parent.y;
            popupItemRects = std::move(parent.itemRects);
            hoveredPopupItem = parent.hoveredItem;
        }
        return true;
    }

    const auto* menu = GetMenuData(activePopupMenuHandle);
    if (!menu || menu->items.empty()) return true;
    const int count = static_cast<int>(menu->items.size());
    auto selectNext = [&](int direction) {
        int index = hoveredPopupItem;
        if (index < 0) index = direction > 0 ? -1 : 0;
        for (int n = 0; n < count; ++n) {
            index = (index + direction + count) % count;
            if (!(menu->items[index].flags & 0x0800u /* MF_SEPARATOR */)) {
                hoveredPopupItem = index;
                break;
            }
        }
    };
    if (key == 0x26 || key == 0x28) { // VK_UP / VK_DOWN
        selectNext(key == 0x28 ? 1 : -1);
        return true;
    }
    if (hoveredPopupItem < 0 || hoveredPopupItem >= count) return true;
    const auto item = menu->items[hoveredPopupItem];
    if (item.flags & (0x0003u | 0x0800u)) return true; // disabled / separator
    if (item.subMenuHandle) {
        // A destroyed submenu currently has no retained menu object. Cancel
        // safely rather than leaving a modal loop on an inaccessible submenu.
        if (!GetMenuData(item.subMenuHandle)) {
            hasActivePopup = false;
            return true;
        }
        int childX = popupX, childY = popupY;
        if (hoveredPopupItem < static_cast<int>(popupItemRects.size())) {
            const auto& rect = popupItemRects[hoveredPopupItem];
            childX = rect.x + rect.w;
            childY = rect.y;
        }
        popupParents.push_back({activePopupMenuHandle, popupX, popupY,
                                std::move(popupItemRects), hoveredPopupItem});
        activePopupMenuHandle = item.subMenuHandle;
        popupX = childX;
        popupY = childY;
        popupItemRects.clear();
        hoveredPopupItem = -1;
        // Keyboard-opened submenus start with the first item selected.
        HandlePopupMenuKey(0x28);
    } else if (key == 0x0D) { // VK_RETURN
        popupSelectedId = item.id;
        popupSelectedMenu = activePopupMenuHandle;
        popupSelectedPos = hoveredPopupItem;
        if (!popupReturnCmd)
            PushMessage(activePopupOwnerWindow, 0x0111 /* WM_COMMAND */, item.id, 0);
        hasActivePopup = false;
    }
    return true;
}

void Desktop::StartWindowDrag(uint32_t hwnd, int screenX, int screenY) {
    (void)screenX;
    (void)screenY;
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if ((mouseButtonState & SDL_BUTTON_MASK(SDL_BUTTON_LEFT)) == 0) return;
    VirtualWindow* win = GetWindow(hwnd);
    if (!win || win->parentHandle != 0 || win->fullscreen) return;
    SDL_Rect hitRect = RenderedTopLevelRect(*win);
    isDragging = true;
    draggingWindowHandle = hwnd;
    dragOffsetX = mouseX - hitRect.x;
    dragOffsetY = mouseY - hitRect.y;
}

} // namespace User32
#include <functional>
#include <algorithm>
#include <cstring>
#include <iostream>

#include "user32_internal.hpp"
#include "TreeView.h"

namespace User32 {
extern void SyncHostCursorToDesktopPos(int x, int y);

// A guest-registered window class (AoE's TribeGoldSetup launcher) does its own mouse
// handling, so the host only forwards the raw mouse messages to it. Built-in control
// classes keep the host-side handling below.
static bool IsCustomGuestWindowClass(const std::string& className) {
    std::string c = className;
    std::transform(c.begin(), c.end(), c.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
    // "atom:N" names a class registered by atom. String atoms (>= 0xC000) are
    // classes the application registered (Win16 RegisterClass names, e.g.
    // Director's stage window); lower atoms are system classes (#32768...).
    if (c.rfind("atom:", 0) == 0) {
        const unsigned long atom = std::strtoul(c.c_str() + 5, nullptr, 0);
        return atom >= 0xC000;
    }
    if (c.empty() || c.rfind("msctls_", 0) == 0 || c.rfind("sys", 0) == 0 ||
        c.rfind("richedit", 0) == 0 || c.rfind("tooltips", 0) == 0 || c.rfind("rebar", 0) == 0)
        return false;
    static const char* const kBuiltin[] = {"button", "static", "edit", "listbox", "combobox", "combolbox",
                                           "scrollbar", "dialog", "#32770", "mdiclient", "toolbarwindow32",
                                           "filemanager"};
    for (const char* b : kBuiltin) if (c == b) return false;
    return true;
}

// Windows whose guest code expects raw WM_xBUTTONDOWN/UP: custom classes, plus
// dialogs a guest subclassed (MFC CFormView menus in Monster Truck Madness 2).
static bool ReceivesGuestMouseClicks(const VirtualWindow& win) {
    // A common control implemented by a guest DLL (Wine's comctl32) handles its own clicks.
    if (win.guestClassProc || IsCustomGuestWindowClass(win.className)) return true;
    std::string c = win.className;
    std::transform(c.begin(), c.end(), c.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
    if (c != "dialog" && c != "#32770") return false;
    const uint32_t proc = GetWindowProc(win.handle);
    return proc != 0 && proc < 0xF0000000u;
}

SDL_Rect Desktop::RenderedTopLevelRect(const VirtualWindow& win) const {
  SDL_Rect rect = win.rect;
  if (win.parentHandle == 0 && win.displayOverride.w > 0 && win.displayOverride.h > 0) {
    rect = win.displayOverride;
  } else {
    const float gdiScale = EffectiveGdiScale(win);
    if (gdiScale > 1.0f) {
      rect.x = (int)lroundf(rect.x * gdiScale);
      rect.y = (int)lroundf(rect.y * gdiScale);
      rect.w = (int)lroundf(rect.w * gdiScale);
      rect.h = (int)lroundf(rect.h * gdiScale);
      if (m_screenWidth > 0) {
        rect.x = (rect.w >= m_screenWidth) ? 0 : std::max(0, std::min(rect.x, m_screenWidth - rect.w));
      }
      if (m_screenHeight > 0) {
        rect.y = (rect.h >= m_screenHeight) ? 0 : std::max(0, std::min(rect.y, m_screenHeight - rect.h));
      }
    }
  }
  return rect;
}

// Where the client area starts in a top-level window's rect, as drawn.
SDL_Point Desktop::TopLevelClientOffsets(const VirtualWindow& win) const {
  const NcLayout nc = NonClientLayout(win, true);
  return SDL_Point{nc.client.left, nc.client.top};
}

SDL_Point Desktop::MapScreenToWindowClient(const VirtualWindow& win, int sx, int sy, bool logMapping) {
  SDL_Rect hitRect = RenderedTopLevelRect(win);
  SDL_Point offsets = TopLevelClientOffsets(win);
  const float gdiScale = EffectiveGdiScale(win);
  int localX = sx - hitRect.x;
  int localY = sy - hitRect.y;
  if (gdiScale > 1.0f) {
    localX = (int)floorf(localX / gdiScale);
    localY = (int)floorf(localY / gdiScale);
  }
  int clientX = localX - offsets.x;
  int clientY = localY - offsets.y;
  const int originalClientX = clientX;
  const int originalClientY = clientY;

  int guestW = win.fbWidth;
  int guestH = win.fbHeight;
  // Fall back to DDraw resolution for the DDraw primary surface window.
  // GDI dialogs use their own native client space — child rects are in
  // that space, not the virtual desktop.  Skip the fallback so guestW/
  // guestH stay 0 and the ScaleMode path is skipped for dialogs.
  bool isDdrawWin = (win.handle == DDraw::CooperativeWindow());
  if ((guestW <= 0 || guestH <= 0) &&
      isDdrawWin && !win.hostFullscreenOverride &&
      DDraw::s_ddrawWidth > 0 && DDraw::s_ddrawHeight > 0) {
    guestW = (int)DDraw::s_ddrawWidth;
    guestH = (int)DDraw::s_ddrawHeight;
  }
  if ((guestW <= 0 || guestH <= 0) &&
      win.parentHandle == 0 && win.fullscreen &&
      win.displayOverride.w > 0 && win.displayOverride.h > 0) {
    if (!win.hostFullscreenOverride && win.gdiAccumW > 0 && win.gdiAccumH > 0) {
      guestW = win.gdiAccumW;
      guestH = win.gdiAccumH;
      // As in GetFullscreenCanvasSize: only the mode-sized part is on screen.
      if (m_guestModeWidth > 0 && m_guestModeHeight > 0) {
        guestW = std::min(guestW, m_guestModeWidth);
        guestH = std::min(guestH, m_guestModeHeight);
      }
    } else {
      // Match the rendered canvas, including oversized stage children.
      GetFullscreenCanvasSize(win, guestW, guestH);
    }
  }

  int clientAreaW = win.rect.w;
  int clientAreaH = win.rect.h;
  if (win.parentHandle == 0) {
    if (win.fullscreen) {
      if (win.displayOverride.w > 0 && win.displayOverride.h > 0) {
        clientAreaW = win.displayOverride.w;
        clientAreaH = win.displayOverride.h;
      }
    } else {
      SDL_Point offsets = TopLevelClientOffsets(win);
      clientAreaW -= 2 * offsets.x;              // left + right border
      clientAreaH -= offsets.y + offsets.x;      // top chrome + bottom border
    }
  }

  // Windowed top-level windows report GetClientRect dimensions in WM_MOUSEMOVE,
  // not fbWidth/fbHeight (which may differ if the outer window was resized).
  if (win.fullscreen && !(win.ncCustom && win.hostFullscreenOverride) &&
      m_scaleMode != ScaleMode::None && guestW > 0 && guestH > 0 && clientAreaW > 0 && clientAreaH > 0) {
    int gx = clientX;
    int gy = clientY;
    MapWindowToFramebuffer(guestW, guestH, clientAreaW, clientAreaH, clientX, clientY, gx, gy);
    clientX = gx;
    clientY = gy;
  } else {
    // Legacy fallback scaling for None scaleMode if displayOverride was active
    if (win.parentHandle == 0 && win.fullscreen && !(win.ncCustom && win.hostFullscreenOverride) &&
        win.rect.w > 0 && win.rect.h > 0) {
      uint32_t ddrawW = DDraw::s_ddrawWidth;
      uint32_t ddrawH = DDraw::s_ddrawHeight;
      if (win.fbWidth > 0 && win.fbHeight > 0 && (win.fbWidth != win.rect.w || win.fbHeight != win.rect.h)) {
        clientX = (clientX * (int)win.fbWidth) / win.rect.w;
        clientY = (clientY * (int)win.fbHeight) / win.rect.h;
      } else if (ddrawW > 0 && ddrawH > 0 && DDraw::CooperativeWindow() != 0 &&
          ddrawW != (uint32_t)win.rect.w && ddrawH != (uint32_t)win.rect.h) {
        clientX = (clientX * (int)ddrawW) / win.rect.w;
        clientY = (clientY * (int)ddrawH) / win.rect.h;
      } else if (win.displayOverride.w > 0 && win.displayOverride.h > 0) {
        clientX = (clientX * win.rect.w) / win.displayOverride.w;
        clientY = (clientY * win.rect.h) / win.displayOverride.h;
      }
    }
  }

  static uint32_t s_lastMapLogTick = 0;
  uint32_t now = SDL_GetTicks();
  if (logMapping && now - s_lastMapLogTick >= 250) {
    LOG_INFO << "[DesktopMap] hwnd=" << win.handle
             << " fullscreen=" << (win.fullscreen ? 1 : 0)
             << " sx=" << sx << " sy=" << sy
             << " rawClient=(" << originalClientX << "," << originalClientY << ")"
             << " mapped=(" << clientX << "," << clientY << ")"
             << " guest=(" << guestW << "x" << guestH << ")"
             << " rect=(" << win.rect.w << "x" << win.rect.h << ")"
             << " displayOverride=(" << win.displayOverride.w << "x" << win.displayOverride.h << ")"
             << " clientArea=(" << clientAreaW << "x" << clientAreaH << ")"
             << " scaleMode=" << (int)m_scaleMode
             << std::endl;
    s_lastMapLogTick = now;
  }

  return {clientX, clientY};
}

void Desktop::HandleEvent(SDL_Event &event) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);

  // SetCapture without a held button only captures while the pointer is over the
  // capture window, which a hidden window never is. Half-Life keeps capture on its
  // game view and hides it to show the Esc menu; routing every click to the hidden
  // view left the menu unclickable. A capture window hidden directly or through an
  // ancestor therefore does not take input.
  auto visibleCaptureWindow = [&]() -> uint32_t {
    const uint32_t capture = GetCaptureWindow();
    const VirtualWindow* w = capture ? GetWindow(capture) : nullptr;
    for (size_t depth = 0; w && depth <= windows.size(); ++depth) {
      if (!w->visible) return 0;
      // Only WS_CHILD windows inherit visibility; an owned popup (parentHandle
      // holds its owner) is visible on its own.
      if (w->parentHandle == 0 || !(w->style & 0x40000000u /* WS_CHILD */)) return capture;
      w = GetWindow(w->parentHandle);
    }
    return w ? capture : 0;
  };
  auto topLevelAncestor = [&](uint32_t hwnd) -> uint32_t {
    for (size_t depth = 0; hwnd != 0 && depth <= windows.size(); ++depth) {
      const VirtualWindow* w = GetWindow(hwnd);
      if (!w || w->parentHandle == 0) return w ? hwnd : 0;
      hwnd = w->parentHandle;
    }
    return 0;
  };
  auto getRenderedTopLevelRect = [&](const VirtualWindow& win) { return RenderedTopLevelRect(win); };
  auto getTopLevelClientOffsets = [&](const VirtualWindow& win) { return TopLevelClientOffsets(win); };
  auto mapScreenToWindowClient = [&](const VirtualWindow& win, int sx, int sy) {
    return MapScreenToWindowClient(win, sx, sy);
  };

  auto getAbsoluteChildOrigin = [&](const VirtualWindow& child) -> SDL_Point {
    int absX = child.rect.x;
    int absY = child.rect.y;
    uint32_t anc = child.parentHandle;
    while (anc != 0) {
      VirtualWindow* p = GetWindow(anc);
      if (!p) break;
      if (p->parentHandle == 0) {
        SDL_Rect topRect = getRenderedTopLevelRect(*p);
        SDL_Point offsets = getTopLevelClientOffsets(*p);
        absX += topRect.x + offsets.x;
        absY += topRect.y + offsets.y;
        break;
      } else {
        absX += p->rect.x;
        absY += p->rect.y;
      }
      anc = p->parentHandle;
    }
    return {absX, absY};
  };

  auto mapScreenToChildClient = [&](const VirtualWindow& child, int sx, int sy) -> SDL_Point {
    int childRelX = child.rect.x;
    int childRelY = child.rect.y;
    uint32_t anc = child.parentHandle;
    VirtualWindow* topWin = nullptr;
    while (anc != 0) {
      VirtualWindow* pWin = GetWindow(anc);
      if (!pWin) break;
      if (pWin->parentHandle == 0) {
        topWin = pWin;
        break;
      }
      childRelX += pWin->rect.x;
      childRelY += pWin->rect.y;
      anc = pWin->parentHandle;
    }
    if (topWin) {
      SDL_Point client = mapScreenToWindowClient(*topWin, sx, sy);
      return {client.x - childRelX, client.y - childRelY};
    }
    SDL_Point childOrigin = getAbsoluteChildOrigin(child);
    return {sx - childOrigin.x, sy - childOrigin.y};
  };

  auto isWindowChainVisible = [&](const VirtualWindow* w) -> bool {
    size_t depth = 0;
    while (w && depth++ < windows.size()) {
      if (!w->visible) return false;
      w = w->parentHandle ? GetWindow(w->parentHandle) : nullptr;
    }
    return true;
  };

  auto findOpenComboBoxAt = [&](int sx, int sy) -> uint32_t {
    for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
      const VirtualWindow& cb = *it;
      const bool isCB = (cb.className == "ComboBox" || cb.className == "COMBOBOX" ||
                         cb.className == "atom:32773");
      if (!isCB || !cb.comboBoxOpen || cb.listItems.empty() || !cb.enabled ||
          (cb.style & 0x08000000u) || cb.parentHandle == 0) {
        continue;
      }
      if (!isWindowChainVisible(&cb)) continue;
      const SDL_Point local = mapScreenToChildClient(cb, sx, sy);
      const int visibleItems = std::min((int)cb.listItems.size(), 10);
      const int dropdownH = cb.ComboHeaderHeight() + visibleItems * cb.listItemHeight + 4;
      if (local.x >= 0 && local.x < cb.rect.w &&
          local.y >= 0 && local.y < dropdownH) {
        return cb.handle;
      }
    }
    return 0;
  };

  auto findTopLevelHitAt = [&](int sx, int sy) -> uint32_t {
    // An open ComboBox dropdown renders as a popup and may extend outside its
    // parent window's bounds; keep hits on it routed to its top-level owner.
    if (uint32_t openCombo = findOpenComboBoxAt(sx, sy)) {
      if (uint32_t top = topLevelAncestor(openCombo)) return top;
    }
    uint32_t fullscreenHit = 0;
    // Match rendering: Z order, with the topmost band above everything else.
    // Otherwise an owned game form intercepts clicks on a topmost message box.
    for (int pass = 0; pass < 2; ++pass)
    for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
      if (!it->visible || it->parentHandle != 0) continue;
      const int layer = (it->extStyle & 0x00000008u) ? 0 : 1;
      if (layer != pass) continue;
      SDL_Rect hitRect = getRenderedTopLevelRect(*it);
      if (sx < hitRect.x || sx >= hitRect.x + hitRect.w ||
          sy < hitRect.y || sy >= hitRect.y + hitRect.h) {
        continue;
      }
      if (it->fullscreen) {
        // Keep the topmost fullscreen window: overwriting returned the bottom one,
        // so Half-Life's fullscreen New Game dialog lost every click to the
        // disabled fullscreen main menu beneath it.
        if (!fullscreenHit) fullscreenHit = it->handle;
        continue;  // keep looking — non-fullscreen window above might be on top
      }
      // Non-fullscreen window hit — this is the topmost visible window
      return it->handle;
    }
    return fullscreenHit;  // no non-fullscreen hit; fall back to fullscreen
  };

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
    lastCursorActivityTick = SDL_GetTicks();
    mouseButtonState |= SDL_BUTTON_MASK(event.button.button);
    int mx = mouseX;
    int my = mouseY;
    LOG_INFO << "[Input] MOUSEBUTTONDOWN button=" << event.button.button
             << " pos=(" << mx << "," << my << ") activePopup=" << hasActivePopup << std::endl;
    const uint32_t openComboHit = findOpenComboBoxAt(mx, my);
    const uint32_t initialTopLevelHit = findTopLevelHitAt(mx, my);
    VirtualWindow* initialTopLevelWindow =
        initialTopLevelHit != 0 ? GetWindow(initialTopLevelHit) : nullptr;
    uint32_t captureHwnd = visibleCaptureWindow();
    captureBypassPress = false;
    menuPressActive = false;
    if (event.button.button == SDL_BUTTON_LEFT) {
      bool menuBarHit = false;
      if (initialTopLevelWindow && FullscreenMenuShown(*initialTopLevelWindow) &&
          initialTopLevelWindow->menuHandle != 0) {
        const SDL_Rect r = getRenderedTopLevelRect(*initialTopLevelWindow);
        const float gdiScale = EffectiveGdiScale(*initialTopLevelWindow);
        const int localY = (gdiScale > 1.0f) ? (int)floorf((my - r.y) / gdiScale) : (my - r.y);
        const NcLayout nc = NonClientLayout(*initialTopLevelWindow, true);
        menuBarHit = localY >= nc.menuTop && localY < nc.menuTop + ClassicNc::kMenuHeight;
      }
      if (hasActivePopup || menuBarHit) {
        // Fullscreen games may capture the mouse, but host menus still need
        // their normal hit test. The matching release belongs to the menu too.
        captureHwnd = 0;
        menuPressActive = true;
      }
    }
    // A fresh press on a different top-level window above the capturing window
    // (e.g. a dialog or options sheet over a topfullscreen=1 game window) must
    // reach that window instead of being swallowed by the background capture.
    if (captureHwnd != 0 &&
        mouseButtonState == (uint32_t)SDL_BUTTON_MASK(event.button.button)) {
      const uint32_t captureTopLevel = topLevelAncestor(captureHwnd);
      const VirtualWindow* captureTopWin = captureTopLevel != 0 ? GetWindow(captureTopLevel) : nullptr;
      const bool ownedOrDisabledCapture =
          (captureTopWin && !captureTopWin->enabled) ||
          (initialTopLevelWindow && initialTopLevelWindow->ownerHandle == captureTopLevel);
      const bool bothFullscreen = initialTopLevelWindow && initialTopLevelWindow->fullscreen &&
                                  captureTopWin && captureTopWin->fullscreen &&
                                  !ownedOrDisabledCapture;
      if (initialTopLevelHit != 0 && captureTopLevel != 0 &&
          initialTopLevelHit != captureTopLevel && !bothFullscreen) {
        captureBypassPress = true;
        captureHwnd = 0;
      }
    }
    // Compat: some dialog procs call SetCapture(hDlg) from WM_INITDIALOG
    // (V-Rally's Direct-X Graphics Setup), which would leave every control in
    // the dialog unclickable. A fresh press (no other button held) on a
    // standard control of the capturing dialog takes the normal hit-test path.
    if (captureHwnd != 0 && initialTopLevelHit == captureHwnd &&
        mouseButtonState == (uint32_t)SDL_BUTTON_MASK(event.button.button)) {
      VirtualWindow* captureWin = GetWindow(captureHwnd);
      if (captureWin && captureWin->className == "Dialog") {
        for (uint32_t childHandle : captureWin->children) {
          VirtualWindow* child = GetWindow(childHandle);
          if (!child || !child->visible || !child->enabled) continue;
          std::string cls = child->className;
          std::transform(cls.begin(), cls.end(), cls.begin(), ::tolower);
          bool isControl = (cls == "button" && (child->style & 0xF) != 0x7) || // not BS_GROUPBOX
                           cls == "listbox" || cls == "combobox" || cls == "edit";
          if (!isControl) continue;
          const SDL_Point local = mapScreenToChildClient(*child, mx, my);
          if (local.x >= 0 && local.x < child->rect.w &&
              local.y >= 0 && local.y < child->rect.h) {
            captureBypassPress = true;
            captureHwnd = 0;
            break;
          }
        }
      }
    }
    if (captureHwnd != 0) {
      VirtualWindow* captureWin = GetWindow(captureHwnd);
      if (captureWin) {
        int clientX = 0;
        int clientY = 0;
        if (captureWin->parentHandle == 0) {
          SDL_Point client = mapScreenToWindowClient(*captureWin, mx, my);
          clientX = client.x;
          clientY = client.y;
        } else {
          int childRelX = captureWin->rect.x;
          int childRelY = captureWin->rect.y;
          uint32_t anc = captureWin->parentHandle;
          VirtualWindow* topWin = nullptr;
          while (anc != 0) {
            VirtualWindow* pWin = GetWindow(anc);
            if (!pWin) break;
            if (pWin->parentHandle == 0) {
              topWin = pWin;
              break;
            }
            childRelX += pWin->rect.x;
            childRelY += pWin->rect.y;
            anc = pWin->parentHandle;
          }
          if (topWin) {
            SDL_Point client = mapScreenToWindowClient(*topWin, mx, my);
            clientX = client.x - childRelX;
            clientY = client.y - childRelY;
          } else {
            SDL_Point childOrigin = getAbsoluteChildOrigin(*captureWin);
            clientX = mx - childOrigin.x;
            clientY = my - childOrigin.y;
          }
        }

        uint32_t lParam = (uint32_t)((clientY << 16) | (clientX & 0xFFFF));
        uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
        uint32_t msg = 0;
        if (event.button.button == SDL_BUTTON_LEFT) msg = 0x0201; // WM_LBUTTONDOWN
        else if (event.button.button == SDL_BUTTON_RIGHT) msg = 0x0204; // WM_RBUTTONDOWN
        else if (event.button.button == SDL_BUTTON_MIDDLE) msg = 0x0207; // WM_MBUTTONDOWN
        if (msg != 0) {
          PushMessage(captureHwnd, msg, wParam, lParam);
          draggingWindowHandle = captureHwnd;
          return;
        }
      }
    }

    bool anyTopLevelFullscreen = false;
    for (const auto& w : windows) {
      if (w.visible && w.parentHandle == 0 && w.fullscreen) {
        anyTopLevelFullscreen = true;
        break;
      }
    }

    // Check Taskbar clicks first
    if (!anyTopLevelFullscreen && openComboHit == 0 && my >= m_screenHeight - TaskbarHeight()) {
      for (auto &btn : taskButtons) {
        if (mx >= btn.first.x && mx < btn.first.x + btn.first.w) {
          LOG_DEBUG << "[Desktop] Taskbar button clicked for HWND " << btn.second << std::endl;
          
          // Focus window
          auto it = std::find_if(windows.begin(), windows.end(), [&](const VirtualWindow& w) {
            return w.handle == btn.second;
          });
          
          if (it != windows.end()) {
            VirtualWindow win = *it;
            BringWindowToFront(win.handle);
            needsRepaint = true;
            
            // If minimized, restore
            if (win.isMinimized) {
                RestoreWindow(win.handle);
            }
            
            // Focus and activate
            SetActiveWindow((void*)(uintptr_t)win.handle);
            SetFocus((void*)(uintptr_t)win.handle);
          }
          return;
        }
      }
      return; // Clicks on taskbar empty space are ignored
    }

    // Check if clicking popup menu item
    if (hasActivePopup) {
      bool clickedPopupItem = false;

      // Popup was opened but item rects haven't been generated by a render pass yet.
      // Ignore this click instead of force-closing the popup.
      if (popupItemRects.empty()) {
        LOG_DEBUG << "[Desktop] Popup click ignored: popupItemRects not ready yet" << std::endl;
        return;
      }
      
      // Restore the clicked ancestor so its items remain interactive.
      for (size_t level = popupParents.size(); level > 0; --level) {
        auto& parent = popupParents[level - 1];
        bool hit = false;
        for (const auto& rect : parent.itemRects)
          if (mx >= rect.x && mx < rect.x + rect.w && my >= rect.y && my < rect.y + rect.h) {
            hit = true;
            break;
          }
        if (hit) {
          activePopupMenuHandle = parent.handle;
          popupX = parent.x;
          popupY = parent.y;
          popupItemRects = std::move(parent.itemRects);
          hoveredPopupItem = parent.hoveredItem;
          popupParents.resize(level - 1);
          break;
        }
      }
      for (size_t i = 0; i < popupItemRects.size(); i++) {
        SDL_Rect& itemRect = popupItemRects[i];
        if (mx >= itemRect.x && mx < itemRect.x + itemRect.w &&
            my >= itemRect.y && my < itemRect.y + itemRect.h) {
          // Get the popup menu data
          const Menu* popup = GetMenuData(activePopupMenuHandle);
          if (popup && i < popup->items.size()) {
            const MenuItem& item = popup->items[i];
            
            // Skip separators and disabled/grayed items
            if (!(item.flags & (0x0800 | 0x0003))) {
              // Handle nested popup menus
              if (item.flags & 0x0010) { // MF_POPUP
                LOG_DEBUG << "[Desktop] Popup submenu item " << i << " clicked, opening submenu handle=" << item.subMenuHandle << std::endl;
                int childX = itemRect.x + itemRect.w;
                int childY = itemRect.y;
                uint32_t childHandle = item.subMenuHandle;
                popupParents.push_back({activePopupMenuHandle, popupX, popupY,
                                        std::move(popupItemRects), static_cast<int>(i)});
                activePopupMenuHandle = childHandle;
                popupX = childX;
                popupY = childY;
                popupItemRects.clear();
                hoveredPopupItem = -1;
                clickedPopupItem = true;
                PushMessage(activePopupOwnerWindow, 0x0117 /* WM_INITMENUPOPUP */, childHandle, static_cast<uint32_t>(i));
              } else {
                LOG_DEBUG << "[Desktop] Popup item " << i << " clicked! ID=" << item.id << std::endl;

                popupSelectedId = item.id;
                popupSelectedMenu = activePopupMenuHandle;
                popupSelectedPos = static_cast<int>(i);
                if (!popupReturnCmd) {
                  // Post WM_COMMAND to the owner window (menu commands use HIWORD=0, lParam=0).
                  // Avoid synchronous dispatch from the desktop event thread to prevent guest re-entrancy.
                  PushMessage(activePopupOwnerWindow, 0x0111, item.id, 0);
                }
                
                // Close popup
                hasActivePopup = false;
                clickedPopupItem = true;
              }
            }
          }
          break;
        }
      }
      
      // If clicked anywhere (popup item or not), close the popup
      if (!clickedPopupItem) {
        LOG_DEBUG << "[Desktop] Closing popup (clicked outside)" << std::endl;
        hasActivePopup = false;
      }
      return;
    }

    // Dismiss any open combobox dropdown if the click is outside it
    for (auto& anyWin : windows) {
      bool isComboBoxWin = (anyWin.className == "ComboBox" || anyWin.className == "COMBOBOX" || anyWin.className == "atom:32773");
      if (isComboBoxWin && anyWin.comboBoxOpen) {
        // Compute the combobox screen rect (header + dropdown, matching RenderPopups).
        // The combo may be nested (property page inside a sheet), so walk all ancestors.
        if (anyWin.parentHandle != 0) {
          SDL_Point local = mapScreenToChildClient(anyWin, mx, my);
          int visibleItems = std::min((int)anyWin.listItems.size(), 10);
          int dropdownH = anyWin.ComboHeaderHeight() + visibleItems * anyWin.listItemHeight + 4;
          if (!(local.x >= 0 && local.x < anyWin.rect.w &&
                local.y >= 0 && local.y < dropdownH)) {
            anyWin.comboBoxOpen = false;
            anyWin.comboBoxJustOpened = false;
            // Also clear dragging if it was tracking this combobox
            if (draggingWindowHandle == anyWin.handle) {
                draggingWindowHandle = 0;
                isDragging = false;
            }
            ForwardMessageToClient(anyWin.handle, 0x014F, 0, 0); // CB_SHOWDROPDOWN(FALSE)
            LOG_DEBUG << "[ComboBox] Dismissed dropdown on outside click hwnd=" << anyWin.handle << std::endl;
          }
        }
      }
    }

    // Check windows in reverse order (top to bottom)
    uint32_t topLevelClicked = initialTopLevelHit;

    // A disabled top-level window (the owner of a modal dialog) takes no clicks; Windows
    // brings its enabled owned popup forward instead.
    if (VirtualWindow* hit = topLevelClicked ? GetWindow(topLevelClicked) : nullptr; hit && !hit->enabled) {
      uint32_t popup = 0;
      for (auto it = windows.rbegin(); it != windows.rend() && !popup; ++it)
        if (it->parentHandle == 0 && it->ownerHandle == topLevelClicked && it->visible && it->enabled)
          popup = it->handle;
      // An owned window always sits above its owner on Windows, so a press inside
      // the popup is the popup's. Two fullscreen windows (a game's DirectDraw
      // window and its modal menu dialog) can end up stacked owner-first here,
      // and the menu then lost every click to its disabled owner.
      const VirtualWindow* popupWin = popup ? GetWindow(popup) : nullptr;
      const SDL_Rect popupRect = popupWin ? getRenderedTopLevelRect(*popupWin) : SDL_Rect{0, 0, 0, 0};
      const bool insidePopup = popupWin && mx >= popupRect.x && mx < popupRect.x + popupRect.w &&
                               my >= popupRect.y && my < popupRect.y + popupRect.h;
      if (!insidePopup) {
        if (popup) {
          BringWindowToFront(popup);
          SetActiveWindow((void*)(uintptr_t)popup);
          SetFocus((void*)(uintptr_t)popup);
        }
        return;
      }
      topLevelClicked = popup;
    }

    if (topLevelClicked != 0) {
      // Bring clicked window to front
      BringWindowToFront(topLevelClicked);
      needsRepaint = true;

      // Not windows.back(): raising an owner lifts the windows it owns above it.
      VirtualWindow* clickedWin = GetWindow(topLevelClicked);
      if (!clickedWin) return;
      VirtualWindow &win = *clickedWin;

      // Real Windows activates a top-level window before delivering the click.
      // Some games ignore mouse input unless the target window is both active
      // and focused, not merely focused.
      SetActiveWindow((void*)(uintptr_t)win.handle);
      // Keep focus in this window's subtree until the actual hit target is
      // known. Focusing the parent first sends a spurious KILLFOCUS/SETFOCUS
      // pair to a stage child on every click, cancelling guest input state.
      uint32_t focusAncestor = (uint32_t)(uintptr_t)GetFocus();
      size_t focusDepth = 0;
      while (focusAncestor && focusAncestor != win.handle && focusDepth++ < windows.size()) {
        const VirtualWindow* focused = GetWindow(focusAncestor);
        focusAncestor = focused ? focused->parentHandle : 0;
      }
      if (focusAncestor != win.handle)
        SetFocus((void*)(uintptr_t)win.handle);

      SDL_Rect winHitRect = getRenderedTopLevelRect(win);
      const bool hitOpenComboInWin =
          openComboHit != 0 && topLevelAncestor(openComboHit) == win.handle;
      if (hitOpenComboInWin ||
          (mx >= winHitRect.x && mx < winHitRect.x + winHitRect.w &&
           my >= winHitRect.y && my < winHitRect.y + winHitRect.h)) {

        // Check if click is in menu bar (if window has a menu)
        // Menu clickable if: not fullscreen, OR (fullscreen AND menu is toggled visible)
        bool menuClickable = (!win.fullscreen || FullscreenMenuShown(win));
        const float gdiScale = EffectiveGdiScale(win);
        const int winLocalX = (gdiScale > 1.0f) ? (int)floorf((mx - winHitRect.x) / gdiScale) : (mx - winHitRect.x);
        const int winLocalY = (gdiScale > 1.0f) ? (int)floorf((my - winHitRect.y) / gdiScale) : (my - winHitRect.y);
        if (!hitOpenComboInWin && !win.ncCustom && menuClickable && win.menuHandle != 0) {
          const NcLayout ncMenu = NonClientLayout(win, true);
          int menuBarY = ncMenu.menuTop;
          int menuHeight = ClassicNc::kMenuHeight;
          
          if (winLocalY >= menuBarY && winLocalY < menuBarY + menuHeight) {
            // Click is in menu bar area - check which menu item
            for (size_t i = 0; i < win.menuItemRects.size(); i++) {
              SDL_Rect& itemRect = win.menuItemRects[i];
              if (mx >= itemRect.x && mx < itemRect.x + itemRect.w &&
                  my >= itemRect.y && my < itemRect.y + itemRect.h) {
                LOG_INFO << "[Desktop] Menu bar item " << i << " clicked! menu=0x" << std::hex
                         << win.menuHandle << std::dec << std::endl;
                
                // Get the menu data to find the submenu
                const Menu* menu = GetMenuData(win.menuHandle);
                if (menu && i < menu->items.size()) {
                  const MenuItem& item = menu->items[i];
                  
                  if (item.flags & 0x0010) { // MF_POPUP
                    LOG_DEBUG << "[Desktop] Opening popup menu " << item.subMenuHandle << std::endl;
                    
                    // Show the popup menu
                    hasActivePopup = true;
                    popupParents.clear();
                    popupItemRects.clear();
                    hoveredPopupItem = -1;
                    LOG_INFO << "[Desktop] Opening popup menu 0x" << std::hex << item.subMenuHandle
                             << std::dec << " owner=" << win.handle << " at " << itemRect.x << "," << (itemRect.y + itemRect.h) << std::endl;
                    activePopupMenuHandle = item.subMenuHandle;
                    activePopupOwnerWindow = win.handle;
                    popupX = itemRect.x;
                    popupY = itemRect.y + itemRect.h;
                    PushMessage(win.handle, 0x0116 /* WM_INITMENU */, win.menuHandle, 0);
                    PushMessage(win.handle, 0x0117 /* WM_INITMENUPOPUP */, item.subMenuHandle, static_cast<uint32_t>(i));
                  } else if (item.id != 0 && !(item.flags & 0x0003)) { // not disabled/grayed
                    PushMessage(win.handle, 0x0111 /* WM_COMMAND */, item.id, 0);
                  }
                }
                return;
              }
            }
            // Click landed on menu bar padding/empty space; never pass it to client controls.
            return;
          }
        }

        // Caption and its buttons, as drawn (NonClientLayout / CaptionButtonRects).
        const NcLayout ncHit = NonClientLayout(win, true);
        if (!hitOpenComboInWin && !win.ncCustom && !win.fullscreen && ncHit.caption && winLocalY >= ncHit.captionTop &&
            winLocalY < ncHit.captionTop + ncHit.captionHeight) {
            SDL_Rect closeR, maxR, minR;
            CaptionButtonRects(win, closeR, maxR, minR);
            auto inButton = [&](const SDL_Rect& r) {
                return r.w > 0 && winLocalX >= r.x && winLocalX < r.x + r.w &&
                       winLocalY >= r.y && winLocalY < r.y + r.h;
            };

            // Close Button
            if (inButton(closeR)) {
                LOG_INFO << "[Desktop] Close button clicked for window " << win.handle << std::endl;
                
                uint32_t handleToClose = win.handle;

                // The guest must receive WM_CLOSE while its HWND still exists.
                // VB's modal forms re-enable their owner during that close path;
                // erasing the window here skips it and leaves the owner disabled.
                if (GetWindowProc(handleToClose) != 0 ||
                    s_dialogFuncs.count(handleToClose)) {
                    PushMessage(handleToClose, 0x0010, 0, 0); // WM_CLOSE
                    return;
                }

                // Signal message box result if applicable
                Desktop_SendButtonClick(handleToClose, 2, 0); // IDCANCEL
                
                // Host-managed windows have no guest close procedure. The
                // desktop mutex is recursive, so use the normal cleanup path.
                CloseWindow(handleToClose);
                return;
            }

            // Maximize Button
            if (inButton(maxR)) {
                LOG_INFO << "[Desktop] Maximize button clicked" << std::endl;
                
                if (!win.isMaximized) {
                    // Maximized as Windows does it: the work area, with the
                    // frame pushed just outside it.
                    win.restoreRect = win.rect;
                    win.isMaximized = true;
                    const int f = ncHit.frame;
                    win.rect.x = -f;
                    win.rect.y = -f;
                    win.rect.w = m_screenWidth + 2 * f;
                    win.rect.h = m_screenHeight - TaskbarHeight() + 2 * f;
                    int clientW = 0, clientH = 0;
                    GetGuestClientSize(win, clientW, clientH);
                    uint32_t lParam = ((uint32_t)clientH << 16) | ((uint32_t)clientW & 0xFFFF);
                    PushMessage(win.handle, 0x0005, 2, lParam); // WM_SIZE, SIZE_MAXIMIZED
                } else {
                    // Restore
                    win.rect = win.restoreRect;
                    win.isMaximized = false;
                    int clientW = 0, clientH = 0;
                    GetGuestClientSize(win, clientW, clientH);
                    uint32_t lParam = ((uint32_t)clientH << 16) | ((uint32_t)clientW & 0xFFFF);
                    PushMessage(win.handle, 0x0005, 0, lParam); // WM_SIZE, SIZE_RESTORED
                }
                return;
            }

            // Minimize Button
            if (inButton(minR)) {
                 LOG_INFO << "[Desktop] Minimize button clicked for window " << win.handle << std::endl;
                 MinimizeWindow(win.handle);
                 SetFocus(nullptr);
                 return;
            }

            // Start dragging if not on a button
            isDragging = true;
            draggingWindowHandle = win.handle;
            dragOffsetX = mx - winHitRect.x;
            dragOffsetY = my - winHitRect.y;
            return;
        }

        // Check child windows (recursive search)
        SDL_Point rootClient = mapScreenToWindowClient(win, mx, my);
        int rootClientX = rootClient.x;
        int rootClientY = rootClient.y;
        
        LOG_DEBUG << "[Desktop] Mouse LBUTTONDOWN at screen(" << mx << "," << my << ") client(" << rootClientX << "," << rootClientY << ") window=" << win.handle << std::endl;

        std::function<uint32_t(uint32_t, int, int)> findHitControl = [&](uint32_t parentHwnd, int cx, int cy) -> uint32_t {
            VirtualWindow* parent = GetWindow(parentHwnd);
            if (!parent) return 0;

            // FIRST: check open ComboBox dropdowns — they render as popups on top of everything
            // so their expanded hit area must take priority over siblings rendered underneath.
            for (auto it = parent->children.rbegin(); it != parent->children.rend(); ++it) {
                VirtualWindow* child = GetWindow(*it);
                if (!child || !child->visible) continue;
                bool isCB = (child->className == "ComboBox" || child->className == "COMBOBOX" || child->className == "atom:32773");
                if (!isCB || !child->comboBoxOpen || child->listItems.empty()) continue;

                int maxVisible = 10;
                int visibleItems = std::min((int)child->listItems.size(), maxVisible);
                int dropdownH = child->ComboHeaderHeight() + visibleItems * child->listItemHeight + 4;

                if (cx >= child->rect.x && cx < child->rect.x + child->rect.w &&
                    cy >= child->rect.y && cy < child->rect.y + dropdownH) {
                    return child->handle;
                }
            }

            // Search children in reverse (top to bottom)
            uint32_t transparentHit = 0;
            for (auto it = parent->children.rbegin(); it != parent->children.rend(); ++it) {
                uint32_t childHandle = *it;
                VirtualWindow* child = GetWindow(childHandle);
                if (!child || !child->visible) continue;

                // For comboboxes, only the 22px header is hittable when closed.
                // When open, expand to cover the rendered dropdown items.
                bool isComboBox = (child->className == "ComboBox" || child->className == "COMBOBOX" || child->className == "atom:32773");
                int childHeight;
                if (isComboBox) {
                    if (child->comboBoxOpen && !child->listItems.empty()) {
                        int maxVisible = 10;
                        int visibleItems = std::min((int)child->listItems.size(), maxVisible);
                        childHeight = child->ComboHeaderHeight() + visibleItems * child->listItemHeight + 4;
                    } else {
                        childHeight = child->ComboHeaderHeight(); // Only header is visible/hittable when closed
                    }
                } else {
                    childHeight = child->rect.h;
                }

                // Host fullscreen renders the stage beyond an intermediate
                // window's original client bounds. Search that visible subtree
                // even when the intermediate window itself misses the point.
                if (win.hostFullscreenOverride &&
                    !(cx >= child->rect.x && cx < child->rect.x + child->rect.w &&
                      cy >= child->rect.y && cy < child->rect.y + childHeight)) {
                    uint32_t deeper = findHitControl(childHandle, cx - child->rect.x,
                                                     cy - child->rect.y);
                    if (deeper != 0) return deeper;
                }

                if (cx >= child->rect.x && cx < child->rect.x + child->rect.w &&
                    cy >= child->rect.y && cy < child->rect.y + childHeight) {
                    if (!child->enabled || (child->style & 0x08000000u)) {
                        continue;
                    }
                    
                    // Possible hit. See if there's a deeper child first.
                    // Child coordinates are relative to parent's client area.
                    // But wait, our recursion needs to adjust cx/cy.
                    uint32_t deeper = findHitControl(childHandle, cx - child->rect.x, cy - child->rect.y);
                    if (deeper != 0) return deeper;

                    // Group boxes and statics without SS_NOTIFY answer HTTRANSPARENT on
                    // Windows: a control beneath them (a Browse button inside a
                    // "Destination Folder" frame) gets the click. Keep them only as a
                    // fallback so a click on bare static area still lands somewhere.
                    std::string cls = child->className;
                    std::transform(cls.begin(), cls.end(), cls.begin(), [](unsigned char c) { return (char)std::tolower(c); });
                    bool isGroupBox = (cls == "button" || cls == "atom:32768") && (child->style & 0xF) == 0x7;
                    bool isPassiveStatic = (cls == "static" || cls == "atom:32772") && (child->style & 0x100) == 0;
                    // A tab control answers HTTRANSPARENT everywhere except over its
                    // tab items, so page controls that are its siblings beneath it in
                    // Z-order (radio buttons laid over the page) get the click. Item
                    // geometry lives in the control, so fall back to it only when no
                    // sibling below claims the point; the tab strip normally has none.
                    bool isTabControl = (cls == "systabcontrol32");
                    if (isGroupBox || isPassiveStatic || isTabControl) {
                        if (transparentHit == 0) transparentHit = childHandle;
                        continue;
                    }
                    return childHandle;
                }
            }
            return transparentHit;
        };

        uint32_t hitControl = hitOpenComboInWin ? openComboHit
                                                : findHitControl(win.handle, rootClientX, rootClientY);
        
        if (hitControl != 0) {
            VirtualWindow* child = GetWindow(hitControl);
            LOG_DEBUG << "[Desktop] HIT control " << child->className << " hwnd=" << hitControl << std::endl;
            for (uint32_t h = hitControl; h != 0;) {
              VirtualWindow* v = GetWindow(h);
              if (!v) break;
              SDL_Point hitOrigin = v->parentHandle ? getAbsoluteChildOrigin(*v) : SDL_Point{v->rect.x, v->rect.y};
              LOG_INFO << "[Desktop] ClickGeom hwnd=" << h << " rect=(" << v->rect.x << "," << v->rect.y << ","
                       << v->rect.w << "x" << v->rect.h << ") hitOrigin=(" << hitOrigin.x << "," << hitOrigin.y
                       << ") renderOrigin=(" << v->lastRenderAbsX << "," << v->lastRenderAbsY << ") mouse=("
                       << mx << "," << my << ")" << std::endl;
              h = v->parentHandle;
            }

            // Skip disabled controls
            if (!child->enabled) {
                return;
            }

            // Set focus to child
            SetFocus((void*)(uintptr_t)hitControl);
            uint32_t mouseActivateMsg = 0;
            if (event.button.button == SDL_BUTTON_LEFT) mouseActivateMsg = 0x0201; // WM_LBUTTONDOWN
            else if (event.button.button == SDL_BUTTON_RIGHT) mouseActivateMsg = 0x0204; // WM_RBUTTONDOWN
            else if (event.button.button == SDL_BUTTON_MIDDLE) mouseActivateMsg = 0x0207; // WM_MBUTTONDOWN
            if (mouseActivateMsg != 0) {
                // Host-side SDL input must not synchronously invoke guest
                // WndProcs for WM_MOUSEACTIVATE. That can run guest code on
                // whichever WHPX thread context happens to be current instead
                // of the window's UI thread. Treat client clicks as the common
                // MA_ACTIVATE case and queue the real mouse message below.
                const int mouseActivateResult = 1; // MA_ACTIVATE
                if (mouseActivateResult == 2 || mouseActivateResult == 4) {
                    return;
                }
            }

            // Determine type
            std::string lowerClass = child->className;
            std::transform(lowerClass.begin(), lowerClass.end(), lowerClass.begin(), ::tolower);
            bool isListOrCombo = (lowerClass == "listbox" || lowerClass == "combobox" || child->className == "atom:32771" || child->className == "atom:32773");
            bool isButton = !isListOrCombo && (lowerClass == "button" || child->className == "atom:32768");
            bool isTabControl = !child->guestClassProc && (lowerClass == "systabcontrol32");
            bool isToolbar = (lowerClass == "toolbarwindow32");
            bool isTreeView = (lowerClass == "systreeview32" || lowerClass == "syslistview32");

            // Coordinates relative to the hit control (works for nested children).
            int ctrlRelX = rootClientX;
            int ctrlRelY = rootClientY;
            uint32_t curr = hitControl;
            while (curr != win.handle) {
                VirtualWindow* v = GetWindow(curr);
                if (!v) break;
                ctrlRelX -= v->rect.x;
                ctrlRelY -= v->rect.y;
                curr = v->parentHandle;
            }

            // Handle scrollbar clicks on listboxes with WS_VSCROLL
            if (isListOrCombo && (child->style & 0x00200000)) {
                int sbX = child->rect.w - 2 - 16; // scrollbar left edge (relative to child)
                if (ctrlRelX >= sbX && ctrlRelX < child->rect.w - 2) {
                    int sbY = 2;
                    int sbH = child->rect.h - 4;
                    int arrowH = 16;
                    int trackH = sbH - arrowH * 2;
                    int totalItems = (int)child->listItems.size();
                    int viewH = child->rect.h - 4;
                    int totalItemH = totalItems * child->listItemHeight;
                    // Rounded up like the wheel, so the last item can be scrolled fully into view.
                    int maxTop = std::max(0, (totalItemH - viewH + child->listItemHeight - 1) / child->listItemHeight);
                    const int topBefore = child->listTopIndex;

                    if (ctrlRelY < sbY + arrowH) {
                        // Up arrow: scroll up by 1
                        child->listTopIndex = std::max(0, child->listTopIndex - 1);
                    } else if (ctrlRelY >= sbY + sbH - arrowH) {
                        // Down arrow: scroll down by 1
                        child->listTopIndex = std::min(maxTop, child->listTopIndex + 1);
                    } else if (trackH > 8 && totalItemH > viewH) {
                        // Track or thumb
                        float thumbRatio = (float)viewH / (float)totalItemH;
                        int thumbH = std::max(8, (int)(trackH * thumbRatio));
                        float scrollFrac = (float)child->listTopIndex * child->listItemHeight /
                                           (float)(totalItemH - viewH);
                        if (scrollFrac < 0) scrollFrac = 0;
                        if (scrollFrac > 1) scrollFrac = 1;
                        int thumbY = sbY + arrowH + (int)(scrollFrac * (trackH - thumbH));

                        if (ctrlRelY >= thumbY && ctrlRelY < thumbY + thumbH) {
                            // Thumb drag: start dragging
                            child->scrollbarDragging = true;
                            child->scrollbarDragBaseY = ctrlRelY;
                            child->scrollbarDragBaseIndex = child->listTopIndex;
                        } else if (ctrlRelY < thumbY) {
                            // Track above thumb: page up
                            int pageSize = (viewH / child->listItemHeight) - 1;
                            if (pageSize < 1) pageSize = 1;
                            child->listTopIndex = std::max(0, child->listTopIndex - pageSize);
                        } else {
                            // Track below thumb: page down
                            int pageSize = (viewH / child->listItemHeight) - 1;
                            if (pageSize < 1) pageSize = 1;
                            child->listTopIndex = std::min(maxTop, child->listTopIndex + pageSize);
                        }
                    }
                    // An owner-drawn list box only redraws through WM_PAINT.
                    if (child->listTopIndex != topBefore) {
                        child->needsRepaint = true;
                        needsRepaint = true;
                    }
                    return;
                }
            }
            
            if (isButton) {
                uint32_t lParam = (uint32_t)((ctrlRelY << 16) | (ctrlRelX & 0xFFFF));
                uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
                uint32_t msg = 0;
                if (event.button.button == SDL_BUTTON_LEFT) {
                    msg = 0x0201; // WM_LBUTTONDOWN
                    uint32_t btnType = child->style & 0xF;
                    bool isCheckOrRadio = (btnType == 0x2 || btnType == 0x3 || btnType == 0x4 || btnType == 0x5 || btnType == 0x6 || btnType == 0x9);
                    if (!isCheckOrRadio && (btnType != 0x7)) { // Not checkbox, radio, 3state, or groupbox
                        if (child->enabled) {
                            child->buttonPressed = true;
                            if (btnType == 0xB) child->needsRepaint = true; // BS_OWNERDRAW: redraw as ODS_SELECTED
                        }
                    }
                    child->desktopClick = true;
                    draggingWindowHandle = hitControl;
                } else if (event.button.button == SDL_BUTTON_RIGHT) {
                    msg = 0x0204; // WM_RBUTTONDOWN
                } else if (event.button.button == SDL_BUTTON_MIDDLE) {
                    msg = 0x0207; // WM_MBUTTONDOWN
                }
                if (msg != 0) {
                    PushMessage(hitControl, msg, wParam, lParam);
                }
            } else if (isListOrCombo) {
                uint32_t lParam = (uint32_t)((ctrlRelY << 16) | (ctrlRelX & 0xFFFF));
                uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
                uint32_t msg = 0;
                if (event.button.button == SDL_BUTTON_LEFT) msg = 0x0201; // WM_LBUTTONDOWN
                
                if (msg != 0) {
                    LOG_DEBUG << "[Desktop] Mouse Click on " << child->className << " HWND=" << hitControl << " Msg=" << std::hex << msg << " lParam=" << lParam << std::dec << std::endl;
                    PushMessage(hitControl, msg, wParam, lParam);
                    draggingWindowHandle = hitControl;
                }
            } else if (isTabControl) {
                uint32_t lParam = (uint32_t)((ctrlRelY << 16) | (ctrlRelX & 0xFFFF));
                uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
                if (event.button.button == SDL_BUTTON_LEFT) {
                    PushMessage(hitControl, 0x0201, wParam, lParam); // WM_LBUTTONDOWN
                    draggingWindowHandle = hitControl;
                }
            } else if (isTreeView) {
                // The tree selects/expands on button-down and sends NM_CLICK on button-up.
                uint32_t lParam = (uint32_t)((ctrlRelY << 16) | (ctrlRelX & 0xFFFF));
                if (event.button.button == SDL_BUTTON_LEFT) {
                    PushMessage(hitControl, 0x0201, BuildMouseKeyFlagsForButtonEvent(event), lParam);
                    draggingWindowHandle = hitControl;
                } else if (event.button.button == SDL_BUTTON_RIGHT) {
                    PushMessage(hitControl, 0x0204, BuildMouseKeyFlagsForButtonEvent(event), lParam);
                    draggingWindowHandle = hitControl;
                }
            } else if (isToolbar && event.button.button == SDL_BUTTON_LEFT) {
                uint32_t lParam = (uint32_t)((ctrlRelY << 16) | (ctrlRelX & 0xFFFF));
                PushMessage(hitControl, 0x0201, BuildMouseKeyFlagsForButtonEvent(event), lParam);
                draggingWindowHandle = hitControl;
            } else if (mouseActivateMsg != 0 && ReceivesGuestMouseClicks(*child)) {
                uint32_t lParam = (uint32_t)((ctrlRelY << 16) | (ctrlRelX & 0xFFFF));
                PushMessage(hitControl, mouseActivateMsg, BuildMouseKeyFlagsForButtonEvent(event), lParam);
                draggingWindowHandle = hitControl;
            }
            return;
        }

        // If we reach here, the click was in the client area of the window itself
        
        SDL_Point winClient = mapScreenToWindowClient(win, mx, my);
        int winClientX = winClient.x;
        int winClientY = winClient.y;
        uint32_t lParam = (uint32_t)((winClientY << 16) | (winClientX & 0xFFFF));
        uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
        
        const bool inCustomNc = win.ncCustom && (!win.fullscreen || win.hostFullscreenOverride) &&
            (winLocalX < ncHit.client.left || winLocalX >= win.rect.w - ncHit.client.right ||
             winLocalY < ncHit.client.top || winLocalY >= win.rect.h - ncHit.client.bottom);
        const bool ncDblClick = inCustomNc && event.button.clicks >= 2 && (event.button.clicks % 2) == 0;
        uint32_t msg = 0;
        if (event.button.button == SDL_BUTTON_LEFT) msg = ncDblClick ? 0x0203 : 0x0201; // WM_LBUTTONDBLCLK / DOWN
        else if (event.button.button == SDL_BUTTON_RIGHT) msg = ncDblClick ? 0x0206 : 0x0204; // WM_RBUTTONDBLCLK / DOWN
        else if (event.button.button == SDL_BUTTON_MIDDLE) msg = ncDblClick ? 0x0209 : 0x0207; // WM_MBUTTONDBLCLK / DOWN
        
        if (msg != 0) {
            // See note above: avoid synchronous guest WM_MOUSEACTIVATE from
            // host input handling.
            const int mouseActivateResult = 1; // MA_ACTIVATE
            if (mouseActivateResult == 2 || mouseActivateResult == 4) {
                return;
            }
            PushMessage(win.handle, msg, wParam, lParam);
        }
        return;
      }
    } else {
      // Click on desktop background — check desktop icons
      bool clickedOnIcon = false;
      for (const auto& icon : m_desktopIcons) {
        SDL_Rect iconRect = {icon.x, icon.y, icon.w, icon.h + iconTextH};
        if (mx >= iconRect.x && mx < iconRect.x + iconRect.w &&
            my >= iconRect.y && my < iconRect.y + iconRect.h) {
          // No icon actions yet.
          clickedOnIcon = true;
          break;
        }
      }
      // In relative mouse mode (mouselook) mouseX/Y is an arbitrary accumulator that
      // drifts outside the game window, so a "miss" is not a real desktop click and
      // must not strip focus from the game (Max Payne: constant KILLFOCUS/SETFOCUS).
      // A fullscreen window covers the whole desktop, so a miss there is a stale
      // virtual cursor (e.g. the click that re-grabs the mouse after a release),
      // never a real desktop click: it must not unfocus (and so minimize) the game.
      bool fullscreenShown = false;
      for (const auto& w : windows)
        if (w.fullscreen && w.visible && !w.isMinimized) { fullscreenShown = true; break; }
      if (!clickedOnIcon && !fullscreenShown && fl_sdl_relative_mouse() != true) {
        // Deselect all windows when clicking empty desktop
        SetFocus(nullptr);
      }
    }
  } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
    lastCursorActivityTick = SDL_GetTicks();
    mouseButtonState &= ~SDL_BUTTON_MASK(event.button.button);
    LOG_INFO << "[Input] MOUSEBUTTONUP button=" << event.button.button
             << " pos=(" << mouseX << "," << mouseY << ") activePopup=" << hasActivePopup << std::endl;

    if (event.button.button == SDL_BUTTON_LEFT && menuPressActive) {
      menuPressActive = false;
      return;
    }

    // Clear scrollbar drag state on any mouse-up
    for (auto& w : windows) {
      w.scrollbarDragging = false;
    }

    int mx = mouseX;
    int my = mouseY;
    bool sentMouseUp = false;
    const bool releaseBypassesCapture = captureBypassPress;
    captureBypassPress = false;
    VirtualWindow* draggedWindow =
        draggingWindowHandle != 0 ? GetWindow(draggingWindowHandle) : nullptr;
    uint32_t captureHwnd = visibleCaptureWindow();
    if (captureHwnd != 0 && !releaseBypassesCapture) {
      VirtualWindow* captureWin = GetWindow(captureHwnd);
      if (captureWin) {
        int clientX = 0;
        int clientY = 0;
        if (captureWin->parentHandle == 0) {
          SDL_Point client = mapScreenToWindowClient(*captureWin, mx, my);
          clientX = client.x;
          clientY = client.y;
        } else {
          int childRelX = captureWin->rect.x;
          int childRelY = captureWin->rect.y;
          uint32_t anc = captureWin->parentHandle;
          VirtualWindow* topWin = nullptr;
          while (anc != 0) {
            VirtualWindow* pWin = GetWindow(anc);
            if (!pWin) break;
            if (pWin->parentHandle == 0) {
              topWin = pWin;
              break;
            }
            childRelX += pWin->rect.x;
            childRelY += pWin->rect.y;
            anc = pWin->parentHandle;
          }
          if (topWin) {
            SDL_Point client = mapScreenToWindowClient(*topWin, mx, my);
            clientX = client.x - childRelX;
            clientY = client.y - childRelY;
          } else {
            SDL_Point childOrigin = getAbsoluteChildOrigin(*captureWin);
            clientX = mx - childOrigin.x;
            clientY = my - childOrigin.y;
          }
        }

        uint32_t lParam = (uint32_t)((clientY << 16) | (clientX & 0xFFFF));
        uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
        uint32_t msg = 0;
        if (event.button.button == SDL_BUTTON_LEFT) msg = 0x0202; // WM_LBUTTONUP
        else if (event.button.button == SDL_BUTTON_RIGHT) msg = 0x0205; // WM_RBUTTONUP
        else if (event.button.button == SDL_BUTTON_MIDDLE) msg = 0x0208; // WM_MBUTTONUP
        if (msg != 0) {
          PushMessage(captureHwnd, msg, wParam, lParam);
          draggingWindowHandle = 0;
          isDragging = false;
          return;
        }
      }
    }
    
    // Check if we were pressing a button or clicking a listbox/combobox
    if (draggingWindowHandle != 0) {
      VirtualWindow *button = GetWindow(draggingWindowHandle);
      if (button) {
        // Check if it's a listbox/combobox first
        std::string lowerClass = button->className;
        std::transform(lowerClass.begin(), lowerClass.end(), lowerClass.begin(), ::tolower);
        bool isListOrCombo = (lowerClass == "listbox" || lowerClass == "combobox" || button->className == "atom:32771" || button->className == "atom:32773");

        if (lowerClass == "systreeview32" || lowerClass == "syslistview32") {
          const SDL_Point local = mapScreenToChildClient(*button, mx, my);
          const int clientX = local.x, clientY = local.y;
          uint32_t upMsg = 0;
          if (event.button.button == SDL_BUTTON_LEFT) upMsg = 0x0202;       // WM_LBUTTONUP
          else if (event.button.button == SDL_BUTTON_RIGHT) upMsg = 0x0205; // WM_RBUTTONUP
          if (upMsg != 0) {
            PushMessage(draggingWindowHandle, upMsg, BuildMouseKeyFlagsForButtonEvent(event),
                                   (uint32_t)((clientY << 16) | (clientX & 0xFFFF)));
            sentMouseUp = true;
          }
          draggingWindowHandle = 0;
          isDragging = false;
          return;
        }

        if (lowerClass == "toolbarwindow32") {
          const SDL_Point local = mapScreenToChildClient(*button, mx, my);
          int clientX = local.x;
          int clientY = local.y;
          if (event.button.button == SDL_BUTTON_LEFT) {
            uint32_t lParam = (uint32_t)((clientY << 16) | (clientX & 0xFFFF));
            PushMessage(draggingWindowHandle, 0x0202,
                                   BuildMouseKeyFlagsForButtonEvent(event), lParam);
            sentMouseUp = true;
          }
          draggingWindowHandle = 0;
          isDragging = false;
          return;
        }
        
        if (isListOrCombo) {
          // For ListBox/ComboBox, calculate coordinates relative to the control and send mouse-up.
          const SDL_Point local = mapScreenToChildClient(*button, mx, my);
          int childClientX = local.x;
          int childClientY = local.y;
          uint32_t lParam = (uint32_t)((childClientY << 16) | (childClientX & 0xFFFF));
          uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
          
          uint32_t msg = 0;
          if (event.button.button == SDL_BUTTON_LEFT) msg = 0x0202; // WM_LBUTTONUP
          else if (event.button.button == SDL_BUTTON_RIGHT) msg = 0x0205; // WM_RBUTTONUP
          else if (event.button.button == SDL_BUTTON_MIDDLE) msg = 0x0208; // WM_MBUTTONUP
          
          if (msg != 0) {
            PushMessage(draggingWindowHandle, msg, wParam, lParam);
            sentMouseUp = true;
          }
          draggingWindowHandle = 0;
          isDragging = false;
          return;
        }

        if (ReceivesGuestMouseClicks(*button)) {
          SDL_Point childPt = mapScreenToChildClient(*button, mx, my);
          uint32_t lParam = (uint32_t)((childPt.y << 16) | (childPt.x & 0xFFFF));
          uint32_t upMsg = 0;
          if (event.button.button == SDL_BUTTON_LEFT) upMsg = 0x0202; // WM_LBUTTONUP
          else if (event.button.button == SDL_BUTTON_RIGHT) upMsg = 0x0205; // WM_RBUTTONUP
          else if (event.button.button == SDL_BUTTON_MIDDLE) upMsg = 0x0208; // WM_MBUTTONUP
          if (upMsg != 0) {
            LOG_DEBUG << "[Desktop] Mouse BUTTONUP hwnd=" << draggingWindowHandle
                      << " screen(" << mx << "," << my << ") client(" << childPt.x << "," << childPt.y << ")" << std::endl;
            PushMessage(draggingWindowHandle, upMsg, BuildMouseKeyFlagsForButtonEvent(event), lParam);
            sentMouseUp = true;
          }
          draggingWindowHandle = 0;
          isDragging = false;
          return;
        }

        bool isTabControl = !button->guestClassProc && (lowerClass == "systabcontrol32");
        if (isTabControl) {
          const SDL_Point local = mapScreenToChildClient(*button, mx, my);
          int childClientX = local.x;
          int childClientY = local.y;
          uint32_t lParam = (uint32_t)((childClientY << 16) | (childClientX & 0xFFFF));
          uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
          if (event.button.button == SDL_BUTTON_LEFT) {
            PushMessage(draggingWindowHandle, 0x0202, wParam, lParam); // WM_LBUTTONUP
            sentMouseUp = true;

            if (button->parentHandle != 0 && !button->tabItems.empty() &&
                childClientX >= 0 && childClientY >= 0 &&
                childClientY < button->rect.h) {
              const int TAB_PAD = 8;
              int tabIndex = 0;
              int tabX = 2;
              for (int i = 0; i < (int)button->tabItems.size(); ++i) {
                int tabW = 60;
                if (s_font) {
                  int tw = 0, th = 0;
                  TTF_GetStringSize(s_font, button->tabItems[i].c_str(), 0, &tw, &th);
                  tabW = tw + TAB_PAD * 2;
                }
                if (childClientX >= tabX && childClientX < tabX + tabW) {
                  tabIndex = i;
                  break;
                }
                tabX += tabW;
                if (childClientX >= tabX) {
                  tabIndex = std::min(i + 1, (int)button->tabItems.size() - 1);
                }
              }
              button->tabActiveIndex = tabIndex;

              struct LocalNmhdr {
                uint32_t hwndFrom;
                uint32_t idFrom;
                uint32_t code;
              };

              uint32_t hdrAddr = guest::alloc(sizeof(LocalNmhdr));
              if (hdrAddr) {
                if (uint8_t* hdrPtr = guest::ptr(hdrAddr)) {
                  auto* hdr = (LocalNmhdr*)hdrPtr;
                  hdr->hwndFrom = button->handle;
                  hdr->idFrom = button->controlId;
                  hdr->code = ((uint32_t)-550) - 1; // TCN_SELCHANGE
                  PushMessage(button->parentHandle, 0x004E, button->controlId, hdrAddr); // WM_NOTIFY
                }
              }
            }
          }
          draggingWindowHandle = 0;
          isDragging = false;
          return;
        }
        
        // Check if button is actually a button control (not a listbox/combobox atom)
        bool isButtonClass = (lowerClass == "button" || button->className == "atom:32768");

        // Check button type for checkboxes/radios (they don't use buttonPressed for visual feedback)
        uint32_t btnType = button->style & 0xF;
        bool isCheckOrRadio = (btnType == 0x2 || btnType == 0x3 || btnType == 0x4 || btnType == 0x5 || btnType == 0x6 || btnType == 0x9);

        // Skip disabled buttons
        if (!button->enabled) {
            if (!isCheckOrRadio) button->buttonPressed = false;
            draggingWindowHandle = 0;
            isDragging = false;
            return;
        }

        // For push buttons, require buttonPressed (was set on mouse down)
        // For checkboxes/radios, just check if it's a button class
        bool shouldProcess = (event.button.button == SDL_BUTTON_LEFT) &&
                             isButtonClass && (isCheckOrRadio || button->buttonPressed);

        if (shouldProcess && button->parentHandle != 0) {
          VirtualWindow *parent = GetWindow(button->parentHandle);
          if (!parent) {
            if (!isCheckOrRadio) button->buttonPressed = false;
            draggingWindowHandle = 0;
            isDragging = false;
            return;
          }

          // Scaled like the WM_LBUTTONDOWN it got: in Half-Life's 2x launcher the
          // unscaled origin put every release outside the button, so no BN_CLICKED.
          const SDL_Point local = mapScreenToChildClient(*button, mx, my);
          int childClientX = local.x;
          int childClientY = local.y;
          uint32_t childLParam = (uint32_t)((childClientY << 16) | (childClientX & 0xFFFF));
          uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);
          uint32_t upMsg = 0;
          if (event.button.button == SDL_BUTTON_LEFT) upMsg = 0x0202; // WM_LBUTTONUP
          else if (event.button.button == SDL_BUTTON_RIGHT) upMsg = 0x0205; // WM_RBUTTONUP
          else if (event.button.button == SDL_BUTTON_MIDDLE) upMsg = 0x0208; // WM_MBUTTONUP
          if (upMsg != 0) {
            PushMessage(draggingWindowHandle, upMsg, wParam, childLParam);
            sentMouseUp = true;
          }
          
          // Check if mouse up is still over the button (click completed successfully)
          int clientX = childClientX;
          int clientY = childClientY;
          
          LOG_DEBUG << "[Desktop] Click Check: Mouse(" << mx << "," << my << ") Client(" << clientX << "," << clientY 
                    << ") Button(0,0 " << button->rect.w << "x" << button->rect.h << ")" << std::endl;

          if (clientX >= 0 &&
              clientX < button->rect.w &&
              clientY >= 0 &&
              clientY < button->rect.h) {
            // Button click completed - send WM_COMMAND
            LOG_DEBUG << "[Desktop] Button clicked! control ID=" << button->controlId
                      << " style=0x" << std::hex << button->style << std::dec << std::endl;

            // Check button type
            uint32_t buttonType = button->style & 0xF;
            bool isCheckBox = (buttonType == 0x2 || buttonType == 0x3 || buttonType == 0x5 || buttonType == 0x6);  // BS_CHECKBOX, BS_AUTOCHECKBOX, BS_3STATE, BS_AUTO3STATE
            bool isRadio = (buttonType == 0x4 || buttonType == 0x9);      // BS_RADIOBUTTON, BS_AUTORADIOBUTTON

            LOG_DEBUG << "[Desktop] buttonType=0x" << std::hex << buttonType << std::dec
                      << " isRadio=" << isRadio << " isCheckBox=" << isCheckBox << std::endl;

            if (isRadio) {
              // BS_AUTORADIOBUTTON checks itself and unchecks its auto-radio siblings
              // before BN_CLICKED, so the app's BM_GETCHECK sees the new state.
              // BS_RADIOBUTTON leaves the state to the app (BM_SETCHECK/CheckRadioButton).
              if (buttonType == 0x9) {
                for (auto& sibling : windows) {
                  if (sibling.parentHandle == button->parentHandle && sibling.handle != button->handle &&
                      (sibling.style & 0xF) == 0x9 && sibling.checkState != 0) {
                    sibling.checkState = 0;
                    sibling.needsRepaint = true;
                  }
                }
                button->checkState = 1;
              }
            } else if (isCheckBox) {
              // Only the auto styles change state on a click: BS_AUTOCHECKBOX toggles,
              // BS_AUTO3STATE cycles. BS_CHECKBOX and BS_3STATE leave the state to the
              // app (BM_SETCHECK on BN_CLICKED); toggling them here made the app's
              // BM_GETCHECK see the new state and flip it back (3DMark's test sheet
              // checkboxes lit for a moment and turned straight off).
              if (buttonType == 0x6) {
                  button->checkState = (button->checkState + 1) % 3;
              } else if (buttonType == 0x3) {
                  button->checkState = button->checkState ? 0 : 1;
              }
              button->buttonPressed = (button->checkState != 0);
            } else {
              // Push button: clear pressed state
              button->buttonPressed = false;
            }

            Desktop_SendButtonClick(parent->handle, button->controlId, button->handle);
          } else {
            // Mouse released outside button - only clear for push buttons
            if (!isCheckOrRadio) {
              button->buttonPressed = false;
            }
          }
          // BS_OWNERDRAW: redraw without ODS_SELECTED.
          if (btnType == 0xB) button->needsRepaint = true;
        }
        // No else needed - if not shouldProcess, nothing to clear
      } else {
        // Not dragging or clicking a button - send WM_LBUTTONUP to top window
        int mx = mouseX;
        int my = mouseY;
        uint32_t topLevelHit = findTopLevelHitAt(mx, my);
        if (topLevelHit != 0) {
            VirtualWindow* topWin = GetWindow(topLevelHit);
            if (topWin) {
                SDL_Point client = mapScreenToWindowClient(*topWin, mx, my);
                int clientX = client.x;
                int clientY = client.y;
                uint32_t lParam = (uint32_t)((clientY << 16) | (clientX & 0xFFFF));
                uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);

                uint32_t msg = 0;
                if (event.button.button == SDL_BUTTON_LEFT) msg = 0x0202; // WM_LBUTTONUP
                else if (event.button.button == SDL_BUTTON_RIGHT) msg = 0x0205; // WM_RBUTTONUP
                else if (event.button.button == SDL_BUTTON_MIDDLE) msg = 0x0208; // WM_MBUTTONUP

                if (msg != 0) {
                    PushMessage(topWin->handle, msg, wParam, lParam);
                    sentMouseUp = true;
                }
            }
        }
      }
    }

    if (!sentMouseUp) {
      for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
        if (it->visible && it->parentHandle == 0) {
          SDL_Rect hitRect = getRenderedTopLevelRect(*it);
          if (mx >= hitRect.x && mx < hitRect.x + hitRect.w &&
              my >= hitRect.y && my < hitRect.y + hitRect.h) {

          SDL_Point client = mapScreenToWindowClient(*it, mx, my);
          int clientX = client.x;
          int clientY = client.y;
          uint32_t lParam = (uint32_t)((clientY << 16) | (clientX & 0xFFFF));
          uint32_t wParam = BuildMouseKeyFlagsForButtonEvent(event);

          uint32_t msg = 0;
          if (event.button.button == SDL_BUTTON_LEFT) msg = 0x0202; // WM_LBUTTONUP
          else if (event.button.button == SDL_BUTTON_RIGHT) msg = 0x0205; // WM_RBUTTONUP
          else if (event.button.button == SDL_BUTTON_MIDDLE) msg = 0x0208; // WM_MBUTTONUP

          if (msg != 0) {
            PushMessage(it->handle, msg, wParam, lParam);
          }
          break;
          }
        }
      }
    }
    
    isDragging = false;
    draggingWindowHandle = 0;
  } else if (event.type == SDL_EVENT_MOUSE_MOTION) {
    const bool returningToCenter = m_centerReturnEvent;
    m_centerReturnEvent = false;
    if (!returningToCenter) {
      lastCursorActivityTick = SDL_GetTicks();
    }
    const int prevMouseX = mouseX;
    const int prevMouseY = mouseY;
    const int rawX = event.motion.x;
    const int rawY = event.motion.y;
    const int rawRelX = event.motion.xrel;
    const int rawRelY = event.motion.yrel;
    const uint64_t nowCounter = SDL_GetPerformanceCounter();
    float dtMs = 8.0f;
    if (m_lastMouseMotionCounter != 0 && nowCounter > m_lastMouseMotionCounter) {
      dtMs = (float)((double)(nowCounter - m_lastMouseMotionCounter) * 1000.0 /
                     (double)SDL_GetPerformanceFrequency());
    }
    m_lastMouseMotionCounter = nowCounter;

    const bool relativeMode = fl_sdl_relative_mouse() == true;
    const bool useScaledMotion = relativeMode ||
                                 std::abs(m_mouseFilter.sensitivity - 1.0f) > 0.001f ||
                                 m_mouseFilter.smoothing ||
                                 m_mouseFilter.accelProfile != 0;
    if (returningToCenter) {
      auto approach = [](int pos, int center) {
        const int distance = center - pos;
        if (!distance) return pos;
        const int step = std::max(1, std::abs(distance) / 4);
        return pos + (distance > 0 ? std::min(step, distance) : -std::min(step, -distance));
      };
      mouseX = approach(mouseX, m_screenWidth / 2);
      mouseY = approach(mouseY, m_screenHeight / 2);
    } else if (useScaledMotion) {
      // Relative deltas move the pointer in host pixels, but GetCursorPos divides
      // by the fullscreen scale (MapHostToGuest). On Windows one count moves the
      // cursor about one screen pixel at any mode, so a Win32-cursor game (Half-Life
      // recentres with SetCursorPos) lost 5-6x sensitivity at 320x240 fullscreen.
      // Scale by host pixels per guest pixel; 1 when nothing is scaled. DirectInput
      // reports raw counts, so an acquired DInput mouse keeps the plain delta.
      float relScaleX = 1.0f, relScaleY = 1.0f;
      if (relativeMode && !HasAcquiredMouse()) {
        int ax = 0, ay = 0, bx = 0, by = 0;
        MapGuestToHost(0, 0, ax, ay);
        MapGuestToHost(100, 100, bx, by);
        if (bx - ax > 100) relScaleX = (bx - ax) / 100.0f;
        if (by - ay > 100) relScaleY = (by - ay) / 100.0f;
      }
      int dx = 0, dy = 0;
      ProcessMouseMotionDelta(m_mouseFilter, m_mouseFilterState,
                              rawRelX, rawRelY, dtMs, relScaleX, relScaleY, dx, dy);
      mouseX += dx;
      mouseY += dy;
    } else {
      // Pointer events arrive in the cropped view; the guest desktop is offset by its origin.
      SDL_Rect crop;
      const bool cropped = GetEffectiveCrop(m_screenWidth, m_screenHeight, crop);
      mouseX = rawX + (cropped ? crop.x : 0);
      mouseY = rawY + (cropped ? crop.y : 0);
      m_mouseFilterState.Reset();
    }

    // Handle scrollbar thumb dragging
    for (auto& w : windows) {
      if (w.scrollbarDragging) {
        bool isListOrCombo = (w.className == "ListBox" || w.className == "LISTBOX" ||
                              w.className == "atom:32771" || w.className == "ComboBox" ||
                              w.className == "COMBOBOX" || w.className == "atom:32773");
        if (!isListOrCombo || !(w.style & 0x00200000)) {
          w.scrollbarDragging = false;
          break;
        }
        int my = mapScreenToChildClient(w, mouseX, mouseY).y;
        int sbY = 2;
        int sbH = w.rect.h - 4;
        int arrowH = 16;
        int trackH = sbH - arrowH * 2;
        int totalItemH = (int)w.listItems.size() * w.listItemHeight;
        int viewH = w.rect.h - 4;
        if (trackH <= 8 || totalItemH <= viewH) {
          w.scrollbarDragging = false;
          break;
        }
        float thumbRatio = (float)viewH / (float)totalItemH;
        int thumbH = std::max(8, (int)(trackH * thumbRatio));
        int maxTop = std::max(0, (totalItemH - viewH + w.listItemHeight - 1) / w.listItemHeight);
        // Convert mouse delta to scroll delta
        int deltaY = my - w.scrollbarDragBaseY;
        float scrollRange = (float)(trackH - thumbH);
        float fracDelta = (float)deltaY / scrollRange;
        int topDelta = (int)(fracDelta * maxTop + 0.5f);
        const int newTop = std::max(0, std::min(maxTop, w.scrollbarDragBaseIndex + topDelta));
        if (newTop != w.listTopIndex) {
          w.listTopIndex = newTop;
          w.needsRepaint = true; // an owner-drawn list box only redraws through WM_PAINT
          needsRepaint = true;
        }
        break;
      }
    }

    int clampW = m_screenWidth;
    int clampH = m_screenHeight;
    for (const auto& w : windows) {
      if (w.visible && w.parentHandle == 0 && w.fullscreen) {
        if (w.displayOverride.w > 0 && w.displayOverride.h > 0) {
          clampW = w.displayOverride.w;
          clampH = w.displayOverride.h;
        } else if (w.rect.w > 0 && w.rect.h > 0) {
          clampW = w.rect.w;
          clampH = w.rect.h;
        }
        break;
      }
    }

    // Confine mouse unless the user released it with Ctrl+G.
    // m_mouseReleased is toggled by setMouseCapture in main.cpp.
    if (!m_mouseReleased) {
        // Clamp + clip only in ABS mode. REL mode skips because the
        // accumulated mouseX/Y from xrel/yrel deltas is an arbitrary
        // reference point — clamping it would freeze mouselook at edges
        // (eee8673 — Thief demo fix). A visible guest cursor with no exclusive
        // DInput mouse is a pointer UI, not mouselook: Windows keeps that cursor
        // on screen, so clamp it (MTM2's MFC menus drifted off to y=-10000).
        const bool pointerUi = IsCursorVisible() &&
                               GetCurrentCursorHandle() != 0 &&
                               !HasAcquiredExclusiveMouse();
        // A game that draws its own cursor and reads WM_MOUSEMOVE (no DInput
        // mouse at all, e.g. King's Quest 8) also needs the clamp: unclamped
        // REL deltas drift the position off-screen and clicks land at y=0.
        const bool win32MouseOnly = !HasAcquiredMouse();
        if (!relativeMode || m_centerReturningMouse || pointerUi || win32MouseOnly) {
            const int preClipX = mouseX;
            const int preClipY = mouseY;
            SDL_Rect crop;
            const bool cropped = GetEffectiveCrop(m_screenWidth, m_screenHeight, crop);
            const int left = cropped ? crop.x : 0;
            const int top = cropped ? crop.y : 0;
            const int right = cropped ? crop.x + crop.w : clampW;
            const int bottom = cropped ? crop.y + crop.h : clampH;
            if (right > left) mouseX = std::max(left, std::min(mouseX, right - 1));
            if (bottom > top) mouseY = std::max(top, std::min(mouseY, bottom - 1));
            ApplyCursorClip(mouseX, mouseY);
            if (cropped) {
                mouseX = std::max(left, std::min(mouseX, right - 1));
                mouseY = std::max(top, std::min(mouseY, bottom - 1));
            }
            if (mouseX != preClipX || mouseY != preClipY) {
                SyncHostCursorToDesktopPos(mouseX, mouseY);
            }
        }
    }
    mouseDeltaX += (mouseX - prevMouseX);
    mouseDeltaY += (mouseY - prevMouseY);

    if (isDragging && draggingWindowHandle != 0) {
      VirtualWindow *win = GetWindow(draggingWindowHandle);
      if (win) {
        const float gdiScale = EffectiveGdiScale(*win);
        int newX = mouseX - dragOffsetX;
        int newY = mouseY - dragOffsetY;
        const int scaledW = (gdiScale > 1.0f) ? (int)lroundf(win->rect.w * gdiScale) : win->rect.w;
        const int scaledH = (gdiScale > 1.0f) ? (int)lroundf(win->rect.h * gdiScale) : win->rect.h;

        // Clamp to screen bounds
        newX = std::max(0, std::min(newX, m_screenWidth - scaledW));
        newY = std::max(0, std::min(newY, m_screenHeight - scaledH));
        if (gdiScale > 1.0f) {
          newX = (int)lroundf(newX / gdiScale);
          newY = (int)lroundf(newY / gdiScale);
        }

        const bool moved = win->rect.x != newX || win->rect.y != newY;
        win->rect.x = newX;
        win->rect.y = newY;
        // Real Windows tells the window it moved (WM_MOVE, client origin in
        // screen coordinates). Windowed DirectDraw games recompute their
        // primary-surface blit rectangle from it; without it they keep
        // drawing at the old position while the presenter reads the new one.
        if (moved && win->parentHandle == 0 && !win->fullscreen) {
          const SDL_Point off = TopLevelClientOffsets(*win);
          const uint32_t cx = (uint32_t)(uint16_t)(win->rect.x + off.x);
          const uint32_t cy = (uint32_t)(uint16_t)(win->rect.y + off.y);
          PushMessage(win->handle, 0x0003 /* WM_MOVE */, 0, cx | (cy << 16));
        }
      }
    }

    // Propagate mouse move to captured window (if any), otherwise focused window,
    // but suppress duplicate
    // packets with identical coords/target to avoid queue flooding.
    uint32_t targetHwnd = visibleCaptureWindow();
    if (targetHwnd != 0 && !GetWindow(targetHwnd)) targetHwnd = 0;
    const uint32_t motionTopHit = findTopLevelHitAt(mouseX, mouseY);
    bool motionOverOtherTopLevel = false;
    if (targetHwnd != 0 && mouseButtonState == 0 && motionTopHit != 0) {
      const uint32_t captureTopLevel = topLevelAncestor(targetHwnd);
      const VirtualWindow* captureTopWin = captureTopLevel != 0 ? GetWindow(captureTopLevel) : nullptr;
      const VirtualWindow* motionTopWin = GetWindow(motionTopHit);
      const bool ownedOrDisabledCapture =
          (captureTopWin && !captureTopWin->enabled) ||
          (motionTopWin && motionTopWin->ownerHandle == captureTopLevel);
      const bool bothFullscreen = motionTopWin && motionTopWin->fullscreen &&
                                  captureTopWin && captureTopWin->fullscreen &&
                                  !ownedOrDisabledCapture;
      if (captureTopLevel != 0 && motionTopHit != captureTopLevel && !bothFullscreen) {
        targetHwnd = 0;
        motionOverOtherTopLevel = true;
      }
    }
    // A modal dialog disables its owner, but focus can stay on the owner when
    // the dialog never takes it. Windows sends no mouse input to a disabled
    // window, so motion over another top-level belongs to that window: routed
    // to the owner instead, its WM_SETCURSOR handler blanked the pointer while
    // it was over the dialog.
    if (targetHwnd == 0 && !motionOverOtherTopLevel && motionTopHit != 0) {
      const uint32_t focusedTop = topLevelAncestor(GetFocusedWindow());
      const VirtualWindow* focusedTopWin = focusedTop ? GetWindow(focusedTop) : nullptr;
      if (focusedTopWin && !focusedTopWin->enabled && focusedTop != motionTopHit) {
        motionOverOtherTopLevel = true;
      }
    }
    if (targetHwnd == 0) {
      // Owner-draw buttons (Unreal's WCoolButton) track hover from their own
      // WM_MOUSEMOVE, which Windows sends to the window under the cursor.
      const uint32_t topHit = motionTopHit;
      for (auto it = windows.rbegin(); topHit != 0 && it != windows.rend(); ++it) {
        const VirtualWindow& w = *it;
        if (w.parentHandle == 0 || !w.visible || !w.enabled || (w.style & 0xF) != 0xB) continue; // BS_OWNERDRAW
        std::string cls = w.className;
        std::transform(cls.begin(), cls.end(), cls.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (cls != "button" && cls != "atom:32768") continue;
        // Test in the button's client space, mapped like the WM_MOUSEMOVE it
        // receives. The unscaled screen origin missed buttons in a scaled
        // fullscreen dialog (Half-Life's 640x480 launcher shown at 1280x960):
        // hover picked the wrong button and sent it coordinates like (-21,-119).
        const SDL_Point local = mapScreenToChildClient(w, mouseX, mouseY);
        if (local.x < 0 || local.x >= w.rect.w || local.y < 0 || local.y >= w.rect.h) continue;
        // Must sit in the topmost window here, with every ancestor shown.
        uint32_t root = w.parentHandle;
        bool shown = true;
        while (VirtualWindow* anc = GetWindow(root)) {
          if (!anc->visible) { shown = false; break; }
          if (anc->parentHandle == 0) break;
          root = anc->parentHandle;
        }
        if (shown && root == topHit) {
          targetHwnd = w.handle;
          break;
        }
      }
    }
    if (targetHwnd == 0) {
      if (motionOverOtherTopLevel) {
        const uint32_t focused = GetFocusedWindow();
        targetHwnd = (focused != 0 && topLevelAncestor(focused) == motionTopHit)
                         ? focused
                         : motionTopHit;
      } else {
        targetHwnd = GetFocusedWindow();
      }
    }
    // A launcher can close its focused control after spawning a child game.
    // Its saved HWND is no longer a valid motion target on this desktop.
    if (targetHwnd != 0 && !GetWindow(targetHwnd)) targetHwnd = 0;
    if (targetHwnd == 0) {
        // No window has focus yet — fall back to the topmost visible top-level window.
        // This handles games that render via DDraw/GDI and read mouse via WM_MOUSEMOVE
        // but never explicitly call SetFocus/ShowWindow.
        for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
            if (it->visible && it->parentHandle == 0) {
                targetHwnd = it->handle;
                break;
            }
        }
    }
    if (targetHwnd != 0) {
        VirtualWindow* win = GetWindow(targetHwnd);
        if (win) {
            int clientX = 0;
            int clientY = 0;
            const bool forcedGdiFullscreen =
                win->parentHandle == 0 && win->fullscreen &&
                !(win->ncCustom && win->hostFullscreenOverride) &&
                DDraw::CooperativeWindow() == 0 &&
                win->fbWidth <= 0 && win->fbHeight <= 0 &&
                win->displayOverride.w > 0 && win->displayOverride.h > 0;

            if (forcedGdiFullscreen && GetCaptureWindow() == targetHwnd) {
                int screenX = mouseX;
                int screenY = mouseY;
                MapHostToGuest(mouseX, mouseY, screenX, screenY);
                if (win->hostFullscreenOverride) {
                    ClientPointToScreen(targetHwnd, screenX, screenY);
                }
                if (!MapRecentClientAnchor(targetHwnd, screenX, screenY,
                                                       clientX, clientY)) {
                    SDL_Point client = mapScreenToWindowClient(*win, mouseX, mouseY);
                    clientX = client.x;
                    clientY = client.y;
                }
            } else if (win->parentHandle == 0) {
                SDL_Point client = mapScreenToWindowClient(*win, mouseX, mouseY);
                clientX = client.x;
                clientY = client.y;
            } else {
                int childRelX = win->rect.x;
                int childRelY = win->rect.y;
                uint32_t anc = win->parentHandle;
                VirtualWindow* topWin = nullptr;
                while (anc != 0) {
                    VirtualWindow* pWin = GetWindow(anc);
                    if (!pWin) break;
                    if (pWin->parentHandle == 0) {
                        topWin = pWin;
                        break;
                    }
                    childRelX += pWin->rect.x;
                    childRelY += pWin->rect.y;
                    anc = pWin->parentHandle;
                }
                if (topWin) {
                    SDL_Point client = mapScreenToWindowClient(*topWin, mouseX, mouseY);
                    clientX = client.x - childRelX;
                    clientY = client.y - childRelY;
                } else {
                    SDL_Point childOrigin = getAbsoluteChildOrigin(*win);
                    clientX = mouseX - childOrigin.x;
                    clientY = mouseY - childOrigin.y;
                }
            }
            
            // Push DInput mouse delta events so games using DirectInput
            // for cursor positioning see movement (critical for child-process
            // Desktop mode where the main SDL event loop doesn't run).
            if (!s_dinputMotionPushed) {
                PushDInputEvent(true, 0x00, (uint32_t)rawRelX); // DIMOFS_X
                PushDInputEvent(true, 0x04, (uint32_t)rawRelY); // DIMOFS_Y
            }
            if (rawRelX != 0) ForwardDInputMouseToClient(targetHwnd, 0x00, (uint32_t)rawRelX);
            if (rawRelY != 0) ForwardDInputMouseToClient(targetHwnd, 0x04, (uint32_t)rawRelY);

            uint32_t lParam = (uint32_t)((clientY << 16) | (clientX & 0xFFFF));
            // Real Windows sends WM_NCHITTEST and WM_SETCURSOR synchronously
            // (they never enter the message queue). Posting them floods the queue
            // and starves games that only render when PeekMessage returns empty.
            // Those are synthesized in MyDispatchMessageA before mouse dispatch.
            // Post only WM_MOUSEMOVE with coalescing.
            PushMessage(targetHwnd, 0x0200, BuildCurrentMouseKeyFlags(), lParam); // WM_MOUSEMOVE
        }
    }

    static uint32_t s_lastMouseLogTick = 0;
    static uint32_t s_lastLoggedTarget = 0;
    static int s_lastLoggedMouseX = -1;
    static int s_lastLoggedMouseY = -1;
    const uint32_t now = SDL_GetTicks();
    if (targetHwnd != s_lastLoggedTarget ||
        mouseX != s_lastLoggedMouseX ||
        mouseY != s_lastLoggedMouseY) {
      if (now - s_lastMouseLogTick >= 250 || targetHwnd != s_lastLoggedTarget) {
        LOG_DEBUG << "[Desktop] SDL_EVENT_MOUSE_MOTION raw=(" << rawX << "," << rawY
                 << ") rel=(" << rawRelX << "," << rawRelY
                 << ") mode=" << (relativeMode ? "REL" : "ABS")
                 << " clipped=(" << mouseX << "," << mouseY << ")"
                 << " target=0x" << std::hex << targetHwnd
                 << " capture=0x" << GetCaptureWindow()
                 << " focus=0x" << GetFocusedWindow()
                 << std::dec << std::endl;
        s_lastMouseLogTick = now;
        s_lastLoggedTarget = targetHwnd;
        s_lastLoggedMouseX = mouseX;
        s_lastLoggedMouseY = mouseY;
      }
    }

    // Handle hover effects
    // If popup is active, check if hovering over menu bar to switch menus
    if (hasActivePopup) {
      // Find the owner window
      VirtualWindow* ownerWin = GetWindow(activePopupOwnerWindow);
      // Menu hover/selection clickable if: not fullscreen, OR (fullscreen AND menu is toggled visible)
      bool menuClickable = ownerWin && (!ownerWin->fullscreen || FullscreenMenuShown(*ownerWin));
      if (menuClickable && ownerWin->menuHandle != 0 && !ownerWin->menuItemRects.empty()) {
        SDL_Rect ownerRect = getRenderedTopLevelRect(*ownerWin);
        const NcLayout ncOwner = NonClientLayout(*ownerWin, true);
        const float gdiScale = EffectiveGdiScale(*ownerWin);
        const int localY = (gdiScale > 1.0f) ? (int)floorf((mouseY - ownerRect.y) / gdiScale)
                                             : (mouseY - ownerRect.y);
        
        // Check if mouse is in menu bar area
        if (localY >= ncOwner.menuTop && localY < ncOwner.menuTop + ClassicNc::kMenuHeight &&
            mouseX >= ownerRect.x && mouseX < ownerRect.x + ownerRect.w) {
          
          // Check which menu item we're hovering over
          for (size_t i = 0; i < ownerWin->menuItemRects.size(); i++) {
            SDL_Rect& itemRect = ownerWin->menuItemRects[i];
            if (mouseX >= itemRect.x && mouseX < itemRect.x + itemRect.w &&
                mouseY >= itemRect.y && mouseY < itemRect.y + itemRect.h) {
              
              // Get the menu data to find the submenu
              const Menu* menu = GetMenuData(ownerWin->menuHandle);
              if (menu && i < menu->items.size()) {
                const MenuItem& item = menu->items[i];
                
                // If this is a different popup menu, switch to it
                uint32_t rootHandle = popupParents.empty() ? activePopupMenuHandle : popupParents.front().handle;
                if ((item.flags & 0x0010) && item.subMenuHandle != rootHandle) {
                  LOG_DEBUG << "[Desktop] Switching to popup menu " << item.subMenuHandle << std::endl;
                  popupParents.clear();
                  popupItemRects.clear();
                  activePopupMenuHandle = item.subMenuHandle;
                  popupX = itemRect.x;
                  popupY = itemRect.y + itemRect.h;
                  hoveredPopupItem = -1; // Reset hover
                  PushMessage(activePopupOwnerWindow, 0x0117 /* WM_INITMENUPOPUP */, item.subMenuHandle, static_cast<uint32_t>(i));
                  return;
                }
              }
              break;
            }
          }
        }
      }
      
      // Moving back to an ancestor closes its descendants when another item is selected.
      for (size_t level = popupParents.size(); level > 0; --level) {
        auto& parent = popupParents[level - 1];
        int hit = -1;
        for (size_t i = 0; i < parent.itemRects.size(); ++i) {
          const auto& rect = parent.itemRects[i];
          if (mouseX >= rect.x && mouseX < rect.x + rect.w &&
              mouseY >= rect.y && mouseY < rect.y + rect.h) {
            hit = static_cast<int>(i);
            break;
          }
        }
        if (hit >= 0) {
          if (hit != parent.hoveredItem) {
            activePopupMenuHandle = parent.handle;
            popupX = parent.x;
            popupY = parent.y;
            popupItemRects = std::move(parent.itemRects);
            popupParents.resize(level - 1);
          } else {
            return;
          }
          break;
        }
      }

      for (size_t i = 0; i < popupItemRects.size(); i++) {
        const SDL_Rect& itemRect = popupItemRects[i];
        if (mouseX >= itemRect.x && mouseX < itemRect.x + itemRect.w &&
            mouseY >= itemRect.y && mouseY < itemRect.y + itemRect.h) {
          hoveredPopupItem = static_cast<int>(i);
          const Menu* popup = GetMenuData(activePopupMenuHandle);
          if (popup && i < popup->items.size() && popup->items[i].subMenuHandle != 0 &&
              !(popup->items[i].flags & (0x0003 | 0x0800))) {
            uint32_t childHandle = popup->items[i].subMenuHandle;
            int childX = itemRect.x + itemRect.w;
            int childY = itemRect.y;
            popupParents.push_back({activePopupMenuHandle, popupX, popupY,
                                    std::move(popupItemRects), static_cast<int>(i)});
            activePopupMenuHandle = childHandle;
            popupX = childX;
            popupY = childY;
            popupItemRects.clear();
            hoveredPopupItem = -1;
            PushMessage(activePopupOwnerWindow, 0x0117 /* WM_INITMENUPOPUP */, childHandle, static_cast<uint32_t>(i));
          }
          break;
        }
      }
    }
  } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
    // Scroll open ComboBox dropdowns
    int scrollDelta = -event.wheel.integer_y; // positive = scroll down
    if (scrollDelta == 0) return;
    
    std::function<void(uint32_t, int, int)> scrollCombo = [&](uint32_t parentHwnd, int absX, int absY) {
        VirtualWindow* parent = GetWindow(parentHwnd);
        if (!parent || !parent->visible) return;
        for (uint32_t childHandle : parent->children) {
            VirtualWindow* child = GetWindow(childHandle);
            if (!child || !child->visible) continue;
            if (child->className == "SysTreeView32" && mouseX >= absX + child->rect.x &&
                mouseX < absX + child->rect.x + child->rect.w && mouseY >= absY + child->rect.y &&
                mouseY < absY + child->rect.y + child->rect.h) {
                std::vector<TreeViewUI::Row> rows;
                TreeViewUI::VisibleRows(*child, rows);
                const TreeViewUI::Layout L = TreeViewUI::MakeLayout(*child, rows.size());
                const int maxFirst = std::max(0, (int)rows.size() - L.visibleRows);
                child->treeScrollRow = std::clamp(L.firstRow + scrollDelta * 3, 0, maxFirst);
                child->needsRepaint = true;
                return;
            }
            if (child->className == "SysListView32" && mouseX >= absX + child->rect.x &&
                mouseX < absX + child->rect.x + child->rect.w && mouseY >= absY + child->rect.y &&
                mouseY < absY + child->rect.y + child->rect.h) {
                const ListViewUI::Layout L = ListViewUI::MakeLayout(*child);
                const int maxFirst = std::max(0, (int)child->lvItems.size() - L.visibleRows);
                child->lvScrollRow = std::clamp(L.firstRow + scrollDelta * 3, 0, maxFirst);
                child->needsRepaint = true;
                return;
            }
            const bool isLB = (child->className == "ListBox" || child->className == "LISTBOX" ||
                               child->className == "listbox" || child->className == "atom:32771");
            if (isLB && !child->listItems.empty() && child->listItemHeight > 0 &&
                mouseX >= absX + child->rect.x && mouseX < absX + child->rect.x + child->rect.w &&
                mouseY >= absY + child->rect.y && mouseY < absY + child->rect.y + child->rect.h) {
                const int viewH = child->rect.h - 2 * ClassicNc::ControlBorder(child->style, child->extStyle);
                const int totalItemH = (int)child->listItems.size() * child->listItemHeight;
                const int maxTop = std::max(0, (totalItemH - viewH + child->listItemHeight - 1) /
                                                   child->listItemHeight);
                child->listTopIndex = std::clamp(child->listTopIndex + scrollDelta * 3, 0, maxTop);
                child->needsRepaint = true;
                needsRepaint = true;
                return;
            }
            bool isCB = (child->className == "ComboBox" || child->className == "COMBOBOX" || child->className == "atom:32773");
            if (isCB && child->comboBoxOpen && !child->listItems.empty()) {
                int maxVisible = 10;
                int visibleItems = std::min((int)child->listItems.size(), maxVisible);
                int itemH = child->listItemHeight;
                int dropdownH = visibleItems * itemH + 4;
                // Match the scaled dropdown and the coordinates used for clicks.
                const SDL_Point local = mapScreenToChildClient(*child, mouseX, mouseY);
                if (local.x >= 0 && local.x < child->rect.w &&
                    local.y >= child->ComboHeaderHeight() && local.y < child->ComboHeaderHeight() + dropdownH) {
                    int maxTop = std::max(0, (int)child->listItems.size() - maxVisible);
                    child->listTopIndex = std::max(0, std::min(maxTop, child->listTopIndex + scrollDelta));
                    needsRepaint = true;
                    return;
                }
            }
            // Recurse into children, adjusting for parent offsets
            int childAbsX = absX + child->rect.x;
            int childAbsY = absY + child->rect.y;
            scrollCombo(childHandle, childAbsX, childAbsY);
        }
    };
    
    for (auto& win : windows) {
        if (win.visible && win.parentHandle == 0) {
            SDL_Rect winRect = getRenderedTopLevelRect(win);
            SDL_Point clientOffsets = getTopLevelClientOffsets(win);
            scrollCombo(win.handle, winRect.x + clientOffsets.x, winRect.y + clientOffsets.y);
        }
    }
  }
}

void Desktop::SetCenterReturningMouse(bool enabled) {
  std::lock_guard<std::recursive_mutex> lock(m_mutex);
  m_centerReturningMouse = enabled;
  if (enabled) {
    mouseX = m_screenWidth / 2;
    mouseY = m_screenHeight / 2;
  }
}

void Desktop::UpdateCenterReturningMouse() {
  if (!m_centerReturningMouse || m_mouseReleased || !fl_sdl_relative_mouse()) return;
  const uint32_t now = SDL_GetTicks();
  if (now - m_lastCenterReturnTick < 16 ||
      (mouseX == m_screenWidth / 2 && mouseY == m_screenHeight / 2)) return;
  m_lastCenterReturnTick = now;
  m_centerReturnEvent = true;
  SDL_Event event{};
  event.type = SDL_EVENT_MOUSE_MOTION;
  HandleEvent(event);
}

void Desktop::MapHostToGuest(int hx, int hy, int& gx, int& gy) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    gx = hx;
    gy = hy;

    bool isFullscreen = false;
    int hostW = m_screenWidth;
    int hostH = m_screenHeight;

    VirtualWindow* win = nullptr;
    for (auto& w : windows) {
        if (w.fullscreen && w.parentHandle == 0 && w.visible && !(w.ncCustom && w.hostFullscreenOverride)) {
            win = &w;
            isFullscreen = true;
            hostW = w.rect.w;
            hostH = w.rect.h;
            if (w.displayOverride.w > 0 && w.displayOverride.h > 0) {
                hostW = w.displayOverride.w;
                hostH = w.displayOverride.h;
            }
            break;
        }
    }

    if (isFullscreen && hostW > 0 && hostH > 0) {
        uint32_t guestW = m_screenWidth;
        uint32_t guestH = m_screenHeight;
        
        if (win) {
            guestW = win->rect.w;
            guestH = win->rect.h;
        }

        const bool forcedGdiFullscreen =
            win && win->parentHandle == 0 && win->fullscreen &&
            (win->hostFullscreenOverride || DDraw::CooperativeWindow() == 0) &&
            win->fbWidth <= 0 && win->fbHeight <= 0 &&
            win->displayOverride.w > 0 && win->displayOverride.h > 0;
        if (forcedGdiFullscreen) {
            int clientW = 0;
            int clientH = 0;
            if (win->fbWidth > 0 && win->fbHeight > 0) {
                clientW = win->fbWidth;
                clientH = win->fbHeight;
            } else if (!win->hostFullscreenOverride && win->gdiAccumW > 0 && win->gdiAccumH > 0) {
                clientW = win->gdiAccumW;
                clientH = win->gdiAccumH;
            } else {
                GetFullscreenCanvasSize(*win, clientW, clientH);
            }
            if (clientW > 0 && clientH > 0) {
                guestW = (uint32_t)clientW;
                guestH = (uint32_t)clientH;
            }
        }
        
        uint32_t ddrawW = DDraw::s_ddrawWidth;
        uint32_t ddrawH = DDraw::s_ddrawHeight;
        if (win && win->fbWidth > 0 && win->fbHeight > 0 &&
            (win->hostFullscreenOverride || win->fbWidth != win->rect.w || win->fbHeight != win->rect.h)) {
            guestW = win->fbWidth;
            guestH = win->fbHeight;
        } else if (!forcedGdiFullscreen && ddrawW > 0 && ddrawH > 0 && DDraw::CooperativeWindow() != 0) {
            guestW = ddrawW;
            guestH = ddrawH;
        }

        // Apply vertical render offset to mouse coordinate.
        // When guest content is shifted by vertOffset pixels on screen,
        // the mouse pointing at the shifted content must be un-shifted
        // back to the original guest coordinate.
        int vo = 0;
        if (GetInstance())
            vo = GetInstance()->GetGameSettings().vertOffset;
        int mapHy = hy - vo;

        if (m_scaleMode != ScaleMode::None) {
            int offX = 0, offY = 0;
            float scaleX = 1.0f, scaleY = 1.0f;
            ComputeFramebufferScale((int)guestW, (int)guestH, hostW, hostH, offX, offY, scaleX, scaleY);
            if (scaleX > 0.0f && scaleY > 0.0f) {
                gx = (int)((hx - offX) / scaleX + 1e-4f);
                gy = (int)((mapHy - offY) / scaleY + 1e-4f);
            } else {
                gx = hx;
                gy = hy;
            }
            // Clamp to guest bounds
            if (gx < 0) gx = 0;
            if (gy < 0) gy = 0;
            if (gx >= (int)guestW) gx = (int)guestW - 1;
            if (gy >= (int)guestH) gy = (int)guestH - 1;
        } else {
            gx = (hx * (int)guestW) / hostW;
            gy = (hy * (int)guestH) / hostH;
        }
    } else if (m_gdiScale > 1.01f) {
        const VirtualWindow* gdiWin = nullptr;
        const uint32_t cap = GetCaptureWindow();
        if (cap != 0) {
            for (const auto& w : windows) {
                if (w.handle == cap && w.parentHandle == 0 && EffectiveGdiScale(w) > 1.0f) {
                    gdiWin = &w;
                    break;
                }
            }
        }
        if (!gdiWin) {
            for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
                if (!it->visible || it->parentHandle != 0 || EffectiveGdiScale(*it) <= 1.0f) continue;
                const SDL_Rect r = RenderedTopLevelRect(*it);
                if (hx >= r.x && hx < r.x + r.w && hy >= r.y && hy < r.y + r.h) {
                    gdiWin = &(*it);
                    break;
                }
            }
        }
        if (gdiWin) {
            const float scale = EffectiveGdiScale(*gdiWin);
            const SDL_Rect r = RenderedTopLevelRect(*gdiWin);
            gx = gdiWin->rect.x + (int)floorf((hx - r.x) / scale);
            gy = gdiWin->rect.y + (int)floorf((hy - r.y) / scale);
        } else {
            gx = (int)floorf(hx / m_gdiScale);
            gy = (int)floorf(hy / m_gdiScale);
        }
    }
}

void Desktop::MapGuestToHost(int gx, int gy, int& hx, int& hy) {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    hx = gx;
    hy = gy;

    bool isFullscreen = false;
    int hostW = m_screenWidth;
    int hostH = m_screenHeight;

    VirtualWindow* win = nullptr;
    for (auto& w : windows) {
        if (w.fullscreen && w.parentHandle == 0 && w.visible && !(w.ncCustom && w.hostFullscreenOverride)) {
            win = &w;
            isFullscreen = true;
            hostW = w.rect.w;
            hostH = w.rect.h;
            if (w.displayOverride.w > 0 && w.displayOverride.h > 0) {
                hostW = w.displayOverride.w;
                hostH = w.displayOverride.h;
            }
            break;
        }
    }

    if (isFullscreen && hostW > 0 && hostH > 0) {
        uint32_t guestW = m_screenWidth;
        uint32_t guestH = m_screenHeight;
        
        if (win) {
            guestW = win->rect.w;
            guestH = win->rect.h;
        }

        const bool forcedGdiFullscreen =
            win && win->parentHandle == 0 && win->fullscreen &&
            (win->hostFullscreenOverride || DDraw::CooperativeWindow() == 0) &&
            win->fbWidth <= 0 && win->fbHeight <= 0 &&
            win->displayOverride.w > 0 && win->displayOverride.h > 0;
        if (forcedGdiFullscreen) {
            int clientW = 0;
            int clientH = 0;
            if (win->fbWidth > 0 && win->fbHeight > 0) {
                clientW = win->fbWidth;
                clientH = win->fbHeight;
            } else if (!win->hostFullscreenOverride && win->gdiAccumW > 0 && win->gdiAccumH > 0) {
                clientW = win->gdiAccumW;
                clientH = win->gdiAccumH;
            } else {
                GetFullscreenCanvasSize(*win, clientW, clientH);
            }
            if (clientW > 0 && clientH > 0) {
                guestW = (uint32_t)clientW;
                guestH = (uint32_t)clientH;
            }
        }
        
        uint32_t ddrawW = DDraw::s_ddrawWidth;
        uint32_t ddrawH = DDraw::s_ddrawHeight;
        if (win && win->fbWidth > 0 && win->fbHeight > 0 &&
            (win->hostFullscreenOverride || win->fbWidth != win->rect.w || win->fbHeight != win->rect.h)) {
            guestW = win->fbWidth;
            guestH = win->fbHeight;
        } else if (!forcedGdiFullscreen && ddrawW > 0 && ddrawH > 0 && DDraw::CooperativeWindow() != 0) {
            guestW = ddrawW;
            guestH = ddrawH;
        }

        if (guestW > 0 && guestH > 0) {
            // Round up to the first host pixel that maps back to (gx, gy) in
            // MapHostToGuest / MapScreenToWindowClient. Truncating down (e.g.
            // 320 * 1.9958 = 638.67 -> 638) lands on the previous guest pixel,
            // so mouse clicks after SetCursorPos report (gx-1, gy-1) and drift.
            if (m_scaleMode != ScaleMode::None) {
                int offX = 0, offY = 0;
                float scaleX = 1.0f, scaleY = 1.0f;
                ComputeFramebufferScale((int)guestW, (int)guestH, hostW, hostH, offX, offY, scaleX, scaleY);
                hx = (int)std::ceil((double)gx * scaleX - 1e-4) + offX;
                hy = (int)std::ceil((double)gy * scaleY - 1e-4) + offY;
            } else {
                hx = gx > 0 ? (gx * hostW + (int)guestW - 1) / (int)guestW
                            : (gx * hostW) / (int)guestW;
                hy = gy > 0 ? (gy * hostH + (int)guestH - 1) / (int)guestH
                            : (gy * hostH) / (int)guestH;
            }
            if (gx >= 0 && gx < (int)guestW && hx >= hostW) hx = hostW - 1;
            if (gy >= 0 && gy < (int)guestH && hy >= hostH) hy = hostH - 1;
        }
    }
}
} // namespace User32
