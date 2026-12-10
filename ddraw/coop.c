/* Online co-op for Dracula: Resurrection, inside our ddraw.dll.
 *
 * Two players, two PCs, each running the game. The host is player 1 and plays
 * with the mouse as usual; the one who joins is player 2. Both games show the
 * same thing: the host's game leads, and the joiner's game follows it:
 *  - the host streams its view, its cursor and the vote every frame (M_STATE);
 *  - every click, right click and key the host's game takes is sent as an
 *    event (M_EVENT) tagged with the screen it happened on; the joiner's game
 *    replays it at the same view/cursor as soon as it is on that screen too;
 *  - the joiner's mouse is player 2: a cursor of their own (the game's cursor
 *    with a blue dot); pushing it against a screen edge turns the shared view.
 *
 * Votes (decided on the host): a click on a hotspot is a vote; the game waits
 * for both. Same hotspot -> it happens; two different ones -> one of the two is
 * followed, picked at random (50/50). P2's right click agrees with P1's
 * choice; P1's right click cancels the vote. The winning click reaches the
 * host's game like any other click, so the joiner's game replays it.
 *
 * When player 2 joins, the host's save files are copied to them (theirs are
 * kept in "co-op backup"), so loading a save gives both the same game.
 *
 * Co-op is started from a "Co-op: Off/On" line added under Quit in the pause
 * menu, in the menu's own lettering (coop_art.h): host, or join an address.
 *
 * How it hooks in (addresses in the original Dracula.exe, see re/names):
 *  - Util_Nop (00404300), an empty function the game calls every frame just
 *    before it draws its cursor, jumps to coop_frame: messages, P2, the vote.
 *  - The exe's GetAsyncKeyState import: Input_ReadMouse (004124e0) reads the
 *    mouse buttons with it, so clicks can be held back, released, or replayed.
 *  - GetCursorPos (in ddraw.c) calls coop_input_tick first, where the joiner
 *    takes the host's view, cursor and events.
 *  - Which hotspot is under a point comes from the game's own hit tests,
 *    Vr_HotspotHitTestAngle (0040ef80) and Vr_HotspotHitTestRect (0040f0d0).
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "coop.h"
#include "coop_art.h"
#include "net.h"

/* ---------------------------------------------------------------- the game */
#define VA(a) ((BYTE *)exe_base + ((DWORD)(a) - 0x400000))
static HMODULE exe_base;

#define G_MOUSE_X    (*(int *)VA(0x53ffe0))      /* the game's cursor */
#define G_MOUSE_Y    (*(int *)VA(0x53ffe4))
#define G_PITCH      (*(int *)VA(0x4660d0))      /* view, 8192 units a turn, up = + */
#define G_YAW        (*(int *)VA(0x4660d4))      /* right = + */
#define G_MOUSE_DX   (*(int *)VA(0x53ffe8))      /* this frame's cursor movement */
#define G_MOUSE_DY   (*(int *)VA(0x53ffec))
#define G_PITCH_VEL  (*(int *)VA(0x4660d8))
#define G_YAW_VEL    (*(int *)VA(0x4660dc))
#define G_PITCH_MAX  (*(int *)VA(0x47ccc0))
#define G_YAW_MIN    (*(int *)VA(0x4660b4))      /* turn limits of some panoramas (-1: none) */
#define G_YAW_MAX    (*(int *)VA(0x4660b8))
#define G_FOV        (*(float *)VA(0x47d51c))    /* horizontal, degrees */
#define G_WARP       (*(int **)VA(0x47d64c))     /* [0] file name, [2] 0 = panorama, [3] tests, [4] test array */
#define G_NZONES     (*(int *)VA(0x4660e8))
#define G_ZONES      (*(BYTE **)VA(0x4660ec))    /* 0x50 bytes each, +0 state (2 = pointer over it) */
#define G_SCREEN     (*(WORD **)VA(0x466d48))    /* 640x480 RGB565 */
#define ZONE(i)      ((int *)(G_ZONES + (i) * 0x50))
#define TEST_SIZE    0x118
#define UNIT         (6.2831853 / 8192.0)

typedef int (__cdecl *hit_angle_fn)(int *zone, float yaw, float pitch);
typedef int (__cdecl *hit_rect_fn)(int *zone, int x, int y);
#define HIT_ANGLE ((hit_angle_fn)VA(0x40ef80))
#define HIT_RECT  ((hit_rect_fn)VA(0x40f0d0))
#define FRAME_HOOK VA(0x404300)
/* pictures: +0x104 width, +0x108 height, +0x11c 16-bit pixels (0 = transparent) */
#define PIC_LOAD     ((int *(__cdecl *)(const char *))VA(0x424d60))     /* Pic_LoadAny */
#define PIC_TO16     ((void (__cdecl *)(int *))VA(0x42d420))            /* Pic_ConvertTo16Bit */
#define PIC_FREE     ((void (__cdecl *)(int *))VA(0x428440))            /* Pic_Free */
#define FILE_SIZE    ((int (__cdecl *)(const char *))VA(0x414e50))      /* File_GetSize */
#define FILE_CACHE   ((void (__cdecl *)(const char *))VA(0x415400))     /* File_CacheInMemory */
#define FILE_UNCACHE ((void (__cdecl *)(const char *))VA(0x415640))     /* File_RemoveMemoryFile */

/* ---------------------------------------------------------------- settings, role */
static char ini_path[MAX_PATH];
static void (*log_fn)(const char *, ...);
enum { R_NONE, R_HOST, R_JOINER };
static int role;               /* this PC's part in co-op */
static int linked;             /* connected, and the two games agreed (M_HELLO) */

/* ---------------------------------------------------------------- screens */
static const char *warp_name(void) {
    int *w = G_WARP;
    const char *n, *s;
    if (!w || !w[0]) return "";
    n = (const char *)w[0];
    if ((s = strrchr(n, '\\'))) n = s + 1;
    if ((s = strrchr(n, '/'))) n = s + 1;
    return n;
}

static int is_menu_screen(void) { return !_stricmp(warp_name(), "interface.vr"); }

/* screens without voting: the pause menu and its pages, the title screens */
static int is_vote_screen(void) {
    static const char *menus[] = { "interface.vr", "load.vr", "save.vr", "quitte.vr",
                                   "debut.vr", "nouvellepartie.vr", "warp.vr", "insertcd.vr" };
    const char *n = warp_name();
    int i;
    if (role != R_HOST || !linked || !G_WARP || !*n || G_NZONES <= 0 || !G_ZONES) return 0;
    for (i = 0; i < (int)(sizeof menus / sizeof *menus); i++)
        if (!_stricmp(n, menus[i])) return 0;
    return 1;
}

static int is_panorama(void) { return G_WARP && G_WARP[2] == 0; }

/* a zone that does something when clicked: a [test] with its number */
static int zone_has_test(int z) {
    int *w = G_WARP, i;
    BYTE *t;
    if (!w || w[3] <= 0 || !w[4]) return 0;
    for (i = 0, t = (BYTE *)w[4]; i < w[3]; i++, t += TEST_SIZE)
        if (*(int *)t == z) return 1;
    return 0;
}

static double focal(void) {
    double fov = G_FOV > 1 && G_FOV < 179 ? G_FOV : 90.0;
    return 320.0 / tan(fov * 3.14159265 / 360.0);
}

/* view angles (game units) -> screen point; 0 if behind the camera */
static int view_to_point(int yaw, int pitch, double *x, double *y) {
    double f = focal();
    double ya = (G_YAW & 0x1fff) * UNIT, pa = G_PITCH * UNIT;
    double ty = (yaw & 0x1fff) * UNIT, tp = pitch * UNIT;
    double dx = cos(tp) * sin(ty), dy = sin(tp), dz = cos(tp) * cos(ty);
    double z = dx * cos(pa) * sin(ya) + dy * sin(pa) + dz * cos(pa) * cos(ya);
    double r = dx * cos(ya) - dz * sin(ya);
    double u = -dx * sin(pa) * sin(ya) + dy * cos(pa) - dz * sin(pa) * cos(ya);
    if (z <= 0.01) { *x = 320 + r * 1000; *y = 240 - u * 1000; return 0; }
    *x = 320 + f * r / z;
    *y = 240 - f * u / z;
    return 1;
}

/* screen point -> view angles (game units), the panorama renderer's projection */
static void point_to_view(int x, int y, int *yaw, int *pitch) {
    double f = focal();
    double u = (x - 320) / f, v = (240 - y) / f;
    double ya = (G_YAW & 0x1fff) * UNIT, pa = G_PITCH * UNIT;
    double fx = cos(pa) * sin(ya), fy = sin(pa), fz = cos(pa) * cos(ya);
    double rx = cos(ya), rz = -sin(ya);
    double ux = -sin(pa) * sin(ya), uy = cos(pa), uz = -sin(pa) * cos(ya);
    double dx = fx + u * rx + v * ux, dy = fy + v * uy, dz = fz + u * rz + v * uz;
    double y2 = atan2(dx, dz), p2 = atan2(dy, sqrt(dx * dx + dz * dz));
    int py = (int)floor(p2 / UNIT + 0.5);
    /* yaw next to the game's own value (not wrapped), so its turn limits still apply right */
    int turn = (((int)floor(y2 / UNIT + 0.5) - (G_YAW & 0x1fff)) & 0x1fff);
    if (turn >= 4096) turn -= 8192;
    *yaw = G_YAW + turn;
    if (py > G_PITCH_MAX) py = G_PITCH_MAX;
    if (py < -G_PITCH_MAX) py = -G_PITCH_MAX;
    *pitch = py;
}

/* the first clickable hotspot at a view (panoramas) or a screen point (still
 * screens), as the game's click picks it; -1: none. The game's hover states are kept. */
static int zone_hit(int x, int y, int *yaw, int *pitch) {
    int n = G_NZONES, i, found = -1, pano = is_panorama();
    int *saved;
    if (n <= 0 || !G_ZONES) return -1;
    saved = (int *)_alloca(n * sizeof(int));
    for (i = 0; i < n; i++) saved[i] = ZONE(i)[0];
    for (i = 0; i < n && found < 0; i++) {
        if (pano) HIT_ANGLE(ZONE(i), (float)((*yaw & 0x1fff) * UNIT), (float)((*pitch & 0x1fff) * UNIT + 1.570795));
        else HIT_RECT(ZONE(i), x, y);
        if (ZONE(i)[0] == 2 && zone_has_test(i)) found = i;
    }
    for (i = 0; i < n; i++) ZONE(i)[0] = saved[i];
    return found;
}

/* the hotspot under a screen point; for panoramas also the view that looks at it */
static int zone_at(int x, int y, int *yaw, int *pitch) {
    if (is_panorama()) point_to_view(x, y, yaw, pitch);
    return zone_hit(x, y, yaw, pitch);
}

/* the hotspot player 1 points at: the view centre, or the game's cursor */
static int p1_zone(void) {
    int yaw = G_YAW, pitch = G_PITCH;
    return zone_hit(G_MOUSE_X, G_MOUSE_Y, &yaw, &pitch);
}

/* ---------------------------------------------------------------- P2's cursor pictures
 * The same cursors the game shows player 1 (the screen's setcursordefault 0 / 1,
 * or a hotspot's own setcursor picture), loaded with the game's own loader,
 * with the red dot turned blue. */
typedef struct { char name[64]; int w, h; WORD *px; } sprite_t;
static sprite_t sprites[48];
static int nsprites;
static char cur_default[2][64] = { "CURSOR1.PCX", "CURSOR2.PCX" };
static const void *defaults_warp;

static WORD blue_dot(WORD c) {
    int r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
    if (r > 70 && r > g * 3 / 2 + 16 && r > b * 3 / 2 + 16) {   /* reddish: make it blue */
        int nr = b / 2, ng = g + (r - g) / 3, nb = r;
        if (ng > 255) ng = 255;
        return (WORD)(((nr >> 3) << 11) | ((ng >> 2) << 5) | (nb >> 3));
    }
    return c;
}

static void clean_name(const char *in, char *out, int n) {
    int i = 0;
    while (*in && !(isalnum((unsigned char)*in) || *in == '_')) in++;   /* leading separators */
    while (*in && *in != ',' && *in != '"' && *in > ' ' && i < n - 1) out[i++] = (char)toupper((unsigned char)*in++);
    out[i] = 0;
}

static const sprite_t *get_sprite(const char *raw) {
    char name[64];
    int i, *pic, n;
    clean_name(raw, name, sizeof name);
    if (!name[0]) return NULL;
    for (i = 0; i < nsprites; i++) if (!strcmp(sprites[i].name, name)) return sprites[i].px ? &sprites[i] : NULL;
    if (nsprites == (int)(sizeof sprites / sizeof *sprites)) return NULL;
    sprite_t *s = &sprites[nsprites++];
    memset(s, 0, sizeof *s);
    strcpy(s->name, name);
    if (FILE_SIZE(name) <= 0) { if (log_fn) log_fn("co-op: cursor %s not found\n", name); return NULL; }
    FILE_CACHE(name);
    pic = PIC_LOAD(name);
    FILE_UNCACHE(name);
    if (!pic) return NULL;
    PIC_TO16(pic);
    s->w = pic[0x104 / 4]; s->h = pic[0x108 / 4];
    n = s->w * s->h;
    if (n > 0 && n < 256 * 256 && pic[0x11c / 4]) {
        WORD *src = (WORD *)pic[0x11c / 4];
        s->px = (WORD *)malloc(n * sizeof(WORD));
        for (i = 0; i < n; i++) s->px[i] = src[i] ? blue_dot(src[i]) : 0;
    }
    PIC_FREE(pic);
    if (log_fn) log_fn("co-op: cursor %s %dx%d\n", name, s->w, s->h);
    return s->px ? s : NULL;
}

/* this screen's setcursordefault commands (they stay in force until changed, like in the game) */
static void scan_defaults(void) {
    int *w = G_WARP, i, j;
    BYTE *t;
    if ((const void *)w == defaults_warp) return;
    defaults_warp = w;
    if (!w || w[3] <= 0 || !w[4]) return;
    for (i = 0, t = (BYTE *)w[4]; i < w[3]; i++, t += TEST_SIZE) {
        int ncmd = *(int *)(t + 8);
        if (*(int *)t != -1) continue;   /* only the screen's entry commands ([test]=-1) */
        char **cmd = *(char ***)(t + 0xc);
        for (j = 0; cmd && j < ncmd; j++) {
            const char *c = cmd[j];
            if (!c || _strnicmp(c, "setcursordefault", 16)) continue;
            c += 16;
            while (*c && !isdigit((unsigned char)*c)) c++;
            if (*c == '0' || *c == '1') {
                int k = *c - '0';
                c++;
                clean_name(c, cur_default[k], sizeof cur_default[k]);
            }
        }
    }
}

/* the cursor for P2 over zone z (-1: over nothing) */
static const sprite_t *p2_sprite(int z) {
    int *w = G_WARP;
    scan_defaults();
    if (z >= 0 && w && z < w[3] && w[4]) {
        const char *own = (const char *)(w[4] + z * TEST_SIZE + 0x10);
        const sprite_t *s;
        if (*own && (s = get_sprite(own))) return s;
    }
    return get_sprite(cur_default[z >= 0 ? 1 : 0]);
}

/* ---------------------------------------------------------------- votes */
typedef struct { int has, zone, x, y, yaw, pitch; } vote_t;
static vote_t v1, v2;
enum { V_IDLE, V_SHOW, V_RELEASE };
static int vstate, winner, agreed;
static DWORD show_until, differ_until;
static const char *vote_warp;      /* the screen the vote is on */
static const coop_mask *note;      /* short message ("Nothing there") */
static DWORD note_until;

static int p2x = 400, p2y = 240;   /* player 2's cursor (game x; beyond 0..639 in widescreen panoramas) */
static int side;                   /* widescreen: extra columns on each side of the game's 640 */
void coop_set_side(int s) { side = s > 0 ? s : 0; }
static int side_now(void) { return is_panorama() ? side : 0; }
static int p2_over = -1;

/* turns the shared view (panoramas), within the game's own limits; on the
 * joiner's PC the turn is sent to the host, whose view everyone follows */
static int turn_ask_yaw, turn_ask_pitch;
static void turn_view(int dyaw, int dpitch) {
    if (!is_panorama() || (!dyaw && !dpitch)) return;
    if (role == R_JOINER) { turn_ask_yaw += dyaw; turn_ask_pitch += dpitch; return; }
    G_YAW += dyaw;
    if (G_YAW_MIN != -1 || G_YAW_MAX != -1) {
        if (G_YAW < G_YAW_MIN) G_YAW = G_YAW_MIN;
        if (G_YAW > G_YAW_MAX) G_YAW = G_YAW_MAX;
    }
    G_PITCH += dpitch;
    if (G_PITCH > G_PITCH_MAX) G_PITCH = G_PITCH_MAX;
    if (G_PITCH < -G_PITCH_MAX) G_PITCH = -G_PITCH_MAX;
}

/* moves P2's cursor; pushing past a screen edge turns the view (about 4 units a pixel,
 * so the picture follows the push) */
static void p2_move(int dx, int dy) {
    int nx = p2x + dx, ny = p2y + dy, tx = 0, ty = 0, lo = -side_now(), hi = 639 + side_now();
    if (nx < lo) { tx = nx - lo; nx = lo; }
    if (nx > hi) { tx = nx - hi; nx = hi; }
    if (ny < 0) { ty = -ny; ny = 0; }
    if (ny > 479) { ty = -(ny - 479); ny = 479; }
    p2x = nx; p2y = ny;
    turn_view(tx * 4, ty * 4);
}

static void reset_votes(void) {
    memset(&v1, 0, sizeof v1);
    memset(&v2, 0, sizeof v2);
    vstate = V_IDLE;
    vote_warp = NULL;
}

static void resolve(void) {
    agreed = v1.zone == v2.zone;
    winner = agreed ? 1 : 1 + (rand() & 1);
    differ_until = agreed ? 0 : GetTickCount() + 1000;   /* "Different choices..." */
    show_until = GetTickCount() + (agreed ? 800 : 2200);
    vstate = V_SHOW;
    if (log_fn) log_fn("vote: P1 zone %d, P2 zone %d -> %s, player %d\n", v1.zone, v2.zone,
                       agreed ? "agreed" : "different, random pick", winner);
}

static void p1_votes(void) {
    vote_t v;
    memset(&v, 0, sizeof v);
    v.zone = p1_zone();
    if (v.zone < 0) return;
    v.has = 1;
    v.x = G_MOUSE_X; v.y = G_MOUSE_Y;
    v.yaw = G_YAW; v.pitch = G_PITCH;   /* panoramas: P1 aims with the view centre */
    v1 = v;
    vote_warp = (const char *)G_WARP;
    if (v2.has) resolve();
}

/* host: player 2's vote, as their game found it */
static void p2_votes(const vote_t *v) {
    if (!v->has || v->zone < 0 || v->zone >= G_NZONES || !zone_has_test(v->zone)) return;
    v2 = *v;
    vote_warp = (const char *)G_WARP;
    if (v1.has) resolve();
}

static void show_note(const coop_mask *m, int ms) { note = m; note_until = GetTickCount() + ms; }

/* P1's view and cursor stand still once P1 has voted (P2 may still look around) */
int coop_freeze_mouse(void) { return role == R_HOST && linked && (v1.has || vstate != V_IDLE); }

/* ---------------------------------------------------------------- messages between the games */
#define PROTO      1
#define HELLO_ID   0x31435244   /* "DRC1" */
#define INJECTED   0x0C0D0001   /* lParam of a key message the joiner's game gets from the host */
enum { M_HELLO = 1, M_FILE, M_READY, M_STATE, M_EVENT, M_P2, M_BYE, M_SKIP, M_SKIPNOW };   /* M_SKIP: a skip vote, M_SKIPNOW: both voted */
enum { EV_CLICK = 1, EV_RCLICK, EV_KEY, EV_SKIP };
#pragma pack(push, 1)
typedef struct { DWORD id, proto, exe_size; } hello_t;
typedef struct {                       /* host -> joiner, every frame */
    char warp[32];
    int yaw, pitch, mx, my;
    BYTE voting, vstate, winner, agreed;
    int show_left, differ_left;
    vote_t v1, v2;
} state_t;
typedef struct {                       /* host -> joiner: something the host's game took */
    DWORD seq;
    char warp[32];
    BYTE kind;
    int yaw, pitch, mx, my;
    DWORD msg, wp, lp;
} event_t;
typedef struct {                       /* joiner -> host, every frame */
    char warp[32];
    int p2x, p2y, turn_yaw, turn_pitch;
    BYTE vote, agree;
    vote_t v;
} p2msg_t;
#pragma pack(pop)

static int hello_sent, saves_received;
static char fail_text[160];            /* why hosting / joining did not work */
static DWORD event_seq;
/* skipping a movie is a vote too: it skips when both pressed Space, on both PCs at once.
 * Movies are counted from the moment the games linked, so a vote is always for the same movie. */
static int movie_base;                 /* ddraw's movie count when linked */
static int skip_movie = -1, skip_me, skip_other;   /* the votes, and the movie they are for */
static int skip_now = -1;              /* joiner: the host said skip this movie (maybe not started here yet) */
/* joiner */
static state_t st;
static int have_state;
static event_t evq[512];
static int evq_head, evq_count;
static int pending_click;              /* EV_CLICK / EV_RCLICK for the game's next button read */
static DWORD pending_skip;             /* when the host skipped a movie */
static DWORD behind_since;             /* the host's next event is on a screen we are not on yet */
static DWORD missed_since;             /* ...while the host is back on ours: we missed that screen */
static int p2_vote_ask, p2_agree_ask;  /* the joiner's own clicks */
/* host */
static p2msg_t p2in;
static int have_p2in;
static int p2_here;                    /* P2's last message was from this screen (draw their cursor) */

static DWORD exe_file_size(void) {
    char path[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA a;
    GetModuleFileNameA(NULL, path, MAX_PATH);
    return GetFileAttributesExA(path, GetFileExInfoStandard, &a) ? a.nFileSizeLow : 0;
}

static void game_dir_file(char *out, const char *name) {
    char *p;
    GetModuleFileNameA(NULL, out, MAX_PATH);
    if ((p = strrchr(out, '\\'))) p[1] = 0;
    strcat(out, name);
}

static void end_session(const coop_mask *why) {
    if (role != R_NONE && log_fn) log_fn("co-op: session ended\n");
    net_stop();
    role = R_NONE; linked = 0; hello_sent = 0; have_state = 0; have_p2in = 0; p2_here = 0;
    evq_count = 0; pending_click = 0; pending_skip = 0; behind_since = missed_since = 0;
    skip_movie = -1; skip_me = skip_other = 0; skip_now = -1;
    reset_votes();
    if (why) show_note(why, 4000);
}

void coop_leave(void) {
    if (role == R_NONE) return;
    net_send(M_BYE, NULL, 0);
    end_session(NULL);
}

/* host: the first messages once player 2 is connected: who we are, our saves */
static void host_greet(void) {
    hello_t h = { HELLO_ID, PROTO, exe_file_size() };
    int n, sent = 0;
    net_send(M_HELLO, &h, sizeof h);
    for (n = 0; n <= 30; n++) {
        char name[32], path[MAX_PATH];
        FILE *f;
        snprintf(name, sizeof name, "Saved_%d.bin", n);
        game_dir_file(path, name);
        if ((f = fopen(path, "rb"))) {
            long size;
            char *buf;
            fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);
            if (size > 0 && size < (4 << 20) && (buf = (char *)malloc(32 + size))) {
                memset(buf, 0, 32);
                strcpy(buf, name);
                if (fread(buf + 32, 1, size, f) == (size_t)size) { net_send(M_FILE, buf, 32 + (int)size); sent++; }
                free(buf);
            }
            fclose(f);
        }
    }
    net_send(M_READY, NULL, 0);
    hello_sent = 1;
    if (log_fn) log_fn("co-op: greeted player 2, %d save files sent\n", sent);
}

/* joiner: keep our own saves in "co-op backup" before the host's replace them */
static void backup_saves(void) {
    char dir[MAX_PATH], pat[MAX_PATH];   /* "co-op backup" next to the game */
    WIN32_FIND_DATAA fd;
    HANDLE h;
    game_dir_file(dir, "co-op backup");
    CreateDirectoryA(dir, NULL);
    game_dir_file(pat, "Saved_*.bin");
    if ((h = FindFirstFileA(pat, &fd)) == INVALID_HANDLE_VALUE) return;
    do {
        char from[MAX_PATH], to[MAX_PATH];
        game_dir_file(from, fd.cFileName);
        snprintf(to, sizeof to, "%s\\%s", dir, fd.cFileName);
        MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

#ifdef COOP_TEST   /* test: events reach the joiner late and unevenly, like over the internet */
static DWORD evq_ready[512], evq_last_ready;
static DWORD t_event_delay(void) {
    static int jitter = -1;
    DWORD now = GetTickCount(), at;
    if (jitter < 0) jitter = GetPrivateProfileIntA("test", "jitter", 0, ini_path);
    at = now + (jitter > 0 ? (DWORD)(rand() % (jitter + 1)) : 0);
    if (at < evq_last_ready) at = evq_last_ready;   /* TCP keeps the order */
    return evq_last_ready = at;
}
#endif
static int same_warp(const char *w) { return G_WARP && !_stricmp(w, warp_name()); }

extern int ddraw_in_movie(void);
extern HWND ddraw_window(void);
extern int ddraw_movie_count(void);

static int movie_no(void) { return ddraw_movie_count() - movie_base; }   /* this session's movie number */

static void skip_vote(int movie, int mine) {
    if (skip_movie != movie) { skip_movie = movie; skip_me = skip_other = 0; }
    if (mine) skip_me = 1; else skip_other = 1;
}

static void skip_movie_now(void) {
    PostMessageA(ddraw_window(), WM_KEYUP, VK_SPACE, INJECTED);   /* what the game's movie loop waits for */
    skip_movie = -1; skip_me = skip_other = 0;
}

/* host: both want to skip: tell the joiner, and skip ours */
static void host_check_skip(void) {
    if (role == R_HOST && skip_me && skip_other && skip_movie == movie_no() && ddraw_in_movie()) {
        int m = skip_movie;
        net_send(M_SKIPNOW, &m, sizeof m);
        if (log_fn) log_fn("co-op: both skipped movie %d" "\n", m);
        skip_movie_now();
    }
}

/* takes what the other game sent; both roles */
static void pump_net(void) {
    static BYTE buf[(4 << 20) + 64];
    int type, len, s = net_state();
    if (role == R_NONE) return;
    if (s == NET_FAILED && !linked) {   /* hosting or joining did not work: the page says why */
        net_status(fail_text, sizeof fail_text);
        end_session(NULL);
        return;
    }
    if (s == NET_LOST || s == NET_FAILED) {
        end_session(role == R_HOST ? &msg_p2_left : &msg_p1_left);
        return;
    }
    if (role == R_HOST && s == NET_CONNECTED && !hello_sent) host_greet();
    while ((len = net_recv(&type, buf, sizeof buf)) >= 0) {
        switch (type) {
        case M_HELLO: {
            hello_t *h = (hello_t *)buf;
            if (len < (int)sizeof *h || h->id != HELLO_ID || h->proto != PROTO || h->exe_size != exe_file_size()) {
                if (log_fn) log_fn("co-op: the other game is a different version\n");
                net_send(M_BYE, NULL, 0);
                end_session(&msg_version);
                return;
            }
            if (role == R_HOST) { linked = 1; movie_base = ddraw_movie_count(); show_note(&msg_p2_joined, 3000); }
            else { hello_t me = { HELLO_ID, PROTO, exe_file_size() }; net_send(M_HELLO, &me, sizeof me); }
            break;
        }
        case M_FILE:
            if (role == R_JOINER && len > 32) {
                char path[MAX_PATH];
                FILE *f;
                buf[31] = 0;
                if (!saves_received) { backup_saves(); saves_received = 1; }
                if (!strncmp((char *)buf, "Saved_", 6) && !strchr((char *)buf, '\\') && !strchr((char *)buf, '/')) {
                    game_dir_file(path, (char *)buf);
                    if ((f = fopen(path, "wb"))) { fwrite(buf + 32, 1, len - 32, f); fclose(f); }
                }
            }
            break;
        case M_READY:
            if (role == R_JOINER) {
                if (!saves_received) { backup_saves(); saves_received = 1; }
                linked = 1;
                movie_base = ddraw_movie_count();
                show_note(&msg_connected, 3000);
            }
            break;
        case M_STATE:
            if (role == R_JOINER && len >= (int)sizeof st) { memcpy(&st, buf, sizeof st); st.warp[31] = 0; have_state = 1; }
            break;
        case M_EVENT:
            if (role == R_JOINER && len >= (int)sizeof(event_t) && evq_count < (int)(sizeof evq / sizeof *evq)) {
                memcpy(&evq[(evq_head + evq_count) % (sizeof evq / sizeof *evq)], buf, sizeof(event_t));
#ifdef COOP_TEST
                evq_ready[(evq_head + evq_count) % (sizeof evq / sizeof *evq)] = t_event_delay();
#endif
                evq_count++;
            }
            break;
        case M_P2:
            if (role == R_HOST && len >= (int)sizeof p2in) {
                p2msg_t *m = (p2msg_t *)buf;
                m->warp[31] = 0;
                if (!(p2_here = same_warp(m->warp))) break;
                p2in.p2x = m->p2x; p2in.p2y = m->p2y;
                p2in.turn_yaw += m->turn_yaw; p2in.turn_pitch += m->turn_pitch;
                if (m->vote) { p2in.vote = 1; p2in.v = m->v; }
                if (m->agree) p2in.agree = 1;
                have_p2in = 1;
            }
            break;
        case M_BYE:
            end_session(role == R_HOST ? &msg_p2_left : &msg_p1_left);
            return;
        case M_SKIP:      /* the other player's skip vote */
            if (len >= 4) {
                int m = *(int *)buf;
                if (role == R_HOST && (m != movie_no() || !ddraw_in_movie())) break;   /* that movie is over here */
                skip_vote(m, 0);
                host_check_skip();
            }
            break;
        case M_SKIPNOW:   /* joiner: both voted; skip that movie (now, or when it starts here) */
            if (role == R_JOINER && len >= 4) skip_now = *(int *)buf;
            break;
        }
    }
}

/* host: tell the joiner's game about something ours just took */
static void send_event(int kind, UINT msg, WPARAM wp, LPARAM lp) {
    event_t e;
    if (role != R_HOST || !linked) return;
    memset(&e, 0, sizeof e);
    e.seq = ++event_seq;
    snprintf(e.warp, sizeof e.warp, "%s", warp_name());
    e.kind = (BYTE)kind;
    e.yaw = G_YAW; e.pitch = G_PITCH; e.mx = G_MOUSE_X; e.my = G_MOUSE_Y;
    e.msg = msg; e.wp = (DWORD)wp; e.lp = (DWORD)lp;
#ifdef COOP_TEST
    if (log_fn) log_fn("ev> %lu kind %d msg %lx wp %lx on %s\n", e.seq, kind, (unsigned long)msg, (unsigned long)wp, e.warp);
#endif
    net_send(M_EVENT, &e, sizeof e);
}

static void send_state(void) {
    state_t s;
    DWORD now = GetTickCount();
    memset(&s, 0, sizeof s);
    snprintf(s.warp, sizeof s.warp, "%s", warp_name());
    s.yaw = G_YAW; s.pitch = G_PITCH; s.mx = G_MOUSE_X; s.my = G_MOUSE_Y;
    s.voting = (BYTE)is_vote_screen();
    s.vstate = (BYTE)vstate; s.winner = (BYTE)winner; s.agreed = (BYTE)agreed;
    s.show_left = show_until > now ? (int)(show_until - now) : 0;
    s.differ_left = differ_until > now ? (int)(differ_until - now) : 0;
    s.v1 = v1; s.v2 = v2;
    net_send(M_STATE, &s, sizeof s);
}

/* ---------------------------------------------------------------- the joiner follows the host */
extern void ddraw_game_key(UINT msg, WPARAM wp, LPARAM lp);
extern int ddraw_in_movie(void);
extern HWND ddraw_window(void);

int coop_is_joiner(void) { return role == R_JOINER; }

/* called where the game reads the mouse (Input_ReadMouse, through GetCursorPos) */
void coop_input_tick(void) {
    if (role != R_JOINER) return;
    pump_net();
    if (!linked || role != R_JOINER) return;
    while (evq_count) {
#ifdef COOP_TEST
        if (GetTickCount() < evq_ready[evq_head]) break;   /* not here yet */
#endif
        event_t *e = &evq[evq_head];
        int free_key, here;
        e->warp[31] = 0;
        if (e->kind == EV_SKIP) {   /* not sent any more (skips are votes) */
            evq_head = (evq_head + 1) % (sizeof evq / sizeof *evq); evq_count--;
            continue;
        }
        /* P1's Start (Esc) reaches our game at once, on whatever screen (no vote,
         * no waiting); a key let go only clears the game's "held" flag, so it
         * never waits either (it may be tagged with the screen the host just left) */
        free_key = e->kind == EV_KEY && (e->wp == VK_ESCAPE || e->msg == WM_KEYUP);
        here = same_warp(e->warp);
        if (!here && !free_key) {        /* the host is ahead (a movie, a new screen): wait */
#ifdef COOP_TEST
            if (!behind_since && log_fn) log_fn("ev# %lu tagged %s waits, we are on %s\n", e->seq, e->warp, warp_name());
#endif
            DWORD now = GetTickCount();
            int i, later_here = 0;
            if (!behind_since) behind_since = now;
            for (i = 1; i < evq_count && !later_here; i++)
                later_here = same_warp(evq[(evq_head + i) % (sizeof evq / sizeof *evq)].warp);
            /* but if the host is back on our screen, or already did things on it, that
             * event's screen never came here (or is long gone): drop up to our screen,
             * or it would hold up everything after it for good */
            if (((have_state && same_warp(st.warp)) || later_here) && !ddraw_in_movie()) {
                if (!missed_since) missed_since = now;
                else if (now - missed_since > 4000) {
                    if (log_fn) log_fn("co-op: missed screen %s, dropping its events\n", e->warp);
                    while (evq_count && !same_warp(evq[evq_head].warp)) {
                        evq_head = (evq_head + 1) % (sizeof evq / sizeof *evq); evq_count--;
                    }
                    behind_since = missed_since = 0;
                    continue;
                }
            } else missed_since = 0;
            return;
        }
        behind_since = missed_since = 0;
        if (here) {
            G_YAW = e->yaw; G_PITCH = e->pitch; G_MOUSE_X = e->mx; G_MOUSE_Y = e->my;
            G_YAW_VEL = G_PITCH_VEL = 0;
        }
#ifdef COOP_TEST
        if (log_fn) log_fn("ev< %lu kind %d msg %lx wp %lx tagged %s, we are on %s\n", e->seq, e->kind, e->msg, e->wp, e->warp, warp_name());
#endif
        evq_head = (evq_head + 1) % (sizeof evq / sizeof *evq); evq_count--;
        if (e->kind == EV_KEY) {
            ddraw_game_key(e->msg, e->wp, e->lp);
            if (e->msg == WM_KEYDOWN) return;   /* the game sees the key held for a read, like on the host */
            continue;
        }
        pending_click = e->kind;   /* this read of the buttons gets the host's click */
        return;
    }
    behind_since = missed_since = 0;
    if (have_state && same_warp(st.warp)) {   /* the host's view and cursor */
        G_YAW = st.yaw; G_PITCH = st.pitch; G_MOUSE_X = st.mx; G_MOUSE_Y = st.my;
        G_YAW_VEL = G_PITCH_VEL = 0;
    }
}

/* the joiner is on the host's screen (P2's cursor moves and shows: every screen, menus too) */
static int joiner_here(void) { return role == R_JOINER && linked && have_state && same_warp(st.warp); }
static int joiner_voting(void) { return joiner_here() && st.voting; }

/* the mouse is player 2's on the joiner's PC (P1 follows the host) */
int coop_p2_has_mouse(void) { return role == R_JOINER && linked; }

/* mouse movement in desktop pixels; halved like the game does for player 1 */
static int mouse_ax, mouse_ay;
void coop_p2_mouse_move(int dx, int dy) {
    mouse_ax += dx; mouse_ay += dy;
    if (joiner_here()) p2_move(mouse_ax / 2, mouse_ay / 2);
    mouse_ax %= 2; mouse_ay %= 2;
}

/* ---------------------------------------------------------------- drawing
 * Into the game's 640x480 picture (the menu line), or onto the final picture
 * shown, which may be wider (widescreen): game x = 0 is column scr_off there. */
static WORD *scr;
static int scr_w = 640, scr_off;

static void blend(int x, int y, int r, int g, int b, int a) {
    WORD *p, c;
    int sr, sg, sb;
    x += scr_off;
    if (x < 0 || y < 0 || x >= scr_w || y >= 480 || a <= 0) return;
    p = scr + y * scr_w + x; c = *p;
    sr = (c >> 11) << 3; sg = ((c >> 5) & 63) << 2; sb = (c & 31) << 3;
    sr += (r - sr) * a / 255; sg += (g - sg) * a / 255; sb += (b - sb) * a / 255;
    *p = (WORD)(((sr >> 3) << 11) | ((sg >> 2) << 5) | (sb >> 3));
}

static void draw_mask(const coop_mask *m, int x0, int y0, int r, int g, int b) {
    int x, y;
    for (y = 0; y < m->h; y++)
        for (x = 0; x < m->w; x++) blend(x0 + x, y0 + y, r, g, b, m->a[y * m->w + x]);
}

static void shade(int x0, int y0, int x1, int y1, int a) {
    int x, y;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) blend(x, y, 0, 0, 0, a);
}

static void draw_message(const coop_mask *m) {
    int x = 320 - m->w / 2, y = 452 - m->h / 2;
    shade(x - 18, y - 6, x + m->w + 18, y + m->h + 6, 150);
    draw_mask(m, x, y, 152, 136, 112);
}

/* player 2's arrow: 0 = empty, 1 = outline, 2 = fill */
static const char *arrow[] = {
    "1", "11", "121", "1221", "12221", "122221", "1222221", "12222221", "122222221",
    "1222222221", "12222211111", "1221221", "121 1221", "11  1221", "1    1221", "     1221", "      11",
};

static void draw_arrow(int x0, int y0, int r, int g, int b) {
    int x, y;
    for (y = 0; y < (int)(sizeof arrow / sizeof *arrow); y++)
        for (x = 0; arrow[y][x]; x++) {
            if (arrow[y][x] == '1') blend(x0 + x, y0 + y, 0, 0, 0, 255);
            else if (arrow[y][x] == '2') blend(x0 + x, y0 + y, r, g, b, 255);
        }
}

static void draw_sprite(const sprite_t *sp, int cx, int cy) {
    int x, y, x0 = cx - sp->w / 2, y0 = cy - sp->h / 2;
    for (y = 0; y < sp->h; y++)
        for (x = 0; x < sp->w; x++) {
            WORD c = sp->px[y * sp->w + x];
            int px = x0 + x + scr_off, py = y0 + y;
            if (c && px >= 0 && py >= 0 && px < scr_w && py < 480) scr[py * scr_w + px] = c;
        }
}

static void draw_badge(int cx, int cy, const coop_mask *digit, int r, int g, int b, int pulse) {
    int x, y, rad = 10 + pulse;
    for (y = -rad - 1; y <= rad + 1; y++)
        for (x = -rad - 1; x <= rad + 1; x++) {
            double d = sqrt((double)(x * x + y * y));
            if (d <= rad - 2) blend(cx + x, cy + y, 0, 0, 0, 150);
            else if (d <= rad + 0.5) blend(cx + x, cy + y, r, g, b, 255);
        }
    draw_mask(digit, cx - digit->w / 2, cy - digit->h / 2, r, g, b);
}

/* where a vote is on screen: panoramas keep it on its hotspot as the view turns;
 * off screen it waits at the edge, on the side to turn to */
static void vote_pos(const vote_t *v, int *x, int *y) {
    double fx, fy, hw = 306 + side_now();
    if (!is_panorama()) { *x = v->x; *y = v->y; return; }
    if (!view_to_point(v->yaw, v->pitch, &fx, &fy) || fx < 320 - hw || fx > 320 + hw || fy < 14 || fy > 466) {
        double cx = fx - 320, cy = fy - 240, k = 1;
        if (fabs(cx) * 226 > fabs(cy) * hw) k = hw / fabs(cx); else if (cy != 0) k = 226 / fabs(cy);
        fx = 320 + cx * k; fy = 240 + cy * k;
    }
    *x = (int)fx; *y = (int)fy;
}

#define P1_COL 226, 70, 56
#define P2_COL 80, 150, 240

static int menu_hover(const coop_mask *m) {
    int x = G_MOUSE_X, y = G_MOUSE_Y;
    return x >= 590 - m->w - 10 && x <= 600 && y >= 382 && y <= 430;
}

static void draw_menu_line(void) {
    const coop_mask *m = &menu_coop;
    if (menu_hover(m)) draw_mask(m, 590 - m->w, 389, 232, 214, 170);
    else draw_mask(m, 590 - m->w, 389, 152, 136, 112);
}

/* ---------------------------------------------------------------- the co-op page
 * Opened from "Co-op" in the pause menu, drawn over the menu picture in the
 * menu's own lettering: host (port, router), or join (address, port), and how
 * it goes. The game's cursor works on it; its clicks and keys don't reach the
 * game, and the menu's own hotspots are switched off meanwhile. */
enum { PG_CLOSED, PG_MAIN, PG_HOSTSET, PG_JOIN, PG_STATUS };
enum { IT_HOST = 1, IT_JOIN, IT_ROUTER, IT_BACK, IT_COPY, IT_STOP, IT_CONNECT, IT_PASTE, IT_LEAVE, IT_START,
       IT_F_ADDR, IT_F_PORT, IT_ANOTHER };
typedef struct { const coop_mask *m; int y, id; } item_t;   /* centred at x 320, top at y */
typedef struct { int x0, x1, y, id; } field_t;                /* a text box */
static int page;
static item_t items[8];
static int nitems;
static field_t fields[2];
static int nfields, focus;                 /* focus: IT_F_ADDR / IT_F_PORT */
static char addr_text[64], port_text[8];   /* join: player 1's address; host: the address to give */
static int addr_edited;                    /* host: the address was typed, don't refill it */
static DWORD copied_until;

/* the host's addresses: the internet one (when the router opened the port),
 * VPNs (Radmin, ZeroTier, Tailscale, Hamachi) and the home network, best
 * first; "Another address" steps through them */
typedef struct { char ip[48], kind[32]; int rank; } host_addr_t;
static host_addr_t haddr[12];
static int nhaddr, haddr_pick;
static DWORD haddr_time;

static int private_ip(unsigned a, unsigned b) {
    return a == 10 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168);
}

static void add_haddr(const char *ip, const char *kind, int rank) {
    int i;
    for (i = 0; i < nhaddr; i++) if (!strcmp(haddr[i].ip, ip)) return;
    if (nhaddr == (int)(sizeof haddr / sizeof *haddr)) return;
    snprintf(haddr[nhaddr].ip, sizeof haddr[nhaddr].ip, "%s", ip);
    snprintf(haddr[nhaddr].kind, sizeof haddr[nhaddr].kind, "%s", kind);
    haddr[nhaddr].rank = rank;
    for (i = nhaddr++; i > 0 && haddr[i].rank < haddr[i - 1].rank; i--) {   /* keep best first */
        host_addr_t t = haddr[i]; haddr[i] = haddr[i - 1]; haddr[i - 1] = t;
    }
}

static int has_word(const WCHAR *w, const char *word) {
    char s[256], *p;
    if (!w) return 0;
    WideCharToMultiByte(CP_ACP, 0, w, -1, s, sizeof s, NULL, NULL);
    for (p = s; *p; p++) *p = (char)tolower((unsigned char)*p);
    return strstr(s, word) != NULL;
}

static void find_addresses(void) {
    ULONG len = 32768;
    IP_ADAPTER_ADDRESSES *list = (IP_ADAPTER_ADDRESSES *)malloc(len), *a;
    char ext[128], *colon;
    unsigned b[4];
    nhaddr = 0;
    /* what hosting found: the outside address, once the router opened the port */
    net_address(ext, sizeof ext);
    if ((colon = strrchr(ext, ':'))) *colon = 0;
    if (sscanf(ext, "%u.%u.%u.%u", &b[0], &b[1], &b[2], &b[3]) == 4 && !private_ip(b[0], b[1]) &&
        !(b[0] == 100 && b[1] >= 64 && b[1] < 128))
        add_haddr(ext, "Internet", 0);
    if (list && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     NULL, list, &len) == NO_ERROR) {
        for (a = list; a; a = a->Next) {
            IP_ADAPTER_UNICAST_ADDRESS *u;
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (u = a->FirstUnicastAddress; u; u = u->Next) {
                struct sockaddr_in *sin = (struct sockaddr_in *)u->Address.lpSockaddr;
                unsigned char *q = (unsigned char *)&sin->sin_addr;
                char ip[48];
                if (sin->sin_family != AF_INET || q[0] == 127 || (q[0] == 169 && q[1] == 254)) continue;
                snprintf(ip, sizeof ip, "%u.%u.%u.%u", q[0], q[1], q[2], q[3]);
                if (has_word(a->FriendlyName, "radmin") || has_word(a->Description, "radmin") || q[0] == 26)
                    add_haddr(ip, "Radmin VPN", 1);
                else if (has_word(a->FriendlyName, "zerotier") || has_word(a->Description, "zerotier"))
                    add_haddr(ip, "ZeroTier", 1);
                else if (has_word(a->Description, "tailscale") || (q[0] == 100 && q[1] >= 64 && q[1] < 128))
                    add_haddr(ip, "Tailscale", 1);
                else if (has_word(a->Description, "hamachi") || q[0] == 25)
                    add_haddr(ip, "Hamachi", 1);
                else if (private_ip(q[0], q[1])) add_haddr(ip, "Home network", 2);
                else add_haddr(ip, "Internet", 0);
            }
        }
    }
    free(list);
    if (haddr_pick >= nhaddr) haddr_pick = 0;
}

/* the address box follows the list until the host types in it */
static void refresh_host_address(int force) {
    DWORD now = GetTickCount();
    if (addr_edited && !force) return;
    if (force || now - haddr_time > 2000) { find_addresses(); haddr_time = now; }
    if (nhaddr) snprintf(addr_text, sizeof addr_text, "%s", haddr[haddr_pick].ip);
}


#define TEXT_COL 196, 182, 152
#define LABEL_COL 152, 136, 112
#define HOVER_COL 232, 214, 170

static int router_auto(void) { return GetPrivateProfileIntA("coop", "upnp", 1, ini_path); }
static int port_value(void) { int p = atoi(port_text); return p > 0 && p < 65536 ? p : 27500; }

/* the small text font (addresses, status) */
static int text_width(const char *s) {
    int w = 0;
    for (; *s; s++) if (*s >= 32 && *s < 127) w += text_glyphs[*s - 32].adv;
    return w;
}

static void draw_text_at(const char *s, int x, int y, int r, int g, int b) {
    for (; *s; s++) {
        const coop_glyph *gl;
        int i, j;
        if (*s < 32 || *s >= 127) continue;
        gl = &text_glyphs[*s - 32];
        for (j = 0; j < gl->h; j++)
            for (i = 0; i < gl->w; i++) blend(x + gl->x + i, y + gl->y + j, r, g, b, gl->a[j * gl->w + i]);
        x += gl->adv;
    }
}

/* centred; long lines are broken at spaces */
static void draw_text(const char *s, int y, int r, int g, int b) {
    char line[200];
    while (*s) {
        int n = 0, cut = 0;
        while (s[n] && n < (int)sizeof line - 1) {
            line[n] = s[n]; line[n + 1] = 0;
            if (text_width(line) > 560) break;
            if (s[n] == ' ') cut = n;
            n++;
        }
        if (s[n] && cut) n = cut;
        memcpy(line, s, n); line[n] = 0;
        draw_text_at(line, 320 - text_width(line) / 2, y, r, g, b);
        s += n;
        while (*s == ' ') s++;
        y += TEXT_LINE + 2;
    }
}

static void draw_label(const coop_mask *m, int y) { draw_mask(m, 320 - m->w / 2, y, LABEL_COL); }

static void add_item(const coop_mask *m, int y, int id) {
    items[nitems].m = m; items[nitems].y = y; items[nitems].id = id; nitems++;
}

static void add_field(int x0, int x1, int y, int id) {
    fields[nfields].x0 = x0; fields[nfields].x1 = x1; fields[nfields].y = y; fields[nfields].id = id; nfields++;
}

static int under_cursor(void) {
    int i, x = G_MOUSE_X, y = G_MOUSE_Y;
    for (i = 0; i < nitems; i++) {
        const item_t *it = &items[i];
        if (x >= 320 - it->m->w / 2 - 10 && x <= 320 + it->m->w / 2 + 10 && y >= it->y - 6 && y <= it->y + it->m->h + 6)
            return it->id;
    }
    for (i = 0; i < nfields; i++)
        if (x >= fields[i].x0 && x <= fields[i].x1 && y >= fields[i].y && y <= fields[i].y + 28) return fields[i].id;
    return 0;
}

static void page_layout(void) {
    nitems = nfields = 0;
    switch (page) {
    case PG_MAIN:
        add_item(&pg_host, 160, IT_HOST);
        add_item(&pg_join, 230, IT_JOIN);
        add_item(&pg_back, 330, IT_BACK);
        break;
    case PG_HOSTSET:
        add_field(270, 370, 150, IT_F_PORT);
        add_item(router_auto() ? &pg_router_auto : &pg_router_hand, 200, IT_ROUTER);
        add_item(&pg_start, 256, IT_START);
        add_item(&pg_back, 340, IT_BACK);
        break;
    case PG_JOIN:
        add_field(196, 444, 142, IT_F_ADDR);
        add_field(270, 370, 206, IT_F_PORT);
        add_item(&pg_paste, 244, IT_PASTE);
        add_item(&pg_connect, 282, IT_CONNECT);
        add_item(&pg_back, 350, IT_BACK);
        break;
    case PG_STATUS:
        if (role == R_HOST) {
            add_field(196, 444, 148, IT_F_ADDR);
            if (nhaddr > 1) add_item(&pg_another, 206, IT_ANOTHER);
            add_item(&pg_copy, 262, IT_COPY);
            add_item(&pg_stop, 312, IT_STOP);
            add_item(&pg_back, 362, IT_BACK);
        } else {
            if (role == R_JOINER) add_item(&pg_leave, 270, IT_LEAVE);
            add_item(&pg_back, 352, IT_BACK);
        }
        break;
    }
}

static void copy_text(const char *t) {
    HGLOBAL g;
    if (!OpenClipboard(ddraw_window())) return;
    EmptyClipboard();
    if ((g = GlobalAlloc(GMEM_MOVEABLE, strlen(t) + 1))) {
        memcpy(GlobalLock(g), t, strlen(t) + 1);
        GlobalUnlock(g);
        SetClipboardData(CF_TEXT, g);
    }
    CloseClipboard();
}

/* a typed character into the box that has the focus */
static void type_char(int c) {
    char *t = focus == IT_F_PORT ? port_text : addr_text;
    int cap = focus == IT_F_PORT ? (int)sizeof port_text : (int)sizeof addr_text;
    int n = (int)strlen(t);
    if (focus == IT_F_PORT ? !isdigit(c)
                           : !(isalnum(c) || c == '.' || c == ':' || c == '-' || c == '_' || c == '[' || c == ']'))
        return;
    if (n < cap - 1) { t[n] = (char)c; t[n + 1] = 0; }
    if (focus == IT_F_ADDR) addr_edited = 1;
}

static void erase_char(void) {
    char *t = focus == IT_F_PORT ? port_text : addr_text;
    if (t[0]) t[strlen(t) - 1] = 0;
    if (focus == IT_F_ADDR) addr_edited = 1;
}

/* paste into the box with the focus; "address:port" fills both on the join page */
static void paste_text(void) {
    HANDLE h;
    if (!OpenClipboard(ddraw_window())) return;
    if ((h = GetClipboardData(CF_TEXT))) {
        const char *t = (const char *)GlobalLock(h);
        if (t) {
            char *colon;
            if (focus == IT_F_PORT) port_text[0] = 0; else addr_text[0] = 0;
            for (; *t; t++) type_char((unsigned char)*t);
            if (page == PG_JOIN && focus == IT_F_ADDR && (colon = strrchr(addr_text, ':')) && strchr(addr_text, ':') == colon) {
                snprintf(port_text, sizeof port_text, "%s", colon + 1);
                *colon = 0;
            }
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
}

static void session_reset(void) {
    hello_sent = 0; saves_received = 0; linked = 0; evq_count = 0; event_seq = 0; fail_text[0] = 0;
    reset_votes();
}

static void save_port(void) {
    char p[8];
    snprintf(p, sizeof p, "%d", port_value());
    WritePrivateProfileStringA("coop", "port", p, ini_path);
}

static void start_host(void) {
    save_port();
    role = R_HOST;
    session_reset();
    addr_text[0] = 0; addr_edited = 0; haddr_pick = 0; haddr_time = 0;
    net_host(port_value(), router_auto());
    if (log_fn) log_fn("co-op: hosting (port %d)\n", port_value());
    page = PG_STATUS;
    focus = IT_F_ADDR;
}

static void start_join(void) {
    if (!addr_text[0]) { focus = IT_F_ADDR; return; }
    save_port();
    WritePrivateProfileStringA("coop", "address", addr_text, ini_path);
    role = R_JOINER;
    session_reset();
    net_join(addr_text, port_value());
    if (log_fn) log_fn("co-op: joining %s port %d\n", addr_text, port_value());
    page = PG_STATUS;
}

static void load_fields(void) {
    snprintf(port_text, sizeof port_text, "%d", GetPrivateProfileIntA("coop", "port", 27500, ini_path));
    GetPrivateProfileStringA("coop", "address", "", addr_text, sizeof addr_text, ini_path);
}

static void page_back(void) {
    if (page == PG_JOIN || page == PG_HOSTSET) page = PG_MAIN;
    else if (page == PG_STATUS && role == R_NONE) page = PG_MAIN;   /* after a failed start */
    else page = PG_CLOSED;                                          /* hosting goes on meanwhile */
}

static void page_click(void) {
    int id = under_cursor();
    switch (id) {
    case IT_HOST: load_fields(); page = PG_HOSTSET; focus = IT_F_PORT; break;
    case IT_JOIN: load_fields(); page = PG_JOIN; focus = IT_F_ADDR; break;
    case IT_ROUTER: WritePrivateProfileStringA("coop", "upnp", router_auto() ? "0" : "1", ini_path); break;
    case IT_START: start_host(); break;
    case IT_BACK: page_back(); break;
    case IT_COPY: {
        char a[96];
        snprintf(a, sizeof a, "%s:%d", addr_text, port_value());
        if (addr_text[0]) { copy_text(a); copied_until = GetTickCount() + 1500; }
        break;
    }
    case IT_STOP: case IT_LEAVE: coop_leave(); page = PG_MAIN; break;
    case IT_CONNECT: start_join(); break;
    case IT_PASTE: paste_text(); break;
    case IT_F_ADDR: case IT_F_PORT: focus = id; break;
    case IT_ANOTHER:
        if (nhaddr) haddr_pick = (haddr_pick + 1) % nhaddr;
        addr_edited = 0;
        refresh_host_address(1);
        break;
    }
}

/* keys while the page is open: typing in the boxes, Enter, Esc, Tab */
static void page_key(UINT msg, WPARAM wp) {
    if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) page_back();
        else if (wp == VK_RETURN) { if (page == PG_JOIN) start_join(); else if (page == PG_HOSTSET) start_host(); }
        else if (wp == VK_BACK) erase_char();
        else if (wp == VK_TAB && page == PG_JOIN) focus = focus == IT_F_ADDR ? IT_F_PORT : IT_F_ADDR;
        else if (wp == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) paste_text();
    } else if (msg == WM_CHAR && wp >= 32 && wp < 127 && (page == PG_JOIN || page == PG_HOSTSET || page == PG_STATUS))
        type_char((int)wp);
}

int coop_busy(void) { return page != PG_CLOSED || role != R_NONE; }

static void page_open(void) {
    page = role == R_NONE ? PG_MAIN : PG_STATUS;
    load_fields();
    focus = IT_F_ADDR;
}

static void draw_field(const field_t *f, const char *text) {
    char shown[80];
    int i, on = focus == f->id;
    for (i = f->x0; i <= f->x1; i++) { blend(i, f->y, LABEL_COL, on ? 255 : 150); blend(i, f->y + 28, LABEL_COL, on ? 255 : 150); }
    for (i = f->y; i <= f->y + 28; i++) { blend(f->x0, i, LABEL_COL, on ? 255 : 150); blend(f->x1, i, LABEL_COL, on ? 255 : 150); }
    shade(f->x0 + 1, f->y + 1, f->x1, f->y + 28, 110);
    snprintf(shown, sizeof shown, "%s%s", text, on && (GetTickCount() / 500) & 1 ? "_" : "");
    draw_text_at(shown, f->x0 + 8, f->y + 4, HOVER_COL);
}

static void draw_page(void) {
    const coop_mask *title;
    int i, hover;
    char status[256];
    DWORD now = GetTickCount();
    scr = G_SCREEN; scr_w = 640; scr_off = 0;
    shade(0, 0, 640, 480, 236);
    page_layout();
    title = page == PG_MAIN ? &pg_title : page == PG_HOSTSET ? &pg_title_hostset : page == PG_JOIN ? &pg_title_join
          : role == R_HOST ? &pg_title_host : role == R_JOINER ? &pg_title_join : &pg_title;
    draw_mask(title, 320 - title->w / 2, 60, LABEL_COL);
    hover = under_cursor();
    for (i = 0; i < nitems; i++) {
        const item_t *it = &items[i];
        if (it->id == hover) draw_mask(it->m, 320 - it->m->w / 2, it->y, HOVER_COL);
        else draw_mask(it->m, 320 - it->m->w / 2, it->y, LABEL_COL);
    }
    net_status(status, sizeof status);
    switch (page) {
    case PG_MAIN:
        draw_text("Player 1 hosts and plays as usual. Player 2 joins from another PC and has a cursor of their own. "
                  "Every choice is a vote.", 404, TEXT_COL);
        break;
    case PG_HOSTSET:
        draw_label(&pg_port, 126);
        draw_field(&fields[0], port_text);
        draw_text("Player 2 needs your address and this port. With \"automatic\", the game asks your router "
                  "to open the port.", 404, TEXT_COL);
        break;
    case PG_JOIN:
        draw_label(&pg_p1_address, 118);
        draw_field(&fields[0], addr_text);
        draw_label(&pg_port, 182);
        draw_field(&fields[1], port_text);
        draw_text("Type or paste the address player 1 sent you. Click a box to type in it.", 404, TEXT_COL);
        break;
    case PG_STATUS:
        if (role == R_HOST) {
            char line[96];
            refresh_host_address(0);
            draw_label(&pg_your_address, 124);
            draw_field(&fields[0], addr_text);
            if (addr_edited) snprintf(line, sizeof line, "Typed by you, port %d", port_value());
            else if (nhaddr) snprintf(line, sizeof line, "%s, port %d", haddr[haddr_pick].kind, port_value());
            else snprintf(line, sizeof line, "Port %d", port_value());
            draw_text(line, 182, TEXT_COL);
            draw_text(now < copied_until ? "Copied - send it to player 2" : linked ? "Player 2 joined" : status, 232, TEXT_COL);
            draw_text("Both on Radmin VPN or ZeroTier? Give that address. Can't connect over the internet? "
                      "Forward the port on your router, or use one of those VPNs.", 412, TEXT_COL);
        } else if (role == R_JOINER) draw_text(linked ? "Connected to Player 1" : status, 170, TEXT_COL);
        else draw_text(fail_text[0] ? fail_text : "Not connected", 170, TEXT_COL);
        break;
    }
}

/* ---------------------------------------------------------------- every frame */
#ifdef COOP_TEST
#include "test/coop_test.inc"
#endif

static int frame_seen = -1;
static int zones_kept;          /* the menu's hotspot count while the co-op page hides them */
static int *zones_off_warp;
extern int ddraw_flip_count;

static void __cdecl coop_frame(void) {
    DWORD now = GetTickCount();
    if (frame_seen == ddraw_flip_count) return;   /* the game calls this up to twice a frame */
    frame_seen = ddraw_flip_count;
    if (!G_SCREEN || !G_WARP) return;
    pump_net();
#ifdef COOP_TEST
    t_frame();
#endif

    if (is_menu_screen()) {   /* into the game's picture, under its cursor */
        scr = G_SCREEN; scr_w = 640; scr_off = 0;
        draw_menu_line();
        if (page == PG_STATUS && role == R_JOINER && linked) page = PG_CLOSED;   /* joined: the game goes on */
        if (page && !zones_off_warp) { zones_kept = G_NZONES; G_NZONES = 0; zones_off_warp = G_WARP; }
        if (page) draw_page();
    } else page = PG_CLOSED;
    if (!page && zones_off_warp) {   /* back on, on the same screen (another screen has its own) */
        if (zones_off_warp == G_WARP) G_NZONES = zones_kept;
        zones_off_warp = NULL;
    }

    if (role == R_HOST && linked) {
        if (vote_warp && vote_warp != (const char *)G_WARP) reset_votes();   /* the screen changed */
        if (have_p2in) { p2x = p2in.p2x; p2y = p2in.p2y; }   /* P2's cursor: every screen */
        if (is_vote_screen()) {
            if (have_p2in) {
                if (vstate == V_IDLE) {
                    turn_view(p2in.turn_yaw, p2in.turn_pitch);
                    if (p2in.vote) p2_votes(&p2in.v);
                    if (p2in.agree) {
                        if (v1.has) { v2 = v1; resolve(); }
                        else memset(&v2, 0, sizeof v2);   /* agree with no P1 vote: take P2's vote back */
                    }
                }
                p2in.turn_yaw = p2in.turn_pitch = 0; p2in.vote = p2in.agree = 0;
            }
            if (vstate == V_SHOW && now >= show_until) vstate = V_RELEASE;
            p2_over = zone_at(p2x, p2y, &(int){0}, &(int){0});
        } else {   /* menus: P2 only looks; nothing they did here counts later */
            reset_votes();
            p2in.turn_yaw = p2in.turn_pitch = 0; p2in.vote = p2in.agree = 0;
            p2_over = -1;
        }
        send_state();
    } else if (role == R_JOINER && linked) {
        p2msg_t m;
        memset(&m, 0, sizeof m);
        if (p2x < -side_now()) p2x = -side_now();   /* e.g. after leaving a panorama */
        if (p2x > 639 + side_now()) p2x = 639 + side_now();
        if (joiner_voting()) {
            p2_over = zone_at(p2x, p2y, &(int){0}, &(int){0});
            if (p2_vote_ask) {   /* our vote: the hotspot under P2's cursor, and the view to it */
                vote_t v;
                memset(&v, 0, sizeof v);
                v.zone = zone_at(p2x, p2y, &v.yaw, &v.pitch);
                if (v.zone < 0) show_note(&msg_nothing, 900);
                else {
                    v.has = 1; v.x = p2x; v.y = p2y;
                    if (!is_panorama()) { v.yaw = G_YAW; v.pitch = G_PITCH; }
                    m.vote = 1; m.v = v;
                }
            }
            m.agree = (BYTE)p2_agree_ask;
        } else p2_over = -1;
        p2_vote_ask = p2_agree_ask = 0;
        snprintf(m.warp, sizeof m.warp, "%s", warp_name());
        m.p2x = p2x; m.p2y = p2y;
        m.turn_yaw = turn_ask_yaw; m.turn_pitch = turn_ask_pitch;
        turn_ask_yaw = turn_ask_pitch = 0;
        net_send(M_P2, &m, sizeof m);
    }
}

/* during movies: who wants to skip */
void coop_movie_overlay(WORD *buf, int w, int h) {
    int who;
    if (role == R_NONE || !linked || h != 480 || skip_movie != movie_no() || (!skip_me && !skip_other)) return;
    scr = buf; scr_w = w; scr_off = (w - 640) / 2;
    who = skip_me ? (role == R_HOST ? 1 : 2) : (role == R_HOST ? 2 : 1);
    draw_message(who == 1 ? &msg_skip_p1 : &msg_skip_p2);
}

/* the votes, P2's cursor and the messages, drawn on the final picture
 * (w = 640, or wider for widescreen with the game's picture in the middle) */
void coop_overlay(WORD *buf, int w, int h) {
    DWORD now = GetTickCount();
    if (page) return;   /* the co-op page says it all */
    const vote_t *a = &v1, *b = &v2;
    int vs = vstate, win = winner, agr = agreed, voting = 0;
    DWORD shown = show_until, differ = differ_until;
    if (!G_WARP || h != 480) return;
    scr = buf; scr_w = w; scr_off = (w - 640) / 2;
    if (role == R_HOST && linked) voting = is_vote_screen();
    if (role == R_HOST ? linked && p2_here && !voting : joiner_here() && !st.voting) {   /* menus: P2's cursor, no vote */
        const sprite_t *sp = p2_sprite(-1);
        if (sp) draw_sprite(sp, p2x, p2y);
        else draw_arrow(p2x, p2y, 50, 90, 150);
    }
    if (role == R_JOINER && joiner_voting()) {   /* the vote as the host's game has it */
        voting = 1;
        a = &st.v1; b = &st.v2;
        vs = st.vstate; win = st.winner; agr = st.agreed;
        shown = now + st.show_left; differ = now + st.differ_left;
    }
    if (voting) {
        int x, y;
        int decided = vs == V_SHOW && now >= differ;   /* the other choice is no longer shown */
        if (a->has && !(decided && win == 2)) { vote_pos(a, &x, &y); draw_badge(x, y, &digit_1, P1_COL, 0); }
        if (b->has && !(decided && win == 1)) { vote_pos(b, &x, &y); draw_badge(x, y, &digit_2, P2_COL, 0); }
        {
            const sprite_t *sp = p2_sprite(p2_over);
            if (sp) draw_sprite(sp, p2x, p2y);
            else draw_arrow(p2x, p2y, p2_over >= 0 ? 80 : 50, p2_over >= 0 ? 150 : 90, p2_over >= 0 ? 240 : 150);
        }
        if (vs == V_SHOW || vs == V_RELEASE) {
            draw_message(agr ? &msg_agreed : now < differ ? &msg_differ : win == 1 ? &msg_follow_p1 : &msg_follow_p2);
            return;
        }
        if (a->has && !b->has) { draw_message(&msg_p2_turn); return; }
        if (b->has && !a->has) { draw_message(&msg_p1_turn); return; }
    }
    (void)shown;
    if (note && now < note_until) draw_message(note);
    else if (role == R_HOST && !linked) draw_message(&msg_wait_p2);
    else if (role == R_JOINER && linked && behind_since && now - behind_since > 2500) draw_message(&msg_wait_p1);
}

/* ---------------------------------------------------------------- GetAsyncKeyState */
static SHORT (WINAPI *real_GetAsyncKeyState)(int);
static int lb_was, rb_was;

static SHORT button_state(int vk, SHORT s, int edge) {
    if (role == R_JOINER && linked) {   /* our buttons are player 2's; the game gets the host's */
        if (edge && vk == VK_LBUTTON) p2_vote_ask = 1;
        if (edge && vk == VK_RBUTTON) p2_agree_ask = 1;
        if ((vk == VK_LBUTTON && pending_click == EV_CLICK) || (vk == VK_RBUTTON && pending_click == EV_RCLICK)) {
            pending_click = 0;
            return (SHORT)0x8001;
        }
        return 0;
    }
    if (page && G_WARP && is_menu_screen()) {   /* the co-op page is open: its clicks are its own */
        if (edge && vk == VK_LBUTTON) page_click();
        if (edge && vk == VK_RBUTTON) page_back();
        return 0;
    }
    if (vk == VK_RBUTTON) {
        if (role == R_HOST && linked && edge && (v1.has || v2.has) && vstate == V_IDLE) {   /* P1 cancels the vote */
            reset_votes();
            return 0;
        }
        return s;
    }
    if (G_WARP && is_menu_screen()) {
        if (edge && menu_hover(&menu_coop)) { page_open(); return 0; }
        return s;
    }
    if (!G_WARP || !is_vote_screen()) return s;
    if (vstate == V_RELEASE) {   /* point at the winner and let the game have the click */
        const vote_t *v = winner == 1 ? &v1 : &v2;
        if (is_panorama()) { G_YAW = v->yaw; G_PITCH = v->pitch; }
        else { G_MOUSE_X = v->x; G_MOUSE_Y = v->y; }
        reset_votes();
        return (SHORT)0x8001;
    }
    if (vstate == V_IDLE && edge) {
        p1_votes();
        if (!v1.has) return s;   /* not on a hotspot: an ordinary click */
    }
    return 0;   /* the click waits for the vote */
}

static SHORT WINAPI my_GetAsyncKeyState(int vk) {
    SHORT s = real_GetAsyncKeyState(vk), ret;
    if (GetForegroundWindow() != ddraw_window()) s = 0;   /* buttons are global: only ours when our window is in front */
#ifdef COOP_TEST
    s = t_button(vk);
#endif
    int down = (s & 0x8000) != 0, edge = 0;
    if (vk == VK_LBUTTON) { edge = down && !lb_was; lb_was = down; }
    else if (vk == VK_RBUTTON) { edge = down && !rb_was; rb_was = down; }
    else return s;
    ret = button_state(vk, s, edge);
    if ((ret & 1) && G_WARP && role == R_HOST && linked) {
        /* the game takes a click now, at this view: keep the view still for the rest
         * of this frame, so the hotspot it hits is the one the joiner's game hits */
        G_MOUSE_DX = G_MOUSE_DY = 0;
        G_YAW_VEL = G_PITCH_VEL = 0;
        send_event(vk == VK_LBUTTON ? EV_CLICK : EV_RCLICK, 0, 0, 0);
    }
    return ret;
}

/* ---------------------------------------------------------------- keys and the game's message loops */
/* keys reaching the game's window: the host forwards them, the joiner's own are dropped */
int coop_key(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_KEYDOWN && msg != WM_KEYUP && msg != WM_CHAR) return 0;
    if (page) {   /* the co-op page is open: keys are for it, not the game */
        page_key(msg, wp);
        return 1;
    }
    if (role == R_HOST && linked) { send_event(EV_KEY, msg, wp, lp); return 0; }
    if (role == R_JOINER && linked)
        return !(msg != WM_CHAR && (wp == VK_CONTROL || wp == VK_MENU || wp == VK_SHIFT));
    return 0;
}

/* PeekMessage / GetMessage of the game: movies read Space straight from here */
static BOOL (WINAPI *real_PeekMessageA)(LPMSG, HWND, UINT, UINT, UINT);
static BOOL (WINAPI *real_GetMessageA)(LPMSG, HWND, UINT, UINT);

static void filter_msg(MSG *m) {
    /* in co-op, Space in a movie is a vote to skip it; the game only sees the skip
     * when both voted (the injected one) */
    if (role != R_NONE && linked && m->wParam == VK_SPACE && m->lParam != INJECTED && ddraw_in_movie() &&
        (m->message == WM_KEYDOWN || m->message == WM_KEYUP || m->message == WM_CHAR)) {
        if (m->message == WM_KEYUP) {
            int mv = movie_no();
            skip_vote(mv, 1);
            net_send(M_SKIP, &mv, sizeof mv);
            host_check_skip();
        }
        m->message = WM_NULL;
        return;
    }
    if (role == R_JOINER && linked) {
        if ((m->message == WM_KEYDOWN || m->message == WM_KEYUP || m->message == WM_CHAR) &&
            m->lParam != INJECTED && m->wParam != VK_CONTROL && m->wParam != VK_MENU && m->wParam != VK_SHIFT)
            m->message = WM_NULL;   /* the joiner's keys are not the game's */
    }
}

/* inside movies too: the other player's skip (host: P2's M_SKIP; joiner: the host's
 * EV_SKIP, once our movie is playing) */
static void movie_tick(void) {
#ifdef COOP_TEST
    t_movie();
#endif
    if (role == R_NONE || !linked) return;
    pump_net();
    if (role == R_JOINER && skip_now >= 0 && ddraw_in_movie()) {
        if (movie_no() == skip_now) { skip_now = -1; skip_movie_now(); }
        else if (movie_no() > skip_now) skip_now = -1;   /* that one is over */
    }
}

static BOOL WINAPI my_PeekMessageA(LPMSG m, HWND w, UINT a, UINT b, UINT remove) {
    BOOL r;
    movie_tick();
    r = real_PeekMessageA(m, w, a, b, remove);
    if (r && (remove & PM_REMOVE)) filter_msg(m);
    return r;
}

static BOOL WINAPI my_GetMessageA(LPMSG m, HWND w, UINT a, UINT b) {
    BOOL r = real_GetMessageA(m, w, a, b);
    if (r > 0) filter_msg(m);
    return r;
}

/* ---------------------------------------------------------------- setup */
void coop_install(void (*patch_import)(HMODULE, const char *, const char *, void *),
                  void (*logger)(const char *, ...)) {
    char *p;
    BYTE *h;
    DWORD old;
    HMODULE u = GetModuleHandleA("user32.dll");
    static int done;
    if (done) return;
    done = 1;
    log_fn = logger;
    net_set_logger(logger);
    exe_base = GetModuleHandleA(NULL);
    GetModuleFileNameA(NULL, ini_path, MAX_PATH);
    if ((p = strrchr(ini_path, '\\'))) strcpy(p + 1, "ddraw.ini");
    srand(GetTickCount());

    /* the frame hook: Util_Nop is "ret" + 15 bytes of padding; check before patching */
    h = FRAME_HOOK;
    if (h[0] == 0xC3 && h[1] == 0x90 && h[4] == 0x90) {
        VirtualProtect(h, 5, PAGE_EXECUTE_READWRITE, &old);
        h[0] = 0xE9;
        *(DWORD *)(h + 1) = (DWORD)((BYTE *)coop_frame - (h + 5));
        VirtualProtect(h, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), h, 5);
    } else if (log_fn) log_fn("co-op: frame hook not installed (unexpected bytes)\n");

    real_GetAsyncKeyState = (void *)GetProcAddress(u, "GetAsyncKeyState");
    real_PeekMessageA = (void *)GetProcAddress(u, "PeekMessageA");
    real_GetMessageA = (void *)GetProcAddress(u, "GetMessageA");
    patch_import(exe_base, "USER32.dll", "GetAsyncKeyState", (void *)my_GetAsyncKeyState);
    patch_import(exe_base, "USER32.dll", "PeekMessageA", (void *)my_PeekMessageA);
    patch_import(exe_base, "USER32.dll", "GetMessageA", (void *)my_GetMessageA);
    if (log_fn) log_fn("co-op ready (online)\n");
}
