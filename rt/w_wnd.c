/* USER32 host implementation: windows, messages, painting, input. */
#include "w.h"
#include <string.h>
#include <ctype.h>

#define A(n) ARG(n)
#define S(n) gstr(ARG(n))

int screen_w = 640, screen_h = 480;
uint32_t focus_hwnd, capture_hwnd, active_hwnd;
uint32_t mouse_x, mouse_y;
static uint8_t key_state[256];
void wnd_set_key(int vk, int down) { key_state[vk & 0xFF] = down ? 0x80 : 0; }
void wnd_invalidate_all(void);
static Surf *desktop;
static int desk_dirty = 1;
static uint32_t last_compose;
void desktop_dirty(void) { desk_dirty = 1; }

/* ================================================================ dynamic host functions */
#define MAXDYN 512
static RecFn dyn_fns[MAXDYN]; static int ndyn;
#define DYN_BASE 0xF8000000u
uint32_t host_fn_addr(RecFn fn) {
    for (int i = 0; i < ndyn; i++) if (dyn_fns[i] == fn) return DYN_BASE + (uint32_t)(i << 4);
    if (ndyn >= MAXDYN) plat_fatal("dyn host table full");
    dyn_fns[ndyn] = fn;
    return DYN_BASE + (uint32_t)(ndyn++ << 4);
}
int dyn_dispatch(CPU *c, uint32_t t) {
    if (t >= DYN_BASE && t < DYN_BASE + (MAXDYN << 4)) { uint32_t i = (t - DYN_BASE) >> 4; if (i < (uint32_t)ndyn) { dyn_fns[i](c); return 1; } }
    return 0;
}

/* ================================================================ system colours */
static const uint32_t syscols[25] = {
    0xC0C0C0, 0x808000 /*desktop teal (BGR)*/, 0x800000, 0x808080, 0xC0C0C0, 0xFFFFFF, 0x000000, 0x000000, 0x000000, 0xFFFFFF,
    0xC0C0C0, 0xC0C0C0, 0x808080, 0x800000, 0xFFFFFF, 0xC0C0C0, 0x808080, 0x808080, 0x000000, 0xC0C0C0,
    0xFFFFFF, 0x000000, 0xC0C0C0, 0x000000, 0xE1FFFF };
/* COLORREF values (0x00BBGGRR): index 2 = active caption navy (0x800000 BGR = 0,0,128 RGB) */
uint32_t sys_color(int i) { return (i >= 0 && i < 25) ? syscols[i] : 0; }
uint8_t sys_color_index(int i) { return rgb_to_index(sys_color(i)); }
static uint32_t sysbrush[25];
uint32_t sys_brush(int i) {
    if (i < 0 || i >= 25) return 0;
    if (!sysbrush[i]) { sysbrush[i] = gdi_new(GO_BRUSH); GObj *o = gdi_get(sysbrush[i]); o->color = syscols[i]; o->stock = 1; }
    return sysbrush[i];
}

/* ================================================================ windows table */
#define MAXW 1024
static Wnd *wnds[MAXW];
#define HW_BASE 0x00030000u
#define DESKTOP_HWND (HW_BASE + 4)
Wnd *wnd_get(uint32_t h) {
    if (h < HW_BASE || h >= HW_BASE + MAXW * 4 || (h & 3)) return NULL;
    Wnd *w = wnds[(h - HW_BASE) / 4];
    return (w && !w->destroyed) ? w : NULL;
}
static Wnd *desk;
static Wnd *wnd_alloc(void) {
    for (int i = 2; i < MAXW; i++) if (!wnds[i]) {
        Wnd *w = calloc(1, sizeof *w);
        w->hwnd = HW_BASE + i * 4;
        wnds[i] = w;
        return w;
    }
    plat_fatal("too many windows");
    return NULL;
}
static void wnd_free_slot(Wnd *w) { wnds[(w->hwnd - HW_BASE) / 4] = NULL; free(w->text); free(w->ctl); free(w); }

/* z-order links */
static void link_top(Wnd *p, Wnd *w) {
    w->prev_sib = 0; w->next_sib = p->first_child;
    Wnd *f = wnd_get(p->first_child); if (f) f->prev_sib = w->hwnd;
    p->first_child = w->hwnd;
}
static void link_bottom(Wnd *p, Wnd *w) {
    Wnd *x = wnd_get(p->first_child);
    if (!x) { link_top(p, w); return; }
    while (wnd_get(x->next_sib)) x = wnd_get(x->next_sib);
    x->next_sib = w->hwnd; w->prev_sib = x->hwnd; w->next_sib = 0;
}
static void unlink_w(Wnd *w) {
    Wnd *p = wnd_get(w->parent); if (!p) p = desk;
    Wnd *a = wnd_get(w->prev_sib), *b = wnd_get(w->next_sib);
    if (a) a->next_sib = w->next_sib; else if (p->first_child == w->hwnd) p->first_child = w->next_sib;
    if (b) b->prev_sib = w->prev_sib;
    w->prev_sib = w->next_sib = 0;
}
static Wnd *parent_of(Wnd *w) { Wnd *p = wnd_get(w->parent); return p ? p : desk; }

int wnd_is_layered(Wnd *w) {
    if (!w || w == desk) return 0;
    if (!(w->style & 0x40000000u)) return 1;               /* top-level */
    if (w->exstyle & 0x40) return 1;                        /* MDI child */
    return 0;
}
Wnd *wnd_layer(Wnd *w) { while (w && !wnd_is_layered(w)) w = wnd_get(w->parent); return w; }
void wnd_abs_origin(Wnd *w, int *x, int *y) {
    int ax = w->rect.l, ay = w->rect.t;
    Wnd *p = wnd_get(w->parent);
    while (p && p != desk) { ax += p->rect.l + p->client.l; ay += p->rect.t + p->client.t; p = wnd_get(p->parent); }
    *x = ax; *y = ay;
}
void wnd_layer_offset(Wnd *w, int *x, int *y) {
    int ax = 0, ay = 0;
    Wnd *cur = w;
    while (cur && !wnd_is_layered(cur)) {
        ax += cur->rect.l; ay += cur->rect.t;
        Wnd *p = wnd_get(cur->parent);
        if (!p) break;
        ax += p->client.l; ay += p->client.t;
        cur = p;
    }
    *x = ax; *y = ay;
}
int wnd_is_visible_tree(Wnd *w) {
    for (; w && w != desk; w = wnd_get(w->parent)) if (!w->visible) return 0;
    return 1;
}

/* ================================================================ metrics */
static int has_caption(Wnd *w) { return (w->style & 0xC00000u) == 0xC00000u; }
static int frame_w(Wnd *w) {
    if (w->style & 0x40000u) return 4;                               /* thick frame */
    if ((w->style & 0x400000u) || (w->exstyle & 1)) return 3;        /* dlg frame */
    if (w->style & 0x800000u) return 1;                              /* border */
    return 0;
}
static int caption_h(Wnd *w) { return has_caption(w) ? ((w->exstyle & 0x80) ? 15 : 18) : 0; }
int menu_bar_height(Wnd *w);
void wnd_calc_client(Wnd *w) {
    int W = w->rect.r - w->rect.l, H = w->rect.b - w->rect.t;
    int f = frame_w(w);
    Rc c = { f, f, W - f, H - f };
    c.t += caption_h(w);
    if (!(w->style & 0x40000000u) && w->menu) c.t += menu_bar_height(w);
    if (w->exstyle & 0x200) { c.l += 2; c.t += 2; c.r -= 2; c.b -= 2; }
    else if (w->exstyle & 0x20000) { c.l += 1; c.t += 1; c.r -= 1; c.b -= 1; }
    if ((w->style & 0x200000u) && w->scroll[1].visible != -1) c.r -= 16;
    if ((w->style & 0x100000u) && w->scroll[0].visible != -1) c.b -= 16;
    if (c.r < c.l) c.r = c.l; if (c.b < c.t) c.b = c.t;
    w->client = c;
}

/* ================================================================ messages */
typedef struct { uint32_t hwnd, msg, wp, lp, time, x, y; } Msg;
typedef struct MsgQueue { Msg q[1024]; int r, w; int quit; uint32_t quit_code; } MsgQueue;
static MsgQueue *mq_of(GThread *t) { if (!t->mq) t->mq = calloc(1, sizeof(MsgQueue)); return t->mq; }
static void mq_put(MsgQueue *q, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    int n = (q->w + 1) % 1024;
    if (n == q->r) { rt_log("message queue full, dropping %04X", msg); return; }
    /* coalesce mouse moves */
    if (msg == 0x200 && q->r != q->w) { int last = (q->w + 1023) % 1024; if (q->q[last].msg == 0x200 && q->q[last].hwnd == hwnd) { q->q[last].lp = lp; q->q[last].wp = wp; q->q[last].x = mouse_x; q->q[last].y = mouse_y; return; } }
    Msg *m = &q->q[q->w]; m->hwnd = hwnd; m->msg = msg; m->wp = wp; m->lp = lp; m->time = plat_ticks_ms(); m->x = mouse_x; m->y = mouse_y;
    q->w = n;
    sync_notify(0);
}
static GThread *gui_thread;
void wnd_post(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    Wnd *w = wnd_get(hwnd);
    GThread *t = w ? thread_by_tid(w->tid) : gui_thread;
    if (!t) t = gui_thread ? gui_thread : cur_thread;
    mq_put(mq_of(t), hwnd, msg, wp, lp);
}

static int in_send;
uint32_t wnd_send(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    Wnd *w = wnd_get(hwnd);
    if (!w) return 0;
    if (!w->wndproc) return def_window_proc(hwnd, msg, wp, lp);
    in_send++;
    uint32_t r = guest_call4(w->wndproc, hwnd, msg, wp, lp);
    in_send--;
    return r;
}

/* hooks */
typedef struct { int id; uint32_t proc; uint32_t tid; int used; } Hook;
static Hook hooks[16];
static uint32_t call_cbt(int code, uint32_t wp, uint32_t lp) {
    uint32_t r = 0;
    for (int i = 0; i < 16; i++) if (hooks[i].used && hooks[i].id == 5 && (!hooks[i].tid || hooks[i].tid == cur_thread->tid)) {
        r = guest_call(hooks[i].proc, 3, (uint32_t[]){ (uint32_t)code, wp, lp });
        if (r) return r;
    }
    return r;
}

/* ================================================================ creation */
static WndClass *classes[128]; static int nclasses;
WndClass *class_find(const char *name) {
    for (int i = 0; i < nclasses; i++) if (!strcasecmp(classes[i]->name, name)) return classes[i];
    return NULL;
}
WndClass *class_find_atom(uint32_t p) {
    if (p < 0x10000) { char b[16]; snprintf(b, sizeof b, "#%u", p); return class_find(b); }
    return class_find(gstr(p));
}
WndClass *class_register(const char *name, uint32_t wndproc, uint32_t style, uint32_t wnd_extra, uint32_t bg, int builtin) {
    WndClass *c = class_find(name);
    if (!c) { c = calloc(1, sizeof *c); classes[nclasses++] = c; snprintf(c->name, sizeof c->name, "%s", name); }
    c->wndproc = wndproc; c->style = style; c->wnd_extra = wnd_extra; c->bg_brush = bg; c->builtin = builtin;
    return c;
}

static uint32_t pending_dlgproc; static int pending_dlgproc_set;
static uint32_t create_window(uint32_t exstyle, uint32_t clsp, uint32_t namep, const char *hname, uint32_t style,
                              int32_t x, int32_t y, int32_t cx, int32_t cy, uint32_t parent, uint32_t menu, uint32_t hinst, uint32_t param) {
    WndClass *cls = clsp ? class_find_atom(clsp) : NULL;
    if (!cls) { rt_log("CreateWindowEx: unknown class %s", clsp >= 0x10000 ? gstr(clsp) : "#atom"); return 0; }
    Wnd *pw = wnd_get(parent);
    Wnd *w = wnd_alloc();
    if (!gui_thread) gui_thread = cur_thread;
    w->cls = cls; w->wndproc = cls->wndproc; w->style = style; w->exstyle = exstyle;
    if (pending_dlgproc_set) { w->dialog = 1; w->dlg_proc = pending_dlgproc; pending_dlgproc_set = 0; }
    w->tid = cur_thread->tid; w->hinst = hinst; w->enabled = !(style & 0x08000000u);
    w->text = strdup(namep ? gstr(namep) : (hname ? hname : ""));
    if (style & 0x40000000u) { w->parent = pw ? pw->hwnd : 0; w->id = menu; }
    else { w->owner = pw ? (wnd_get(pw->hwnd) && (pw->style & 0x40000000u) ? wnd_layer(pw)->hwnd : pw->hwnd) : 0; w->parent = 0; w->menu = menu; }
    if (pw && pw->cls && !strcasecmp(pw->cls->name, "MDIClient")) w->exstyle |= 0x40;
    /* default positions */
    Wnd *p = parent_of(w);
    int pwid = p == desk ? screen_w : p->client.r - p->client.l, phei = p == desk ? screen_h : p->client.b - p->client.t;
    if (x == (int32_t)0x80000000) { static int cas = 0; x = 20 + cas; y = 20 + cas; cas = (cas + 24) % 120; if (w->exstyle & 0x40) { x = cas; y = cas; } }
    if (cx == (int32_t)0x80000000) { cx = pwid * 3 / 4; cy = phei * 3 / 4; }
    w->rect = rc_make(x, y, x + cx, y + cy);
    if (style & 0x40000000u) link_top(p, w); else link_top(desk, w);
    wnd_calc_client(w);
    if (wnd_is_layered(w)) w->surf = surf_new(cx, cy, 0);
    /* CREATESTRUCT in guest memory */
    uint32_t cs = g_calloc(48);
    WR32(cs, param); WR32(cs + 4, hinst); WR32(cs + 8, menu); WR32(cs + 12, parent);
    WR32(cs + 16, cy); WR32(cs + 20, cx); WR32(cs + 24, y); WR32(cs + 28, x); WR32(cs + 32, style);
    uint32_t nm = namep ? namep : (hname ? g_strdup(hname) : 0);
    WR32(cs + 36, nm); WR32(cs + 40, clsp); WR32(cs + 44, exstyle);
    uint32_t cbt = g_calloc(8); WR32(cbt, cs); WR32(cbt + 4, 0);
    call_cbt(3, w->hwnd, cbt);
    g_free(cbt);
    if (!wnd_get(w->hwnd)) { g_free(cs); return 0; }
    if (!(style & 0x40000000u)) {
        uint32_t mm = g_calloc(40);
        WR32(mm + 8, screen_w); WR32(mm + 12, screen_h); WR32(mm + 24, screen_w); WR32(mm + 28, screen_h);
        WR32(mm + 32, screen_w + 8); WR32(mm + 36, screen_h + 8);
        wnd_send(w->hwnd, 0x24, 0, mm);
        g_free(mm);
    }
    uint32_t hw = w->hwnd;
    if (!wnd_send(hw, 0x81, 0, cs)) { rt_log("WM_NCCREATE failed for %s", cls->name); wnd_destroy(hw); g_free(cs); return 0; }
    w = wnd_get(hw);
    if (!w) { g_free(cs); return 0; }
    wnd_calc_client(w);
    if ((int32_t)wnd_send(hw, 0x01, 0, cs) == -1) { wnd_destroy(hw); g_free(cs); return 0; }
    g_free(cs);
    if (hname && nm) g_free(nm);
    w = wnd_get(hw);
    if (!w) return 0;
    /* initial size/move notifications */
    wnd_send(hw, 0x05, 0, (uint32_t)((w->client.r - w->client.l) | ((w->client.b - w->client.t) << 16)));
    wnd_send(hw, 0x03, 0, (uint32_t)((w->rect.l & 0xFFFF) | ((w->rect.t & 0xFFFF) << 16)));
    w = wnd_get(hw);
    if (!w) return 0;
    if ((style & 0x40000000u) && !(w->exstyle & 4)) {   /* WM_PARENTNOTIFY */
        Wnd *pp = wnd_get(w->parent);
        if (pp) wnd_send(pp->hwnd, 0x210, 1 | (w->id << 16), hw);
    }
    if (w->exstyle & 0x40) {
        Wnd *mdic = wnd_get(w->parent);
        if (mdic) { mdic->mdi_active = hw; }
    }
    if (getenv("EVO_WINLOG") && wnd_is_layered(w)) rt_log("window %X class %s '%s' %dx%d at %d,%d%s", hw, cls->name, w->text, w->rect.r - w->rect.l, w->rect.b - w->rect.t, w->rect.l, w->rect.t, (w->exstyle & 0x40) ? " (MDI child)" : "");
    if (style & 0x10000000u) {
        w->visible = 0;
        extern void wnd_show(Wnd *w, int cmd);
        wnd_show(w, (style & 0x01000000u) ? 3 : 5);
    }
    return hw;
}
Wnd *wnd_create_host(const char *cls, const char *text, uint32_t style, uint32_t exstyle, int x, int y, int cx, int cy, uint32_t parent, uint32_t id, uint32_t lparam) {
    uint32_t cn = g_strdup(cls);
    uint32_t h = create_window(exstyle, cn, 0, text, style, x, y, cx, cy, parent, id, 0x400000, lparam);
    g_free(cn);
    return wnd_get(h);
}

void wnd_activate(Wnd *w);
void wnd_destroy(uint32_t hwnd) {
    Wnd *w = wnd_get(hwnd);
    if (!w || w->destroying) return;   /* Windows ignores DestroyWindow on a window already being destroyed */
    w->destroying = 1;
    /* WM_PARENTNOTIFY(WM_DESTROY) up the parent chain, before WM_DESTROY (the game's info
     * windows close their MDI frame when the dialog inside is destroyed) */
    for (Wnd *ch = w; ch && (ch->style & 0x40000000u) && !(ch->exstyle & 4); ) {
        Wnd *pp = wnd_get(ch->parent); if (!pp || pp->destroying) break;
        wnd_send(pp->hwnd, 0x210, 2 | (w->id << 16), hwnd);
        ch = wnd_get(pp->hwnd);
        w = wnd_get(hwnd); if (!w) return;
    }
    /* hide first */
    if (w->visible) { w->visible = 0; desktop_dirty(); }
    wnd_send(hwnd, 0x02, 0, 0);     /* WM_DESTROY */
    /* children */
    for (;;) {
        Wnd *c = wnd_get(w->first_child);
        if (!c) break;
        wnd_destroy(c->hwnd);
        if (wnd_get(w->first_child) == c) { unlink_w(c); }
    }
    /* owned popups */
    for (int i = 2; i < MAXW; i++) if (wnds[i] && !wnds[i]->destroyed && wnds[i]->owner == hwnd) wnd_destroy(wnds[i]->hwnd);
    w = wnd_get(hwnd);
    if (!w) return;
    wnd_send(hwnd, 0x82, 0, 0);     /* WM_NCDESTROY */
    w = wnd_get(hwnd);
    if (!w) return;
    unlink_w(w);
    if (focus_hwnd == hwnd) focus_hwnd = 0;
    if (capture_hwnd == hwnd) capture_hwnd = 0;
    if (active_hwnd == hwnd) {
        active_hwnd = 0;
        /* like Windows: activate the owner, else the topmost visible top-level window */
        Wnd *nx = wnd_get(w->owner);
        if (!nx || !nx->visible) { nx = NULL; for (Wnd *x = wnd_get(desk->first_child); x; x = wnd_get(x->next_sib)) if (x != w && x->visible && !x->destroyed && x->cls && strcmp(x->cls->name, "ComboLBox") && strcmp(x->cls->name, "#32768")) { nx = x; break; } }
        if (nx) { w->destroyed = 1; wnd_activate(nx); w->destroyed = 0; }
    }
    Wnd *pp = wnd_get(w->parent);
    if (pp && pp->mdi_active == hwnd) pp->mdi_active = 0;
    w->destroyed = 1;
    surf_free(w->surf); w->surf = NULL;
    desktop_dirty();
    /* keep the slot (destroyed) so stale handles stay invalid until reuse is safe */
}

/* ================================================================ visibility / position */
void wnd_invalidate(Wnd *w, const Rc *r, int erase) {
    if (!w) return;
    Rc cr = rc_make(0, 0, w->client.r - w->client.l, w->client.b - w->client.t);
    Rc x = r ? rc_isect(*r, cr) : cr;
    if (rc_empty(&x)) return;
    w->update = w->has_update ? rc_union(w->update, x) : x;
    w->has_update = 1;
    if (erase) w->update_erase = 1;
}
static int nc_dirty_flag(Wnd *w);
static void invalidate_tree(Wnd *w) {
    wnd_invalidate(w, NULL, 1);
    w->update_erase = 1;
    w->ctl = w->ctl;   /* keep */
    extern void wnd_nc_dirty(Wnd *w);
    wnd_nc_dirty(w);
    for (Wnd *c = wnd_get(w->first_child); c; c = wnd_get(c->next_sib)) invalidate_tree(c);
}
static uint8_t nc_dirty_map[MAXW];
void wnd_nc_dirty(Wnd *w) { nc_dirty_map[(w->hwnd - HW_BASE) / 4] = 1; }
static int nc_dirty_flag(Wnd *w) { return nc_dirty_map[(w->hwnd - HW_BASE) / 4]; }

void wnd_set_pos(Wnd *w, int x, int y, int cx, int cy, int flags) {
    /* flags: SWP_NOSIZE 1, NOMOVE 2, NOZORDER 4, NOREDRAW 8, NOACTIVATE 0x10, FRAMECHANGED 0x20, SHOW 0x40, HIDE 0x80 */
    extern void layout_adjust_pos(Wnd *w, int *x, int *y, int *cx, int *cy, int *flags);
    layout_adjust_pos(w, &x, &y, &cx, &cy, &flags);
    Rc old = w->rect;
    if (flags & 2) { x = w->rect.l; y = w->rect.t; }
    if (flags & 1) { cx = w->rect.r - w->rect.l; cy = w->rect.b - w->rect.t; }
    if (cx < 0) cx = 0; if (cy < 0) cy = 0;
    w->rect = rc_make(x, y, x + cx, y + cy);
    Rc oldc = w->client;
    wnd_calc_client(w);
    int sized = (old.r - old.l != cx) || (old.b - old.t != cy) || (flags & 0x20);
    int moved = old.l != x || old.t != y;
    if (w->surf && sized) surf_resize(w->surf, cx, cy);
    if (sized || (moved && !wnd_is_layered(w))) {
        invalidate_tree(w);
        Wnd *p = wnd_get(w->parent);
        if (p && !wnd_is_layered(w)) {
            /* the parent must repaint the uncovered area */
            Rc pr = rc_off(old, 0, 0);
            wnd_invalidate(p, &pr, 1);
        }
    }
    desktop_dirty();
    uint32_t wp = g_calloc(28);
    WR32(wp, w->hwnd); WR32(wp + 8, x); WR32(wp + 12, y); WR32(wp + 16, cx); WR32(wp + 20, cy); WR32(wp + 24, flags);
    wnd_send(w->hwnd, 0x47, 0, wp);   /* WM_WINDOWPOSCHANGED -> DefWindowProc sends WM_SIZE/WM_MOVE */
    g_free(wp);
    (void)oldc;
}

void wnd_show(Wnd *w, int cmd) {
    int was = w->visible;
    switch (cmd) {
    case 0: w->visible = 0; break;                          /* SW_HIDE */
    case 3:                                                 /* SW_MAXIMIZE */
        w->visible = 1;
        if (!w->maximized) {
            w->restore_rect = w->rect;
            w->maximized = 1; w->minimized = 0; w->style |= 0x01000000u;
            Wnd *p = parent_of(w);
            if (p == desk) { int f = frame_w(w); wnd_set_pos(w, -f, -f, screen_w + 2 * f, screen_h + 2 * f, 4); }
            else { int f = frame_w(w); wnd_set_pos(w, -f, -f - caption_h(w) * 0, p->client.r - p->client.l + 2 * f, p->client.b - p->client.t + 2 * f, 4); }
        }
        break;
    case 6: case 2: case 7:                                 /* minimize */
        w->minimized = 1; w->style |= 0x20000000u; w->visible = 1; break;
    case 9:                                                 /* SW_RESTORE */
        w->visible = 1;
        if (w->maximized) { w->maximized = 0; w->style &= ~0x01000000u; Rc r = w->restore_rect; wnd_set_pos(w, r.l, r.t, r.r - r.l, r.b - r.t, 4); }
        if (w->minimized) { w->minimized = 0; w->style &= ~0x20000000u; }
        break;
    default: w->visible = 1; break;
    }
    if (w->visible) w->style |= 0x10000000u; else w->style &= ~0x10000000u;
    /* SW_SHOWNORMAL / SW_RESTORE activate a top-level window (after a movie the game restores its
     * main frame this way; without activation it stayed inactive = paused) */
    if ((cmd == 1 || cmd == 9) && !(w->style & 0x40000000u) && w->hwnd != active_hwnd) { wnd_activate(w); w = wnd_get(w->hwnd); if (!w) return; }
    if (was != w->visible) {
        wnd_send(w->hwnd, 0x18, (uint32_t)w->visible, 0);  /* WM_SHOWWINDOW */
        w = wnd_get(w->hwnd); if (!w) return;
        if (w->visible) invalidate_tree(w);
        else { Wnd *p = wnd_get(w->parent); if (p && !wnd_is_layered(w)) { Rc r = w->rect; wnd_invalidate(p, &r, 1); } }
        desktop_dirty();
    }
    if (w->visible && !(w->style & 0x40000000u) && cmd != 4 && cmd != 8 && cmd != 7 && cmd != 0) {
        extern void wnd_activate(Wnd *w);
        wnd_activate(w);
    }
}

void wnd_set_focus(uint32_t h) {
    uint32_t old = focus_hwnd;
    if (old == h) return;
    focus_hwnd = h;
    if (wnd_get(old)) wnd_send(old, 0x08, h, 0);
    if (wnd_get(h)) wnd_send(h, 0x07, old, 0);
}

void wnd_activate(Wnd *w) {
    if (!w) return;
    Wnd *top = w; while (top && (top->style & 0x40000000u)) top = wnd_get(top->parent);
    if (!top) return;
    if (active_hwnd == top->hwnd) return;
    uint32_t old = active_hwnd;
    unlink_w(top); link_top(desk, top);
    /* owned popups stay above their owner */
    for (int i = 2; i < MAXW; i++) {
        Wnd *o = wnds[i];
        if (o && !o->destroyed && o->owner == top->hwnd && o->visible) { unlink_w(o); link_top(desk, o); }
    }
    active_hwnd = top->hwnd;
    if (wnd_get(old)) { wnd_send(old, 0x86, 0, top->hwnd); wnd_send(old, 0x06, 0, top->hwnd); wnd_nc_dirty(wnd_get(old)); }
    wnd_send(top->hwnd, 0x86, 1, old);   /* WM_NCACTIVATE */
    wnd_send(top->hwnd, 0x06, 1, old);   /* WM_ACTIVATE -> DefWindowProc sets focus */
    if (wnd_get(top->hwnd)) wnd_nc_dirty(top);
    desktop_dirty();
}

/* ================================================================ DCs for windows */
void dc_refresh_vis(DC *d) {
    Wnd *w = wnd_get(d->hwnd);
    if (!w) { d->vis.n = 0; return; }
}
static void compute_vis(Wnd *w, int client, Rgn *out, int *ox, int *oy) {
    Wnd *L = wnd_layer(w);
    int lx, ly; wnd_layer_offset(w, &lx, &ly);
    Rc area = client ? rc_off(w->client, lx, ly) : rc_make(lx, ly, lx + w->rect.r - w->rect.l, ly + w->rect.b - w->rect.t);
    *ox = client ? lx + w->client.l : lx; *oy = client ? ly + w->client.t : ly;
    rgn_set(out, area);
    /* ancestors' client areas */
    Wnd *cur = w;
    while (cur && cur != L) {
        Wnd *p = wnd_get(cur->parent);
        if (!p) break;
        int px, py; wnd_layer_offset(p, &px, &py);
        rgn_isect_rc(out, rc_off(p->client, px, py));
        /* siblings above cur */
        for (Wnd *s = wnd_get(p->first_child); s && s != cur; s = wnd_get(s->next_sib)) {
            if (!s->visible || wnd_is_layered(s)) continue;
            int sx, sy; wnd_layer_offset(s, &sx, &sy);
            rgn_sub_rc(out, rc_make(sx, sy, sx + s->rect.r - s->rect.l, sy + s->rect.b - s->rect.t));
        }
        cur = p;
    }
    /* clip children */
    if (client) for (Wnd *c = wnd_get(w->first_child); c; c = wnd_get(c->next_sib)) {
        if (!c->visible || wnd_is_layered(c) || (c->exstyle & 0x20)) continue;   /* WS_EX_TRANSPARENT children show the parent */
        int cx, cy; wnd_layer_offset(c, &cx, &cy);
        rgn_sub_rc(out, rc_make(cx, cy, cx + c->rect.r - c->rect.l, cy + c->rect.b - c->rect.t));
    }
    if (L && L->surf) rgn_isect_rc(out, rc_make(0, 0, L->surf->w, L->surf->h));
    if (!wnd_is_visible_tree(w)) out->n = 0;
}
extern uint32_t dc_new_mem(void);
uint32_t dc_new_window(uint32_t hwnd, int client, const Rc *paint) {
    Wnd *w = wnd_get(hwnd);
    uint32_t h = dc_new_mem();
    DC *d = dc_get(h);
    d->is_mem = 0; d->is_window = 1; d->hwnd = hwnd; d->bitmap = 0;
    if (!w || hwnd == DESKTOP_HWND) {
        d->surf = desktop; rgn_set(&d->vis, rc_make(0, 0, screen_w, screen_h)); d->ox = d->oy = 0;
        return h;
    }
    Wnd *L = wnd_layer(w);
    d->surf = L ? L->surf : NULL;
    compute_vis(w, client, &d->vis, &d->ox, &d->oy);
    if (paint) rgn_isect_rc(&d->vis, rc_off(*paint, d->ox, d->oy));
    return h;
}

/* ================================================================ composition */
static void compose_layer(Wnd *w, int ax, int ay, Rc clip) {
    if (!w->visible || !w->surf) return;
    extern Rc layout_clip(Wnd *w, Rc clip);
    clip = layout_clip(w, clip);
    {   /* 3DS layout: info window wider than the bottom screen, drawn scaled (client area only) */
        extern int layout_scale_of(Wnd *w, int *ox, int *oy);
        int ox, oy, sc = layout_scale_of(w, &ox, &oy);
        if (sc != 0x10000) {
            int cw = w->client.r - w->client.l, ch = w->client.b - w->client.t;
            Rc d = rc_isect(clip, rc_make(ox, oy, ox + (int)(((int64_t)cw * sc) >> 16), oy + (int)(((int64_t)ch * sc) >> 16)));
            d = rc_isect(d, rc_make(0, 0, desktop->w, desktop->h));
            Surf *sf = w->surf;
            int bx = ox - ax, by = oy - ay;   /* client origin inside the window's surface */
            /* each target pixel covers 1-2 source pixels per axis: keep the darkest, so dark text
             * strokes on the light panels survive (plain sampling dropped rows: "Clade" -> "Clace") */
            uint16_t lum[256];
            for (int i = 0; i < 256; i++) { uint32_t c = sys_pal[i]; lum[i] = (uint16_t)(2 * ((c >> 16) & 255) + 5 * ((c >> 8) & 255) + (c & 255)); }
            uint32_t step = (uint32_t)(((int64_t)1 << 32) / sc);
            for (int y = d.t; y < d.b; y++) {
                int sy0 = (int)(((int64_t)(y - oy) << 16) / sc), sy1 = (int)(((int64_t)(y + 1 - oy) << 16) / sc) - 1;
                if (sy1 < sy0) sy1 = sy0;
                sy0 += by; sy1 += by; if (sy0 < 0 || sy0 >= sf->h) continue; if (sy1 >= sf->h) sy1 = sy0;
                const uint8_t *r0 = sf->pix + (size_t)sy0 * sf->pitch, *r1 = sf->pix + (size_t)sy1 * sf->pitch;
                uint8_t *drow = desktop->pix + (size_t)y * desktop->pitch;
                uint32_t fx = (uint32_t)(d.l - ox) * step;
                for (int x = d.l; x < d.r; x++, fx += step) {
                    int sx0 = bx + (int)(fx >> 16), sx1 = bx + (int)((fx + step) >> 16) - 1;
                    if (sx1 < sx0) sx1 = sx0;
                    if (sx0 < 0 || sx0 >= sf->w) continue; if (sx1 >= sf->w) sx1 = sx0;
                    uint8_t best = r0[sx0], c;
                    c = r0[sx1]; if (lum[c] < lum[best]) best = c;
                    c = r1[sx0]; if (lum[c] < lum[best]) best = c;
                    c = r1[sx1]; if (lum[c] < lum[best]) best = c;
                    drow[x] = best;
                }
            }
            return;
        }
    }
    Rgn c; rgn_set(&c, clip);
    blit(desktop, ax, ay, w->surf->w, w->surf->h, w->surf, 0, 0, 0xCC0020, &c, 0, 0, NULL);
    /* layered descendants (MDI children) inside this window */
    extern void compose_children(Wnd *p, int ax, int ay, Rc clip);
    compose_children(w, ax, ay, clip);
}
void compose_children(Wnd *p, int ax, int ay, Rc clip) {
    /* walk descendants; layered ones draw at their absolute position clipped to the parent client area */
    Wnd *stack[64]; int n = 0;
    for (Wnd *c = wnd_get(p->first_child); c; c = wnd_get(c->next_sib)) if (n < 64) stack[n++] = c;
    for (int i = n - 1; i >= 0; i--) {     /* bottom first */
        Wnd *c = stack[i];
        if (!c->visible) continue;
        int cx = ax + p->client.l + c->rect.l, cy = ay + p->client.t + c->rect.t;
        Rc pc = rc_off(p->client, ax, ay);
        Rc cc = rc_isect(clip, pc);
        if (wnd_is_layered(c)) compose_layer(c, cx, cy, cc);
        else compose_children(c, cx, cy, cc);
    }
}
extern void dd_compose_overlay(Surf *desk);
void compose_screen(void) {
    if (!desktop) return;
    PROF_BEGIN;
    extern void layout_update(void); layout_update();
    Rgn all; rgn_set(&all, rc_make(0, 0, screen_w, screen_h));
    Wnd *stack[256]; int n = 0;
    for (Wnd *c = wnd_get(desk->first_child); c; c = wnd_get(c->next_sib)) if (n < 256) stack[n++] = c;
    /* 3DS layout: only the visible parts of the 400x660 desktop (saves ~1/3 of the compose work) */
    extern int layout_visible_rects(Rc *out);
    Rc vis[2]; int nv = layout_visible_rects(vis);
    if (!nv) { vis[0] = rc_make(0, 0, screen_w, screen_h); nv = 1; }
    for (int v = 0; v < nv; v++) {
        Rc r = rc_isect(vis[v], rc_make(0, 0, desktop->w, desktop->h));
        if (r.r <= r.l || r.b <= r.t) continue;
        for (int y = r.t; y < r.b; y++) memset(desktop->pix + (size_t)y * desktop->pitch + r.l, sys_color_index(1), (size_t)(r.r - r.l));
        for (int i = n - 1; i >= 0; i--) compose_layer(stack[i], stack[i]->rect.l, stack[i]->rect.t, r);
    }
    extern void layout_overlay(Surf *desk); layout_overlay(desktop);
    plat_present(desktop->pix, desktop->w, desktop->h, desktop->pitch, sys_pal);
    desk_dirty = 0;
    PROF_END(PZ_COMPOSE);
}
volatile uint32_t wnd_gui_pump_ms;   /* last time the GUI thread pumped messages (3DS busy overlay) */
void wnd_compose_now(void) { last_compose = plat_ticks_ms(); compose_screen(); }
static void maybe_compose(void) {
    uint32_t now = plat_ticks_ms();
    wnd_gui_pump_ms = now;
#ifdef __3DS__
#define COMPOSE_MS 33   /* 30 fps: the desktop rebuild + conversion is the main host cost on the old 3DS */
#else
#define COMPOSE_MS 16
#endif
    if (desk_dirty && now - last_compose >= COMPOSE_MS) { last_compose = now; compose_screen(); }
}

/* ================================================================ non-client painting */
static void draw_caption_button(DC *d, Rc r, int kind) {
    dc_fill_rect(d, r, sys_color_index(15));
    dc_edge(d, r, 1, 1);
    uint8_t k = sys_color_index(18);
    int cx = (r.l + r.r) / 2, cy = (r.t + r.b) / 2;
    if (kind == 0) { for (int i = -3; i <= 3; i++) { dc_fill_rect(d, rc_make(cx + i - 1, cy + i, cx + i + 1, cy + i + 1), k); dc_fill_rect(d, rc_make(cx - i - 1, cy + i, cx - i + 1, cy + i + 1), k); } }
    else if (kind == 1) dc_fill_rect(d, rc_make(r.l + 4, r.b - 5, r.l + 10, r.b - 3), k);
    else if (kind == 2) { dc_frame_rect(d, rc_make(r.l + 3, r.t + 2, r.r - 4, r.b - 3), k); dc_fill_rect(d, rc_make(r.l + 3, r.t + 3, r.r - 4, r.t + 4), k); }
    else { dc_frame_rect(d, rc_make(r.l + 5, r.t + 2, r.r - 3, r.b - 6), k); dc_frame_rect(d, rc_make(r.l + 3, r.t + 5, r.r - 6, r.b - 3), k); }
}
static Rc caption_rect(Wnd *w) { int f = frame_w(w); return rc_make(f, f, w->rect.r - w->rect.l - f, f + caption_h(w)); }
static void scrollbar_paint(Wnd *w, DC *d, int bar);
static void nc_paint(Wnd *w) {
    uint32_t hdc = dc_new_window(w->hwnd, 0, NULL);
    DC *d = dc_get(hdc);
    /* exclude client */
    Rgn cl; rgn_set(&cl, rc_off(w->client, d->ox, d->oy)); rgn_sub(&d->vis, &cl);
    int W = w->rect.r - w->rect.l, H = w->rect.b - w->rect.t;
    Rc r = rc_make(0, 0, W, H);
    int f = frame_w(w);
    if (f >= 3) {
        dc_edge(d, r, 1, 1);
        if (f == 4) dc_frame_rect(d, rc_make(2, 2, W - 2, H - 2), sys_color_index(15)), dc_frame_rect(d, rc_make(3, 3, W - 3, H - 3), sys_color_index(15));
        else dc_frame_rect(d, rc_make(2, 2, W - 2, H - 2), sys_color_index(15));
    } else if (f == 1) dc_frame_rect(d, r, sys_color_index(6));
    if (has_caption(w)) {
        Rc cr = caption_rect(w);
        int act = (w->hwnd == active_hwnd) || ((w->exstyle & 0x40) && parent_of(w)->mdi_active == w->hwnd);
        dc_fill_rect(d, rc_make(cr.l, cr.t, cr.r, cr.b - 1), sys_color_index(act ? 2 : 3));
        dc_fill_rect(d, rc_make(cr.l, cr.b - 1, cr.r, cr.b), sys_color_index(15));
        uint32_t ot = d->text_color; int obm = d->bk_mode; uint32_t of = d->font;
        d->text_color = sys_color(act ? 9 : 19); d->bk_mode = 1;
        static uint32_t capfont;
        if (!capfont) { capfont = gdi_new(GO_FONT); GObj *o = gdi_get(capfont); o->stock = 1; o->font = font_get("MS Sans Serif", 13, (w->exstyle & 0x80) ? 400 : 700); strcpy(o->face, "MS Sans Serif"); o->lfWeight = 700; }
        d->font = capfont;
        Rc tr = rc_make(cr.l + 3, cr.t, cr.r - 40, cr.b - 1);
        Rgn save = d->vis; rgn_isect_rc(&d->vis, rc_off(tr, d->ox, d->oy));
        dc_text_out(d, cr.l + 4, cr.t + 2, w->text, (int)strlen(w->text), NULL, 0);
        d->vis = save;
        d->text_color = ot; d->bk_mode = obm; d->font = of;
        int bh = caption_h(w) - 4, bw = bh + 2;
        int x = cr.r - 2 - bw;
        if (w->style & 0x80000u) { draw_caption_button(d, rc_make(x, cr.t + 2, x + bw, cr.t + 2 + bh), 0); x -= bw + 2; }
        if (w->style & 0x30000u) {
            draw_caption_button(d, rc_make(x, cr.t + 2, x + bw, cr.t + 2 + bh), w->maximized ? 3 : 2); x -= bw;
            draw_caption_button(d, rc_make(x, cr.t + 2, x + bw, cr.t + 2 + bh), 1);
        }
    }
    if (!(w->style & 0x40000000u) && w->menu) {
        int mh = menu_bar_height(w);
        Rc mb = rc_make(f, f + caption_h(w), W - f, f + caption_h(w) + mh);
        menu_draw_bar(w, d, mb);
    }
    if (w->exstyle & 0x200) {
        Rc ce = rc_make(w->client.l - 2, w->client.t - 2, w->client.r + 2 + ((w->style & 0x200000u) ? 16 : 0), w->client.b + 2 + ((w->style & 0x100000u) ? 16 : 0));
        dc_edge(d, ce, 0, 1);
    } else if (w->exstyle & 0x20000) {
        Rc ce = rc_make(w->client.l - 1, w->client.t - 1, w->client.r + 1, w->client.b + 1);
        dc_fill_rect(d, rc_make(ce.l, ce.t, ce.r, ce.t + 1), sys_color_index(16));
        dc_fill_rect(d, rc_make(ce.l, ce.t, ce.l + 1, ce.b), sys_color_index(16));
        dc_fill_rect(d, rc_make(ce.l, ce.b - 1, ce.r, ce.b), sys_color_index(20));
        dc_fill_rect(d, rc_make(ce.r - 1, ce.t, ce.r, ce.b), sys_color_index(20));
    }
    if (w->style & 0x200000u) scrollbar_paint(w, d, 1);
    if (w->style & 0x100000u) scrollbar_paint(w, d, 0);
    if ((w->style & 0x300000u) == 0x300000u) dc_fill_rect(d, rc_make(w->client.r, w->client.b, w->client.r + 16, w->client.b + 16), sys_color_index(15));
    dc_release(hdc);
    nc_dirty_map[(w->hwnd - HW_BASE) / 4] = 0;
}

/* ---- scroll bars (window style bars) ---- */
static Rc sb_rect(Wnd *w, int bar) {
    if (bar == 1) return rc_make(w->client.r, w->client.t, w->client.r + 16, w->client.b);
    return rc_make(w->client.l, w->client.b, w->client.r, w->client.b + 16);
}
static void sb_thumb(Wnd *w, int bar, Rc r, int *pos, int *len) {
    int span = (bar ? r.b - r.t : r.r - r.l) - 32;
    int range = w->scroll[bar].max - w->scroll[bar].min + 1;
    int page = w->scroll[bar].page;
    if (span < 8 || range <= 0 || (page && page >= range)) { *pos = -1; *len = 0; return; }
    int tl = page ? span * page / range : 16; if (tl < 8) tl = 8; if (tl > span) tl = span;
    int maxpos = w->scroll[bar].max - (page ? page - 1 : 0) - w->scroll[bar].min;
    int p = maxpos > 0 ? (w->scroll[bar].pos - w->scroll[bar].min) * (span - tl) / maxpos : 0;
    if (p < 0) p = 0; if (p > span - tl) p = span - tl;
    *pos = 16 + p; *len = tl;
}
static void draw_arrow(DC *d, Rc r, int dir) {
    dc_fill_rect(d, r, sys_color_index(15));
    dc_edge(d, r, 1, 1);
    uint8_t k = sys_color_index(18);
    int cx = (r.l + r.r) / 2, cy = (r.t + r.b) / 2;
    for (int i = 0; i < 4; i++) {
        if (dir == 0) dc_fill_rect(d, rc_make(cx - i, cy - 2 + i, cx + i + 1, cy - 1 + i), k);       /* up */
        else if (dir == 1) dc_fill_rect(d, rc_make(cx - 3 + i, cy - 1 + i - 1, cx + 4 - i, cy + i - 1 + 0), k);  /* down */
        else if (dir == 2) dc_fill_rect(d, rc_make(cx - 2 + i, cy - i, cx - 1 + i, cy + i + 1), k);   /* left */
        else dc_fill_rect(d, rc_make(cx + 1 - i, cy - 3 + i, cx + 2 - i, cy + 4 - i), k);         /* right */
    }
}
static void scrollbar_paint(Wnd *w, DC *d, int bar) {
    Rc r = sb_rect(w, bar);
    dc_fill_rect(d, r, rgb_to_index(0xE0E0E0));
    if (bar) { draw_arrow(d, rc_make(r.l, r.t, r.r, r.t + 16), 0); draw_arrow(d, rc_make(r.l, r.b - 16, r.r, r.b), 1); }
    else { draw_arrow(d, rc_make(r.l, r.t, r.l + 16, r.b), 2); draw_arrow(d, rc_make(r.r - 16, r.t, r.r, r.b), 3); }
    int pos, len; sb_thumb(w, bar, r, &pos, &len);
    if (pos >= 0) {
        Rc t = bar ? rc_make(r.l, r.t + pos, r.r, r.t + pos + len) : rc_make(r.l + pos, r.t, r.l + pos + len, r.b);
        dc_fill_rect(d, t, sys_color_index(15)); dc_edge(d, t, 1, 1);
    }
}

/* ================================================================ painting messages */
static Wnd *find_update(Wnd *p, uint32_t tid, uint32_t filter) {
    for (Wnd *c = wnd_get(p->first_child); c; c = wnd_get(c->next_sib)) {
        if (!c->visible) continue;
        if ((c->has_update || nc_dirty_flag(c)) && c->tid == tid && (!filter || filter == c->hwnd)) return c;
        Wnd *r = find_update(c, tid, filter);
        if (r) return r;
    }
    return NULL;
}

/* ================================================================ input */
static Wnd *child_at(Wnd *p, int sx, int sy) {
    /* top-most visible enabled child containing screen point */
    for (Wnd *c = wnd_get(p->first_child); c; c = wnd_get(c->next_sib)) {
        if (!c->visible) continue;
        int ax, ay; wnd_abs_origin(c, &ax, &ay);
        Rc r = rc_make(ax, ay, ax + c->rect.r - c->rect.l, ay + c->rect.b - c->rect.t);
        if (!rc_in(&r, sx, sy)) continue;
        if (p != desk) {
            int px, py; wnd_abs_origin(p, &px, &py);
            Rc pc = rc_off(p->client, px, py);
            if (!rc_in(&pc, sx, sy)) continue;
        }
        if (c->cls && c->cls->builtin == 2 && (c->style & 0xF) == 7) continue;   /* group boxes are transparent */
        if (!c->enabled) return c;
        Wnd *d = child_at(c, sx, sy);
        return d ? d : c;
    }
    return NULL;
}
static Wnd *window_at(int sx, int sy) { return child_at(desk, sx, sy); }

static int hit_test(Wnd *w, int sx, int sy) {
    int ax, ay; wnd_abs_origin(w, &ax, &ay);
    int x = sx - ax, y = sy - ay;
    if (rc_in(&w->client, x, y)) return 1;            /* HTCLIENT */
    int W = w->rect.r - w->rect.l, H = w->rect.b - w->rect.t;
    if (w->style & 0x200000u) { Rc r = sb_rect(w, 1); if (rc_in(&r, x, y)) return 7; }   /* HTVSCROLL */
    if (w->style & 0x100000u) { Rc r = sb_rect(w, 0); if (rc_in(&r, x, y)) return 6; }   /* HTHSCROLL */
    if (has_caption(w)) {
        Rc cr = caption_rect(w);
        if (rc_in(&cr, x, y)) {
            int bh = caption_h(w) - 4, bw = bh + 2, bx = cr.r - 2 - bw;
            if ((w->style & 0x80000u)) { if (x >= bx) return 20; bx -= bw + 2; }  /* HTCLOSE */
            if (w->style & 0x30000u) { if (x >= bx) return 9; bx -= bw; if (x >= bx) return 8; }
            return 2;   /* HTCAPTION */
        }
    }
    if (!(w->style & 0x40000000u) && w->menu) {
        int f = frame_w(w), mt = f + caption_h(w);
        if (y >= mt && y < mt + menu_bar_height(w)) return 5;   /* HTMENU */
    }
    if ((w->style & 0x40000u) && !w->maximized) {
        int e = 4;
        int L = x < e, R = x >= W - e, T = y < e, B = y >= H - e;
        if (T && L) return 13; if (T && R) return 14; if (B && L) return 16; if (B && R) return 17;
        if (L) return 10; if (R) return 11; if (T) return 12; if (B) return 15;
    }
    return 18;   /* HTBORDER */
}

static struct { int active; uint32_t hwnd; int ht; int sx, sy; Rc start; int sb_bar, sb_part; uint32_t sb_next; int sb_drag_off; } drag;

static int is_modal_blocked(Wnd *w);
static void scroll_click(Wnd *w, int bar, int sx, int sy, int down);

static void post_mouse(Wnd *w, uint32_t msg, int sx, int sy, uint32_t keys) {
    int ax, ay; wnd_abs_origin(w, &ax, &ay);
    int cx = sx - ax - w->client.l, cy = sy - ay - w->client.t;
    /* button down in a child: WM_PARENTNOTIFY to each parent up the chain (not with
     * WS_EX_NOPARENTNOTIFY). The game's map frame selects creatures this way: the map view
     * itself has no click handler. */
    if (msg == 0x201 || msg == 0x203 || msg == 0x204 || msg == 0x207) {
        uint32_t nmsg = msg == 0x203 ? 0x201 : msg;
        for (Wnd *ch = w; ch && (ch->style & 0x40000000u) && !(ch->exstyle & 4); ) {
            Wnd *pp = wnd_get(ch->parent); if (!pp) break;
            int px, py; wnd_abs_origin(pp, &px, &py);
            int x = sx - px - pp->client.l, y = sy - py - pp->client.t;
            uint32_t ph = ch->hwnd;
            wnd_send(pp->hwnd, 0x210, nmsg, (uint32_t)((x & 0xFFFF) | ((y & 0xFFFF) << 16)));
            ch = wnd_get(pp->hwnd);
            if (!wnd_get(ph) || !ch) return;   /* destroyed by the notification */
        }
        if (!wnd_get(w->hwnd)) return;
    }
    wnd_post(w->hwnd, msg, keys, (uint32_t)((cx & 0xFFFF) | ((cy & 0xFFFF) << 16)));
}

static void handle_mouse(int type, int sx, int sy) {
    mouse_x = (uint32_t)sx; mouse_y = (uint32_t)sy;
    uint32_t keys = (key_state[1] ? 1 : 0) | (key_state[2] ? 2 : 0) | (key_state[0x10] ? 4 : 0) | (key_state[0x11] ? 8 : 0);
    if (drag.active) {
        Wnd *w = wnd_get(drag.hwnd);
        if (!w) { drag.active = 0; return; }
        int dx = sx - drag.sx, dy = sy - drag.sy;
        if (drag.ht == 2) {
            if (type == PEV_MOUSEMOVE) { wnd_set_pos(w, drag.start.l + dx, drag.start.t + dy, 0, 0, 1 | 4); }
        } else if (drag.ht >= 10 && drag.ht <= 17) {
            if (type == PEV_MOUSEMOVE) {
                Rc r = drag.start;
                int ht = drag.ht;
                if (ht == 10 || ht == 13 || ht == 16) r.l += dx;
                if (ht == 11 || ht == 14 || ht == 17) r.r += dx;
                if (ht == 12 || ht == 13 || ht == 14) r.t += dy;
                if (ht == 15 || ht == 16 || ht == 17) r.b += dy;
                if (r.r - r.l < 80) r.r = r.l + 80; if (r.b - r.t < 40) r.b = r.t + 40;
                wnd_set_pos(w, r.l, r.t, r.r - r.l, r.b - r.t, 4);
            }
        } else if (drag.ht == 6 || drag.ht == 7) {
            if (type == PEV_MOUSEMOVE && drag.sb_part == 5) scroll_click(w, drag.sb_bar, sx, sy, 2);
            if (type == PEV_LUP) scroll_click(w, drag.sb_bar, sx, sy, 0);
        }
        if (type == PEV_LUP) { drag.active = 0; if (drag.ht == 2 || drag.ht >= 10) wnd_send(w->hwnd, 0x232, 0, 0); }
        return;
    }
    Wnd *w = wnd_get(capture_hwnd);
    int nc = 0;
    if (w && rt_verbose && type != PEV_MOUSEMOVE) rt_log("mouse %d at %d,%d -> captured by hwnd %X class %s '%s'", type, sx, sy, w->hwnd, w->cls ? w->cls->name : "?", w->text);
    if (!w) {
        w = window_at(sx, sy);
        if (!w) return;
        if (!w->enabled || is_modal_blocked(w)) {
            if (type == PEV_LDOWN || type == PEV_RDOWN) {
                /* clicking a disabled owner activates its modal popup */
                Wnd *top = w; while (top && (top->style & 0x40000000u)) top = wnd_get(top->parent);
                Wnd *pop = top ? wnd_get(top->last_active_popup) : NULL;
                if (pop && pop->visible) wnd_activate(pop);
            }
            return;
        }
        int ht = hit_test(w, sx, sy);
        if (rt_verbose && type != PEV_MOUSEMOVE) rt_log("mouse %d at %d,%d -> hwnd %X class %s id %u ht %d", type, sx, sy, w->hwnd, w->cls->name, w->id, ht);
        uint32_t msgcode = type == PEV_MOUSEMOVE ? 0x200 : type == PEV_LDOWN ? 0x201 : type == PEV_LUP ? 0x202 : type == PEV_RDOWN ? 0x204 : 0x205;
        wnd_send(w->hwnd, 0x20, w->hwnd, (uint32_t)ht | (msgcode << 16));    /* WM_SETCURSOR */
        w = wnd_get(w->hwnd); if (!w) return;
        if (ht != 1) {
            nc = 1;
            if (type == PEV_LDOWN) {
                Wnd *top = w; while (top && (top->style & 0x40000000u) && !(top->exstyle & 0x40)) top = wnd_get(top->parent);
                if (top && (top->exstyle & 0x40)) { Wnd *mc = parent_of(top); wnd_send(mc->hwnd, 0x222, top->hwnd, 0); }   /* WM_MDIACTIVATE */
                else wnd_activate(w);
                w = wnd_get(w->hwnd); if (!w) return;
                if (ht == 2 && !w->maximized) { drag.active = 1; drag.hwnd = w->hwnd; drag.ht = 2; drag.sx = sx; drag.sy = sy; drag.start = w->rect; wnd_send(w->hwnd, 0x231, 0, 0); return; }
                if (ht >= 10 && ht <= 17) { drag.active = 1; drag.hwnd = w->hwnd; drag.ht = ht; drag.sx = sx; drag.sy = sy; drag.start = w->rect; wnd_send(w->hwnd, 0x231, 0, 0); return; }
                if (ht == 20) { wnd_post(w->hwnd, 0x112, 0xF060, 0); return; }        /* SC_CLOSE */
                if (ht == 9) { wnd_post(w->hwnd, 0x112, w->maximized ? 0xF120 : 0xF030, 0); return; }
                if (ht == 8) { wnd_post(w->hwnd, 0x112, 0xF020, 0); return; }
                if (ht == 6 || ht == 7) { drag.active = 1; drag.hwnd = w->hwnd; drag.ht = ht; drag.sb_bar = ht == 7; scroll_click(w, ht == 7, sx, sy, 1); return; }
                if (ht == 5) { menu_track_bar(w, sx, sy); return; }
            }
            return;
        }
        if ((type == PEV_LDOWN || type == PEV_RDOWN) && !(capture_hwnd && wnd_get(capture_hwnd))) {
            /* activation (not while the mouse is captured, e.g. a dropped combo list) */
            Wnd *top = w; while (top && (top->style & 0x40000000u) && !(top->exstyle & 0x40)) top = wnd_get(top->parent);
            uint32_t r = wnd_send(w->hwnd, 0x21, top ? top->hwnd : 0, (uint32_t)ht | ((type == PEV_LDOWN ? 0x201u : 0x204u) << 16));
            w = wnd_get(w->hwnd); if (!w) return;
            if (top && (top->exstyle & 0x40)) { Wnd *mc = parent_of(top); if (mc->mdi_active != top->hwnd) wnd_send(mc->hwnd, 0x222, top->hwnd, 0); }
            else if (top) wnd_activate(top);
            w = wnd_get(w->hwnd); if (!w) return;
            if (r == 4 || r == 2) return;     /* MA_NOACTIVATEANDEAT / MA_ACTIVATEANDEAT */
        }
    }
    (void)nc;
    switch (type) {
    case PEV_MOUSEMOVE: post_mouse(w, 0x200, sx, sy, keys); break;
    case PEV_LDOWN: {
        static uint32_t last_t, last_h; static int lx, ly;
        uint32_t now = plat_ticks_ms();
        int dbl = (w->cls->style & 8) && last_h == w->hwnd && now - last_t < 500 && abs(lx - sx) < 4 && abs(ly - sy) < 4;
        post_mouse(w, dbl ? 0x203 : 0x201, sx, sy, keys | 1);
        last_t = dbl ? 0 : now; last_h = w->hwnd; lx = sx; ly = sy;
        break;
    }
    case PEV_LUP: post_mouse(w, 0x202, sx, sy, keys & ~1u); break;
    case PEV_RDOWN: post_mouse(w, 0x204, sx, sy, keys | 2); break;
    case PEV_RUP: post_mouse(w, 0x205, sx, sy, keys & ~2u); break;
    }
}

/* a mouse move as if the user moved the mouse (desktop coords): WM_SETCURSOR + WM_MOUSEMOVE */
void wnd_fake_mouse_move(int sx, int sy) { handle_mouse(PEV_MOUSEMOVE, sx, sy); }

static void scroll_click(Wnd *w, int bar, int sx, int sy, int down) {
    int ax, ay; wnd_abs_origin(w, &ax, &ay);
    int x = sx - ax, y = sy - ay;
    Rc r = sb_rect(w, bar);
    int v = bar ? y - r.t : x - r.l, len = bar ? r.b - r.t : r.r - r.l;
    uint32_t msg = bar ? 0x115 : 0x114;
    if (down == 1) {
        int pos, tl; sb_thumb(w, bar, r, &pos, &tl);
        int part;
        if (v < 16) part = 0; else if (v >= len - 16) part = 1;
        else if (pos >= 0 && v >= pos && v < pos + tl) part = 5;
        else part = (pos >= 0 && v < pos) ? 2 : 3;
        drag.sb_part = part; drag.sb_drag_off = v - pos;
        if (part != 5) wnd_send(w->hwnd, msg, (uint32_t)part, 0);
    } else if (down == 2 && drag.sb_part == 5) {
        int pos, tl; sb_thumb(w, bar, r, &pos, &tl);
        int span = len - 32 - tl;
        int range = w->scroll[bar].max - w->scroll[bar].min - (w->scroll[bar].page ? w->scroll[bar].page - 1 : 0);
        int np = span > 0 ? w->scroll[bar].min + (v - drag.sb_drag_off - 16) * range / span : w->scroll[bar].min;
        if (np < w->scroll[bar].min) np = w->scroll[bar].min;
        if (np > w->scroll[bar].min + range) np = w->scroll[bar].min + range;
        w->scroll[bar].flags = np;
        wnd_send(w->hwnd, msg, 5 | ((uint32_t)(np & 0xFFFF) << 16), 0);   /* SB_THUMBTRACK */
    } else if (down == 0) {
        if (drag.sb_part == 5) wnd_send(w->hwnd, msg, 4 | ((uint32_t)(w->scroll[bar].flags & 0xFFFF) << 16), 0);  /* SB_THUMBPOSITION */
        wnd_send(w->hwnd, msg, 8, 0);   /* SB_ENDSCROLL */
    }
}

static void handle_key(int type, int vk) {
    if (vk < 0 || vk > 255) return;
    if (type == PEV_KEYDOWN) key_state[vk] = 0x80; else if (type == PEV_KEYUP) key_state[vk] = 0;
    uint32_t h = focus_hwnd ? focus_hwnd : active_hwnd;
    if (rt_verbose) rt_log("key %d vk %X -> focus %X active %X", type, vk, focus_hwnd, active_hwnd);
    if (!wnd_get(h)) return;
    if (type == PEV_CHAR) wnd_post(h, 0x102, (uint32_t)vk, 1);
    else wnd_post(h, type == PEV_KEYDOWN ? 0x100 : 0x101, (uint32_t)vk, type == PEV_KEYDOWN ? 1 : 0xC0000001u);
}

static int quit_requested;
void rt_wait_poll(void) {}
/* platform events with touch translated to desktop mouse events */
static int touch_right;
int rt_poll_event(PEvent *e) {
    extern int layout_touch_intercept(int type, int bx, int by);
    do { if (!plat_poll_event(e)) return 0; }
    while ((e->type == PEV_TOUCHDOWN || e->type == PEV_TOUCHMOVE || e->type == PEV_TOUCHUP) && !e->key && layout_touch_intercept(e->type, e->x, e->y));
    if (e->type == PEV_TOUCHDOWN || e->type == PEV_TOUCHMOVE || e->type == PEV_TOUCHUP) {
        extern void layout_touch_to_desktop(int bx, int by, int *x, int *y);
        int x, y; layout_touch_to_desktop(e->x, e->y, &x, &y);
        if (e->type == PEV_TOUCHDOWN) { touch_right = e->key; mouse_x = (uint32_t)x; mouse_y = (uint32_t)y; e->type = touch_right ? PEV_RDOWN : PEV_LDOWN; }
        else if (e->type == PEV_TOUCHUP) e->type = touch_right ? PEV_RUP : PEV_LUP;
        else e->type = PEV_MOUSEMOVE;
        e->x = x; e->y = y;
    }
    return 1;
}
void layout_key(int type, int vk);
static void pump_platform(void) {
    PEvent e;
    { static uint32_t dumped; const char *dm = getenv("EVO_WINDUMP_MS"); if (dm && !dumped && plat_ticks_ms() > (uint32_t)atoi(dm)) { dumped = 1; extern void wnd_dump_all(void); wnd_dump_all(); } }
    { extern void layout_idle(void); layout_idle(); }
    while (rt_poll_event(&e)) {
        if (e.type == PEV_BUTTON) { extern void layout_button(int btn); layout_button(e.key); continue; }
        if (e.type == PEV_PAN) { extern void layout_pan_event(int dx, int dy); layout_pan_event(e.x, e.y); continue; }
        if (e.type == PEV_LDOWN || e.type == PEV_RDOWN) handle_mouse(PEV_MOUSEMOVE, e.x, e.y);
        switch (e.type) {
        case PEV_MOUSEMOVE: case PEV_LDOWN: case PEV_LUP: case PEV_RDOWN: case PEV_RUP:
            if (e.type == PEV_LDOWN) key_state[1] = 0x80; if (e.type == PEV_LUP) key_state[1] = 0;
            if (e.type == PEV_RDOWN) key_state[2] = 0x80; if (e.type == PEV_RUP) key_state[2] = 0;
            handle_mouse(e.type, e.x, e.y); break;
        case PEV_KEYDOWN: case PEV_KEYUP: case PEV_CHAR: handle_key(e.type, e.key); break;
        case PEV_QUIT: quit_requested = 1; if (wnd_get(active_hwnd)) wnd_post(active_hwnd, 0x10, 0, 0); else rt_exit(0); break;
        }
    }
}
int msg_input_ready(void) { MsgQueue *q = mq_of(cur_thread); return q->r != q->w; }

/* timers */
typedef struct { uint32_t hwnd, id, elapse, proc, next, tid; int used; } Timer;
static Timer timers[64];

/* fetch next message; returns 1 if found */
static int get_msg(uint32_t pmsg, uint32_t hwnd, uint32_t fmin, uint32_t fmax, int remove) {
    GThread *t = cur_thread;
    MsgQueue *q = mq_of(t);
    if (t == gui_thread) { pump_platform(); maybe_compose(); }
    if (q->quit && q->r == q->w) {
        WR32(pmsg, 0); WR32(pmsg + 4, 0x12); WR32(pmsg + 8, q->quit_code); WR32(pmsg + 12, 0);
        if (remove) q->quit = 0;
        return 2;
    }
    for (int i = q->r; i != q->w; i = (i + 1) % 1024) {
        Msg *m = &q->q[i];
        if (hwnd && m->hwnd != hwnd) {
            /* include children of hwnd */
            Wnd *x = wnd_get(m->hwnd); int ok = 0;
            while (x) { if (x->hwnd == hwnd) { ok = 1; break; } x = wnd_get(x->parent); }
            if (!ok) continue;
        }
        if ((fmin || fmax) && (m->msg < fmin || m->msg > fmax)) continue;
        WR32(pmsg, m->hwnd); WR32(pmsg + 4, m->msg); WR32(pmsg + 8, m->wp); WR32(pmsg + 12, m->lp);
        WR32(pmsg + 16, m->time); WR32(pmsg + 20, m->x); WR32(pmsg + 24, m->y);
        if (remove) {
            /* remove entry i by shifting */
            int j = i;
            while (j != q->r) { int pj = (j + 1023) % 1024; q->q[j] = q->q[pj]; j = pj; }
            q->r = (q->r + 1) % 1024;
        }
        return 1;
    }
    /* paint */
    if ((!fmin && !fmax) || (fmin <= 0xF && fmax >= 0xF)) {
        Wnd *pw = find_update(desk, t->tid, hwnd);
        if (pw) {
            if (!pw->has_update && nc_dirty_flag(pw)) {
                wnd_send(pw->hwnd, 0x85, 1, 0);    /* WM_NCPAINT */
                pw = wnd_get(pw->hwnd);
                if (pw) nc_dirty_map[(pw->hwnd - HW_BASE) / 4] = 0;
                return get_msg(pmsg, hwnd, fmin, fmax, remove);
            }
            WR32(pmsg, pw->hwnd); WR32(pmsg + 4, 0xF); WR32(pmsg + 8, 0); WR32(pmsg + 12, 0);
            WR32(pmsg + 16, plat_ticks_ms()); WR32(pmsg + 20, mouse_x); WR32(pmsg + 24, mouse_y);
            return 1;
        }
    }
    /* timers */
    if ((!fmin && !fmax) || (fmin <= 0x113 && fmax >= 0x113)) {
        uint32_t now = plat_ticks_ms();
        for (int i = 0; i < 64; i++) {
            Timer *tm = &timers[i];
            if (!tm->used || tm->tid != t->tid || (int32_t)(now - tm->next) < 0) continue;
            if (hwnd && tm->hwnd != hwnd) continue;
            WR32(pmsg, tm->hwnd); WR32(pmsg + 4, 0x113); WR32(pmsg + 8, tm->id); WR32(pmsg + 12, tm->proc);
            WR32(pmsg + 16, now); WR32(pmsg + 20, mouse_x); WR32(pmsg + 24, mouse_y);
            if (remove) tm->next = now + (tm->elapse ? tm->elapse : 1);
            return 1;
        }
    }
    return 0;
}
static void idle_wait(void) {
    /* woken by posted messages (sync_notify) or after 5 ms to poll input/timers */
    uint64_t t0 = prof_on ? plat_ticks_us() : 0;
    sync_wait(sync_epoch_now(), 5);
    if (prof_on) prof_wait(2, 0, 5, plat_ticks_us() - t0);
}

HOSTFN(H_USER32_GetMessageA) {
    uint32_t p = A(0), hwnd = A(1), fmin = A(2), fmax = A(3);
    for (;;) {
        int r = get_msg(p, hwnd, fmin, fmax, 1);
        if (r == 2) { c->eax = 0; break; }
        if (r) { c->eax = 1; break; }
        idle_wait();
    }
    RET_STD(4);
}
HOSTFN(H_USER32_PeekMessageA) {
    int r = get_msg(A(0), A(1), A(2), A(3), A(4) & 1);
    if (!r) { static int n; if (++n % 4 == 0) gil_yield(); }
    c->eax = r != 0; RET_STD(5);
}
HOSTFN(H_USER32_WaitMessage) {
    for (;;) {
        if (cur_thread == gui_thread) { pump_platform(); maybe_compose(); }
        MsgQueue *q = mq_of(cur_thread);
        if (q->r != q->w || find_update(desk, cur_thread->tid, 0)) break;
        uint32_t now = plat_ticks_ms(); int due = 0;
        for (int i = 0; i < 64; i++) if (timers[i].used && timers[i].tid == cur_thread->tid && (int32_t)(now - timers[i].next) >= 0) due = 1;
        if (due) break;
        idle_wait();
    }
    c->eax = 1; RET_STD(0);
}
extern uint32_t wait_handles(uint32_t n, const uint32_t *hs, int all, uint32_t timeout, int msgwait);
HOSTFN(H_USER32_MsgWaitForMultipleObjects) {
    uint32_t n = A(0), hs[64];
    for (uint32_t i = 0; i < n && i < 64; i++) hs[i] = RD32(A(1) + 4 * i);
    if (cur_thread == gui_thread) { pump_platform(); maybe_compose(); }
    uint64_t t0 = prof_on ? plat_ticks_us() : 0;
    c->eax = wait_handles(n, hs, (int)A(2), A(3), 1);
    if (prof_on) prof_wait(2, RD32(c->esp), A(3), plat_ticks_us() - t0);
    RET_STD(5);
}
HOSTFN(H_USER32_TranslateMessage) { c->eax = 0; RET_STD(1); }
HOSTFN(H_USER32_DispatchMessageA) {
    uint32_t p = A(0);
    uint32_t hwnd = RD32(p), msg = RD32(p + 4), wp = RD32(p + 8), lp = RD32(p + 12);
    if (rt_verbose && (msg == 0x201 || msg == 0x202 || msg == 0x111 || msg == 0x100)) rt_log("dispatch msg %04X to %X wp %X lp %X", msg, hwnd, wp, lp);
    if (msg == 0x113 && lp) { c->eax = guest_call(lp, 4, (uint32_t[]){ hwnd, msg, wp, plat_ticks_ms() }); RET_STD(1); return; }
    c->eax = wnd_get(hwnd) ? wnd_send(hwnd, msg, wp, lp) : 0;
    if (msg == 0xF) {
        /* if the window did not validate itself, do it now */
        Wnd *w = wnd_get(hwnd); if (w && w->has_update) { w->has_update = 0; w->update_erase = 0; }
    }
    RET_STD(1);
}
HOSTFN(H_USER32_PostMessageA) {
    uint32_t h = A(0);
    if (h == 0xFFFF) { for (Wnd *w = wnd_get(desk->first_child); w; w = wnd_get(w->next_sib)) wnd_post(w->hwnd, A(1), A(2), A(3)); }
    else if (h == 0) mq_put(mq_of(cur_thread), 0, A(1), A(2), A(3));
    else wnd_post(h, A(1), A(2), A(3));
    c->eax = 1; RET_STD(4);
}
HOSTFN(H_USER32_PostThreadMessageA) {
    GThread *t = thread_by_tid(A(0));
    if (t) mq_put(mq_of(t), 0, A(1), A(2), A(3));
    c->eax = t != NULL; RET_STD(4);
}
HOSTFN(H_USER32_PostQuitMessage) { rt_log("PostQuitMessage(%d) from %08X", (int)A(0), RD32(c->esp)); rt_backtrace(c); MsgQueue *q = mq_of(cur_thread); q->quit = 1; q->quit_code = A(0); RET_STD(1); }
HOSTFN(H_USER32_SendMessageA) { c->eax = wnd_send(A(0), A(1), A(2), A(3)); RET_STD(4); }
HOSTFN(H_USER32_InSendMessage) { c->eax = 0; RET_STD(0); }
HOSTFN(H_USER32_GetMessagePos) { c->eax = (mouse_x & 0xFFFF) | (mouse_y << 16); RET_STD(0); }
HOSTFN(H_USER32_GetMessageTime) { c->eax = plat_ticks_ms(); RET_STD(0); }
HOSTFN(H_USER32_CallWindowProcA) {
    uint32_t proc = A(0);
    c->eax = proc ? guest_call(proc, 4, (uint32_t[]){ A(1), A(2), A(3), A(4) }) : 0;
    RET_STD(5);
}

/* hooks */
HOSTFN(H_USER32_SetWindowsHookExA) {
    int id = (int32_t)A(0);
    for (int i = 0; i < 16; i++) if (!hooks[i].used) {
        hooks[i].used = 1; hooks[i].id = id; hooks[i].proc = A(1); hooks[i].tid = A(3);
        c->eax = 0x9100 + i; RET_STD(4); return;
    }
    c->eax = 0; RET_STD(4);
}
HOSTFN(H_USER32_UnhookWindowsHookEx) { uint32_t i = A(0) - 0x9100; if (i < 16) hooks[i].used = 0; c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_CallNextHookEx) { c->eax = 0; RET_STD(4); }

/* timers */
HOSTFN(H_USER32_SetTimer) {
    uint32_t hwnd = A(0), id = A(1);
    Timer *t = NULL;
    for (int i = 0; i < 64; i++) if (timers[i].used && timers[i].hwnd == hwnd && hwnd && timers[i].id == id) t = &timers[i];
    if (!t) for (int i = 0; i < 64; i++) if (!timers[i].used) { t = &timers[i]; break; }
    if (!t) { c->eax = 0; RET_STD(4); return; }
    t->used = 1; t->hwnd = hwnd; t->id = hwnd ? id : (uint32_t)(0x7000 + (t - timers)); t->elapse = A(2); t->proc = A(3);
    t->tid = cur_thread->tid; t->next = plat_ticks_ms() + A(2);
    c->eax = t->id; RET_STD(4);
}
HOSTFN(H_USER32_KillTimer) {
    for (int i = 0; i < 64; i++) if (timers[i].used && timers[i].hwnd == A(0) && timers[i].id == A(1)) timers[i].used = 0;
    c->eax = 1; RET_STD(2);
}

/* ================================================================ DefWindowProc */
uint32_t def_window_proc(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    Wnd *w = wnd_get(hwnd);
    if (!w) return 0;
    switch (msg) {
    case 0x81: /* WM_NCCREATE */
        if (lp && RD32(lp + 36)) { free(w->text); w->text = strdup(gstr(RD32(lp + 36))); }
        { int vs = (w->style & 0x200000u) != 0, hs = (w->style & 0x100000u) != 0;
          if (vs) { w->scroll[1].max = 100; } if (hs) { w->scroll[0].max = 100; } }
        return 1;
    case 0x83: return 0;   /* WM_NCCALCSIZE */
    case 0x85: nc_paint(w); return 0;
    case 0x86: /* WM_NCACTIVATE */ wnd_nc_dirty(w); return 1;
    case 0x84: { int ht = hit_test(w, (int16_t)(lp & 0xFFFF), (int16_t)(lp >> 16)); return (uint32_t)ht; }
    case 0x0C: free(w->text); w->text = strdup(gstr(lp)); wnd_nc_dirty(w); return 1;   /* WM_SETTEXT */
    case 0x0D: { uint32_t n = (uint32_t)strlen(w->text); if (wp) { gstrcpy(lp, w->text, wp); return n < wp ? n : wp - 1; } return 0; }
    case 0x0E: return (uint32_t)strlen(w->text);
    case 0x0F: { uint32_t ps = g_calloc(64); extern uint32_t begin_paint(uint32_t, uint32_t); uint32_t dc = begin_paint(hwnd, ps); (void)dc; extern void end_paint(uint32_t, uint32_t); end_paint(hwnd, ps); g_free(ps); return 0; }
    case 0x14: { /* WM_ERASEBKGND */
        uint32_t br = w->cls ? w->cls->bg_brush : 0;
        if (!br) return 0;
        if (br <= 31) br = sys_brush((int)br - 1);
        DC *d = dc_get(wp); GObj *b = gdi_get_type(br, GO_BRUSH);
        if (d && b) dc_fill_brush(d, rc_make(-10000, -10000, 10000, 10000), b);
        return 1;
    }
    case 0x10: wnd_destroy(hwnd); return 0;      /* WM_CLOSE */
    case 0x112: { /* WM_SYSCOMMAND */
        uint32_t sc = wp & 0xFFF0;
        if (sc == 0xF060) wnd_send(hwnd, 0x10, 0, 0);
        else if (sc == 0xF030) wnd_show(w, 3);
        else if (sc == 0xF020) wnd_show(w, 6);
        else if (sc == 0xF120) wnd_show(w, 9);
        return 0;
    }
    case 0x20: { /* WM_SETCURSOR */
        Wnd *p = wnd_get(w->parent);
        if (p && (w->style & 0x40000000u)) { uint32_t r = wnd_send(p->hwnd, 0x20, wp, lp); if (r) return r; }
        return 0;
    }
    case 0x21: { /* WM_MOUSEACTIVATE */
        Wnd *p = wnd_get(w->parent);
        if (p && (w->style & 0x40000000u)) { uint32_t r = wnd_send(p->hwnd, 0x21, wp, lp); if (r) return r; }
        return 1;
    }
    case 0x06: if (wp & 0xFFFF) { if (!focus_hwnd || !wnd_get(focus_hwnd) || wnd_layer(wnd_get(focus_hwnd)) != w) wnd_set_focus(hwnd); } return 0;
    case 0x47: { /* WM_WINDOWPOSCHANGED */
        uint32_t fl = RD32(lp + 24);
        if (!(fl & 2)) wnd_send(hwnd, 0x03, 0, (uint32_t)(((w->rect.l + w->client.l) & 0xFFFF) | (((w->rect.t + w->client.t) & 0xFFFF) << 16)));
        if (!(fl & 1)) wnd_send(hwnd, 0x05, w->maximized ? 2 : w->minimized ? 1 : 0, (uint32_t)((w->client.r - w->client.l) | ((w->client.b - w->client.t) << 16)));
        return 0;
    }
    case 0x24: return 0;
    case 0x7B: return 0;    /* WM_CONTEXTMENU */
    case 0x0133: case 0x0134: case 0x0135: case 0x0136: case 0x0137: case 0x0138: case 0x0132: case 0x0019: {
        /* WM_CTLCOLOR*: */
        DC *d = dc_get(wp);
        if (d) { d->text_color = sys_color(8); d->bk_color = (msg == 0x133 || msg == 0x134) ? sys_color(5) : sys_color(15); }
        return (msg == 0x133 || msg == 0x134) ? sys_brush(5) : sys_brush(15);
    }
    case 0x100: case 0x104:
        if (wp == 0x12 || wp == 0x79) return 0;   /* ALT / F10: menu (not modelled) */
        return 0;
    case 0x31: return w->font;     /* WM_GETFONT */
    case 0x30: w->font = wp; return 0;
    case 0x7F: return 0;           /* WM_GETICON */
    case 0x18: return 0;
    }
    return 0;
}
HOSTFN(H_USER32_DefWindowProcA) { c->eax = def_window_proc(A(0), A(1), A(2), A(3)); RET_STD(4); }

/* ================================================================ painting API */
uint32_t begin_paint(uint32_t hwnd, uint32_t ps) {
    Wnd *w = wnd_get(hwnd);
    if (!w) return 0;
    if (nc_dirty_flag(w)) { wnd_send(hwnd, 0x85, 1, 0); w = wnd_get(hwnd); if (!w) return 0; nc_dirty_map[(hwnd - HW_BASE) / 4] = 0; }
    Rc upd = w->has_update ? w->update : rc_make(0, 0, 0, 0);
    int erase = w->update_erase;
    w->has_update = 0; w->update_erase = 0;
    uint32_t hdc = dc_new_window(hwnd, 1, &upd);
    if (erase) { uint32_t r = wnd_send(hwnd, 0x14, hdc, 0); erase = !r; }
    WR32(ps, hdc); WR32(ps + 4, (uint32_t)erase); prect(ps + 8, upd);
    return hdc;
}
void end_paint(uint32_t hwnd, uint32_t ps) { (void)hwnd; dc_release(RD32(ps)); }
HOSTFN(H_USER32_BeginPaint) { c->eax = begin_paint(A(0), A(1)); RET_STD(2); }
HOSTFN(H_USER32_EndPaint) { end_paint(A(0), A(1)); c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_GetDC) { c->eax = dc_new_window(A(0) ? A(0) : DESKTOP_HWND, 1, NULL); RET_STD(1); }
HOSTFN(H_USER32_GetDCEx) {
    uint32_t h = dc_new_window(A(0) ? A(0) : DESKTOP_HWND, !(A(2) & 1), NULL);
    if (A(1) && A(1) != 1) { GObj *r = gdi_get_type(A(1), GO_REGION); DC *d = dc_get(h); if (r && d) { Rgn g = r->rgn; rgn_offset(&g, d->ox, d->oy); rgn_isect(&d->vis, &g); } }
    c->eax = h; RET_STD(3);
}
HOSTFN(H_USER32_GetWindowDC) { c->eax = dc_new_window(A(0) ? A(0) : DESKTOP_HWND, 0, NULL); RET_STD(1); }
HOSTFN(H_USER32_ReleaseDC) { DC *d = dc_get(A(1)); if (d && !d->is_mem) dc_release(A(1)); c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_InvalidateRect) {
    Wnd *w = wnd_get(A(0));
    if (!A(0)) { for (Wnd *x = wnd_get(desk->first_child); x; x = wnd_get(x->next_sib)) invalidate_tree(x); }
    else if (w) { if (A(1)) { Rc r = grect(A(1)); wnd_invalidate(w, &r, (int)A(2)); } else wnd_invalidate(w, NULL, (int)A(2)); }
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_USER32_InvalidateRgn) {
    Wnd *w = wnd_get(A(0)); GObj *r = gdi_get_type(A(1), GO_REGION);
    if (w) { if (r) { Rc b = rgn_box(&r->rgn); wnd_invalidate(w, &b, (int)A(2)); } else wnd_invalidate(w, NULL, (int)A(2)); }
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_USER32_ValidateRect) { Wnd *w = wnd_get(A(0)); if (w) { if (!A(1)) w->has_update = 0; else if (w->has_update) { Rc r = grect(A(1)); Rc u = w->update; if (r.l <= u.l && r.t <= u.t && r.r >= u.r && r.b >= u.b) w->has_update = 0; } } c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_GetUpdateRect) {
    Wnd *w = wnd_get(A(0));
    int has = w && w->has_update;
    if (A(1)) prect(A(1), has ? w->update : rc_make(0, 0, 0, 0));
    c->eax = (uint32_t)has; RET_STD(3);
}
HOSTFN(H_USER32_GetUpdateRgn) {
    Wnd *w = wnd_get(A(0)); GObj *r = gdi_get_type(A(1), GO_REGION);
    if (r) { if (w && w->has_update) rgn_set(&r->rgn, w->update); else r->rgn.n = 0; }
    c->eax = (w && w->has_update) ? 2 : 1; RET_STD(3);
}
static void update_now(Wnd *w, int children) {
    if (!w) return;
    if (w->visible && (w->has_update || nc_dirty_flag(w))) {
        if (!w->has_update) { wnd_send(w->hwnd, 0x85, 1, 0); }
        else wnd_send(w->hwnd, 0x0F, 0, 0);
        w = wnd_get(w->hwnd); if (!w) return;
        w->has_update = 0;
    }
    if (children) for (Wnd *c = wnd_get(w->first_child); c; c = wnd_get(c->next_sib)) update_now(c, 1);
}
HOSTFN(H_USER32_UpdateWindow) { update_now(wnd_get(A(0)), 0); c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_RedrawWindow) {
    Wnd *w = wnd_get(A(0)); uint32_t fl = A(3);
    if (w) {
        if (fl & 1) {   /* RDW_INVALIDATE */
            if (A(1)) { Rc r = grect(A(1)); wnd_invalidate(w, &r, (fl & 4) != 0); }
            else if (fl & 0x80) invalidate_tree(w);
            else wnd_invalidate(w, NULL, (fl & 4) != 0);
            if (fl & 0x400) wnd_nc_dirty(w);
        }
        if (fl & 8) { if (!A(1)) w->has_update = 0; }   /* RDW_VALIDATE */
        if (fl & 0x100) update_now(w, (fl & 0x80) != 0);   /* RDW_UPDATENOW */
    }
    c->eax = 1; RET_STD(4);
}
HOSTFN(H_USER32_LockWindowUpdate) { c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_ScrollWindow) {
    Wnd *w = wnd_get(A(0));
    if (w) {
        int dx = (int32_t)A(1), dy = (int32_t)A(2);
        /* move child windows; repaint everything (simple and correct) */
        if (!A(2 + 1)) for (Wnd *ch = wnd_get(w->first_child); ch; ch = wnd_get(ch->next_sib)) { ch->rect = rc_off(ch->rect, dx, dy); }
        uint32_t hdc = dc_new_window(A(0), 1, NULL); DC *d = dc_get(hdc);
        if (d && d->surf) {
            Rc cr = rc_make(0, 0, w->client.r - w->client.l, w->client.b - w->client.t);
            if (A(4)) cr = rc_isect(cr, grect(A(4)));
            Rc src = rc_isect(cr, rc_off(cr, -dx, -dy));
            if (!rc_empty(&src)) {
                Surf *tmp = surf_new(src.r - src.l, src.b - src.t, 0);
                Rgn all; rgn_set(&all, rc_make(0, 0, tmp->w, tmp->h));
                blit(tmp, 0, 0, tmp->w, tmp->h, d->surf, src.l + d->ox, src.t + d->oy, 0xCC0020, &all, 0, 0, NULL);
                Rgn vis = d->vis; rgn_isect_rc(&vis, rc_off(cr, d->ox, d->oy));
                blit(d->surf, src.l + dx + d->ox, src.t + dy + d->oy, tmp->w, tmp->h, tmp, 0, 0, 0xCC0020, &vis, 0, 0, NULL);
                surf_free(tmp);
            }
            /* invalidate the exposed strip */
            if (dx > 0) { Rc r = rc_make(cr.l, cr.t, cr.l + dx, cr.b); wnd_invalidate(w, &r, 1); }
            if (dx < 0) { Rc r = rc_make(cr.r + dx, cr.t, cr.r, cr.b); wnd_invalidate(w, &r, 1); }
            if (dy > 0) { Rc r = rc_make(cr.l, cr.t, cr.r, cr.t + dy); wnd_invalidate(w, &r, 1); }
            if (dy < 0) { Rc r = rc_make(cr.l, cr.b + dy, cr.r, cr.b); wnd_invalidate(w, &r, 1); }
            desktop_dirty();
        }
        dc_release(hdc);
    }
    c->eax = 1; RET_STD(5);
}
HOSTFN(H_USER32_ScrollWindowEx) {
    Wnd *w = wnd_get(A(0));
    if (w) {
        int dx = (int32_t)A(1), dy = (int32_t)A(2);
        if (A(7) & 1) for (Wnd *ch = wnd_get(w->first_child); ch; ch = wnd_get(ch->next_sib)) ch->rect = rc_off(ch->rect, dx, dy);
        wnd_invalidate(w, NULL, (A(7) & 4) != 0);
        if (A(6)) prect(A(6), rc_make(0, 0, w->client.r - w->client.l, w->client.b - w->client.t));
    }
    c->eax = 2; RET_STD(8);
}

/* ================================================================ window API */
HOSTFN(H_USER32_RegisterClassA) {
    uint32_t p = A(0);
    const char *name = RD32(p + 36) >= 0x10000 ? gstr(RD32(p + 36)) : "atom";
    WndClass *k = class_register(name, RD32(p + 4), RD32(p), RD32(p + 12), RD32(p + 28), 0);
    k->cls_extra = RD32(p + 8); k->hinst = RD32(p + 16); k->icon = RD32(p + 20); k->cursor = RD32(p + 24); k->menu_name = RD32(p + 32);
    static uint32_t atom = 0xC100;
    c->eax = atom++; RET_STD(1);
}
HOSTFN(H_USER32_UnregisterClassA) { c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_GetClassInfoA) {
    WndClass *k = class_find_atom(A(1));
    if (!k) { c->eax = 0; RET_STD(3); return; }
    uint32_t p = A(2);
    WR32(p, k->style); WR32(p + 4, k->wndproc); WR32(p + 8, k->cls_extra); WR32(p + 12, k->wnd_extra);
    WR32(p + 16, k->hinst); WR32(p + 20, k->icon); WR32(p + 24, k->cursor); WR32(p + 28, k->bg_brush);
    WR32(p + 32, k->menu_name); WR32(p + 36, A(1));
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_USER32_GetClassNameA) { Wnd *w = wnd_get(A(0)); if (w) gstrcpy(A(1), w->cls->name, A(2)); c->eax = w ? (uint32_t)strlen(w->cls->name) : 0; RET_STD(3); }
HOSTFN(H_USER32_CreateWindowExA) {
    c->eax = create_window(A(0), A(1), A(2), NULL, A(3), (int32_t)A(4), (int32_t)A(5), (int32_t)A(6), (int32_t)A(7), A(8), A(9), A(10), A(11));
    RET_STD(12);
}
HOSTFN(H_USER32_DestroyWindow) { wnd_destroy(A(0)); c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_IsWindow) { c->eax = wnd_get(A(0)) != NULL; RET_STD(1); }
HOSTFN(H_USER32_IsWindowVisible) { Wnd *w = wnd_get(A(0)); c->eax = w && wnd_is_visible_tree(w); RET_STD(1); }
HOSTFN(H_USER32_IsWindowEnabled) { Wnd *w = wnd_get(A(0)); c->eax = w && w->enabled; RET_STD(1); }
HOSTFN(H_USER32_EnableWindow) {
    Wnd *w = wnd_get(A(0)); uint32_t was = w ? !w->enabled : 0;
    if (w && w->enabled != (A(1) != 0)) {
        w->enabled = A(1) != 0;
        if (w->enabled) w->style &= ~0x08000000u; else w->style |= 0x08000000u;
        if (!w->enabled && focus_hwnd == w->hwnd) focus_hwnd = 0;
        wnd_send(w->hwnd, 0x0A, A(1) != 0, 0);
        if (wnd_get(A(0))) wnd_invalidate(wnd_get(A(0)), NULL, 1);
    }
    c->eax = was; RET_STD(2);
}
HOSTFN(H_USER32_IsIconic) { Wnd *w = wnd_get(A(0)); c->eax = w && w->minimized; RET_STD(1); }
HOSTFN(H_USER32_IsZoomed) { Wnd *w = wnd_get(A(0)); c->eax = w && w->maximized; RET_STD(1); }
HOSTFN(H_USER32_ShowWindow) { Wnd *w = wnd_get(A(0)); uint32_t was = w && w->visible; if (w) wnd_show(w, (int)A(1)); c->eax = was; RET_STD(2); }
HOSTFN(H_USER32_ShowOwnedPopups) { c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_SetWindowPos) {
    Wnd *w = wnd_get(A(0)); uint32_t fl = A(6);
    if (w) {
        if (!(fl & 4)) {
            uint32_t after = A(1);
            Wnd *p = parent_of(w);
            if (after == 0 || after == 0xFFFFFFFFu || after == 0xFFFFFFFEu) { unlink_w(w); link_top(p, w); }
            else if (after == 1) { unlink_w(w); link_bottom(p, w); }
            else { Wnd *a = wnd_get(after); if (a && a != w && parent_of(a) == p) { unlink_w(w); w->prev_sib = a->hwnd; w->next_sib = a->next_sib; Wnd *n = wnd_get(a->next_sib); if (n) n->prev_sib = w->hwnd; a->next_sib = w->hwnd; } }
            desktop_dirty();
        }
        if ((fl & 3) != 3 || (fl & 0x20)) wnd_set_pos(w, (int32_t)A(2), (int32_t)A(3), (int32_t)A(4), (int32_t)A(5), (int)fl);
        if (fl & 0x40) wnd_show(w, (fl & 0x10) ? 8 : 5);
        if (fl & 0x80) wnd_show(w, 0);
        if (!(fl & 0x10) && !(w->style & 0x40000000u) && w->visible && !(fl & 4)) wnd_activate(w);
    }
    c->eax = 1; RET_STD(7);
}
HOSTFN(H_USER32_MoveWindow) { Wnd *w = wnd_get(A(0)); if (w) wnd_set_pos(w, (int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4), 4); c->eax = 1; RET_STD(6); }
HOSTFN(H_USER32_BeginDeferWindowPos) { c->eax = 0x9F00; RET_STD(1); }
HOSTFN(H_USER32_DeferWindowPos) {
    Wnd *w = wnd_get(A(1)); uint32_t fl = A(7);
    if (w) { if ((fl & 3) != 3) wnd_set_pos(w, (int32_t)A(3), (int32_t)A(4), (int32_t)A(5), (int32_t)A(6), (int)fl); if (fl & 0x40) wnd_show(w, 8); if (fl & 0x80) wnd_show(w, 0); }
    c->eax = A(0); RET_STD(8);
}
HOSTFN(H_USER32_EndDeferWindowPos) { c->eax = 1; RET_STD(1); }
/* Windows also activates the window: an MDI child gets WM_CHILDACTIVATE. The game reopens an info
 * window that already exists this way; without it, a window sent back with B stayed parked off
 * screen and could not be reopened (HW report 2026-12-30). */
HOSTFN(H_USER32_BringWindowToTop) {
    uint32_t h = A(0); Wnd *w = wnd_get(h);
    if (w) {
        unlink_w(w); link_top(parent_of(w), w); desktop_dirty();
        if ((w->exstyle & 0x40) && w->visible) {
            wnd_send(h, 0x22, 0, 0);
            extern void layout_on_mdiactivate(uint32_t); layout_on_mdiactivate(h);   /* also when it already was the active child */
        }
    }
    c->eax = 1; RET_STD(1);
}
HOSTFN(H_USER32_GetWindowRect) {
    Wnd *w = wnd_get(A(0));
    if (A(0) == DESKTOP_HWND || !A(0)) { prect(A(1), rc_make(0, 0, screen_w, screen_h)); c->eax = 1; RET_STD(2); return; }
    if (w) { int x, y; wnd_abs_origin(w, &x, &y); prect(A(1), rc_make(x, y, x + w->rect.r - w->rect.l, y + w->rect.b - w->rect.t)); }
    c->eax = w != NULL; RET_STD(2);
}
HOSTFN(H_USER32_GetClientRect) {
    Wnd *w = wnd_get(A(0));
    if (A(0) == DESKTOP_HWND) { prect(A(1), rc_make(0, 0, screen_w, screen_h)); c->eax = 1; RET_STD(2); return; }
    if (w) prect(A(1), rc_make(0, 0, w->client.r - w->client.l, w->client.b - w->client.t));
    c->eax = w != NULL; RET_STD(2);
}
static void client_origin(uint32_t h, int *x, int *y) {
    Wnd *w = wnd_get(h);
    if (!w) { *x = *y = 0; return; }
    wnd_abs_origin(w, x, y); *x += w->client.l; *y += w->client.t;
}
HOSTFN(H_USER32_ClientToScreen) { int x, y; client_origin(A(0), &x, &y); WR32(A(1), RD32(A(1)) + x); WR32(A(1) + 4, RD32(A(1) + 4) + y); c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_ScreenToClient) { int x, y; client_origin(A(0), &x, &y); WR32(A(1), RD32(A(1)) - x); WR32(A(1) + 4, RD32(A(1) + 4) - y); c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_MapWindowPoints) {
    int ax, ay, bx, by; client_origin(A(0), &ax, &ay); client_origin(A(1), &bx, &by);
    int dx = ax - bx, dy = ay - by;
    for (uint32_t i = 0; i < A(3); i++) { WR32(A(2) + 8 * i, RD32(A(2) + 8 * i) + dx); WR32(A(2) + 8 * i + 4, RD32(A(2) + 8 * i + 4) + dy); }
    c->eax = (uint32_t)((dx & 0xFFFF) | (dy << 16)); RET_STD(4);
}
HOSTFN(H_USER32_AdjustWindowRectEx) {
    Wnd tmp; memset(&tmp, 0, sizeof tmp); tmp.style = A(1); tmp.exstyle = A(3);
    Rc r = grect(A(0));
    int f = frame_w(&tmp), cap = caption_h(&tmp), mb = A(2) ? 19 : 0;
    int ce = (tmp.exstyle & 0x200) ? 2 : (tmp.exstyle & 0x20000) ? 1 : 0;
    r.l -= f + ce; r.r += f + ce; r.t -= f + cap + mb + ce; r.b += f + ce;
    prect(A(0), r); c->eax = 1; RET_STD(4);
}
static int is_combo_list(Wnd *w) { return w && !w->parent && w->cls && !strcmp(w->cls->name, "ComboLBox"); }
HOSTFN(H_USER32_GetWindowLongA) {
    Wnd *w = wnd_get(A(0)); int32_t i = (int32_t)A(1); uint32_t v = 0;
    if (w) switch (i) {
    case -4: v = w->wndproc; break;
    case -6: v = w->hinst; break;
    case -8: v = w->parent ? w->parent : w->owner; break;
    case -12: v = w->id; break;
    case -16: v = w->style | (w->visible ? 0x10000000u : 0) | (w->enabled ? 0 : 0x08000000u);
        if (is_combo_list(w)) v |= 0x40000000u;   /* real ComboLBox: WS_CHILD of the desktop (MFC _AfxCancelModes checks this) */
        break;
    case -20: v = w->exstyle; break;
    case -21: v = w->userdata; break;
    default: if (i >= 0 && i + 4 <= 256) { if (w->dialog && i == 4) v = w->dlg_proc; else v = *(uint32_t *)(w->extra + i); } break;
    }
    c->eax = v; RET_STD(2);
}
HOSTFN(H_USER32_SetWindowLongA) {
    Wnd *w = wnd_get(A(0)); int32_t i = (int32_t)A(1); uint32_t v = A(2), old = 0;
    if (w) switch (i) {
    case -4: old = w->wndproc; w->wndproc = v; break;
    case -6: old = w->hinst; w->hinst = v; break;
    case -12: old = w->id; w->id = v; break;
    case -16: old = w->style; w->style = v; w->visible = (v & 0x10000000u) != 0; wnd_calc_client(w); break;
    case -20: old = w->exstyle; w->exstyle = v; wnd_calc_client(w); break;
    case -21: old = w->userdata; w->userdata = v; break;
    default: if (i >= 0 && i + 4 <= 256) { if (w->dialog && i == 4) { old = w->dlg_proc; w->dlg_proc = v; } else { old = *(uint32_t *)(w->extra + i); *(uint32_t *)(w->extra + i) = v; } } break;
    }
    c->eax = old; RET_STD(3);
}
HOSTFN(H_USER32_GetWindowTextA) { Wnd *w = wnd_get(A(0)); c->eax = w ? wnd_send(A(0), 0x0D, A(2), A(1)) : 0; RET_STD(3); }
HOSTFN(H_USER32_GetWindowTextLengthA) { Wnd *w = wnd_get(A(0)); c->eax = w ? wnd_send(A(0), 0x0E, 0, 0) : 0; RET_STD(1); }
HOSTFN(H_USER32_SetWindowTextA) { Wnd *w = wnd_get(A(0)); c->eax = w ? wnd_send(A(0), 0x0C, 0, A(1)) : 0; if (w) desktop_dirty(); RET_STD(2); }
HOSTFN(H_USER32_GetParent) { Wnd *w = wnd_get(A(0)); c->eax = w ? (is_combo_list(w) ? DESKTOP_HWND : (w->style & 0x40000000u) ? w->parent : w->owner) : 0; RET_STD(1); }
HOSTFN(H_USER32_SetParent) {
    Wnd *w = wnd_get(A(0)); Wnd *p = wnd_get(A(1)); uint32_t old = w ? w->parent : 0;
    if (w) { unlink_w(w); w->parent = p ? p->hwnd : 0; link_top(p ? p : desk, w); if (!wnd_is_layered(w)) { surf_free(w->surf); w->surf = NULL; } else if (!w->surf) w->surf = surf_new(w->rect.r - w->rect.l, w->rect.b - w->rect.t, 0); desktop_dirty(); }
    c->eax = old; RET_STD(2);
}
HOSTFN(H_USER32_IsChild) { Wnd *w = wnd_get(A(1)); int r = 0; while (w && (w->style & 0x40000000u)) { w = wnd_get(w->parent); if (w && w->hwnd == A(0)) { r = 1; break; } } c->eax = (uint32_t)r; RET_STD(2); }
/* Sibling lists keep the newest window first. Windows puts a new child control at the
 * BOTTOM of the z-order, so for plain child controls the guest sees creation order:
 * GW_HWNDFIRST = first created, GW_HWNDNEXT = the next one created. MFC's DDX_Radio walks a
 * radio group with GW_HWNDNEXT (reversed, it read the New Game choices wrongly: Historical
 * Earth gave world type -1 and no terrain). Top-level windows and MDI children keep the
 * real z-order (first = topmost). */
static uint32_t sib_last(Wnd *p) { Wnd *x = wnd_get(p->first_child); while (x && wnd_get(x->next_sib)) x = wnd_get(x->next_sib); return x ? x->hwnd : 0; }
static uint32_t top_child(Wnd *p) {
    Wnd *f = wnd_get(p->first_child);
    return f && !wnd_is_layered(f) ? sib_last(p) : p->first_child;
}
HOSTFN(H_USER32_GetWindow) {
    Wnd *w = wnd_get(A(0)); uint32_t r = 0;
    int rev = w && !wnd_is_layered(w);
    if (w) switch (A(1)) {
    case 0: r = rev ? sib_last(parent_of(w)) : parent_of(w)->first_child; break;
    case 1: r = rev ? parent_of(w)->first_child : sib_last(parent_of(w)); break;
    case 2: r = rev ? w->prev_sib : w->next_sib; break;
    case 3: r = rev ? w->next_sib : w->prev_sib; break;
    case 4: r = w->owner; break;
    case 5: r = top_child(w); break;
    }
    c->eax = r; RET_STD(2);
}
HOSTFN(H_USER32_GetTopWindow) { Wnd *w = wnd_get(A(0)); c->eax = w ? top_child(w) : desk->first_child; RET_STD(1); }
HOSTFN(H_USER32_GetDesktopWindow) { c->eax = DESKTOP_HWND; RET_STD(0); }
HOSTFN(H_USER32_GetDlgCtrlID) { Wnd *w = wnd_get(A(0)); c->eax = w ? w->id : 0; RET_STD(1); }
HOSTFN(H_USER32_GetDlgItem) {
    Wnd *w = wnd_get(A(0)); uint32_t r = 0;
    if (w) for (Wnd *x = wnd_get(w->first_child); x; x = wnd_get(x->next_sib)) if (x->id == (A(1) & 0xFFFF) || x->id == A(1)) { r = x->hwnd; break; }
    c->eax = r; RET_STD(2);
}
static void enum_rec(Wnd *p, uint32_t *list, int *n) { for (Wnd *x = wnd_get(p->first_child); x && *n < 512; x = wnd_get(x->next_sib)) { list[(*n)++] = x->hwnd; enum_rec(x, list, n); } }
HOSTFN(H_USER32_EnumChildWindows) {
    Wnd *w = wnd_get(A(0));
    uint32_t list[512]; int n = 0;
    if (w) enum_rec(w, list, &n);
    for (int i = 0; i < n; i++) if (wnd_get(list[i]) && !guest_call2(A(1), list[i], A(2))) break;
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_USER32_ChildWindowFromPoint) {
    Wnd *w = wnd_get(A(0)); uint32_t r = 0;
    if (w) {
        int x = (int32_t)A(1), y = (int32_t)A(2); r = A(0);
        for (Wnd *ch = wnd_get(w->first_child); ch; ch = wnd_get(ch->next_sib)) if (rc_in(&ch->rect, x, y)) { r = ch->hwnd; break; }
        if (x < 0 || y < 0 || x >= w->client.r - w->client.l || y >= w->client.b - w->client.t) r = 0;
    }
    c->eax = r; RET_STD(3);
}
HOSTFN(H_USER32_WindowFromPoint) { Wnd *w = window_at((int32_t)A(0), (int32_t)A(1)); c->eax = w ? w->hwnd : 0; RET_STD(2); }
HOSTFN(H_USER32_FindWindowA) {
    uint32_t r = 0;
    for (Wnd *w = wnd_get(desk->first_child); w; w = wnd_get(w->next_sib)) {
        if (A(0) && A(0) >= 0x10000 && strcasecmp(w->cls->name, S(0))) continue;
        if (A(1) && strcmp(w->text, S(1))) continue;
        r = w->hwnd; break;
    }
    c->eax = r; RET_STD(2);
}
HOSTFN(H_USER32_GetWindowThreadProcessId) { Wnd *w = wnd_get(A(0)); if (A(1)) WR32(A(1), 0x44); c->eax = w ? w->tid : 0; RET_STD(2); }
HOSTFN(H_USER32_GetWindowPlacement) {
    Wnd *w = wnd_get(A(0)); uint32_t p = A(1);
    if (w) { WR32(p, 44); WR32(p + 4, 0); WR32(p + 8, w->maximized ? 3 : w->minimized ? 2 : 1); prect(p + 28, w->maximized ? w->restore_rect : w->rect); }
    c->eax = w != NULL; RET_STD(2);
}
HOSTFN(H_USER32_SetWindowPlacement) {
    Wnd *w = wnd_get(A(0)); uint32_t p = A(1);
    if (w) { Rc r = grect(p + 28); wnd_set_pos(w, r.l, r.t, r.r - r.l, r.b - r.t, 4); wnd_show(w, (int)RD32(p + 8)); }
    c->eax = 1; RET_STD(2);
}
HOSTFN(H_USER32_GetPropA) {
    Wnd *w = wnd_get(A(0)); uint32_t v = 0;
    char key[32]; if (A(1) < 0x10000) snprintf(key, sizeof key, "#%u", A(1)); else snprintf(key, sizeof key, "%s", S(1));
    for (int i = 0; w && i < w->nprops; i++) if (!strcmp(w->props[i].name, key)) v = w->props[i].val;
    c->eax = v; RET_STD(2);
}
HOSTFN(H_USER32_SetPropA) {
    Wnd *w = wnd_get(A(0));
    char key[32]; if (A(1) < 0x10000) snprintf(key, sizeof key, "#%u", A(1)); else snprintf(key, sizeof key, "%s", S(1));
    if (w) {
        int i; for (i = 0; i < w->nprops; i++) if (!strcmp(w->props[i].name, key)) break;
        if (i == w->nprops && w->nprops < 8) { snprintf(w->props[i].name, 32, "%s", key); w->nprops++; }
        if (i < 8) w->props[i].val = A(2);
    }
    c->eax = w != NULL; RET_STD(3);
}
HOSTFN(H_USER32_RemovePropA) {
    Wnd *w = wnd_get(A(0)); uint32_t v = 0;
    char key[32]; if (A(1) < 0x10000) snprintf(key, sizeof key, "#%u", A(1)); else snprintf(key, sizeof key, "%s", S(1));
    for (int i = 0; w && i < w->nprops; i++) if (!strcmp(w->props[i].name, key)) { v = w->props[i].val; w->props[i] = w->props[--w->nprops]; break; }
    c->eax = v; RET_STD(2);
}

/* focus, activation, capture */
HOSTFN(H_USER32_SetFocus) { uint32_t old = focus_hwnd; if (!A(0) || wnd_get(A(0))) wnd_set_focus(A(0)); c->eax = old; RET_STD(1); }
HOSTFN(H_USER32_GetFocus) { c->eax = wnd_get(focus_hwnd) ? focus_hwnd : 0; RET_STD(0); }
HOSTFN(H_USER32_GetActiveWindow) { c->eax = wnd_get(active_hwnd) ? active_hwnd : 0; RET_STD(0); }
HOSTFN(H_USER32_GetForegroundWindow) { c->eax = wnd_get(active_hwnd) ? active_hwnd : 0; RET_STD(0); }
HOSTFN(H_USER32_SetActiveWindow) { uint32_t old = active_hwnd; wnd_activate(wnd_get(A(0))); c->eax = old; RET_STD(1); }
HOSTFN(H_USER32_SetForegroundWindow) { wnd_activate(wnd_get(A(0))); c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_GetLastActivePopup) { Wnd *w = wnd_get(A(0)); Wnd *p = w ? wnd_get(w->last_active_popup) : NULL; c->eax = (p && p->visible) ? p->hwnd : A(0); RET_STD(1); }
HOSTFN(H_USER32_SetCapture) { uint32_t old = capture_hwnd; capture_hwnd = A(0); c->eax = old; RET_STD(1); }
HOSTFN(H_USER32_ReleaseCapture) { uint32_t old = capture_hwnd; capture_hwnd = 0; if (wnd_get(old)) wnd_send(old, 0x215, 0, 0); c->eax = 1; RET_STD(0); }
HOSTFN(H_USER32_GetCapture) { c->eax = wnd_get(capture_hwnd) ? capture_hwnd : 0; RET_STD(0); }
void wnd_invalidate_all(void) { for (Wnd *x = wnd_get(desk->first_child); x; x = wnd_get(x->next_sib)) invalidate_tree(x); desktop_dirty(); }
HOSTFN(H_USER32_GetCursorPos) { WR32(A(0), mouse_x); WR32(A(0) + 4, mouse_y); c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_SetCursorPos) { mouse_x = A(0); mouse_y = A(1); c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_ClipCursor) { c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_SetCursor) { static uint32_t cur; uint32_t o = cur; cur = A(0); c->eax = o; RET_STD(1); }
HOSTFN(H_USER32_ShowCursor) { static int cnt; cnt += A(0) ? 1 : -1; c->eax = (uint32_t)cnt; RET_STD(1); }
HOSTFN(H_USER32_LoadCursorA) { c->eax = 0x9E00 + (A(1) & 0xFF); RET_STD(2); }
HOSTFN(H_USER32_LoadIconA) { c->eax = 0x9D00 + (A(1) & 0xFF); RET_STD(2); }
HOSTFN(H_USER32_DestroyCursor) { c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_DestroyIcon) { c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_GetKeyState) { uint32_t vk = A(0) & 0xFF; c->eax = key_state[vk] ? 0xFF80 : 0; RET_STD(1); }
HOSTFN(H_USER32_GetAsyncKeyState) { uint32_t vk = A(0) & 0xFF; c->eax = key_state[vk] ? 0x8000 : 0; RET_STD(1); }
HOSTFN(H_USER32_MapVirtualKeyA) { c->eax = A(0); RET_STD(2); }

/* modal check: a window is blocked if its top-level owner chain is disabled */
static int is_modal_blocked(Wnd *w) {
    Wnd *top = w; while (top && (top->style & 0x40000000u)) top = wnd_get(top->parent);
    return top && !top->enabled;
}

/* scroll API */
static int sb_index(uint32_t bar) { return bar == 1 ? 1 : 0; }
HOSTFN(H_USER32_SetScrollRange) {
    Wnd *w = wnd_get(A(0)); int b = sb_index(A(1));
    if (w && A(1) < 2) { w->scroll[b].min = (int32_t)A(2); w->scroll[b].max = (int32_t)A(3); if (A(4)) wnd_nc_dirty(w); }
    c->eax = 1; RET_STD(5);
}
HOSTFN(H_USER32_GetScrollRange) { Wnd *w = wnd_get(A(0)); int b = sb_index(A(1)); if (w) { WR32(A(2), w->scroll[b].min); WR32(A(3), w->scroll[b].max); } c->eax = 1; RET_STD(4); }
HOSTFN(H_USER32_SetScrollPos) {
    Wnd *w = wnd_get(A(0)); int b = sb_index(A(1)); uint32_t old = 0;
    if (w && A(1) < 2) { old = (uint32_t)w->scroll[b].pos; w->scroll[b].pos = (int32_t)A(2); if (A(3)) { wnd_nc_dirty(w); desktop_dirty(); } }
    else if (w && A(1) == 2) { extern uint32_t ctl_sb_set(Wnd *, int, int, int, int, int); old = ctl_sb_set(w, 1, (int32_t)A(2), 0, 0, 0); }
    c->eax = old; RET_STD(4);
}
HOSTFN(H_USER32_GetScrollPos) {
    Wnd *w = wnd_get(A(0)); int b = sb_index(A(1));
    if (w && A(1) == 2) { extern int ctl_sb_get(Wnd *, int); c->eax = (uint32_t)ctl_sb_get(w, 0); }
    else c->eax = w ? (uint32_t)w->scroll[b].pos : 0;
    RET_STD(2);
}
HOSTFN(H_USER32_SetScrollInfo) {
    Wnd *w = wnd_get(A(0)); uint32_t si = A(2); uint32_t mask = RD32(si + 4);
    if (w && A(1) == 2) { extern uint32_t ctl_sb_setinfo(Wnd *, uint32_t); c->eax = ctl_sb_setinfo(w, si); RET_STD(4); return; }
    int b = sb_index(A(1));
    if (w) {
        if (mask & 1) { w->scroll[b].min = (int32_t)RD32(si + 8); w->scroll[b].max = (int32_t)RD32(si + 12); }
        if (mask & 2) w->scroll[b].page = (int32_t)RD32(si + 16);
        if (mask & 4) w->scroll[b].pos = (int32_t)RD32(si + 20);
        int mx = w->scroll[b].max - (w->scroll[b].page ? w->scroll[b].page - 1 : 0);
        if (w->scroll[b].pos > mx) w->scroll[b].pos = mx;
        if (w->scroll[b].pos < w->scroll[b].min) w->scroll[b].pos = w->scroll[b].min;
        /* auto show/hide like Windows */
        int need = w->scroll[b].max > w->scroll[b].min && (!w->scroll[b].page || w->scroll[b].page <= w->scroll[b].max - w->scroll[b].min);
        uint32_t bit = b ? 0x200000u : 0x100000u;
        if (!(mask & 8)) {
            int had = (w->style & bit) != 0;
            if (need != had) { if (need) w->style |= bit; else w->style &= ~bit; wnd_set_pos(w, 0, 0, 0, 0, 1 | 2 | 4 | 0x20); }
        }
        wnd_nc_dirty(w); desktop_dirty();
        c->eax = (uint32_t)w->scroll[b].pos;
    } else c->eax = 0;
    RET_STD(4);
}
HOSTFN(H_USER32_GetScrollInfo) {
    Wnd *w = wnd_get(A(0)); uint32_t si = A(2); uint32_t mask = RD32(si + 4);
    if (w && A(1) == 2) { extern uint32_t ctl_sb_getinfo(Wnd *, uint32_t); c->eax = ctl_sb_getinfo(w, si); RET_STD(3); return; }
    int b = sb_index(A(1));
    if (w) {
        if (mask & 1) { WR32(si + 8, w->scroll[b].min); WR32(si + 12, w->scroll[b].max); }
        if (mask & 2) WR32(si + 16, w->scroll[b].page);
        if (mask & 4) WR32(si + 20, w->scroll[b].pos);
        if (mask & 0x10) WR32(si + 24, w->scroll[b].flags);
    }
    c->eax = w != NULL; RET_STD(3);
}
HOSTFN(H_USER32_ShowScrollBar) {
    Wnd *w = wnd_get(A(0));
    if (w && A(1) <= 3) {
        uint32_t bits = A(1) == 0 ? 0x100000u : A(1) == 1 ? 0x200000u : 0x300000u;
        uint32_t ns = A(2) ? (w->style | bits) : (w->style & ~bits);
        if (ns != w->style) { w->style = ns; wnd_set_pos(w, 0, 0, 0, 0, 1 | 2 | 4 | 0x20); }
    }
    c->eax = 1; RET_STD(3);
}

/* misc */
HOSTFN(H_USER32_GetSystemMetrics) {
    int i = (int)A(0); int v = 0;
    switch (i) {
    case 0: v = screen_w; break; case 1: v = screen_h; break;
    case 2: v = 16; break; case 3: v = 16; break; case 4: v = 18; break;
    case 5: case 6: v = 1; break; case 7: case 8: v = 3; break;
    case 9: case 10: v = 16; break; case 11: case 12: v = 32; break; case 13: case 14: v = 32; break;
    case 15: v = 19; break; case 16: v = screen_w; break; case 17: v = screen_h - 18; break;
    case 19: v = 1; break; case 20: v = 16; break; case 21: v = 16; break;
    case 28: v = 112; break; case 29: v = 27; break; case 30: case 31: v = 18; break;
    case 32: case 33: v = 4; break; case 34: v = 112; break; case 35: v = 27; break;
    case 36: case 37: v = 4; break; case 43: v = 2; break;
    case 45: case 46: v = 2; break; case 49: case 50: v = 16; break; case 51: v = 15; break;
    case 52: case 53: v = 16; break; case 55: v = 18; break; case 59: v = screen_w + 8; break; case 60: v = screen_h + 8; break;
    case 61: v = screen_w; break; case 62: v = screen_h; break;
    case 67: v = 0; break;  /* SM_CLEANBOOT */
    }
    c->eax = (uint32_t)v; RET_STD(1);
}
HOSTFN(H_USER32_SystemParametersInfoA) {
    uint32_t act = A(0), p = A(2);
    if (act == 0x30 && p) prect(p, rc_make(0, 0, screen_w, screen_h));   /* SPI_GETWORKAREA */
    else if (act == 0x29 && p) {   /* SPI_GETNONCLIENTMETRICS */
        memset(GPTR(p + 4), 0, RD32(p) > 4 ? RD32(p) - 4 : 0);
        WR32(p + 4, 1); WR32(p + 8, 16); WR32(p + 12, 16); WR32(p + 16, 18); WR32(p + 20, 18);
        WR32(p + 24, -11); gstrcpy(p + 24 + 28, "MS Sans Serif", 32);
    }
    c->eax = 1; RET_STD(4);
}
HOSTFN(H_USER32_GetSysColor) { c->eax = sys_color((int)A(0)); RET_STD(1); }
HOSTFN(H_USER32_GetSysColorBrush) { c->eax = sys_brush((int)A(0)); RET_STD(1); }
HOSTFN(H_USER32_RegisterWindowMessageA) {
    static char *names[64]; static int n;
    for (int i = 0; i < n; i++) if (!strcmp(names[i], S(0))) { c->eax = 0xC000 + i; RET_STD(1); return; }
    if (n < 64) names[n] = strdup(S(0));
    c->eax = 0xC000 + n++; RET_STD(1);
}
HOSTFN(H_USER32_RegisterClipboardFormatA) { static uint32_t n = 0xC080; c->eax = n++; RET_STD(1); }
HOSTFN(H_USER32_IsClipboardFormatAvailable) { c->eax = 0; RET_STD(1); }
HOSTFN(H_USER32_CountClipboardFormats) { c->eax = 0; RET_STD(0); }
HOSTFN(H_USER32_MessageBeep) { c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_WinHelpA) { c->eax = 1; RET_STD(4); }
HOSTFN(H_USER32_ReuseDDElParam) { c->eax = A(4) | (A(3) << 16); RET_STD(5); }
HOSTFN(H_USER32_UnpackDDElParam) { if (A(2)) WR32(A(2), A(1) & 0xFFFF); if (A(3)) WR32(A(3), A(1) >> 16); c->eax = 1; RET_STD(4); }
HOSTFN(H_USER32_HideCaret) { c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_ShowCaret) { c->eax = 1; RET_STD(1); }

/* rect helpers */
HOSTFN(H_USER32_SetRect) { prect(A(0), rc_make((int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4))); c->eax = 1; RET_STD(5); }
HOSTFN(H_USER32_SetRectEmpty) { prect(A(0), rc_make(0, 0, 0, 0)); c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_CopyRect) { if (A(0) && A(1)) prect(A(0), grect(A(1))); c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_IsRectEmpty) { Rc r = grect(A(0)); c->eax = rc_empty(&r); RET_STD(1); }
HOSTFN(H_USER32_EqualRect) { Rc a = grect(A(0)), b = grect(A(1)); c->eax = !memcmp(&a, &b, sizeof a); RET_STD(2); }
HOSTFN(H_USER32_PtInRect) { Rc r = grect(A(0)); c->eax = rc_in(&r, (int32_t)A(1), (int32_t)A(2)); RET_STD(3); }
HOSTFN(H_USER32_InflateRect) { Rc r = grect(A(0)); r.l -= (int32_t)A(1); r.r += (int32_t)A(1); r.t -= (int32_t)A(2); r.b += (int32_t)A(2); prect(A(0), r); c->eax = 1; RET_STD(3); }
HOSTFN(H_USER32_OffsetRect) { prect(A(0), rc_off(grect(A(0)), (int32_t)A(1), (int32_t)A(2))); c->eax = 1; RET_STD(3); }
HOSTFN(H_USER32_IntersectRect) { Rc r = rc_isect(grect(A(1)), grect(A(2))); prect(A(0), r); c->eax = !rc_empty(&r); RET_STD(3); }
HOSTFN(H_USER32_UnionRect) { Rc r = rc_union(grect(A(1)), grect(A(2))); prect(A(0), r); c->eax = !rc_empty(&r); RET_STD(3); }
HOSTFN(H_USER32_SubtractRect) {
    Rc a = grect(A(1)), b = grect(A(2));
    Rc i = rc_isect(a, b);
    if (!rc_empty(&i)) {
        if (i.t == a.t && i.b == a.b) { if (i.l == a.l) a.l = i.r; else if (i.r == a.r) a.r = i.l; }
        else if (i.l == a.l && i.r == a.r) { if (i.t == a.t) a.t = i.b; else if (i.b == a.b) a.b = i.t; }
    }
    prect(A(0), a); c->eax = !rc_empty(&a); RET_STD(3);
}
HOSTFN(H_USER32_FillRect) {
    DC *d = dc_get(A(0)); uint32_t br = A(2);
    if (br && br <= 31) br = sys_brush((int)br - 1);
    if (d) {
        Rc r = grect(A(1));
        /* logical -> device (MM_TEXT offsets) */
        r = rc_off(r, -d->win_ox + d->vp_ox, -d->win_oy + d->vp_oy);
        dc_fill_brush(d, r, gdi_get_type(br, GO_BRUSH));
    }
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_USER32_FrameRect) {
    DC *d = dc_get(A(0)); GObj *b = gdi_get_type(A(2), GO_BRUSH);
    if (d && b) { Rc r = rc_off(grect(A(1)), -d->win_ox + d->vp_ox, -d->win_oy + d->vp_oy); dc_frame_rect(d, r, dc_color(d, b->color)); }
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_USER32_InvertRect) {
    DC *d = dc_get(A(0));
    if (d && d->surf) {
        Rc r = rc_off(grect(A(1)), -d->win_ox + d->vp_ox + d->ox, -d->win_oy + d->vp_oy + d->oy);
        Rgn g = d->vis;
        for (int i = 0; i < g.n; i++) { Rc x = rc_isect(r, g.r[i]); for (int y = x.t; y < x.b; y++) for (int xx = x.l; xx < x.r; xx++) d->surf->pix[y * d->surf->pitch + xx] ^= 0xFF; }
        desktop_dirty();
    }
    c->eax = 1; RET_STD(2);
}
HOSTFN(H_USER32_DrawFocusRect) {
    DC *d = dc_get(A(0));
    if (d && d->surf) {
        Rc r = rc_off(grect(A(1)), -d->win_ox + d->vp_ox + d->ox, -d->win_oy + d->vp_oy + d->oy);
        Rgn g = d->vis;
        for (int i = 0; i < g.n; i++) {
            for (int x = r.l; x < r.r; x += 2) { if (rc_in(&g.r[i], x, r.t)) d->surf->pix[r.t * d->surf->pitch + x] ^= 0xFF; if (rc_in(&g.r[i], x, r.b - 1)) d->surf->pix[(r.b - 1) * d->surf->pitch + x] ^= 0xFF; }
            for (int y = r.t + 2; y < r.b - 1; y += 2) { if (rc_in(&g.r[i], r.l, y)) d->surf->pix[y * d->surf->pitch + r.l] ^= 0xFF; if (rc_in(&g.r[i], r.r - 1, y)) d->surf->pix[y * d->surf->pitch + r.r - 1] ^= 0xFF; }
        }
        desktop_dirty();
    }
    c->eax = 1; RET_STD(2);
}
HOSTFN(H_USER32_DrawEdge) {
    DC *d = dc_get(A(0)); uint32_t edge = A(2), fl = A(3);
    if (d) {
        Rc r = rc_off(grect(A(1)), -d->win_ox + d->vp_ox, -d->win_oy + d->vp_oy);
        int raised = (edge & 1) || (edge & 4);   /* BDR_RAISEDOUTER / RAISEDINNER */
        int thick = (edge & 3) && (edge & 0xC);
        if ((fl & 0xF) == 0xF) dc_edge(d, r, raised, thick);
        else {
            uint8_t hi = sys_color_index(20), sh = sys_color_index(16);
            uint8_t tl = raised ? hi : sh, br = raised ? sh : hi;
            if (fl & 1) dc_fill_rect(d, rc_make(r.l, r.t, r.l + 1, r.b), tl);
            if (fl & 2) dc_fill_rect(d, rc_make(r.l, r.t, r.r, r.t + 1), tl);
            if (fl & 4) dc_fill_rect(d, rc_make(r.r - 1, r.t, r.r, r.b), br);
            if (fl & 8) dc_fill_rect(d, rc_make(r.l, r.b - 1, r.r, r.b), br);
        }
        if (fl & 0x2000) {   /* BF_ADJUST */
            int k = thick ? 2 : 1;
            prect(A(1), rc_make(r.l + k, r.t + k, r.r - k, r.b - k));
        }
    }
    c->eax = 1; RET_STD(4);
}

/* text drawing */
int draw_text(DC *d, const char *s, int n, Rc *r, uint32_t fmt, int calc_only) {
    Font *f; { GObj *fo = gdi_get_type(d->font, GO_FONT); f = fo && fo->font ? fo->font : font_default(); }
    if (n < 0) n = (int)strlen(s);
    int lineh = f->height;
    int y = r->t;
    int maxw = 0;
    int width = r->r - r->l;
    char line[1024];
    const char *p = s, *end = s + n;
    int lines = 0;
    while (p < end || lines == 0) {
        /* build one line */
        int ll = 0;
        if (fmt & 0x20) {   /* DT_SINGLELINE */
            while (p < end && ll < 1023) { char ch = *p++; if (ch != '\r' && ch != '\n') line[ll++] = ch; }
        } else {
            const char *ls = p; int lastsp = -1; const char *lastsp_p = NULL;
            while (p < end && *p != '\n' && ll < 1023) {
                if (*p == '\r') { p++; continue; }
                line[ll] = *p;
                if (*p == ' ') { lastsp = ll; lastsp_p = p; }
                ll++; p++;
                if ((fmt & 0x10) && font_text_width(f, line, ll) > width && ll > 1) {   /* DT_WORDBREAK */
                    if (lastsp >= 0) { ll = lastsp; p = lastsp_p + 1; }
                    else { ll--; p--; }
                    break;
                }
            }
            if (p < end && *p == '\n') p++;
            (void)ls;
        }
        line[ll] = 0;
        /* prefix '&' */
        char vis[1024]; int vl = 0; int ul = -1;
        for (int i = 0; i < ll; i++) {
            if (!(fmt & 0x800) && line[i] == '&') { if (i + 1 < ll && line[i + 1] == '&') { vis[vl++] = '&'; i++; } else ul = vl; continue; }
            vis[vl++] = line[i];
        }
        vis[vl] = 0;
        int tw = font_text_width(f, vis, vl);
        if (tw > maxw) maxw = tw;
        if (!calc_only) {
            int x = r->l;
            if (fmt & 1) x = r->l + (width - tw) / 2; else if (fmt & 2) x = r->r - tw;
            int yy = y;
            if ((fmt & 0x20) && (fmt & 4)) yy = r->t + (r->b - r->t - lineh) / 2;
            else if ((fmt & 0x20) && (fmt & 8)) yy = r->b - lineh;
            int dx = x - d->win_ox + d->vp_ox, dy = yy - d->win_oy + d->vp_oy;
            Rgn save = d->vis;
            if (!(fmt & 0x100)) rgn_isect_rc(&d->vis, rc_off(rc_off(*r, -d->win_ox + d->vp_ox, -d->win_oy + d->vp_oy), d->ox, d->oy));
            dc_text_out(d, dx, dy, vis, vl, NULL, 0);
            if (ul >= 0) { int ux = dx + font_text_width(f, vis, ul); dc_fill_rect(d, rc_make(ux, dy + f->ascent + 1, ux + f->w[(uint8_t)vis[ul]], dy + f->ascent + 2), dc_color(d, d->text_color)); }
            d->vis = save;
        }
        y += lineh;
        lines++;
        if (fmt & 0x20) break;
        if (p >= end) break;
    }
    if (calc_only) { r->r = r->l + maxw; r->b = r->t + lines * lineh; }
    return lines * lineh;
}
HOSTFN(H_USER32_DrawTextA) {
    DC *d = dc_get(A(0)); Rc r = grect(A(3)); uint32_t fmt = A(4);
    int h = 0;
    if (d) {
        h = draw_text(d, S(1), (int32_t)A(2), &r, fmt, (fmt & 0x400) != 0);
        if (fmt & 0x400) prect(A(3), r);
    }
    c->eax = (uint32_t)h; RET_STD(5);
}
HOSTFN(H_USER32_TabbedTextOutA) {
    DC *d = dc_get(A(0)); const char *s = S(3); int n = (int32_t)A(4);
    int x = (int32_t)A(1), y = (int32_t)A(2);
    Font *f = font_default(); { GObj *fo = d ? gdi_get_type(d->font, GO_FONT) : NULL; if (fo && fo->font) f = fo->font; }
    int ntabs = (int32_t)A(5); uint32_t tabs = A(6); int org = (int32_t)A(7);
    int cx = x; int seg = 0;
    for (int i = 0; i <= n; i++) {
        if (i == n || s[i] == '\t') {
            if (d) dc_text_out(d, cx - d->win_ox + d->vp_ox, y - d->win_oy + d->vp_oy, s + seg, i - seg, NULL, 0);
            cx += font_text_width(f, s + seg, i - seg);
            if (i < n) {
                int next = 0;
                if (ntabs > 0) { for (int k = 0; k < ntabs; k++) { int t = org + (int32_t)RD32(tabs + 4 * k); if (t > cx) { next = t; break; } } if (!next) { int t = (int32_t)RD32(tabs + 4 * (ntabs - 1)); next = t ? org + ((cx - org) / t + 1) * t : cx; } }
                else next = org + ((cx - org) / (8 * f->avgw) + 1) * 8 * f->avgw;
                cx = next;
            }
            seg = i + 1;
        }
    }
    c->eax = (uint32_t)((cx - x) | (f->height << 16)); RET_STD(8);
}
HOSTFN(H_USER32_GetTabbedTextExtentA) {
    DC *d = dc_get(A(0)); const char *s = S(1); int n = (int32_t)A(2);
    Font *f = font_default(); { GObj *fo = d ? gdi_get_type(d->font, GO_FONT) : NULL; if (fo && fo->font) f = fo->font; }
    int w = 0; for (int i = 0; i < n; i++) w += s[i] == '\t' ? 8 * f->avgw : f->w[(uint8_t)s[i]];
    c->eax = (uint32_t)(w | (f->height << 16)); RET_STD(5);
}
HOSTFN(H_USER32_GrayStringA) {
    DC *d = dc_get(A(0));
    if (d && A(3) && !A(2)) {
        uint32_t ot = d->text_color; d->text_color = sys_color(17);
        int n = (int32_t)A(4); const char *s = S(3); if (n <= 0) n = (int)strlen(s);
        dc_text_out(d, (int32_t)A(5), (int32_t)A(6), s, n, NULL, 0);
        d->text_color = ot;
    }
    c->eax = 1; RET_STD(9);
}
HOSTFN(H_USER32_wsprintfA) {
    extern int gfmt(char *out, int max, const char *f, uint32_t ap, int wide);
    char buf[1100]; int n = gfmt(buf, 1025, S(1), c->esp + 12, 0);
    gstrcpy(A(0), buf, 1025); c->eax = (uint32_t)(n > 1024 ? 1024 : n); RET_CDECL();
}
HOSTFN(H_USER32_wvsprintfA) {
    extern int gfmt(char *out, int max, const char *f, uint32_t ap, int wide);
    char buf[1100]; int n = gfmt(buf, 1025, S(1), A(2), 0);
    gstrcpy(A(0), buf, 1025); c->eax = (uint32_t)(n > 1024 ? 1024 : n); RET_STD(3);
}
HOSTFN(H_USER32_CharNextA) { c->eax = RD8(A(0)) ? A(0) + 1 : A(0); RET_STD(1); }
HOSTFN(H_USER32_CharUpperA) {
    if (A(0) < 0x10000) c->eax = (uint32_t)toupper((int)A(0));
    else { for (char *p = GPTR(A(0)); *p; p++) *p = (char)toupper((uint8_t)*p); c->eax = A(0); }
    RET_STD(1);
}
HOSTFN(H_USER32_CharToOemA) { if (A(0) != A(1)) gstrcpy(A(1), S(0), 0x7FFFFFFF); c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_OemToCharA) { if (A(0) != A(1)) gstrcpy(A(1), S(0), 0x7FFFFFFF); c->eax = 1; RET_STD(2); }

/* strings and bitmaps from resources */
HOSTFN(H_USER32_LoadStringA) {
    uint32_t mod = A(0), id = A(1), buf = A(2); int max = (int32_t)A(3);
    uint32_t sz;
    uint32_t blk = res_find(mod, (id >> 4) + 1, 6, &sz);
    if (!blk) { if (max > 0) WR8(buf, 0); c->eax = 0; RET_STD(4); return; }
    uint32_t p = blk;
    for (uint32_t i = 0; i < (id & 15); i++) p += 2 + 2 * RD16(p);
    int len = RD16(p);
    int n = len < max - 1 ? len : max - 1;
    for (int i = 0; i < n; i++) { uint16_t ch = RD16(p + 2 + 2 * i); WR8(buf + i, ch < 256 ? ch : '?'); }
    if (max > 0) WR8(buf + (n > 0 ? n : 0), 0);
    c->eax = (uint32_t)(n > 0 ? n : 0); RET_STD(4);
}
HOSTFN(H_USER32_LoadBitmapA) {
    uint32_t sz; uint32_t p = res_find(A(0), A(1), 2, &sz);
    if (!p) { c->eax = 0; RET_STD(2); return; }
    uint32_t hs = RD32(p); int w = (int32_t)RD32(p + 4), h = (int32_t)RD32(p + 8), bpp = RD16(p + 14);
    int nc = (int)RD32(p + 32); if (!nc && bpp <= 8) nc = 1 << bpp;
    uint32_t bits = p + hs + 4 * (bpp <= 8 ? nc : 0);
    (void)sz;
    /* create via CreateDIBitmap path */
    extern void gdi_bitmap_from_dib(uint32_t *out, uint32_t bmi, uint32_t bits, int w, int h);
    uint32_t hb; gdi_bitmap_from_dib(&hb, p, bits, w, h < 0 ? -h : h);
    c->eax = hb; RET_STD(2);
}

/* ================================================================ modal helper */
int msg_pump_modal(uint32_t until_hwnd, int *flag) {
    uint32_t m = g_calloc(28);
    while (!*flag && (until_hwnd == 0 || wnd_get(until_hwnd))) {
        int r = get_msg(m, 0, 0, 0, 1);
        if (r == 2) { MsgQueue *q = mq_of(cur_thread); q->quit = 1; break; }
        if (!r) { idle_wait(); continue; }
        uint32_t hwnd = RD32(m), msg = RD32(m + 4);
        extern int dlg_is_message(uint32_t dlg, uint32_t msg);
        if (until_hwnd && dlg_is_message(until_hwnd, m)) continue;
        if (msg == 0x113 && RD32(m + 12)) { guest_call(RD32(m + 12), 4, (uint32_t[]){ hwnd, msg, RD32(m + 8), plat_ticks_ms() }); continue; }
        if (wnd_get(hwnd)) wnd_send(hwnd, msg, RD32(m + 8), RD32(m + 12));
        if (msg == 0xF) { Wnd *w = wnd_get(hwnd); if (w) w->has_update = 0; }
    }
    g_free(m);
    return 0;
}

/* ================================================================ init */
extern void gdi_init(void);
void win_init(void) {
    gdi_init();
    extern void layout_init(void); layout_init();
    desktop = surf_new(screen_w, screen_h, 0);
    desk = calloc(1, sizeof *desk);
    desk->hwnd = DESKTOP_HWND; desk->visible = 1; desk->enabled = 1;
    desk->rect = rc_make(0, 0, screen_w, screen_h); desk->client = desk->rect;
    static WndClass dc; strcpy(dc.name, "#32769"); desk->cls = &dc; desk->text = strdup("");
    wnds[1] = desk;
    ctl_register_builtin();
    menus_init();
    extern void dx_init(void); dx_init();
    extern void comctl_init(void); comctl_init();
}
void win_set_gui_thread(void) { if (!gui_thread) gui_thread = cur_thread; }

uint32_t create_window_ex_raw(uint32_t exstyle, uint32_t clsp, uint32_t namep, uint32_t style, int32_t x, int32_t y, int32_t cx, int32_t cy, uint32_t parent, uint32_t menu, uint32_t hinst, uint32_t param) {
    return create_window(exstyle, clsp, namep, NULL, style, x, y, cx, cy, parent, menu, hinst, param);
}
Wnd *wnd_create_dialog_shell(uint32_t cn, uint32_t tn, uint32_t style, uint32_t exstyle, int x, int y, int cx, int cy, uint32_t owner, uint32_t hinst, uint32_t dlgproc) {
    pending_dlgproc = dlgproc; pending_dlgproc_set = 1;
    uint32_t h = create_window(exstyle, cn, tn, NULL, style, x, y, cx, cy, owner, 0, hinst, 0);
    pending_dlgproc_set = 0;
    Wnd *w = wnd_get(h);
    if (w) { w->dialog = 1; Wnd *o = wnd_get(w->owner); if (o) o->last_active_popup = h; }
    return w;
}
void wnd_bring_top(Wnd *w) { unlink_w(w); link_top(parent_of(w), w); desktop_dirty(); }
int key_down(int vk) { return vk >= 0 && vk < 256 && key_state[vk]; }
Surf *desktop_surf(void) { return desktop; }

/* Split a screen-space rectangle over the visible windows (top first) and call fn
 * with each window surface, the screen->surface offset and the clip (surface coords). */
typedef void (*ScreenPartFn)(Surf *s, int dx, int dy, const Rgn *clip, void *ctx);
static void sp_layer(Wnd *w, int ax, int ay, Rc clip, Rgn *rem, ScreenPartFn fn, void *ctx);
static void sp_children(Wnd *p, int ax, int ay, Rc clip, Rgn *rem, ScreenPartFn fn, void *ctx) {
    Rc pc = rc_isect(clip, rc_off(p->client, ax, ay));
    for (Wnd *c = wnd_get(p->first_child); c; c = wnd_get(c->next_sib)) {
        if (!c->visible) continue;
        int cx = ax + p->client.l + c->rect.l, cy = ay + p->client.t + c->rect.t;
        if (wnd_is_layered(c)) sp_layer(c, cx, cy, pc, rem, fn, ctx);
        else sp_children(c, cx, cy, pc, rem, fn, ctx);
        if (!rem->n) return;
    }
}
static void sp_layer(Wnd *w, int ax, int ay, Rc clip, Rgn *rem, ScreenPartFn fn, void *ctx) {
    if (!w->visible || !w->surf) return;
    sp_children(w, ax, ay, clip, rem, fn, ctx);       /* layered descendants lie above */
    Rc wr = rc_isect(clip, rc_make(ax, ay, ax + w->surf->w, ay + w->surf->h));
    if (rc_empty(&wr)) return;
    Rgn part = *rem; rgn_isect_rc(&part, wr);
    if (part.n) { rgn_offset(&part, -ax, -ay); fn(w->surf, -ax, -ay, &part, ctx); desktop_dirty(); }
    rgn_sub_rc(rem, wr);
}
void screen_parts(Rc r, ScreenPartFn fn, void *ctx) {
    Rgn rem; rgn_set(&rem, rc_isect(r, rc_make(0, 0, screen_w, screen_h)));
    for (Wnd *w = wnd_get(desk->first_child); w && rem.n; w = wnd_get(w->next_sib))
        sp_layer(w, w->rect.l, w->rect.t, rc_make(0, 0, screen_w, screen_h), &rem, fn, ctx);
}

void layout_key(int type, int vk) { handle_key(type, vk); }
Wnd *desk_window(void) { return desk; }

/* visible part of a window's client area in screen coordinates (what a real screen would show) */
void screen_visible_client(Wnd *w, Rgn *out) {
    int ax, ay; wnd_abs_origin(w, &ax, &ay);
    rgn_set(out, rc_off(w->client, ax, ay));
    if (!wnd_is_visible_tree(w)) { out->n = 0; return; }
    Wnd *cur = w;
    while (cur && cur != desk) {
        Wnd *p = wnd_get(cur->parent);
        Wnd *list = p ? p : desk;
        if (p) { int px, py; wnd_abs_origin(p, &px, &py); rgn_isect_rc(out, rc_off(p->client, px, py)); }
        for (Wnd *s = wnd_get(list->first_child); s && s != cur; s = wnd_get(s->next_sib)) {
            if (!s->visible) continue;
            int sx, sy; wnd_abs_origin(s, &sx, &sy);
            rgn_sub_rc(out, rc_make(sx, sy, sx + s->rect.r - s->rect.l, sy + s->rect.b - s->rect.t));
        }
        if (wnd_is_layered(cur)) { extern Rc layout_clip(Wnd *, Rc); rgn_isect_rc(out, layout_clip(cur, rc_make(-100000, -100000, 100000, 100000))); }
        cur = p;
    }
    for (Wnd *c = wnd_get(w->first_child); c; c = wnd_get(c->next_sib)) {
        if (!c->visible) continue;
        int cx, cy; wnd_abs_origin(c, &cx, &cy);
        rgn_sub_rc(out, rc_make(cx, cy, cx + c->rect.r - c->rect.l, cy + c->rect.b - c->rect.t));
    }
    rgn_isect_rc(out, rc_make(0, 0, screen_w, screen_h));
}

void wnd_paint_now(uint32_t h) { update_now(wnd_get(h), 1); }
static void dump_tree(Wnd *w, int depth) {
    int ax, ay; wnd_abs_origin(w, &ax, &ay);
    rt_log("%*s%X %s '%.30s' abs %d,%d %dx%d client %d,%d-%d,%d style %08X ex %X %s%s", depth * 2, "", w->hwnd, w->cls ? w->cls->name : "?", w->text ? w->text : "",
           ax, ay, w->rect.r - w->rect.l, w->rect.b - w->rect.t, w->client.l, w->client.t, w->client.r, w->client.b, w->style, w->exstyle, w->visible ? "vis" : "hidden", w->surf ? " [layer]" : "");
    for (Wnd *c = wnd_get(w->first_child); c; c = wnd_get(c->next_sib)) dump_tree(c, depth + 1);
}
void wnd_dump_all(void) { for (Wnd *w = wnd_get(desk->first_child); w; w = wnd_get(w->next_sib)) dump_tree(w, 0); }
