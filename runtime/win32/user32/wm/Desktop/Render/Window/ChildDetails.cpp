// Clipping for child window content – always intersect with the current (parent's)
// clip rect so that child windows can never paint outside their parent's bounds.
// Without this, children of a 0-sized/minimum-clamped parent (e.g. a hidden toolbar
// forced to 5×5) would override the parent clip and appear on screen.
SDL_Rect childArea = {absX, absY, win.rect.w, win.rect.h};
if (SDL_RenderClipEnabled(renderer))
{
    SDL_Rect parentClip;
    SDL_GetRenderClipRect(renderer, &parentClip);
    int iL = std::max(childArea.x, parentClip.x);
    int iT = std::max(childArea.y, parentClip.y);
    int iR = std::min(childArea.x + childArea.w, parentClip.x + parentClip.w);
    int iB = std::min(childArea.y + childArea.h, parentClip.y + parentClip.h);
    childArea.x = iL;
    childArea.y = iT;
    childArea.w = std::max(0, iR - iL);
    childArea.h = std::max(0, iB - iT);
}
// For Static text labels (non-GroupBox), keep the parent clip rect rather than
// clipping strictly to the control bounds.  Font glyphs are often 1-2px taller
// than the declared control height, and real Windows never clips them at the
// pixel-exact control edge.  GroupBoxes, interactive controls, etc. still clip.
if (!isStatic || isGroupBox)
{
    SDL_SetRenderClipRect(renderer, &childArea);
}

// Text (only if no image is set)
bool hasImage = (win.imageType != 0 && win.imageHandle != 0);

// Check if it's a Static control with SS_ICON (style & 0x3 == 0x3) or SS_BITMAP (0xE)
// If so, we should treat the title as a resource ID and NOT draw it as text.
// Even if imageHandle isn't set yet (maybe loading failed or not set yet),
// we shouldn't show "atom:123" to the user.
bool jsStaticIconOrBitmap = isStatic && ((win.style & 0xF) == 0x3 || (win.style & 0xF) == 0xE);

// A control whose own window procedure paints it (a superclass that never passes
// WM_PAINT to the built-in procedure) shows only what it drew.
if (s_font && !win.title.empty() && !isComboBox && !win.guestPaintsContent && (win.gdiAccum.empty() || isStatic || isGroupBox || isEdit || isPushButton || isCheckBox || isRadio || isListBox) && !hasImage && !jsStaticIconOrBitmap && !isStatusBar && !isToolbar && !isTreeView && !isListView)
{
    // The parent's WM_CTLCOLORSTATIC text color, when the static procedure asked for it.
    SDL_Color black = {0, 0, 0, 255};
    if (win.ctlColorSet)
        black = {(Uint8)(win.ctlTextColor & 0xFF), (Uint8)((win.ctlTextColor >> 8) & 0xFF),
                 (Uint8)((win.ctlTextColor >> 16) & 0xFF), 255};
    SDL_Surface *textSurf = nullptr;
    const std::string& titleText = win.title; // ANSI; the Control* helpers sanitize

    if (isStatic || isGroupBox)
    {
        // Strip mnemonics from static control text
        std::string staticText = StripMnemonics(titleText);
        // Wrapped rendering for potentially long text or labels
        int wrapWidth = std::max(50, win.rect.w - 4); // Ensure minimum wrap width
        textSurf = ControlRenderTextWrapped(win, staticText, black, wrapWidth);
        if (!textSurf && !staticText.empty())
        {
            LOG_INFO << "[Desktop] TTF_RenderText_Blended_Wrapped failed for Static text: '" << staticText.substr(0, 50) << "' wrapWidth=" << wrapWidth << " error=" << SDL_GetError() << std::endl;
        }
    }
    else if (isEdit)
    {
        // EDIT controls: handle multi-line text with explicit newlines
        // First, strip all \r characters
        std::string text = titleText;
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());

        // Split on newlines and render each line separately
        std::vector<std::string> lines;
        size_t pos = 0;
        size_t found = 0;

        while ((found = text.find('\n', pos)) != std::string::npos)
        {
            std::string line = text.substr(pos, found - pos);
            lines.push_back(line);
            pos = found + 1;
        }
        std::string line = text.substr(pos);
        lines.push_back(line);

        // Create a surface large enough for all lines
        int lineHeight = ControlLineSkip(win);
        const SDL_Color editColor = win.enabled ? black : SDL_Color{128, 128, 128, 255};
        int maxWidth = 0;
        std::vector<SDL_Surface *> lineSurfaces;
        std::vector<int> lineOffsets;
        int totalHeight = 0;

        // ES_MULTILINE without ES_AUTOHSCROLL/WS_HSCROLL word-wraps at the control width
        // (license and readme boxes). Only the visible rows are rendered.
        const bool multiline = (win.style & 0x0004) != 0;
        const bool wrap = multiline && (win.style & 0x0080) == 0 && (win.style & 0x00100000) == 0;
        const int wrapWidth = std::max(16, win.rect.w - 8 - ((win.style & 0x00200000) ? 16 : 0)); // minus WS_VSCROLL bar

        for (const auto &l : lines)
        {
            if (multiline && totalHeight > win.rect.h)
                break;
            SDL_Surface *lineSurf = nullptr;
            if (wrap && !l.empty())
                lineSurf = ControlRenderTextWrapped(win, l, editColor, wrapWidth);
            else
                lineSurf = ControlRenderText(win, l, editColor);
            lineSurfaces.push_back(lineSurf);
            lineOffsets.push_back(totalHeight);
            totalHeight += lineSurf ? std::max(lineSurf->h, lineHeight) : lineHeight;
            if (lineSurf && lineSurf->w > maxWidth)
            {
                maxWidth = lineSurf->w;
            }
        }

        if (!lineSurfaces.empty() && maxWidth > 0)
        {
            // Create combined surface
            textSurf = SDL_CreateSurface(maxWidth, totalHeight, SDL_PIXELFORMAT_RGBA8888);
            if (textSurf)
            {
                SDL_FillSurfaceRect(textSurf, nullptr, (win.enabled ? SDL_MapSurfaceRGB(textSurf, 255, 255, 255) : SDL_MapSurfaceRGB(textSurf, 192, 192, 192)));

                for (size_t i = 0; i < lineSurfaces.size(); i++)
                {
                    if (lineSurfaces[i])
                    {
                        SDL_Rect destRect = {0, lineOffsets[i], lineSurfaces[i]->w, lineSurfaces[i]->h};
                        SDL_BlitSurface(lineSurfaces[i], nullptr, textSurf, &destRect);
                    }
                }
            }
        }

        for (auto surf : lineSurfaces)
        {
            if (surf)
                SDL_DestroySurface(surf);
        }
    }
    else if (isPushButton)
    {
        // Strip mnemonic prefixes from button text
        std::string buttonText = StripMnemonics(titleText);
        SDL_Color textColor = win.enabled ? black : SDL_Color{128, 128, 128, 255};
        textSurf = ControlRenderText(win, buttonText, textColor);
        if (!textSurf && !buttonText.empty())
            LOG_INFO << "[Desktop] TTF_RenderText_Blended FAILED for button '" << buttonText << "' err=" << SDL_GetError() << std::endl;
    }
    else if (isCheckBox || isRadio)
    {
        // For checkboxes and radio buttons, strip mnemonics
        std::string checkboxText = StripMnemonics(titleText);
        SDL_Color textColor = win.enabled ? black : SDL_Color{128, 128, 128, 255};
        textSurf = ControlRenderText(win, checkboxText, textColor);
    }
    else if (win.style & 0x00C00000)
    { // WS_CAPTION
        // Generic window with a caption: render title
        textSurf = ControlRenderText(win, titleText, black);
    }
    else
    {
        // Generic window without caption: don't render title text in client area
        textSurf = nullptr;
    }

    if (textSurf)
    {
        SDL_Texture *textTex = SDL_CreateTextureFromSurface(renderer, textSurf);
        if (!textTex)
            LOG_INFO << "[Desktop] CreateTextureFromSurface FAILED hwnd=" << win.handle << " err=" << SDL_GetError() << std::endl;
        if (textTex)
        {
            SDL_SetTextureBlendMode(textTex, SDL_BLENDMODE_BLEND);
            int textX, textY;
            if (isGroupBox)
            {
                textX = absX + 10;
                textY = absY;
                // Clear background behind groupbox title
                SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255); // Match parent window gray
                SDL_Rect titleBg = {textX - 2, textY, textSurf->w + 4, textSurf->h};
                SDL_RenderFillRect(renderer, &titleBg);
            }
            else if (isEdit || isStatic || isListBox || isComboBox)
            {
                textX = absX + 4; // 2-pixel border + 2-pixel padding
                if (isStatic)
                {
                    // Vertically center single-line text; top-align multi-line wrapped text.
                    // This prevents font glyphs from being cut off in thin label controls.
                    int ls = ControlLineSkip(win);
                    if (ls <= 0)
                        ls = 16;
                    if (textSurf->h <= ls)
                    {
                        // Single-line: center in the control height
                        textY = absY + std::max(0, (win.rect.h - textSurf->h) / 2);
                    }
                    else
                    {
                        // Multi-line: minimal top padding
                        textY = absY + 2;
                    }
                }
                else
                {
                    textY = absY + 4;
                }
            }
            else if (isCheckBox || isRadio)
            {
                // Text positioned to the right of checkbox/radio box
                textX = absX + 20; // 3 pixels left margin + 12 pixels checkbox + 5 pixels gap
                textY = absY + (win.rect.h - textSurf->h) / 2;
            }
            else
            {
                textX = absX + (win.rect.w - textSurf->w) / 2;
                textY = absY + (win.rect.h - textSurf->h) / 2;
            }

            if (isEdit || isComboBox)
            {
                // Clip text to control bounds
                int limitW = win.rect.w - (isComboBox ? 22 : 8); // Account for dropdown button in ComboBox
                int clipH = isComboBox ? 18 : win.rect.h - 8;
                SDL_Rect clipRect = {absX + 4, absY + 4, limitW, clipH};
                SDL_SetRenderClipRect(renderer, &clipRect);

                if (textSurf->w > limitW && !(isEdit && (win.style & 0x0004)))
                {
                    // Text overflows: shift left so end of text is visible (simple scrolling behavior)
                    textX = absX + 4 - (textSurf->w - limitW);
                }

                SDL_Rect textRect = {textX, textY, textSurf->w, textSurf->h};
                SDL_RenderTexture(renderer, textTex, nullptr, &textRect);

                // Reset clipping to the window's own clip rect (established at start of RenderWindow)
                SDL_Rect winClip = {absX, absY, win.rect.w, win.rect.h};
                SDL_SetRenderClipRect(renderer, &winClip);
            }
            else if (isStatic || isGroupBox)
            {
                // For wrapped static text, clamp to whole lines so no partial glyph rows show.
                // Render using parent's clip rect (don't set our own clip rect)
                int availH = win.rect.h - (textY - absY); // space below textY within control
                int lineSkip = ControlLineSkip(win);
                if (lineSkip <= 0)
                    lineSkip = 16; // safe default line height
                int maxLines = (availH > 0 && lineSkip > 0) ? availH / lineSkip : 1;
                if (maxLines < 1)
                    maxLines = 1;
                int clampedH = std::min(textSurf->h, maxLines * lineSkip);
                if (clampedH < lineSkip)
                    clampedH = lineSkip; // Ensure at least one line renders
                SDL_Rect srcRect = {0, 0, textSurf->w, clampedH};
                SDL_Rect dstRect = {textX, textY, textSurf->w, clampedH};
                SDL_RenderTexture(renderer, textTex, &srcRect, &dstRect);
            }
            else
            {
                SDL_Rect textRect = {textX, textY, textSurf->w, textSurf->h};
                SDL_RenderTexture(renderer, textTex, nullptr, &textRect);
            }
            SDL_DestroyTexture(textTex);
        }
        SDL_DestroySurface(textSurf);
    }
}

// Edit caret: show insertion point for focused edit controls.
if (isEdit && s_font && GetFocusedWindow() == win.handle)
{
    bool caretVisible = ((SDL_GetTicks() / 500) % 2) == 0;
    if (caretVisible)
    {
        int textW = 0;
        int textH = 0;
        if (!win.title.empty())
        {
            ControlTextSize(win, win.title, &textW, &textH);
        }
        else
        {
            ControlTextSize(win, "M", &textW, &textH); // baseline height
            textW = 0;
        }

        int textInsetX = 4;
        int textInsetY = 4;
        int limitW = std::max(1, win.rect.w - 8);
        int caretX = absX + textInsetX + std::min(textW, limitW - 1);
        if (textW > limitW)
        {
            caretX = absX + textInsetX + (limitW - 1);
        }

        int caretTop = absY + textInsetY;
        int caretBottom = std::min(absY + win.rect.h - 4, caretTop + std::max(10, textH));
        if (caretBottom <= caretTop)
            caretBottom = caretTop + 10;

        SDL_Rect clipRect = {absX + 2, absY + 2, std::max(1, win.rect.w - 4), std::max(1, win.rect.h - 4)};
        SDL_SetRenderClipRect(renderer, &clipRect);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderLine(renderer, caretX, caretTop, caretX, caretBottom);
        SDL_Rect winClip = {absX, absY, win.rect.w, win.rect.h};
        SDL_SetRenderClipRect(renderer, &winClip);
    }
}
// Render Static Image (Icon/Bitmap)
if (win.imageType != 0 && win.imageHandle != 0)
{
    const Gdi32::GdiBitmap *bmp = Gdi32::GetGdiBitmap(win.imageHandle);
    // Images mirrored from a child process live in the desktop, not in Gdi32::s_bitmaps.
    const std::vector<uint8_t> *imgPixels = bmp ? &bmp->pixels : nullptr;
    int srcW = bmp ? bmp->width : 0;
    int srcH = bmp ? bmp->height : 0;
    if (!bmp)
    {
        auto mirrored = m_mirroredImages.find(win.imageHandle);
        if (mirrored != m_mirroredImages.end())
        {
            imgPixels = &mirrored->second.pixels;
            srcW = mirrored->second.width;
            srcH = mirrored->second.height;
        }
    }
    if (imgPixels && !imgPixels->empty())
    {
        // Check cache
        auto it = m_bitmapTextures.find(win.imageHandle);
        if (it == m_bitmapTextures.end())
        {
            SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, srcW, srcH);
            if (tex)
            {
                SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                SDL_UpdateTexture(tex, nullptr, imgPixels->data(), srcW * 4);
                m_bitmapTextures[win.imageHandle] = {tex, srcW, srcH};
                it = m_bitmapTextures.find(win.imageHandle);
            }
        }

        if (it != m_bitmapTextures.end())
        {
            SDL_Texture *tex = it->second.texture;
            int imgW = it->second.width;
            int imgH = it->second.height;

            // Center image in control
            int imgX = absX + (win.rect.w - imgW) / 2;
            int imgY = absY + (win.rect.h - imgH) / 2;

            SDL_Rect dstRect = {imgX, imgY, imgW, imgH};
            SDL_RenderTexture(renderer, tex, nullptr, &dstRect);
        }
    }
    else
    {
        // Fallback placeholder if bitmap not found or empty
        int imgX = absX + (win.rect.w - 32) / 2;
        int imgY = absY + (win.rect.h - 32) / 2;
        SDL_SetRenderDrawColor(renderer, 0, 0, 128, 255);
        SDL_Rect r = {imgX, imgY, 32, 32};
        SDL_RenderRect(renderer, &r);
    }
}
else if (isStatic && ((win.style & 0xF) == 0x3))
{ // SS_ICON but no handle set
    // Placeholder for missing icon
    SDL_SetRenderDrawColor(renderer, 128, 0, 0, 255); // Dark red
    SDL_Rect r = {absX + (win.rect.w - 32) / 2, absY + (win.rect.h - 32) / 2, 32, 32};
    SDL_RenderRect(renderer, &r);
}

// Render ListBox/ComboBox items
// LBS_OWNERDRAW*: the parent draws the items (WM_DRAWITEM); their pixels are the window's DrawCmds.
if (isListBox && !win.listItems.empty() && s_font && !(win.style & 0x0030))
{
    SDL_Color black = {0, 0, 0, 255};
    SDL_Color white = {255, 255, 255, 255};

    // ListBox: show all items with selection highlight
    const int border = ClassicNc::ControlBorder(win.style, win.extStyle);
    const int viewH = win.rect.h - 2 * border;
    int maxItemsPerPage = viewH / win.listItemHeight;
    if (maxItemsPerPage < 1)
        maxItemsPerPage = 1;

    int itemX = absX + border;
    int itemY = absY + border;
    int itemWidth = win.rect.w - 2 * border;
    bool hasScroll = (win.style & 0x00200000) && (int)win.listItems.size() > 0 &&
        (int)win.listItems.size() * win.listItemHeight > viewH;
    if (hasScroll) {
        itemWidth -= 16; // leave room for scrollbar
    }

    SDL_Rect prevClip{};
    const bool hadClip = SDL_RenderClipEnabled(renderer);
    if (hadClip) SDL_GetRenderClipRect(renderer, &prevClip);
    SDL_Rect listClip = {itemX, itemY, std::max(0, itemWidth), std::max(0, viewH)};
    if (hadClip) {
        SDL_Rect inter{};
        if (SDL_GetRectIntersection(&prevClip, &listClip, &inter)) listClip = inter;
        else listClip = {0, 0, 0, 0};
    }
    SDL_SetRenderClipRect(renderer, &listClip);

    for (int i = win.listTopIndex; i < (int)win.listItems.size() && i < win.listTopIndex + maxItemsPerPage; i++)
    {
        const std::string& item = win.listItems[i];
        bool isSelected = (i == win.listSelection);

        if (isSelected)
        {
            SDL_SetRenderDrawColor(renderer, 0, 0, 128, 255);
            SDL_Rect selRect = {itemX, itemY, itemWidth, win.listItemHeight};
            SDL_RenderFillRect(renderer, &selRect);
        }

        SDL_Surface *itemSurf = ControlRenderText(win, item, isSelected ? white : black);
        if (itemSurf)
        {
            SDL_Texture *itemTex = SDL_CreateTextureFromSurface(renderer, itemSurf);
            if (itemTex)
            {
                SDL_SetTextureBlendMode(itemTex, SDL_BLENDMODE_BLEND);
                SDL_Rect textRect = {itemX + 2, itemY + 1, itemSurf->w, itemSurf->h};
                SDL_RenderTexture(renderer, itemTex, nullptr, &textRect);
                SDL_DestroyTexture(itemTex);
            }
            SDL_DestroySurface(itemSurf);
        }
        itemY += win.listItemHeight;
    }

    SDL_SetRenderClipRect(renderer, hadClip ? &prevClip : nullptr);
}
else if (isComboBox && s_font)
{
    // ComboBox: Only show selected item in the control itself
    const bool editable = (win.style & 3) == 2;
    if ((editable && !win.title.empty()) ||
        (!editable && win.listSelection >= 0 && win.listSelection < (int)win.listItems.size()))
    {
        SDL_Color black = {0, 0, 0, 255};
        int itemX = absX + 4;
        int itemY = absY + 4;
        const std::string& item = editable ? win.title : win.listItems[win.listSelection];

        // Clip to control area (excluding dropdown button)
        SDL_Rect clip = {absX + 2, absY + 2, win.rect.w - 20, win.rect.h - 4};
        SDL_SetRenderClipRect(renderer, &clip);

        SDL_Surface *itemSurf = ControlRenderText(win, item, win.enabled ? black : SDL_Color{128, 128, 128, 255});
        if (itemSurf)
        {
            SDL_Texture *itemTex = SDL_CreateTextureFromSurface(renderer, itemSurf);
            if (itemTex)
            {
                SDL_SetTextureBlendMode(itemTex, SDL_BLENDMODE_BLEND);
                SDL_Rect textRect = {itemX, itemY, itemSurf->w, itemSurf->h};
                SDL_RenderTexture(renderer, itemTex, nullptr, &textRect);
                SDL_DestroyTexture(itemTex);
            }
            SDL_DestroySurface(itemSurf);
        }
        SDL_SetRenderClipRect(renderer, nullptr); // Reset to window clip
        SDL_Rect winClip = {absX, absY, win.rect.w, win.rect.h};
        SDL_SetRenderClipRect(renderer, &winClip);
    }
}
