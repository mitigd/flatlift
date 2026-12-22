// Description: Top-level render orchestrator â€” clear, top-level windows, popups, taskbar, cursor
#include "user32_internal.hpp"
#include "../../Common/IpcPerf.h"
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

// ============================================================

namespace User32 {
static std::string PopupMenuUtf8(const std::wstring& wtext, bool stripMnemonics) {
  std::string text;
  for (wchar_t wc : wtext) {
    if (wc <= 0x7F) {
      // ASCII
      text += (char)wc;
    } else if (wc <= 0x7FF) {
      // 2-byte sequence
      text += (char)(0xC0 | ((wc >> 6) & 0x1F));
      text += (char)(0x80 | (wc & 0x3F));
    } else if (wc <= 0xFFFF) {
      // 3-byte sequence
      text += (char)(0xE0 | ((wc >> 12) & 0x0F));
      text += (char)(0x80 | ((wc >> 6) & 0x3F));
      text += (char)(0x80 | (wc & 0x3F));
    } else {
      // 4-byte sequence (rare for wchar_t on Windows)
      text += (char)(0xF0 | ((wc >> 18) & 0x07));
      text += (char)(0x80 | ((wc >> 12) & 0x3F));
      text += (char)(0x80 | ((wc >> 6) & 0x3F));
      text += (char)(0x80 | (wc & 0x3F));
    }
  }
  return stripMnemonics ? StripMnemonics(text) : text;
}

void Desktop::Render(SDL_Renderer *renderer) {
  PR::IpcPerf::Scope renderTiming("parent.desktop_render_lock_and_draw");
  std::lock_guard<std::recursive_mutex> lock(m_mutex);

  // Textures of windows closed on another thread (see CloseWindow).
  for (SDL_Texture* tex : m_texturesToDestroy) SDL_DestroyTexture(tex);
  m_texturesToDestroy.clear();

  if (m_isRemote) return;

  if (!s_font) {
      static bool warned = false;
      if (!warned) {
          LOG_ERROR << "[Desktop] Render called but s_font is NULL! No text will be drawn." << std::endl;
          warned = true;
      }
  }
  // Black background when any window is fullscreen; dark desktop otherwise.
  bool anyFullscreen = false;
  for (const auto& win : windows) {
    if (!win.visible || win.parentHandle != 0) continue;
    // Exclusive fullscreen, or a window covering the whole screen: Windows' shell hides
    // the taskbar for those too, which is how borderless-window games run (Gothic with
    // SystemPack's BorderlessWindow=1 never takes exclusive mode).
    const bool coversScreen = m_screenWidth > 0 && m_screenHeight > 0 && win.rect.x <= 0 && win.rect.y <= 0 &&
                              win.rect.x + win.rect.w >= m_screenWidth && win.rect.y + win.rect.h >= m_screenHeight;
    if (win.fullscreen || coversScreen) {
      anyFullscreen = true;
      break;
    }
  }
  SDL_SetRenderDrawColor(renderer,
    anyFullscreen ? 0 : 28,
    anyFullscreen ? 0 : 38,
    anyFullscreen ? 0 : 48, 255);
  SDL_RenderClear(renderer);

  // Render desktop icons (only when no fullscreen window active)
  if (!anyFullscreen && s_font) {
    for (const auto& icon : m_desktopIcons) {
      // Icon body: dark teal square
      SDL_Rect iconRect = {icon.x, icon.y, icon.w, icon.h};
      SDL_SetRenderDrawColor(renderer, 0, 104, 136, 255);
      SDL_RenderFillRect(renderer, &iconRect);
      // Border
      SDL_SetRenderDrawColor(renderer, 180, 210, 220, 255);
      SDL_RenderRect(renderer, &iconRect);
      
      // Label below the icon — use Blended for anti-aliased text
      SDL_Color white = {255, 255, 255, 255};
      SDL_Surface* textSurf = TTF_RenderText_Blended(s_font, icon.label.c_str(), 0, white);
      if (textSurf) {
        SDL_Texture* textTex = SDL_CreateTextureFromSurface(renderer, textSurf);
        if (textTex) {
          int tw = textSurf->w, th = textSurf->h;
          SDL_Rect labelRect = {
            icon.x + (icon.w - tw) / 2,
            icon.y + icon.h + 4,
            tw, th
          };
          SDL_RenderTexture(renderer, textTex, nullptr, &labelRect);
          SDL_DestroyTexture(textTex);
        }
        SDL_DestroySurface(textSurf);
      }
    }
  }

  // Helper: skip windows that shouldn't render on desktop
  auto shouldRenderWindow = [](const VirtualWindow& w) -> bool {
      if (!w.visible) return false;
      if (w.rect.w <= 0 || w.rect.h <= 0) return false;       // 0x0 message-only windows
      return true;
  };

  // Render top-level windows in Z order (back() is on top; owned windows are
  // kept above their owners by SetWindowZOrder), then the WS_EX_TOPMOST band.
  for (int band = 0; band < 2; ++band) {
    for (auto &win : windows) {
      if (win.parentHandle != 0 || ((win.extStyle & WS_EX_TOPMOST) != 0) != (band == 1)) continue;
      if (shouldRenderWindow(win)) {
        int rx = (win.displayOverride.w > 0) ? win.displayOverride.x : win.rect.x;
        int ry = (win.displayOverride.w > 0) ? win.displayOverride.y : win.rect.y;
        const float gdiScale = EffectiveGdiScale(win);
        if (gdiScale > 1.0f) {
          SDL_Rect dst = RenderedTopLevelRect(win);
          float prevScaleX = 1.0f, prevScaleY = 1.0f;
          SDL_Rect prevViewport = {};
          SDL_GetRenderScale(renderer, &prevScaleX, &prevScaleY);
          SDL_GetRenderViewport(renderer, &prevViewport);
          SDL_SetRenderViewport(renderer, &dst);
          SDL_SetRenderScale(renderer, prevScaleX * gdiScale, prevScaleY * gdiScale);
          RenderWindow(renderer, win, 0, 0);
          SDL_SetRenderClipRect(renderer, nullptr);
          SDL_SetRenderScale(renderer, prevScaleX, prevScaleY);
          SDL_SetRenderViewport(renderer, &prevViewport);

          win.lastRenderAbsX = dst.x;
          win.lastRenderAbsY = dst.y;
          for (SDL_Rect& r : win.menuItemRects) {
            r.x = dst.x + (int)lroundf(r.x * gdiScale);
            r.y = dst.y + (int)lroundf(r.y * gdiScale);
            r.w = (int)lroundf(r.w * gdiScale);
            r.h = (int)lroundf(r.h * gdiScale);
          }
          continue;
        }
        RenderWindow(renderer, win, rx, ry);
      }
    }
  }
  
  // Render popup menu if active
  if (hasActivePopup && s_font) {
    float popupScale = 1.0f;
    if (VirtualWindow* owner = activePopupOwnerWindow ? GetWindow(activePopupOwnerWindow) : nullptr) {
      popupScale = EffectiveGdiScale(*owner);
    }
    TTF_Font* popupFont = GetScaledUiFont(popupScale);

    auto renderPopup = [&](uint32_t handle, int& popupX, int& popupY,
                           std::vector<SDL_Rect>& popupItemRects, int hoveredPopupItem,
                           const SDL_Rect* parentItem) {
    const Menu* popup = GetMenuData(handle);
    if (popup) {
      auto itemBitmapHandle = [](const MenuItem& item) -> uint32_t {
        if (item.flags & 0x0008 /* MF_CHECKED */) {
          if (item.checkedBitmap) return item.checkedBitmap;
        } else if (item.uncheckedBitmap) {
          return item.uncheckedBitmap;
        }
        return (item.bitmap > 11) ? item.bitmap : 0;
      };

      // Calculate popup dimensions in 1x units
      std::vector<std::string> labels, shortcuts;
      int labelWidth = 0, shortcutWidth = 0;
      int iconGutter = 0;
      int ownerDrawMaxW = 0;
      int totalHeight = 4;
      auto itemHeightFor = [](const MenuItem& item) -> int {
        if ((item.flags & 0x0100 /* MF_OWNERDRAW */) && !(item.flags & 0x0800) && item.ownerDrawH > 0) {
          return item.ownerDrawH;
        }
        return 22;
      };
      for (const auto& item : popup->items) {
        labels.push_back(PopupMenuUtf8(item.Label(), true));
        shortcuts.push_back(PopupMenuUtf8(item.Accelerator(), false));
        totalHeight += itemHeightFor(item);
        if (item.flags & 0x0800) continue;
        if ((item.flags & 0x0100) && item.ownerDrawW > 0) {
          ownerDrawMaxW = std::max(ownerDrawMaxW, item.ownerDrawW);
          continue;
        }
        if (itemBitmapHandle(item) != 0) iconGutter = 18;
        int width = 0, height = 0;
        if (!labels.back().empty() && TTF_GetStringSize(s_font, labels.back().c_str(), 0, &width, &height))
          labelWidth = std::max(labelWidth, width);
        if (!shortcuts.back().empty() && TTF_GetStringSize(s_font, shortcuts.back().c_str(), 0, &width, &height))
          shortcutWidth = std::max(shortcutWidth, width);
      }
      const int maxWidth = std::max({150, ownerDrawMaxW + 4,
                                     16 + iconGutter + labelWidth + (shortcutWidth ? 24 + shortcutWidth : 0)});
      const int scaledW = (int)lroundf(maxWidth * popupScale);
      const int scaledH = (int)lroundf(totalHeight * popupScale);
      
      // Keep the expanded popup and its hit regions on the virtual desktop.
      if (parentItem && popupX + scaledW > m_screenWidth)
        popupX = parentItem->x - scaledW;
      popupX = (scaledW >= m_screenWidth) ? 0 : std::max(0, std::min(popupX, m_screenWidth - scaledW));
      popupY = (scaledH >= m_screenHeight) ? 0 : std::max(0, std::min(popupY, m_screenHeight - scaledH));

      float oldScaleX = 1.0f, oldScaleY = 1.0f;
      SDL_Rect oldViewport;
      SDL_GetRenderScale(renderer, &oldScaleX, &oldScaleY);
      SDL_GetRenderViewport(renderer, &oldViewport);
      SDL_Rect vp = {popupX, popupY, scaledW, scaledH};
      SDL_SetRenderViewport(renderer, &vp);
      SDL_SetRenderScale(renderer, oldScaleX * popupScale, oldScaleY * popupScale);

      // Draw popup background (light gray)
      SDL_SetRenderDrawColor(renderer, 212, 212, 212, 255);
      SDL_Rect popupRect = {0, 0, maxWidth, totalHeight};
      SDL_RenderFillRect(renderer, &popupRect);
      
      // Draw border
      SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
      SDL_RenderRect(renderer, &popupRect);
      
      // Clear popup item rects
      popupItemRects.clear();
      
      // Render each menu item
      int yPos = 2;
      for (size_t i = 0; i < popup->items.size(); i++) {
        const MenuItem& item = popup->items[i];
        const int itemHeight = itemHeightFor(item);
        
        // Check if separator
        if (item.flags & 0x0800) { // MF_SEPARATOR
          SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
          SDL_RenderLine(renderer, 4, yPos + itemHeight/2, maxWidth - 4, yPos + itemHeight/2);
        } else {
          const bool disabled = (item.flags & 0x0003) != 0; // MF_GRAYED | MF_DISABLED
          const bool hovered = ((int)i == hoveredPopupItem) && !disabled;
          // Highlight hovered item
          if (hovered) {
            SDL_SetRenderDrawColor(renderer, 0, 120, 215, 255); // Windows 10 blue
            SDL_Rect highlightRect = {2, yPos, maxWidth - 4, itemHeight};
            SDL_RenderFillRect(renderer, &highlightRect);
          }

          if ((item.flags & 0x0100 /* MF_OWNERDRAW */) &&
              item.ownerDrawW > 0 && item.ownerDrawH > 0 && !item.ownerDrawPixels.empty()) {
            const auto& px = (hovered && !item.ownerDrawSelectedPixels.empty())
                ? item.ownerDrawSelectedPixels : item.ownerDrawPixels;
            if (SDL_Texture* odTex = SDL_CreateTexture(
                    renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC,
                    item.ownerDrawW, item.ownerDrawH)) {
              SDL_SetTextureBlendMode(odTex, SDL_BLENDMODE_BLEND);
              SDL_UpdateTexture(odTex, nullptr, px.data(), item.ownerDrawW * 4);
              SDL_Rect dstRect = {2, yPos, item.ownerDrawW, item.ownerDrawH};
              SDL_RenderTexture(renderer, odTex, nullptr, &dstRect);
              SDL_DestroyTexture(odTex);
            }
          } else {
          
          if (const uint32_t bmpHandle = itemBitmapHandle(item)) {
            if (const Gdi32::GdiBitmap* bmp = Gdi32::GetGdiBitmap(bmpHandle);
                bmp && !bmp->pixels.empty() && bmp->width > 0 && bmp->height > 0) {
              auto texIt = m_bitmapTextures.find(bmpHandle);
              if (texIt == m_bitmapTextures.end() ||
                  texIt->second.width != bmp->width || texIt->second.height != bmp->height) {
                if (texIt != m_bitmapTextures.end() && texIt->second.texture) {
                  SDL_DestroyTexture(texIt->second.texture);
                }
                SDL_Texture* bmpTex = SDL_CreateTexture(
                    renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, bmp->width, bmp->height);
                if (bmpTex) {
                  SDL_SetTextureBlendMode(bmpTex, SDL_BLENDMODE_BLEND);
                  m_bitmapTextures[bmpHandle] = {bmpTex, bmp->width, bmp->height};
                  texIt = m_bitmapTextures.find(bmpHandle);
                }
              }
              if (texIt != m_bitmapTextures.end() && texIt->second.texture) {
                SDL_UpdateTexture(texIt->second.texture, nullptr, bmp->pixels.data(), bmp->width * 4);
                const int dstW = std::min(bmp->width, 16);
                const int dstH = std::min(bmp->height, 16);
                SDL_Rect dstRect = {6, yPos + (itemHeight - dstH) / 2, dstW, dstH};
                SDL_RenderTexture(renderer, texIt->second.texture, nullptr, &dstRect);
              }
            }
          }

          const std::string& text = labels[i];

          if (!text.empty()) {
            // Gray when disabled, white on blue when hovered, black otherwise
            SDL_Color textColor = disabled ? SDL_Color{128, 128, 128, 255} :
                                  hovered  ? SDL_Color{255, 255, 255, 255} :
                                             SDL_Color{0, 0, 0, 255};
            SDL_Surface* surf = TTF_RenderText_Blended(popupFont, text.c_str(), 0, textColor);
            if (surf) {
              SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
              if (tex) {
                SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                const float drawW = (float)surf->w / popupScale;
                const float drawH = (float)surf->h / popupScale;
                SDL_FRect textRect = {8.0f + (float)iconGutter, (float)yPos + 2.0f, drawW, drawH};
                SDL_RenderTexture(renderer, tex, nullptr, &textRect);
                SDL_DestroyTexture(tex);
                
                // Render shortcut if present
                if (!shortcuts[i].empty()) {
                  const std::string& shortcut = shortcuts[i];
                  SDL_Surface* shortSurf = TTF_RenderText_Blended(popupFont, shortcut.c_str(), 0, textColor);
                  if (shortSurf) {
                    SDL_Texture* shortTex = SDL_CreateTextureFromSurface(renderer, shortSurf);
                    if (shortTex) {
                      SDL_SetTextureBlendMode(shortTex, SDL_BLENDMODE_BLEND);
                      const float shortW = (float)shortSurf->w / popupScale;
                      const float shortH = (float)shortSurf->h / popupScale;
                      SDL_FRect shortRect = {(float)maxWidth - shortW - 8.0f, (float)yPos + 2.0f, shortW, shortH};
                      SDL_RenderTexture(renderer, shortTex, nullptr, &shortRect);
                      SDL_DestroyTexture(shortTex);
                    }
                    SDL_DestroySurface(shortSurf);
                  }
                }
              }
              SDL_DestroySurface(surf);
            }
          }
          }
        }
        
        if (item.subMenuHandle != 0) {
          SDL_SetRenderDrawColor(renderer, (int)i == hoveredPopupItem ? 255 : 0,
                                 (int)i == hoveredPopupItem ? 255 : 0,
                                 (int)i == hoveredPopupItem ? 255 : 0, 255);
          int arrowX = maxWidth - 10;
          int arrowY = yPos + itemHeight / 2;
          for (int d = 0; d < 4; ++d)
            SDL_RenderLine(renderer, arrowX + d, arrowY - 3 + d, arrowX + d, arrowY + 3 - d);
        }

        // Store clickable region in host screen coordinates
        SDL_Rect itemRect = {
          popupX,
          popupY + (int)lroundf(yPos * popupScale),
          scaledW,
          (int)lroundf(itemHeight * popupScale)
        };
        popupItemRects.push_back(itemRect);
        
        yPos += itemHeight;
      }

      SDL_SetRenderScale(renderer, oldScaleX, oldScaleY);
      SDL_SetRenderViewport(renderer, &oldViewport);
    }
    };
    for (size_t i = 0; i < popupParents.size(); ++i) {
      auto& level = popupParents[i];
      const SDL_Rect* parentItem = i > 0 && popupParents[i - 1].hoveredItem >= 0 &&
          static_cast<size_t>(popupParents[i - 1].hoveredItem) < popupParents[i - 1].itemRects.size()
          ? &popupParents[i - 1].itemRects[popupParents[i - 1].hoveredItem] : nullptr;
      renderPopup(level.handle, level.x, level.y, level.itemRects, level.hoveredItem, parentItem);
    }
    const SDL_Rect* parentItem = !popupParents.empty() && popupParents.back().hoveredItem >= 0 &&
        static_cast<size_t>(popupParents.back().hoveredItem) < popupParents.back().itemRects.size()
        ? &popupParents.back().itemRects[popupParents.back().hoveredItem] : nullptr;
    renderPopup(activePopupMenuHandle, popupX, popupY, popupItemRects, hoveredPopupItem, parentItem);
  }

  // Render popups (ComboBox dropdowns, etc.)
  RenderPopups(renderer);

  // Always render cursor last
  RenderCursor(renderer);
}
} // namespace User32
