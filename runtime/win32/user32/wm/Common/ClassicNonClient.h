// Windows Classic theme (XP, 96 DPI) non-client metrics and frame geometry.
//
// One source for everything that sizes a window's frame: GetSystemMetrics,
// SPI_GETNONCLIENTMETRICS, AdjustWindowRect(Ex), the default WM_NCCALCSIZE
// (client area), coordinate mapping and the frame the desktop draws.
// Destiny's look is XP with the Classic theme, not Luna.
#pragma once
#include <cstdint>

namespace User32 {
namespace ClassicNc {

// NONCLIENTMETRICS, Classic defaults.
constexpr int kBorderWidth = 1;       // iBorderWidth (sizing border inside the dialog frame)
constexpr int kScrollWidth = 16;      // iScrollWidth
constexpr int kScrollHeight = 16;     // iScrollHeight
constexpr int kCaptionWidth = 18;     // iCaptionWidth (caption button width)
constexpr int kCaptionHeight = 18;    // iCaptionHeight
constexpr int kSmCaptionWidth = 12;   // iSmCaptionWidth
constexpr int kSmCaptionHeight = 15;  // iSmCaptionHeight
constexpr int kMenuWidth = 18;        // iMenuWidth
constexpr int kMenuHeight = 18;       // iMenuHeight

// GetSystemMetrics values derived from them.
constexpr int kCxBorder = 1;                                // SM_CXBORDER / SM_CYBORDER
constexpr int kCxEdge = 2;                                  // SM_CXEDGE / SM_CYEDGE
constexpr int kCxDlgFrame = 3;                              // SM_CXDLGFRAME / SM_CYDLGFRAME (SM_CXFIXEDFRAME)
constexpr int kCxFrame = kCxDlgFrame + kBorderWidth;        // SM_CXFRAME / SM_CYFRAME (SM_CXSIZEFRAME) = 4
constexpr int kCyCaption = kCaptionHeight + 1;              // SM_CYCAPTION = 19
constexpr int kCySmCaption = kSmCaptionHeight + 1;          // SM_CYSMCAPTION = 16
constexpr int kCyMenu = kMenuHeight + 1;                    // SM_CYMENU = 19

// Window styles used here (winuser.h values).
constexpr uint32_t kWsBorder = 0x00800000u, kWsDlgFrame = 0x00400000u, kWsCaption = 0x00C00000u;
constexpr uint32_t kWsThickFrame = 0x00040000u, kWsVScroll = 0x00200000u, kWsHScroll = 0x00100000u;
constexpr uint32_t kWsChild = 0x40000000u, kWsPopup = 0x80000000u, kWsMinimize = 0x20000000u;
constexpr uint32_t kWsClipSiblings = 0x04000000u, kWsSysMenu = 0x00080000u;
constexpr uint32_t kWsMinimizeBox = 0x00020000u, kWsMaximizeBox = 0x00010000u;
constexpr uint32_t kWsExDlgModalFrame = 0x00000001u, kWsExToolWindow = 0x00000080u;
constexpr uint32_t kWsExWindowEdge = 0x00000100u, kWsExClientEdge = 0x00000200u;
constexpr uint32_t kWsExStaticEdge = 0x00020000u, kWsExLeftScrollBar = 0x00004000u;

struct Insets {
    int left = 0, top = 0, right = 0, bottom = 0;
};

// The outer frame: what AdjustWindowRectEx adds on each side for the borders.
inline int FrameWidth(uint32_t style, uint32_t exStyle) {
    int adjust = 0;
    if ((exStyle & (kWsExStaticEdge | kWsExDlgModalFrame)) == kWsExStaticEdge)
        adjust = 1;                                           // static edge alone
    else if ((exStyle & kWsExDlgModalFrame) || (style & (kWsThickFrame | kWsDlgFrame)))
        adjust = 2;                                           // raised outer edge
    if (style & kWsThickFrame) adjust += kBorderWidth;        // sizing border
    if ((style & (kWsBorder | kWsDlgFrame)) || (exStyle & kWsExDlgModalFrame))
        adjust++;                                             // the inner border line
    return adjust;
}

inline bool HasCaption(uint32_t style) { return (style & kWsCaption) == kWsCaption; }

inline int CaptionHeight(uint32_t exStyle) {
    return (exStyle & kWsExToolWindow) ? kCySmCaption : kCyCaption;
}

// AdjustWindowRectEx: frame, caption, menu bar and client edge. No scroll bars.
inline Insets AdjustInsets(uint32_t style, uint32_t exStyle, bool menu) {
    Insets in;
    const int f = FrameWidth(style, exStyle);
    in.left = in.top = in.right = in.bottom = f;
    if (HasCaption(style)) in.top += CaptionHeight(exStyle);
    if (menu) in.top += kCyMenu;
    if (exStyle & kWsExClientEdge) {
        in.left += kCxEdge; in.right += kCxEdge;
        in.top += kCxEdge; in.bottom += kCxEdge;
    }
    return in;
}

// The border a child control draws inside its window rect: 1 px for WS_BORDER,
// the 2 px sunken edge for WS_EX_CLIENTEDGE, 1 px for WS_EX_STATICEDGE.
inline int ControlBorder(uint32_t style, uint32_t exStyle) {
    int b = (style & kWsBorder) ? 1 : 0;
    if (exStyle & kWsExClientEdge) b += kCxEdge;
    else if (exStyle & kWsExStaticEdge) b += 1;
    return b;
}

// The default WM_NCCALCSIZE: AdjustWindowRectEx's insets plus the window's own
// scroll bars. `menu` only counts for windows that can have one (not children).
inline Insets ClientInsets(uint32_t style, uint32_t exStyle, bool menu) {
    Insets in = AdjustInsets(style, exStyle, menu && !(style & kWsChild));
    if (style & kWsVScroll) {
        if (exStyle & kWsExLeftScrollBar) in.left += kScrollWidth;
        else in.right += kScrollWidth;
    }
    if (style & kWsHScroll) in.bottom += kScrollHeight;
    return in;
}

// The styles CreateWindowEx gives a window, as XP does after HCBT_CREATEWND:
// a top-level window gets WS_CLIPSIBLINGS and an overlapped one WS_CAPTION.
inline uint32_t CreationStyle(uint32_t style) {
    if ((style & (kWsChild | kWsPopup)) != kWsChild) {
        style |= kWsClipSiblings;
        if (!(style & kWsPopup)) style |= kWsCaption;
    }
    return style;
}

// WS_EX_WINDOWEDGE follows the frame. At creation (on the fixed style): on
// with WS_EX_DLGMODALFRAME, or with a dialog/sizing frame unless a child or
// popup asks for WS_EX_STATICEDGE.
inline uint32_t CreationWindowEdge(uint32_t style, uint32_t exStyle) {
    if (exStyle & kWsExDlgModalFrame) return exStyle | kWsExWindowEdge;
    if (style & (kWsDlgFrame | kWsThickFrame)) {
        if ((exStyle & kWsExStaticEdge) && (style & (kWsChild | kWsPopup))) return exStyle & ~kWsExWindowEdge;
        return exStyle | kWsExWindowEdge;
    }
    return exStyle & ~kWsExWindowEdge;
}

// SetWindowLong(GWL_STYLE/GWL_EXSTYLE), and the CREATESTRUCT's dwExStyle (from
// the requested style): WS_EX_STATICEDGE always drops the window edge.
inline uint32_t WindowEdge(uint32_t style, uint32_t exStyle) {
    if (exStyle & kWsExDlgModalFrame) return exStyle | kWsExWindowEdge;
    if ((style & (kWsDlgFrame | kWsThickFrame)) && !(exStyle & kWsExStaticEdge)) return exStyle | kWsExWindowEdge;
    return exStyle & ~kWsExWindowEdge;
}

} // namespace ClassicNc
} // namespace User32
