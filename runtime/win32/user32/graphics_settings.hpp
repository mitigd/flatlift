// Generated graphics settings fields and defaults.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <set>
namespace Graphics {
struct Settings {
    // Fill the MDI client with default-sized document windows.
    bool fillMdiClient = false;
    // Ignore the unintended RTL layout bit in legacy MCI window style writes.
    bool fixMciWindowRtl = false;
    bool forceFullscreenCursorVisible = false;
    bool forceTopLevelFullscreen = false;
    bool forceTopLevelFullscreenLock = false;
    // Top Fullscreen keeps the window's menu bar shown (no Alt+M/F2/F3 needed);
    // the client picture scales into the space below it.
    bool forceTopLevelFullscreenMenu = false;
    int frameRateLimit = 0; // 0 = unlimited
    bool fullscreenCursorHack = false;
    int fullscreenCursorHideMs = 3000;
    // Host-fullscreen windows hide their menu bar by default (F3/F2 or
    // Alt+M expose it). Titles that install and remove their menu on demand
    // via SetMenu (Frankenstein's Director projector toggles it with Space)
    // show it when SetMenu installs one and hide it when SetMenu clears it.
    bool fullscreenMenuFollowsSetMenu = false;
    // Guest clock rate as a percentage of wall time (100 = normal).
    int gameSpeedPercent = 100;
    // Pentium-equivalent CPU speed limit.  0 leaves the host uncapped.
    // This only limits guest execution; GetTickCount, QPC, Sleep, and timers
    // continue to use real time, like they would on a slower PC.
    int cpuTargetMhz = 0;
    // Deferred Present
    bool deferredPresent = true;
    int deferredPresentFlushMs = 2; // Default 2ms
    // Guest-visible hardware identity; independent of the GPU doing the rendering.
    int gpuProfile = 0;       // GeForce4 Ti 4600 by default
    // Titles of top-level guest windows that should exist for program logic but
    // never be presented by the virtual desktop (for shipped developer tools).
    std::vector<std::string> hiddenWindowTitles;
    bool hideFullscreenCursor = false;
    // Drop the guest's SetCursorPos warps (still report success). For games
    // whose scripts move the cursor in ways that feel wrong with a host mouse.
    bool ignoreGuestSetCursorPos = false;
    // Enumerate only a short 8/16 bpp mode list (plus the current mode), for
    // games that misbehave with a long or 32 bpp list. Off: the full list.
    bool limitDisplayModes = false;
    // Shift pixel indices by this amount before palette lookup.
    // Positive = subtract from index (e.g. 11 means index 12 -> palette entry 1).
    // Negative = add to index. Zero = no shift.
    int paletteIndexShift = 0;
    // Same as presentOnPeekMessage, but triggers the present from
    // GetMessageA instead. When the queue is empty, GetMessageA briefly
    // blocks the guest thread and returns a zeroed MSG so its idle loop can
    // advance; this is also where we fire RenderDirectDrawFrame for DDraw
    // titles. Use for GetMessage-based titles.
    bool presentOnGetMessage = false;
    // Suppress the immediate present in BltFast and instead trigger the
    // present from PeekMessageA when the queue is empty.  BltFast still
    // marks the primary dirty, but the actual RenderDirectDrawFrame call
    // happens inside PeekMessageA right before returning 0.
    // Used by titles that do a save/erase/draw cursor cycle via BltFast
    // to the primary surface — presenting at every BltFast shows the
    // intermediate cursor-less frame (flash).  Delaying present to
    // PeekMessage batches the full frame (with cursor) into one present.
    bool presentOnPeekMessage = false;
    // When true, restrict the guest window's ability to detect focus loss.
    // The guest always believes it has focus: GetFocus/GetActiveWindow/GetForegroundWindow
    // always return valid handles, DInput foreground device acquisition always succeeds,
    // keyboard state never goes to zero when the host window is alt-tabbed, and
    // WM_KILLFOCUS/WM_ACTIVATE(WA_INACTIVE)/WM_ACTIVATEAPP(FALSE) are suppressed.
    // Use for games that pause or misbehave when unfocused.
    bool restrictFocusLoss = false;
    // Post a WM_COMMAND to the main window shortly after startup.
    // Used for games that start in windowed GDI mode and need a menu
    // command (e.g. "Full Screen F4") to switch to DirectDraw rendering.
    uint32_t startupWmCommand = 0;
    // Clear ACS_TRANSPARENT (0x0002) when creating SysAnimate32 controls.
    // Half-Life: Day One creates SysAnimate32 with ACS_TRANSPARENT while its
    // MFC dialog returns a 0x3f3f3f solid brush from WM_CTLCOLORSTATIC,
    // causing Wine's comctl32 to replace LOGO.AVI's (11,11,11) dark pixels
    // with bright grey (63,63,63) speckles.
    bool stripSysAnimateTransparent = false;
    // Auto-dismiss MessageBox dialogs by returning IDOK immediately.
    // Useful for games that show non-critical error popups during startup.
    bool suppressMessageBox = false;
    // Vertical render offset (pixels) for fullscreen override.
    // Shift guest content up/down to compensate for title-bar mismatch.
    // Negative = shift up, Positive = shift down.
    int vertOffset = 0;
    int videoMemoryMB = 128;  // 2002-era default, reported by DirectDraw and Direct3D
    bool deferredFlushOnFlipOnly = false;
    // Flip exchanges primary/back-buffer contents (real DDraw semantics) instead of
    // copying back->front. Needed by engines that track dirty rects per buffer,
    // e.g. GK3's software cursor restores the save-under from two frames ago.
    bool flipSwapsBuffers = false;
    bool force16BitColor = false;
    bool force256Color = false;
    // Force D3D source color-keying whenever the bound texture surface has
    // hasCKSrcBlt set, even if D3DRENDERSTATE_COLORKEYENABLE is 0.
    bool forceD3DColorKey = false;
    // Force D3D device enumeration to pass by filling the entire
    // D3DDEVICEDESC7 with 0xFFFFFFFF. Used for games whose engine
    // checks specific caps fields that our emulated HAL doesn't populate.
    bool forceD3DEnumMask = false;
    // DDraw backend preference.
    // false (default) = auto-detect: try Vulkan, fall back to SDL/D3D11.
    // true = force SDL backend (skip Vulkan presenter).
    // Used for titles known to have issues with the Vulkan BBVA path.
    // Use RGB555 pixel format masks (R=0x7C00 G=0x03E0 B=0x001F)
    // instead of the default RGB565 masks (R=0xF800 G=0x07E0 B=0x001F)
    // for 16-bit surfaces. Needed for games that check the pixel format
    // masks and refuse to render with RGB565.
    bool forceRGB555 = false;
    bool forceSDLDdraw = false;
    // Rendering backend policy
    // Force Win9x logical palette mapping (entries 0-235 -> slots 10-245)
    // even when DDPCAPS_ALLOW256 is set. Needed for DOS-ported games
    // that write pixel data expecting a 10-entry system-color reservation.
    bool forceWin9xLogicalPalette = false;
    // Pace full-frame offscreen->primary Blts via WaitForFlipSlot() when
    // frameRateLimit > 0 (for windowed/DDSCL_NORMAL games that never call Flip).
    bool pacePrimaryBlt = false;
    // Apply paletteIndexShift only to palettes created without DDPCAPS_ALLOW256.
    // A windowed 8-bit palette's entries occupy system slots 10-245, so pixel
    // values are slot numbers; an exclusive-mode ALLOW256 palette is indexed directly.
    bool paletteIndexShiftNon256Only = false;
    // Fail 24 bpp SetDisplayMode and hide 24 bpp from EnumDisplayModes, as
    // modern drivers do. For games that try 24 then fall back to 32.
    bool reject24BitModes = false;
    // Some titles keep composing into their original window-sized region
    // inside a larger exclusive DirectDraw primary surface. Scale that shared
    // GDI/DDraw composition region to the full mode when presenting.
    bool scalePrimaryContentToDisplayMode = false;
    // Title-specific hack: mirror created IDirect3DDevice7 pointer into
    // guest global address. Needed by Dude the Snowman only.
    bool writeD3D7DeviceToGlobal = false;
    uint32_t writeD3D7DeviceToGlobalAddr = 0;
    // IDirectDrawSurface::Flip without DDFLIP_NOVSYNC waits for the vertical
    // retrace on real hardware, which is what caps exclusive-fullscreen games
    // at the refresh rate. Emulate that so guest render loops paced only by
    // Flip (Mega Man X4) do not free-run. flipvsync=0 restores the old
    // return-immediately behaviour.
    bool flipVsync = true;
    int flipVsyncHz = 60;
    // Suppress the present for BltFast calls that target the primary surface
    // with the colorkey flag set (dwFlags & 0x11).  Only present on non-
    // colorkey (flags==0) BltFast copies.  Used by titles that draw a software
    // cursor directly on the primary via BltFast(colorkey) — the separate
    // colorkey present is redundant (the cursor is also in the back-buffer,
    // so the next flags=0 composite includes it) and its intermediate present
    // causes flashing.  Suppressing it yields one clean present per frame.
    bool presentOnlyOnColorkeyBlt = false;
    // The Flip vblank wait parks the guest thread like Sleep, so the game's
    // other threads (audio mixers fed by timers) run during it. Off: the wait
    // holds the vCPU, starving them for most of each frame (stuttering audio).
    // FL_FLIP_PARK=0/1 overrides.
    bool flipPark = true;
};
inline Settings settings;
}
