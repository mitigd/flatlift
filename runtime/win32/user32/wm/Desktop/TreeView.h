// SysTreeView32: layout, hit testing and drawing, shared by the host renderer
// (Desktop/Render/Window/ChildControls.cpp) and the message handler
// (win32/user32/WindowProc.cpp), so what is drawn is what is clicked.
#pragma once
#include "../Desktop.h"
#include "user32_internal.hpp"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include "../Common/SdlRender.h"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace User32 {
namespace TreeViewUI {

constexpr uint32_t TVS_HASBUTTONS = 0x0001, TVS_HASLINES = 0x0002, TVS_LINESATROOT = 0x0004;
constexpr uint32_t TVIS_SELECTED = 0x0002, TVIS_EXPANDED = 0x0020, TVIS_EXPANDEDONCE = 0x0040;
constexpr uint32_t TVHT_NOWHERE = 0x01, TVHT_ONITEMICON = 0x02, TVHT_ONITEMLABEL = 0x04,
                   TVHT_ONITEMINDENT = 0x08, TVHT_ONITEMBUTTON = 0x10, TVHT_ONITEMRIGHT = 0x20,
                   TVHT_ONITEMSTATEICON = 0x40, TVHT_ABOVE = 0x100, TVHT_BELOW = 0x200;
constexpr int kScrollbarW = 16;

struct Row { uint32_t id; int depth; };

inline TreeViewItem* Find(VirtualWindow& w, uint32_t id) {
    auto it = w.treeItems.find(id);
    return it == w.treeItems.end() ? nullptr : &it->second;
}
inline const TreeViewItem* Find(const VirtualWindow& w, uint32_t id) {
    auto it = w.treeItems.find(id);
    return it == w.treeItems.end() ? nullptr : &it->second;
}
inline bool HasChildren(const TreeViewItem& it) { return !it.children.empty() || it.cChildren > 0; }

inline void AppendRows(const VirtualWindow& w, uint32_t id, int depth, std::vector<Row>& rows) {
    const TreeViewItem* it = Find(w, id);
    if (!it) return;
    rows.push_back({id, depth});
    if (it->state & TVIS_EXPANDED)
        for (uint32_t c : it->children) AppendRows(w, c, depth + 1, rows);
}
inline void VisibleRows(const VirtualWindow& w, std::vector<Row>& rows) {
    rows.clear();
    for (uint32_t r : w.treeRoots) AppendRows(w, r, 0, rows);
}

struct Layout {
    int rowH = 18, indent = 19, topY = 1;
    int clientW = 0, clientH = 0;
    int visibleRows = 0;        // whole rows that fit
    bool buttons = false, lines = false, linesAtRoot = false;
    bool scrollbar = false;     // vertical scrollbar shown
    int firstRow = 0;
};

inline Layout MakeLayout(const VirtualWindow& w, size_t rowCount) {
    Layout L;
    L.rowH = std::max(8, w.treeItemHeight);
    L.indent = std::max(5, w.treeIndent);
    L.clientW = w.rect.w;
    L.clientH = w.rect.h;
    L.buttons = (w.style & TVS_HASBUTTONS) != 0;
    L.lines = (w.style & TVS_HASLINES) != 0;
    L.linesAtRoot = (w.style & TVS_LINESATROOT) != 0;
    L.visibleRows = std::max(1, (L.clientH - 2 * L.topY) / L.rowH);
    L.scrollbar = (w.style & 0x2000) == 0 /* !TVS_NOSCROLL */ && (int)rowCount > L.visibleRows;
    int maxFirst = std::max(0, (int)rowCount - L.visibleRows);
    L.firstRow = std::clamp(w.treeScrollRow, 0, maxFirst);
    return L;
}

inline const ImageListInfo* ImageList(uint32_t himl) {
    if (!himl) return nullptr;
    auto it = s_imageLists.find(himl);
    return it == s_imageLists.end() ? nullptr : &it->second;
}

struct RowGeom {
    int itemX = 0;              // where this item's own content begins
    int buttonCx = -1;          // centre of its +/- box, or -1
    int stateX = -1, stateW = 0;
    int imageX = -1, imageW = 0;
    int labelX = 0, labelW = 0; // label background rect
};

inline RowGeom GeometryOf(const VirtualWindow& w, const Layout& L, const TreeViewItem& it, int depth) {
    RowGeom g;
    g.itemX = (depth + (L.linesAtRoot ? 1 : 0)) * L.indent + 2;
    if ((L.buttons) && HasChildren(it) && (depth > 0 || L.linesAtRoot)) g.buttonCx = g.itemX - L.indent / 2 - 1;
    int x = g.itemX;
    const uint32_t stateIdx = (it.state >> 12) & 0xF;
    // State image index n shows image n of the state list; 0 shows none (image 0 is
    // the placeholder: 3DMark's strip is blank, unchecked, checked, then group icons).
    if (const auto* sl = ImageList(w.treeStateImageList); sl && stateIdx > 0 && (int)stateIdx < sl->count) {
        g.stateX = x;
        g.stateW = sl->cx;
        x += sl->cx;
    }
    if (const auto* il = ImageList(w.treeNormalImageList); il && il->count > 0) {
        g.imageX = x;
        g.imageW = il->cx;
        x += il->cx;
    }
    const int textW = it.textW > 0 ? it.textW : (int)it.text.size() * 7;
    g.labelX = x + 1;
    g.labelW = textW + 4;
    return g;
}

// Item under (x, y) in control client coordinates, with TVHT_* flags.
inline uint32_t HitTest(const VirtualWindow& w, int x, int y, uint32_t& flags) {
    std::vector<Row> rows;
    VisibleRows(w, rows);
    const Layout L = MakeLayout(w, rows.size());
    flags = TVHT_NOWHERE;
    if (y < L.topY) { flags = TVHT_ABOVE; return 0; }
    const int idx = (y - L.topY) / L.rowH + L.firstRow;
    if (idx >= (int)rows.size() || (y - L.topY) / L.rowH >= L.visibleRows) {
        flags = (y >= L.clientH - L.topY) ? TVHT_BELOW : TVHT_NOWHERE;
        return 0;
    }
    const Row& row = rows[idx];
    const TreeViewItem* it = Find(w, row.id);
    if (!it) return 0;
    const RowGeom g = GeometryOf(w, L, *it, row.depth);
    if (g.buttonCx >= 0 && std::abs(x - g.buttonCx) <= 5) flags = TVHT_ONITEMBUTTON;
    else if (x < g.itemX) flags = TVHT_ONITEMINDENT;
    else if (g.stateX >= 0 && x < g.stateX + g.stateW) flags = TVHT_ONITEMSTATEICON;
    else if (g.imageX >= 0 && x < g.imageX + g.imageW) flags = TVHT_ONITEMICON;
    else if (x < g.labelX + g.labelW) flags = TVHT_ONITEMLABEL;
    else flags = TVHT_ONITEMRIGHT;
    return row.id;
}

// Row rectangle of a visible item (the whole line, or just its label with textOnly).
inline bool ItemRect(const VirtualWindow& w, uint32_t id, bool textOnly, SDL_Rect& out) {
    std::vector<Row> rows;
    VisibleRows(w, rows);
    const Layout L = MakeLayout(w, rows.size());
    for (size_t i = 0; i < rows.size(); i++) {
        if (rows[i].id != id) continue;
        const int r = (int)i - L.firstRow;
        if (r < 0 || r >= L.visibleRows) return false;
        const TreeViewItem* it = Find(w, id);
        if (!it) return false;
        const int y = L.topY + r * L.rowH;
        if (textOnly) {
            const RowGeom g = GeometryOf(w, L, *it, rows[i].depth);
            out = {g.labelX, y, g.labelW, L.rowH};
        } else {
            out = {0, y, L.clientW - (L.scrollbar ? kScrollbarW : 0), L.rowH};
        }
        return true;
    }
    return false;
}

inline int RowIndexOf(const std::vector<Row>& rows, uint32_t id) {
    for (size_t i = 0; i < rows.size(); i++) if (rows[i].id == id) return (int)i;
    return -1;
}

// Thumb rectangle (control client coordinates) and the track it moves in.
struct ScrollGeom { int trackY, trackH, thumbY, thumbH; };
inline ScrollGeom ScrollbarGeometry(const Layout& L, size_t rowCount) {
    ScrollGeom s;
    s.trackY = kScrollbarW;
    s.trackH = std::max(1, L.clientH - 2 * kScrollbarW);
    const int maxFirst = std::max(1, (int)rowCount - L.visibleRows);
    s.thumbH = std::max(12, s.trackH * L.visibleRows / std::max(1, (int)rowCount));
    s.thumbH = std::min(s.thumbH, s.trackH);
    s.thumbY = s.trackY + (s.trackH - s.thumbH) * L.firstRow / maxFirst;
    return s;
}

// ---- drawing ---------------------------------------------------------------

inline SDL_Color Rgb(uint32_t colorref) {
    return SDL_Color{(Uint8)(colorref & 0xFF), (Uint8)((colorref >> 8) & 0xFF), (Uint8)((colorref >> 16) & 0xFF), 255};
}

inline void DrawImage(SDL_Renderer* r, uint32_t himl, int index, int x, int y) {
    const auto* il = ImageList(himl);
    if (!il || index < 0 || index >= (int)il->images.size()) return;
    const std::vector<uint8_t>& px = il->images[index];
    if (px.size() < (size_t)il->cx * il->cy * 4) return;
    std::vector<uint8_t> rgba(px);
    if (index < (int)il->masks.size() && il->masks[index].size() >= (size_t)il->cx * il->cy)
        for (int i = 0; i < il->cx * il->cy; i++)
            if (il->masks[index][i]) rgba[i * 4 + 3] = 0; // masked-out pixels are transparent
    SDL_Texture* t = SDL_CreateTexture(r, SDL_PIXELFORMAT_BGRA32, SDL_TEXTUREACCESS_STATIC, il->cx, il->cy);
    if (!t) return;
    SDL_UpdateTexture(t, nullptr, rgba.data(), il->cx * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_Rect dst = {x, y, il->cx, il->cy};
    SDL_RenderTexture(r, t, nullptr, &dst);
    SDL_DestroyTexture(t);
}

inline void DrawDottedH(SDL_Renderer* r, int x0, int x1, int y) {
    for (int x = x0; x <= x1; x += 2) SDL_RenderPoint(r, x, y);
}
inline void DrawDottedV(SDL_Renderer* r, int x, int y0, int y1) {
    for (int y = y0; y <= y1; y += 2) SDL_RenderPoint(r, x, y);
}

inline bool HasNextSibling(const VirtualWindow& w, const TreeViewItem& it) {
    const std::vector<uint32_t>* sib = &w.treeRoots;
    if (it.parent) {
        const TreeViewItem* p = Find(w, it.parent);
        if (!p) return false;
        sib = &p->children;
    }
    return !sib->empty() && sib->back() != it.id;
}

inline void Draw(SDL_Renderer* r, TTF_Font* font, VirtualWindow& w, int absX, int absY) {
    std::vector<Row> rows;
    VisibleRows(w, rows);
    const Layout L = MakeLayout(w, rows.size());
    const SDL_Color bg = w.treeBkColor == 0xFFFFFFFFu ? SDL_Color{255, 255, 255, 255} : Rgb(w.treeBkColor);
    const SDL_Color fg = w.treeTextColor == 0xFFFFFFFFu ? SDL_Color{0, 0, 0, 255} : Rgb(w.treeTextColor);

    SDL_SetRenderDrawColor(r, bg.r, bg.g, bg.b, 255);
    SDL_Rect all = {absX, absY, w.rect.w, w.rect.h};
    SDL_RenderFillRect(r, &all);

    const int contentW = L.clientW - (L.scrollbar ? kScrollbarW : 0);
    SDL_Rect clip = {absX + 1, absY + 1, std::max(0, contentW - 2), std::max(0, w.rect.h - 2)};
    SDL_Rect prevClip{};
    const bool hadClip = SDL_RenderClipEnabled(r);
    if (hadClip) SDL_GetRenderClipRect(r, &prevClip);
    SDL_Rect useClip = clip;
    if (hadClip) {
        const int l = std::max(clip.x, prevClip.x), t = std::max(clip.y, prevClip.y);
        const int rr = std::min(clip.x + clip.w, prevClip.x + prevClip.w);
        const int b = std::min(clip.y + clip.h, prevClip.y + prevClip.h);
        useClip = {l, t, std::max(0, rr - l), std::max(0, b - t)};
    }
    SDL_SetRenderClipRect(r, &useClip);

    for (int ri = L.firstRow; ri < (int)rows.size() && ri - L.firstRow < L.visibleRows + 1; ri++) {
        TreeViewItem* it = Find(w, rows[ri].id);
        if (!it) continue;
        const int y = absY + L.topY + (ri - L.firstRow) * L.rowH;
        const int depth = rows[ri].depth;
        if (font && it->textW == 0 && !it->text.empty()) {
            int tw = 0, th = 0;
            TTF_GetStringSize(font, it->text.c_str(), 0, &tw, &th);
            it->textW = tw;
        }
        const RowGeom g = GeometryOf(w, L, *it, depth);

        if (L.lines) {
            SDL_SetRenderDrawColor(r, 128, 128, 128, 255);
            const int cy = y + L.rowH / 2;
            if (depth > 0 || L.linesAtRoot) {
                const int cx = absX + g.itemX - L.indent / 2 - 1;
                DrawDottedH(r, cx, absX + g.itemX - 2, cy);
                DrawDottedV(r, cx, y, HasNextSibling(w, *it) ? y + L.rowH - 1 : cy);
            }
            // continuation lines of ancestors that have later siblings
            uint32_t anc = it->parent;
            for (int d = depth - 1; d >= 0 && anc; d--) {
                const TreeViewItem* a = Find(w, anc);
                if (!a) break;
                if (HasNextSibling(w, *a) && (d > 0 || L.linesAtRoot))
                    DrawDottedV(r, absX + (d + (L.linesAtRoot ? 1 : 0)) * L.indent + 2 - L.indent / 2 - 1 + 0, y, y + L.rowH - 1);
                anc = a->parent;
            }
        }
        if (g.buttonCx >= 0) {
            const int bx = absX + g.buttonCx - 4, by = y + L.rowH / 2 - 4;
            SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
            SDL_Rect box = {bx, by, 9, 9};
            SDL_RenderFillRect(r, &box);
            SDL_SetRenderDrawColor(r, 128, 128, 128, 255);
            SDL_RenderRect(r, &box);
            SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
            SDL_RenderLine(r, bx + 2, by + 4, bx + 6, by + 4);
            if (!(it->state & TVIS_EXPANDED)) SDL_RenderLine(r, bx + 4, by + 2, bx + 4, by + 6);
        }
        const bool selected = (it->id == w.treeSelected);
        if (g.stateX >= 0) DrawImage(r, w.treeStateImageList, (int)((it->state >> 12) & 0xF), absX + g.stateX, y + (L.rowH - 16) / 2);
        if (g.imageX >= 0) {
            const int img = selected && it->selectedImage >= 0 ? it->selectedImage : it->image;
            const auto* il = ImageList(w.treeNormalImageList);
            DrawImage(r, w.treeNormalImageList, img, absX + g.imageX, y + (L.rowH - (il ? il->cy : 16)) / 2);
        }
        if (selected) {
            SDL_SetRenderDrawColor(r, 0, 0, 128, 255);
            SDL_Rect hl = {absX + g.labelX, y, g.labelW, L.rowH};
            SDL_RenderFillRect(r, &hl);
        }
        if (font && !it->text.empty()) {
            const SDL_Color col = selected ? SDL_Color{255, 255, 255, 255} : fg;
            if (SDL_Surface* surf = TTF_RenderText_Blended(font, it->text.c_str(), 0, col)) {
                if (SDL_Texture* t = SDL_CreateTextureFromSurface(r, surf)) {
                    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
                    SDL_Rect dst = {absX + g.labelX + 2, y + (L.rowH - surf->h) / 2, surf->w, surf->h};
                    SDL_RenderTexture(r, t, nullptr, &dst);
                    SDL_DestroyTexture(t);
                }
                SDL_DestroySurface(surf);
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
        const ScrollGeom s = ScrollbarGeometry(L, rows.size());
        raised({sx, sy, kScrollbarW, kScrollbarW});
        raised({sx, sy + sh - kScrollbarW, kScrollbarW, kScrollbarW});
        raised({sx, sy + s.thumbY - 1, kScrollbarW, s.thumbH});
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        const int cx = sx + kScrollbarW / 2;
        for (int i = 0; i < 4; i++) {
            SDL_RenderLine(r, cx - i, sy + 9 - i, cx + i, sy + 9 - i);                       // up arrow
            SDL_RenderLine(r, cx - i, sy + sh - 10 + i, cx + i, sy + sh - 10 + i);           // down arrow
        }
    }

    // sunken client edge
    SDL_SetRenderDrawColor(r, 128, 128, 128, 255);
    SDL_RenderLine(r, absX, absY, absX + w.rect.w - 1, absY);
    SDL_RenderLine(r, absX, absY, absX, absY + w.rect.h - 1);
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    SDL_RenderLine(r, absX + w.rect.w - 1, absY, absX + w.rect.w - 1, absY + w.rect.h - 1);
    SDL_RenderLine(r, absX, absY + w.rect.h - 1, absX + w.rect.w - 1, absY + w.rect.h - 1);
    SDL_SetRenderDrawColor(r, 64, 64, 64, 255);
    SDL_RenderLine(r, absX + 1, absY + 1, absX + w.rect.w - 2, absY + 1);
    SDL_RenderLine(r, absX + 1, absY + 1, absX + 1, absY + w.rect.h - 2);
}

} // namespace TreeViewUI
} // namespace User32
