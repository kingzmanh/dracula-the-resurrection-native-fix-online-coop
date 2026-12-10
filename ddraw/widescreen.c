/* Widescreen for Dracula: Resurrection, inside our ddraw.dll.
 *
 * The game keeps running at 640x480; the window shows a wider picture
 * (854x480 on a 16:9 monitor) with the game's own 640 columns in the middle.
 *
 * Panoramas: the exe's FNX_VR::Draw import (fnx_vr.dll, the panorama renderer)
 * is redirected here. After the game's own 640-wide render, the same view is
 * rendered again W pixels wide with a wider horizontal field of view and the
 * same focal length, so its middle 640 columns are the game's picture and the
 * rest is real extra view to the left and right.
 *
 * Still screens, menus and movies (pictures made for 640x480): the sides get a
 * soft, darkened glow made from the picture's own edge colours.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "widescreen.h"

#define THISCALL __attribute__((thiscall))
typedef void (THISCALL *draw_fn)(void *self, WORD *dst, float yaw, float pitch, float roll, float fov);
typedef int (THISCALL *init_res_fn)(void *self, float x, float y, float w, float h, int stride, float scale);

static draw_fn real_draw;
static init_res_fn init_res;
static WORD *wide_buf;
static int wide_w, wide_h = 480;
static int drawn_frame = -1;            /* the frame (flip count) of the last panorama render */
extern int ddraw_flip_count;

static void THISCALL my_draw(void *self, WORD *dst, float yaw, float pitch, float roll, float fov) {
    real_draw(self, dst, yaw, pitch, roll, fov);   /* the game's own 640x480 picture */
    if (wide_w <= 640 || !init_res || !wide_buf) return;
    /* the same view, wider: same focal length, so the middle 640 columns match */
    init_res(self, 0, 0, (float)wide_w, (float)wide_h, wide_w, 1.0f);
    real_draw(self, wide_buf, yaw, pitch, roll, (float)(2.0 * atan(tan(fov * 0.5) * wide_w / 640.0)));
    init_res(self, 0, 0, 640.0f, 480.0f, 640, 1.0f);
    drawn_frame = ddraw_flip_count;
}

int wide_panorama_this_frame(void) { return drawn_frame == ddraw_flip_count; }

void wide_set_width(int w) {
    if (w == wide_w) return;
    wide_w = w;
    free(wide_buf);
    wide_buf = w > 640 ? (WORD *)calloc((size_t)w * wide_h, sizeof(WORD)) : NULL;
    drawn_frame = -1;
}

void wide_install(void (*patch_import)(HMODULE, const char *, const char *, void *)) {
    HMODULE vr = GetModuleHandleA("fnx_vr.dll");
    if (!vr || real_draw) return;
    real_draw = (draw_fn)GetProcAddress(vr, "?Draw@FNX_VR@@QAEXPAGMMMM@Z");
    init_res = (init_res_fn)GetProcAddress(vr, "?Init_Resolution@FNX_VR@@QAEHMMMMHM@Z");
    if (real_draw && init_res)
        patch_import(GetModuleHandleA(NULL), "fnx_vr.dll", "?Draw@FNX_VR@@QAEXPAGMMMM@Z", (void *)my_draw);
}

/* -------------------------------------------------------------- composing */
static inline void unpack(WORD c, int *r, int *g, int *b) { *r = c >> 11; *g = (c >> 5) & 63; *b = c & 31; }

/* dst (W x h) = the game's 640-wide frame in the middle, plus the sides:
 * the wide panorama render, or a glow from the frame's edge colours */
void wide_compose(const WORD *src, int src_pitch, WORD *dst, int w, int h, int panorama) {
    int off = (w - 640) / 2, right = w - off - 640, x, y;
    if (panorama && wide_buf && wide_w == w && h == wide_h) {
        for (y = 0; y < h; y++) {
            memcpy(dst + y * w, wide_buf + y * w, w * sizeof(WORD));
            memcpy(dst + y * w + off, src + y * src_pitch, 640 * sizeof(WORD));
        }
        return;
    }
    {
        /* each row's average edge colour (16 columns), blurred over 33 rows */
        static int lr[480][3], rr[480][3];
        int band = 16, k, blur = 16;
        for (y = 0; y < h && y < 480; y++) {
            int sl[3] = { 0, 0, 0 }, sr[3] = { 0, 0, 0 }, r, g, b;
            const WORD *row = src + y * src_pitch;
            for (x = 0; x < band; x++) {
                unpack(row[x], &r, &g, &b); sl[0] += r; sl[1] += g; sl[2] += b;
                unpack(row[639 - x], &r, &g, &b); sr[0] += r; sr[1] += g; sr[2] += b;
            }
            for (k = 0; k < 3; k++) { lr[y][k] = sl[k]; rr[y][k] = sr[k]; }
        }
        for (y = 0; y < h && y < 480; y++) {
            int al[3] = { 0, 0, 0 }, ar[3] = { 0, 0, 0 }, n = 0, i;
            WORD *row = dst + y * w;
            for (i = y - blur; i <= y + blur; i++) {
                if (i < 0 || i >= h || i >= 480) continue;
                for (k = 0; k < 3; k++) { al[k] += lr[i][k]; ar[k] += rr[i][k]; }
                n++;
            }
            n *= band;
            for (x = 0; x < off; x++) {   /* 55% at the picture, 20% at the outer edge */
                int f = 20 + 35 * x / (off ? off : 1);
                row[x] = (WORD)(((al[0] * f / 100 / n) << 11) | ((al[1] * f / 100 / n) << 5) | (al[2] * f / 100 / n));
            }
            for (x = 0; x < right; x++) {
                int f = 55 - 35 * x / (right ? right : 1);
                row[off + 640 + x] = (WORD)(((ar[0] * f / 100 / n) << 11) | ((ar[1] * f / 100 / n) << 5) | (ar[2] * f / 100 / n));
            }
            memcpy(row + off, src + y * src_pitch, 640 * sizeof(WORD));
        }
    }
}
