// Client area background (Windows 98 lighter gray)
SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);

// Client area and menu bar from NonClientLayout (Classic theme), as drawn.
SDL_Rect clientArea;
const bool drawMenuBar = ncDraw.menuBar && win.menuHandle != 0;
if (win.fullscreen && !(win.ncCustom && win.hostFullscreenOverride))
{
    // Use displayOverride dimensions if set, otherwise fall back to win.rect
    int renderW = (win.displayOverride.w > 0) ? win.displayOverride.w : win.rect.w;
    int renderH = (win.displayOverride.w > 0) ? win.displayOverride.h : win.rect.h;
    clientArea = {absX, absY + ncDraw.client.top, renderW, renderH - ncDraw.client.top};
}
else
{
    clientArea = {absX + ncDraw.client.left, absY + ncDraw.client.top,
                  win.rect.w - ncDraw.client.left - ncDraw.client.right,
                  win.rect.h - ncDraw.client.top - ncDraw.client.bottom};
}

// Fill client area background BEFORE rendering menu, so menu draws on top.
if (win.fullscreen) {
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderFillRect(renderer, &clientArea);
    SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
} else {
    SDL_RenderFillRect(renderer, &clientArea);
}

// Scroll bar areas of the window itself (ClassicNc::kWsVScroll / ClassicNc::kWsHScroll): face colour.
if (!win.fullscreen && (win.style & (ClassicNc::kWsVScroll | ClassicNc::kWsHScroll)))
{
    SDL_SetRenderDrawColor(renderer, 192, 192, 192, 255);
    if (win.style & ClassicNc::kWsVScroll)
    {
        const bool left = (win.extStyle & ClassicNc::kWsExLeftScrollBar) != 0;
        SDL_Rect sb = {left ? clientArea.x - ClassicNc::kScrollWidth : clientArea.x + clientArea.w, clientArea.y,
                       ClassicNc::kScrollWidth, clientArea.h};
        SDL_RenderFillRect(renderer, &sb);
    }
    if (win.style & ClassicNc::kWsHScroll)
    {
        SDL_Rect sb = {clientArea.x, clientArea.y + clientArea.h, clientArea.w, ClassicNc::kScrollHeight};
        SDL_RenderFillRect(renderer, &sb);
    }
    SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
}

// Menu bar: kMenuHeight px plus the 1 px line that completes SM_CYMENU.
if (drawMenuBar)
{
    const int menuHeight = ClassicNc::kMenuHeight;
    const int menuBaseX = absX + ncDraw.frame;
    const int menuBaseY = absY + ncDraw.menuTop;
    int menuWidth = win.rect.w - 2 * ncDraw.frame;
    if (win.fullscreen && win.displayOverride.w > 0)
        menuWidth = win.displayOverride.w;

    SDL_SetRenderDrawColor(renderer, 192, 192, 192, 255);
    SDL_Rect menuRect = {menuBaseX, menuBaseY, menuWidth, ClassicNc::kCyMenu};
    SDL_RenderFillRect(renderer, &menuRect);
    menuRect.h = menuHeight;

    const Menu *menu = GetMenuData(win.menuHandle);
    if (menu && s_font)
    {
        SDL_Color black = {0, 0, 0, 255};
        int xPos = menuRect.x + 6;

        VirtualWindow *mutableWin = GetWindow(win.handle);
        if (mutableWin)
            mutableWin->menuItemRects.clear();

        for (const auto &item : menu->items)
        {
            std::wstring wtext = item.Label();
            std::wstring cleanText;
            int mnemonicIndex = -1;
            for (size_t i = 0; i < wtext.length(); i++)
            {
                if (wtext[i] == L'&' && i + 1 < wtext.length())
                {
                    mnemonicIndex = cleanText.length();
                    continue;
                }
                cleanText += wtext[i];
            }

            std::string text;
            for (wchar_t wc : cleanText)
            {
                if (wc <= 0x7F) text += (char)wc;
                else if (wc <= 0x7FF) { text += (char)(0xC0 | ((wc >> 6) & 0x1F)); text += (char)(0x80 | (wc & 0x3F)); }
                else if (wc <= 0xFFFF) { text += (char)(0xE0 | ((wc >> 12) & 0x0F)); text += (char)(0x80 | ((wc >> 6) & 0x3F)); text += (char)(0x80 | (wc & 0x3F)); }
                else { text += (char)(0xF0 | ((wc >> 18) & 0x07)); text += (char)(0x80 | ((wc >> 12) & 0x3F)); text += (char)(0x80 | ((wc >> 6) & 0x3F)); text += (char)(0x80 | (wc & 0x3F)); }
            }

            if (!text.empty())
            {
                const float uiScale = EffectiveGdiScale(win);
                TTF_Font *uiFont = GetScaledUiFont(uiScale);
                int w1x = 0, h1x = 0;
                TTF_GetStringSize(s_font, text.c_str(), 0, &w1x, &h1x);
                SDL_Surface *surf = TTF_RenderText_Blended(uiFont, text.c_str(), 0, black);
                if (surf)
                {
                    SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer, surf);
                    if (tex)
                    {
                        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                        const float drawW = (float)surf->w / uiScale;
                        const float drawH = (float)surf->h / uiScale;
                        SDL_FRect textRect = {(float)xPos, (float)menuRect.y + ((float)menuHeight - drawH) * 0.5f, drawW, drawH};
                        SDL_RenderTexture(renderer, tex, nullptr, &textRect);
                        SDL_DestroyTexture(tex);
                    }
                    SDL_Rect itemRect = {xPos - 3, menuRect.y, w1x + 6, menuHeight};
                    if (mutableWin) mutableWin->menuItemRects.push_back(itemRect);
                    SDL_DestroySurface(surf);
                    xPos += w1x + 16;
                }
            }
        }
    }
}

// Set clipping to client area for all subsequent content (DrawCmds and children)
// LOG_INFO << "[PostDbg] ClipRect set to (" << clientArea.x << "," << clientArea.y
//          << "," << clientArea.w << "x" << clientArea.h << ")" << std::endl;
SDL_SetRenderClipRect(renderer, &clientArea);

