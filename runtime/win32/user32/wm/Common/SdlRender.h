// SDL3 2D renderer helpers for the desktop renderer.
// It lays out in integer pixels (SDL_Rect); SDL3 draws with SDL_FRect, so these
// overloads convert at the call instead of at every site.
#pragma once
#include <SDL3/SDL.h>
#include <cstddef>

namespace sdl_int_rect_detail {
inline const SDL_FRect* toF(const SDL_Rect* r, SDL_FRect& out) {
    if (!r) return nullptr;
    SDL_RectToFRect(r, &out);
    return &out;
}
}  // namespace sdl_int_rect_detail

inline bool SDL_RenderFillRect(SDL_Renderer* renderer, const SDL_Rect* rect) {
    SDL_FRect f;
    return SDL_RenderFillRect(renderer, sdl_int_rect_detail::toF(rect, f));
}
inline bool SDL_RenderRect(SDL_Renderer* renderer, const SDL_Rect* rect) {
    SDL_FRect f;
    return SDL_RenderRect(renderer, sdl_int_rect_detail::toF(rect, f));
}
inline bool SDL_RenderTexture(SDL_Renderer* renderer, SDL_Texture* texture,
                              const SDL_Rect* src, const SDL_Rect* dst) {
    SDL_FRect fs, fd;
    return SDL_RenderTexture(renderer, texture, sdl_int_rect_detail::toF(src, fs),
                             sdl_int_rect_detail::toF(dst, fd));
}
inline bool SDL_RenderTexture(SDL_Renderer* renderer, SDL_Texture* texture,
                              std::nullptr_t, const SDL_Rect* dst) {
    SDL_FRect fd;
    return SDL_RenderTexture(renderer, texture, nullptr, sdl_int_rect_detail::toF(dst, fd));
}
inline bool SDL_RenderTexture(SDL_Renderer* renderer, SDL_Texture* texture,
                              const SDL_Rect* src, std::nullptr_t) {
    SDL_FRect fs;
    return SDL_RenderTexture(renderer, texture, sdl_int_rect_detail::toF(src, fs), nullptr);
}

// SDL2's SDL_RenderReadPixels into a caller buffer. Returns true on success.
inline bool FlRenderReadPixels(SDL_Renderer* renderer, const SDL_Rect* rect,
                               SDL_PixelFormat format, void* pixels, int pitch) {
    SDL_Surface* read = SDL_RenderReadPixels(renderer, rect);
    if (!read) return false;
    const bool ok = SDL_ConvertPixels(read->w, read->h, read->format, read->pixels, read->pitch,
                                      format, pixels, pitch);
    SDL_DestroySurface(read);
    return ok;
}
