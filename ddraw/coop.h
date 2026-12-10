/* online co-op (coop.c) */
void coop_install(void (*patch_import)(HMODULE, const char *, const char *, void *),
                  void (*logger)(const char *, ...));
int coop_freeze_mouse(void);              /* 1: player 1's mouse movement is held while a vote is open */
int coop_key(UINT msg, WPARAM wp, LPARAM lp);   /* 1: don't pass this key to the game */
int coop_p2_has_mouse(void);              /* 1: this PC is player 2: the mouse moves P2's cursor */
void coop_p2_mouse_move(int dx, int dy);
void coop_input_tick(void);               /* where the game reads the mouse: the joiner follows the host */
void coop_set_side(int extra);            /* widescreen: extra columns on each side of the game's 640 */
void coop_overlay(WORD *buf, int w, int h);   /* draws the votes, P2's cursor and messages on the final picture */
void coop_movie_overlay(WORD *buf, int w, int h);   /* during movies: the skip vote */
void coop_leave(void);
int coop_busy(void);                      /* 1: in co-op, or the co-op page is open */                    /* ends co-op (tells the other game) */
