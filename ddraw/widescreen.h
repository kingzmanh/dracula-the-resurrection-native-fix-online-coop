/* widescreen (widescreen.c) */
void wide_install(void (*patch_import)(HMODULE, const char *, const char *, void *));
void wide_set_width(int w);              /* the presented width (640 = off) */
int wide_panorama_this_frame(void);      /* 1: this frame was a panorama (wide render ready) */
void wide_compose(const WORD *src, int src_pitch, WORD *dst, int w, int h, int panorama);
