// Per-axis pixel mapping for StretchBlt and StretchDIBits.
#pragma once
#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

namespace gdi_stretch {

// A negative extent covers [x + w + 1, x + 1), as in GDI.
inline std::pair<int, int> BoundingSpan(int x, int w) {
    return w < 0 ? std::make_pair(x + w + 1, x + 1) : std::make_pair(x, x + w);
}

// Destination pixels for one axis of a blit: (destination coordinate,
// index k into the intermediate image, whose pixel k is source pixel
// srcX + k * sign(srcW)). Destination pixels outside [0, dstLimit) are left out.
//
// Normal blits keep the plain mapping: dstX + k * sign(dstW), every k.
//
// A same-size blit mirrored on either axis (|dstW| == |srcW| on both axes,
// a sign differs on one) follows Windows: the source span is clipped to
// [0, srcLimit) and only pixels with a source inside it are drawn, and when
// the flip runs the source off the bitmap the destination span is not
// flipped but shifted (Wine's intersect_vis_rectangles reproduces this).
// `stretching` is false only when both axes have equal signed extents.
inline std::vector<std::pair<int, int>> AxisMap(int dstX, int dstW, int srcX, int srcW,
                                                int dstLimit, int srcLimit, bool mirroredSameSize,
                                                bool stretching) {
    std::vector<std::pair<int, int>> out;
    const int n = std::abs(dstW);
    const int di = dstW < 0 ? -1 : 1;
    if (!mirroredSameSize) {
        out.reserve(n);
        for (int k = 0; k < n; ++k) {
            const int d = dstX + k * di;
            if (d >= 0 && d < dstLimit) out.emplace_back(d, k);
        }
        return out;
    }
    const int si = srcW < 0 ? -1 : 1;
    auto sv = BoundingSpan(srcX, srcW);
    sv.first = std::max(sv.first, 0);
    sv.second = std::min(sv.second, srcLimit);
    auto dv = BoundingSpan(dstX, dstW);
    dv.first = std::max(dv.first, 0);
    dv.second = std::min(dv.second, dstLimit);
    if (sv.first >= sv.second || dv.first >= dv.second) return out;
    if (!stretching) {
        const int off = dstX - srcX;
        const int l = std::max(sv.first + off, dv.first), r = std::min(sv.second + off, dv.second);
        if (l >= r) return out;
        dv = {l, r};
        sv = {l - off, r - off};
    } else {
        // Source span in destination units (|dstW| == |srcW|, so the scale is +-1).
        int l = sv.first - srcX - (srcW < 0 ? 1 : 0), r = sv.second - srcX - (srcW < 0 ? 1 : 0);
        l = l * dstW / srcW;
        r = r * dstW / srcW;
        if (l > r) std::swap(l, r);
        if (srcW < 0 && dstW > 0 && (srcX + srcW + 1 < sv.first || srcX > sv.second))
            dstX += (dstW - r) - l;
        else if (srcW > 0 && dstW < 0 && (srcX < sv.first || srcX + srcW > sv.second))
            dstX -= r - (dstW - l);
        dv = {std::max(l + dstX - 1, dv.first), std::min(r + dstX + 1, dv.second)};
        if (dv.first >= dv.second) return out;
        l = dv.first - dstX - (dstW < 0 ? 1 : 0);
        r = dv.second - dstX - (dstW < 0 ? 1 : 0);
        l = srcX + l * srcW / dstW;
        r = srcX + r * srcW / dstW;
        if (l > r) std::swap(l, r);
        sv = {std::max(l - 1, sv.first), std::min(r + 1, sv.second)};
    }
    for (int k = 0; k < n; ++k) {
        const int s = srcX + k * si, d = dstX + k * di;
        if (s >= sv.first && s < sv.second && d >= dv.first && d < dv.second) out.emplace_back(d, k);
    }
    return out;
}

} // namespace gdi_stretch
