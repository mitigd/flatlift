/* Shared SDL enhancement menu. The host owns events; presenters consume snapshots. */
#pragma once
#include <SDL3/SDL.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*FlMenuChange)(int value, void *userdata);
typedef void (*FlMenuCapture)(int open, void *userdata);
typedef void (*FlMenuFile)(const char *path, void *userdata);
/* Optional project config (e.g. config/game.c):
 * const char *const fl_game_name = "My Game";
 * Supplies the enhancement menu title; otherwise the executable stem is used.
 *
 * A project may also define void fl_port_menu(void) to add its own rows with the
 * fl_menu_add_* functions below, on tab 3 (Game). It runs once on the SDL owner
 * thread while the menu is set up. A saved value is applied through the row's
 * callback as the row is added. */
void fl_menu_init(SDL_Window *window, const char *game, FlMenuCapture capture, void *userdata);
void fl_menu_shutdown(void);
void fl_menu_add_choice(const char *id, int tab, const char *label, const char *help,
                        const char *choices, int initial, const char *locked,
                        FlMenuChange change, void *userdata);
void fl_menu_add_range(const char *id, int tab, const char *label, const char *help,
                       int initial, int min, int max, int step, const char *suffix,
                       FlMenuChange change, void *userdata);
void fl_menu_add_action(const char *id, int tab, const char *label, const char *help,
                        FlMenuChange action, void *userdata);
void fl_menu_set_choices(const char *id, const char *choices, int selected);
void fl_menu_remove_rows(const char *prefix);
void fl_menu_status(const char *message);
void fl_menu_pick_disc(FlMenuFile chosen, void *userdata);
/* All functions above and event/tick run on the SDL owner thread. */
int fl_menu_event(const SDL_Event *event);
void fl_menu_tick(void);
void fl_menu_close(void);
/* May be read from guest/presentation threads. Suppress held controls until release. */
int fl_menu_open(void);
int fl_menu_key_blocked(SDL_Scancode scancode);
int fl_menu_mouse_blocked(int button);
/* UI test/software fallback: caller frees the returned RGBA32 surface. */
SDL_Surface *fl_menu_surface(void);
#ifdef __cplusplus
}
#endif
