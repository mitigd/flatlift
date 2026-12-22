#include "gdi32.hpp"
#include "internal.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace Gdi32 {
// === Wide pens ===
// Included by the gdi32 aggregator before Drawing.cpp.
//
// A pen wider than one pixel strokes outlines instead of stepping a line.
// Every shape is built in pixel-centre coordinates (pixel (x, y) is the
// point (x, y)):
//   - each segment is the rectangle reaching w/2 to either side of the line,
//     from its start point up to its end point;
//   - a square cap extends that rectangle by w/2 past an open end;
//   - a round cap or join is the disc of radius w/2 around the point;
//   - a bevel join is the triangle between the corner and the two outer
//     edge ends; a mitre join adds the point where those outer edges meet,
//     unless that is further than the miter limit allows.
// A pixel belongs to a polygon when its point is inside it; a point exactly
// on an edge belongs only to a top or left edge, so neighbouring shapes
// never share a pixel twice and a segment stops just before its end point.
// The covered pixels are merged per row and filled with the pen colour
// through the DC's ROP2.

namespace {

struct WideSpans {
    std::map<int, std::vector<std::pair<int, int>>> rows; // y -> [x0, x1) spans

    void add(int y, int x0, int x1) {
        if (x0 >= x1) return;
        auto& v = rows[y];
        v.emplace_back(x0, x1);
        std::sort(v.begin(), v.end());
        std::vector<std::pair<int, int>> merged;
        for (const auto& s : v) {
            if (!merged.empty() && s.first <= merged.back().second)
                merged.back().second = std::max(merged.back().second, s.second);
            else
                merged.push_back(s);
        }
        v.swap(merged);
    }
    bool extents(int& l, int& t, int& r, int& b) const {
        if (rows.empty()) return false;
        l = INT32_MAX; r = INT32_MIN;
        for (const auto& row : rows) {
            if (row.second.empty()) continue;
            l = std::min(l, row.second.front().first);
            r = std::max(r, row.second.back().second);
        }
        t = rows.begin()->first;
        b = rows.rbegin()->first + 1;
        return l < r;
    }
};

struct WPt { double x, y; };

// Pixels covered by a convex polygon, row by row: a row y is in when the
// polygon spans [top, bottom) across it, and within the row the pixels run
// from the left crossing (included) up to the right crossing (excluded).
void AddConvexPolygon(WideSpans& spans, const std::vector<WPt>& poly) {
    const size_t n = poly.size();
    if (n < 3) return;
    double minY = poly[0].y, maxY = poly[0].y;
    for (const WPt& p : poly) { minY = std::min(minY, p.y); maxY = std::max(maxY, p.y); }
    const double eps = 1e-9;
    for (int y = (int)std::ceil(minY - eps); y < maxY - eps; ++y) {
        double xl = INFINITY, xr = -INFINITY;
        for (size_t i = 0; i < n; ++i) {
            const WPt& a = poly[i]; const WPt& b = poly[(i + 1) % n];
            const double top = std::min(a.y, b.y), bottom = std::max(a.y, b.y);
            if (top == bottom || y < top - eps || y >= bottom - eps) continue;
            const double x = a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y);
            xl = std::min(xl, x); xr = std::max(xr, x);
        }
        if (xl < xr) spans.add(y, (int)std::ceil(xl - eps), (int)std::ceil(xr - eps));
    }
}

void AddDisc(WideSpans& spans, double cx, double cy, double radius) {
    const double r2 = radius * radius;
    const int y0 = (int)std::ceil(cy - radius), y1 = (int)std::floor(cy + radius);
    for (int y = y0; y <= y1; ++y) {
        const double dy = y - cy;
        const double half = std::sqrt(std::max(0.0, r2 - dy * dy));
        int xl = (int)std::ceil(cx - half), xr = (int)std::floor(cx + half);
        while ((xl - cx) * (xl - cx) + dy * dy > r2) ++xl; // guard against rounding
        while ((xr - cx) * (xr - cx) + dy * dy > r2) --xr;
        spans.add(y, xl, xr + 1);
    }
}

enum WideCap { CapRound, CapSquare, CapFlat };
enum WideJoin { JoinRound, JoinBevel, JoinMiter };

struct WideStroke {
    double halfW;
    WideCap cap;
    WideJoin join;
    double miterLimit;
};

// The segment a->b as a rectangle; extendStart/extendEnd lengthen it past
// its ends (square caps). Returns false for a zero-length segment.
bool AddSegment(WideSpans& spans, const WideStroke& s, WPt a, WPt b, bool extendStart, bool extendEnd) {
    const double dx = b.x - a.x, dy = b.y - a.y;
    const double len = std::hypot(dx, dy);
    if (len == 0) return false;
    const double ux = dx / len, uy = dy / len;      // along the segment
    const double nx = -uy * s.halfW, ny = ux * s.halfW; // across it
    if (extendStart) { a.x -= ux * s.halfW; a.y -= uy * s.halfW; }
    if (extendEnd)   { b.x += ux * s.halfW; b.y += uy * s.halfW; }
    AddConvexPolygon(spans, {{a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}, {a.x - nx, a.y - ny}});
    return true;
}

// The join at corner p between a segment arriving along d1 and one leaving
// along d2 (both unit vectors).
void AddJoin(WideSpans& spans, const WideStroke& s, WPt p, WPt d1, WPt d2) {
    if (s.join == JoinRound) { AddDisc(spans, p.x, p.y, s.halfW); return; }
    const double turn = d1.x * d2.y - d1.y * d2.x;
    if (turn == 0) return; // straight on (or straight back): nothing sticks out
    // The outer side is opposite to the turn.
    const double side = turn > 0 ? -1.0 : 1.0;
    const WPt o1 = {p.x - d1.y * s.halfW * side, p.y + d1.x * s.halfW * side};
    const WPt o2 = {p.x - d2.y * s.halfW * side, p.y + d2.x * s.halfW * side};
    if (s.join == JoinMiter) {
        // Outer edges o1 + t*d1 and o2 - u*d2 meet at the miter tip.
        const double det = d1.x * (-d2.y) - d1.y * (-d2.x);
        if (det != 0) {
            const double t = ((o2.x - o1.x) * (-d2.y) - (o2.y - o1.y) * (-d2.x)) / det;
            const WPt tip = {o1.x + d1.x * t, o1.y + d1.y * t};
            const double miterLen = std::hypot(tip.x - p.x, tip.y - p.y) * 2; // tip to tip across the corner
            if (miterLen <= s.miterLimit * s.halfW * 2) {
                AddConvexPolygon(spans, {p, o1, tip, o2});
                return;
            }
        }
    }
    AddConvexPolygon(spans, {p, o1, o2});
}

// One open or closed polyline (device coordinates) into spans.
void StrokePolyline(WideSpans& spans, const WideStroke& s, std::vector<WPt> pts, bool closed) {
    // Zero-length segments carry no direction: drop the repeated points.
    std::vector<WPt> p;
    for (const WPt& q : pts)
        if (p.empty() || q.x != p.back().x || q.y != p.back().y) p.push_back(q);
    if (closed && p.size() > 1 && p.front().x == p.back().x && p.front().y == p.back().y) p.pop_back();
    if (p.size() < 2) {
        // A lone point: only a round or square cap shows anything.
        if (!p.empty() && !closed) {
            if (s.cap == CapRound) AddDisc(spans, p[0].x, p[0].y, s.halfW);
            else if (s.cap == CapSquare)
                AddConvexPolygon(spans, {{p[0].x - s.halfW, p[0].y - s.halfW}, {p[0].x + s.halfW, p[0].y - s.halfW},
                                         {p[0].x + s.halfW, p[0].y + s.halfW}, {p[0].x - s.halfW, p[0].y + s.halfW}});
        }
        return;
    }
    const size_t nSeg = closed ? p.size() : p.size() - 1;
    auto dir = [&](size_t i) -> WPt {
        const WPt& a = p[i]; const WPt& b = p[(i + 1) % p.size()];
        const double len = std::hypot(b.x - a.x, b.y - a.y);
        return {(b.x - a.x) / len, (b.y - a.y) / len};
    };
    for (size_t i = 0; i < nSeg; ++i) {
        const bool first = !closed && i == 0, last = !closed && i == nSeg - 1;
        AddSegment(spans, s, p[i], p[(i + 1) % p.size()], first && s.cap == CapSquare, last && s.cap == CapSquare);
    }
    for (size_t i = closed ? 0 : 1; i < nSeg; ++i) {
        const size_t prev = (i + nSeg - 1) % nSeg;
        AddJoin(spans, s, p[i], dir(prev), dir(i));
    }
    if (!closed && s.cap == CapRound) {
        AddDisc(spans, p.front().x, p.front().y, s.halfW);
        AddDisc(spans, p.back().x, p.back().y, s.halfW);
    }
}

// A dashed polyline: the on/off lengths repeat along it from its first
// point, and each dash is stroked as its own open polyline (caps at both of
// its ends, joins where it runs through a vertex).
void StrokeDashedPolyline(WideSpans& spans, const WideStroke& s, const std::vector<WPt>& pts, bool closed,
                          const std::vector<double>& dashes) {
    std::vector<WPt> p;
    for (const WPt& q : pts)
        if (p.empty() || q.x != p.back().x || q.y != p.back().y) p.push_back(q);
    if (closed && p.size() > 1) p.push_back(p.front());
    if (p.size() < 2 || dashes.empty()) return;
    size_t k = 0;
    double left = dashes[0];
    std::vector<WPt> dash{p[0]};
    for (size_t i = 0; i + 1 < p.size(); ++i) {
        const WPt a = p[i], b = p[i + 1];
        const double len = std::hypot(b.x - a.x, b.y - a.y);
        double pos = 0;
        while (len - pos > left) {
            pos += left;
            const WPt cut = {a.x + (b.x - a.x) * pos / len, a.y + (b.y - a.y) * pos / len};
            if (k % 2 == 0) { dash.push_back(cut); StrokePolyline(spans, s, dash, false); }
            dash.assign(1, cut);
            k = (k + 1) % dashes.size();
            left = dashes[k];
        }
        left -= len - pos;
        dash.push_back(b);
    }
    if (k % 2 == 0) StrokePolyline(spans, s, dash, false);
}

} // namespace

// ROP2 (R2_*) as the PatBlt ROP3 that applies it to the pattern.
uint32_t Rop2AsPatRop3(int rop2) {
    const uint32_t f = (uint32_t)(rop2 - 1) & 0xF; // bit (P * 2 + D) = result
    uint32_t code = 0;
    for (int bit = 0; bit < 8; ++bit) {
        const int P = (bit >> 2) & 1, D = bit & 1;
        if (f & (1u << (P * 2 + D))) code |= 1u << bit;
    }
    switch (code) {
    case 0x00: return 0x00000042; // BLACKNESS
    case 0xFF: return 0x00FF0062; // WHITENESS
    case 0xF0: return 0x00F00021; // PATCOPY
    case 0x5A: return 0x005A0049; // PATINVERT
    case 0x55: return 0x00550009; // DSTINVERT
    default:   return code << 16;
    }
}

// Strokes polylines (logical coordinates) with the DC's pen when that pen is
// wider than a pixel or geometric. Returns false when the caller should draw
// the lines itself.
bool DrawWidePenLines(uint32_t dcHandle, const std::vector<std::vector<std::pair<int32_t, int32_t>>>& lines,
                                 bool closed) {
    auto it = s_deviceContexts.find(dcHandle);
    if (it == s_deviceContexts.end()) return false;
    GdiContext& ctx = it->second;
    if (!ctx.selectedBitmap || ctx.ddrawSurfaceAddr || ctx.pathRecording || (ctx.layout & 1)) return false;
    if (ctx.selectedPen >= 0xF000) return false;
    auto penIt = s_pens.find(ctx.selectedPen);
    if (penIt == s_pens.end()) return false;
    const GdiPen& pen = penIt->second;
    const int style = pen.style & 0xF;
    const bool geometric = pen.isExt && (pen.style & 0x000F0000) == 0x00010000;
    if (!geometric && pen.width <= 1) return false;
    // A geometric pen dashes in multiples of its width; a wide cosmetic pen
    // ignores its dash style and draws solid.
    std::vector<double> dashes;
    if (geometric && style >= 1 && style <= 4) {
        static const int kUnits[4][6] = {{3, 1}, {1, 1}, {3, 1, 1, 1}, {3, 1, 1, 1, 1, 1}};
        static const int kCount[4] = {2, 2, 4, 6};
        for (int i = 0; i < kCount[style - 1]; ++i) dashes.push_back((double)kUnits[style - 1][i] * pen.width);
    } else if (style > 4 && style != 6) {
        return false;                                      // PS_NULL, PS_USERSTYLE, PS_ALTERNATE
    }
    // The pen's brush: solid, hatched or a bitmap pattern.
    if (pen.isExt && pen.brushStyle != 0 && pen.brushStyle != 2 && pen.brushStyle != 3) return false;

    // Only an unscaled, unshifted mapping (fills below go through PatBlt in
    // logical units).
    int32_t ax = 0, ay = 0, bx = 1000, by = 1000;
    TransformLPtoDP(ctx, ax, ay);
    TransformLPtoDP(ctx, bx, by);
    if (ax != 0 || ay != 0 || bx != 1000 || by != 1000) return false;

    WideStroke stroke;
    stroke.halfW = pen.width / 2.0;
    stroke.miterLimit = ctx.miterLimit;
    if (pen.isExt) {
        const uint32_t cap = pen.style & 0x0F00, join = pen.style & 0xF000;
        stroke.cap = cap == 0x0100 ? CapSquare : cap == 0x0200 ? CapFlat : CapRound;
        stroke.join = join == 0x1000 ? JoinBevel : join == 0x2000 ? JoinMiter : JoinRound;
    } else {
        stroke.cap = CapRound;
        stroke.join = JoinRound;
    }

    WideSpans spans;
    for (const auto& line : lines) {
        std::vector<WPt> pts;
        pts.reserve(line.size());
        for (const auto& q : line) pts.push_back({(double)q.first, (double)q.second});
        if (dashes.empty()) StrokePolyline(spans, stroke, std::move(pts), closed);
        else StrokeDashedPolyline(spans, stroke, pts, closed, dashes);
    }

    // Bounds: each vertex grows by an allowance for the pen's reach, which
    // depends on how far its caps and joins can stick out, plus whatever
    // was actually covered.
    if (ctx.boundsEnabled) {
        int reach = pen.width + 2;
        if (stroke.join == JoinMiter) {
            reach *= 5;
            if (stroke.cap == CapSquare) reach = (reach * 3 + 1) / 2;
        } else if (stroke.cap == CapSquare) {
            reach -= reach / 4;
        } else {
            reach = (reach + 1) / 2;
        }
        for (const auto& line : lines)
            for (const auto& q : line)
                AccumulateDCBounds(ctx, q.first - reach, q.second - reach, q.first + reach + 1, q.second + reach + 1);
        int l, t, r, b;
        if (spans.extents(l, t, r, b)) AccumulateDCBounds(ctx, l, t, r, b);
    }

    if (pen.color == 0xFFFFFFFF) return true;
    void* brush = nullptr;
    if (pen.isExt && pen.brushStyle == 3) brush = CreatePatternBrush((void*)(uintptr_t)pen.hatch);
    else if (pen.isExt && pen.brushStyle == 2) brush = CreateHatchBrush((int)pen.hatch, pen.color);
    else brush = CreateSolidBrush(pen.color);
    if (!brush) return true;
    const uint32_t savedBrush = ctx.selectedBrush;
    ctx.selectedBrush = (uint32_t)(uintptr_t)brush;
    const bool savedBounds = ctx.boundsEnabled;
    ctx.boundsEnabled = false; // already accounted for above
    const uint32_t rop = Rop2AsPatRop3((ctx.rop2 >= 1 && ctx.rop2 <= 16) ? ctx.rop2 : 13);
    void* hdc = (void*)(uintptr_t)dcHandle;
    for (const auto& row : spans.rows)
        for (const auto& span : row.second)
            PatBltInternal(hdc, span.first, row.first, span.second - span.first, 1, rop, false);
    auto again = s_deviceContexts.find(dcHandle);
    if (again != s_deviceContexts.end()) {
        again->second.selectedBrush = savedBrush;
        again->second.boundsEnabled = savedBounds;
    }
    s_brushes.erase((uint32_t)(uintptr_t)brush);
    return true;
}

} // namespace Gdi32
