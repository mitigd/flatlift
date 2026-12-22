

// Render DrawCmds. The client origin follows NonClientLayout (Classic theme):
// the same insets GetClientRect and ClientToScreen use.
const NcLayout ncPost = NonClientLayout(win, true);
int clientX = absX + ncPost.client.left;
int clientY = absY + ncPost.client.top;

// Save base client position for the framebuffer layer before DrawCmd offsets
// are applied.  The first ComputeFramebufferScale offsets position GDI
// overlays; the framebuffer layer computes its own offsets and must not
// double-shift (fbRect would end up 2*offX to the right).
const int fbBaseX = clientX;
const int fbBaseY = clientY;

// Calculate scaling for fullscreen windows with a display override
float scaleX = 1.0f;
float scaleY = 1.0f;
int contentOffsetX = 0;
int contentOffsetY = 0;
int guestClientW = win.rect.w;
int guestClientH = win.rect.h;
GetGuestClientSize(win, guestClientW, guestClientH);
if (win.hostFullscreenOverride)
  GetFullscreenCanvasSize(win, guestClientW, guestClientH);
int guestScaleW = win.rect.w;
int guestScaleH = win.rect.h;
if (win.fullscreen) {
  if (win.fbWidth > 0 && win.fbHeight > 0) {
    guestScaleW = win.fbWidth;
    guestScaleH = win.fbHeight;
  } else if (!win.hostFullscreenOverride && win.gdiAccumW > 0 && win.gdiAccumH > 0) {
    guestScaleW = win.gdiAccumW;
    guestScaleH = win.gdiAccumH;
  } else if (!win.hostFullscreenOverride && win.handle == DDraw::CooperativeWindow() && DDraw::s_ddrawWidth > 0 && DDraw::s_ddrawHeight > 0) {
    guestScaleW = (int)DDraw::s_ddrawWidth;
    guestScaleH = (int)DDraw::s_ddrawHeight;
  } else if (guestClientW > 0 && guestClientH > 0) {
    guestScaleW = guestClientW;
    guestScaleH = guestClientH;
    if (win.hostFullscreenOverride && win.gdiAccumW > 0 && win.gdiAccumH > 0) {
      guestScaleW = std::max(guestScaleW, win.gdiAccumW);
      guestScaleH = std::max(guestScaleH, win.gdiAccumH);
    }
  }
}
const int availX = win.displayOverride.x + ncPost.client.left;
const int availY = win.displayOverride.y + ncPost.client.top;
const int frameSpanW = (win.ncCustom && win.hostFullscreenOverride) ? win.rect.w : win.displayOverride.w;
const int frameSpanH = (win.ncCustom && win.hostFullscreenOverride) ? win.rect.h : win.displayOverride.h;
const int availW = std::max(1, frameSpanW - ncPost.client.left - ncPost.client.right);
const int availH = std::max(1, frameSpanH - ncPost.client.top - ncPost.client.bottom);

if (win.fullscreen && win.displayOverride.w > 0 && guestScaleW > 0 && guestScaleH > 0)
{
  ComputeFramebufferScale(guestScaleW, guestScaleH,
                          availW, availH,
                          contentOffsetX, contentOffsetY, scaleX, scaleY);
  clientX += contentOffsetX;
  clientY += contentOffsetY;

  // GDI DrawCmd windows have no framebuffer layer to clear letterbox space.
  // Clear the full output area before drawing the scaled command canvas.
  if (!useFramebufferLayer &&
      (contentOffsetX > 0 || contentOffsetY > 0 ||
       (int)(guestScaleW * scaleX) < availW ||
       (int)(guestScaleH * scaleY) < availH))
  {
    Uint8 pr, pg, pb, pa;
    SDL_GetRenderDrawColor(renderer, &pr, &pg, &pb, &pa);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_Rect outputRect = {
        availX,
        availY,
        availW,
        availH
    };
    SDL_RenderFillRect(renderer, &outputRect);
    SDL_SetRenderDrawColor(renderer, pr, pg, pb, pa);
  }
}

// Apply vertical render offset (CLI vertoffset=N) to fullscreen content.
// Shift content without moving the background clear, so no black gap appears.
int vertOff = 0;
if (win.fullscreen && win.displayOverride.w > 0 && GetInstance())
    vertOff = GetInstance()->GetGameSettings().vertOffset;
if (vertOff != 0) {
    clientY += vertOff;
}


if (useFramebufferLayer)
{
  int clientWidth = win.rect.w - ncPost.client.left - ncPost.client.right;
  int clientHeight = win.rect.h - ncPost.client.top - ncPost.client.bottom;

  // If fullscreen with a display override, stretch to fill the override area
  if (win.fullscreen && win.displayOverride.w > 0)
  {
    clientWidth = availW;
    clientHeight = availH;
  }

  // Use fbBaseX/fbBaseY (un-offset) as the framebuffer origin.
  // fbBaseY does not include vertOff yet — add it here so the framebuffer
  // shifts alongside GDI overlays.
  int fbOriginX = fbBaseX;
  int fbOriginY = (win.fullscreen && win.displayOverride.w > 0) ? (fbBaseY + vertOff) : fbBaseY;

  SDL_Rect fbRect = {fbOriginX, fbOriginY, clientWidth, clientHeight};

  // Apply framebuffer scaling - always, even with displayOverride, to respect ScaleMode.
  if (m_scaleMode != ScaleMode::None &&
      win.fbWidth > 0 && win.fbHeight > 0 &&
      (win.fbWidth != clientWidth || win.fbHeight != clientHeight))
  {
    int offX, offY;
    float scaleX, scaleY;
    ComputeFramebufferScale(win.fbWidth, win.fbHeight,
                            clientWidth, clientHeight,
                            offX, offY, scaleX, scaleY);
    fbRect.x = fbOriginX + offX;
    fbRect.y = fbOriginY + offY;
    fbRect.w = (int)(win.fbWidth * scaleX);
    fbRect.h = (int)(win.fbHeight * scaleY);

    // Draw letterbox bars (black) around the scaled content for Aspect/Integer modes.
    if (offX > 0 || offY > 0 ||
        fbRect.w < clientWidth || fbRect.h < clientHeight)
    {
      // Save current draw colour
      Uint8 pr, pg, pb, pa;
      SDL_GetRenderDrawColor(renderer, &pr, &pg, &pb, &pa);

      SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);

      // Top bar
      if (offY > 0)
      {
        SDL_Rect topBar = {fbOriginX, fbOriginY, clientWidth, offY};
        SDL_RenderFillRect(renderer, &topBar);
      }
      // Bottom bar
      int bottomY = fbOriginY + offY + fbRect.h;
      int bottomH = clientHeight - offY - fbRect.h;
      if (bottomH > 0)
      {
        SDL_Rect bottomBar = {fbOriginX, bottomY, clientWidth, bottomH};
        SDL_RenderFillRect(renderer, &bottomBar);
      }
      // Left bar
      if (offX > 0)
      {
        SDL_Rect leftBar = {fbOriginX, fbOriginY + offY, offX, fbRect.h};
        SDL_RenderFillRect(renderer, &leftBar);
      }
      // Right bar
      int rightX = fbOriginX + offX + fbRect.w;
      int rightW = clientWidth - offX - fbRect.w;
      if (rightW > 0)
      {
        SDL_Rect rightBar = {rightX, fbOriginY + offY, rightW, fbRect.h};
        SDL_RenderFillRect(renderer, &rightBar);
      }

      SDL_SetRenderDrawColor(renderer, pr, pg, pb, pa);
    }
  }

  static uint32_t s_lastRenderFramebufferLogTick = 0;
  uint32_t renderLogNow = SDL_GetTicks();
  if (renderLogNow - s_lastRenderFramebufferLogTick >= 1000)
  {
    LOG_DEBUG << "[Desktop] Render framebuffer hwnd=" << win.handle
              << " src=(" << win.fbWidth << "x" << win.fbHeight << ")"
              << " dst=(" << fbRect.x << "," << fbRect.y << "," << fbRect.w << "x" << fbRect.h << ")"
              << " scaleMode=" << (int)m_scaleMode
              << std::endl;
    s_lastRenderFramebufferLogTick = renderLogNow;
  }

  // Capture scaled dest rect for RECT skip check below
  // Framebuffer-backed content is the base layer. GDI DrawCmds must render after it
  // so late BitBlt/LineTo/Text output is not covered by a stale client-area texture.
  SDL_RenderTexture(renderer, win.framebuffer, nullptr, &fbRect);
}


// Text is drawn in a second pass above gdiAccum; everything else keeps its order under it.
RenderGdiSurface(renderer, win.commands, win.gdiAccum, win.gdiAccumW, win.gdiAccumH,
                 win.gdiAccumDirty, win.gdiBmpCache, win.gdiBmpCacheW, win.gdiBmpCacheH,
                 clientX, clientY, scaleX, scaleY, vertOff, useFramebufferLayer,
                 guestClientW, guestClientH);

// Children
// GDI games such as Win16 Director titles draw into child windows instead of
// the top-level window. Scale that entire subtree with the host-only fullscreen
// override, while its guest window rectangles remain in the original space.
// A guest-mode fullscreen window (DirectDraw/ChangeDisplaySettings mode below
// the desktop size) is scaled the same way, and input maps its children through
// that scale: Half-Life's 640x480 launcher drew its menu buttons at 1x over a 2x
// background, so clicks and hover missed them.
float childScaleX = 1.0f, childScaleY = 1.0f;
int childOffsetX = 0, childOffsetY = 0;
const bool scaleChildren =
    (win.hostFullscreenOverride || (win.fullscreen && win.parentHandle == 0)) &&
    win.rect.w > 0 && win.rect.h > 0 &&
    win.displayOverride.w > 0 && win.displayOverride.h > 0;
if (scaleChildren) {
  ComputeFramebufferScale(guestScaleW, guestScaleH,
                          availW, availH,
                          childOffsetX, childOffsetY, childScaleX, childScaleY);
}
for (uint32_t childHandle : win.children)
{
  if (win.glExclusivePresent || win.vulkanExclusivePresent) break; // fullscreen frame covers the children
  for (auto &child : windows)
  {
    if (child.handle == childHandle)
    {
      if (!child.visible)
      {
        break;
      }
      int childAbsX = absX + child.rect.x;
      int childAbsY = absY + child.rect.y;
      if (win.parentHandle == 0) {
        static std::map<uint32_t, uint64_t> s_loggedTopLevelState;
        const uint64_t state = ((uint64_t)win.style << 32) | (win.fullscreen ? 2u : 0u) | (win.hasMenu ? 1u : 0u);
        auto logged = s_loggedTopLevelState.find(win.handle);
        if (logged == s_loggedTopLevelState.end() || logged->second != state) {
          s_loggedTopLevelState[win.handle] = state;
          int sameHandle = 0;
          for (const auto& w : windows) if (w.handle == win.handle) sameHandle++;
          LOG_INFO << "[Desktop] RenderChildOffsets top=0x" << std::hex << win.handle
                   << " style=0x" << win.style << std::dec << " fullscreen=" << win.fullscreen
                   << " hasMenu=" << win.hasMenu << " abs=(" << absX << "," << absY << ")"
                   << " entriesWithHandle=" << sameHandle << " &win=" << (const void*)&win
                   << " GetWindow=" << (const void*)GetWindow(win.handle) << std::endl;
        }
      }
      // Children are placed relative to this window's client area.
      childAbsX += ncPost.client.left;
      childAbsY += ncPost.client.top;
      // Save the current clip rect before recursing - RenderWindow resets it to
      // nullptr at its end, which would strip the parent's boundary for all
      // subsequent siblings (e.g. a hidden toolbar's icon children rendering
      // unclipped after the first sibling returns).
      SDL_Rect savedClip = {};
      bool clipWasEnabled = SDL_RenderClipEnabled(renderer);
      if (clipWasEnabled)
        SDL_GetRenderClipRect(renderer, &savedClip);
      float oldScaleX = 1.0f, oldScaleY = 1.0f;
      SDL_Rect oldViewport = {};
      if (scaleChildren) {
        SDL_GetRenderScale(renderer, &oldScaleX, &oldScaleY);
        SDL_GetRenderViewport(renderer, &oldViewport);
        SDL_Rect contentViewport = {
            availX + childOffsetX,
            availY + childOffsetY,
            availW - 2 * childOffsetX,
            availH - 2 * childOffsetY};
        SDL_SetRenderViewport(renderer, &contentViewport);
        SDL_SetRenderScale(renderer, oldScaleX * childScaleX,
                           oldScaleY * childScaleY);
        childAbsX -= availX;
        childAbsY -= availY;
      }
      RenderWindow(renderer, child, childAbsX, childAbsY);
      if (scaleChildren) {
        SDL_SetRenderScale(renderer, oldScaleX, oldScaleY);
        SDL_SetRenderViewport(renderer, &oldViewport);
      }
      if (clipWasEnabled)
        SDL_SetRenderClipRect(renderer, &savedClip);
      else
        SDL_SetRenderClipRect(renderer, nullptr);
      break;
    }
  }
}

// Reset clipping for this level of recursion
SDL_SetRenderClipRect(renderer, nullptr);
