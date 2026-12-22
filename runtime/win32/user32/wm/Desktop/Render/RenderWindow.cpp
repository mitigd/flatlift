// Description: Orchestrator — includes Window/ sub-files via #include at exact cut points.
#include "user32_internal.hpp"
#include "../TreeView.h"
#include "../ListView.h"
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
void Desktop::RenderGdiSurface(SDL_Renderer *renderer, const std::vector<DrawCmd> &commands,
                               const std::vector<uint8_t> &gdiAccum, int gdiAccumW, int gdiAccumH,
                               bool &gdiAccumDirty, SDL_Texture *&gdiBmpCache,
                               int &gdiBmpCacheW, int &gdiBmpCacheH,
                               int originX, int originY, float scaleX, float scaleY,
                               int vertOff, bool useFramebufferLayer,
                               int guestClientW, int guestClientH) {
  int curY = originY;
  auto renderCmd = [&](const DrawCmd &cmd) {
    if (useFramebufferLayer &&
        cmd.type == DrawCmd::RECT &&
        cmd.x <= 0 && cmd.y <= 0) {
      const int tol = 8;
      const bool coversClient = (guestClientW > 0 && guestClientH > 0 &&
                                 cmd.x + cmd.w >= guestClientW - tol &&
                                 cmd.y + cmd.h >= guestClientH - tol);
      if (coversClient) return;
    }
    if (cmd.type == DrawCmd::TEXT) {
      TTF_Font *textFont = FontForGdiHeight(cmd.fontHeight);
      if (textFont) {
        uint8_t r = (cmd.color) & 0xFF;
        uint8_t g = (cmd.color >> 8) & 0xFF;
        uint8_t b = (cmd.color >> 16) & 0xFF;
        SDL_Color textColor = {r, g, b, 255};
        std::string text = AnsiToUtf8ForTTF(cmd.text);
        std::vector<std::string> lines;
        size_t pos = 0, found = 0;
        while ((found = text.find('\n', pos)) != std::string::npos) {
          std::string line = text.substr(pos, found - pos);
          if (!line.empty() && line.back() == '\r') line.pop_back();
          lines.push_back(line);
          pos = found + 1;
        }
        std::string line = text.substr(pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        int scaledX = originX + (int)(cmd.x * scaleX);
        int scaledY = curY + (int)(cmd.y * scaleY);
        int lineHeight = TTF_GetFontHeight(textFont);
        for (size_t lineIdx = 0; lineIdx < lines.size(); lineIdx++) {
          SDL_Surface *textSurf = TTF_RenderText_Blended(textFont, lines[lineIdx].c_str(), 0, textColor);
          if (textSurf) {
            SDL_Texture *textTex = SDL_CreateTextureFromSurface(renderer, textSurf);
            if (textTex) {
              SDL_SetTextureBlendMode(textTex, SDL_BLENDMODE_BLEND);
              SDL_Rect textRect = {scaledX, scaledY + (int)(lineIdx * lineHeight), textSurf->w, textSurf->h};
              SDL_RenderTexture(renderer, textTex, nullptr, &textRect);
              SDL_DestroyTexture(textTex);
            }
            SDL_DestroySurface(textSurf);
          }
        }
      }
    } else if (cmd.type == DrawCmd::TEXT_WRAPPED) {
      TTF_Font *wrapFont = FontForGdiHeight(cmd.fontHeight);
      if (wrapFont && cmd.w > 0) {
        uint8_t r = (cmd.color) & 0xFF;
        uint8_t g = (cmd.color >> 8) & 0xFF;
        uint8_t b = (cmd.color >> 16) & 0xFF;
        SDL_Color textColor = {r, g, b, 255};
        SDL_Surface *textSurf =
            TTF_RenderText_Blended_Wrapped(wrapFont, AnsiToUtf8ForTTF(cmd.text).c_str(), 0, textColor, cmd.w);
        if (textSurf) {
          SDL_Texture *textTex = SDL_CreateTextureFromSurface(renderer, textSurf);
          if (textTex) {
            SDL_SetTextureBlendMode(textTex, SDL_BLENDMODE_BLEND);
            int scaledX = originX + (int)(cmd.x * scaleX);
            int scaledY = curY + (int)(cmd.y * scaleY);
            SDL_Rect textRect = {scaledX, scaledY, textSurf->w, textSurf->h};
            SDL_RenderTexture(renderer, textTex, nullptr, &textRect);
            SDL_DestroyTexture(textTex);
          }
          SDL_DestroySurface(textSurf);
        }
      }
    } else if (cmd.type == DrawCmd::RECT) {
      uint8_t r = (cmd.color) & 0xFF;
      uint8_t g = (cmd.color >> 8) & 0xFF;
      uint8_t b = (cmd.color >> 16) & 0xFF;
      SDL_SetRenderDrawColor(renderer, r, g, b, 255);
      int scaledX = originX + (int)(cmd.x * scaleX);
      int scaledY = curY + (int)(cmd.y * scaleY);
      int scaledW = (int)(cmd.w * scaleX);
      int scaledH = (int)(cmd.h * scaleY);
      SDL_Rect rect = {scaledX, scaledY, scaledW, scaledH};
      SDL_RenderFillRect(renderer, &rect);
    } else if (cmd.type == DrawCmd::BITMAP && !cmd.bitmapData.empty()) {
      int scaledX = originX + (int)(cmd.x * scaleX);
      int scaledY = curY + (int)(cmd.y * scaleY);
      int scaledW = (int)(cmd.w * scaleX);
      int scaledH = (int)(cmd.h * scaleY);
      SDL_Texture *bmpTex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRA32,
                                              SDL_TEXTUREACCESS_STATIC,
                                              cmd.bitmapWidth, cmd.bitmapHeight);
      if (bmpTex) {
        SDL_UpdateTexture(bmpTex, nullptr, cmd.bitmapData.data(), cmd.bitmapWidth * 4);
        if (cmd.overlay) SDL_SetTextureBlendMode(bmpTex, SDL_BLENDMODE_BLEND);
        SDL_Rect srcRect = {0, 0, cmd.bitmapWidth, cmd.bitmapHeight};
        SDL_Rect dstRect = {scaledX, scaledY, scaledW, scaledH};
        SDL_RenderTexture(renderer, bmpTex, &srcRect, &dstRect);
        SDL_DestroyTexture(bmpTex);
      }
    } else if (cmd.type == DrawCmd::LINE) {
      uint8_t r = (cmd.color) & 0xFF;
      uint8_t g = (cmd.color >> 8) & 0xFF;
      uint8_t b = (cmd.color >> 16) & 0xFF;
      SDL_SetRenderDrawColor(renderer, r, g, b, 255);
      int scaledX1 = originX + (int)(cmd.x * scaleX);
      int scaledY1 = curY + (int)(cmd.y * scaleY);
      int scaledX2 = originX + (int)(cmd.w * scaleX);
      int scaledY2 = curY + (int)(cmd.h * scaleY);
      SDL_RenderLine(renderer, scaledX1, scaledY1, scaledX2, scaledY2);
    }
  };

  auto isTextCmd = [](const DrawCmd &cmd) {
    return cmd.type == DrawCmd::TEXT || cmd.type == DrawCmd::TEXT_WRAPPED;
  };
  for (const auto &cmd : commands)
    if (!isTextCmd(cmd)) renderCmd(cmd);

  const int textOriginY = curY;
  if (!gdiAccum.empty() && gdiAccumW > 0 && gdiAccumH > 0) {
    bool needUpload = gdiAccumDirty;
    if (!gdiBmpCache || gdiBmpCacheW != gdiAccumW || gdiBmpCacheH != gdiAccumH) {
      if (gdiBmpCache) SDL_DestroyTexture(gdiBmpCache);
      gdiBmpCache = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRA32,
                                      SDL_TEXTUREACCESS_STREAMING, gdiAccumW, gdiAccumH);
      gdiBmpCacheW = gdiAccumW;
      gdiBmpCacheH = gdiAccumH;
      needUpload = true;
      if (gdiBmpCache) SDL_SetTextureBlendMode(gdiBmpCache, SDL_BLENDMODE_BLEND);
    }
    if (gdiBmpCache) {
      if (needUpload) {
        SDL_UpdateTexture(gdiBmpCache, nullptr, gdiAccum.data(), gdiAccumW * 4);
        gdiAccumDirty = false;
      }
      int dstW = (int)(gdiAccumW * scaleX);
      int dstH = (int)(gdiAccumH * scaleY);
      if (vertOff < 0) dstH -= vertOff;
      if (vertOff > 0) { curY += vertOff; dstH -= vertOff; }
      SDL_Rect dstRect = {originX, curY, dstW, dstH};
      SDL_RenderTexture(renderer, gdiBmpCache, nullptr, &dstRect);
    }
  }

  curY = textOriginY;
  for (const auto &cmd : commands)
    if (isTextCmd(cmd)) renderCmd(cmd);
}

void Desktop::RenderWindow(SDL_Renderer *renderer, VirtualWindow &win, int absX, int absY) {
  win.lastRenderAbsX = absX;
  win.lastRenderAbsY = absY;
  const bool useFramebufferLayer = (win.framebuffer != nullptr &&
                                    win.handle == GetDirectDrawWindowHandle() &&
                                    GetDirectDrawWindowHandle() != 0);

  if (win.parentHandle == 0) {
#include "Window/TopLevelChrome.cpp"
#include "Window/TopLevelClient.cpp"
  } else {
#include "Window/ChildControls.cpp"
#include "Window/ChildDetails.cpp"
  }

#include "Window/PostRender.cpp"
}
} // namespace User32
