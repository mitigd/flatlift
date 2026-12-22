// Description: Framebuffer management (SetFramebuffer, ProcessFramebufferQueue, BitBltToFramebuffer)
#include "user32_internal.hpp"
#include "../Common/IpcPerf.h"
#include "../../../../presentation/VulkanPresenter.h"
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

#include <iostream>
#include <algorithm>
#include <cstring>



namespace User32 {
namespace {
// Warn once per (window, framebuffer size, output size) when a fullscreen game
// renders above the host desktop resolution and has to be downscaled.
void MaybeWarnDownscaledResolution(const VirtualWindow& win, int fbW, int fbH,
                                   int screenW, int screenH) {
  if (!win.fullscreen || fbW <= 0 || fbH <= 0) return;
  const int outW = (win.displayOverride.w > 0) ? win.displayOverride.w : screenW;
  const int outH = (win.displayOverride.h > 0) ? win.displayOverride.h : screenH;
  if (outW <= 0 || outH <= 0 || (fbW <= outW && fbH <= outH)) return;

  static uint32_t s_lastHwnd = 0;
  static int s_lastFbW = 0, s_lastFbH = 0, s_lastOutW = 0, s_lastOutH = 0;
  if (win.handle == s_lastHwnd && fbW == s_lastFbW && fbH == s_lastFbH &&
      outW == s_lastOutW && outH == s_lastOutH) {
    return;
  }
  s_lastHwnd = win.handle;
  s_lastFbW = fbW;
  s_lastFbH = fbH;
  s_lastOutW = outW;
  s_lastOutH = outH;

  LOG_INFO << "Downscaling " + std::to_string(fbW) + "x" + std::to_string(fbH) +
          " -> " + std::to_string(outW) + "x" + std::to_string(outH) << std::endl;
}
} // namespace

void Desktop::SetFramebuffer(uint32_t handle, SDL_Renderer *renderer,
                             const uint8_t *pixels, int width, int height) {
                                 
  if (m_isRemote) {
      PR::IpcPerf::Scope buildTiming("child.build_and_enqueue");
      static std::atomic<uint64_t> frameId{0};
      static PaceTracker producedPace("ipc.child_produced");
      producedPace.Mark();
      SetFramebufferReq req{};
      req.producedNs = PerfReportEnabled() ? PerfNowNs() : 0;
      req.frameId = PerfReportEnabled() ? ++frameId : 0;
      req.handle = handle;
      req.width = width;
      req.height = height;
      if (PerfReportEnabled() && pixels && width > 0 && height > 0) {
        // Sampled content hash: tells a byte-identical resend from a different
        // (e.g. stale flip-chain) image without hashing all 1.9 MB.
        uint64_t hash = 1469598103934665603ULL;
        const size_t count = (size_t)width * height;
        const uint32_t* px = (const uint32_t*)pixels;
        for (size_t i = 0; i < 4096; ++i) {
          hash ^= px[(i * 2654435761ULL) % count];
          hash *= 1099511628211ULL;
        }
        static uint64_t lastNs = 0;
        const uint64_t nowNs = req.producedNs;
        std::fprintf(stderr, "[IPCSEND] id=%llu flip=%llu site=%s hwnd=%u %dx%d hash=%016llx gap_ms=%.2f tid=%zx\n",
                     (unsigned long long)req.frameId,
                     (unsigned long long)PR::IpcPerf::g_flipSeq.load(std::memory_order_relaxed),
                     PR::IpcPerf::t_frameSite, handle, width, height, (unsigned long long)hash,
                     lastNs ? (nowNs - lastNs) / 1e6 : 0.0,
                     std::hash<std::thread::id>{}(std::this_thread::get_id()) & 0xffffff);
        lastNs = nowNs;
      }
      
      size_t pixelSize = (size_t)width * height * 4;
      PacketHeader header = {DesktopOp::SetFramebuffer, (uint32_t)(sizeof(req) + pixelSize)};
      
      size_t totalPacketSize = sizeof(header) + sizeof(req) + pixelSize;
      std::vector<uint8_t> sendBuffer(totalPacketSize);
      std::memcpy(sendBuffer.data(), &header, sizeof(header));
      std::memcpy(sendBuffer.data() + sizeof(header), &req, sizeof(req));
      std::memcpy(sendBuffer.data() + sizeof(header) + sizeof(req), pixels, pixelSize);
      SendPacketOwned(m_pipe, std::move(sendBuffer));
      return;
  }

  if (!pixels || width <= 0 || height <= 0) {
      LOG_ERROR << "[Desktop] SetFramebuffer rejected hwnd=" << handle
                << " pixels=" << (const void*)pixels
                << " size=" << width << "x" << height << std::endl;
      return;
  }

  constexpr int kMaxFramebufferDim = 8192;
  if (width > kMaxFramebufferDim || height > kMaxFramebufferDim) {
      LOG_ERROR << "[Desktop] SetFramebuffer rejected oversized hwnd=" << handle
                << " size=" << width << "x" << height << std::endl;
      return;
  }

  std::lock_guard<std::mutex> lock(m_queueMutex);
  
  // Find or create pending update for this window
  auto& update = m_pendingUpdates[handle];
  update.producedNs = update.frameId = update.queuedNs = 0;
  update.pixelOffset = 0;
  update.windowHandle = handle;
  update.width = width;
  update.height = height;
  // Only reallocate if size changed
  size_t neededSize = (size_t)width * (size_t)height * 4;
  if (update.pixels.size() != neededSize) {
      update.pixels.resize(neededSize);
  }
  
  // Copy latest pixel data (overwriting previous pending frame)
  std::memcpy(update.pixels.data(), pixels, neededSize);
}

void Desktop::QueueFramebufferUpdate(FramebufferUpdate update) {
  PR::IpcPerf::Scope timing("parent.queue_framebuffer");
  update.queuedNs = PerfReportEnabled() ? PerfNowNs() : 0;
  std::lock_guard<std::mutex> lock(m_queueMutex);
  if (PerfReportEnabled() && m_pendingUpdates.count(update.windowHandle))
      PR::IpcPerf::Record("parent.overwritten_frame", 0);
  m_pendingUpdates[update.windowHandle] = std::move(update);
}

// The normal desktop path remains authoritative for layouts with UI layers.
// This path owns only one fullscreen mirrored source and never touches IPC on
// the guest thread. Both locks are released before Vulkan can wait on a fence.
bool Desktop::PrepareIpcFastFrame(bool enabled, int outputWidth, int outputHeight,
                                  const char* unavailableReason) {
  std::lock_guard<std::recursive_mutex> winLock(m_mutex);
  std::lock_guard<std::mutex> queueLock(m_queueMutex);
  auto fallback = [&](const char* reason) {
    if (!m_ipcFastFrame.pixels.empty()) {
      // A newer pending frame supersedes the retained source. Otherwise upload
      // it through SDL now, including when a dialog appeared without a new flip.
      const uint32_t handle = m_ipcFastFrame.windowHandle;
      if (GetWindow(handle) && !m_pendingUpdates.count(handle))
        m_pendingUpdates[handle] = std::move(m_ipcFastFrame);
      m_ipcFastFrame = {};
    }
    if (m_ipcFastFallbackReason != reason) {
      m_ipcFastFallbackReason = reason;
      if (PerfReportEnabled())
        std::fprintf(stderr, "[IPCFAST] fallback=%s output=%dx%d desktop=%dx%d\n",
                     reason, outputWidth, outputHeight, m_screenWidth, m_screenHeight);
      LOG_INFO << "[IPC] Fullscreen direct presentation fallback: " << reason
               << " output=" << outputWidth << "x" << outputHeight
               << " desktop=" << m_screenWidth << "x" << m_screenHeight
               << " pending=" << m_pendingUpdates.size() << std::endl;
      // One snapshot per changed reason; no per-frame or periodic logging.
      for (const auto& win : windows) {
        if (!win.visible) continue;
        LOG_INFO << "[IPC] Fast-path window hwnd=" << win.handle
                 << " parent=" << win.parentHandle << " owner=" << win.ownerHandle
                 << " style=" << win.style << " exStyle=" << win.extStyle
                 << " fullscreen=" << win.fullscreen << " commands=" << win.commands.size()
                 << " gdiBytes=" << win.gdiAccum.size() << " menu=" << win.menuVisible
                 << " image=" << win.imageHandle << std::endl;
      }
    }
    m_ipcFastFrameActive = false;
    return false;
  };
  static const bool directEnabled = [] {
    const char* value = std::getenv("FL_IPC_DIRECT");
    return !value || value[0] != '0';
  }();
  if (!enabled) return fallback(unavailableReason ? unavailableReason : "direct presentation failed");
  if (!directEnabled) return fallback("FL_IPC_DIRECT=0");
  if (outputWidth <= 0 || outputHeight <= 0 ||
      outputWidth != m_screenWidth || outputHeight != m_screenHeight)
    return fallback("desktop/output size mismatch");
  if (m_isRemote || hasActivePopup || m_zoom != 1.0f)
    return fallback("remote desktop, popup, or zoom");
  if (GetInstance() && GetInstance()->GetGameSettings().vertOffset != 0)
    return fallback("vertical offset");

  // The fullscreen game may itself be TOPMOST. Reject competing UI, not the
  // game's own topmost flag. Normal windows behind it do not need composition.
  VirtualWindow* candidate = GetWindow(GetDirectDrawWindowHandle());
  if (!candidate || !candidate->visible || !candidate->fullscreen)
    return fallback("no visible fullscreen DirectDraw window");
  bool afterCandidate = false;
  for (const auto& win : windows) {
    if (win.handle == candidate->handle) { afterCandidate = true; continue; }
    if (!win.visible || win.rect.w <= 0 || win.rect.h <= 0) continue;
    if (win.ownerHandle || (win.extStyle & (WS_EX_TOPMOST | WS_EX_TOOLWINDOW)) || win.comboBoxOpen)
      return fallback("competing dialog, topmost window, tool window, or popup");
    if (win.parentHandle == 0 && afterCandidate)
      return fallback("another top-level window above the game");
    if (win.parentHandle == candidate->handle)
      return fallback("visible game child control");
  }
  const RemoteCursor* remoteCursor = FindRemoteCursor(candidate->handle);
  if (!remoteCursor) return fallback("remote cursor state unavailable");
  if (!candidate->gdiAccum.empty()) return fallback("game has GDI accumulation");
  if ((candidate->menuHandle && FullscreenMenuShown(*candidate)) || candidate->imageHandle || candidate->ownerHandle)
    return fallback("game menu, image, or owner");
  const SDL_Rect area = candidate->displayOverride.w > 0 ? candidate->displayOverride : candidate->rect;
  if (area.x != 0 || area.y != 0 || area.w != outputWidth || area.h != outputHeight)
    return fallback("fullscreen destination does not cover output");

  auto pending = m_pendingUpdates.find(candidate->handle);
  const FramebufferUpdate* source = pending != m_pendingUpdates.end()
      ? &pending->second : &m_ipcFastFrame;
  if (source->windowHandle != candidate->handle || source->pixels.empty() ||
      source->pixelOffset != sizeof(SetFramebufferReq) || source->width <= 0 || source->height <= 0)
    return fallback("no retained or pending IPC source frame");
  // Vulkan can scale and letterbox the source without an SDL round trip.
  // A visible desktop cursor still needs the full-output coordinate path.
  const int w = source->width, h = source->height;
  if (source->pixelOffset > source->pixels.size() ||
      source->pixels.size() - source->pixelOffset < size_t(w) * h * 4)
    return fallback("invalid source buffer size");
  // Match the full-client erase RECT suppression in PostRender.cpp. Every
  // other GDI command requires the normal compositor.
  for (const auto& cmd : candidate->commands) {
    if (cmd.type != DrawCmd::RECT || cmd.x > 0 || cmd.y > 0 ||
        int64_t(cmd.x) + cmd.w < w || int64_t(cmd.y) + cmd.h < h)
      return fallback("nontrivial GDI draw command");
  }
  bool fillsOutput = m_scaleMode == ScaleMode::Stretch;
  if (m_scaleMode == ScaleMode::Aspect)
    fillsOutput = int64_t(w) * outputHeight == int64_t(h) * outputWidth;
  if (m_scaleMode == ScaleMode::Integer)
    fillsOutput = outputWidth % w == 0 && outputHeight % h == 0 && outputWidth / w == outputHeight / h;
  if (m_scaleMode == ScaleMode::None)
    fillsOutput = w == outputWidth && h == outputHeight;
  const bool gpuLetterbox = !remoteCursor->visible &&
      (m_scaleMode == ScaleMode::Aspect ||
       (m_scaleMode == ScaleMode::Integer && w <= outputWidth && h <= outputHeight));
  if (!fillsOutput && !gpuLetterbox)
    return fallback("scale mode requires desktop cursor composition or cropping");
  if (m_pendingUpdates.size() > (pending != m_pendingUpdates.end() ? 1u : 0u))
    return fallback("pending frames for other windows");
  if (pending != m_pendingUpdates.end()) {
    if (pending->second.queuedNs)
      PR::IpcPerf::Record("parent.ipc_direct_pending_age", PerfNowNs() - pending->second.queuedNs,
                          0, pending->second.frameId);
    m_ipcFastFrame = std::move(pending->second);
    m_pendingUpdates.erase(pending);
    ++m_ipcFastFrameSeq;
    if (candidate->framebuffer && (candidate->fbWidth != w || candidate->fbHeight != h)) {
      SDL_DestroyTexture(candidate->framebuffer);
      candidate->framebuffer = nullptr;
    }
    candidate->fbWidth = w;
    candidate->fbHeight = h;
    candidate->lastRenderAbsX = area.x;
    candidate->lastRenderAbsY = area.y;
    MaybeWarnDownscaledResolution(*candidate, w, h, m_screenWidth, m_screenHeight);
  }
  if (!m_ipcFastFrameActive) {
    if (PerfReportEnabled())
      std::fprintf(stderr, "[IPCFAST] enabled hwnd=%u source=%dx%d output=%dx%d scale=%d\n",
                   candidate->handle, w, h, outputWidth, outputHeight, (int)m_scaleMode);
    LOG_INFO << "[IPC] Fullscreen direct presentation enabled hwnd=" << candidate->handle
             << " source=" << w << "x" << h << std::endl;
  }
  m_ipcFastFrameActive = true;
  m_ipcFastFallbackReason.clear();
  return true;
}

bool Desktop::ComposeCursorAtSource(uint8_t* pixels, int w, int h) {
  if (!pixels || w <= 0 || h <= 0 || m_screenWidth <= 0 || m_screenHeight <= 0) return false;
  // Where the presenter puts the frame on a desktop-sized output (the same
  // scale-mode math as VulkanPresenter::RecordBlitAndPresent). Assuming a
  // stretch put the cursor off by up to the letterbox width whenever the frame
  // was pillarboxed, so it jumped against the desktop-rendered frames.
  const int outW = m_screenWidth, outH = m_screenHeight;
  int dstX = 0, dstY = 0, dstW = outW, dstH = outH;
  switch (m_scaleMode) {
  case ScaleMode::None:
  case ScaleMode::Stretch:
    break;
  case ScaleMode::Integer: {
    const int s = std::max(1, std::min(outW / w, outH / h));
    dstW = w * s; dstH = h * s;
    dstX = (outW - dstW) / 2; dstY = (outH - dstH) / 2;
    break;
  }
  case ScaleMode::Aspect:
    dstW = outW;
    dstH = (int)(((int64_t)outW * h) / w);
    if (dstH > outH) {
      dstH = outH;
      dstW = (int)(((int64_t)outH * w) / h);
    }
    dstX = (outW - dstW) / 2; dstY = (outH - dstH) / 2;
    break;
  }
  if (dstW <= 0 || dstH <= 0) return false;
  {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!RenderCursor(nullptr, dstX, dstY)) return true;
    // Downscaling a 12x17/32x32 cursor onto a smaller source buffer drops pixels
    // and stretches the remainder back up; let the desktop compositor draw it 1:1.
    if (w < dstW || h < dstH) return false;
  }
  // Compose only the cursor at source resolution. The inverse output scale
  // keeps its hotspot and size in desktop pixels after Vulkan scales it.
  SDL_Surface* surface = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_BGRA32, pixels, w * 4);
  if (!surface) return false;
  SDL_Renderer* cursorRenderer = SDL_CreateSoftwareRenderer(surface);
  bool composed = false;
  if (cursorRenderer) {
    if (SDL_SetRenderScale(cursorRenderer, float(w) / dstW, float(h) / dstH)) {
      std::lock_guard<std::recursive_mutex> lock(m_mutex);
      RenderCursor(cursorRenderer, dstX, dstY);
      composed = SDL_FlushRenderer(cursorRenderer);
    }
    SDL_DestroyRenderer(cursorRenderer);
  }
  SDL_DestroySurface(surface);
  return composed;
}

bool Desktop::PresentIpcFastFrame(VulkanPresenter& presenter) {
  PR::IpcPerf::Scope timing("parent.ipc_direct_present");
  auto& frame = m_ipcFastFrame;
  if (!m_ipcFastFrameActive || frame.pixels.empty()) return false;
  const size_t bytes = size_t(frame.width) * frame.height * 4;
  m_ipcCursorPixels.resize(bytes);
  std::memcpy(m_ipcCursorPixels.data(), frame.pixels.data() + frame.pixelOffset, bytes);
  // A separate buffer ensures cursor movement never burns trails into the frame.
  if (!ComposeCursorAtSource(m_ipcCursorPixels.data(), frame.width, frame.height)) return false;
  // Parent overlays are rendered by Vulkan; no SDL desktop overlay is needed.
  const bool presented = presenter.PresentBGRA(m_ipcCursorPixels.data(), frame.width,
                                               frame.height, frame.width * 4, true);
  if (presented && frame.producedNs) {
    PR::IpcPerf::Record("parent.produced_to_direct_present", PerfNowNs() - frame.producedNs, bytes, frame.frameId);
  }
  if (presented && m_ipcFastFrameSeq != m_ipcPresentedSeq) {
    // First present of a new child frame. Repeats are excluded so these show
    // what the IPC presentation adds to each frame, not the age of a held image.
    m_ipcPresentedSeq = m_ipcFastFrameSeq;
    if (PerfReportEnabled() && frame.producedNs) {
      const uint64_t now = PerfNowNs();
      static PaceTracker firstPresentPace("ipc.parent_first_present");
      firstPresentPace.Mark();
      PR::IpcPerf::Record("parent.new_frame_produced_to_first_present", now - frame.producedNs, 0, frame.frameId);
      if (frame.queuedNs)
        PR::IpcPerf::Record("parent.new_frame_arrival_to_first_present", now - frame.queuedNs, 0, frame.frameId);
      if (m_ipcLastFirstPresentNs && frame.producedNs > m_ipcLastFirstProducedNs) {
        // Judder: how far the on-screen interval between consecutive new frames
        // departs from the interval at which the child produced them.
        const int64_t shown = int64_t(now - m_ipcLastFirstPresentNs);
        const int64_t made = int64_t(frame.producedNs - m_ipcLastFirstProducedNs);
        const uint64_t err = uint64_t(shown > made ? shown - made : made - shown);
        PR::IpcPerf::Record("parent.judder_shown_vs_produced_interval", err, 0, frame.frameId);
        // Child frames that reached the parent but were replaced before a present.
        if (frame.frameId > m_ipcLastFirstFrameId + 1)
          for (uint64_t i = m_ipcLastFirstFrameId + 1; i < frame.frameId; ++i)
            PR::IpcPerf::Record("parent.frame_never_presented", 0);
        // Presents the previous frame was held for (1 = shown once).
        PR::IpcPerf::Record("parent.presents_per_frame", uint64_t(m_ipcPresentsOfCurrent) * 1000000ULL);
        std::fprintf(stderr, "[IPCFRAME] id=%llu made_gap_ms=%.2f shown_gap_ms=%.2f age_ms=%.2f wait_ms=%.2f prev_presents=%u\n",
                     (unsigned long long)frame.frameId, made / 1e6, shown / 1e6,
                     (now - frame.producedNs) / 1e6,
                     frame.queuedNs ? (now - frame.queuedNs) / 1e6 : -1.0, m_ipcPresentsOfCurrent);
      }
      m_ipcLastFirstPresentNs = now;
      m_ipcLastFirstProducedNs = frame.producedNs;
      m_ipcLastFirstFrameId = frame.frameId;
    }
    m_ipcPresentsOfCurrent = 0;
  }
  if (presented) ++m_ipcPresentsOfCurrent;
  return presented;
}

void Desktop::ProcessFramebufferQueue(SDL_Renderer* renderer) {
  if (m_isRemote || !renderer) return;

  std::unordered_map<uint32_t, FramebufferUpdate> updates;
  {
      std::lock_guard<std::mutex> qlock(m_queueMutex);
      if (m_pendingUpdates.empty()) return;
      updates = std::move(m_pendingUpdates);
  }
  
  for (auto& pair : updates) {
    FramebufferUpdate& update = pair.second;
    if (update.width <= 0 || update.height <= 0 || update.pixels.empty()) {
      LOG_ERROR << "[Desktop] ProcessFramebufferQueue skipping bad update hwnd="
                << update.windowHandle << " size=" << update.width << "x" << update.height
                << " bytes=" << update.pixels.size() << std::endl;
      continue;
    }
    
    static PaceTracker uploadPace("ipc.parent_upload");
    uploadPace.Mark();
    if (update.queuedNs) PR::IpcPerf::Record("parent.pending_age", PerfNowNs() - update.queuedNs, 0, update.frameId);
    PR::IpcPerf::Scope uploadTiming("parent.lock_and_upload");
    // Now we're on the main thread, safe to create/update SDL textures
    std::lock_guard<std::recursive_mutex> winLock(m_mutex);
    VirtualWindow *win = GetWindow(update.windowHandle);
    if (!win) continue;

    const bool isDirectDrawWindow =
        (update.windowHandle == GetDirectDrawWindowHandle() &&
         GetDirectDrawWindowHandle() != 0);
    
    // Destroy old texture if dimensions changed
    if (win->framebuffer && (win->fbWidth != update.width || win->fbHeight != update.height)) {
      SDL_DestroyTexture(win->framebuffer);
      win->framebuffer = nullptr;
    }

    // Create new texture if needed (only on first frame or size change)
    if (!win->framebuffer) {
      win->framebuffer = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRA32,
                                            SDL_TEXTUREACCESS_STREAMING,
                                            update.width, update.height);
      if (!win->framebuffer) {
        LOG_ERROR << "[Desktop] Failed to create framebuffer texture: " << SDL_GetError() << std::endl;
      } else if (isDirectDrawWindow) {
        SDL_SetTextureBlendMode(win->framebuffer, SDL_BLENDMODE_NONE);
      }
    }
    
    // Update texture with pixel data
    if (win->framebuffer) {
      if (!SDL_UpdateTexture(win->framebuffer, nullptr, update.pixels.data() + update.pixelOffset, update.width * 4)) {
        LOG_ERROR << "[Desktop] SDL_UpdateTexture failed hwnd=" << update.windowHandle
                  << " size=" << update.width << "x" << update.height
                  << " err=" << SDL_GetError() << std::endl;
      }
    }
    
    if (update.producedNs) PR::IpcPerf::Record("parent.produced_to_upload", PerfNowNs() - update.producedNs, 0, update.frameId);
    win->fbWidth = update.width;
    win->fbHeight = update.height;
    MaybeWarnDownscaledResolution(*win, update.width, update.height, m_screenWidth, m_screenHeight);
  }
}

void Desktop::BitBltToFramebuffer(uint32_t handle, int x, int y, int w, int h,
                                  const uint8_t *pixels, int srcW) {
  // Queue into the pending-update mechanism so that SDL_UpdateTexture is only
  // called on the main (renderer) thread inside ProcessFramebufferQueue.
  // Calling SDL_UpdateTexture directly from the guest thread is not safe and
  // causes the main thread to block on m_mutex, making the window go "not responding".

  // First, read the current framebuffer size so we know what we're blitting into.
  int fbW = 0, fbH = 0;
  {
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    VirtualWindow *win = GetWindow(handle);
    if (!win) return;
    fbW = win->fbWidth  > 0 ? win->fbWidth  : (win->rect.w > 0 ? win->rect.w : w);
    fbH = win->fbHeight > 0 ? win->fbHeight : (win->rect.h > 0 ? win->rect.h : h);
  }

  std::lock_guard<std::mutex> qlock(m_queueMutex);
  auto& update = m_pendingUpdates[handle];
  update.producedNs = update.frameId = update.queuedNs = 0;

  // Initialise or grow the pending buffer if needed.
  if (update.width != fbW || update.height != fbH || update.pixels.empty()) {
    update.windowHandle = handle;
    update.width  = fbW;
    update.height = fbH;
    update.pixelOffset = 0;
    update.pixels.assign((size_t)fbW * fbH * 4, 0);
  }

  // Paint the dirty rectangle into the pending buffer.
  int pitch = srcW * 4;
  for (int row = 0; row < h; row++) {
    int dstY = y + row;
    if (dstY < 0 || dstY >= fbH) continue;
    const uint8_t* src = pixels + row * pitch;
    int srcX = 0;
    int dstX = x;
    int copyW = w;
    if (dstX < 0) {
      srcX = -dstX;
      copyW += dstX;
      dstX = 0;
    }
    if (dstX + copyW > fbW) copyW = fbW - dstX;
    if (copyW <= 0) continue;

    uint8_t* dst = update.pixels.data() + update.pixelOffset + ((size_t)dstY * fbW + (size_t)dstX) * 4;
    std::memcpy(dst, src + (size_t)srcX * 4, (size_t)copyW * 4);
  }
}
} // namespace User32
