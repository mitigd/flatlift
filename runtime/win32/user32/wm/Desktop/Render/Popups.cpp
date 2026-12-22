// Description: ComboBox dropdowns, popup menus
#include "user32_internal.hpp"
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
void Desktop::RenderPopups(SDL_Renderer* renderer) {
    int popupMouseX = mouseX, popupMouseY = mouseY;
    std::function<void(VirtualWindow&, int, int)> renderWindowPopups = [&](VirtualWindow& win, int absX, int absY) {
        if (!win.visible) return;

        bool isComboBox = (win.className == "ComboBox" || win.className == "COMBOBOX" || win.className == "atom:32773");
        if (isComboBox && win.comboBoxOpen && !win.listItems.empty() && s_font) {
            // Sync listItemHeight with actual font metrics so click areas match rendering
            int fontH = ControlLineSkip(win);
            int itemH = win.comboListWindow ? std::max(1, win.listItemHeight) : fontH + 4;
            if (!win.comboListWindow) win.listItemHeight = itemH;

            int dropdownW = win.rect.w;
            int maxVisible = 10;
            bool needsScroll = (int)win.listItems.size() > maxVisible;
            int scrollBarW = needsScroll ? 16 : 0;
            int visibleItems = std::min((int)win.listItems.size(), maxVisible);
            int dropdownH = visibleItems * itemH + 4;
            
            int listX = absX;
            int listY = absY + win.ComboHeaderHeight();
            
            // Draw background (white) and border
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_Rect bg = {listX, listY, dropdownW, dropdownH};
            SDL_RenderFillRect(renderer, &bg);
            
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderRect(renderer, &bg);
            
            // Draw items
            SDL_Color black = {0, 0, 0, 255};
            SDL_Color white = {255, 255, 255, 255};
            int itemDrawW = dropdownW - scrollBarW - 2;

            // Highlight the item under the cursor; fall back to the current selection
            // when the cursor is not over any dropdown item.
            int hoveredIdx = -1;
            if (popupMouseX >= listX + 1 && popupMouseX < listX + 1 + itemDrawW) {
                for (int i = 0; i < visibleItems; i++) {
                    int idx = win.listTopIndex + i;
                    if (idx >= (int)win.listItems.size()) break;
                    int itemY = listY + 2 + i * itemH;
                    if (popupMouseY >= itemY && popupMouseY < itemY + itemH) {
                        hoveredIdx = idx;
                        break;
                    }
                }
            }
            const int highlightIdx = (hoveredIdx >= 0) ? hoveredIdx : win.listSelection;
            
            for (int i = 0; i < visibleItems; i++) {
                int idx = win.listTopIndex + i;
                if (idx >= (int)win.listItems.size()) break;
                
                bool isSelected = (idx == highlightIdx);
                int itemY = listY + 2 + i * itemH;
                
                if (isSelected) {
                    SDL_SetRenderDrawColor(renderer, 0, 0, 128, 255);
                    SDL_Rect sel = {listX + 1, itemY, itemDrawW, itemH};
                    SDL_RenderFillRect(renderer, &sel);
                }
                
                // Clip item text to item area
                SDL_Rect itemClip = {listX + 1, itemY, itemDrawW - 2, itemH};
                SDL_SetRenderClipRect(renderer, &itemClip);
                
                SDL_Surface* surf = ControlRenderText(win, win.listItems[idx], isSelected ? white : black);
                if (surf) {
                    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
                    if (tex) {
                        SDL_Rect dst = {listX + 4, itemY + 2, surf->w, surf->h};
                        SDL_RenderTexture(renderer, tex, nullptr, &dst);
                        SDL_DestroyTexture(tex);
                    }
                    SDL_DestroySurface(surf);
                }
                SDL_SetRenderClipRect(renderer, nullptr);
            }
            
            // Draw scroll bar if needed
            if (needsScroll) {
                int sbX = listX + dropdownW - scrollBarW;
                // Scroll bar background
                SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
                SDL_Rect sbBg = {sbX, listY, scrollBarW, dropdownH};
                SDL_RenderFillRect(renderer, &sbBg);
                SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
                SDL_RenderRect(renderer, &sbBg);
                
                // Up arrow button
                SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
                SDL_Rect upBtn = {sbX, listY, scrollBarW, scrollBarW};
                SDL_RenderFillRect(renderer, &upBtn);
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                SDL_RenderRect(renderer, &upBtn);
                // Up arrow glyph
                int ax = sbX + scrollBarW/2, ay = listY + scrollBarW/2;
                SDL_RenderLine(renderer, ax, ay-3, ax-3, ay+2);
                SDL_RenderLine(renderer, ax, ay-3, ax+3, ay+2);
                SDL_RenderLine(renderer, ax-3, ay+2, ax+3, ay+2);
                
                // Down arrow button
                SDL_Rect downBtn = {sbX, listY + dropdownH - scrollBarW, scrollBarW, scrollBarW};
                SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
                SDL_RenderFillRect(renderer, &downBtn);
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                SDL_RenderRect(renderer, &downBtn);
                // Down arrow glyph
                int dx = sbX + scrollBarW/2, dy = listY + dropdownH - scrollBarW/2;
                SDL_RenderLine(renderer, dx, dy+3, dx-3, dy-2);
                SDL_RenderLine(renderer, dx, dy+3, dx+3, dy-2);
                SDL_RenderLine(renderer, dx-3, dy-2, dx+3, dy-2);
                
                // Scroll thumb
                int totalItems = (int)win.listItems.size();
                int trackH = dropdownH - 2 * scrollBarW;
                if (trackH > 0 && totalItems > maxVisible) {
                    int thumbH = std::max(10, trackH * maxVisible / totalItems);
                    int thumbY = listY + scrollBarW + (trackH - thumbH) * win.listTopIndex / (totalItems - maxVisible);
                    SDL_SetRenderDrawColor(renderer, 160, 160, 160, 255);
                    SDL_Rect thumb = {sbX + 2, thumbY, scrollBarW - 4, thumbH};
                    SDL_RenderFillRect(renderer, &thumb);
                }
            }
        }

        // Recursively check children
        for (uint32_t childHandle : win.children) {
            VirtualWindow* child = GetWindow(childHandle);
            if (child) {
                int childAbsX = absX + child->rect.x;
                int childAbsY = absY + child->rect.y;
                const NcLayout ncPop = NonClientLayout(win, true);
                childAbsX += ncPop.client.left;
                childAbsY += ncPop.client.top;
                renderWindowPopups(*child, childAbsX, childAbsY);
            }
        }
    };

    // Render popups for all top-level windows
    for (auto& win : windows) {
        if (win.parentHandle == 0 && win.visible) {
            popupMouseX = mouseX;
            popupMouseY = mouseY;
            float oldScaleX, oldScaleY;
            SDL_Rect oldViewport;
            SDL_GetRenderScale(renderer, &oldScaleX, &oldScaleY);
            SDL_GetRenderViewport(renderer, &oldViewport);
            const bool scaleChildren = (win.hostFullscreenOverride || win.fullscreen) &&
                win.rect.w > 0 && win.rect.h > 0 &&
                win.displayOverride.w > 0 && win.displayOverride.h > 0;
            if (scaleChildren) {
                int guestW = win.rect.w, guestH = win.rect.h;
                if (win.fullscreen) {
                    if (win.fbWidth > 0 && win.fbHeight > 0) {
                        guestW = win.fbWidth;
                        guestH = win.fbHeight;
                    } else if (!win.hostFullscreenOverride && win.gdiAccumW > 0 && win.gdiAccumH > 0) {
                        guestW = win.gdiAccumW;
                        guestH = win.gdiAccumH;
                    } else if (!win.hostFullscreenOverride && win.handle == DDraw::CooperativeWindow() &&
                               DDraw::s_ddrawWidth > 0 && DDraw::s_ddrawHeight > 0) {
                        guestW = (int)DDraw::s_ddrawWidth;
                        guestH = (int)DDraw::s_ddrawHeight;
                    } else {
                        GetGuestClientSize(win, guestW, guestH);
                        if (win.hostFullscreenOverride) {
                            GetFullscreenCanvasSize(win, guestW, guestH);
                            guestW = std::max(guestW, win.gdiAccumW);
                            guestH = std::max(guestH, win.gdiAccumH);
                        }
                    }
                }
                const NcLayout ncPopup = NonClientLayout(win, true);
                const int availX = win.displayOverride.x + ncPopup.client.left;
                const int availY = win.displayOverride.y + ncPopup.client.top;
                const int availW = std::max(1, win.displayOverride.w - ncPopup.client.left - ncPopup.client.right);
                const int availH = std::max(1, win.displayOverride.h - ncPopup.client.top - ncPopup.client.bottom);
                int offX, offY;
                float scaleX, scaleY;
                ComputeFramebufferScale(guestW, guestH, availW, availH,
                                        offX, offY, scaleX, scaleY);
                SDL_Rect viewport = {availX + offX, availY + offY,
                                     availW - 2 * offX, availH - 2 * offY};
                popupMouseX = (int)((mouseX - viewport.x) / (oldScaleX * scaleX));
                popupMouseY = (int)((mouseY - viewport.y) / (oldScaleY * scaleY));
                SDL_SetRenderViewport(renderer, &viewport);
                SDL_SetRenderScale(renderer, oldScaleX * scaleX, oldScaleY * scaleY);
            } else if (EffectiveGdiScale(win) > 1.0f) {
                const float gdiScale = EffectiveGdiScale(win);
                popupMouseX = (int)(mouseX / (oldScaleX * gdiScale));
                popupMouseY = (int)(mouseY / (oldScaleY * gdiScale));
                SDL_SetRenderScale(renderer, oldScaleX * gdiScale, oldScaleY * gdiScale);
            }
            int x = win.displayOverride.w > 0 ? win.displayOverride.x : win.rect.x;
            int y = win.displayOverride.w > 0 ? win.displayOverride.y : win.rect.y;
            if (!scaleChildren && EffectiveGdiScale(win) > 1.0f) {
                const float gdiScale = EffectiveGdiScale(win);
                const SDL_Rect dst = RenderedTopLevelRect(win);
                x = (int)lroundf(dst.x / gdiScale);
                y = (int)lroundf(dst.y / gdiScale);
            }
            renderWindowPopups(win, x, y);
            SDL_SetRenderScale(renderer, oldScaleX, oldScaleY);
            SDL_SetRenderViewport(renderer, &oldViewport);
        }
    }
}
} // namespace User32
