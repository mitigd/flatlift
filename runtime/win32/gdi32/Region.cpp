// Description: Region creation, clipping, visibility, and region operations
#include "gdi32.hpp"
#include "internal.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <cmath>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>
#include <unordered_map>

namespace Gdi32 {

// ============================================================

// Keep regions separate from palettes/fonts and representable by Win16 handles.
static uint32_t s_nextRgn = 0x9000;

// Region complexity constants (match Windows GDI)
#define NULLREGION     1
#define SIMPLEREGION   2
#define COMPLEXREGION  3
#define RDH_RECTANGLES 1
#define REGION_ERROR   0

// Local type definitions (no windows.h beyond what Win32Host.h includes)
#pragma pack(push, 4)
struct GuestRect {
    int32_t left, top, right, bottom;
};
struct GuestRGNDATAHEADER {
    uint32_t dwSize;
    uint32_t iType;
    uint32_t nCount;
    uint32_t nRgnSize;
    GuestRect rcBound;
};
#pragma pack(pop)

struct GuestRegion {
    int complexity;    // NULLREGION, SIMPLEREGION, COMPLEXREGION
    int32_t left, top, right, bottom;
    std::vector<GuestRect> rects;
};

static std::unordered_map<uint32_t, GuestRegion> s_regionMap;

bool IsGdiRegion(uint32_t handle) {
    return s_regionMap.count(handle) != 0;
}

bool DeleteGdiRegion(uint32_t handle) {
    return s_regionMap.erase(handle) != 0;
}

int GetGdiRegionBox(void* hrgn, int32_t& left, int32_t& top, int32_t& right, int32_t& bottom) {
    if (!hrgn) return REGION_ERROR;
    auto it = s_regionMap.find((uint32_t)(uintptr_t)hrgn);
    if (it == s_regionMap.end()) return REGION_ERROR;
    const GuestRegion& r = it->second;
    if (r.complexity == NULLREGION) {
        left = top = right = bottom = 0;
        return NULLREGION;
    }
    left = r.left;
    top = r.top;
    right = r.right;
    bottom = r.bottom;
    return r.complexity;
}

static void* AllocateRegion() {
    for (uint32_t i = 0; i < 0x1000; ++i) {
        const uint32_t handle = s_nextRgn++;
        if (s_nextRgn == 0xa000) s_nextRgn = 0x9000;
        if (s_regionMap.emplace(handle, GuestRegion{NULLREGION, 0, 0, 0, 0}).second)
            return (void*)(uintptr_t)handle;
    }
    return nullptr;
}

static GuestRegion* GetRegion(void* hrgn) {
    if (!hrgn) return nullptr;
    uint32_t h = (uint32_t)(uintptr_t)hrgn;
    auto it = s_regionMap.find(h);
    return (it != s_regionMap.end()) ? &it->second : nullptr;
}

static GuestRegion* GetOrCreateRegion(void* hrgn) {
    if (!hrgn) return nullptr;
    uint32_t h = (uint32_t)(uintptr_t)hrgn;
    auto& r = s_regionMap[h];
    if (r.complexity == 0) r.complexity = NULLREGION;
    return &r;
}

static bool GetDefaultClipRect(const GdiContext& ctx, GuestRect& rect) {
    if (ctx.parentVisRegion.active) {
        const auto& v = ctx.parentVisRegion;
        rect = {v.left, v.top, v.right, v.bottom};
        return true;
    }
    if (ctx.selectedBitmap != 0) {
        const GdiBitmap* bmp = GetGdiBitmap(ctx.selectedBitmap);
        if (bmp) {
            rect.left = 0;
            rect.top = 0;
            rect.right = bmp->width;
            rect.bottom = bmp->height;
            return true;
        }
    }

    if (ctx.ddrawSurfaceAddr != 0) {
        auto surface = DDraw::DDrawSurfaceInternal::GetSurface(ctx.ddrawSurfaceAddr);
        if (surface) {
            rect.left = 0;
            rect.top = 0;
            rect.right = (int32_t)surface->width;
            rect.bottom = (int32_t)surface->height;
            return true;
        }
    }

    if (ctx.isMemDC) {
        rect.left = 0;
        rect.top = 0;
        rect.right = 1;
        rect.bottom = 1;
        return true;
    }

    if (ctx.targetWindow != 0) {
        int clientW = 0;
        int clientH = 0;
        if (User32::SurfaceSize(ctx.targetWindow, clientW, clientH, ctx.isWindowDC)) {
            rect.left = 0;
            rect.top = 0;
            rect.right = clientW;
            rect.bottom = clientH;
            if (rect.right < rect.left) rect.right = rect.left;
            if (rect.bottom < rect.top) rect.bottom = rect.top;
            return true;
        }
    }

    rect.left = 0;
    rect.top = 0;
    rect.right = User32::display_mode().width;
    rect.bottom = User32::display_mode().height;
    return true;
}

static int RectComplexity(const GuestRect& rect) {
    return (rect.left >= rect.right || rect.top >= rect.bottom) ? NULLREGION : SIMPLEREGION;
}

static GuestRect IntersectRectsSimple(const GuestRect& a, const GuestRect& b) {
    GuestRect out;
    out.left = std::max(a.left, b.left);
    out.top = std::max(a.top, b.top);
    out.right = std::min(a.right, b.right);
    out.bottom = std::min(a.bottom, b.bottom);
    if (out.left > out.right) out.left = out.right;
    if (out.top > out.bottom) out.top = out.bottom;
    return out;
}

// Win16 SelectVisRgn narrows everything drawn to the DC; without one the
// visible area is the surface itself.
static GuestRect ApplyVisRegion(const GdiContext& ctx, const GuestRect& rect) {
    if (!ctx.visRegion.active) return rect;
    const auto& v = ctx.visRegion;
    return IntersectRectsSimple(rect, {v.left, v.top, v.right, v.bottom});
}

static GuestRect GetVisibleRect(const GdiContext& ctx) {
    GuestRect surface;
    GetDefaultClipRect(ctx, surface);
    return ApplyVisRegion(ctx, surface);
}

static bool GetEffectiveClipRect(const GdiContext& ctx, GuestRect& rect) {
    if (ctx.hasAppClipRegion) {
        rect.left = ctx.clipLeft;
        rect.top = ctx.clipTop;
        rect.right = ctx.clipRight;
        rect.bottom = ctx.clipBottom;
    } else {
        GetDefaultClipRect(ctx, rect);
    }
    rect = ApplyVisRegion(ctx, rect);
    if (ctx.parentVisRegion.active) {
        const auto& v = ctx.parentVisRegion;
        rect = IntersectRectsSimple(rect, {v.left, v.top, v.right, v.bottom});
    }
    return true;
}

static void MirrorRectForLayout(const GdiContext& ctx, GuestRect& r) {
    if (ctx.layout & 1) {
        int w = 0, h = 0;
        GetDCBoundsTargetSize(ctx, w, h);
        int32_t nl = w - r.right;
        int32_t nr = w - r.left;
        r.left = nl;
        r.right = nr;
    }
}

static void StoreClipRect(GdiContext& ctx, const GuestRect& rect) {
    ctx.hasAppClipRegion = true;
    ctx.clipLeft = rect.left;
    ctx.clipTop = rect.top;
    ctx.clipRight = rect.right;
    ctx.clipBottom = rect.bottom;
    ctx.clipRects.clear();
}

static void StoreClipRegionRects(GdiContext& ctx, const GuestRegion* rgn) {
    ctx.clipRects.clear();
    if (!rgn || rgn->rects.empty()) return;
    for (const auto& rc : rgn->rects) {
        GuestRect mr = rc;
        MirrorRectForLayout(ctx, mr);
        ctx.clipRects.push_back({mr.left, mr.top, mr.right, mr.bottom});
    }
}

// ============================================================

void* CreateRectRgn(int x1, int y1, int x2, int y2) {
    LOG_INFO << "[GDI32] CreateRectRgn(" << x1 << ", " << y1 << ", " << x2 << ", " << y2 << ")" << std::endl;

    void* h = AllocateRegion();
    if (!h) return nullptr;
    GuestRegion* rgn = GetOrCreateRegion(h);
    // Normalize: ensure left < right, top < bottom
    rgn->left   = (x1 < x2) ? x1 : x2;
    rgn->right  = (x1 < x2) ? x2 : x1;
    rgn->top    = (y1 < y2) ? y1 : y2;
    rgn->bottom = (y1 < y2) ? y2 : y1;
    // NULL region if width or height is 0
    if (rgn->left == rgn->right || rgn->top == rgn->bottom) {
        rgn->complexity = NULLREGION;
    } else {
        rgn->complexity = SIMPLEREGION;
    }
    return h;
}

void* CreateEllipticRgn(int left, int top, int right, int bottom) {
    // The region backend currently represents regions by their bounds. This is
    // sufficient for clipping callers and, unlike leaving the import missing,
    // lets MFC continue its UI initialization.
    LOG_INFO << "[GDI32] CreateEllipticRgn(" << left << ", " << top << ", "
             << right << ", " << bottom << ") [bounding-box approximation]" << std::endl;
    return CreateRectRgn(left, top, right, bottom);
}

static int FinalizeRegion(GuestRegion* dest, std::vector<GuestRect> rects);

struct PolyPoint { int32_t x, y; };

// Scan-converts closed polygons into y-banded rectangles. Each scanline y is
// sampled at its integer coordinate; an edge covers y when ymin <= y < ymax,
// and a span [xl, xr) starts at the first pixel at or right of its left
// crossing and stops before the first pixel at or right of its right crossing,
// so shared edges between adjacent polygons are owned by exactly one of them.
// ALTERNATE (1) keeps spans with odd crossing parity, WINDING (2) keeps spans
// with a nonzero winding number. Scanlines with identical spans merge into one
// band so callers get few rectangles.
static std::vector<GuestRect> RasterizePolygons(const std::vector<std::vector<PolyPoint>>& polys, int fillMode) {
    struct Edge { int32_t ymin, ymax; double x0, slope; int dir; };
    std::vector<Edge> edges;
    int32_t minY = INT32_MAX, maxY = INT32_MIN;
    for (const auto& poly : polys) {
        const size_t n = poly.size();
        if (n < 3) continue;
        for (size_t i = 0; i < n; ++i) {
            const PolyPoint& a = poly[i];
            const PolyPoint& b = poly[(i + 1) % n];
            if (a.y == b.y) continue;
            Edge e;
            const PolyPoint& top = (a.y < b.y) ? a : b;
            const PolyPoint& bot = (a.y < b.y) ? b : a;
            e.ymin = top.y;
            e.ymax = bot.y;
            e.slope = (double)(bot.x - top.x) / (double)(bot.y - top.y);
            e.x0 = (double)top.x;
            e.dir = (a.y < b.y) ? 1 : -1;
            edges.push_back(e);
            minY = std::min(minY, e.ymin);
            maxY = std::max(maxY, e.ymax);
        }
    }
    std::vector<GuestRect> out;
    if (edges.empty()) return out;

    std::vector<std::pair<int32_t, int32_t>> prevSpans, spans;
    int32_t bandTop = minY;
    std::vector<std::pair<double, int>> hits;
    auto flushBand = [&](int32_t bandBottom) {
        for (const auto& s : prevSpans) out.push_back({s.first, bandTop, s.second, bandBottom});
    };
    for (int32_t y = minY; y < maxY; ++y) {
        hits.clear();
        for (const Edge& e : edges) {
            if (y < e.ymin || y >= e.ymax) continue;
            hits.push_back({e.x0 + (double)(y - e.ymin) * e.slope, e.dir});
        }
        std::sort(hits.begin(), hits.end(),
                  [](const auto& l, const auto& r) { return l.first < r.first; });
        spans.clear();
        int wind = 0;
        for (size_t i = 0; i + 1 < hits.size(); ++i) {
            wind += (fillMode == 1) ? 1 : hits[i].second;
            const bool inside = (fillMode == 1) ? (wind & 1) != 0 : wind != 0;
            if (!inside) continue;
            const int32_t xl = (int32_t)std::ceil(hits[i].first);
            const int32_t xr = (int32_t)std::ceil(hits[i + 1].first);
            if (xl >= xr) continue;
            if (!spans.empty() && spans.back().second >= xl)
                spans.back().second = std::max(spans.back().second, xr);
            else
                spans.push_back({xl, xr});
        }
        if (spans != prevSpans) {
            flushBand(y);
            prevSpans = spans;
            bandTop = y;
        }
    }
    flushBand(maxY);
    return out;
}

static bool ReadPolyPoints(uint32_t base, int count, std::vector<PolyPoint>& pts) {
    if (count < 0 || static_cast<uint64_t>(base) + static_cast<uint64_t>(count) * 8 > guest::memsize())
        return false;
    pts.resize((size_t)count);
    for (int i = 0; i < count; ++i) {
        pts[(size_t)i].x = (int32_t)guest::rd32(base + (uint32_t)i * 8);
        pts[(size_t)i].y = (int32_t)guest::rd32(base + (uint32_t)i * 8 + 4);
    }
    return true;
}

static void* CreateRegionFromPolygons(const std::vector<std::vector<PolyPoint>>& polys, int fillMode) {
    void* h = AllocateRegion();
    if (!h) return nullptr;
    FinalizeRegion(GetOrCreateRegion(h), RasterizePolygons(polys, fillMode));
    return h;
}

void* CreatePolygonRgn(const void* lppt, int cPoints, int fnPolyFillMode) {
    LOG_INFO << "[GDI32] CreatePolygonRgn(n=" << cPoints << ", mode=" << fnPolyFillMode << ")" << std::endl;
    if (!lppt || cPoints < 2) return nullptr;
    if (fnPolyFillMode != 1 && fnPolyFillMode != 2) return nullptr;
    std::vector<std::vector<PolyPoint>> polys(1);
    if (!ReadPolyPoints((uint32_t)(uintptr_t)lppt, cPoints, polys[0])) return nullptr;
    return CreateRegionFromPolygons(polys, fnPolyFillMode);
}

void* CreateRoundRectRgn(int left, int top, int right, int bottom, int widthEllipse, int heightEllipse) {
    // Same bounding-box approximation as CreateEllipticRgn. Callers like
    // Star Trek: Hidden Evil's launcher only pass the result to SetWindowRgn;
    // leaving it missing unbalances the stdcall stack (6 args) and crashes.
    LOG_INFO << "[GDI32] CreateRoundRectRgn(" << left << ", " << top << ", "
             << right << ", " << bottom << ", " << widthEllipse << ", " << heightEllipse
             << ") [bounding-box approximation]" << std::endl;
    return CreateRectRgn(left, top, right, bottom);
}

int SetRectRgn(void* hrgn, int x1, int y1, int x2, int y2) {
    LOG_INFO << "[GDI32] SetRectRgn(hrgn=0x" << std::hex << (uint32_t)(uintptr_t)hrgn << std::dec
             << ", " << x1 << ", " << y1 << ", " << x2 << ", " << y2 << ")" << std::endl;

    GuestRegion* rgn = GetOrCreateRegion(hrgn);
    rgn->rects.clear();
    // NULL region if either dimension is zero
    if (x1 == x2 || y1 == y2) {
        rgn->complexity = NULLREGION;
        rgn->left = rgn->top = rgn->right = rgn->bottom = 0;
        return 1;
    }
    // Normalize
    rgn->left   = (x1 < x2) ? x1 : x2;
    rgn->right  = (x1 < x2) ? x2 : x1;
    rgn->top    = (y1 < y2) ? y1 : y2;
    rgn->bottom = (y1 < y2) ? y2 : y1;
    rgn->complexity = SIMPLEREGION;
    return 1;
}

void* CreateRectRgnIndirect(const void* lprc) {
    if (!lprc) {
        return nullptr;
    }
    int32_t r[4];
    for (int i = 0; i < 4; i++)
        r[i] = (int32_t)guest::rd32((uintptr_t)lprc + i * 4);
    LOG_INFO << "[GDI32] CreateRectRgnIndirect(lprc=" << r[0] << "," << r[1] << "," << r[2] << "," << r[3] << ")" << std::endl;
    return CreateRectRgn(r[0], r[1], r[2], r[3]);
}

static std::vector<GuestRect> GetRegionRects(const GuestRegion* r) {
    if (!r || r->complexity == NULLREGION) return {};
    if (!r->rects.empty()) return r->rects;
    if (r->left >= r->right || r->top >= r->bottom) return {};
    return {{r->left, r->top, r->right, r->bottom}};
}

bool GetGdiRegionRects(void* hrgn, std::vector<int32_t>& ltrb) {
    ltrb.clear();
    const GuestRegion* r = GetRegion(hrgn);
    if (!r) return false;
    for (const GuestRect& rc : GetRegionRects(r)) ltrb.insert(ltrb.end(), {rc.left, rc.top, rc.right, rc.bottom});
    return true;
}

static void SubtractRect(const GuestRect& a, const GuestRect& b, std::vector<GuestRect>& out) {
    if (b.right <= a.left || b.left >= a.right || b.bottom <= a.top || b.top >= a.bottom) {
        out.push_back(a);
        return;
    }
    if (b.top > a.top) {
        out.push_back({a.left, a.top, a.right, b.top});
    }
    if (b.bottom < a.bottom) {
        out.push_back({a.left, b.bottom, a.right, a.bottom});
    }
    int32_t myTop = std::max(a.top, b.top);
    int32_t myBot = std::min(a.bottom, b.bottom);
    if (myTop < myBot) {
        if (b.left > a.left) {
            out.push_back({a.left, myTop, b.left, myBot});
        }
        if (b.right < a.right) {
            out.push_back({b.right, myTop, a.right, myBot});
        }
    }
}

static int FinalizeRegion(GuestRegion* dest, std::vector<GuestRect> rects) {
    rects.erase(std::remove_if(rects.begin(), rects.end(), [](const GuestRect& r) {
        return r.left >= r.right || r.top >= r.bottom;
    }), rects.end());

    if (rects.empty()) {
        dest->rects.clear();
        dest->left = dest->top = dest->right = dest->bottom = 0;
        dest->complexity = NULLREGION;
        return NULLREGION;
    }
    if (rects.size() == 1) {
        dest->left = rects[0].left;
        dest->top = rects[0].top;
        dest->right = rects[0].right;
        dest->bottom = rects[0].bottom;
        dest->rects.clear();
        dest->complexity = SIMPLEREGION;
        return SIMPLEREGION;
    }
    int32_t minL = rects[0].left, minT = rects[0].top;
    int32_t maxR = rects[0].right, maxB = rects[0].bottom;
    for (size_t i = 1; i < rects.size(); ++i) {
        minL = std::min(minL, rects[i].left);
        minT = std::min(minT, rects[i].top);
        maxR = std::max(maxR, rects[i].right);
        maxB = std::max(maxB, rects[i].bottom);
    }
    dest->left = minL;
    dest->top = minT;
    dest->right = maxR;
    dest->bottom = maxB;
    dest->rects = std::move(rects);
    dest->complexity = COMPLEXREGION;
    return COMPLEXREGION;
}

static std::vector<GuestRect> SubtractRegionRects(std::vector<GuestRect> cur, const std::vector<GuestRect>& sub) {
    for (const auto& b : sub) {
        if (cur.empty()) break;
        std::vector<GuestRect> next;
        next.reserve(cur.size() * 2);
        for (const auto& a : cur) {
            SubtractRect(a, b, next);
        }
        cur = std::move(next);
    }
    return cur;
}

int CombineRgn(void* hrgnDest, void* hrgnSrc1, void* hrgnSrc2, int fnCombineMode) {
    LOG_INFO << "[GDI32] CombineRgn(hrgnDest=0x" << std::hex << (uint32_t)(uintptr_t)hrgnDest
             << ", hrgnSrc1=0x" << (uint32_t)(uintptr_t)hrgnSrc1
             << ", hrgnSrc2=0x" << (uint32_t)(uintptr_t)hrgnSrc2 << std::dec
             << ", mode=" << fnCombineMode << ")" << std::endl;

    GuestRegion* dest = GetOrCreateRegion(hrgnDest);
    GuestRegion* r1   = GetRegion(hrgnSrc1);
    GuestRegion* r2   = GetRegion(hrgnSrc2);

    if (fnCombineMode == 5 /* RGN_COPY */) {
        if (!r1) {
            dest->rects.clear();
            dest->left = dest->top = dest->right = dest->bottom = 0;
            dest->complexity = NULLREGION;
            return NULLREGION;
        }
        *dest = *r1;
        return dest->complexity;
    }

    if (!r1 || !r2) {
        LOG_INFO << "[GDI32] CombineRgn: bad region, returning NULLREGION" << std::endl;
        dest->rects.clear();
        dest->left = dest->top = dest->right = dest->bottom = 0;
        dest->complexity = NULLREGION;
        return NULLREGION;
    }

    switch (fnCombineMode) {
    case 1: { // RGN_AND
        auto rects1 = GetRegionRects(r1);
        auto rects2 = GetRegionRects(r2);
        std::vector<GuestRect> out;
        for (const auto& a : rects1) {
            for (const auto& b : rects2) {
                int32_t l = std::max(a.left, b.left);
                int32_t t = std::max(a.top, b.top);
                int32_t r = std::min(a.right, b.right);
                int32_t bot = std::min(a.bottom, b.bottom);
                if (l < r && t < bot) {
                    out.push_back({l, t, r, bot});
                }
            }
        }
        return FinalizeRegion(dest, std::move(out));
    }

    case 2: { // RGN_OR
        auto merged = GetRegionRects(r1);
        auto rects2 = GetRegionRects(r2);
        merged.insert(merged.end(), rects2.begin(), rects2.end());
        return FinalizeRegion(dest, std::move(merged));
    }

    case 3: { // RGN_XOR: (r1 \ r2) U (r2 \ r1)
        if (hrgnSrc1 == hrgnSrc2) {
            return FinalizeRegion(dest, {});
        }
        auto rects1 = GetRegionRects(r1);
        auto rects2 = GetRegionRects(r2);
        auto out = SubtractRegionRects(rects1, rects2);
        auto part2 = SubtractRegionRects(rects2, rects1);
        out.insert(out.end(), part2.begin(), part2.end());
        return FinalizeRegion(dest, std::move(out));
    }

    case 4: { // RGN_DIFF
        auto cur = GetRegionRects(r1);
        auto sub = GetRegionRects(r2);
        return FinalizeRegion(dest, SubtractRegionRects(std::move(cur), sub));
    }

    default:
        dest->rects.clear();
        dest->complexity = NULLREGION;
        return REGION_ERROR;
    }
}

void* SelectClipRgn(void* hdc, void* hrgn) {
    LOG_INFO << "[GDI32] SelectClipRgn(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hrgn=0x" << (uint32_t)(uintptr_t)hrgn << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return (void*)(uintptr_t)REGION_ERROR;

    if (!hrgn) {
        dcIt->second.hasAppClipRegion = false;
        dcIt->second.clipRects.clear();
        GuestRect vis = GetVisibleRect(dcIt->second);
        return (void*)(uintptr_t)RectComplexity(vis);
    }

    GuestRegion* rgn = GetRegion(hrgn);
    if (!rgn) return (void*)(uintptr_t)REGION_ERROR;

    GuestRect rect = {rgn->left, rgn->top, rgn->right, rgn->bottom};
    StoreClipRect(dcIt->second, rect);
    StoreClipRegionRects(dcIt->second, rgn);
    return (void*)(uintptr_t)rgn->complexity;
}

int ExtSelectClipRgn(void* hdc, void* hrgn, int fnMode) {
    LOG_INFO << "[GDI32] ExtSelectClipRgn(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hrgn=0x" << (uint32_t)(uintptr_t)hrgn << std::dec << ", mode=" << fnMode << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return REGION_ERROR;

    GuestRect current;
    GetEffectiveClipRect(dcIt->second, current);

    if (!hrgn) {
        if (fnMode == 5 /* RGN_COPY */) {
            dcIt->second.hasAppClipRegion = false;
            dcIt->second.clipRects.clear();
            GuestRect vis = GetVisibleRect(dcIt->second);
            return RectComplexity(vis);
        }
        return REGION_ERROR;
    }

    GuestRegion* rgn = GetRegion(hrgn);
    if (!rgn) return REGION_ERROR;
    GuestRect incoming = {rgn->left, rgn->top, rgn->right, rgn->bottom};
    MirrorRectForLayout(dcIt->second, incoming);
    GuestRect out = current;
    int ret = SIMPLEREGION;

    switch (fnMode) {
    case 1: // RGN_AND
        out = IntersectRectsSimple(current, incoming);
        ret = RectComplexity(out);
        break;
    case 2: // RGN_OR
        out.left = std::min(current.left, incoming.left);
        out.top = std::min(current.top, incoming.top);
        out.right = std::max(current.right, incoming.right);
        out.bottom = std::max(current.bottom, incoming.bottom);
        ret = SIMPLEREGION;
        break;
    case 3: // RGN_XOR
        out.left = std::min(current.left, incoming.left);
        out.top = std::min(current.top, incoming.top);
        out.right = std::max(current.right, incoming.right);
        out.bottom = std::max(current.bottom, incoming.bottom);
        ret = COMPLEXREGION;
        break;
    case 4: { // RGN_DIFF: preserve holes, not just the resulting bounding box.
        std::vector<GuestRect> rects;
        if (dcIt->second.hasAppClipRegion && !dcIt->second.clipRects.empty()) {
            for (const auto& rc : dcIt->second.clipRects)
                rects.push_back({rc.left, rc.top, rc.right, rc.bottom});
        } else if (RectComplexity(current) != NULLREGION) rects.push_back(current);
        auto cuts = GetRegionRects(rgn);
        for (auto& rc : cuts) MirrorRectForLayout(dcIt->second, rc);
        GuestRegion diff{};
        ret = FinalizeRegion(&diff, SubtractRegionRects(std::move(rects), cuts));
        StoreClipRect(dcIt->second, {diff.left, diff.top, diff.right, diff.bottom});
        for (const auto& rc : diff.rects)
            dcIt->second.clipRects.push_back({rc.left, rc.top, rc.right, rc.bottom});
        return ret;
    }
    case 5: // RGN_COPY
        out = incoming;
        ret = rgn->complexity;
        break;
    default:
        return REGION_ERROR;
    }
    StoreClipRect(dcIt->second, out);
    if (fnMode == 5) StoreClipRegionRects(dcIt->second, rgn);
    return ret;
}

int GetClipBoxRect(void* hdc, int32_t& left, int32_t& top, int32_t& right, int32_t& bottom) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return REGION_ERROR;

    GuestRect rect;
    GetEffectiveClipRect(dcIt->second, rect);
    int complexity = RectComplexity(rect);
    if (complexity == NULLREGION) {
        left = top = right = bottom = 0;
        return NULLREGION;
    }
    left = rect.left;
    top = rect.top;
    right = rect.right;
    bottom = rect.bottom;
    TransformDPtoLP(dcIt->second, left, top);
    TransformDPtoLP(dcIt->second, right, bottom);
    if (dcIt->second.layout & 1) {
        left += 1;
        right += 1;
    }
    if (left > right) std::swap(left, right);
    if (top > bottom) std::swap(top, bottom);
    return complexity;
}

int GetClipBox(void* hdc, void* lprect) {
    LOG_INFO << "[GDI32] GetClipBox(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec << ")" << std::endl;
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    int complexity = GetClipBoxRect(hdc, left, top, right, bottom);
    if (complexity == REGION_ERROR) return REGION_ERROR;
    if (lprect) {
        guest::wr32((uintptr_t)lprect, left);
        guest::wr32((uintptr_t)lprect + 4, top);
        guest::wr32((uintptr_t)lprect + 8, right);
        guest::wr32((uintptr_t)lprect + 12, bottom);
    }
    return complexity;
}

int GetClipRgn(void* hdc, void* hrgn) {
    LOG_INFO << "[GDI32] GetClipRgn(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hrgn=0x" << (uint32_t)(uintptr_t)hrgn << std::dec << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return -1;
    if (!dcIt->second.hasAppClipRegion) return 0;

    GuestRegion* rgn = hrgn ? GetRegion(hrgn) : nullptr;
    if (!rgn) return -1;
    GuestRect rc = {dcIt->second.clipLeft, dcIt->second.clipTop, dcIt->second.clipRight, dcIt->second.clipBottom};
    MirrorRectForLayout(dcIt->second, rc);
    rgn->left = rc.left;
    rgn->top = rc.top;
    rgn->right = rc.right;
    rgn->bottom = rc.bottom;
    rgn->complexity = RectComplexity(rc);
    return 1;
}

// --- Win16 visible region ---
// Win16 DCs carry a visible region separate from the app clip region; USER
// and some apps replace or stack it around painting. Regions here are
// rectangles, so the vis region is kept as its bounding box.

int Win16SelectVisRgn(void* hdc, void* hrgn) {
    auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    GuestRegion* rgn = GetRegion(hrgn);
    if (dcIt == s_deviceContexts.end() || !rgn) return REGION_ERROR;
    auto& vis = dcIt->second.visRegion;
    vis.active = true;
    vis.left = rgn->left;
    vis.top = rgn->top;
    vis.right = rgn->right;
    vis.bottom = rgn->bottom;
    return RectComplexity({vis.left, vis.top, vis.right, vis.bottom});
}

void* Win16SaveVisRgn(void* hdc) {
    auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (dcIt == s_deviceContexts.end()) return nullptr;
    GdiContext& ctx = dcIt->second;
    ctx.savedVisRegions.push_back(ctx.visRegion);
    GuestRect r = GetVisibleRect(ctx);
    return CreateRectRgn(r.left, r.top, r.right, r.bottom);
}

int Win16RestoreVisRgn(void* hdc) {
    auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (dcIt == s_deviceContexts.end() || dcIt->second.savedVisRegions.empty()) return REGION_ERROR;
    GdiContext& ctx = dcIt->second;
    ctx.visRegion = ctx.savedVisRegions.back();
    ctx.savedVisRegions.pop_back();
    return RectComplexity(GetVisibleRect(ctx));
}

void* Win16InquireVisRgn(void* hdc) {
    auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (dcIt == s_deviceContexts.end()) return nullptr;
    GdiContext& ctx = dcIt->second;
    GuestRect r = GetVisibleRect(ctx);
    // The DC owns this region; callers read it but never delete it.
    if (!ctx.visRgnHandle || !GetRegion((void*)(uintptr_t)ctx.visRgnHandle)) {
        ctx.visRgnHandle = (uint32_t)(uintptr_t)CreateRectRgn(r.left, r.top, r.right, r.bottom);
    } else {
        SetRectRgn((void*)(uintptr_t)ctx.visRgnHandle, r.left, r.top, r.right, r.bottom);
    }
    return (void*)(uintptr_t)ctx.visRgnHandle;
}

int ExcludeClipRect(void* hdc, int left, int top, int right, int bottom) {
    LOG_INFO << "[GDI32] ExcludeClipRect(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc << std::dec
             << ", l=" << left << ", t=" << top << ", r=" << right << ", b=" << bottom << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return REGION_ERROR;

    GuestRect clip;
    GetEffectiveClipRect(dcIt->second, clip);
    GuestRect cut = {left, top, right, bottom};

    if (cut.left <= clip.left && cut.right >= clip.right &&
        cut.top <= clip.top && cut.bottom >= clip.bottom) {
        StoreClipRect(dcIt->second, {0, 0, 0, 0});
        return NULLREGION;
    }

    GuestRect out = clip;
    if (cut.left <= clip.left && cut.right >= clip.right) {
        if (cut.top <= clip.top && cut.bottom < clip.bottom) out.top = cut.bottom;
        else if (cut.top > clip.top && cut.bottom >= clip.bottom) out.bottom = cut.top;
    } else if (cut.top <= clip.top && cut.bottom >= clip.bottom) {
        if (cut.left <= clip.left && cut.right < clip.right) out.left = cut.right;
        else if (cut.left > clip.left && cut.right >= clip.right) out.right = cut.left;
    }

    StoreClipRect(dcIt->second, out);
    return RectComplexity(out);
}

int IntersectClipRect(void* hdc, int left, int top, int right, int bottom) {
    LOG_INFO << "[GDI32] IntersectClipRect hdc=0x" << std::hex << (uintptr_t)hdc << std::dec
             << " l=" << left << " t=" << top << " r=" << right << " b=" << bottom << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return REGION_ERROR;

    int32_t dLeft = left, dTop = top, dRight = right, dBottom = bottom;
    TransformLPtoDP(dcIt->second, dLeft, dTop);
    TransformLPtoDP(dcIt->second, dRight, dBottom);
    if (dLeft > dRight) std::swap(dLeft, dRight);
    if (dTop > dBottom) std::swap(dTop, dBottom);
    if (dcIt->second.layout & 1) {
        // In LAYOUT_RTL, TransformLPtoDP maps pixel x -> (w-1)-x, whereas half-open
        // rect [l, r) maps to [w-r, w-l), which is +1 on both device X bounds.
        dLeft += 1;
        dRight += 1;
    }

    GuestRect clip;
    GetEffectiveClipRect(dcIt->second, clip);
    GuestRect out = IntersectRectsSimple(clip, {dLeft, dTop, dRight, dBottom});
    StoreClipRect(dcIt->second, out);
    return RectComplexity(out);
}

int OffsetClipRgn(void* hdc, int x, int y) {
    LOG_INFO << "[GDI32] OffsetClipRgn(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << std::dec << ", x=" << x << ", y=" << y << ")" << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return REGION_ERROR;

    if (dcIt->second.layout & 1) x = -x;
    GuestRect clip;
    GetEffectiveClipRect(dcIt->second, clip);
    clip.left += x;
    clip.right += x;
    clip.top += y;
    clip.bottom += y;
    StoreClipRect(dcIt->second, clip);
    return RectComplexity(clip);
}

int OffsetRgn(void* hrgn, int x, int y) {
    GuestRegion* rgn = GetRegion(hrgn);
    if (!rgn) return REGION_ERROR;
    if (rgn->complexity == NULLREGION) return NULLREGION;
    rgn->left   += x;
    rgn->right  += x;
    rgn->top    += y;
    rgn->bottom += y;
    for (auto& rc : rgn->rects) {
        rc.left += x;
        rc.right += x;
        rc.top += y;
        rc.bottom += y;
    }
    return rgn->complexity;
}

int PtVisible(void* hdc, int x, int y) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return 0;
    GuestRect clip;
    GetEffectiveClipRect(dcIt->second, clip);
    return (x >= clip.left && x < clip.right && y >= clip.top && y < clip.bottom) ? 1 : 0;
}

int RectVisible(void* hdc, const void* lprect) {
    if (!lprect) return 0;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return 0;

    GuestRect clip;
    GetEffectiveClipRect(dcIt->second, clip);
    GuestRect rect;
    rect.left = (int32_t)guest::rd32((uintptr_t)lprect + 0);
    rect.top = (int32_t)guest::rd32((uintptr_t)lprect + 4);
    rect.right = (int32_t)guest::rd32((uintptr_t)lprect + 8);
    rect.bottom = (int32_t)guest::rd32((uintptr_t)lprect + 12);
    if (rect.left > rect.right) std::swap(rect.left, rect.right);
    if (rect.top > rect.bottom) std::swap(rect.top, rect.bottom);
    GuestRect overlap = IntersectRectsSimple(clip, rect);
    return RectComplexity(overlap) != NULLREGION;
}

// === Region Query Functions (fixed — were all returning 0) ===

int PtInRegion(void* hrgn, int x, int y) {
    GuestRegion* rgn = GetRegion(hrgn);
    if (!rgn || rgn->complexity == NULLREGION) return 0; // FALSE
    if (rgn->complexity == COMPLEXREGION && !rgn->rects.empty()) {
        for (const auto& rc : rgn->rects) {
            if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) return 1;
        }
        return 0;
    }
    // SIMPLEREGION: INRECT check — left <= x < right, top <= y < bottom
    return (x >= rgn->left && x < rgn->right && y >= rgn->top && y < rgn->bottom);
}

int RectInRegion(void* hrgn, const void* lprect) {
    GuestRegion* rgn = GetRegion(hrgn);
    if (!rgn || rgn->complexity == NULLREGION) return 0;

    // Read guest RECT (left, top, right, bottom)
    int32_t rc[4];
    for (int i = 0; i < 4; i++)
        rc[i] = (int32_t)guest::rd32((uintptr_t)lprect + i * 4);

    // Normalize (Windows handles swapped coordinates)
    int32_t r_left   = std::min(rc[0], rc[2]);
    int32_t r_right  = std::max(rc[0], rc[2]);
    int32_t r_top    = std::min(rc[1], rc[3]);
    int32_t r_bottom = std::max(rc[1], rc[3]);

    auto rects = GetRegionRects(rgn);
    for (const auto& r : rects) {
        if (r.left < r_right && r.right > r_left &&
            r.top < r_bottom && r.bottom > r_top) {
            return 1;
        }
    }
    return 0;
}

int GetRgnBox(void* hrgn, void* lprc) {
    if (!lprc) return REGION_ERROR;

    GuestRegion* rgn = GetRegion(hrgn);
    if (!rgn) {
        // Invalid handle: set empty rect, return ERROR
        for (int i = 0; i < 4; i++) guest::wr32((uintptr_t)lprc + i * 4, 0);
        return REGION_ERROR;
    }
    if (rgn->complexity == NULLREGION) {
        guest::wr32((uintptr_t)lprc, 0);
        guest::wr32((uintptr_t)lprc + 4, 0);
        guest::wr32((uintptr_t)lprc + 8, 0);
        guest::wr32((uintptr_t)lprc + 12, 0);
        return NULLREGION;
    }
    // Write bounding rect
    guest::wr32((uintptr_t)lprc,      (uint32_t)(int32_t)rgn->left);
    guest::wr32((uintptr_t)lprc + 4,  (uint32_t)(int32_t)rgn->top);
    guest::wr32((uintptr_t)lprc + 8,  (uint32_t)(int32_t)rgn->right);
    guest::wr32((uintptr_t)lprc + 12, (uint32_t)(int32_t)rgn->bottom);
    return rgn->complexity;
}

int EqualRgn(void* hSrcRgn, void* hDstRgn) {
    if (!hSrcRgn || !hDstRgn) return 0; // FALSE per ReactOS
    if (hSrcRgn == hDstRgn) return 1;    // Same handle → equal

    GuestRegion* r1 = GetRegion(hSrcRgn);
    GuestRegion* r2 = GetRegion(hDstRgn);
    if (!r1 || !r2) return 0;

    // Two NULLREGIONs are equal
    if (r1->complexity == NULLREGION && r2->complexity == NULLREGION) return 1;
    if (r1->complexity == NULLREGION || r2->complexity == NULLREGION) return 0;

    // For simple/complex: compare bounds + complexity
    return (r1->left == r2->left && r1->top == r2->top &&
            r1->right == r2->right && r1->bottom == r2->bottom &&
            r1->complexity == r2->complexity);
}

uint32_t GetRegionData(void* hrgn, uint32_t nCount, void* lpRgnData) {
    GuestRegion* rgn = GetRegion(hrgn);
    if (!rgn) return 0;

    auto rects = GetRegionRects(rgn);
    uint32_t neededSize = sizeof(GuestRGNDATAHEADER) + (uint32_t)(rects.size() * sizeof(GuestRect));

    if (nCount == 0 || !lpRgnData) {
        // Caller requested size
        return neededSize;
    }
    if (nCount < neededSize) return 0;

    // Fill RGNDATAHEADER in guest memory
    uint8_t* data = guest::ptr((uintptr_t)lpRgnData);
    if (!data) return 0;

    GuestRGNDATAHEADER hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.dwSize = sizeof(GuestRGNDATAHEADER);
    hdr.iType = RDH_RECTANGLES;
    hdr.nCount = (uint32_t)rects.size();
    hdr.nRgnSize = (uint32_t)(rects.size() * sizeof(GuestRect));
    hdr.rcBound.left   = rgn->left;
    hdr.rcBound.top    = rgn->top;
    hdr.rcBound.right  = rgn->right;
    hdr.rcBound.bottom = rgn->bottom;
    memcpy(data, &hdr, sizeof(hdr));

    if (!rects.empty()) {
        memcpy(data + sizeof(GuestRGNDATAHEADER), rects.data(), rects.size() * sizeof(GuestRect));
    }
    return neededSize;
}

void* ExtCreateRegion(const void* lpXform, uint32_t nCount, const void* lpRgnData) {
    if (!lpRgnData || nCount < sizeof(GuestRGNDATAHEADER)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return nullptr;
    }

    GuestRGNDATAHEADER hdr;
    uint8_t* src = guest::ptr((uintptr_t)lpRgnData);
    if (!src) {
        guest::set_last_error(87);
        return nullptr;
    }
    memcpy(&hdr, src, sizeof(hdr));
    if (hdr.dwSize != sizeof(GuestRGNDATAHEADER) || hdr.iType != RDH_RECTANGLES) {
        return nullptr;
    }
    if (nCount < sizeof(GuestRGNDATAHEADER) + hdr.nCount * sizeof(GuestRect)) {
        return nullptr;
    }
    if (hdr.nCount == 0) {
        return CreateRectRgn(0, 0, 0, 0);
    }

    float xf[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    if (lpXform) {
        uintptr_t xaddr = (uintptr_t)lpXform;
        for (int i = 0; i < 6; ++i) {
            uint32_t bits = guest::rd32(xaddr + i * 4);
            memcpy(&xf[i], &bits, 4);
        }
    }

    bool hasRect = false;
    int32_t uL = 0, uT = 0, uR = 0, uB = 0;
    for (uint32_t i = 0; i < hdr.nCount; ++i) {
        GuestRect rc;
        memcpy(&rc, src + sizeof(GuestRGNDATAHEADER) + i * sizeof(GuestRect), sizeof(GuestRect));
        if (lpXform) {
            int32_t l = (int32_t)std::llround(rc.left * xf[0] + rc.top * xf[2] + xf[4]);
            int32_t t = (int32_t)std::llround(rc.left * xf[1] + rc.top * xf[3] + xf[5]);
            int32_t r = (int32_t)std::llround(rc.right * xf[0] + rc.bottom * xf[2] + xf[4]);
            int32_t b = (int32_t)std::llround(rc.right * xf[1] + rc.bottom * xf[3] + xf[5]);
            rc.left = std::min(l, r); rc.right = std::max(l, r);
            rc.top = std::min(t, b); rc.bottom = std::max(t, b);
        }
        if (rc.left < rc.right && rc.top < rc.bottom) {
            if (!hasRect) {
                uL = rc.left; uT = rc.top; uR = rc.right; uB = rc.bottom;
                hasRect = true;
            } else {
                uL = std::min(uL, rc.left); uT = std::min(uT, rc.top);
                uR = std::max(uR, rc.right); uB = std::max(uB, rc.bottom);
            }
        }
    }
    return hasRect ? CreateRectRgn(uL, uT, uR, uB) : CreateRectRgn(0, 0, 0, 0);
}

void* CreatePolyPolygonRgn(const void* lppt, const int* lpPolyCounts, int nCount, int fnPolyFillMode) {
    if (!lppt || !lpPolyCounts || nCount <= 0) return nullptr;
    if (fnPolyFillMode != 1 && fnPolyFillMode != 2) return nullptr;

    std::vector<std::vector<PolyPoint>> polys((size_t)nCount);
    uint32_t ptPtr = (uint32_t)(uintptr_t)lppt;
    const uint32_t cntPtr = (uint32_t)(uintptr_t)lpPolyCounts;
    for (int p = 0; p < nCount; ++p) {
        const int count = (int)guest::rd32(cntPtr + (uint32_t)p * 4);
        if (!ReadPolyPoints(ptPtr, count, polys[(size_t)p])) return nullptr;
        ptPtr += (uint32_t)count * 8;
    }
    return CreateRegionFromPolygons(polys, fnPolyFillMode);
}

int GetRandomRgn(void* hdc, void* hrgn, int i) {
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto dcIt = s_deviceContexts.find(dcHandle);
    if (dcIt == s_deviceContexts.end()) return -1;
    const auto& ctx = dcIt->second;

    GuestRect rc{};
    bool hasRgn = false;
    if (i == 1) { // CLIPRGN
        if (ctx.hasAppClipRegion) {
            rc = {ctx.clipLeft, ctx.clipTop, ctx.clipRight, ctx.clipBottom};
            hasRgn = true;
        }
    } else if (i == 2) { // METARGN
        if (ctx.hasMetaRegion) {
            rc = {ctx.metaLeft, ctx.metaTop, ctx.metaRight, ctx.metaBottom};
            hasRgn = true;
        }
    } else if (i == 3) { // APIRGN (CLIPRGN & METARGN)
        if (ctx.hasAppClipRegion && ctx.hasMetaRegion) {
            rc = IntersectRectsSimple(
                {ctx.clipLeft, ctx.clipTop, ctx.clipRight, ctx.clipBottom},
                {ctx.metaLeft, ctx.metaTop, ctx.metaRight, ctx.metaBottom});
            hasRgn = true;
        } else if (ctx.hasAppClipRegion) {
            rc = {ctx.clipLeft, ctx.clipTop, ctx.clipRight, ctx.clipBottom};
            hasRgn = true;
        } else if (ctx.hasMetaRegion) {
            rc = {ctx.metaLeft, ctx.metaTop, ctx.metaRight, ctx.metaBottom};
            hasRgn = true;
        }
    } else {
        return -1;
    }

    if (!hasRgn) return 0;
    GuestRegion* rgn = hrgn ? GetRegion(hrgn) : nullptr;
    if (!rgn) return -1;
    rgn->left = rc.left;
    rgn->top = rc.top;
    rgn->right = rc.right;
    rgn->bottom = rc.bottom;
    rgn->complexity = RectComplexity(rc);
    return 1;
}

int InvertRgn(void* hdc, void* hrgn) {
    LOG_INFO << "[GDI32] InvertRgn(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hrgn=0x" << (uint32_t)(uintptr_t)hrgn << std::dec << ")" << std::endl;
    return 1;
}

int FillRgn(void* hdc, void* hrgn, void* hbr) {
    LOG_INFO << "[GDI32] FillRgn(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hrgn=0x" << (uint32_t)(uintptr_t)hrgn << std::dec << ")" << std::endl;
    auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    auto rgnIt = s_regionMap.find((uint32_t)(uintptr_t)hrgn);
    if (dcIt == s_deviceContexts.end() || rgnIt == s_regionMap.end()) return 0;
    const GuestRegion& rgn = rgnIt->second;
    if (rgn.complexity == NULLREGION) return 1;

    uint32_t savedBrush = dcIt->second.selectedBrush;
    dcIt->second.selectedBrush = (uint32_t)(uintptr_t)hbr;
    // Region edges transform directly, without PatBlt's RTL border correction.
    if (!rgn.rects.empty()) {
        for (const auto& rc : rgn.rects) {
            if (rc.right > rc.left && rc.bottom > rc.top)
                PatBltInternal(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, 0x00F00021, false);
        }
    } else if (rgn.right > rgn.left && rgn.bottom > rgn.top) {
        PatBltInternal(hdc, rgn.left, rgn.top, rgn.right - rgn.left, rgn.bottom - rgn.top, 0x00F00021, false);
    }
    auto dcIt2 = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (dcIt2 != s_deviceContexts.end()) dcIt2->second.selectedBrush = savedBrush;
    return 1;
}

int FrameRgn(void* hdc, void* hrgn, void* hbr, int w, int h) {
    LOG_INFO << "[GDI32] FrameRgn(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hrgn=0x" << (uint32_t)(uintptr_t)hrgn << std::dec
             << ", w=" << w << ", h=" << h << ")" << std::endl;
    return 1;
}

int PaintRgn(void* hdc, void* hrgn) {
    LOG_INFO << "[GDI32] PaintRgn(hdc=0x" << std::hex << (uint32_t)(uintptr_t)hdc
             << ", hrgn=0x" << (uint32_t)(uintptr_t)hrgn << std::dec << ")" << std::endl;
    auto dcIt = s_deviceContexts.find((uint32_t)(uintptr_t)hdc);
    if (dcIt == s_deviceContexts.end()) return 0;
    return FillRgn(hdc, hrgn, (void*)(uintptr_t)dcIt->second.selectedBrush);
}

} // namespace Gdi32
