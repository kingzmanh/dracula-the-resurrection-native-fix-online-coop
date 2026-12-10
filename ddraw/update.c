/* Updates from a friend's PC, inside our ddraw.dll (both builds).
 *
 * The player whose PC has the newest fix runs "Dracula Update Server.exe"
 * (release/updater/server.c); it shares its ddraw.dll over TCP. When the game
 * starts here, a background thread asks that PC whether its ddraw.dll is a
 * different one from ours (size + CRC-32; the co-op and the no-co-op build each
 * get their own). If it is, the menu shows a line at its top in the co-op
 * page's lettering; clicking it downloads the file, checks it, puts it in place of
 * ours (a loaded DLL can be renamed, not overwritten: ours becomes ddraw.old,
 * deleted next start) and starts the game again.
 *
 * Which PC: ddraw.ini [update] server=, or else the address last joined for
 * co-op ([coop] address=); port [update] port= (27501). [update] check=0 turns it off.
 * Nothing is asked while in co-op or on the co-op page.
 *
 * Protocol (one request per connection), all little-endian:
 *   client: upd_req_t (want 0 = ask, 1 = send it)
 *   server: upd_ans_t, then for want 1 and status UPD_NEW the file's bytes.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "update.h"
#include "coop.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "coop_art.h"
#pragma GCC diagnostic pop

/* ---------------------------------------------------------------- the game */
#define VA(a) ((BYTE *)GetModuleHandleA(NULL) + ((DWORD)(a) - 0x400000))
#define G_MOUSE_X (*(int *)VA(0x53ffe0))
#define G_MOUSE_Y (*(int *)VA(0x53ffe4))
#define G_WARP    (*(int **)VA(0x47d64c))

static int on_menu(void) {
    int *w = G_WARP;
    const char *n, *s;
    if (!w || !w[0]) return 0;
    n = (const char *)w[0];
    if ((s = strrchr(n, '\\'))) n = s + 1;
    if ((s = strrchr(n, '/'))) n = s + 1;
    return !_stricmp(n, "interface.vr");
}

/* ---------------------------------------------------------------- state */
#pragma pack(push, 1)
typedef struct { char magic[4]; DWORD variant, size, crc, want; } upd_req_t;
typedef struct { char magic[4]; DWORD status, size, crc; char date[24]; } upd_ans_t;
#pragma pack(pop)
#define UPD_MAGIC "DFU1"
#ifdef TEST_BUILD_B   /* ddraw/test/update_test.sh: the same code as another file */
__attribute__((used)) static const char test_build_b[] = "update test build B";
#endif
#ifdef NO_COOP
#define VARIANT 1
#else
#define VARIANT 0
#endif

enum { U_NONE, U_READY, U_GETTING, U_FAILED, U_DONE };
static volatile LONG ustate;           /* what the menu line says */
static volatile LONG got_bytes, total_bytes;
static char new_date[24];
static char game_dir[MAX_PATH], dll_path[MAX_PATH], ini_path[MAX_PATH];
static char server[64];
static int port = 27501;
static DWORD my_size, my_crc;
static void (*log_fn)(const char *, ...);

static DWORD crc32_of(const BYTE *p, DWORD n) {
    static DWORD table[256];
    DWORD c = 0xFFFFFFFF, i;
    if (!table[1])
        for (i = 0; i < 256; i++) {
            DWORD k = i;
            int j;
            for (j = 0; j < 8; j++) k = k & 1 ? 0xEDB88320 ^ (k >> 1) : k >> 1;
            table[i] = k;
        }
    while (n--) c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}

static int read_file(const char *path, BYTE **data, DWORD *size) {
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD got = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    *size = GetFileSize(f, NULL);
    *data = (BYTE *)malloc(*size ? *size : 1);
    if (*data && !ReadFile(f, *data, *size, &got, NULL)) got = 0;
    CloseHandle(f);
    if (!*data || got != *size) { free(*data); *data = NULL; return 0; }
    return 1;
}

/* ---------------------------------------------------------------- talking to the server */
static SOCKET connect_server(void) {
    struct addrinfo hints, *res = NULL, *a;
    char ps[8];
    SOCKET s = INVALID_SOCKET;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(server, ps, &hints, &res)) return INVALID_SOCKET;
    for (a = res; a && s == INVALID_SOCKET; a = a->ai_next) {
        u_long nb = 1;
        fd_set w, e;
        struct timeval tv = { 2, 0 };
        s = socket(a->ai_family, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) continue;
        ioctlsocket(s, FIONBIO, &nb);   /* connect with a time limit: the server may be off */
        connect(s, a->ai_addr, (int)a->ai_addrlen);
        FD_ZERO(&w); FD_SET(s, &w); FD_ZERO(&e); FD_SET(s, &e);
        if (select(0, NULL, &w, &e, &tv) != 1 || !FD_ISSET(s, &w)) { closesocket(s); s = INVALID_SOCKET; continue; }
        nb = 0;
        ioctlsocket(s, FIONBIO, &nb);
        {
            DWORD ms = 15000;
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms);
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof ms);
        }
    }
    freeaddrinfo(res);
    return s;
}

static int recv_all(SOCKET s, void *buf, int n) {
    char *p = (char *)buf;
    while (n > 0) {
        int r = recv(s, p, n, 0);
        if (r <= 0) return 0;
        p += r; n -= r;
        if (ustate == U_GETTING) InterlockedExchangeAdd(&got_bytes, r);
    }
    return 1;
}

/* one request; 1: answered (ans filled) */
static SOCKET ask(DWORD want, upd_ans_t *ans) {
    upd_req_t q;
    SOCKET s = connect_server();
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    memcpy(q.magic, UPD_MAGIC, 4);
    q.variant = VARIANT; q.size = my_size; q.crc = my_crc; q.want = want;
    if (send(s, (const char *)&q, sizeof q, 0) != sizeof q || !recv_all(s, ans, sizeof *ans) ||
        memcmp(ans->magic, UPD_MAGIC, 4)) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    ans->date[sizeof ans->date - 1] = 0;
    return s;
}

/* ---------------------------------------------------------------- the background thread */
static volatile LONG want_download;
static int line_shown(void);
static int line_x0, line_x1;   /* game x of the clickable menu line */
#define LINE_Y 8               /* its top */
void update_click(void);

#ifdef COOP_TEST
/* test (ddraw/test/update_test.sh, [test] role=update): once the line is on the
 * menu, point at it and click, as a player would; after the restart, the check
 * says "up to date" and the test is over (test_done.txt) */
static void test_after_check(DWORD status) {
    char role[16], done[MAX_PATH];
    FILE *f;
    GetPrivateProfileStringA("test", "role", "", role, sizeof role, ini_path);
    if (_stricmp(role, "update")) return;
    if (status == UPD_NEW) {
        DWORD t0 = GetTickCount();
        while (!(line_shown() && line_x1 > line_x0) && GetTickCount() - t0 < 60000) Sleep(100);
        Sleep(1500);
        G_MOUSE_X = (line_x0 + line_x1) / 2; G_MOUSE_Y = LINE_Y + 8;
        Sleep(100);
        if (log_fn) log_fn("update test: clicking the menu line at %d,%d\n", G_MOUSE_X, G_MOUSE_Y);
        update_click();
        return;
    }
    snprintf(done, sizeof done, "%s\\test_done.txt", game_dir);
    if ((f = fopen(done, "w"))) { fprintf(f, "%lu\n", status); fclose(f); }
}
#endif

static int download(void) {
    upd_ans_t ans;
    BYTE *data;
    char tmp[MAX_PATH], old[MAX_PATH];
    HANDLE f;
    DWORD put = 0;
    SOCKET s = ask(1, &ans);
    if (s == INVALID_SOCKET) return 0;
    if (ans.status != UPD_NEW || !ans.size || ans.size > (16u << 20)) { closesocket(s); return 0; }
    total_bytes = (LONG)ans.size; got_bytes = 0;
    data = (BYTE *)malloc(ans.size);
    if (!data || !recv_all(s, data, (int)ans.size)) { closesocket(s); free(data); return 0; }
    closesocket(s);
    if (crc32_of(data, ans.size) != ans.crc || ans.size < 2 || data[0] != 'M' || data[1] != 'Z') {
        if (log_fn) log_fn("update: the file did not arrive whole\n");
        free(data);
        return 0;
    }
    snprintf(tmp, sizeof tmp, "%s\\ddraw.new", game_dir);
    snprintf(old, sizeof old, "%s\\ddraw.old", game_dir);
    f = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { free(data); return 0; }
    WriteFile(f, data, ans.size, &put, NULL);
    CloseHandle(f);
    free(data);
    if (put != ans.size) { DeleteFileA(tmp); return 0; }
    /* ours is in use: it can be renamed out of the way, and the new one put in its name */
    DeleteFileA(old);
    if (!MoveFileExA(dll_path, old, MOVEFILE_REPLACE_EXISTING)) { DeleteFileA(tmp); return 0; }
    if (!MoveFileExA(tmp, dll_path, MOVEFILE_REPLACE_EXISTING)) { MoveFileExA(old, dll_path, MOVEFILE_REPLACE_EXISTING); return 0; }
    if (log_fn) log_fn("update: installed the new ddraw.dll (%s)\n", ans.date);
    return 1;
}

static DWORD WINAPI update_thread(void *unused) {
    WSADATA wd;
    DWORD next = 0;
    WSAStartup(MAKEWORD(2, 2), &wd);
    for (;;) {
        if (want_download) {
            want_download = 0;
            InterlockedExchange(&ustate, U_GETTING);
            if (download()) { InterlockedExchange(&ustate, U_DONE); Sleep(1200); ddraw_restart(); }
            InterlockedExchange(&ustate, U_FAILED);
        }
        /* ask now and then while nothing was found (the server may be started later) */
        if (ustate == U_NONE && GetTickCount() >= next && !coop_busy()) {
            upd_ans_t ans;
            SOCKET s = ask(0, &ans);
            if (s != INVALID_SOCKET) {
                closesocket(s);
                if (ans.status == UPD_NEW) {
                    memcpy(new_date, ans.date, sizeof new_date);
                    InterlockedExchange(&ustate, U_READY);
                    if (log_fn) log_fn("update: %s has a different ddraw.dll (%s)\n", server, ans.date);
                } else if (log_fn) log_fn("update: %s says ours is %s\n", server, ans.status == UPD_SAME ? "up to date" : "not shared there");
#ifdef COOP_TEST
                test_after_check(ans.status);
#endif
            }
            next = GetTickCount() + 60000;
        }
        Sleep(250);
    }
    return 0;
}

/* ---------------------------------------------------------------- the menu line */
static WORD *scr;
static int scr_w, scr_off;
static char line_text[96];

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

static int line_shown(void) {
    LONG u = ustate;
    return u != U_NONE && on_menu() && !coop_busy();
}

static int hover(void) {
    int x = G_MOUSE_X, y = G_MOUSE_Y;
    return x >= line_x0 - 6 && x <= line_x1 + 6 && y >= LINE_Y - 4 && y <= LINE_Y + TEXT_LINE + 4;
}

void update_overlay(WORD *buf, int w, int h) {
    LONG u = ustate;
    int x, y, r, g, b;
    if (h != 480 || !line_shown()) return;
    scr = buf; scr_w = w; scr_off = (w - 640) / 2;
    if (u == U_READY) snprintf(line_text, sizeof line_text, "A new Dracula Fix is ready (%s) - click here to update", new_date);
    else if (u == U_GETTING)
        snprintf(line_text, sizeof line_text, "Downloading the update... %d%%",
                 total_bytes ? (int)((LONGLONG)got_bytes * 100 / total_bytes) : 0);
    else if (u == U_DONE) snprintf(line_text, sizeof line_text, "Updated - starting the game again...");
    else snprintf(line_text, sizeof line_text, "The update did not work - click here to try again");
    line_x0 = 320 - text_width(line_text) / 2;
    line_x1 = line_x0 + text_width(line_text);
    for (y = LINE_Y - 4; y < LINE_Y + TEXT_LINE + 4; y++)   /* a soft dark band so it reads on any picture */
        for (x = line_x0 - 14; x < line_x1 + 14; x++) blend(x, y, 0, 0, 0, 150);
    if ((u == U_READY || u == U_FAILED) && hover()) { r = 255; g = 236; b = 190; }
    else { r = 214; g = 190; b = 140; }
    draw_text_at(line_text, line_x0, LINE_Y, r, g, b);
#ifdef COOP_TEST
    {   /* test: one picture of the menu with the line, update_line.bmp (24-bit) */
        static int saved;
        if (u == U_READY && ++saved == 90) {   /* after the menu has faded in */
            char path[MAX_PATH];
            FILE *f;
            snprintf(path, sizeof path, "%s\\update_line.bmp", game_dir);
            if ((f = fopen(path, "wb"))) {
                int row = (w * 3 + 3) & ~3, yy, xx;
                BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(54 + row * 480), 0, 0, 54 };
                BITMAPINFOHEADER ih = { sizeof ih, w, 480, 1, 24, BI_RGB, (DWORD)(row * 480), 0, 0, 0, 0 };
                BYTE *line = (BYTE *)calloc(row, 1);
                fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
                for (yy = 479; yy >= 0 && line; yy--) {
                    for (xx = 0; xx < w; xx++) {
                        WORD c = buf[yy * w + xx];
                        line[xx * 3] = (BYTE)((c & 31) << 3); line[xx * 3 + 1] = (BYTE)(((c >> 5) & 63) << 2); line[xx * 3 + 2] = (BYTE)((c >> 11) << 3);
                    }
                    fwrite(line, row, 1, f);
                }
                free(line);
                fclose(f);
            }
        }
    }
#endif
}

/* a left click reached the game's window */
void update_click(void) {
    LONG u = ustate;
    if ((u == U_READY || u == U_FAILED) && line_shown() && hover()) {
        if (log_fn) log_fn("update: downloading from %s\n", server);
        want_download = 1;
        InterlockedExchange(&ustate, U_GETTING);
    }
}

/* what an update left behind (the game that put it there may still be ending) */
static DWORD WINAPI remove_old(void *unused) {
    char old[MAX_PATH];
    int i;
    snprintf(old, sizeof old, "%s\\ddraw.old", game_dir);
    for (i = 0; i < 20 && GetFileAttributesA(old) != INVALID_FILE_ATTRIBUTES && !DeleteFileA(old); i++) Sleep(500);
    return 0;
}

void update_start(void (*logger)(const char *, ...)) {
    char *p;
    BYTE *data;
    static int done;
    HMODULE me = NULL;
    if (done) return;
    done = 1;
    log_fn = logger;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)update_start, &me);
    GetModuleFileNameA(me, dll_path, MAX_PATH);
    snprintf(game_dir, sizeof game_dir, "%s", dll_path);
    if ((p = strrchr(game_dir, '\\'))) *p = 0;
    snprintf(ini_path, sizeof ini_path, "%s\\ddraw.ini", game_dir);
    CloseHandle(CreateThread(NULL, 0, remove_old, NULL, 0, NULL));
    if (!GetPrivateProfileIntA("update", "check", 1, ini_path)) return;
    GetPrivateProfileStringA("update", "server", "", server, sizeof server, ini_path);
    if (!server[0]) GetPrivateProfileStringA("coop", "address", "", server, sizeof server, ini_path);
    port = GetPrivateProfileIntA("update", "port", 27501, ini_path);
    if (!server[0]) { if (log_fn) log_fn("update: no server address, not checking\n"); return; }
    if (!read_file(dll_path, &data, &my_size)) return;
    my_crc = crc32_of(data, my_size);
    free(data);
    if (log_fn) log_fn("update: will ask %s port %d (ours: %lu bytes, crc %08lx)\n", server, port, my_size, my_crc);
    CloseHandle(CreateThread(NULL, 0, update_thread, NULL, 0, NULL));
}
