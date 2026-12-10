/* The co-op functions for the build without co-op (ddraw_nocoop.dll): they do
 * nothing, so ddraw.c and widescreen.c stay the same in both builds. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "coop.h"

void coop_install(void (*patch_import)(HMODULE, const char *, const char *, void *),
                  void (*logger)(const char *, ...)) {
    (void)patch_import;
    if (logger) logger("co-op: not in this build\n");
}
int coop_freeze_mouse(void) { return 0; }
int coop_key(UINT msg, WPARAM wp, LPARAM lp) { (void)msg; (void)wp; (void)lp; return 0; }
int coop_p2_has_mouse(void) { return 0; }
void coop_p2_mouse_move(int dx, int dy) { (void)dx; (void)dy; }
void coop_input_tick(void) {}
void coop_set_side(int extra) { (void)extra; }
void coop_overlay(WORD *buf, int w, int h) { (void)buf; (void)w; (void)h; }
void coop_movie_overlay(WORD *buf, int w, int h) { (void)buf; (void)w; (void)h; }
void coop_leave(void) {}
int coop_busy(void) { return 0; }
