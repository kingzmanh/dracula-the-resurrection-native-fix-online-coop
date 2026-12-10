/* updates from a friend's PC (update.c) */
enum { UPD_SAME = 0, UPD_NEW = 1, UPD_NOFILE = 2 };   /* the server's answer */
void update_start(void (*logger)(const char *, ...));   /* reads ddraw.ini, starts asking in the background */
void update_overlay(WORD *buf, int w, int h);           /* the menu line, on the final picture */
void update_click(void);                                /* a left click reached the game's window */
void ddraw_restart(void);                               /* ddraw.c: start the game again, end this one */
