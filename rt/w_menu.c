/* Menus, accelerators and MessageBox for the host USER32. */
#include "w.h"
#include <string.h>

#define A(n) ARG(n)
#define S(n) gstr(ARG(n))

extern int draw_text(DC *d, const char *s, int n, Rc *r, uint32_t fmt, int calc_only);
extern void wnd_show(Wnd *w, int cmd);
extern void wnd_nc_dirty(Wnd *w);
extern void wnd_bring_top(Wnd *w);
extern uint32_t create_window_ex_raw(uint32_t exstyle, uint32_t clsp, uint32_t namep, uint32_t style, int32_t x, int32_t y, int32_t cx, int32_t cy, uint32_t parent, uint32_t menu, uint32_t hinst, uint32_t param);
extern Wnd *wnd_create_dialog_shell(uint32_t cn, uint32_t tn, uint32_t style, uint32_t exstyle, int x, int y, int cx, int cy, uint32_t owner, uint32_t hinst, uint32_t dlgproc);
extern WndClass *class_register(const char *name, uint32_t wndproc, uint32_t style, uint32_t wnd_extra, uint32_t bg, int builtin);

typedef struct { uint32_t flags, id, sub; char *text; uint32_t bmp; } MItem;
typedef struct { int used; MItem *it; int n, cap; int popup; int host; } Menu;   /* host: built by the runtime, not shown to the game */
#define MAXM 512
static Menu menus[MAXM];
#define HM_BASE 0x00060000u
static Menu *menu_get(uint32_t h) { if (h < HM_BASE || h >= HM_BASE + MAXM * 4 || (h & 3)) return NULL; Menu *m = &menus[(h - HM_BASE) / 4]; return m->used ? m : NULL; }
static uint32_t menu_new(int popup) {
    for (int i = 1; i < MAXM; i++) if (!menus[i].used) { memset(&menus[i], 0, sizeof menus[i]); menus[i].used = 1; menus[i].popup = popup; return HM_BASE + i * 4; }
    plat_fatal("too many menus"); return 0;
}
static void menu_free(uint32_t h) {
    Menu *m = menu_get(h); if (!m) return;
    for (int i = 0; i < m->n; i++) { free(m->it[i].text); if (m->it[i].flags & 0x10) menu_free(m->it[i].sub); }
    free(m->it); m->used = 0;
}
static void menu_insert(Menu *m, int pos, uint32_t flags, uint32_t idsub, const char *text) {
    if (m->n == m->cap) { m->cap = m->cap ? m->cap * 2 : 8; m->it = realloc(m->it, m->cap * sizeof(MItem)); }
    if (pos < 0 || pos > m->n) pos = m->n;
    memmove(&m->it[pos + 1], &m->it[pos], (m->n - pos) * sizeof(MItem));
    MItem *it = &m->it[pos]; memset(it, 0, sizeof *it);
    it->flags = flags;
    if (flags & 0x10) it->sub = idsub; else it->id = idsub;
    it->text = strdup(text ? text : "");
    m->n++;
}
/* find by command id (recursive) or position */
static MItem *menu_find(uint32_t h, uint32_t key, uint32_t flags, Menu **owner, int *idx) {
    Menu *m = menu_get(h); if (!m) return NULL;
    if (flags & 0x400) { if (key < (uint32_t)m->n) { if (owner) *owner = m; if (idx) *idx = (int)key; return &m->it[key]; } return NULL; }
    for (int i = 0; i < m->n; i++) {
        if (!(m->it[i].flags & 0x10) && m->it[i].id == key) { if (owner) *owner = m; if (idx) *idx = i; return &m->it[i]; }
        if (m->it[i].flags & 0x10) { if (m->it[i].sub == key) { if (owner) *owner = m; if (idx) *idx = i; return &m->it[i]; } MItem *r = menu_find(m->it[i].sub, key, flags, owner, idx); if (r) return r; }
    }
    return NULL;
}

/* ---- resource menus ---- */
static uint32_t parse_menu(uint32_t *p, int popup) {
    uint32_t h = menu_new(popup);
    for (;;) {
        uint16_t fl = RD16(*p); *p += 2;
        uint16_t id = 0;
        if (!(fl & 0x10)) { id = RD16(*p); *p += 2; }
        char text[256]; int k = 0;
        while (RD16(*p)) { if (k < 255) text[k++] = (char)RD16(*p); *p += 2; }
        text[k] = 0; *p += 2;
        uint32_t flags = fl & ~0x80u;
        if (fl & 0x10) { uint32_t sub = parse_menu(p, 1); menu_insert(menu_get(h), -1, flags, sub, text); }
        else menu_insert(menu_get(h), -1, (!text[0] && !id) ? (flags | 0x800) : flags, id, text);
        if (fl & 0x80) break;
    }
    return h;
}
HOSTFN(H_USER32_LoadMenuA) {
    uint32_t sz; uint32_t r = res_find(A(0), A(1), 4, &sz);
    if (!r) { c->eax = 0; RET_STD(2); return; }
    uint32_t p = r + 4 + RD16(r + 2);
    c->eax = parse_menu(&p, 0); RET_STD(2);
}
HOSTFN(H_USER32_CreateMenu) { c->eax = menu_new(0); RET_STD(0); }
HOSTFN(H_USER32_CreatePopupMenu) { c->eax = menu_new(1); RET_STD(0); }
HOSTFN(H_USER32_DestroyMenu) { menu_free(A(0)); c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_IsMenu) { c->eax = menu_get(A(0)) != NULL; RET_STD(1); }
HOSTFN(H_USER32_AppendMenuA) {
    Menu *m = menu_get(A(0));
    if (m) menu_insert(m, -1, A(1) & ~0x400u, A(2), (A(1) & 0x904) ? "" : S(3));
    c->eax = m != NULL; RET_STD(4);
}
HOSTFN(H_USER32_InsertMenuA) {
    Menu *m = menu_get(A(0)); uint32_t fl = A(2);
    int pos = -1;
    if (m) {
        if (fl & 0x400) pos = A(1) == 0xFFFFFFFFu ? -1 : (int)A(1);
        else { Menu *o; int i; if (menu_find(A(0), A(1), 0, &o, &i) && o == m) pos = i; }
        menu_insert(m, pos, fl & ~0x400u, A(3), (fl & 0x904) ? "" : S(4));
    }
    c->eax = m != NULL; RET_STD(5);
}
HOSTFN(H_USER32_ModifyMenuA) {
    Menu *o; int i; MItem *it = menu_find(A(0), A(1), A(2), &o, &i);
    if (it) { free(it->text); uint32_t fl = A(2) & ~0x400u; it->flags = fl; if (fl & 0x10) it->sub = A(3); else it->id = A(3); it->text = strdup((fl & 0x904) ? "" : S(4)); }
    c->eax = it != NULL; RET_STD(5);
}
static int menu_remove(uint32_t h, uint32_t key, uint32_t fl, int destroy) {
    Menu *o; int i; MItem *it = menu_find(h, key, fl, &o, &i);
    if (!it) return 0;
    if (destroy && (it->flags & 0x10)) menu_free(it->sub);
    free(it->text);
    memmove(&o->it[i], &o->it[i + 1], (o->n - i - 1) * sizeof(MItem)); o->n--;
    return 1;
}
HOSTFN(H_USER32_DeleteMenu) { c->eax = (uint32_t)menu_remove(A(0), A(1), A(2), 1); RET_STD(3); }
HOSTFN(H_USER32_RemoveMenu) { c->eax = (uint32_t)menu_remove(A(0), A(1), A(2), 0); RET_STD(3); }
HOSTFN(H_USER32_GetMenu) { Wnd *w = wnd_get(A(0)); c->eax = (w && !(w->style & 0x40000000u)) ? w->menu : 0; RET_STD(1); }
HOSTFN(H_USER32_SetMenu) {
    Wnd *w = wnd_get(A(0));
    if (w) { w->menu = A(1); extern void wnd_set_pos(Wnd *, int, int, int, int, int); wnd_set_pos(w, 0, 0, 0, 0, 1 | 2 | 4 | 0x20); }
    c->eax = w != NULL; RET_STD(2);
}
HOSTFN(H_USER32_DrawMenuBar) { Wnd *w = wnd_get(A(0)); if (w) { wnd_nc_dirty(w); desktop_dirty(); } c->eax = 1; RET_STD(1); }
HOSTFN(H_USER32_GetSubMenu) { Menu *m = menu_get(A(0)); int i = (int32_t)A(1); c->eax = (m && i >= 0 && i < m->n && (m->it[i].flags & 0x10)) ? m->it[i].sub : 0; RET_STD(2); }
HOSTFN(H_USER32_GetMenuItemCount) { Menu *m = menu_get(A(0)); c->eax = m ? (uint32_t)m->n : (uint32_t)-1; RET_STD(1); }
HOSTFN(H_USER32_GetMenuItemID) { Menu *m = menu_get(A(0)); int i = (int32_t)A(1); c->eax = (m && i >= 0 && i < m->n) ? ((m->it[i].flags & 0x10) ? 0xFFFFFFFFu : m->it[i].id) : 0xFFFFFFFFu; RET_STD(2); }
HOSTFN(H_USER32_GetMenuState) {
    MItem *it = menu_find(A(0), A(1), A(2), NULL, NULL);
    if (!it) { c->eax = 0xFFFFFFFFu; RET_STD(3); return; }
    uint32_t r = it->flags & 0x19CF;
    if (it->flags & 0x10) { Menu *s = menu_get(it->sub); r = (r & 0xFF) | ((s ? (uint32_t)s->n : 0) << 8) | 0x10; }
    c->eax = r; RET_STD(3);
}
HOSTFN(H_USER32_GetMenuStringA) {
    MItem *it = menu_find(A(0), A(1), A(4), NULL, NULL);
    if (!it) { c->eax = 0; RET_STD(5); return; }
    if (A(2) && A(3)) gstrcpy(A(2), it->text, A(3));
    c->eax = (uint32_t)strlen(it->text); RET_STD(5);
}
HOSTFN(H_USER32_CheckMenuItem) {
    MItem *it = menu_find(A(0), A(1), A(2), NULL, NULL);
    if (!it) { c->eax = 0xFFFFFFFFu; RET_STD(3); return; }
    uint32_t prev = it->flags & 8;
    it->flags = (it->flags & ~8u) | (A(2) & 8);
    c->eax = prev; RET_STD(3);
}
HOSTFN(H_USER32_EnableMenuItem) {
    MItem *it = menu_find(A(0), A(1), A(2), NULL, NULL);
    if (!it) { c->eax = 0xFFFFFFFFu; RET_STD(3); return; }
    uint32_t prev = it->flags & 3;
    it->flags = (it->flags & ~3u) | (A(2) & 3);
    c->eax = prev; RET_STD(3);
}
HOSTFN(H_USER32_SetMenuItemBitmaps) { c->eax = 1; RET_STD(5); }
HOSTFN(H_USER32_GetMenuCheckMarkDimensions) { c->eax = 13 | (13 << 16); RET_STD(0); }
HOSTFN(H_USER32_GetSystemMenu) {
    static uint32_t sys;
    if (!sys) { sys = menu_new(1); Menu *m = menu_get(sys); menu_insert(m, -1, 0, 0xF120, "&Restore"); menu_insert(m, -1, 0, 0xF010, "&Move"); menu_insert(m, -1, 0, 0xF000, "&Size"); menu_insert(m, -1, 0, 0xF020, "Mi&nimize"); menu_insert(m, -1, 0, 0xF030, "Ma&ximize"); menu_insert(m, -1, 0x800, 0, ""); menu_insert(m, -1, 0, 0xF060, "&Close"); }
    c->eax = sys; RET_STD(2);
}

/* ---- drawing ---- */
int menu_bar_height(Wnd *w) { return menu_get(w->menu) ? 19 : 0; }
static int item_w(Font *f, const char *t) {
    int n = 0; char vis[256];
    for (const char *p = t; *p && n < 255; p++) { if (*p == '&') { if (p[1] == '&') { vis[n++] = '&'; p++; } continue; } if (*p == '\t') break; vis[n++] = *p; }
    return font_text_width(f, vis, n);
}
static int hot_bar_item = -1;
static uint32_t hot_bar_hwnd;
static void bar_layout(Wnd *w, Rc bar, Rc *rects, int *n) {
    Menu *m = menu_get(w->menu); *n = 0;
    if (!m) return;
    Font *f = font_default();
    int x = bar.l;
    for (int i = 0; i < m->n && i < 32; i++) {
        int iw = item_w(f, m->it[i].text) + 16;
        rects[i] = rc_make(x, bar.t + 1, x + iw, bar.b - 1);
        x += iw; (*n)++;
    }
}
void menu_draw_bar(Wnd *w, DC *d, Rc bar) {
    Menu *m = menu_get(w->menu); if (!m) return;
    dc_fill_rect(d, bar, sys_color_index(4));
    Rc rects[32]; int n; bar_layout(w, bar, rects, &n);
    d->bk_mode = 1;
    for (int i = 0; i < n; i++) {
        int hot = hot_bar_hwnd == w->hwnd && hot_bar_item == i;
        if (hot) dc_edge(d, rects[i], 0, 0);
        d->text_color = (m->it[i].flags & 3) ? sys_color(17) : sys_color(7);
        Rc tr = hot ? rc_off(rects[i], 1, 1) : rects[i];
        draw_text(d, m->it[i].text, -1, &tr, 0x25, 0);
    }
}

/* ---- popup windows ---- */
typedef struct { uint32_t hmenu; int hot; uint32_t owner; } PopState;
static int pop_item_h(MItem *it) { return (it->flags & 0x800) ? 8 : 18; }
static void pop_size(uint32_t hmenu, int *w, int *h) {
    Menu *m = menu_get(hmenu); Font *f = font_default();
    int mw = 60, mh = 4, acc = 0;
    for (int i = 0; m && i < m->n; i++) {
        const char *t = m->it[i].text; const char *tab = strchr(t, '\t');
        int tw = item_w(f, t);
        if (tab) { int aw = font_text_width(f, tab + 1, (int)strlen(tab + 1)); if (aw > acc) acc = aw; }
        if (tw > mw) mw = tw;
        mh += pop_item_h(&m->it[i]);
    }
    *w = mw + 40 + (acc ? acc + 16 : 0); *h = mh;
}
HOSTFN(H_popup_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    PopState *ps = w->ctl;
    if (msg == 0x0F && ps) {
        extern uint32_t begin_paint(uint32_t, uint32_t); extern void end_paint(uint32_t, uint32_t);
        uint32_t pst = g_calloc(64); uint32_t hdc = begin_paint(hwnd, pst); DC *d = dc_get(hdc);
        if (d) {
            Menu *m = menu_get(ps->hmenu);
            Rc cr = rc_make(0, 0, w->client.r - w->client.l, w->client.b - w->client.t);
            dc_fill_rect(d, cr, sys_color_index(4));
            int y = 2; d->bk_mode = 1;
            for (int i = 0; m && i < m->n; i++) {
                MItem *it = &m->it[i]; int ih = pop_item_h(it);
                Rc ir = rc_make(2, y, cr.r - 2, y + ih);
                if (it->flags & 0x800) { dc_fill_rect(d, rc_make(ir.l + 1, y + 3, ir.r - 1, y + 4), sys_color_index(16)); dc_fill_rect(d, rc_make(ir.l + 1, y + 4, ir.r - 1, y + 5), sys_color_index(20)); }
                else {
                    int hot = ps->hot == i;
                    if (hot) dc_fill_rect(d, ir, sys_color_index(13));
                    d->text_color = (it->flags & 3) ? sys_color(17) : sys_color(hot ? 14 : 7);
                    char main[256]; snprintf(main, sizeof main, "%s", it->text);
                    char *tab = strchr(main, '\t'); if (tab) *tab = 0;
                    Rc tr = rc_make(ir.l + 18, ir.t, ir.r - 8, ir.b);
                    draw_text(d, main, -1, &tr, 0x24, 0);
                    if (tab) draw_text(d, tab + 1, -1, &tr, 0x26, 0);
                    if (it->flags & 8) { uint8_t k = rgb_to_index(d->text_color); for (int q = 0; q < 6; q++) { int x = ir.l + 5 + q, yy = ir.t + (q < 2 ? 8 + q : 11 - (q - 1)); dc_fill_rect(d, rc_make(x, yy, x + 1, yy + 3), k); } }
                    if (it->flags & 0x10) { uint8_t k = rgb_to_index(d->text_color); int cx = ir.r - 8, cy = (ir.t + ir.b) / 2; for (int q = 0; q < 4; q++) dc_fill_rect(d, rc_make(cx + q - 3, cy - 3 + q, cx + q - 2, cy + 4 - q), k); }
                }
                y += ih;
            }
        }
        end_paint(hwnd, pst); g_free(pst);
        c->eax = 0; RET_STD(4); return;
    }
    if (msg == 0x14) r = 1;
    else r = def_window_proc(hwnd, msg, wp, lp);
    c->eax = r; RET_STD(4);
}
static Wnd *popup_open(uint32_t hmenu, int x, int y, uint32_t owner) {
    int w, h; pop_size(hmenu, &w, &h);
    w += 6; h += 6;
    if (x + w > screen_w) x = screen_w - w; if (y + h > screen_h) y = screen_h - h; if (x < 0) x = 0; if (y < 0) y = 0;
    { extern void layout_clamp_popup(int *, int *, int, int); layout_clamp_popup(&x, &y, w, h); }
    Wnd *pw = wnd_create_host("#32768", "", 0x80000000u, 0x80 | 0x8 | 0x1, x, y, w, h, 0, 0, 0);
    if (!pw) return NULL;
    PopState *ps = calloc(1, sizeof *ps); ps->hmenu = hmenu; ps->hot = -1; ps->owner = owner;
    pw->ctl = ps;
    wnd_show(pw, 8);
    wnd_bring_top(pw);
    return pw;
}
static int popup_item_at(Wnd *pw, int sx, int sy) {
    PopState *ps = pw->ctl; Menu *m = menu_get(ps->hmenu);
    int ax, ay; wnd_abs_origin(pw, &ax, &ay);
    int x = sx - ax - pw->client.l, y = sy - ay - pw->client.t;
    if (x < 0 || x >= pw->client.r - pw->client.l) return -1;
    int yy = 2;
    for (int i = 0; m && i < m->n; i++) { int ih = pop_item_h(&m->it[i]); if (y >= yy && y < yy + ih) return i; yy += ih; }
    return -1;
}

/* modal menu tracking; returns chosen command id or 0 */
static uint32_t track(Wnd *owner, uint32_t bar_menu, int bar_index, uint32_t popup_menu, int px, int py, Rc bar) {
    Wnd *stack[8]; int depth = 0;
    uint32_t result = 0;
    Rc rects[32]; int nb = 0;
    if (bar_menu) bar_layout(owner, bar, rects, &nb);
    int ox = 0, oy = 0; if (owner && bar_menu) wnd_abs_origin(owner, &ox, &oy);
    int cur_bar = bar_index;
    #define OPEN_BAR(i) do { Menu *bm = menu_get(bar_menu); \
        if (bm && (bm->it[i].flags & 0x10)) { \
            wnd_send(owner->hwnd, 0x117, bm->it[i].sub, (uint32_t)(i)); \
            Rc ir = rc_off(rects[i], ox, oy); stack[depth++] = popup_open(bm->it[i].sub, ir.l, ir.b, owner->hwnd); } \
        hot_bar_hwnd = owner->hwnd; hot_bar_item = i; wnd_nc_dirty(owner); desktop_dirty(); } while (0)
    if (owner && !(menu_get(popup_menu) && menu_get(popup_menu)->host && !bar_menu)) wnd_send(owner->hwnd, 0x116, bar_menu ? bar_menu : popup_menu, 0);   /* WM_INITMENU */
    if (bar_menu) OPEN_BAR(cur_bar);
    else { Menu *pm = menu_get(popup_menu); if (!pm || !pm->host) wnd_send(owner->hwnd, 0x117, popup_menu, 0); stack[depth++] = popup_open(popup_menu, px, py, owner->hwnd); }
    int done = 0, released = !bar_menu ? 0 : 0;
    uint32_t t0 = plat_ticks_ms();
    while (!done) {
        PEvent e;
        int got = 0;
        extern int rt_poll_event(PEvent *e);
        while (rt_poll_event(&e)) {
            got = 1;
            if (e.type == PEV_BUTTON) { if (e.key == 2 || e.key == 128) { done = 1; break; } continue; }   /* B / SELECT close */
            if (e.type == PEV_PAN) continue;
            mouse_x = (uint32_t)e.x; mouse_y = (uint32_t)e.y;
            if (e.type == PEV_KEYDOWN && e.key == 0x1B) { done = 1; break; }
            if (e.type == PEV_QUIT) { done = 1; break; }
            if (e.type != PEV_MOUSEMOVE && e.type != PEV_LDOWN && e.type != PEV_LUP && e.type != PEV_RUP) continue;
            int sx = e.x, sy = e.y;
            /* which popup is under the point (topmost first) */
            int k = -1, item = -1;
            for (int i = depth - 1; i >= 0; i--) { if (!stack[i]) continue; int it = popup_item_at(stack[i], sx, sy); int ax, ay; wnd_abs_origin(stack[i], &ax, &ay); Rc wr = rc_make(ax, ay, ax + stack[i]->rect.r - stack[i]->rect.l, ay + stack[i]->rect.b - stack[i]->rect.t); if (rc_in(&wr, sx, sy)) { k = i; item = it; break; } }
            if (k >= 0) {
                PopState *ps = stack[k]->ctl;
                Menu *m = menu_get(ps->hmenu);
                if (item != ps->hot) {
                    /* close deeper popups */
                    while (depth > k + 1) { depth--; if (stack[depth]) wnd_destroy(stack[depth]->hwnd); }
                    ps->hot = item; wnd_invalidate(stack[k], NULL, 1);
                    if (item >= 0 && m && (m->it[item].flags & 0x10) && !(m->it[item].flags & 3) && depth < 8) {
                        int ax, ay; wnd_abs_origin(stack[k], &ax, &ay);
                        int iy = 2; for (int q = 0; q < item; q++) iy += pop_item_h(&m->it[q]);
                        { Menu *sm = menu_get(m->it[item].sub); if (!sm || !sm->host) wnd_send(owner->hwnd, 0x117, m->it[item].sub, (uint32_t)item); }
                        stack[depth++] = popup_open(m->it[item].sub, ax + stack[k]->rect.r - stack[k]->rect.l - 4, ay + iy, owner->hwnd);
                    }
                    if (item >= 0 && m) wnd_send(owner->hwnd, 0x11F, (m->it[item].flags & 0x10 ? (uint32_t)item : m->it[item].id) | ((m->it[item].flags & 0xFFFF) << 16), ps->hmenu);
                }
                if ((e.type == PEV_LUP || e.type == PEV_LDOWN) && item >= 0 && m) {
                    MItem *it = &m->it[item];
                    if (!(it->flags & (3 | 0x800 | 0x10)) && (e.type == PEV_LUP && (released || plat_ticks_ms() - t0 > 250 || !bar_menu))) { result = it->id; done = 1; break; }
                }
                if (e.type == PEV_LUP) released = 1;
            } else if (bar_menu) {
                /* over the menu bar? */
                int bi = -1;
                for (int i = 0; i < nb; i++) { Rc ir = rc_off(rects[i], ox, oy); if (rc_in(&ir, sx, sy)) bi = i; }
                if (bi >= 0 && bi != cur_bar) {
                    while (depth > 0) { depth--; if (stack[depth]) wnd_destroy(stack[depth]->hwnd); }
                    cur_bar = bi; OPEN_BAR(cur_bar);
                } else if (bi < 0 && e.type == PEV_LDOWN) { done = 1; break; }
                else if (bi >= 0 && e.type == PEV_LDOWN && released) { done = 1; break; }
                if (e.type == PEV_LUP) released = 1;
            } else if (e.type == PEV_LDOWN) { done = 1; break; }
            else if (e.type == PEV_LUP) released = 1;
        }
        { extern void wnd_paint_now(uint32_t); for (int i = 0; i < depth; i++) if (stack[i]) wnd_paint_now(stack[i]->hwnd); }
        { extern volatile uint32_t wnd_gui_pump_ms; wnd_gui_pump_ms = plat_ticks_ms(); }   /* not busy (3DS overlay) */
        compose_screen();
        if (!got) { gil_unlock(); plat_sleep_ms(10); gil_lock(); }
    }
    while (depth > 0) { depth--; if (stack[depth]) wnd_destroy(stack[depth]->hwnd); }
    hot_bar_item = -1; hot_bar_hwnd = 0;
    if (owner) { wnd_nc_dirty(owner); wnd_send(owner->hwnd, 0x11F, 0xFFFF0000u, 0); }   /* WM_MENUSELECT close */
    desktop_dirty();
    return result;
    #undef OPEN_BAR
}
int menu_track_bar(Wnd *w, int sx, int sy) {
    int f = (w->style & 0x40000u) ? 4 : ((w->style & 0x400000u) ? 3 : (w->style & 0x800000u) ? 1 : 0);
    int cap = ((w->style & 0xC00000u) == 0xC00000u) ? 18 : 0;
    Rc bar = rc_make(f, f + cap, w->rect.r - w->rect.l - f, f + cap + 19);
    Rc rects[32]; int nb; bar_layout(w, bar, rects, &nb);
    int ax, ay; wnd_abs_origin(w, &ax, &ay);
    int bi = -1; for (int i = 0; i < nb; i++) { Rc ir = rc_off(rects[i], ax, ay); if (rc_in(&ir, sx, sy)) bi = i; }
    if (bi < 0) return 0;
    Menu *m = menu_get(w->menu);
    if (m && !(m->it[bi].flags & 0x10)) { if (!(m->it[bi].flags & 3)) wnd_post(w->hwnd, 0x111, m->it[bi].id, 0); return 1; }
    uint32_t id = track(w, w->menu, bi, 0, 0, 0, bar);
    if (id) wnd_post(w->hwnd, id >= 0xF000 ? 0x112 : 0x111, id, 0);
    return 1;
}
uint32_t menu_track_popup(uint32_t hmenu, int x, int y, uint32_t owner, int flags) {
    Wnd *o = wnd_get(owner);
    if (!o) return 0;
    uint32_t id = track(o, 0, 0, hmenu, x, y, rc_make(0, 0, 0, 0));
    if (id && !(flags & 0x100)) wnd_post(owner, 0x111, id, 0);
    return id;
}
HOSTFN(H_USER32_TrackPopupMenu) {
    uint32_t r = menu_track_popup(A(0), (int32_t)A(2), (int32_t)A(3), A(5), (int)A(1));
    c->eax = (A(1) & 0x100) ? r : 1; RET_STD(7);
}

/* ---- accelerators ---- */
HOSTFN(H_USER32_LoadAcceleratorsA) { uint32_t sz; c->eax = res_find(A(0), A(1), 9, &sz); RET_STD(2); }
HOSTFN(H_USER32_CopyAcceleratorTableA) {
    uint32_t t = A(0), out = A(1); int max = (int32_t)A(2), n = 0;
    for (uint32_t p = t; ; p += 8) {
        if (out && n < max) { WR8(out + 6 * n, RD16(p) & 0x7F); WR16(out + 6 * n + 2, RD16(p + 2)); WR16(out + 6 * n + 4, RD16(p + 4)); }
        n++;
        if (RD16(p) & 0x80) break;
        if (n > 512) break;
    }
    c->eax = (uint32_t)(out ? (n < max ? n : max) : n); RET_STD(3);
}
extern int key_down(int vk);
HOSTFN(H_USER32_TranslateAcceleratorA) {
    uint32_t t = A(1), m = A(2);
    uint32_t msg = RD32(m + 4), wp = RD32(m + 8);
    if (!t || (msg != 0x100 && msg != 0x104 && msg != 0x102)) { c->eax = 0; RET_STD(3); return; }
    if (rt_verbose) rt_log("TranslateAccelerator hwnd %X table %08X msg %X vk %X", A(0), t, msg, wp);
    int shift = key_down(0x10), ctrl = key_down(0x11), alt = key_down(0x12);
    for (uint32_t p = t; ; p += 8) {
        uint16_t fl = RD16(p), key = RD16(p + 2), id = RD16(p + 4);
        int virt = fl & 1;
        int match = 0;
        if (virt && (msg == 0x100 || msg == 0x104) && key == wp && !!(fl & 4) == shift && !!(fl & 8) == ctrl && !!(fl & 0x10) == alt) match = 1;
        if (!virt && msg == 0x102 && key == wp) match = 1;
        if (match) { wnd_send(A(0), 0x111, 0x10000u | id, 0); c->eax = 1; RET_STD(3); return; }
        if (fl & 0x80) break;
    }
    c->eax = 0; RET_STD(3);
}

/* ---- MessageBox ---- */
static uint32_t mb_result; static int mb_done;
HOSTFN(H_msgbox_dlgproc) {
    uint32_t msg = A(1), wp = A(2);
    if (msg == 0x111) { mb_result = wp & 0xFFFF; mb_done = 1; c->eax = 1; RET_STD(4); return; }
    c->eax = msg == 0x110; RET_STD(4);
}
HOSTFN(H_USER32_MessageBoxA) {
    const char *text = A(1) ? S(1) : "", *cap = A(2) ? S(2) : "Error";
    uint32_t type = A(3);
    rt_log("MessageBox [%s]: %s", cap, text);
    extern int rt_headless_dialogs(void);
    Font *f = font_default();
    int lines = 1, maxw = 0, cur = 0;
    for (const char *p = text; ; p++) { if (!*p || *p == '\n') { int w = font_text_width(f, p - cur, cur); if (w > maxw) maxw = w; if (!*p) break; lines++; cur = 0; } else cur++; }
    if (maxw > 400) { lines += maxw / 400 + 1; maxw = 400; }
    int bt = type & 0xF;
    static const char *names[][3] = { {"OK"}, {"OK", "Cancel"}, {"&Abort", "&Retry", "&Ignore"}, {"&Yes", "&No", "Cancel"}, {"&Yes", "&No"}, {"&Retry", "Cancel"} };
    static const uint32_t ids[][3] = { {1}, {1, 2}, {3, 4, 5}, {6, 7, 2}, {6, 7}, {4, 2} };
    int nb = bt == 0 ? 1 : (bt == 1 || bt == 4 || bt == 5) ? 2 : 3;
    if (bt > 5) bt = 0, nb = 1;
    int W = maxw + 40; if (W < nb * 84 + 20) W = nb * 84 + 20;
    int H = lines * f->height + 70;
    int x = (screen_w - W) / 2, y = (screen_h - H) / 2;
    uint32_t cn = g_strdup("#32770"), tn = g_strdup(cap);
    Wnd *dlg = wnd_create_dialog_shell(cn, tn, 0x80C80000u, 1, x, y, W, H, A(0), 0x400000, host_fn_addr(H_msgbox_dlgproc));
    g_free(cn); g_free(tn);
    if (!dlg) { c->eax = 1; RET_STD(4); return; }
    uint32_t sc = g_strdup("Static"), st = g_strdup(text);
    create_window_ex_raw(0, sc, st, 0x50000000u, 16, 12, W - 32, lines * f->height + 4, dlg->hwnd, 0xFFFF, 0, 0);
    g_free(sc); g_free(st);
    int bx = (W - 6 - nb * 84 + 8) / 2;
    for (int i = 0; i < nb; i++) {
        uint32_t bc = g_strdup("Button"), bn = g_strdup(names[bt][i]);
        create_window_ex_raw(0, bc, bn, 0x50010000u | (i == 0 ? 1 : 0), bx + i * 84, lines * f->height + 22, 75, 23, dlg->hwnd, ids[bt][i], 0, 0);
        g_free(bc); g_free(bn);
    }
    Wnd *owner = wnd_get(A(0));
    Wnd *otop = owner ? wnd_layer(owner) : NULL;
    int was_en = otop ? otop->enabled : 0;
    if (otop) otop->enabled = 0;
    wnd_show(dlg, 5);
    mb_done = 0; mb_result = ids[bt][0];
    uint32_t h = dlg->hwnd;
    msg_pump_modal(h, &mb_done);
    if (otop && wnd_get(otop->hwnd)) otop->enabled = was_en;
    if (wnd_get(h)) wnd_destroy(h);
    c->eax = mb_result; RET_STD(4);
}

void menus_init(void) {
    class_register("#32768", host_fn_addr(H_popup_proc), 0, 0, 0, 1);
}

/* SELECT menu: the frame's menu bar as one popup, plus a "Screens" list of open windows (ids 0xEF00+i) */
uint32_t menu_select_popup(uint32_t bar, uint32_t owner, int x, int y, const char **names, int nnames) {
    Menu *b = menu_get(bar);
    if (!b) return 0;
    uint32_t pop = menu_new(1), scr = menu_new(1);
    Menu *p = menu_get(pop), *sc = menu_get(scr);
    p->host = sc->host = 1;
    for (int i = 0; i < b->n; i++) if (b->it[i].flags & 0x10) menu_insert(p, -1, 0x10 | (b->it[i].flags & 3), b->it[i].sub, b->it[i].text);   /* keep greyed popups greyed (View etc. outside a game crashed) */
    for (int i = 0; i < nnames; i++) menu_insert(sc, -1, 0, 0xEF00 + (uint32_t)i, names[i]);
    menu_insert(p, -1, 0x800, 0, "");
    menu_insert(p, -1, 0x10, scr, "Screens (bottom)");
    { extern int layout_cheats_unlocked; if (layout_cheats_unlocked) menu_insert(p, -1, 0, 0xEE00, "Cheats..."); }
    uint32_t id = menu_track_popup(pop, x, y, owner, 0x100);
    /* free our wrappers only (the submenus belong to the frame menu) */
    p->n = 0; menu_free(pop); menu_free(scr);
    return id;
}

/* Is command id enabled in menu bar `bar`? Lets the game update the popup that holds it first
 * (WM_INITMENUPOPUP -> MFC UPDATE_COMMAND_UI), like opening the menu would. For on-screen
 * command buttons (w_layout.c). Unknown commands count as enabled. */
static uint32_t popup_with(uint32_t h, uint32_t id, int *pos) {
    Menu *m = menu_get(h); if (!m) return 0;
    for (int i = 0; i < m->n; i++) {
        if (!(m->it[i].flags & 0x10) && m->it[i].id == id) { *pos = i; return h; }
        if (m->it[i].flags & 0x10) { uint32_t r = popup_with(m->it[i].sub, id, pos); if (r) return r; }
    }
    return 0;
}
int menu_cmd_enabled(uint32_t bar, uint32_t owner, uint32_t id) {
    int pos = 0; uint32_t p = popup_with(bar, id, &pos);
    if (!p) return 1;
    int idx = 0; Menu *b = menu_get(bar);
    if (b) for (int i = 0; i < b->n; i++) if ((b->it[i].flags & 0x10) && b->it[i].sub == p) idx = i;
    wnd_send(owner, 0x117, p, (uint32_t)idx);
    Menu *m = menu_get(p);
    return m && pos < m->n ? !(m->it[pos].flags & 3) : 1;
}
