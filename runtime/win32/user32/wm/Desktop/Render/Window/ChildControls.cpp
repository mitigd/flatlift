// Built-in class names are case-insensitive (Director uses lowercase names).
std::string controlClass = win.className;
std::transform(controlClass.begin(), controlClass.end(), controlClass.begin(),
               [](unsigned char c) { return (char)std::tolower(c); });
bool isStatic = (controlClass == "static" || controlClass == "atom:32772" ||
                 controlClass == "atom:32770" || controlClass == "dialog" ||
                 controlClass == "#32770");
bool isButton = (controlClass == "button" || controlClass == "atom:32768");
bool isEdit = (controlClass == "edit" || controlClass == "atom:32769" ||
               controlClass == "richedit" || controlClass == "richedit20a" ||
               controlClass == "richedit20w");
bool isListBox = (controlClass == "listbox" || controlClass == "atom:32771");
bool isComboBox = (controlClass == "combobox" || controlClass == "atom:32773");
// A common control bound to a guest window procedure (Wine's comctl32) paints itself.
bool isStatusBar = !win.guestClassProc && (controlClass == "msctls_statusbar32");
bool isToolbar = !win.guestClassProc && (controlClass == "toolbarwindow32");
bool isTabCtrl = !win.guestClassProc && (controlClass == "systabcontrol32");
bool isTreeView = !win.guestClassProc && (controlClass == "systreeview32");
bool isListView = !win.guestClassProc && (controlClass == "syslistview32");

// Determine button type from style  (lower 4 bits)
uint32_t buttonType = win.style & 0xF;
bool isGroupBox = isButton && (buttonType == 0x7);                      // BS_GROUPBOX = 7
bool isCheckBox = isButton && (buttonType == 0x2 || buttonType == 0x3 || buttonType == 0x5 || buttonType == 0x6); // BS_CHECKBOX=2, BS_AUTOCHECKBOX=3, BS_3STATE=5, BS_AUTO3STATE=6
bool isRadio = isButton && (buttonType == 0x4 || buttonType == 0x9);    // BS_RADIOBUTTON=4, BS_AUTORADIOBUTTON=9
// BS_OWNERDRAW = 0xB: the parent draws it on WM_DRAWITEM (DrawCmds below), so no host face or label.
bool isOwnerDrawButton = isButton && (buttonType == 0xB);
bool isPushButton = isButton && !isGroupBox && !isCheckBox && !isRadio && !isOwnerDrawButton; // Everything else is pus button

// Child dialogs (property/wizard pages) erase to COLOR_BTNFACE like DefDlgProc,
// hiding siblings they overlap: Unreal's 512x256 wizard logo runs under the page.
if (controlClass == "dialog" || controlClass == "#32770" || controlClass == "atom:32770")
{
    SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
    SDL_Rect dlgRect = {absX, absY, win.rect.w, win.rect.h};
    SDL_RenderFillRect(renderer, &dlgRect);
}

// Background
if (isToolbar)
{
    SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
    SDL_Rect bar = {absX, absY, win.rect.w, win.rect.h};
    SDL_RenderFillRect(renderer, &bar);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_RenderLine(renderer, absX, absY, absX + win.rect.w - 1, absY);

    std::vector<SDL_Texture*> stripTextures(win.toolbarBitmapStrips.size(), nullptr);
    for (size_t i = 0; i < win.toolbarBitmapStrips.size(); ++i) {
        const ToolbarBitmapStrip& strip = win.toolbarBitmapStrips[i];
        if (strip.width <= 0 || strip.height <= 0 ||
            strip.pixels.size() < (size_t)strip.width * strip.height * 4) continue;
        stripTextures[i] = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGRA32, SDL_TEXTUREACCESS_STATIC,
                                             strip.width, strip.height);
        if (stripTextures[i]) {
            SDL_UpdateTexture(stripTextures[i], nullptr, strip.pixels.data(), strip.width * 4);
            SDL_SetTextureBlendMode(stripTextures[i], SDL_BLENDMODE_BLEND);
        }
    }

    int left = absX + 2;
    for (size_t i = 0; i < win.toolbarButtons.size(); ++i) {
        const ToolbarButton& button = win.toolbarButtons[i];
        if (button.state & 0x08) continue; // TBSTATE_HIDDEN
        bool separator = (button.style & 0x01) != 0;
        int width = separator ? (button.bitmap > 0 ? button.bitmap : 8) : win.toolbarButtonWidth;
        if (separator) {
            int lineX = left + width / 2;
            SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
            SDL_RenderLine(renderer, lineX, absY + 4, lineX, absY + win.toolbarButtonHeight - 2);
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_RenderLine(renderer, lineX + 1, absY + 4, lineX + 1, absY + win.toolbarButtonHeight - 2);
        } else {
            bool pressed = (int)i == win.toolbarPressedIndex || (button.state & 0x03) != 0;
            bool enabled = (button.state & 0x04) != 0;
            SDL_Rect face = {left, absY + 2, width, win.toolbarButtonHeight};
            SDL_SetRenderDrawColor(renderer, pressed ? 192 : 212, pressed ? 192 : 208, pressed ? 192 : 200, 255);
            SDL_RenderFillRect(renderer, &face);
            SDL_SetRenderDrawColor(renderer, pressed ? 96 : 255, pressed ? 96 : 255, pressed ? 96 : 255, 255);
            SDL_RenderLine(renderer, face.x, face.y, face.x + face.w - 1, face.y);
            SDL_RenderLine(renderer, face.x, face.y, face.x, face.y + face.h - 1);
            SDL_SetRenderDrawColor(renderer, pressed ? 255 : 96, pressed ? 255 : 96, pressed ? 255 : 96, 255);
            SDL_RenderLine(renderer, face.x + face.w - 1, face.y, face.x + face.w - 1, face.y + face.h - 1);
            SDL_RenderLine(renderer, face.x, face.y + face.h - 1, face.x + face.w - 1, face.y + face.h - 1);

            if (button.bitmap >= 0 && win.toolbarBitmapCellWidth > 0 && win.toolbarBitmapCellHeight > 0) {
                for (size_t stripIndex = 0; stripIndex < win.toolbarBitmapStrips.size(); ++stripIndex) {
                    const ToolbarBitmapStrip& strip = win.toolbarBitmapStrips[stripIndex];
                    SDL_Texture* icons = stripTextures[stripIndex];
                    if (!icons || button.bitmap < strip.first || button.bitmap >= strip.first + strip.count) continue;
                    int sourceX = (button.bitmap - strip.first) * win.toolbarBitmapCellWidth;
                    if (sourceX + win.toolbarBitmapCellWidth > strip.width || win.toolbarBitmapCellHeight > strip.height) break;
                    SDL_Rect source = {sourceX, 0, win.toolbarBitmapCellWidth, win.toolbarBitmapCellHeight};
                    SDL_Rect dest = {face.x + (face.w - source.w) / 2 + (pressed ? 1 : 0),
                                     face.y + (face.h - source.h) / 2 + (pressed ? 1 : 0),
                                     source.w, source.h};
                    SDL_SetTextureAlphaMod(icons, enabled ? 255 : 110);
                    SDL_RenderTexture(renderer, icons, &source, &dest);
                    break;
                }
            }
        }
        left += width;
    }
    for (SDL_Texture* texture : stripTextures) if (texture) SDL_DestroyTexture(texture);
}
else if (isStatusBar)
{
    // Classic status bar face + top separator line.
    SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
    SDL_Rect barRect = {absX, absY, win.rect.w, win.rect.h};
    SDL_RenderFillRect(renderer, &barRect);
    SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
    SDL_RenderLine(renderer, absX, absY, absX + win.rect.w - 1, absY);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_RenderLine(renderer, absX, absY + 1, absX + win.rect.w - 1, absY + 1);

    // Render parts and part text.
    std::vector<int> partEdges;
    if (!win.statusSimpleMode && !win.statusPartRightEdges.empty())
    {
        int lastEdge = 0;
        for (int32_t edge : win.statusPartRightEdges)
        {
            int clamped = std::max(lastEdge, std::min((int)edge, win.rect.w));
            partEdges.push_back(clamped);
            lastEdge = clamped;
        }
    }
    else
    {
        partEdges.push_back(win.rect.w);
    }
    if (partEdges.empty())
    {
        partEdges.push_back(win.rect.w);
    }

    int prevEdge = 0;
    for (size_t i = 0; i < partEdges.size(); ++i)
    {
        int rightEdge = partEdges[i];
        int left = prevEdge;
        prevEdge = rightEdge;
        if (rightEdge <= left)
            continue;

        int partX = absX + left + 1;
        int partY = absY + 3;
        int partW = std::max(1, rightEdge - left - 2);
        int partH = std::max(1, win.rect.h - 6);

        // Sunken panel border.
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderLine(renderer, partX, partY, partX + partW - 1, partY);
        SDL_RenderLine(renderer, partX, partY, partX, partY + partH - 1);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, partX + partW - 1, partY, partX + partW - 1, partY + partH - 1);
        SDL_RenderLine(renderer, partX, partY + partH - 1, partX + partW - 1, partY + partH - 1);

        std::string partText;
        if (win.statusSimpleMode)
        {
            partText = !win.statusSimpleText.empty() ? win.statusSimpleText : win.title;
        }
        else if (i < win.statusPartTexts.size())
        {
            partText = win.statusPartTexts[i];
        }
        else if (i == 0)
        {
            partText = win.title;
        }

        if (!partText.empty() && s_font)
        {
            SDL_Color black = {0, 0, 0, 255};
            SDL_Surface *textSurf = ControlRenderText(win, partText, black);
            if (textSurf)
            {
                SDL_Texture *textTex = SDL_CreateTextureFromSurface(renderer, textSurf);
                if (textTex)
                {
                    SDL_SetTextureBlendMode(textTex, SDL_BLENDMODE_BLEND);
                    SDL_Rect clipRect = {partX + 2, partY + 2, std::max(1, partW - 4), std::max(1, partH - 4)};
                    SDL_SetRenderClipRect(renderer, &clipRect);
                    SDL_Rect textRect = {partX + 4, partY + (partH - textSurf->h) / 2, textSurf->w, textSurf->h};
                    SDL_RenderTexture(renderer, textTex, nullptr, &textRect);
                    SDL_DestroyTexture(textTex);
                }
                SDL_DestroySurface(textSurf);
                SDL_Rect winClip = {absX, absY, win.rect.w, win.rect.h};
                SDL_SetRenderClipRect(renderer, &winClip);
            }
        }
    }
}
else if (isEdit || isListBox || isComboBox)
{
    // White background for text input/selection controls; a disabled one shows
    // COLOR_BTNFACE, as Windows draws it.
    if (win.enabled)
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    else
        SDL_SetRenderDrawColor(renderer, 192, 192, 192, 255);

    int renderH = isComboBox ? win.ComboHeaderHeight() : win.rect.h;
    SDL_Rect bgRect = {absX, absY, win.rect.w, renderH};
    SDL_RenderFillRect(renderer, &bgRect);

    // A list box draws the border its styles ask for: none, the flat 1 px
    // WS_BORDER line, or the 2 px sunken client edge. Edits and combo boxes keep
    // the sunken edge.
    const int lbBorder = isListBox ? ClassicNc::ControlBorder(win.style, win.extStyle) : 2;
    if (isListBox && lbBorder == 1) {
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_Rect frame = {absX, absY, win.rect.w, renderH};
        SDL_RenderRect(renderer, &frame);
    } else if (lbBorder >= 2) {
    // Classic 2-pixel sunken border
    // Outer: Dark Gray (top/left), White (bottom/right)
    SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
    SDL_RenderLine(renderer, absX, absY, absX + win.rect.w - 1, absY); // Top
    SDL_RenderLine(renderer, absX, absY, absX, absY + renderH - 1);    // Left
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_RenderLine(renderer, absX + win.rect.w - 1, absY, absX + win.rect.w - 1, absY + renderH - 1); // Right
    SDL_RenderLine(renderer, absX, absY + renderH - 1, absX + win.rect.w - 1, absY + renderH - 1);    // Bottom

    // Inner: Black (top/left), Light Gray (bottom/right)
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderLine(renderer, absX + 1, absY + 1, absX + win.rect.w - 2, absY + 1);
    SDL_RenderLine(renderer, absX + 1, absY + 1, absX + 1, absY + renderH - 2);
    SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
    SDL_RenderLine(renderer, absX + win.rect.w - 2, absY + 1, absX + win.rect.w - 2, absY + renderH - 2);
    SDL_RenderLine(renderer, absX + 1, absY + renderH - 2, absX + win.rect.w - 2, absY + renderH - 2);
    }

    // Draw vertical scrollbar for listboxes with WS_VSCROLL
    if (isListBox && (win.style & 0x00200000)) {
        int sbW = 16;
        int sbX = absX + win.rect.w - sbW - lbBorder;
        int sbY = absY + lbBorder;
        int sbH = renderH - 2 * lbBorder;
        int arrowH = 16;
        int trackH = sbH - arrowH * 2;

        bool needScroll = (int)win.listItems.size() > 0 &&
            (int)win.listItems.size() * win.listItemHeight > sbH;

        if (needScroll && trackH > 8) {
            // Scrollbar background (track)
            SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
            SDL_Rect trackRect = {sbX, sbY + arrowH, sbW, trackH};
            SDL_RenderFillRect(renderer, &trackRect);

            // Thumb position
            int totalItemH = (int)win.listItems.size() * win.listItemHeight;
            int viewH = sbH;
            float thumbRatio = (float)viewH / (float)totalItemH;
            int thumbH = std::max(8, (int)(trackH * thumbRatio));
            float scrollFrac = (float)win.listTopIndex * win.listItemHeight /
                               (float)(totalItemH - viewH);
            if (scrollFrac < 0) scrollFrac = 0;
            if (scrollFrac > 1) scrollFrac = 1;
            int thumbY = sbY + arrowH + (int)(scrollFrac * (trackH - thumbH));

            // Thumb face
            SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
            SDL_Rect thumbRect = {sbX, thumbY, sbW, thumbH};
            SDL_RenderFillRect(renderer, &thumbRect);
            // Thumb raised border
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_RenderLine(renderer, sbX, thumbY, sbX + sbW - 1, thumbY);
            SDL_RenderLine(renderer, sbX, thumbY, sbX, thumbY + thumbH - 1);
            SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
            SDL_RenderLine(renderer, sbX + sbW - 1, thumbY, sbX + sbW - 1, thumbY + thumbH - 1);
            SDL_RenderLine(renderer, sbX, thumbY + thumbH - 1, sbX + sbW - 1, thumbY + thumbH - 1);
            // Thumb grip lines
            SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
            int gripMid = thumbY + thumbH / 2;
            for (int g = -1; g <= 1; g++) {
                SDL_RenderLine(renderer, sbX + 4, gripMid + g, sbX + sbW - 5, gripMid + g);
            }
        }

        // Without LBS_DISABLENOSCROLL the bar is hidden while every item fits.
        if (needScroll || (win.style & 0x1000)) {
        // Up arrow button
        SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
        SDL_Rect upRect = {sbX, sbY, sbW, arrowH};
        SDL_RenderFillRect(renderer, &upRect);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, sbX, sbY, sbX + sbW - 1, sbY);
        SDL_RenderLine(renderer, sbX, sbY, sbX, sbY + arrowH - 1);
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderLine(renderer, sbX + sbW - 1, sbY, sbX + sbW - 1, sbY + arrowH - 1);
        SDL_RenderLine(renderer, sbX, sbY + arrowH - 1, sbX + sbW - 1, sbY + arrowH - 1);
        // Up arrow triangle
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        int cx = sbX + sbW / 2;
        int cy = sbY + arrowH / 2;
        for (int i = 0; i < 4; i++) {
            SDL_RenderLine(renderer, cx - i, cy + i, cx + i, cy + i);
        }

        // Down arrow button
        SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
        SDL_Rect dnRect = {sbX, sbY + sbH - arrowH, sbW, arrowH};
        SDL_RenderFillRect(renderer, &dnRect);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, sbX, sbY + sbH - arrowH, sbX + sbW - 1, sbY + sbH - arrowH);
        SDL_RenderLine(renderer, sbX, sbY + sbH - arrowH, sbX, sbY + sbH - 1);
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderLine(renderer, sbX + sbW - 1, sbY + sbH - arrowH, sbX + sbW - 1, sbY + sbH - 1);
        SDL_RenderLine(renderer, sbX, sbY + sbH - 1, sbX + sbW - 1, sbY + sbH - 1);
        // Down arrow triangle
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        cy = sbY + sbH - arrowH / 2;
        for (int i = 0; i < 4; i++) {
            SDL_RenderLine(renderer, cx - i, cy - i, cx + i, cy - i);
        }
        }
    }

    if (isComboBox)
    {
        // Draw ComboBox dropdown button
        int btnW = 16;
        int btnX = absX + win.rect.w - btnW - 2;
        int btnY = absY + 2;
        int btnH = std::max(0, win.ComboHeaderHeight() - 4);

        // Button background
        SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
        SDL_Rect cbBtnRect = {btnX, btnY, btnW, btnH};
        SDL_RenderFillRect(renderer, &cbBtnRect);

        // Raised border for button
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, btnX, btnY, btnX + btnW - 1, btnY);
        SDL_RenderLine(renderer, btnX, btnY, btnX, btnY + btnH - 1);
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderLine(renderer, btnX + btnW - 1, btnY, btnX + btnW - 1, btnY + btnH - 1);
        SDL_RenderLine(renderer, btnX, btnY + btnH - 1, btnX + btnW - 1, btnY + btnH - 1);

        // Arrow (black triangle pointing down)
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        int ax = btnX + (btnW / 2) - 4;
        int ay = btnY + (btnH / 2) - 2;
        for (int i = 0; i < 4; i++)
        {
            SDL_RenderLine(renderer, ax + i, ay + i, ax + 8 - i, ay + i);
        }
    }
}
else if (isTreeView)
{
    TreeViewUI::Draw(renderer, s_font, win, absX, absY);
}
else if (isListView)
{
    ListViewUI::Draw(renderer, s_font, win, absX, absY);
}
else if (isTabCtrl)
{

    const int TAB_H = 22;
    const int TAB_PAD = 8;

    // Only fill the tab strip header row — leave the content area below transparent
    // so sibling children (page dialog) show through.
    SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
    SDL_Rect stripRect = {absX, absY, win.rect.w, TAB_H};
    SDL_RenderFillRect(renderer, &stripRect);

    // Draw each tab in the strip
    int tabX = absX + 2;
    for (int ti = 0; ti < (int)win.tabItems.size(); ti++)
    {
        bool active = (ti == win.tabActiveIndex);
        const std::string &label = win.tabItems[ti];
        int tabW = 60;
        if (s_font)
        {
            int tw = 0, th = 0;
            ControlTextSize(win, label, &tw, &th);
            tabW = tw + TAB_PAD * 2;
        }
        int tabTop = absY + (active ? 1 : 3);
        int tabH2 = active ? TAB_H + 1 : TAB_H - 1;

        // Tab background
        SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
        SDL_Rect tabRect = {tabX, tabTop, tabW, tabH2};
        SDL_RenderFillRect(renderer, &tabRect);

        // Raised border
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, tabX, tabTop, tabX + tabW - 1, tabTop);  // top
        SDL_RenderLine(renderer, tabX, tabTop, tabX, tabTop + tabH2 - 1); // left
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderLine(renderer, tabX + tabW - 1, tabTop, tabX + tabW - 1, tabTop + tabH2 - 1); // right
        if (!active)
        {
            SDL_RenderLine(renderer, tabX, tabTop + tabH2 - 1, tabX + tabW - 1, tabTop + tabH2 - 1); // bottom
        }

        // Label
        if (s_font && !label.empty())
        {
            SDL_Color black = {0, 0, 0, 255};
            SDL_Surface *surf = ControlRenderText(win, label, black);
            if (surf)
            {
                SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer, surf);
                if (tex)
                {
                    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                    SDL_Rect tr = {tabX + TAB_PAD, tabTop + (tabH2 - surf->h) / 2, surf->w, surf->h};
                    SDL_RenderTexture(renderer, tex, nullptr, &tr);
                    SDL_DestroyTexture(tex);
                }
                SDL_DestroySurface(surf);
            }
        }
        tabX += tabW;
    }

    // Border around the content area only
    int cY = absY + TAB_H;
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_RenderLine(renderer, absX, cY, absX, absY + win.rect.h - 1); // left
    SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
    SDL_RenderLine(renderer, absX + win.rect.w - 1, cY, absX + win.rect.w - 1, absY + win.rect.h - 1);   // right
    SDL_RenderLine(renderer, absX, absY + win.rect.h - 1, absX + win.rect.w - 1, absY + win.rect.h - 1); // bottom
}
else if (isButton && !isGroupBox && !isOwnerDrawButton)
{
    // Group boxes are transparent frames: controls placed inside them (often
    // earlier in the template, so drawn first) must stay visible.
    // Windows 98 lighter gray background for standard button controls.
    // Custom/game-specific window classes (e.g., SDlgDialog, SDlgButton) intentionally
    // receive no automatic background fill here — the game renders their content via
    // DirectDraw or its own WM_ERASEBKGND/WM_PAINT DrawCmds, and flooding those windows
    // with opaque gray would hide the DDraw framebuffer rendered into the parent window.
    SDL_SetRenderDrawColor(renderer, 212, 208, 200, 255);
    SDL_Rect btnRect = {absX, absY, win.rect.w, win.rect.h};
    SDL_RenderFillRect(renderer, &btnRect);
}

if (isGroupBox)
{
    // Draw group box frame (sunken etched style)
    SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
    SDL_Rect frame = {absX, absY + 8, win.rect.w - 1, win.rect.h - 9};
    SDL_RenderRect(renderer, &frame);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_Rect frameInner = {absX + 1, absY + 9, win.rect.w - 1, win.rect.h - 9};
    SDL_RenderRect(renderer, &frameInner);
}
else if (isCheckBox || isRadio)
{
    // Draw checkbox or radio button
    int symbolSize = 12;
    int symbolX = absX + 3;
    int symbolY = absY + (win.rect.h - symbolSize) / 2;

    if (isRadio)
    {
        if (!win.enabled)
        {
            // Disabled radio: light grey background, grey border
            SDL_SetRenderDrawColor(renderer, 240, 240, 238, 255);
            for (int i = 2; i <= 9; i++)
                SDL_RenderLine(renderer, symbolX + 2, symbolY + i, symbolX + 9, symbolY + i);
            SDL_RenderLine(renderer, symbolX + 3, symbolY + 1, symbolX + 8, symbolY + 1);
            SDL_RenderLine(renderer, symbolX + 3, symbolY + 10, symbolX + 8, symbolY + 10);
            SDL_RenderLine(renderer, symbolX + 4, symbolY + 0, symbolX + 7, symbolY + 0);
            SDL_RenderLine(renderer, symbolX + 4, symbolY + 11, symbolX + 7, symbolY + 11);
            SDL_SetRenderDrawColor(renderer, 160, 160, 160, 255);
            SDL_RenderPoint(renderer, symbolX + 4, symbolY);
            SDL_RenderPoint(renderer, symbolX + 5, symbolY);
            SDL_RenderPoint(renderer, symbolX + 6, symbolY);
            SDL_RenderPoint(renderer, symbolX + 7, symbolY);
            SDL_RenderPoint(renderer, symbolX + 3, symbolY + 1);
            SDL_RenderPoint(renderer, symbolX + 2, symbolY + 2);
            SDL_RenderPoint(renderer, symbolX + 1, symbolY + 3);
            SDL_RenderLine(renderer, symbolX, symbolY + 4, symbolX, symbolY + 7);
            if (win.checkState == 1)
            {
                SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
                SDL_Rect dot = {symbolX + 4, symbolY + 4, 4, 4};
                SDL_RenderFillRect(renderer, &dot);
            }
        }
        else
        {
        // Draw radio button circle (white background with sunken edges)
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        // Crude circle fill
        for (int i = 2; i <= 9; i++)
            SDL_RenderLine(renderer, symbolX + 2, symbolY + i, symbolX + 9, symbolY + i);
        SDL_RenderLine(renderer, symbolX + 3, symbolY + 1, symbolX + 8, symbolY + 1);
        SDL_RenderLine(renderer, symbolX + 3, symbolY + 10, symbolX + 8, symbolY + 10);
        SDL_RenderLine(renderer, symbolX + 4, symbolY + 0, symbolX + 7, symbolY + 0);
        SDL_RenderLine(renderer, symbolX + 4, symbolY + 11, symbolX + 7, symbolY + 11);

        // Sunken circle border
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderPoint(renderer, symbolX + 4, symbolY);
        SDL_RenderPoint(renderer, symbolX + 5, symbolY);
        SDL_RenderPoint(renderer, symbolX + 6, symbolY);
        SDL_RenderPoint(renderer, symbolX + 7, symbolY);
        SDL_RenderPoint(renderer, symbolX + 3, symbolY + 1);
        SDL_RenderPoint(renderer, symbolX + 2, symbolY + 2);
        SDL_RenderPoint(renderer, symbolX + 1, symbolY + 3);
        SDL_RenderLine(renderer, symbolX, symbolY + 4, symbolX, symbolY + 7);

        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255); // Inner black shadow
        SDL_RenderPoint(renderer, symbolX + 4, symbolY + 1);
        SDL_RenderPoint(renderer, symbolX + 5, symbolY + 1);
        SDL_RenderPoint(renderer, symbolX + 6, symbolY + 1);
        SDL_RenderPoint(renderer, symbolX + 7, symbolY + 1);
        SDL_RenderPoint(renderer, symbolX + 3, symbolY + 2);
        SDL_RenderPoint(renderer, symbolX + 2, symbolY + 3);
        SDL_RenderLine(renderer, symbolX + 1, symbolY + 4, symbolX + 1, symbolY + 7);

        // Highlight (bottom-right)
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, symbolX + 4, symbolY + 11, symbolX + 7, symbolY + 11);
        SDL_RenderPoint(renderer, symbolX + 8, symbolY + 10);
        SDL_RenderPoint(renderer, symbolX + 9, symbolY + 9);
        SDL_RenderPoint(renderer, symbolX + 10, symbolY + 8);
        SDL_RenderLine(renderer, symbolX + 11, symbolY + 4, symbolX + 11, symbolY + 7);

        // If checked, draw inner dot
        if (win.checkState == 1)
        {
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_Rect dot = {symbolX + 4, symbolY + 4, 4, 4};
            SDL_RenderFillRect(renderer, &dot);
        }
    }
    }
    else
    {
        // Checkbox: disable or normal
        if (!win.enabled)
        {
            // Disabled checkbox: light fill, grey border, grey check
            SDL_SetRenderDrawColor(renderer, 240, 240, 238, 255);
            SDL_Rect cbBg = {symbolX, symbolY, symbolSize, symbolSize};
            SDL_RenderFillRect(renderer, &cbBg);
            SDL_SetRenderDrawColor(renderer, 160, 160, 160, 255);
            SDL_RenderLine(renderer, symbolX, symbolY, symbolX + symbolSize - 1, symbolY);
            SDL_RenderLine(renderer, symbolX, symbolY, symbolX, symbolY + symbolSize - 1);
            SDL_RenderLine(renderer, symbolX + symbolSize - 1, symbolY, symbolX + symbolSize - 1, symbolY + symbolSize - 1);
            SDL_RenderLine(renderer, symbolX, symbolY + symbolSize - 1, symbolX + symbolSize - 1, symbolY + symbolSize - 1);
            if (win.checkState == 1)
            {
                SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
                for (int i = 0; i < 3; i++)
                {
                    SDL_RenderLine(renderer, symbolX + 3, symbolY + 5 + i, symbolX + 5, symbolY + 7 + i);
                    SDL_RenderLine(renderer, symbolX + 5, symbolY + 7 + i, symbolX + 9, symbolY + 3 + i);
                }
            }
            else if (win.checkState == 2)
            {
                // Indeterminate: grey square dot
                SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
                SDL_Rect dot = {symbolX + 3, symbolY + 3, symbolSize - 6, symbolSize - 6};
                SDL_RenderFillRect(renderer, &dot);
            }
        }
        else
        {
        // Draw checkbox square (white background, sunken)
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_Rect cbBg = {symbolX, symbolY, symbolSize, symbolSize};
        SDL_RenderFillRect(renderer, &cbBg);

        // Sunken border
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderLine(renderer, symbolX, symbolY, symbolX + symbolSize - 1, symbolY);
        SDL_RenderLine(renderer, symbolX, symbolY, symbolX, symbolY + symbolSize - 1);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderLine(renderer, symbolX + 1, symbolY + 1, symbolX + symbolSize - 2, symbolY + 1);
        SDL_RenderLine(renderer, symbolX + 1, symbolY + 1, symbolX + 1, symbolY + symbolSize - 2);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, symbolX + symbolSize - 1, symbolY, symbolX + symbolSize - 1, symbolY + symbolSize - 1);
        SDL_RenderLine(renderer, symbolX, symbolY + symbolSize - 1, symbolX + symbolSize - 1, symbolY + symbolSize - 1);

        // If checked, draw checkmark (classic L-shape tick)
        if (win.checkState == 1)
        {
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            for (int i = 0; i < 3; i++)
            {
                SDL_RenderLine(renderer, symbolX + 3, symbolY + 5 + i, symbolX + 5, symbolY + 7 + i);
                SDL_RenderLine(renderer, symbolX + 5, symbolY + 7 + i, symbolX + 9, symbolY + 3 + i);
            }
        }
        else if (win.checkState == 2)
        {
            // Indeterminate: greyed background + dark square dot (classic Windows style)
            SDL_SetRenderDrawColor(renderer, 192, 192, 192, 255);
            SDL_Rect bg = {symbolX, symbolY, symbolSize, symbolSize};
            SDL_RenderFillRect(renderer, &bg);
            // Re-draw sunken border on top
            SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
            SDL_RenderLine(renderer, symbolX, symbolY, symbolX + symbolSize - 1, symbolY);
            SDL_RenderLine(renderer, symbolX, symbolY, symbolX, symbolY + symbolSize - 1);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderLine(renderer, symbolX + 1, symbolY + 1, symbolX + symbolSize - 2, symbolY + 1);
            SDL_RenderLine(renderer, symbolX + 1, symbolY + 1, symbolX + 1, symbolY + symbolSize - 2);
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_RenderLine(renderer, symbolX + symbolSize - 1, symbolY, symbolX + symbolSize - 1, symbolY + symbolSize - 1);
            SDL_RenderLine(renderer, symbolX, symbolY + symbolSize - 1, symbolX + symbolSize - 1, symbolY + symbolSize - 1);
            // Dark square dot
            SDL_SetRenderDrawColor(renderer, 64, 64, 64, 255);
            SDL_Rect dot = {symbolX + 3, symbolY + 3, symbolSize - 6, symbolSize - 6};
            SDL_RenderFillRect(renderer, &dot);
        }
        }
    }
}
else if (isPushButton)
{
    if (!win.enabled)
    {
        // Disabled state: flat border, greyed out
        SDL_SetRenderDrawColor(renderer, 192, 192, 192, 255);
        SDL_RenderLine(renderer, absX, absY, absX + win.rect.w - 1, absY);
        SDL_RenderLine(renderer, absX, absY, absX, absY + win.rect.h - 1);
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderLine(renderer, absX + win.rect.w - 1, absY,
                           absX + win.rect.w - 1, absY + win.rect.h - 1);
        SDL_RenderLine(renderer, absX, absY + win.rect.h - 1,
                           absX + win.rect.w - 1, absY + win.rect.h - 1);
    }
    else if (win.buttonPressed)
    {
        // Pressed state: invert borders
        SDL_SetRenderDrawColor(renderer, 64, 64, 64, 255); // Dark border
        SDL_RenderLine(renderer, absX, absY, absX + win.rect.w - 1, absY);
        SDL_RenderLine(renderer, absX, absY, absX, absY + win.rect.h - 1);

        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, absX + win.rect.w - 1, absY,
                           absX + win.rect.w - 1, absY + win.rect.h - 1);
        SDL_RenderLine(renderer, absX, absY + win.rect.h - 1,
                           absX + win.rect.w - 1, absY + win.rect.h - 1);
    }
    else
    {
        // Normal state: raised 3D border
        // Highlight (top-left)
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        SDL_RenderLine(renderer, absX, absY, absX + win.rect.w - 1, absY);
        SDL_RenderLine(renderer, absX, absY, absX, absY + win.rect.h - 1);

        // Shadow (bottom-right)
        SDL_SetRenderDrawColor(renderer, 128, 128, 128, 255);
        SDL_RenderLine(renderer, absX + win.rect.w - 1, absY,
                           absX + win.rect.w - 1, absY + win.rect.h - 1);
        SDL_RenderLine(renderer, absX, absY + win.rect.h - 1,
                           absX + win.rect.w - 1, absY + win.rect.h - 1);

        // Inner shadow for depth
        SDL_SetRenderDrawColor(renderer, 192, 192, 192, 255);
        SDL_RenderLine(renderer, absX + 1, absY + 1, absX + win.rect.w - 2, absY + 1);
        SDL_RenderLine(renderer, absX + 1, absY + 1, absX + 1, absY + win.rect.h - 2);

        // Dark outline
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderLine(renderer, absX + win.rect.w - 2, absY + 1,
                           absX + win.rect.w - 2, absY + win.rect.h - 2);
        SDL_RenderLine(renderer, absX + 1, absY + win.rect.h - 2,
                           absX + win.rect.w - 2, absY + win.rect.h - 2);
    }
}
