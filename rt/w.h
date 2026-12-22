/* Window manager + GDI shared definitions. */
#pragma once
#include "rt.h"

typedef struct { int l, t, r, b; } Rc;
static inline int rc_empty(const Rc *r) { return r->r <= r->l || r->b <= r->t; }
static inline Rc rc_make(int l, int t, int r, int b) { Rc x = { l, t, r, b }; return x; }
static inline Rc rc_isect(Rc a, Rc b) { Rc r = { a.l > b.l ? a.l : b.l, a.t > b.t ? a.t : b.t, a.r < b.r ? a.r : b.r, a.b < b.b ? a.b : b.b }; if (rc_empty(&r)) r.l = r.t = r.r = r.b = 0; return r; }
static inline Rc rc_union(Rc a, Rc b) { if (rc_empty(&a)) return b; if (rc_empty(&b)) return a; Rc r = { a.l < b.l ? a.l : b.l, a.t < b.t ? a.t : b.t, a.r > b.r ? a.r : b.r, a.b > b.b ? a.b : b.b }; return r; }
static inline Rc rc_off(Rc a, int dx, int dy) { Rc r = { a.l + dx, a.t + dy, a.r + dx, a.b + dy }; return r; }
static inline int rc_in(const Rc *r, int x, int y) { return x >= r->l && x < r->r && y >= r->t && y < r->b; }
static inline Rc grect(uint32_t p) { Rc r = { (int32_t)RD32(p), (int32_t)RD32(p + 4), (int32_t)RD32(p + 8), (int32_t)RD32(p + 12) }; return r; }
static inline void prect(uint32_t p, Rc r) { WR32(p, r.l); WR32(p + 4, r.t); WR32(p + 8, r.r); WR32(p + 12, r.b); }

/* rectangle-list region */
#define RGN_MAX 64
typedef struct { int n; Rc r[RGN_MAX]; } Rgn;
void rgn_set(Rgn *g, Rc r);
void rgn_isect_rc(Rgn *g, Rc r);
void rgn_sub_rc(Rgn *g, Rc r);
void rgn_add_rc(Rgn *g, Rc r);
void rgn_isect(Rgn *g, const Rgn *o);
void rgn_sub(Rgn *g, const Rgn *o);
void rgn_union(Rgn *g, const Rgn *o);
Rc rgn_box(const Rgn *g);
void rgn_offset(Rgn *g, int dx, int dy);

/* 8-bit pixel surface (or 1-bit stored one byte per pixel) */
typedef struct Surf {
    uint8_t *pix;
    int w, h, pitch;
    int mono;            /* 1: monochrome bitmap (0/1 values) */
    int own;             /* pix allocated with malloc */
    uint32_t gaddr;      /* guest address of pixels if in guest memory */
} Surf;
Surf *surf_new(int w, int h, int mono);
Surf *surf_wrap_guest(uint32_t gaddr, int w, int h, int pitch);
void surf_free(Surf *s);
void surf_resize(Surf *s, int w, int h);

/* palettes */
extern uint32_t sys_pal[256];       /* 0x00RRGGBB */
extern int sys_pal_serial;
uint8_t rgb_to_index(uint32_t colorref);    /* COLORREF -> system palette index */
uint32_t index_to_colorref(uint8_t i);
void syspal_set(int first, int n, const uint32_t *rgb);   /* rgb in 0x00RRGGBB */
void desktop_dirty(void);

/* GDI objects */
enum { GO_NONE, GO_PEN, GO_BRUSH, GO_FONT, GO_BITMAP, GO_PALETTE, GO_REGION, GO_DC };
typedef struct Font Font;
typedef struct GObj {
    int type;
    int stock;
    /* pen/brush */
    int style; uint32_t color; int width; int hatch; struct GObj *pattern;
    /* font */
    Font *font; int32_t lfHeight, lfWeight; uint8_t lfItalic, lfUnderline; char face[32];
    /* bitmap */
    Surf *surf; int bmbpp;
    /* palette */
    int npal; uint32_t pal[256]; uint8_t palflags[256];
    /* region */
    Rgn rgn;
    /* dc */
    struct DC *dc;
} GObj;
uint32_t gdi_new(int type);
GObj *gdi_get(uint32_t h);
GObj *gdi_get_type(uint32_t h, int type);
void gdi_delete(uint32_t h);

typedef struct DC {
    uint32_t handle;
    Surf *surf;            /* target pixels */
    int ox, oy;            /* device origin inside surf (window client offset) */
    Rgn vis;               /* visible area in surf coordinates */
    Rgn clip;              /* app clip region in device coordinates (n<0: none) */
    int has_clip;
    uint32_t hwnd;
    uint32_t pen, brush, font, bitmap, palette;
    uint32_t text_color, bk_color;
    int bk_mode, rop2, text_align, stretch_mode, poly_fill, map_mode;
    int32_t cur_x, cur_y;
    int32_t win_ox, win_oy, vp_ox, vp_oy, win_ex, win_ey, vp_ex, vp_ey;
    int32_t brush_ox, brush_oy;
    int is_mem, is_window;
    int saved_depth;
    struct DC *saved;
    int text_extra;
} DC;
DC *dc_get(uint32_t h);
uint32_t dc_new_window(uint32_t hwnd, int client, const Rc *paint);
void dc_release(uint32_t h);
void dc_refresh_vis(DC *d);

/* drawing primitives (device coordinates; clipped to vis+clip) */
void dc_fill_rect(DC *d, Rc r, uint8_t color);
void dc_fill_brush(DC *d, Rc r, GObj *brush);
void dc_hline(DC *d, int x0, int x1, int y, uint8_t col);
void dc_vline(DC *d, int x, int y0, int y1, uint8_t col);
void dc_line(DC *d, int x0, int y0, int x1, int y1, GObj *pen);
void dc_frame_rect(DC *d, Rc r, uint8_t col);
int dc_text_out(DC *d, int x, int y, const char *s, int n, const Rc *opaque, int opaque_fill);
void dc_edge(DC *d, Rc r, int raised, int thick);
uint8_t dc_color(DC *d, uint32_t colorref);
void blit(Surf *dst, int dx, int dy, int w, int h, Surf *src, int sx, int sy, uint32_t rop, const Rgn *clip, uint8_t fg, uint8_t bg, GObj *brush);

/* fonts */
struct Font { int height, ascent, descent, avgw, maxw, weight; uint8_t w[256]; uint32_t off[256]; int stride; uint8_t *bits; char face[32]; };
Font *font_get(const char *face, int height, int weight);
Font *font_default(void);
int font_text_width(Font *f, const char *s, int n);

/* windows */
typedef struct WndClass {
    char name[64];
    uint32_t style, wndproc, cls_extra, wnd_extra, hinst, icon, cursor, bg_brush, menu_name;
    int builtin;
    uint8_t clsdata[64];
} WndClass;

typedef struct Wnd {
    uint32_t hwnd;
    WndClass *cls;
    uint32_t wndproc;
    uint32_t style, exstyle;
    uint32_t parent, owner;        /* hwnd */
    uint32_t first_child, next_sib, prev_sib;  /* z-order: first_child = top */
    Rc rect;                       /* window rect in parent client coords (screen for top-level) */
    Rc client;                     /* client rect relative to window rect origin */
    char *text;
    uint32_t id, userdata, hinst, menu, sysmenu;
    uint8_t extra[256];
    int visible, enabled, destroyed, minimized, maximized;
    int destroying;               /* inside wnd_destroy: a nested DestroyWindow does nothing */
    Rc update; int update_erase; int has_update;
    Surf *surf;                    /* backing surface (layered windows) */
    uint32_t tid;
    struct { int min, max, pos, page, flags; int visible; } scroll[2];
    struct { char name[32]; uint32_t val; } props[8];
    int nprops;
    uint32_t font;                 /* WM_SETFONT */
    void *ctl;                     /* built-in control state */
    int dialog;                    /* is a dialog */
    uint32_t dlg_proc, dlg_result, dlg_ended, dlg_userdata, dlg_defid;
    uint32_t mdi_active;           /* MDI client: active child */
    uint32_t mdi_frame;
    uint32_t last_active_popup;
    Rc restore_rect;
} Wnd;

Wnd *wnd_get(uint32_t hwnd);
int wnd_is_layered(Wnd *w);
Wnd *wnd_layer(Wnd *w);              /* nearest ancestor (or self) with a surface */
void wnd_abs_origin(Wnd *w, int *x, int *y);   /* window rect origin in screen coords */
void wnd_layer_offset(Wnd *w, int *x, int *y); /* window rect origin in its layer surface */
uint32_t wnd_send(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
void wnd_post(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
void wnd_invalidate(Wnd *w, const Rc *r, int erase);
Wnd *wnd_create_host(const char *cls, const char *text, uint32_t style, uint32_t exstyle, int x, int y, int cx, int cy, uint32_t parent, uint32_t id, uint32_t lparam);
uint32_t host_fn_addr(RecFn fn);
uint32_t sys_color(int idx);
uint8_t sys_color_index(int idx);
uint32_t sys_brush(int idx);
extern int screen_w, screen_h;
extern uint32_t focus_hwnd, capture_hwnd, active_hwnd;
void wnd_set_focus(uint32_t hwnd);
void compose_screen(void);
void wnd_destroy(uint32_t hwnd);
uint32_t def_window_proc(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
void wnd_calc_client(Wnd *w);
void wnd_set_pos(Wnd *w, int x, int y, int cx, int cy, int flags);
int wnd_is_visible_tree(Wnd *w);
uint32_t ctl_wndproc_addr(const char *cls);
void ctl_register_builtin(void);
uint32_t dlg_create(uint32_t hinst, uint32_t tmpl, uint32_t owner, uint32_t dlgproc, uint32_t param, int modal);
void menu_draw_bar(Wnd *w, DC *d, Rc bar);
int menu_bar_height(Wnd *w);
int menu_track_bar(Wnd *w, int x, int y);
uint32_t menu_track_popup(uint32_t hmenu, int x, int y, uint32_t owner, int flags);
void menus_init(void);
int msg_pump_modal(uint32_t until_hwnd, int *flag);
extern uint32_t mouse_x, mouse_y;
uint32_t gdi_stock(int i);
