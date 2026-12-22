// SysListView32: layout, hit testing and drawing, shared by the host renderer
// (Desktop/Render/Window/ChildControls.cpp) and the message handler
// (win32/user32/WindowProc.cpp), so what is drawn is what is clicked.
//
// Every view mode is laid out as one item per row: report view adds columns and
// an optional header; icon/small-icon/list views are drawn as single-column rows.
#pragma once
#include "../Desktop.h"
#include "user32_internal.hpp"
#include "TreeView.h" // DrawImage, Rgb, ImageList
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include "../Common/SdlRender.h"
#include <algorithm>
#include <cstdint>
#include <string>

namespace User32 {
namespace ListViewUI {

constexpr uint32_t LVS_TYPEMASK = 0x0003, LVS_ICON = 0x0000, LVS_REPORT = 0x0001;
constexpr uint32_t LVS_SINGLESEL = 0x0004, LVS_NOCOLUMNHEADER = 0x4000;
constexpr uint32_t LVS_EX_FULLROWSELECT = 0x0020;
constexpr uint32_t LVIS_FOCUSED = 0x0001, LVIS_SELECTED = 0x0002;
constexpr int kScrollbarW = 16;

// The image list drawn beside items: the normal list in icon view, the small one
// otherwise, falling back to whichever is set.
inline uint32_t ItemImageList(const VirtualWindow& w) {
    const bool iconView = (w.style & LVS_TYPEMASK) == LVS_ICON;
    uint32_t primary = iconView ? w.lvImageNormal : w.lvImageSmall;
    return primary ? primary : (iconView ? w.lvImageSmall : w.lvImageNormal);
}

struct Layout {
    int headerH = 0;            // report-view column header
    int rowH = 18;
    int clientW = 0, clientH = 0;
    int visibleRows = 0;        // whole rows that fit below the header
    bool scrollbar = false;
    int firstRow = 0;
    int imageW = 0, imageH = 0;
    bool report = false;
};

inline Layout MakeLayout(const VirtualWindow& w) {
    Layout L;
    L.clientW = w.rect.w;
    L.clientH = w.rect.h;
    L.report = (w.style & LVS_TYPEMASK) == LVS_REPORT;
    if (L.report && !(w.style & LVS_NOCOLUMNHEADER) && !w.lvColumns.empty()) L.headerH = 20;
    if (const auto* il = TreeViewUI::ImageList(ItemImageList(w))) { L.imageW = il->cx; L.imageH = il->cy; }
    else { L.imageW = w.lvSyncedImageW; L.imageH = w.lvSyncedImageH; } // parent-side copy of a child's list
    L.rowH = std::max(16, L.imageH) + 2;
    L.visibleRows = std::max(1, (L.clientH - 2 - L.headerH) / L.rowH);
    L.scrollbar = (int)w.lvItems.size() > L.visibleRows && !(w.style & 0x2000 /* LVS_NOSCROLL */);
    const int maxFirst = std::max(0, (int)w.lvItems.size() - L.visibleRows);
    L.firstRow = std::clamp(w.lvScrollRow, 0, maxFirst);
    return L;
}

inline int ContentWidth(const Layout& L) { return L.clientW - (L.scrollbar ? kScrollbarW : 0); }

// Left edge and width of column `c` (report view); column 0 fills the row otherwise.
inline void ColumnSpan(const VirtualWindow& w, const Layout& L, size_t c, int& x, int& width) {
    if (!L.report || w.lvColumns.empty()) { x = 1; width = ContentWidth(L) - 2; return; }
    x = 1;
    for (size_t i = 0; i < c && i < w.lvColumns.size(); i++) x += w.lvColumns[i].width;
    width = c < w.lvColumns.size() ? w.lvColumns[c].width : 0;
}

// Item index under (x, y) in control client coordinates, or -1.
inline int HitTest(const VirtualWindow& w, int x, int y) {
    const Layout L = MakeLayout(w);
    if (x < 0 || x >= ContentWidth(L) || y < 1 + L.headerH) return -1;
    const int r = (y - 1 - L.headerH) / L.rowH;
    if (r >= L.visibleRows + 1) return -1;
    const int idx = L.firstRow + r;
    return idx < (int)w.lvItems.size() ? idx : -1;
}

// Row rectangle of a visible item in client coordinates.
inline bool ItemRect(const VirtualWindow& w, int idx, SDL_Rect& out) {
    const Layout L = MakeLayout(w);
    const int r = idx - L.firstRow;
    if (idx < 0 || idx >= (int)w.lvItems.size() || r < 0 || r > L.visibleRows) return false;
    out = {1, 1 + L.headerH + r * L.rowH, ContentWidth(L) - 2, L.rowH};
    return true;
}

inline void DrawLabel(SDL_Renderer* r, TTF_Font* font, const std::string& s, SDL_Color col, int x, int y, int rowH, int maxW) {
    if (!font || s.empty() || maxW <= 0) return;
    SDL_Surface* surf = TTF_RenderText_Blended(font, s.c_str(), 0, col);
    if (!surf) return;
    if (SDL_Texture* t = SDL_CreateTextureFromSurface(r, surf)) {
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        const int w = std::min(surf->w, maxW);
        SDL_Rect src = {0, 0, w, surf->h};
        SDL_Rect dst = {x, y + (rowH - surf->h) / 2, w, surf->h};
        SDL_RenderTexture(r, t, &src, &dst);
        SDL_DestroyTexture(t);
    }
    SDL_DestroySurface(surf);
}

inline void Draw(SDL_Renderer* r, TTF_Font* font, VirtualWindow& w, int absX, int absY) {
    const Layout L = MakeLayout(w);
    const SDL_Color bg = w.lvBkColor == 0xFFFFFFFFu ? SDL_Color{255, 255, 255, 255} : TreeViewUI::Rgb(w.lvBkColor);
    const SDL_Color fg = w.lvTextColor == 0xFFFFFFFFu ? SDL_Color{0, 0, 0, 255} : TreeViewUI::Rgb(w.lvTextColor);
    const uint32_t himl = ItemImageList(w);
    const int contentW = ContentWidth(L);

    SDL_SetRenderDrawColor(r, bg.r, bg.g, bg.b, 255);
    SDL_Rect all = {absX, absY, w.rect.w, w.rect.h};
    SDL_RenderFillRect(r, &all);

    SDL_Rect prevClip{};
    const bool hadClip = SDL_RenderClipEnabled(r);
    if (hadClip) SDL_GetRenderClipRect(r, &prevClip);
    auto clipTo = [&](SDL_Rect c) {
        if (hadClip) {
            const int l = std::max(c.x, prevClip.x), t = std::max(c.y, prevClip.y);
            const int rr = std::min(c.x + c.w, prevClip.x + prevClip.w), b = std::min(c.y + c.h, prevClip.y + prevClip.h);
            c = {l, t, std::max(0, rr - l), std::max(0, b - t)};
        }
        SDL_SetRenderClipRect(r, &c);
    };
    clipTo({absX + 1, absY + 1, std::max(0, contentW - 2), std::max(0, w.rect.h - 2)});

    if (L.headerH) {
        for (size_t c = 0; c < w.lvColumns.size(); c++) {
            int cx = 0, cw = 0;
            ColumnSpan(w, L, c, cx, cw);
            SDL_Rect h = {absX + cx, absY + 1, cw, L.headerH};
            SDL_SetRenderDrawColor(r, 212, 208, 200, 255);
            SDL_RenderFillRect(r, &h);
            SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
            SDL_RenderLine(r, h.x, h.y, h.x + h.w - 1, h.y);
            SDL_RenderLine(r, h.x, h.y, h.x, h.y + h.h - 1);
            SDL_SetRenderDrawColor(r, 128, 128, 128, 255);
            SDL_RenderLine(r, h.x + h.w - 1, h.y, h.x + h.w - 1, h.y + h.h - 1);
            SDL_RenderLine(r, h.x, h.y + h.h - 1, h.x + h.w - 1, h.y + h.h - 1);
            DrawLabel(r, font, w.lvColumns[c].text, SDL_Color{0, 0, 0, 255}, h.x + 4, h.y, L.headerH, cw - 8);
        }
    }

    const bool fullRow = (w.lvExStyle & LVS_EX_FULLROWSELECT) != 0;
    const size_t columns = (L.report && !w.lvColumns.empty()) ? w.lvColumns.size() : 1;
    for (int i = L.firstRow; i < (int)w.lvItems.size() && i - L.firstRow <= L.visibleRows; i++) {
        const ListViewItem& it = w.lvItems[i];
        const int y = absY + 1 + L.headerH + (i - L.firstRow) * L.rowH;
        const bool selected = (it.state & LVIS_SELECTED) != 0;
        int c0x = 0, c0w = 0;
        ColumnSpan(w, L, 0, c0x, c0w);
        const int textX = absX + c0x + 2 + (L.imageW ? L.imageW + 2 : 0);
        int labelW = 0;
        if (font && !it.text.empty()) { int th = 0; TTF_GetStringSize(font, it.text.c_str(), 0, &labelW, &th); }
        if (selected) {
            SDL_SetRenderDrawColor(r, 0, 0, 128, 255);
            SDL_Rect hl = fullRow ? SDL_Rect{absX + 1, y, contentW - 2, L.rowH}
                                  : SDL_Rect{textX - 2, y, std::min(labelW + 4, absX + c0x + c0w - (textX - 2)), L.rowH};
            SDL_RenderFillRect(r, &hl);
        }
        if (L.imageW) TreeViewUI::DrawImage(r, himl, it.image, absX + c0x + 2, y + (L.rowH - L.imageH) / 2);
        const SDL_Color white{255, 255, 255, 255};
        DrawLabel(r, font, it.text, selected ? white : fg, textX, y, L.rowH, absX + c0x + c0w - textX - 2);
        for (size_t c = 1; c < columns; c++) {
            if (c - 1 >= it.subItems.size()) break;
            int cx = 0, cw = 0;
            ColumnSpan(w, L, c, cx, cw);
            DrawLabel(r, font, it.subItems[c - 1], (selected && fullRow) ? white : fg, absX + cx + 6, y, L.rowH, cw - 8);
        }
        if (it.state & LVIS_FOCUSED) {
            SDL_SetRenderDrawColor(r, 128, 128, 128, 255);
            for (int x = absX + 1; x < absX + contentW - 1; x += 2) {
                if (!fullRow && x < textX - 2) continue;
                SDL_RenderPoint(r, x, y);
                SDL_RenderPoint(r, x, y + L.rowH - 1);
            }
        }
    }
    if (hadClip) SDL_SetRenderClipRect(r, &prevClip); else SDL_SetRenderClipRect(r, nullptr);

    if (L.scrollbar) {
        const int sx = absX + L.clientW - kScrollbarW - 1, sy = absY + 1, sh = L.clientH - 2;
        SDL_SetRenderDrawColor(r, 232, 232, 232, 255);
        SDL_Rect track = {sx, sy, kScrollbarW, sh};
        SDL_RenderFillRect(r, &track);
        auto raised = [&](SDL_Rect b) {
            SDL_SetRenderDrawColor(r, 212, 208, 200, 255);
            SDL_RenderFillRect(r, &b);
            SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
            SDL_RenderLine(r, b.x, b.y, b.x + b.w - 1, b.y);
            SDL_RenderLine(r, b.x, b.y, b.x, b.y + b.h - 1);
            SDL_SetRenderDrawColor(r, 64, 64, 64, 255);
            SDL_RenderLine(r, b.x + b.w - 1, b.y, b.x + b.w - 1, b.y + b.h - 1);
            SDL_RenderLine(r, b.x, b.y + b.h - 1, b.x + b.w - 1, b.y + b.h - 1);
        };
        const int trackH = std::max(1, sh - 2 * kScrollbarW);
        const int n = (int)w.lvItems.size();
        const int maxFirst = std::max(1, n - L.visibleRows);
        const int thumbH = std::min(trackH, std::max(12, trackH * L.visibleRows / std::max(1, n)));
        const int thumbY = sy + kScrollbarW + (trackH - thumbH) * L.firstRow / maxFirst;
        raised({sx, sy, kScrollbarW, kScrollbarW});
        raised({sx, sy + sh - kScrollbarW, kScrollbarW, kScrollbarW});
        raised({sx, thumbY, kScrollbarW, thumbH});
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        const int cx = sx + kScrollbarW / 2;
        for (int i = 0; i < 4; i++) {
            SDL_RenderLine(r, cx - i, sy + 9 - i, cx + i, sy + 9 - i);
            SDL_RenderLine(r, cx - i, sy + sh - 10 + i, cx + i, sy + sh - 10 + i);
        }
    }

    // sunken client edge
    SDL_SetRenderDrawColor(r, 128, 128, 128, 255);
    SDL_RenderLine(r, absX, absY, absX + w.rect.w - 1, absY);
    SDL_RenderLine(r, absX, absY, absX, absY + w.rect.h - 1);
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    SDL_RenderLine(r, absX + w.rect.w - 1, absY, absX + w.rect.w - 1, absY + w.rect.h - 1);
    SDL_RenderLine(r, absX, absY + w.rect.h - 1, absX + w.rect.w - 1, absY + w.rect.h - 1);
}

} // namespace ListViewUI
} // namespace User32
