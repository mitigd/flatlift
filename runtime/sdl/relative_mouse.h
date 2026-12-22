/* SDL2-style global relative mouse mode on SDL3, where it is per window.
 * On: the focused window (else the first). Query and off: every window. */
#pragma once
#include <SDL3/SDL.h>

static inline SDL_Window *fl_sdl_focus_window(void) {
    SDL_Window *w = SDL_GetKeyboardFocus();
    if (!w) w = SDL_GetMouseFocus();
    if (!w) {
        int n = 0;
        SDL_Window **all = SDL_GetWindows(&n);
        if (all && n > 0) w = all[0];
        SDL_free(all);
    }
    return w;
}

static inline bool fl_sdl_relative_mouse(void) {
    int n = 0;
    bool on = false;
    SDL_Window **all = SDL_GetWindows(&n);
    for (int i = 0; all && i < n && !on; ++i) on = SDL_GetWindowRelativeMouseMode(all[i]);
    SDL_free(all);
    return on;
}

/* Returns true on success, like SDL3 (SDL2 returned 0). */
static inline bool fl_sdl_set_relative_mouse(bool on) {
    if (on) {
        SDL_Window *w = fl_sdl_focus_window();
        return w && SDL_SetWindowRelativeMouseMode(w, true);
    }
    int n = 0;
    bool ok = true;
    SDL_Window **all = SDL_GetWindows(&n);
    for (int i = 0; all && i < n; ++i) ok = SDL_SetWindowRelativeMouseMode(all[i], false) && ok;
    SDL_free(all);
    return ok;
}
