// Top-level window frame, Windows Classic theme (XP). Geometry from
// NonClientLayout / CaptionButtonRects (Common/ClassicNonClient.h), so what is
// drawn matches GetClientRect, AdjustWindowRectEx and hit-testing.
const NcLayout ncDraw = NonClientLayout(win, true);
const bool hasCaption = ncDraw.caption;
const bool hasBorder = ncDraw.frame > 0;
int frameAbsX = absX;
int frameAbsY = absY;
int frameW = win.rect.w;
int frameH = win.rect.h;

// Classic system colours.
const SDL_Color kFace = {192, 192, 192, 255}, kLight = {192, 192, 192, 255}, kHilight = {255, 255, 255, 255};
const SDL_Color kShadow = {128, 128, 128, 255}, kDkShadow = {64, 64, 64, 255}, kFrameLine = {0, 0, 0, 255};
auto hline = [&](int x, int y, int w, SDL_Color c) {
    SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, 255);
    SDL_Rect r = {x, y, w, 1};
    SDL_RenderFillRect(renderer, &r);
};
auto vline = [&](int x, int y, int h, SDL_Color c) {
    SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, 255);
    SDL_Rect r = {x, y, 1, h};
    SDL_RenderFillRect(renderer, &r);
};
// A 1 px rectangle outline: top/left in `tl`, bottom/right in `br`.
auto edge = [&](int x, int y, int w, int h, SDL_Color tl, SDL_Color br) {
    if (w <= 0 || h <= 0) return;
    hline(x, y, w, tl);
    vline(x, y, h, tl);
    hline(x, y + h - 1, w, br);
    vline(x + w - 1, y, h, br);
};

if ((!win.fullscreen || win.hostFullscreenOverride) && win.ncCustom)
{
    SDL_Rect winClip = {frameAbsX, frameAbsY, frameW, frameH};
    SDL_SetRenderClipRect(renderer, &winClip);
    RenderGdiSurface(renderer, win.ncCommands, win.ncGdiAccum, win.ncGdiAccumW, win.ncGdiAccumH,
                     win.ncGdiAccumDirty, win.ncGdiBmpCache, win.ncGdiBmpCacheW, win.ncGdiBmpCacheH,
                     frameAbsX, frameAbsY, 1.0f, 1.0f, 0, false, frameW, frameH);
    SDL_SetRenderClipRect(renderer, nullptr);
}
else if (!win.fullscreen && hasBorder)
{
    int x = frameAbsX, y = frameAbsY, w = frameW, h = frameH;
    const uint32_t st = win.style;
    const uint32_t ex = win.extStyle;
    const bool staticEdgeOnly = (ex & (ClassicNc::kWsExStaticEdge | ClassicNc::kWsExDlgModalFrame)) == ClassicNc::kWsExStaticEdge &&
                                !(st & (ClassicNc::kWsThickFrame | ClassicNc::kWsDlgFrame));
    const bool raisedEdge = !staticEdgeOnly && ((ex & ClassicNc::kWsExDlgModalFrame) || (st & (ClassicNc::kWsThickFrame | ClassicNc::kWsDlgFrame)));
    if (staticEdgeOnly) {
        edge(x, y, w, h, kShadow, kHilight); // thin sunken edge
        x++; y++; w -= 2; h -= 2;
    } else if (raisedEdge) {
        edge(x, y, w, h, kLight, kDkShadow);      // EDGE_RAISED, outer
        edge(x + 1, y + 1, w - 2, h - 2, kHilight, kShadow); // inner
        x += 2; y += 2; w -= 4; h -= 4;
    }
    if (st & ClassicNc::kWsThickFrame) {
        for (int i = 0; i < ClassicNc::kBorderWidth; i++) { // sizing border (COLOR_ACTIVEBORDER)
            edge(x, y, w, h, kFace, kFace);
            x++; y++; w -= 2; h -= 2;
        }
    }
    if ((st & (ClassicNc::kWsBorder | ClassicNc::kWsDlgFrame)) || (ex & ClassicNc::kWsExDlgModalFrame)) {
        // The dialog frame's last line is face colour; a plain ClassicNc::kWsBorder is a black line.
        const bool plainBorder = (st & ClassicNc::kWsBorder) && !(st & ClassicNc::kWsDlgFrame) && !raisedEdge;
        edge(x, y, w, h, plainBorder ? kFrameLine : kFace, plainBorder ? kFrameLine : kFace);
    }

    if (hasCaption)
    {
    // Caption bar: Classic active title gradient (10,36,106) -> (166,202,240),
    // then the 1 px face-coloured line that completes SM_CYCAPTION.
    const int capX = frameAbsX + ncDraw.frame;
    const int capY = frameAbsY + ncDraw.captionTop;
    const int capW = frameW - 2 * ncDraw.frame;
    const int capH = ncDraw.captionHeight;
    for (int i = 0; i < capW; i++)
    {
        const float t = capW > 1 ? (float)i / (capW - 1) : 0.0f;
        SDL_SetRenderDrawColor(renderer, (Uint8)(10 + t * (166 - 10)), (Uint8)(36 + t * (202 - 36)),
                               (Uint8)(106 + t * (240 - 106)), 255);
        SDL_Rect line = {capX + i, capY, 1, capH};
        SDL_RenderFillRect(renderer, &line);
    }
    hline(capX, capY + capH, capW, kFace);

    auto draw3DButton = [&](const SDL_Rect& b)
    {
        // DFCS_CAPTION button: face fill, raised edge (outer light/dkshadow, inner hilight/shadow).
        SDL_SetRenderDrawColor(renderer, kFace.r, kFace.g, kFace.b, 255);
        SDL_RenderFillRect(renderer, &b);
        edge(b.x, b.y, b.w, b.h, kHilight, kDkShadow);
        edge(b.x + 1, b.y + 1, b.w - 2, b.h - 2, kLight, kShadow);
    };
    SDL_Rect closeR, maxR, minR;
    CaptionButtonRects(win, closeR, maxR, minR);
    int btnX = capX + capW; // left edge of the button group, for the title's right limit
    auto toAbs = [&](SDL_Rect r) { r.x += frameAbsX; r.y += frameAbsY; return r; };
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    if (closeR.w > 0)
    {
        const SDL_Rect b = toAbs(closeR);
        draw3DButton(b);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        const int gx = b.x + (b.w - 8) / 2, gy = b.y + (b.h - 7) / 2;
        for (int k = 0; k <= 1; k++)
        { // the "x" glyph, two pixels thick
            SDL_RenderLine(renderer, gx + k, gy, gx + 6 + k, gy + 6);
            SDL_RenderLine(renderer, gx + 6 + k, gy, gx + k, gy + 6);
        }
        btnX = b.x;
    }
    if (maxR.w > 0)
    {
        const SDL_Rect b = toAbs(maxR);
        draw3DButton(b);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_Rect box = {b.x + (b.w - 9) / 2, b.y + (b.h - 9) / 2, 9, 9};
        SDL_RenderRect(renderer, &box);
        SDL_RenderLine(renderer, box.x, box.y + 1, box.x + box.w - 1, box.y + 1);
        btnX = b.x;
    }
    if (minR.w > 0)
    {
        const SDL_Rect b = toAbs(minR);
        draw3DButton(b);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_Rect bar = {b.x + (b.w - 6) / 2 - 1, b.y + b.h - 5, 6, 2};
        SDL_RenderFillRect(renderer, &bar);
        btnX = b.x;
    }

// Title icon + text
    int titleTextX = frameAbsX + ncDraw.frame + 2;
    uint32_t captionIconHandle = 0;
    if (win.windowIconSmall != 0)
    {
        captionIconHandle = win.windowIconSmall;
    }
    else if (win.windowIconBig != 0)
    {
        captionIconHandle = win.windowIconBig;
    }
    else
    {
        // Fallback to class icons for apps that rely on class registration only.
        captionIconHandle = GetClassSmallIconForWindow(win.handle);
        if (captionIconHandle == 0)
        {
            captionIconHandle = GetClassIconForWindow(win.handle);
        }
    }

    if (captionIconHandle != 0 && (win.style & ClassicNc::kWsSysMenu) && !ncDraw.smallCaption &&
        !(win.extStyle & ClassicNc::kWsExDlgModalFrame))
    {
        const Gdi32::GdiBitmap *bmp = Gdi32::GetGdiBitmap(captionIconHandle);
        if (bmp && !bmp->pixels.empty() && bmp->width > 0 && bmp->height > 0)
        {
            auto it = m_bitmapTextures.find(captionIconHandle);
            if (it == m_bitmapTextures.end())
            {
                SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, bmp->width, bmp->height);
                if (tex)
                {
                    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                    SDL_UpdateTexture(tex, nullptr, bmp->pixels.data(), bmp->width * 4);
                    m_bitmapTextures[captionIconHandle] = {tex, bmp->width, bmp->height};
                    it = m_bitmapTextures.find(captionIconHandle);
                }
            }

            if (it != m_bitmapTextures.end())
            {
                int dstW = 16;
                int dstH = 16;
                int iconX = frameAbsX + ncDraw.frame + 1;
                int iconY = frameAbsY + ncDraw.captionTop + (ncDraw.captionHeight - 16) / 2;
                SDL_Rect dstRect = {iconX, iconY, dstW, dstH};
                SDL_RenderTexture(renderer, it->second.texture, nullptr, &dstRect);
                titleTextX = iconX + dstW + 2;
            }
        }
    }

    // The text ends 2px before the leftmost caption button; a longer title is
    // cut at a character boundary and ends in "..." (DrawCaption's DT_END_ELLIPSIS).
    const int titleTextRight = btnX - 2;
    if (s_font && !win.title.empty() && titleTextRight > titleTextX)
    {
        SDL_Color white = {255, 255, 255, 255};
        std::string titleSafe = SanitizeForTTF(win.title);
        const int titleAvail = titleTextRight - titleTextX;
        auto textWidth = [&](const std::string &s)
        {
            int w = 0, h = 0;
            return TTF_GetStringSize(s_font, s.c_str(), 0, &w, &h) ? w : 0;
        };
        if (textWidth(titleSafe) > titleAvail)
        {
            // Longest prefix (whole UTF-8 characters) that still fits with "...".
            size_t lo = 0, hi = titleSafe.size();
            auto charStart = [&](size_t n)
            {
                while (n > 0 && n < titleSafe.size() && ((uint8_t)titleSafe[n] & 0xC0) == 0x80)
                    --n;
                return n;
            };
            while (lo < hi)
            {
                size_t mid = charStart((lo + hi + 1) / 2);
                if (mid <= lo)
                {
                    // No character boundary between lo and hi: try the next one up.
                    size_t next = lo + 1;
                    while (next < hi && ((uint8_t)titleSafe[next] & 0xC0) == 0x80)
                        ++next;
                    mid = next;
                }
                if (textWidth(titleSafe.substr(0, mid) + "...") <= titleAvail)
                    lo = mid;
                else
                    hi = mid - 1;
            }
            titleSafe = titleSafe.substr(0, charStart(lo)) + "...";
        }
        const float uiScale = EffectiveGdiScale(win);
        TTF_Font *uiFont = GetScaledUiFont(uiScale);
        SDL_Surface *textSurf = TTF_RenderText_Blended(uiFont, titleSafe.c_str(), 0, white);
        if (textSurf)
        {
            SDL_Texture *textTex = SDL_CreateTextureFromSurface(renderer, textSurf);
            if (textTex)
            {
                SDL_SetTextureBlendMode(textTex, SDL_BLENDMODE_BLEND);
                const float drawW = std::min((float)textSurf->w / uiScale, (float)titleAvail);
                const float drawH = (float)textSurf->h / uiScale;
                const int srcW = std::min(textSurf->w, (int)lroundf((float)titleAvail * uiScale));
                SDL_FRect srcRect = {0, 0, (float)srcW, (float)textSurf->h};
                SDL_FRect textRect = {(float)titleTextX,
                                      (float)frameAbsY + (float)ncDraw.captionTop + ((float)ncDraw.captionHeight - drawH) * 0.5f,
                                      drawW, drawH};
                SDL_RenderTexture(renderer, textTex, &srcRect, &textRect);
                SDL_DestroyTexture(textTex);
            }
            SDL_DestroySurface(textSurf);
        }
    }
    } // hasCaption
    // WS_EX_CLIENTEDGE: the 2 px sunken edge around the client area.
    if (win.extStyle & ClassicNc::kWsExClientEdge)
    {
        const int cx = frameAbsX + ncDraw.client.left - ClassicNc::kCxEdge;
        const int cy = frameAbsY + ncDraw.client.top - ClassicNc::kCxEdge;
        const int cw = frameW - ncDraw.client.left - ncDraw.client.right + 2 * ClassicNc::kCxEdge;
        const int ch = frameH - ncDraw.client.top - ncDraw.client.bottom + 2 * ClassicNc::kCxEdge;
        edge(cx, cy, cw, ch, kShadow, kHilight);
        edge(cx + 1, cy + 1, cw - 2, ch - 2, kDkShadow, kLight);
    }
}
