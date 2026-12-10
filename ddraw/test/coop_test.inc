/* Automatic co-op test, built into test/ddraw_test.dll only (-DCOOP_TEST), included by coop.c.
 *
 * Two copies of the game run on a hidden desktop (test/hidden_run.c), one with
 * [test] role=host, one with role=join, linked over 127.0.0.1. Nobody touches them:
 *  - both skip every movie (a Space press each second: in co-op that is a skip vote);
 *  - the host plays player 1: on the title menu it clicks New Game, and once both
 *    games stand in the first panorama it presses Start (Esc) and leaves the menu
 *    again by its return icon, a few times, holding Esc for different times and once
 *    pressing it again inside the menu;
 *  - both log every screen they reach to ddraw.log ("test:" lines); the host writes
 *    PASS / FAIL lines and test_done.txt at the end.
 * The real mouse buttons are never read (the user's clicks must not reach the test). */

static int t_role;                 /* 1 host, 2 join */
static int t_step, t_cycle, t_fails;
static DWORD t_t0, t_since, t_last_space;
static int t_click_x = -1, t_click_y, t_click_armed;
static DWORD t_esc_up_at;
static const int *t_last_warp;
static int t_last_here = -1;
static int t_done_written;

#define TLOG(...) do { if (log_fn) { log_fn("test %6lu ms: ", GetTickCount() - t_t0); log_fn(__VA_ARGS__); } } while (0)

enum { TS_START, TS_LINK, TS_TO_GAME, TS_ESC, TS_MENU, TS_MENU_ESC2, TS_BACK, TS_DONE };

static int t_p2_on_my_screen(void) { return t_role == 1 ? linked && p2_here : joiner_here(); }

/* a point on a still screen where the game's click finds hotspot z */
static int t_find_zone(int z, int *x, int *y) {
    int px, py, yaw = 0, pitch = 0;
    for (py = 4; py < 480; py += 6)
        for (px = 4; px < 640; px += 6)
            if (zone_hit(px, py, &yaw, &pitch) == z) { *x = px; *y = py; return 1; }
    return 0;
}

static void t_click_zone(int z) {
    int x, y;
    if (!t_find_zone(z, &x, &y)) { TLOG("FAIL: no hotspot %d on %s\n", z, warp_name()); t_fails++; return; }
    G_MOUSE_X = x; G_MOUSE_Y = y;
    t_click_x = x; t_click_y = y; t_click_armed = 1;
    TLOG("host clicks hotspot %d at %d,%d on %s\n", z, x, y, warp_name());
}

static void t_key(UINT msg, WPARAM vk, LPARAM lp) { PostMessageA(ddraw_window(), msg, vk, lp); }

static void t_press_esc(DWORD hold) {
    TLOG("host presses Start (Esc), held %lu ms, on %s\n", hold, warp_name());
    t_key(WM_KEYDOWN, VK_ESCAPE, 0x00010001);
    t_esc_up_at = GetTickCount() + hold;
}

static void t_goto(int step) { t_step = step; t_since = GetTickCount(); }

/* [test] shots=1 (test/shots.sh): the host saves a few pictures of what it shows,
 * shot_<name>.bmp in the game folder, once each */
enum { SH_TITLE, SH_PANORAMA, SH_PAUSE, SH_COOP, SH_MOVIE };
static const char *const t_shot_names[] = { "title", "panorama", "pause", "coop", "movie" };
static int t_shot_id = -1, t_shot_wait, t_shots_taken;

static void t_want_shot(int id) {
    if (t_role != 1 || t_shot_id >= 0 || (t_shots_taken & (1 << id)) || !GetPrivateProfileIntA("test", "shots", 0, ini_path)) return;
    t_shot_id = id;
    t_shot_wait = 3;   /* a few presents later: the screen is drawn in full */
}

/* from ddraw.c, with the picture shown (overlays on) */
void t_shot(const WORD *buf, int w) {
    char path[MAX_PATH], name[32];
    FILE *f;
    if (t_shot_id < 0 || --t_shot_wait > 0) return;
    snprintf(name, sizeof name, "shot_%s.bmp", t_shot_names[t_shot_id]);
    game_dir_file(path, name);
    if ((f = fopen(path, "wb"))) {
        int row = (w * 3 + 3) & ~3, y, x;
        BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(54 + row * 480), 0, 0, 54 };
        BITMAPINFOHEADER ih = { sizeof ih, w, 480, 1, 24, BI_RGB, (DWORD)(row * 480), 0, 0, 0, 0 };
        BYTE *line = (BYTE *)calloc(row, 1);
        fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
        for (y = 479; y >= 0 && line; y--) {
            for (x = 0; x < w; x++) {
                WORD c = buf[y * w + x];
                line[x * 3] = (BYTE)((c & 31) << 3); line[x * 3 + 1] = (BYTE)(((c >> 5) & 63) << 2); line[x * 3 + 2] = (BYTE)((c >> 11) << 3);
            }
            fwrite(line, row, 1, f);
        }
        free(line);
        fclose(f);
        TLOG("saved %s (%d wide) on %s\n", name, w, warp_name());
    }
    t_shots_taken |= 1 << t_shot_id;
    t_shot_id = -1;
}

/* the button reads of Input_ReadMouse: only the test's own clicks */
static SHORT t_button(int vk) {
    if (vk == VK_LBUTTON && t_click_armed) {
        if (t_click_x >= 0) { G_MOUSE_X = t_click_x; G_MOUSE_Y = t_click_y; }
        t_click_armed = 0;
        return (SHORT)0x8001;
    }
    return 0;
}

static void t_init(void) {
    if (!t_role) {
        char r[16];
        GetPrivateProfileStringA("test", "role", "", r, sizeof r, ini_path);
        t_role = !_stricmp(r, "host") ? 1 : !_stricmp(r, "join") ? 2 : !_stricmp(r, "update") ? 3 : -1;   /* 3: update_test.sh (update.c does the rest) */
        t_t0 = GetTickCount();
    }
}

/* in movies (from the game's message loop): skip; with shot_movie=N (ms) the host
 * first lets the opening movies play until one has run that long and saves that
 * frame (then player 2 may give up joining: it tries again) */
static void t_movie(void) {
    static DWORD movie_t0, movie_last;
    DWORD now = GetTickCount();
    t_init();
    if (t_role < 0 || !ddraw_in_movie()) return;
    if (t_role == 1 && !(t_shots_taken & (1 << SH_MOVIE)) && GetPrivateProfileIntA("test", "shot_movie", 0, ini_path) > 0) {
        if (now - movie_last > 1500) movie_t0 = now;   /* a new movie */
        movie_last = now;
        if (now - movie_t0 > (DWORD)GetPrivateProfileIntA("test", "shot_movie", 0, ini_path)) t_want_shot(SH_MOVIE);
        return;
    }
    if (now - t_last_space < 1000) return;
    t_last_space = now;
    t_key(WM_KEYDOWN, VK_SPACE, 0x00390001);
    t_key(WM_KEYUP, VK_SPACE, 0xC0390001);
}

/* every frame, from coop_frame */
static void t_frame(void) {
    DWORD now = GetTickCount(), in = now - t_since;
    int here;
    t_init();
    if (t_role < 0 || t_role == 3) return;
    if (t_esc_up_at && now >= t_esc_up_at) { t_key(WM_KEYUP, VK_ESCAPE, 0xC0010001); t_esc_up_at = 0; }
    if ((const int *)G_WARP != t_last_warp) {
        t_last_warp = (const int *)G_WARP;
        TLOG("%s is on %s\n", t_role == 1 ? "host" : "joiner", warp_name());
    }
    here = t_p2_on_my_screen();
    if (here != t_last_here) {
        t_last_here = here;
        TLOG("%s: other game on the same screen: %s; P2 cursor moves/shows: %s\n", warp_name(),
             here ? "yes" : "no", here ? "yes" : "no");
    }
    switch (t_step) {
    case TS_START:
        if (t_role == 1) start_host();
        else { snprintf(addr_text, sizeof addr_text, "127.0.0.1"); start_join(); }
        page = PG_CLOSED;
        t_goto(TS_LINK);
        break;
    case TS_LINK:
        if (t_role == 1 && linked && is_menu_screen() && here && in > 1500) {
            if (in > 2200) t_want_shot(SH_TITLE);
            if (in > 3000 && t_shot_id < 0) { t_click_zone(1); t_goto(TS_TO_GAME); }   /* New Game */
        } else if (!(linked && is_menu_screen() && here)) t_since = now;
        if (linked && t_role == 2 && t_step == TS_LINK) { TLOG("joiner linked\n"); t_goto(TS_DONE); }
        else if (t_role == 2 && role == R_NONE && in > 3000) {   /* the host was not up yet (still in a movie): again */
            start_join();
            page = PG_CLOSED;
            t_since = now;
        }
        break;
    case TS_TO_GAME:
        if (is_vote_screen() && is_panorama() && here) {
            if (in > 2200) t_want_shot(SH_PANORAMA);
            if (in > 3000 && t_shot_id < 0) { TLOG("both in the first panorama (%s)\n", warp_name()); t_goto(TS_ESC); }
        } else {
            t_since = now;
            if (now - t_t0 > 150000) { TLOG("FAIL: never reached a panorama together\n"); t_fails++; t_goto(TS_DONE); }
        }
        break;
    case TS_ESC: {
        DWORD holds[4] = { 60, 250, 700, 120 };
        char h[64];
        if (in < 1500) break;
        GetPrivateProfileStringA("test", "holds", "", h, sizeof h, ini_path);   /* e.g. 20,30,40,10 */
        if (h[0]) sscanf(h, "%lu,%lu,%lu,%lu", &holds[0], &holds[1], &holds[2], &holds[3]);
        t_press_esc(holds[t_cycle % 4]);
        t_goto(TS_MENU);
        break;
    }
    case TS_MENU:
        if (is_menu_screen() && here) {
            if (t_cycle == 0 && in > 1800) t_want_shot(SH_PAUSE);
            if (t_cycle == 1 && in > 800 && !(t_shots_taken & (1 << SH_COOP)) && GetPrivateProfileIntA("test", "shots", 0, ini_path)) {
                page = PG_STATUS;   /* the co-op page, as the pause menu's "Co-op" opens it while hosting */
                if (in > 1800) t_want_shot(SH_COOP);
                break;
            }
            if (page == PG_STATUS && t_role == 1 && t_shot_id < 0) page = PG_CLOSED;
            if (in > 2500 && t_shot_id < 0) {
                TLOG("cycle %d: both on the menu\n", t_cycle);
                if (t_cycle % 4 == 2) { t_press_esc(150); t_goto(TS_MENU_ESC2); }   /* Start again, inside the menu */
                else { t_click_zone(0); t_goto(TS_BACK); }                     /* the return icon */
            }
        } else if (in > 10000) {
            TLOG("FAIL cycle %d: host on %s, other game %s it\n", t_cycle, warp_name(), here ? "on" : "NOT on");
            t_fails++;
            t_goto(TS_DONE);
        }
        break;
    case TS_MENU_ESC2:
        if (in > 2500) {
            TLOG("cycle %d: after Start inside the menu, host on %s, other game %s\n", t_cycle, warp_name(),
                 here ? "with it" : "NOT with it");
            if (is_menu_screen()) { t_click_zone(0); t_goto(TS_BACK); }
            else if (here) { t_goto(TS_BACK); t_since -= 5000; }
            else if (in > 10000) { TLOG("FAIL cycle %d: the other game did not follow\n", t_cycle); t_fails++; t_goto(TS_DONE); }
        }
        break;
    case TS_BACK:
        if (!is_menu_screen() && is_vote_screen() && here) {
            if (in > 2000) {
                TLOG("PASS cycle %d: both back on %s\n", t_cycle, warp_name());
                if (++t_cycle < GetPrivateProfileIntA("test", "cycles", 4, ini_path)) t_goto(TS_ESC); else t_goto(TS_DONE);
            }
        } else if (in > 12000) {
            TLOG("FAIL cycle %d: host on %s, other game %s it\n", t_cycle, warp_name(), here ? "on" : "NOT on");
            t_fails++;
            t_goto(TS_DONE);
        }
        break;
    case TS_DONE:
        if (t_role == 1 && !t_done_written) {
            t_done_written = 1;
            char path[MAX_PATH];
            FILE *f;
            TLOG("RESULT: %d cycles passed, %d failures\n", t_cycle, t_fails);
            game_dir_file(path, "test_done.txt");
            if ((f = fopen(path, "w"))) { fprintf(f, "%d %d\n", t_cycle, t_fails); fclose(f); }
        }
        break;
    }
}
