/* Built-in controls, dialog manager and MDI for the host USER32. */
#include "w.h"
#include <string.h>
#include <strings.h>
#include <ctype.h>

#define A(n) ARG(n)
#define TOP_H_ 240
#define S(n) gstr(ARG(n))

extern int draw_text(DC *d, const char *s, int n, Rc *r, uint32_t fmt, int calc_only);
extern void wnd_show(Wnd *w, int cmd);
extern void wnd_activate(Wnd *w);
extern void wnd_nc_dirty(Wnd *w);
extern WndClass *class_register(const char *name, uint32_t wndproc, uint32_t style, uint32_t wnd_extra, uint32_t bg, int builtin);
extern WndClass *class_find(const char *name);
extern uint32_t dc_new_mem(void);

static void notify(Wnd *w, int code) {
    Wnd *p = wnd_get(w->parent);
    if (rt_verbose) rt_log("notify %s id %u code %d -> parent %X", w->cls->name, w->id, code, p ? p->hwnd : 0);
    if (p) wnd_send(p->hwnd, 0x111, (w->id & 0xFFFF) | ((uint32_t)code << 16), w->hwnd);
}
static uint32_t ctlcolor(Wnd *w, uint32_t hdc, uint32_t msg) {
    Wnd *p = wnd_get(w->parent);
    uint32_t br = p ? wnd_send(p->hwnd, msg, hdc, w->hwnd) : 0;
    if (!br) br = def_window_proc(w->hwnd, msg, hdc, w->hwnd);
    return br;
}
static Rc client_rc(Wnd *w) { return rc_make(0, 0, w->client.r - w->client.l, w->client.b - w->client.t); }
static void sel_font(Wnd *w, DC *d) { if (w->font) d->font = w->font; else { Wnd *p = wnd_get(w->parent); d->font = p && p->font ? p->font : gdi_stock(17); } }

/* ================================================================ Button */
typedef struct { int checked, pushed, focus, tracking; uint32_t image; } BtnState;
static BtnState *btn(Wnd *w) { if (!w->ctl) w->ctl = calloc(1, sizeof(BtnState)); return w->ctl; }
static void button_paint(Wnd *w, DC *d) {
    BtnState *b = btn(w);
    int type = w->style & 0xF;
    Rc r = client_rc(w);
    sel_font(w, d);
    if (type == 0xB) {   /* owner draw */
        uint32_t dis = g_calloc(48);
        WR32(dis, 4); WR32(dis + 4, w->id); WR32(dis + 8, 0); WR32(dis + 12, 1);   /* ODT_BUTTON, ODA_DRAWENTIRE */
        WR32(dis + 16, (b->pushed ? 1 : 0) | (b->focus ? 0x10 : 0) | (w->enabled ? 0 : 4));
        WR32(dis + 20, w->hwnd); WR32(dis + 24, d->handle); prect(dis + 28, r); WR32(dis + 44, 0);
        Wnd *p = wnd_get(w->parent); if (p) wnd_send(p->hwnd, 0x2B, w->id, dis);
        g_free(dis);
        return;
    }
    uint32_t br = ctlcolor(w, d->handle, 0x135);   /* WM_CTLCOLORBTN */
    (void)br;
    if (type == 0 || type == 1) {
        dc_fill_rect(d, r, sys_color_index(15));
        if (type == 1 || b->focus) { dc_frame_rect(d, r, sys_color_index(21)); r = rc_make(r.l + 1, r.t + 1, r.r - 1, r.b - 1); }
        if (b->pushed) { dc_frame_rect(d, r, sys_color_index(16)); }
        else dc_edge(d, r, 1, 1);
        d->bk_mode = 1; d->text_color = w->enabled ? sys_color(18) : sys_color(17);
        Rc tr = r; if (b->pushed) tr = rc_off(tr, 1, 1);
        if ((w->style & 0x80) && b->image) {
            GObj *bm = gdi_get_type(b->image, GO_BITMAP);
            if (bm) { int bx = (tr.l + tr.r - bm->surf->w) / 2, by = (tr.t + tr.b - bm->surf->h) / 2; blit(d->surf, bx + d->ox, by + d->oy, bm->surf->w, bm->surf->h, bm->surf, 0, 0, 0xCC0020, &d->vis, 0, 0, NULL); }
        } else draw_text(d, w->text, -1, &tr, 0x25, 0);
        if (b->focus) { Rc f = rc_make(r.l + 3, r.t + 3, r.r - 3, r.b - 3); (void)f; }
        return;
    }
    Rc bg = r;
    if (type != 7) {
        GObj *bb = gdi_get_type(br, GO_BRUSH);
        if (bb) dc_fill_brush(d, bg, bb); else dc_fill_rect(d, bg, sys_color_index(15));
    }
    d->bk_mode = 1; d->text_color = w->enabled ? (d->text_color ? d->text_color : sys_color(18)) : sys_color(17);
    if (type == 7) {   /* group box */
        Font *f = font_default(); GObj *fo = gdi_get_type(d->font, GO_FONT); if (fo && fo->font) f = fo->font;
        int ty = f->height / 2;
        Rc fr = rc_make(r.l, r.t + ty, r.r, r.b);
        dc_fill_rect(d, rc_make(fr.l, fr.t, fr.r - 1, fr.t + 1), sys_color_index(16));
        dc_fill_rect(d, rc_make(fr.l, fr.t, fr.l + 1, fr.b - 1), sys_color_index(16));
        dc_fill_rect(d, rc_make(fr.l + 1, fr.t + 1, fr.r - 1, fr.t + 2), sys_color_index(20));
        dc_fill_rect(d, rc_make(fr.l + 1, fr.t + 1, fr.l + 2, fr.b - 1), sys_color_index(20));
        dc_fill_rect(d, rc_make(fr.l, fr.b - 2, fr.r, fr.b - 1), sys_color_index(16));
        dc_fill_rect(d, rc_make(fr.r - 2, fr.t, fr.r - 1, fr.b), sys_color_index(16));
        dc_fill_rect(d, rc_make(fr.l, fr.b - 1, fr.r, fr.b), sys_color_index(20));
        dc_fill_rect(d, rc_make(fr.r - 1, fr.t, fr.r, fr.b), sys_color_index(20));
        if (w->text[0]) {
            Rc tr = rc_make(r.l + 8, r.t, r.r, r.t + f->height);
            Rc calc = tr; draw_text(d, w->text, -1, &calc, 0x20, 1);
            dc_fill_rect(d, rc_make(tr.l - 2, tr.t, calc.r + 2, tr.b), sys_color_index(15));
            draw_text(d, w->text, -1, &tr, 0x20, 0);
        }
        return;
    }
    int box = 13, by = (r.b - r.t - box) / 2;
    Rc bx = rc_make(r.l, by, r.l + box, by + box);
    int left_text = (w->style & 0x20) != 0;   /* BS_LEFTTEXT */
    if (left_text) bx = rc_make(r.r - box, by, r.r, by + box);
    if (type == 4 || type == 9) {
        /* radio: circle */
        static const char *circ[12] = { "....XXXX....", "..XX....XX..", ".X........X.", ".X........X.", "X..........X", "X..........X",
                                        "X..........X", "X..........X", ".X........X.", ".X........X.", "..XX....XX..", "....XXXX...." };
        for (int y = 0; y < 12; y++) for (int x = 0; x < 12; x++) {
            int inside = x > 0 && x < 11 && y > 0 && y < 11 && circ[y][x] == '.' && !(x < 4 && (y < 4 - x || y > 7 + x)) ;
            if (circ[y][x] == 'X') dc_fill_rect(d, rc_make(bx.l + x, bx.t + y, bx.l + x + 1, bx.t + y + 1), y < 6 ? sys_color_index(16) : sys_color_index(20));
            else if (inside && y > 1 && y < 10 && x > 1 && x < 10) dc_fill_rect(d, rc_make(bx.l + x, bx.t + y, bx.l + x + 1, bx.t + y + 1), sys_color_index(5));
        }
        if (b->checked) dc_fill_rect(d, rc_make(bx.l + 4, bx.t + 4, bx.l + 8, bx.t + 8), sys_color_index(8));
    } else {
        dc_fill_rect(d, bx, sys_color_index(5));
        dc_edge(d, bx, 0, 1);
        if (b->checked) {
            for (int i = 0; i < 7; i++) { int x = bx.l + 3 + i, y = bx.t + (i < 3 ? 5 + i : 9 - (i - 2)); dc_fill_rect(d, rc_make(x, y, x + 1, y + 3), sys_color_index(8)); }
        }
    }
    Rc tr = left_text ? rc_make(r.l, r.t, r.r - box - 4, r.b) : rc_make(r.l + box + 4, r.t, r.r, r.b);
    draw_text(d, w->text, -1, &tr, (w->style & 0x2000) ? 0x10 : 0x24, 0);
}
static void radio_group_uncheck(Wnd *w) {
    /* uncheck other auto radios in the same group */
    Wnd *p = wnd_get(w->parent); if (!p) return;
    /* walk siblings in creation order (z-order list is reversed: bottom = first created) */
    Wnd *list[256]; int n = 0;
    for (Wnd *x = wnd_get(p->first_child); x && n < 256; x = wnd_get(x->next_sib)) list[n++] = x;
    int idx = -1; for (int i = 0; i < n; i++) if (list[i] == w) idx = i;
    if (idx < 0) return;
    /* creation order index k = n-1-i; group starts at the nearest WS_GROUP at or before w */
    int start = idx; while (start < n - 1 && !(list[start]->style & 0x20000)) start++;
    int end = idx; while (end > 0 && !(list[end - 1]->style & 0x20000)) end--;
    for (int i = end; i <= start; i++) {
        Wnd *x = list[i];
        if (x != w && x->cls && x->cls->builtin && !strcmp(x->cls->name, "Button") && ((x->style & 0xF) == 9 || (x->style & 0xF) == 4)) {
            BtnState *bs = btn(x); if (bs->checked) { bs->checked = 0; wnd_invalidate(x, NULL, 1); }
        }
    }
}
HOSTFN(H_button_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    if (rt_verbose && (msg == 0x201 || msg == 0x202)) rt_log("button proc %X msg %X", hwnd, msg);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    BtnState *b = btn(w);
    int type = w->style & 0xF;
    switch (msg) {
    case 0x0F: { uint32_t ps = g_calloc(64); extern uint32_t begin_paint(uint32_t, uint32_t); extern void end_paint(uint32_t, uint32_t);
        uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc); if (d) button_paint(w, d); end_paint(hwnd, ps); g_free(ps); break; }
    case 0x14: r = 1; break;
    case 0x201: case 0x203:
        if (type == 7) break;
        b->pushed = 1; b->tracking = 1; capture_hwnd = hwnd;
        if (type != 0xB || 1) wnd_invalidate(w, NULL, 0);
        if (w->style & 0x10000) wnd_set_focus(hwnd);
        break;
    case 0x200:
        if (b->tracking) { Rc cr = client_rc(w); int in = rc_in(&cr, (int16_t)(lp & 0xFFFF), (int16_t)(lp >> 16)); if (in != b->pushed) { b->pushed = in; wnd_invalidate(w, NULL, 0); } }
        break;
    case 0x202:
        if (b->tracking) {
            int click = b->pushed;
            b->tracking = 0; b->pushed = 0; if (capture_hwnd == hwnd) capture_hwnd = 0;
            wnd_invalidate(w, NULL, 0);
            if (click) {
                if (type == 3) b->checked = !b->checked;
                else if (type == 6) b->checked = (b->checked + 1) % 3;
                else if (type == 9) { radio_group_uncheck(w); b->checked = 1; }
                notify(w, 0);
            }
        }
        break;
    case 0xF0: r = (uint32_t)b->checked; break;
    case 0xF1: if (b->checked != (int)wp) { b->checked = (int)wp; wnd_invalidate(w, NULL, 1); } break;
    case 0xF2: r = (uint32_t)(b->checked | (b->pushed ? 4 : 0) | (b->focus ? 8 : 0)); break;
    case 0xF3: if (b->pushed != (wp != 0)) { b->pushed = wp != 0; wnd_invalidate(w, NULL, 0); } break;
    case 0xF4: w->style = (w->style & 0xFFFF0000u) | (wp & 0xFFFF); if (lp) wnd_invalidate(w, NULL, 1); break;
    case 0xF5: notify(w, 0); break;
    case 0xF7: r = b->image; b->image = lp; wnd_invalidate(w, NULL, 1); break;
    case 0xF6: r = b->image; break;
    case 0x07: b->focus = 1; wnd_invalidate(w, NULL, 0); break;
    case 0x08: b->focus = 0; wnd_invalidate(w, NULL, 0); break;
    case 0x87: r = (type == 0 ? 0x10 : type == 1 ? 0x20 : (type == 4 || type == 9) ? 0x40 : type == 7 ? 0x100 : 0x2000) | 0x0; break;  /* WM_GETDLGCODE */
    case 0x0C: r = def_window_proc(hwnd, msg, wp, lp); wnd_invalidate(w, NULL, 1); break;
    case 0x30: w->font = wp; if (lp) wnd_invalidate(w, NULL, 1); break;
    case 0x31: r = w->font; break;
    case 0x84: r = type == 7 ? (uint32_t)-1 : 1; break;
    case 0x100: if (wp == ' ') { b->pushed = 1; wnd_invalidate(w, NULL, 0); } break;
    case 0x101: if (wp == ' ' && b->pushed) { b->pushed = 0; wnd_invalidate(w, NULL, 0); if (type == 3) b->checked = !b->checked; else if (type == 9) { radio_group_uncheck(w); b->checked = 1; } notify(w, 0); } break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ Static */
typedef struct { uint32_t image; } StState;
HOSTFN(H_static_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    if (!w->ctl) w->ctl = calloc(1, sizeof(StState));
    StState *st = w->ctl;
    int type = w->style & 0x1F;
    if (rt_verbose && type == 0xE && msg != 0x84 && msg != 0x20 && msg != 0x200) rt_log("static(bitmap) %X msg %X wp %X lp %X", hwnd, msg, wp, lp);
    switch (msg) {
    case 0x0F: {
        uint32_t ps = g_calloc(64); extern uint32_t begin_paint(uint32_t, uint32_t); extern void end_paint(uint32_t, uint32_t);
        uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc);
        if (d) {
            Rc rc = client_rc(w);
            sel_font(w, d);
            if (type == 0xD) {
                uint32_t dis = g_calloc(48);
                WR32(dis, 5); WR32(dis + 4, w->id); WR32(dis + 12, 1); WR32(dis + 20, hwnd); WR32(dis + 24, hdc); prect(dis + 28, rc);
                Wnd *p = wnd_get(w->parent); if (p) wnd_send(p->hwnd, 0x2B, w->id, dis);
                g_free(dis);
            } else if (type >= 4 && type <= 9) {
                int col = (type == 4 || type == 7) ? 21 : (type == 5 || type == 8) ? 16 : 20;
                if (type <= 6) dc_fill_rect(d, rc, sys_color_index(col)); else dc_frame_rect(d, rc, sys_color_index(col));
            } else if (type == 0x10 || type == 0x11 || type == 0x12) {
                dc_edge(d, rc, 0, 0);
            } else if (type == 0xE || type == 3) {
                uint32_t br = (w->exstyle & 0x20) ? 0 : ctlcolor(w, hdc, 0x138);
                GObj *bb = gdi_get_type(br, GO_BRUSH); if (bb) dc_fill_brush(d, rc, bb);
                GObj *bm = gdi_get_type(st->image, GO_BITMAP);
                if (bm) blit(d->surf, d->ox, d->oy, bm->surf->w, bm->surf->h, bm->surf, 0, 0, 0xCC0020, &d->vis, 0, 0, NULL);
            } else {
                uint32_t br = ctlcolor(w, hdc, 0x138);   /* WM_CTLCOLORSTATIC */
                GObj *bb = gdi_get_type(br, GO_BRUSH);
                if (bb) dc_fill_brush(d, rc, bb);
                d->bk_mode = 1;
                if (!w->enabled) d->text_color = sys_color(17);
                uint32_t fmt = (type == 1 ? 1 : type == 2 ? 2 : 0) | ((type == 0xB || type == 0xC) ? 0x20 : 0x10) | ((w->style & 0x80) ? 0x800 : 0);
                if (w->style & 0x200) fmt |= 0x24;
                draw_text(d, w->text, -1, &rc, fmt, 0);
            }
            if (w->style & 0x1000) dc_edge(d, rc, 0, 0);
        }
        end_paint(hwnd, ps); g_free(ps);
        break;
    }
    case 0x14: r = 1; break;
    case 0x84: r = (w->style & 0x100) ? 1 : (uint32_t)-1; break;    /* HTTRANSPARENT unless SS_NOTIFY */
    case 0x0C: r = def_window_proc(hwnd, msg, wp, lp); wnd_invalidate(w, NULL, 1); break;
    case 0x30: w->font = wp; if (lp) wnd_invalidate(w, NULL, 1); break;
    case 0x31: r = w->font; break;
    case 0x172: r = st->image; st->image = lp; wnd_invalidate(w, NULL, 1); break;   /* STM_SETIMAGE */
    case 0x173: r = st->image; break;
    case 0x170: r = st->image; st->image = wp; wnd_invalidate(w, NULL, 1); break;   /* STM_SETICON */
    case 0x201: case 0x203: if (w->style & 0x100) notify(w, msg == 0x203 ? 1 : 0); break;
    case 0x87: r = 0x100; break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ ListBox (also used inside combo boxes) */
typedef struct { char *text; uint32_t data; int sel; int h; } LbItem;
typedef struct { LbItem *items; int n, cap; int cur, top, anchor; int item_h; int tracking; uint32_t combo; } LbState;
static LbState *lbs(Wnd *w) {
    if (!w->ctl) { LbState *s = calloc(1, sizeof *s); s->cur = -1; s->item_h = 13; w->ctl = s; }
    return w->ctl;
}
static int lb_owner(Wnd *w) { return (w->style & 0x30) != 0; }
static int lb_has_strings(Wnd *w) { return !lb_owner(w) || (w->style & 0x40); }
static int lb_visible_rows(Wnd *w) { LbState *s = lbs(w); int h = w->client.b - w->client.t; return s->item_h ? (h / s->item_h > 0 ? h / s->item_h : 1) : 1; }
static uint32_t lb_owner_hwnd(Wnd *w) { LbState *s = lbs(w); if (s->combo) { Wnd *cb = wnd_get(s->combo); return cb ? cb->parent : 0; } return w->parent; }
static uint32_t lb_ctl_id(Wnd *w) { LbState *s = lbs(w); if (s->combo) { Wnd *cb = wnd_get(s->combo); return cb ? cb->id : 0; } return w->id; }
static void lb_update_scroll(Wnd *w) {
    LbState *s = lbs(w);
    int rows = lb_visible_rows(w);
    if (!(w->style & 0x200000u) && !(w->style & 0x1000)) return;
    w->scroll[1].min = 0; w->scroll[1].max = s->n > 0 ? s->n - 1 : 0; w->scroll[1].page = rows; w->scroll[1].pos = s->top;
    int need = s->n > rows;
    if (need) w->scroll[1].visible = 0; else w->scroll[1].visible = (w->style & 0x1000) ? 0 : -1;
    uint32_t old = w->client.r;
    wnd_calc_client(w);
    if (old != (uint32_t)w->client.r) wnd_nc_dirty(w);
    wnd_nc_dirty(w);
}
static int lb_insert(Wnd *w, int at, uint32_t lp) {
    LbState *s = lbs(w);
    if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 16; s->items = realloc(s->items, s->cap * sizeof(LbItem)); }
    if (at < 0 || at > s->n) {
        at = s->n;
        if ((w->style & 2) && lb_has_strings(w)) {   /* LBS_SORT */
            const char *t = gstr(lp);
            for (int i = 0; i < s->n; i++) if (strcasecmp(t, s->items[i].text ? s->items[i].text : "") < 0) { at = i; break; }
        } else if (w->style & 2) {
            /* owner-draw sorted without strings: WM_COMPAREITEM */
            for (int i = 0; i < s->n; i++) {
                uint32_t cis = g_calloc(32);
                WR32(cis, 3); WR32(cis + 4, lb_ctl_id(w)); WR32(cis + 8, w->hwnd); WR32(cis + 12, i); WR32(cis + 16, s->items[i].data);
                WR32(cis + 20, (uint32_t)-1); WR32(cis + 24, lp);
                int32_t cr = (int32_t)wnd_send(lb_owner_hwnd(w), 0x39, lb_ctl_id(w), cis);
                g_free(cis);
                if (cr > 0) { at = i; break; }
            }
        }
    }
    memmove(&s->items[at + 1], &s->items[at], (s->n - at) * sizeof(LbItem));
    LbItem *it = &s->items[at]; memset(it, 0, sizeof *it);
    if (lb_has_strings(w)) it->text = strdup(gstr(lp)); else it->data = lp;
    it->h = s->item_h;
    s->n++;
    if (s->cur >= at) s->cur++;
    if ((w->style & 0x20)) {   /* variable height: WM_MEASUREITEM */
        uint32_t mis = g_calloc(24);
        WR32(mis, 2); WR32(mis + 4, lb_ctl_id(w)); WR32(mis + 8, at); WR32(mis + 16, s->item_h); WR32(mis + 20, it->data);
        wnd_send(lb_owner_hwnd(w), 0x2C, lb_ctl_id(w), mis);
        it->h = (int)RD32(mis + 16); g_free(mis);
    }
    lb_update_scroll(w);
    wnd_invalidate(w, NULL, 1);
    return at;
}
static void lb_draw_item(Wnd *w, DC *d, int i, Rc r) {
    LbState *s = lbs(w);
    LbItem *it = &s->items[i];
    int selected = (w->style & 0x808) ? it->sel : (i == s->cur);
    if (lb_owner(w)) {
        uint32_t dis = g_calloc(48);
        WR32(dis, s->combo ? 3 : 2); WR32(dis + 4, lb_ctl_id(w)); WR32(dis + 8, (uint32_t)i); WR32(dis + 12, 1);
        WR32(dis + 16, (selected ? 1 : 0) | (s->combo ? 0 : 0)); WR32(dis + 20, w->hwnd); WR32(dis + 24, d->handle);
        prect(dis + 28, r); WR32(dis + 44, it->data);
        wnd_send(lb_owner_hwnd(w), 0x2B, lb_ctl_id(w), dis);
        g_free(dis);
        return;
    }
    dc_fill_rect(d, r, sys_color_index(selected ? 13 : 5));
    d->bk_mode = 1; d->text_color = sys_color(selected ? 14 : 8);
    Rc tr = rc_make(r.l + 2, r.t, r.r, r.b);
    draw_text(d, it->text ? it->text : "", -1, &tr, 0x20 | 0x800 | 4, 0);
}
static void lb_paint(Wnd *w, DC *d) {
    LbState *s = lbs(w);
    Rc cr = client_rc(w);
    sel_font(w, d);
    uint32_t br = ctlcolor(w, d->handle, 0x134);
    GObj *bb = gdi_get_type(br, GO_BRUSH);
    if (bb) dc_fill_brush(d, cr, bb); else dc_fill_rect(d, cr, sys_color_index(5));
    int y = 0;
    for (int i = s->top; i < s->n && y < cr.b; i++) {
        int h = (w->style & 0x20) ? s->items[i].h : s->item_h;
        lb_draw_item(w, d, i, rc_make(0, y, cr.r, y + h));
        y += h;
    }
}
static int lb_item_at(Wnd *w, int y) {
    LbState *s = lbs(w);
    int yy = 0;
    for (int i = s->top; i < s->n; i++) { int h = (w->style & 0x20) ? s->items[i].h : s->item_h; if (y >= yy && y < yy + h) return i; yy += h; }
    return -1;
}
static void lb_set_top(Wnd *w, int t) {
    LbState *s = lbs(w);
    int rows = lb_visible_rows(w);
    if (t > s->n - rows) t = s->n - rows; if (t < 0) t = 0;
    if (t != s->top) { s->top = t; w->scroll[1].pos = t; wnd_nc_dirty(w); wnd_invalidate(w, NULL, 1); }
}
static void lb_ensure_visible(Wnd *w, int i) {
    LbState *s = lbs(w); int rows = lb_visible_rows(w);
    if (i < 0) return;
    if (i < s->top) lb_set_top(w, i); else if (i >= s->top + rows) lb_set_top(w, i - rows + 1);
}
static uint32_t lb_message(Wnd *w, uint32_t msg, uint32_t wp, uint32_t lp, int *handled) {
    LbState *s = lbs(w);
    *handled = 1;
    int multi = (w->style & 0x808) != 0;
    switch (msg) {
    case 0x180: return (uint32_t)lb_insert(w, -1, lp);
    case 0x181: return (uint32_t)lb_insert(w, (int32_t)wp, lp);
    case 0x182: {
        int i = (int32_t)wp; if (i < 0 || i >= s->n) return (uint32_t)-1;
        if (lb_owner(w)) {
            uint32_t dis = g_calloc(20); WR32(dis, 2); WR32(dis + 4, lb_ctl_id(w)); WR32(dis + 8, (uint32_t)i); WR32(dis + 12, w->hwnd); WR32(dis + 16, s->items[i].data);
            wnd_send(lb_owner_hwnd(w), 0x2D, lb_ctl_id(w), dis); g_free(dis);
        }
        free(s->items[i].text); memmove(&s->items[i], &s->items[i + 1], (s->n - i - 1) * sizeof(LbItem)); s->n--;
        if (s->cur == i) s->cur = -1; else if (s->cur > i) s->cur--;
        if (s->top > 0 && s->top >= s->n) s->top = s->n - 1;
        lb_update_scroll(w); wnd_invalidate(w, NULL, 1); return (uint32_t)s->n;
    }
    case 0x184:
        for (int i = 0; i < s->n; i++) free(s->items[i].text);
        s->n = 0; s->cur = -1; s->top = 0; lb_update_scroll(w); wnd_invalidate(w, NULL, 1); return 0;
    case 0x185: { int i = (int32_t)lp; if (i == -1) { for (int k = 0; k < s->n; k++) s->items[k].sel = wp != 0; } else if (i >= 0 && i < s->n) s->items[i].sel = wp != 0; wnd_invalidate(w, NULL, 1); return 0; }
    case 0x186: { int i = (int32_t)wp; if (i >= s->n) i = -1; s->cur = i; if (multi) for (int k = 0; k < s->n; k++) s->items[k].sel = k == i; lb_ensure_visible(w, i); wnd_invalidate(w, NULL, 1); return i < 0 && (int32_t)wp != -1 ? (uint32_t)-1 : (uint32_t)i; }
    case 0x187: { int i = (int32_t)wp; if (i < 0 || i >= s->n) return (uint32_t)-1; return multi ? (uint32_t)s->items[i].sel : (uint32_t)(i == s->cur); }
    case 0x188: return (uint32_t)s->cur;
    case 0x189: { int i = (int32_t)wp; if (i < 0 || i >= s->n) return (uint32_t)-1; if (lb_has_strings(w)) { gstrcpy(lp, s->items[i].text, 0x7FFFFFFF); return (uint32_t)strlen(s->items[i].text); } WR32(lp, s->items[i].data); return 4; }
    case 0x18A: { int i = (int32_t)wp; if (i < 0 || i >= s->n) return (uint32_t)-1; return lb_has_strings(w) ? (uint32_t)strlen(s->items[i].text) : 4; }
    case 0x18B: return (uint32_t)s->n;
    case 0x18C: case 0x18F: case 0x1A2: {
        int start = (int32_t)wp; const char *t = gstr(lp); size_t tl = strlen(t);
        for (int k = 1; k <= s->n; k++) {
            int i = (start + k) % (s->n ? s->n : 1);
            if (i < 0) i += s->n;
            if (!lb_has_strings(w)) { if (s->items[i].data == lp) { if (msg == 0x18C) { s->cur = i; wnd_invalidate(w, NULL, 1); } return (uint32_t)i; } continue; }
            int m = msg == 0x1A2 ? !strcasecmp(s->items[i].text, t) : !strncasecmp(s->items[i].text, t, tl);
            if (m) { if (msg == 0x18C) { s->cur = i; lb_ensure_visible(w, i); wnd_invalidate(w, NULL, 1); } return (uint32_t)i; }
        }
        return (uint32_t)-1;
    }
    case 0x18E: return (uint32_t)s->top;
    case 0x197: lb_set_top(w, (int32_t)wp); return 0;
    case 0x190: { int n = 0; for (int i = 0; i < s->n; i++) n += s->items[i].sel; return multi ? (uint32_t)n : (uint32_t)-1; }
    case 0x191: { int n = 0; for (int i = 0; i < s->n && n < (int32_t)wp; i++) if (s->items[i].sel) WR32(lp + 4 * n++, i); return (uint32_t)n; }
    case 0x198: {
        int i = (int32_t)wp; if (i < 0 || i >= s->n) return (uint32_t)-1;
        int y = 0; for (int k = s->top; k < i; k++) y += (w->style & 0x20) ? s->items[k].h : s->item_h;
        if (i < s->top) y = -(s->top - i) * s->item_h;
        prect(lp, rc_make(0, y, w->client.r - w->client.l, y + ((w->style & 0x20) ? s->items[i].h : s->item_h)));
        return 1;
    }
    case 0x199: { int i = (int32_t)wp; if (i < 0 || i >= s->n) return (uint32_t)-1; return s->items[i].data; }
    case 0x19A: { int i = (int32_t)wp; if (i < 0 || i >= s->n) return (uint32_t)-1; s->items[i].data = lp; return 0; }
    case 0x1A0: if (w->style & 0x20) { int i = (int32_t)wp; if (i >= 0 && i < s->n) s->items[i].h = (int)(lp & 0xFFFF); } else s->item_h = (int)(lp & 0xFFFF); lb_update_scroll(w); wnd_invalidate(w, NULL, 1); return 0;
    case 0x1A1: { if (w->style & 0x20) { int i = (int32_t)wp; if (i >= 0 && i < s->n) return (uint32_t)s->items[i].h; } return (uint32_t)s->item_h; }
    case 0x19E: s->cur = (int32_t)wp; wnd_invalidate(w, NULL, 1); return 0;
    case 0x19F: return (uint32_t)s->cur;
    case 0x1A9: { int i = lb_item_at(w, (int16_t)(lp >> 16)); return i < 0 ? 0x10000u | (uint32_t)(s->n ? s->n - 1 : 0) : (uint32_t)i; }
    case 0x1A8: return 0;   /* LB_SETCOUNT */
    case 0x194: case 0x195: return 0;   /* horizontal extent */
    case 0x183: return (uint32_t)-1;    /* LB_SELITEMRANGE */
    }
    *handled = 0;
    return 0;
}
static void lb_click(Wnd *w, int y, int dbl) {
    LbState *s = lbs(w);
    int i = lb_item_at(w, y);
    if (i < 0) return;
    int multi = (w->style & 0x808) != 0;
    if (multi) { s->items[i].sel = !s->items[i].sel; s->cur = i; }
    else s->cur = i;
    wnd_invalidate(w, NULL, 1);
    if (s->combo) return;
    if (w->style & 1) {   /* LBS_NOTIFY */
        notify(w, 1);
        if (dbl) notify(w, 2);
    }
}
HOSTFN(H_listbox_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    LbState *s = lbs(w);
    int handled;
    r = lb_message(w, msg, wp, lp, &handled);
    if (handled) { c->eax = r; RET_STD(4); return; }
    switch (msg) {
    case 0x01: {
        /* item height from the font / WM_MEASUREITEM (fixed owner-draw) */
        Font *f = font_default(); s->item_h = f->height;
        if (w->style & 0x10) {
            uint32_t mis = g_calloc(24);
            WR32(mis, 2); WR32(mis + 4, lb_ctl_id(w)); WR32(mis + 16, s->item_h);
            wnd_send(lb_owner_hwnd(w), 0x2C, lb_ctl_id(w), mis);
            s->item_h = (int)RD32(mis + 16); if (s->item_h <= 0) s->item_h = 13;
            g_free(mis);
        }
        if (w->style & 0x200000u) { w->scroll[1].visible = (w->style & 0x1000) ? 0 : -1; wnd_calc_client(w); }
        break;
    }
    case 0x0F: { uint32_t ps = g_calloc(64); extern uint32_t begin_paint(uint32_t, uint32_t); extern void end_paint(uint32_t, uint32_t);
        uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc); if (d) lb_paint(w, d); end_paint(hwnd, ps); g_free(ps); break; }
    case 0x14: r = 1; break;
    case 0x201:
        if (s->combo) {   /* dropped list (has capture): a press outside it closes it */
            int x = (int16_t)(lp & 0xFFFF), y = (int16_t)(lp >> 16);
            if (x < 0 || y < 0 || x >= w->client.r - w->client.l || y >= w->client.b - w->client.t) {
                extern void combo_list_done(uint32_t combo, int ok); combo_list_done(s->combo, 0); break;
            }
            lb_click(w, y, 0); s->tracking = 1; break;
        }
        wnd_set_focus(hwnd); lb_click(w, (int16_t)(lp >> 16), 0); s->tracking = 1; break;
    case 0x203: lb_click(w, (int16_t)(lp >> 16), 1); break;
    case 0x202: {
        /* the release of the press that dropped the list must not close it (touch taps):
           close only when the release is inside the list or the press started in it */
        int x = (int16_t)(lp & 0xFFFF), y = (int16_t)(lp >> 16);
        int inside = x >= 0 && y >= 0 && x < w->client.r - w->client.l && y < w->client.b - w->client.t;
        int tr = s->tracking; s->tracking = 0;
        if (s->combo && (tr || inside)) { extern void combo_list_done(uint32_t combo, int ok); combo_list_done(s->combo, 1); }
        break; }
    case 0x200: if (s->combo) { int i = lb_item_at(w, (int16_t)(lp >> 16)); if (i >= 0 && i != s->cur) { s->cur = i; wnd_invalidate(w, NULL, 1); } } break;
    case 0x115: {
        int code = wp & 0xFFFF, rows = lb_visible_rows(w);
        if (code == 0) lb_set_top(w, s->top - 1); else if (code == 1) lb_set_top(w, s->top + 1);
        else if (code == 2) lb_set_top(w, s->top - rows); else if (code == 3) lb_set_top(w, s->top + rows);
        else if (code == 4 || code == 5) lb_set_top(w, (int)(wp >> 16));
        break;
    }
    case 0x100: {
        int i = s->cur;
        if (wp == 0x26) i--; else if (wp == 0x28) i++; else if (wp == 0x21) i -= lb_visible_rows(w); else if (wp == 0x22) i += lb_visible_rows(w);
        else if (wp == 0x24) i = 0; else if (wp == 0x23) i = s->n - 1; else break;
        if (i < 0) i = 0; if (i >= s->n) i = s->n - 1;
        if (i != s->cur) { s->cur = i; lb_ensure_visible(w, i); wnd_invalidate(w, NULL, 1); if (w->style & 1) notify(w, 1); }
        break;
    }
    case 0x87: r = 1 | 4; break;    /* DLGC_WANTARROWS */
    case 0x30: w->font = wp; if (lp) wnd_invalidate(w, NULL, 1); break;
    case 0x31: r = w->font; break;
    case 0x07: case 0x08: wnd_invalidate(w, NULL, 0); break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ ComboBox */
typedef struct { uint32_t list; int dropped; } CbState;
static Wnd *cb_list(Wnd *w) { CbState *s = w->ctl; return s ? wnd_get(s->list) : NULL; }
void combo_list_done(uint32_t combo, int ok) {
    Wnd *w = wnd_get(combo); if (!w) return;
    CbState *s = w->ctl; Wnd *l = cb_list(w);
    if (!s || !l || !s->dropped) return;
    s->dropped = 0;
    if (capture_hwnd == l->hwnd) capture_hwnd = 0;
    wnd_show(l, 0);
    wnd_invalidate(w, NULL, 1);
    notify(w, 8);   /* CBN_CLOSEUP */
    if (ok) { notify(w, 9); notify(w, 1); }   /* CBN_SELENDOK, CBN_SELCHANGE */
}
static void combo_drop(Wnd *w) {
    CbState *s = w->ctl; Wnd *l = cb_list(w);
    if (!l) return;
    notify(w, 7);   /* CBN_DROPDOWN */
    int ax, ay; wnd_abs_origin(w, &ax, &ay);
    LbState *ls = lbs(l);
    int rows = ls->n < 8 ? (ls->n ? ls->n : 1) : 8;
    int h = rows * ls->item_h + 2;
    extern void wnd_set_pos(Wnd *w, int x, int y, int cx, int cy, int flags);
    { int lx = ax, ly = ay + w->rect.b - w->rect.t; extern void layout_clamp_popup(int *, int *, int, int);
      if (layout_on && ly + h > TOP_H_ + layout_pan_y + 240) ly = ay - h;
      layout_clamp_popup(&lx, &ly, w->rect.r - w->rect.l, h);
      wnd_set_pos(l, lx, ly, w->rect.r - w->rect.l, h, 4); }
    s->dropped = 1;
    wnd_show(l, 8);
    extern void wnd_bring_top(Wnd *w);
    wnd_bring_top(l);
    lb_ensure_visible(l, ls->cur);
    capture_hwnd = l->hwnd;
}
HOSTFN(H_combo_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    if (!w->ctl) w->ctl = calloc(1, sizeof(CbState));
    CbState *s = w->ctl;
    Wnd *l = cb_list(w);
    static const uint16_t map[][2] = { {0x143, 0x180}, {0x144, 0x182}, {0x146, 0x18B}, {0x147, 0x188}, {0x148, 0x189}, {0x149, 0x18A},
        {0x14A, 0x181}, {0x14B, 0x184}, {0x14C, 0x18F}, {0x14D, 0x18C}, {0x14E, 0x186}, {0x150, 0x199}, {0x151, 0x19A},
        {0x154, 0x1A1}, {0x158, 0x1A2}, {0x153, 0x1A0} };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (map[i][0] == msg && l) {
        int handled; r = lb_message(l, map[i][1], wp, lp, &handled);
        if (msg == 0x14E || msg == 0x14D || msg == 0x14B) wnd_invalidate(w, NULL, 1);
        c->eax = r; RET_STD(4); return;
    }
    switch (msg) {
    case 0x81: w->style &= ~0x300000u; r = def_window_proc(hwnd, msg, wp, lp); break;
    case 0x01: {
        /* create the list as a popup child of the desktop */
        uint32_t lstyle = 0x80800000u | (w->style & 0x30) | ((w->style & 0x100) ? 2 : 0) | ((w->style & 0x200) ? 0x40 : 0) | 0x200000u;
        Wnd *lw = wnd_create_host("ComboLBox", "", lstyle, 0x80, 0, 0, 10, 10, 0, 0, 0);
        if (lw) { s->list = lw->hwnd; lbs(lw)->combo = hwnd; lw->font = w->font; lw->id = w->id;
            if (w->style & 0x10) {
                uint32_t mis = g_calloc(24);
                WR32(mis, 3); WR32(mis + 4, w->id); WR32(mis + 16, 13);
                Wnd *p = wnd_get(w->parent); if (p) wnd_send(p->hwnd, 0x2C, w->id, mis);
                lbs(lw)->item_h = (int)RD32(mis + 16); if (lbs(lw)->item_h <= 0) lbs(lw)->item_h = 13;
                g_free(mis);
            }
        }
        /* combo height: edit part only */
        int eh = 21;
        if ((w->style & 3) != 1) { extern void wnd_set_pos(Wnd *, int, int, int, int, int); wnd_set_pos(w, w->rect.l, w->rect.t, w->rect.r - w->rect.l, eh, 4 | 2); }
        break;
    }
    case 0x02: if (l) wnd_destroy(l->hwnd); break;
    case 0x0F: {
        uint32_t ps = g_calloc(64); extern uint32_t begin_paint(uint32_t, uint32_t); extern void end_paint(uint32_t, uint32_t);
        uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc);
        if (d) {
            Rc rc = client_rc(w);
            sel_font(w, d);
            dc_fill_rect(d, rc, sys_color_index(5));
            dc_edge(d, rc, 0, 1);
            Rc btn = rc_make(rc.r - 18, rc.t + 2, rc.r - 2, rc.b - 2);
            dc_fill_rect(d, btn, sys_color_index(15)); dc_edge(d, btn, 1, 1);
            int cx = (btn.l + btn.r) / 2, cy = (btn.t + btn.b) / 2;
            for (int i = 0; i < 4; i++) dc_fill_rect(d, rc_make(cx - 3 + i, cy - 1 + i, cx + 4 - i, cy + i), sys_color_index(18));
            LbState *ls = l ? lbs(l) : NULL;
            if (ls && ls->cur >= 0 && ls->cur < ls->n) {
                Rc ir = rc_make(rc.l + 3, rc.t + 3, btn.l - 1, rc.b - 3);
                if (w->style & 0x30) {
                    uint32_t dis = g_calloc(48);
                    WR32(dis, 3); WR32(dis + 4, w->id); WR32(dis + 8, (uint32_t)ls->cur); WR32(dis + 12, 1);
                    WR32(dis + 16, focus_hwnd == hwnd ? 0x1001 : 0x1000); WR32(dis + 20, hwnd); WR32(dis + 24, hdc); prect(dis + 28, ir); WR32(dis + 44, ls->items[ls->cur].data);
                    Wnd *p = wnd_get(w->parent); if (p) wnd_send(p->hwnd, 0x2B, w->id, dis);
                    g_free(dis);
                } else {
                    int foc = focus_hwnd == hwnd;
                    if (foc) dc_fill_rect(d, ir, sys_color_index(13));
                    d->bk_mode = 1; d->text_color = sys_color(foc ? 14 : 8);
                    Rc tr = rc_make(ir.l + 1, ir.t, ir.r, ir.b);
                    draw_text(d, ls->items[ls->cur].text ? ls->items[ls->cur].text : "", -1, &tr, 0x24 | 0x800, 0);
                }
            }
        }
        end_paint(hwnd, ps); g_free(ps);
        break;
    }
    case 0x14: r = 1; break;
    case 0x201: case 0x203: wnd_set_focus(hwnd); if (s->dropped) combo_list_done(hwnd, 0); else combo_drop(w); break;
    case 0x14F: if (wp && !s->dropped) combo_drop(w); else if (!wp && s->dropped) combo_list_done(hwnd, 0); break;
    case 0x157: r = (uint32_t)s->dropped; break;
    case 0x152: { int ax, ay; wnd_abs_origin(w, &ax, &ay); prect(lp, rc_make(ax, ay, ax + w->rect.r - w->rect.l, ay + 150)); r = 1; break; }
    case 0x155: case 0x156: r = 0; break;
    case 0x0C: if (l) { int handled; lb_message(l, 0x18C, (uint32_t)-1, lp, &handled); } wnd_invalidate(w, NULL, 1); r = 1; break;
    case 0x0D: { LbState *ls = l ? lbs(l) : NULL; if (ls && ls->cur >= 0 && ls->items[ls->cur].text) { gstrcpy(lp, ls->items[ls->cur].text, wp); r = (uint32_t)strlen(ls->items[ls->cur].text); } else { if (wp) WR8(lp, 0); r = 0; } break; }
    case 0x0E: { LbState *ls = l ? lbs(l) : NULL; r = (ls && ls->cur >= 0 && ls->items[ls->cur].text) ? (uint32_t)strlen(ls->items[ls->cur].text) : 0; break; }
    case 0x100: {
        LbState *ls = l ? lbs(l) : NULL; if (!ls) break;
        int i = ls->cur;
        if (wp == 0x26) i--; else if (wp == 0x28) i++; else if (wp == 0x73) { combo_drop(w); break; } else break;
        if (i < 0) i = 0; if (i >= ls->n) i = ls->n - 1;
        if (i != ls->cur) { ls->cur = i; wnd_invalidate(w, NULL, 1); notify(w, 1); }
        break;
    }
    case 0x07: case 0x08: wnd_invalidate(w, NULL, 0); if (msg == 0x08 && s->dropped) combo_list_done(hwnd, 0); break;
    case 0x87: r = 1 | 4; break;
    case 0x30: w->font = wp; if (l) l->font = wp; if (lp) wnd_invalidate(w, NULL, 1); break;
    case 0x31: r = w->font; break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ Edit */
typedef struct { char *buf; int len, cap, limit; int sel0, sel1; int top; int readonly; int modified; } EdState;
static EdState *eds(Wnd *w) { if (!w->ctl) { EdState *e = calloc(1, sizeof *e); e->cap = 64; e->buf = calloc(1, 64); e->limit = 30000; w->ctl = e; } return w->ctl; }
static void ed_set(Wnd *w, const char *t) {
    EdState *e = eds(w);
    int n = (int)strlen(t);
    if (n + 1 > e->cap) { e->cap = n + 64; e->buf = realloc(e->buf, e->cap); }
    memcpy(e->buf, t, n + 1); e->len = n; e->sel0 = e->sel1 = 0; e->top = 0;
    free(w->text); w->text = strdup(t);
    wnd_invalidate(w, NULL, 1);
}
static void ed_replace(Wnd *w, const char *t) {
    EdState *e = eds(w);
    int a = e->sel0 < e->sel1 ? e->sel0 : e->sel1, b = e->sel0 < e->sel1 ? e->sel1 : e->sel0;
    if (a < 0) a = 0; if (b > e->len) b = e->len;
    int n = (int)strlen(t);
    if (e->len - (b - a) + n > e->limit) n = e->limit - (e->len - (b - a)); if (n < 0) n = 0;
    if (e->len - (b - a) + n + 1 > e->cap) { e->cap = e->len + n + 64; e->buf = realloc(e->buf, e->cap); }
    memmove(e->buf + a + n, e->buf + b, e->len - b + 1);
    memcpy(e->buf + a, t, n);
    e->len = e->len - (b - a) + n;
    e->sel0 = e->sel1 = a + n;
    e->modified = 1;
    free(w->text); w->text = strdup(e->buf);
    wnd_invalidate(w, NULL, 1);
}
static void ed_paint(Wnd *w, DC *d) {
    EdState *e = eds(w);
    Rc rc = client_rc(w);
    sel_font(w, d);
    uint32_t br = ctlcolor(w, d->handle, (e->readonly || !w->enabled) ? 0x138 : 0x133);
    GObj *bb = gdi_get_type(br, GO_BRUSH);
    if (bb) dc_fill_brush(d, rc, bb); else dc_fill_rect(d, rc, sys_color_index(5));
    d->bk_mode = 1;
    if (!w->enabled) d->text_color = sys_color(17);
    Font *f = font_default(); GObj *fo = gdi_get_type(d->font, GO_FONT); if (fo && fo->font) f = fo->font;
    int multi = (w->style & 4) != 0;
    char *txt = e->buf;
    if (w->style & 0x20) { static char stars[1024]; int n = e->len < 1023 ? e->len : 1023; memset(stars, '*', n); stars[n] = 0; txt = stars; }
    if (!multi) {
        int x = 1, y = (rc.b - f->height) / 2;
        if (w->style & 1) x = (rc.r - font_text_width(f, txt, e->len)) / 2;
        dc_text_out(d, x, y, txt, e->len, NULL, 0);
        if (focus_hwnd == w->hwnd && !e->readonly) { int cx = x + font_text_width(f, txt, e->sel1); dc_fill_rect(d, rc_make(cx, y, cx + 1, y + f->height), sys_color_index(8)); }
    } else {
        Rc tr = rc_make(rc.l + 1, rc.t - e->top * f->height, rc.r - 1, rc.b + 100000);
        draw_text(d, txt, e->len, &tr, 0x10 | 0x800 | 0x100, 0);
    }
}
static int ed_lines(Wnd *w) {
    EdState *e = eds(w); Font *f = font_default();
    uint32_t hdc = dc_new_mem(); DC *d = dc_get(hdc); sel_font(w, d);
    GObj *fo = gdi_get_type(d->font, GO_FONT); if (fo && fo->font) f = fo->font;
    Rc r = rc_make(0, 0, w->client.r - w->client.l - 2, 0);
    int h = draw_text(d, e->buf, e->len, &r, 0x10 | 0x800 | 0x400, 1);
    dc_release(hdc);
    return f->height ? h / f->height : 1;
}
HOSTFN(H_edit_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    EdState *e = eds(w);
    switch (msg) {
    case 0x01: e->readonly = (w->style & 0x800) != 0; ed_set(w, w->text); break;
    case 0x0F: { uint32_t ps = g_calloc(64); extern uint32_t begin_paint(uint32_t, uint32_t); extern void end_paint(uint32_t, uint32_t);
        uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc); if (d) ed_paint(w, d); end_paint(hwnd, ps); g_free(ps); break; }
    case 0x14: r = 1; break;
    case 0x0C: ed_set(w, gstr(lp)); notify(w, 0x300); r = 1; break;
    case 0x0D: gstrcpy(lp, e->buf, wp); r = (uint32_t)(e->len < (int)wp ? e->len : (wp ? wp - 1 : 0)); break;
    case 0x0E: r = (uint32_t)e->len; break;
    case 0x0B0: if (wp) WR32(wp, (uint32_t)e->sel0); if (lp) WR32(lp, (uint32_t)e->sel1); r = (uint32_t)(e->sel0 | (e->sel1 << 16)); break;  /* EM_GETSEL */
    case 0x0B1: { int a = (int32_t)wp, b = (int32_t)lp; if (a < 0) { a = b = e->len; } if (b < 0 || b > e->len) b = e->len; if (a > e->len) a = e->len; e->sel0 = a; e->sel1 = b; wnd_invalidate(w, NULL, 0); break; }
    case 0x0C2: ed_replace(w, gstr(lp)); notify(w, 0x300); break;       /* EM_REPLACESEL */
    case 0x0C5: e->limit = wp ? (int)wp : 30000; break;                   /* EM_LIMITTEXT */
    case 0x0CF: e->readonly = wp != 0; if (wp) w->style |= 0x800; else w->style &= ~0x800u; wnd_invalidate(w, NULL, 1); r = 1; break;
    case 0x0B8: r = (uint32_t)e->modified; break;
    case 0x0B9: e->modified = (int)wp; break;
    case 0x0BA: r = (uint32_t)ed_lines(w); break;                         /* EM_GETLINECOUNT */
    case 0x0CE: r = (uint32_t)e->top; break;                              /* EM_GETFIRSTVISIBLELINE */
    case 0x0B6: e->top += (int32_t)lp; if (e->top < 0) e->top = 0; wnd_invalidate(w, NULL, 1); r = 1; break;   /* EM_LINESCROLL */
    case 0x0BB: r = 0; break;  /* EM_LINEINDEX */
    case 0x0C1: r = (uint32_t)e->len; break;
    case 0x0C4: { int n = e->len < (int)RD16(lp) ? e->len : RD16(lp); memcpy(GPTR(lp), e->buf, n); r = (uint32_t)n; break; }   /* EM_GETLINE (first line only) */
    case 0x0B7: break;  /* EM_SCROLLCARET */
    case 0x0C7: r = 0; break; /* EM_UNDO */
    case 0x115: {
        int code = wp & 0xFFFF; int lines = ed_lines(w);
        if (code == 0) e->top--; else if (code == 1) e->top++; else if (code == 2) e->top -= 5; else if (code == 3) e->top += 5;
        else if (code == 4 || code == 5) e->top = (int)(wp >> 16);
        if (e->top > lines - 1) e->top = lines - 1; if (e->top < 0) e->top = 0;
        w->scroll[1].max = lines; w->scroll[1].pos = e->top; wnd_nc_dirty(w);
        wnd_invalidate(w, NULL, 1); break;
    }
    case 0x102: {   /* WM_CHAR */
        if (e->readonly) break;
        if (wp == 8) { if (e->sel0 == e->sel1 && e->sel0 > 0) e->sel0--; ed_replace(w, ""); }
        else if (wp == 13 && !(w->style & 4)) break;
        else if (wp >= 32 || wp == 13) { char t[3] = { (char)wp, 0, 0 }; if (wp == 13) { t[0] = '\r'; t[1] = '\n'; } if (w->style & 8) t[0] = (char)toupper((int)wp); ed_replace(w, t); }
        else break;
        notify(w, 0x400); notify(w, 0x300);
        break;
    }
    case 0x100:
        if (wp == 0x25 && e->sel1 > 0) { e->sel0 = e->sel1 = e->sel1 - 1; wnd_invalidate(w, NULL, 1); }
        else if (wp == 0x27 && e->sel1 < e->len) { e->sel0 = e->sel1 = e->sel1 + 1; wnd_invalidate(w, NULL, 1); }
        else if (wp == 0x24) { e->sel0 = e->sel1 = 0; wnd_invalidate(w, NULL, 1); }
        else if (wp == 0x23) { e->sel0 = e->sel1 = e->len; wnd_invalidate(w, NULL, 1); }
        else if (wp == 0x2E && !e->readonly) { if (e->sel0 == e->sel1 && e->sel1 < e->len) e->sel1++; ed_replace(w, ""); notify(w, 0x300); }
        break;
    case 0x201:
        wnd_set_focus(hwnd); e->sel0 = e->sel1 = e->len; wnd_invalidate(w, NULL, 0);
        if (layout_on && !e->readonly) {
            char out[512]; int lim = e->limit < 511 ? e->limit : 511;
            char init[512]; snprintf(init, sizeof init, "%s", e->buf);
            gil_unlock();
            int ok = plat_text_input("", init, out, lim + 1);
            gil_lock();
            if (ok && wnd_get(hwnd)) { ed_set(w, out); e->sel0 = e->sel1 = e->len; notify(w, 0x400); notify(w, 0x300); }
        }
        break;
    case 0x07: notify(w, 0x100); if (!(w->style & 4)) { e->sel0 = 0; e->sel1 = e->len; } wnd_invalidate(w, NULL, 0); break;
    case 0x08: notify(w, 0x200); wnd_invalidate(w, NULL, 0); break;
    case 0x87: r = 0x80 | 0x1 | 0x2 | ((w->style & 4) ? 0x4 : 0); if (w->style & 0x1000) r |= 4; break;  /* DLGC_HASSETSEL|WANTARROWS|WANTCHARS */
    case 0x30: w->font = wp; if (lp) wnd_invalidate(w, NULL, 1); break;
    case 0x31: r = w->font; break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ ScrollBar control */
typedef struct { int min, max, pos, page, track; int part, dragoff; } SbState;
static SbState *sbs(Wnd *w) { if (!w->ctl) { SbState *s = calloc(1, sizeof *s); s->max = 100; w->ctl = s; } return w->ctl; }
uint32_t ctl_sb_set(Wnd *w, int what, int pos, int a, int b, int redraw) {
    SbState *s = sbs(w); uint32_t old = (uint32_t)s->pos;
    (void)what; (void)a; (void)b; (void)redraw;
    s->pos = pos; if (s->pos < s->min) s->pos = s->min; if (s->pos > s->max) s->pos = s->max;
    wnd_invalidate(w, NULL, 1);
    return old;
}
int ctl_sb_get(Wnd *w, int what) { (void)what; return sbs(w)->pos; }
uint32_t ctl_sb_setinfo(Wnd *w, uint32_t si) {
    SbState *s = sbs(w); uint32_t mask = RD32(si + 4);
    if (mask & 1) { s->min = (int32_t)RD32(si + 8); s->max = (int32_t)RD32(si + 12); }
    if (mask & 2) s->page = (int32_t)RD32(si + 16);
    if (mask & 4) s->pos = (int32_t)RD32(si + 20);
    int mx = s->max - (s->page ? s->page - 1 : 0); if (s->pos > mx) s->pos = mx; if (s->pos < s->min) s->pos = s->min;
    wnd_invalidate(w, NULL, 1);
    return (uint32_t)s->pos;
}
uint32_t ctl_sb_getinfo(Wnd *w, uint32_t si) {
    SbState *s = sbs(w); uint32_t mask = RD32(si + 4);
    if (mask & 1) { WR32(si + 8, s->min); WR32(si + 12, s->max); }
    if (mask & 2) WR32(si + 16, s->page);
    if (mask & 4) WR32(si + 20, s->pos);
    if (mask & 0x10) WR32(si + 24, s->track);
    return 1;
}
static void sb_geom(Wnd *w, int *len, int *thick, int vert, int *tpos, int *tlen) {
    SbState *s = sbs(w);
    Rc r = client_rc(w);
    *len = vert ? r.b : r.r; *thick = vert ? r.r : r.b;
    int arrow = *thick;
    int span = *len - 2 * arrow;
    int range = s->max - s->min + 1;
    if (span < 6 || range <= 0) { *tpos = -1; *tlen = 0; return; }
    int tl = s->page ? span * s->page / range : arrow; if (tl < 6) tl = 6; if (tl > span) tl = span;
    int mx = s->max - (s->page ? s->page - 1 : 0) - s->min;
    int p = mx > 0 ? (s->pos - s->min) * (span - tl) / mx : 0;
    *tpos = arrow + p; *tlen = tl;
}
HOSTFN(H_scrollbar_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    SbState *s = sbs(w);
    int vert = (w->style & 1) != 0;
    uint32_t nmsg = vert ? 0x115 : 0x114;
    Wnd *p = wnd_get(w->parent);
    switch (msg) {
    case 0x0F: {
        uint32_t ps = g_calloc(64); extern uint32_t begin_paint(uint32_t, uint32_t); extern void end_paint(uint32_t, uint32_t);
        uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc);
        if (d) {
            Rc rc = client_rc(w);
            dc_fill_rect(d, rc, rgb_to_index(0xE0E0E0));
            int len, th, tp, tl; sb_geom(w, &len, &th, vert, &tp, &tl);
            Rc a1 = vert ? rc_make(0, 0, th, th) : rc_make(0, 0, th, th);
            Rc a2 = vert ? rc_make(0, len - th, th, len) : rc_make(len - th, 0, len, th);
            dc_fill_rect(d, a1, sys_color_index(15)); dc_edge(d, a1, 1, 1);
            dc_fill_rect(d, a2, sys_color_index(15)); dc_edge(d, a2, 1, 1);
            if (tp >= 0) { Rc t = vert ? rc_make(0, tp, th, tp + tl) : rc_make(tp, 0, tp + tl, th); dc_fill_rect(d, t, sys_color_index(15)); dc_edge(d, t, 1, 1); }
        }
        end_paint(hwnd, ps); g_free(ps); break;
    }
    case 0x14: r = 1; break;
    case 0x201: {
        int v = vert ? (int16_t)(lp >> 16) : (int16_t)(lp & 0xFFFF);
        int len, th, tp, tl; sb_geom(w, &len, &th, vert, &tp, &tl);
        if (v < th) s->part = 0; else if (v >= len - th) s->part = 1; else if (tp >= 0 && v >= tp && v < tp + tl) s->part = 5; else s->part = (tp >= 0 && v < tp) ? 2 : 3;
        s->dragoff = v - tp;
        capture_hwnd = hwnd;
        if (s->part != 5 && p) wnd_send(p->hwnd, nmsg, (uint32_t)s->part, hwnd);
        break;
    }
    case 0x200:
        if (capture_hwnd == hwnd && s->part == 5) {
            int v = vert ? (int16_t)(lp >> 16) : (int16_t)(lp & 0xFFFF);
            int len, th, tp, tl; sb_geom(w, &len, &th, vert, &tp, &tl);
            int span = len - 2 * th - tl, range = s->max - (s->page ? s->page - 1 : 0) - s->min;
            int np = span > 0 ? s->min + (v - s->dragoff - th) * range / span : s->min;
            if (np < s->min) np = s->min; if (np > s->min + range) np = s->min + range;
            s->track = np;
            if (p) wnd_send(p->hwnd, nmsg, 5 | ((uint32_t)(np & 0xFFFF) << 16), hwnd);
        }
        break;
    case 0x202:
        if (capture_hwnd == hwnd) {
            capture_hwnd = 0;
            if (p) { if (s->part == 5) wnd_send(p->hwnd, nmsg, 4 | ((uint32_t)(s->track & 0xFFFF) << 16), hwnd); wnd_send(p->hwnd, nmsg, 8, hwnd); }
        }
        break;
    case 0xE0: r = ctl_sb_set(w, 0, (int32_t)wp, 0, 0, (int)lp); break;
    case 0xE1: r = (uint32_t)s->pos; break;
    case 0xE2: case 0xE6: s->min = (int32_t)wp; s->max = (int32_t)lp; if (s->pos < s->min) s->pos = s->min; if (s->pos > s->max) s->pos = s->max; wnd_invalidate(w, NULL, 1); break;
    case 0xE3: if (wp) WR32(wp, s->min); if (lp) WR32(lp, s->max); break;
    case 0xE9: r = ctl_sb_setinfo(w, lp); break;
    case 0xEA: r = ctl_sb_getinfo(w, lp); break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ Dialogs */
static int dlg_base_x = 6, dlg_base_y = 13;
static void dlu(int *x, int *y) { *x = (*x * dlg_base_x + 2) / 4; *y = (*y * dlg_base_y + 4) / 8; }
static uint32_t read_sz_or_ord(uint32_t *p, char *out, int max) {
    uint16_t v = RD16(*p);
    if (v == 0xFFFF) { uint16_t o = RD16(*p + 2); *p += 4; out[0] = 0; return o; }
    int i = 0;
    while (RD16(*p)) { if (i < max - 1) out[i++] = (char)RD16(*p); *p += 2; }
    out[i] = 0; *p += 2;
    return 0;
}
HOSTFN(H_dialog_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    uint32_t dp = w->dlg_proc;
    if (dp) {
        r = guest_call(dp, 4, (uint32_t[]){ hwnd, msg, wp, lp });
        w = wnd_get(hwnd);
        if (!w) { c->eax = r; RET_STD(4); return; }
        if (r) {
            if (msg == 0x110 || (msg >= 0x132 && msg <= 0x138) || msg == 0x19 || msg == 0x39 || msg == 0x2E || msg == 0x2F || msg == 0x37) { c->eax = r; RET_STD(4); return; }
            c->eax = *(uint32_t *)(w->extra + 0); RET_STD(4); return;   /* DWL_MSGRESULT */
        }
    }
    switch (msg) {
    case 0x14: { DC *d = dc_get(wp); if (d) dc_fill_rect(d, rc_make(-10000, -10000, 10000, 10000), sys_color_index(15)); r = 1; break; }
    case 0x10: { Wnd *ok = NULL; for (Wnd *x = wnd_get(w->first_child); x; x = wnd_get(x->next_sib)) if (x->id == 2) ok = x;
        wnd_post(hwnd, 0x111, 2, ok ? ok->hwnd : 0); break; }
    case 0x400: r = w->dlg_defid ? (0x534B0000u | w->dlg_defid) : 0x534B0001u; break;   /* DM_GETDEFID */
    case 0x401: w->dlg_defid = wp; r = 1; break;
    case 0x28: { /* WM_NEXTDLGCTL */
        if (lp & 0xFFFF) wnd_set_focus(wp);
        else { extern uint32_t dlg_next_tab(Wnd *dlg, uint32_t from, int prev); uint32_t n = dlg_next_tab(w, focus_hwnd, wp != 0); if (n) wnd_set_focus(n); }
        break;
    }
    case 0x07: { /* focus the first tab stop */
        extern uint32_t dlg_next_tab(Wnd *dlg, uint32_t from, int prev); uint32_t n = dlg_next_tab(w, 0, 0); if (n) wnd_set_focus(n); break; }
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}
/* children in creation order */
static int child_list(Wnd *p, Wnd **out, int max) {
    Wnd *tmp[512]; int n = 0;
    for (Wnd *x = wnd_get(p->first_child); x && n < 512; x = wnd_get(x->next_sib)) tmp[n++] = x;
    int k = 0; for (int i = n - 1; i >= 0 && k < max; i--) out[k++] = tmp[i];
    return k;
}
uint32_t dlg_next_tab(Wnd *dlg, uint32_t from, int prev) {
    Wnd *list[512]; int n = child_list(dlg, list, 512);
    int idx = -1; for (int i = 0; i < n; i++) if (list[i]->hwnd == from) idx = i;
    for (int k = 1; k <= n; k++) {
        int i = prev ? ((idx < 0 ? 0 : idx) - k + 2 * n) % n : (idx + k + n) % n;
        Wnd *x = list[i];
        if ((x->style & 0x10000) && x->visible && x->enabled) return x->hwnd;
    }
    return 0;
}
uint32_t dlg_create(uint32_t hinst, uint32_t t, uint32_t owner, uint32_t dlgproc, uint32_t param, int modal) {
    (void)modal;
    uint32_t p = t;
    int ex = RD16(p) == 1 && RD16(p + 2) == 0xFFFF;
    uint32_t style, exstyle; int nitems; int x, y, cx, cy;
    if (ex) { exstyle = RD32(p + 8); style = RD32(p + 12); nitems = RD16(p + 16); x = (int16_t)RD16(p + 18); y = (int16_t)RD16(p + 20); cx = (int16_t)RD16(p + 22); cy = (int16_t)RD16(p + 24); p += 26; }
    else { style = RD32(p); exstyle = RD32(p + 4); nitems = RD16(p + 8); x = (int16_t)RD16(p + 10); y = (int16_t)RD16(p + 12); cx = (int16_t)RD16(p + 14); cy = (int16_t)RD16(p + 16); p += 18; }
    char menu[64], cls[64], title[256], face[64]; int pt = 8;
    uint32_t menu_ord = read_sz_or_ord(&p, menu, sizeof menu); (void)menu_ord;
    uint32_t cls_ord = read_sz_or_ord(&p, cls, sizeof cls); (void)cls_ord;
    read_sz_or_ord(&p, title, sizeof title);
    if (style & 0x40) { pt = RD16(p); p += 2; if (ex) p += 4; read_sz_or_ord(&p, face, sizeof face); }
    (void)pt;
    dlu(&x, &y); dlu(&cx, &cy);
    /* client size -> window size */
    Wnd tmp; memset(&tmp, 0, sizeof tmp); tmp.style = style; tmp.exstyle = exstyle | ((style & 0x80) ? 1 : 0);
    if (style & 0x80) exstyle |= 1;   /* DS_MODALFRAME */
    int fw = 0, cap = 0;
    if (!(style & 0x40000000u)) {
        if (style & 0x40000u) fw = 4; else if ((style & 0x400000u) || (exstyle & 1)) fw = 3; else if (style & 0x800000u) fw = 1;
        if ((style & 0xC00000u) == 0xC00000u) cap = (exstyle & 0x80) ? 15 : 18;
    }
    int wcx = cx + 2 * fw, wcy = cy + 2 * fw + cap;
    Wnd *ow = wnd_get(owner);
    if (style & 0x40000000u) { /* child dialog: position relative to parent client */ }
    else {
        if (ow) { int ax, ay; Wnd *top = wnd_layer(ow); wnd_abs_origin(top ? top : ow, &ax, &ay); x += ax + (top ? top->client.l : 0); y += ay + (top ? top->client.t : 0); }
        if (style & 0x800) { x = (screen_w - wcx) / 2; y = (screen_h - wcy) / 2; }   /* DS_CENTER */
        if (x + wcx > screen_w) x = screen_w - wcx; if (y + wcy > screen_h) y = screen_h - wcy;
        if (x < 0) x = 0; if (y < 0) y = 0;
    }
    if (!(style & 0x40000000u)) {   /* top-level dialogs are rare: log them (with the world year, for disaster counts) */
        uint32_t world = RD32(0x501AB8);
        rt_log("dialog '%s' %dx%d%s year %d", title, cx, cy, modal ? " modal" : "", world ? (int32_t)RD32(world + 0x48) : 0);
    }
    const char *clsname = cls[0] ? cls : "#32770";
    if (!class_find(clsname)) clsname = "#32770";
    uint32_t cn = g_strdup(clsname), tn = g_strdup(title);
    extern Wnd *wnd_create_dialog_shell(uint32_t cn, uint32_t tn, uint32_t style, uint32_t exstyle, int x, int y, int cx, int cy, uint32_t owner, uint32_t hinst, uint32_t dlgproc);
    Wnd *w = wnd_create_dialog_shell(cn, tn, style & ~0x10000000u, exstyle, x, y, wcx, wcy, owner, hinst, dlgproc);
    g_free(cn); g_free(tn);
    if (!w) return 0;
    uint32_t hdlg = w->hwnd;
    /* font */
    uint32_t hfont = gdi_stock(17);
    if (style & 0x40) {
        uint32_t lf = g_calloc(60); WR32(lf, (uint32_t)-(pt * 96 / 72 + (pt == 8 ? 0 : 0))); if (pt == 8) WR32(lf, (uint32_t)-11);
        WR32(lf + 16, 400); gstrcpy(lf + 28, face, 32);
        extern void H_GDI32_CreateFontIndirectA(CPU *);
        CPU *cc = &cur_thread->cpu; uint32_t sp = cc->esp;
        cc->esp -= 8; WR32(cc->esp + 4, lf);
        H_GDI32_CreateFontIndirectA(cc);
        hfont = cc->eax; cc->esp = sp;
        g_free(lf);
    }
    w->font = hfont;
    /* items */
    for (int i = 0; i < nitems; i++) {
        p = (p + 3) & ~3u;
        uint32_t ist, iex; int ix, iy, icx, icy; uint32_t id;
        if (ex) { iex = RD32(p + 4); ist = RD32(p + 8); ix = (int16_t)RD16(p + 12); iy = (int16_t)RD16(p + 14); icx = (int16_t)RD16(p + 16); icy = (int16_t)RD16(p + 18); id = RD32(p + 20); p += 24; }
        else { ist = RD32(p); iex = RD32(p + 4); ix = (int16_t)RD16(p + 8); iy = (int16_t)RD16(p + 10); icx = (int16_t)RD16(p + 12); icy = (int16_t)RD16(p + 14); id = RD16(p + 16); p += 18; }
        char icls[64], ititle[256];
        uint32_t co = read_sz_or_ord(&p, icls, sizeof icls);
        if (co) { static const char *atoms[] = { "Button", "Edit", "Static", "ListBox", "ScrollBar", "ComboBox" }; snprintf(icls, sizeof icls, "%s", (co >= 0x80 && co <= 0x85) ? atoms[co - 0x80] : "Static"); }
        uint32_t to = read_sz_or_ord(&p, ititle, sizeof ititle);
        uint16_t extra = RD16(p); p += 2;
        uint32_t cdata = extra ? p : 0;
        p += extra;
        dlu(&ix, &iy); dlu(&icx, &icy);
        uint32_t icn = g_strdup(icls), itn = g_strdup(ititle);
        extern uint32_t create_window_ex_raw(uint32_t exstyle, uint32_t clsp, uint32_t namep, uint32_t style, int32_t x, int32_t y, int32_t cx, int32_t cy, uint32_t parent, uint32_t menu, uint32_t hinst, uint32_t param);
        uint32_t ch = create_window_ex_raw(iex | 4, icn, itn, ist | 0x40000000u, ix, iy, icx, icy, hdlg, id, hinst, cdata);
        g_free(icn); g_free(itn);
        Wnd *cw = wnd_get(ch);
        if (cw) {
            wnd_send(ch, 0x30, hfont, 0);
            if (to && !strcasecmp(icls, "Static") && (ist & 0x1F) == 0xE) {
                extern void H_USER32_LoadBitmapA(CPU *);
                CPU *cc = &cur_thread->cpu; uint32_t sp = cc->esp;
                cc->esp -= 12; WR32(cc->esp + 4, hinst); WR32(cc->esp + 8, to);
                H_USER32_LoadBitmapA(cc); uint32_t bm = cc->eax; cc->esp = sp;
                wnd_send(ch, 0x172, 0, bm);
            }
        }
        if (!wnd_get(hdlg)) return 0;
    }
    w = wnd_get(hdlg);
    if (!w) return 0;
    uint32_t first = dlg_next_tab(w, 0, 0);
    uint32_t r = wnd_send(hdlg, 0x110, first, param);   /* WM_INITDIALOG */
    w = wnd_get(hdlg);
    if (!w) return 0;
    if (r && first) wnd_set_focus(first);
    if (style & 0x10000000u) wnd_show(w, 5);
    return hdlg;
}
HOSTFN(H_USER32_CreateDialogIndirectParamA) {
    c->eax = dlg_create(A(0), A(1), A(2), A(3), A(4), 0); RET_STD(5);
}
HOSTFN(H_USER32_EndDialog) {
    Wnd *w = wnd_get(A(0));
    if (w) { w->dlg_result = A(1); w->dlg_ended = 1; }
    c->eax = 1; RET_STD(2);
}
/* returns 1 if the message belonged to the dialog and was processed */
int dlg_is_message(uint32_t hdlg, uint32_t m) {
    Wnd *dlg = wnd_get(hdlg);
    uint32_t hwnd = RD32(m), msg = RD32(m + 4), wp = RD32(m + 8), lp = RD32(m + 12);
    if (!dlg) return 0;
    Wnd *w = wnd_get(hwnd);
    int inside = 0;
    for (Wnd *x = w; x; x = wnd_get(x->parent)) if (x == dlg) { inside = 1; break; }
    if (!inside) return 0;
    if (msg == 0x100) {
        uint32_t code = w ? wnd_send(hwnd, 0x87, wp, m) : 0;   /* WM_GETDLGCODE */
        if (wp == 9 && !(code & 2)) {   /* tab */
            extern uint8_t key_shift(void);
            uint32_t n = dlg_next_tab(dlg, focus_hwnd, 0);
            if (n) wnd_set_focus(n);
            return 1;
        }
        if (wp == 0x0D && !(code & 4) && !(code & 0x80 && 0)) {
            uint32_t def = wnd_send(hdlg, 0x400, 0, 0);
            uint32_t id = (def >> 16) == 0x534B ? (def & 0xFFFF) : 1;
            Wnd *b = NULL; for (Wnd *x = wnd_get(dlg->first_child); x; x = wnd_get(x->next_sib)) if (x->id == id) b = x;
            if (!b || b->enabled) wnd_send(hdlg, 0x111, id, b ? b->hwnd : 0);
            return 1;
        }
        if (wp == 0x1B) {
            Wnd *b = NULL; for (Wnd *x = wnd_get(dlg->first_child); x; x = wnd_get(x->next_sib)) if (x->id == 2) b = x;
            wnd_send(hdlg, 0x111, 2, b ? b->hwnd : 0);
            return 1;
        }
    }
    if (w) {
        if (msg == 0x113 && lp) guest_call(lp, 4, (uint32_t[]){ hwnd, msg, wp, plat_ticks_ms() });
        else wnd_send(hwnd, msg, wp, lp);
        if (msg == 0xF) { Wnd *x = wnd_get(hwnd); if (x) x->has_update = 0; }
    }
    return 1;
}
uint8_t key_shift(void) { return 0; }
HOSTFN(H_USER32_IsDialogMessageA) { c->eax = (uint32_t)dlg_is_message(A(0), A(1)); RET_STD(2); }
HOSTFN(H_USER32_GetNextDlgTabItem) { Wnd *d = wnd_get(A(0)); c->eax = d ? dlg_next_tab(d, A(1), (int)A(2)) : 0; RET_STD(3); }
HOSTFN(H_USER32_GetNextDlgGroupItem) {
    Wnd *d = wnd_get(A(0)); uint32_t r = A(1);
    if (d) {
        Wnd *list[512]; int n = child_list(d, list, 512); int idx = -1;
        for (int i = 0; i < n; i++) if (list[i]->hwnd == A(1)) idx = i;
        if (idx >= 0) {
            int gs = idx; while (gs > 0 && !(list[gs]->style & 0x20000)) gs--;
            int ge = idx + 1; while (ge < n && !(list[ge]->style & 0x20000)) ge++;
            int cnt = ge - gs;
            for (int k = 1; k < cnt; k++) {
                int i = A(2) ? gs + ((idx - gs - k) % cnt + cnt) % cnt : gs + (idx - gs + k) % cnt;
                if (list[i]->visible && list[i]->enabled) { r = list[i]->hwnd; break; }
            }
        }
    }
    c->eax = r; RET_STD(3);
}
static Wnd *dlg_item(uint32_t dlg, uint32_t id) { Wnd *d = wnd_get(dlg); if (!d) return NULL; for (Wnd *x = wnd_get(d->first_child); x; x = wnd_get(x->next_sib)) if (x->id == id) return x; return NULL; }
HOSTFN(H_USER32_CheckDlgButton) { Wnd *b = dlg_item(A(0), A(1)); if (b) wnd_send(b->hwnd, 0xF1, A(2), 0); c->eax = 1; RET_STD(3); }
HOSTFN(H_USER32_IsDlgButtonChecked) { Wnd *b = dlg_item(A(0), A(1)); c->eax = b ? wnd_send(b->hwnd, 0xF0, 0, 0) : 0; RET_STD(2); }
HOSTFN(H_USER32_CheckRadioButton) {
    for (uint32_t id = A(1); id <= A(2); id++) { Wnd *b = dlg_item(A(0), id); if (b) wnd_send(b->hwnd, 0xF1, id == A(3), 0); }
    c->eax = 1; RET_STD(4);
}
HOSTFN(H_USER32_SetDlgItemTextA) { Wnd *b = dlg_item(A(0), A(1)); if (b) wnd_send(b->hwnd, 0x0C, 0, A(2)); c->eax = b != NULL; RET_STD(3); }
HOSTFN(H_USER32_GetDlgItemTextA) { Wnd *b = dlg_item(A(0), A(1)); c->eax = b ? wnd_send(b->hwnd, 0x0D, A(3), A(2)) : 0; if (!b && A(3)) WR8(A(2), 0); RET_STD(4); }
HOSTFN(H_USER32_SetDlgItemInt) {
    Wnd *b = dlg_item(A(0), A(1));
    char t[16]; if (A(3)) snprintf(t, sizeof t, "%d", (int32_t)A(2)); else snprintf(t, sizeof t, "%u", A(2));
    if (b) { uint32_t s = g_strdup(t); wnd_send(b->hwnd, 0x0C, 0, s); g_free(s); }
    c->eax = 1; RET_STD(4);
}
HOSTFN(H_USER32_GetDlgItemInt) {
    Wnd *b = dlg_item(A(0), A(1)); int ok = 0; int32_t v = 0;
    if (b) { uint32_t buf = g_calloc(64); wnd_send(b->hwnd, 0x0D, 64, buf); const char *s = gstr(buf); char *e; long x = strtol(s, &e, 10); ok = e != s; v = (int32_t)x; g_free(buf); }
    if (A(2)) WR32(A(2), (uint32_t)ok);
    c->eax = (uint32_t)v; RET_STD(4);
}
HOSTFN(H_USER32_SendDlgItemMessageA) { Wnd *b = dlg_item(A(0), A(1)); c->eax = b ? wnd_send(b->hwnd, A(2), A(3), A(4)) : 0; RET_STD(5); }
HOSTFN(H_USER32_MapDialogRect) { Rc r = grect(A(1)); dlu(&r.l, &r.t); dlu(&r.r, &r.b); prect(A(1), r); c->eax = 1; RET_STD(2); }
HOSTFN(H_USER32_GetDialogBaseUnits) { c->eax = 8 | (16 << 16); RET_STD(0); }

/* ================================================================ MDI */
HOSTFN(H_mdiclient_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    switch (msg) {
    case 0x01: { uint32_t ccs = RD32(lp); if (ccs) { w->mdi_frame = w->parent; *(uint32_t *)(w->extra + 200) = RD32(ccs + 4); } break; }
    case 0x14: { DC *d = dc_get(wp); if (d) dc_fill_rect(d, rc_make(-10000, -10000, 10000, 10000), sys_color_index(12)); r = 1; break; }
    case 0x220: {   /* WM_MDICREATE */
        uint32_t mcs = lp;
        uint32_t style = RD32(mcs + 28) | 0x40000000u | 0x04000000u | 0xC00000u | 0x80000u | 0x40000u | 0x30000u;
        int32_t x = (int32_t)RD32(mcs + 12), y = (int32_t)RD32(mcs + 16), cx = (int32_t)RD32(mcs + 20), cy = (int32_t)RD32(mcs + 24);
        extern uint32_t create_window_ex_raw(uint32_t exstyle, uint32_t clsp, uint32_t namep, uint32_t style, int32_t x, int32_t y, int32_t cx, int32_t cy, uint32_t parent, uint32_t menu, uint32_t hinst, uint32_t param);
        uint32_t visible = style & 0x10000000u;
        r = create_window_ex_raw(0x40, RD32(mcs), RD32(mcs + 4), (style & ~0x10000000u), x, y, cx, cy, hwnd, 0, RD32(mcs + 8), mcs);
        Wnd *ch = wnd_get(r);
        if (ch) {
            wnd_show(ch, (style & 0x01000000u) ? 3 : 5);
            (void)visible;
            wnd_send(hwnd, 0x222, r, 0);
        }
        break;
    }
    case 0x221: { Wnd *ch = wnd_get(wp); if (ch) { if (w->mdi_active == wp) w->mdi_active = 0; wnd_destroy(wp); }
        /* activate next */
        for (Wnd *x = wnd_get(w->first_child); x; x = wnd_get(x->next_sib)) if (x->visible) { wnd_send(hwnd, 0x222, x->hwnd, 0); break; }
        break; }
    case 0x222: {   /* WM_MDIACTIVATE */
        uint32_t old = w->mdi_active;
        Wnd *nw = wnd_get(wp);
        if (!nw) break;
        extern void wnd_bring_top(Wnd *w);
        wnd_bring_top(nw);
        { extern void layout_on_mdiactivate(uint32_t); layout_on_mdiactivate(wp); }
        if (old == wp) { wnd_set_focus(wp); break; }
        w->mdi_active = wp;
        if (wnd_get(old)) { wnd_send(old, 0x86, 0, 0); wnd_send(old, 0x222, old, wp); wnd_nc_dirty(wnd_get(old)); }
        wnd_send(wp, 0x86, 1, 0);
        wnd_send(wp, 0x222, old, wp);
        if (wnd_get(wp)) { wnd_nc_dirty(wnd_get(wp)); wnd_set_focus(wp); }
        desktop_dirty();
        break;
    }
    case 0x223: { Wnd *ch = wnd_get(wp); if (ch) wnd_show(ch, 9); break; }
    case 0x224: {   /* WM_MDINEXT */
        Wnd *list[64]; int n = 0;
        for (Wnd *x = wnd_get(w->first_child); x && n < 64; x = wnd_get(x->next_sib)) if (x->visible) list[n++] = x;
        if (n > 1) wnd_send(hwnd, 0x222, lp ? list[1]->hwnd : list[n - 1]->hwnd, 0);
        break;
    }
    case 0x225: { Wnd *ch = wnd_get(wp); if (ch) wnd_show(ch, 3); break; }
    case 0x226: case 0x227: case 0x228: {   /* tile / cascade / arrange */
        int k = 0;
        Wnd *list[64]; int n = 0;
        for (Wnd *x = wnd_get(w->first_child); x && n < 64; x = wnd_get(x->next_sib)) if (x->visible && !x->minimized) list[n++] = x;
        int W = w->client.r - w->client.l, H = w->client.b - w->client.t;
        for (int i = n - 1; i >= 0; i--, k++) {
            if (msg == 0x227) wnd_set_pos(list[i], k * 20, k * 20, W * 2 / 3, H * 2 / 3, 4);
            else if (msg == 0x226) { int cols = n > 3 ? 2 : 1, rows = (n + cols - 1) / cols; wnd_set_pos(list[i], (k % cols) * W / cols, (k / cols) * H / rows, W / cols, H / rows, 4); }
        }
        break;
    }
    case 0x229: { if (lp) { Wnd *a = wnd_get(w->mdi_active); WR32(lp, a && a->maximized); } r = wnd_get(w->mdi_active) ? w->mdi_active : 0; break; }
    case 0x230: { Wnd *fr = wnd_get(w->parent); r = fr ? fr->menu : 0; if (fr && wp) { fr->menu = wp; wnd_calc_client(fr); wnd_nc_dirty(fr); } break; }
    case 0x234: { Wnd *fr = wnd_get(w->parent); r = fr ? fr->menu : 0; break; }
    case 0x05: {
        /* keep maximised children filling the client */
        for (Wnd *x = wnd_get(w->first_child); x; x = wnd_get(x->next_sib)) if (x->maximized) { x->maximized = 0; wnd_show(x, 3); }
        r = def_window_proc(hwnd, msg, wp, lp);
        break;
    }
    case 0x07: { Wnd *a = wnd_get(w->mdi_active); if (a) wnd_set_focus(a->hwnd); break; }
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}
HOSTFN(H_USER32_DefFrameProcA) {
    uint32_t hwnd = A(0), mdi = A(1), msg = A(2), wp = A(3), lp = A(4);
    uint32_t r = 0;
    Wnd *mc = wnd_get(mdi);
    switch (msg) {
    case 0x111: {
        uint32_t first = mc ? *(uint32_t *)(mc->extra + 200) : 0;
        uint32_t id = wp & 0xFFFF;
        if (mc && first && id >= first && id < first + 64) {
            int k = (int)(id - first);
            Wnd *list[64]; int n = 0;
            for (Wnd *x = wnd_get(mc->first_child); x && n < 64; x = wnd_get(x->next_sib)) list[n++] = x;
            if (k < n) wnd_send(mdi, 0x222, list[n - 1 - k]->hwnd, 0);
        } else r = def_window_proc(hwnd, msg, wp, lp);
        break;
    }
    case 0x05: if (mc) { Wnd *fw = wnd_get(hwnd); if (fw) wnd_set_pos(mc, 0, 0, fw->client.r - fw->client.l, fw->client.b - fw->client.t, 4); } break;
    case 0x07: if (mc) wnd_set_focus(mdi); break;
    case 0x0C: r = def_window_proc(hwnd, msg, wp, lp); break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(5);
}
HOSTFN(H_USER32_DefMDIChildProcA) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    Wnd *mc = w ? wnd_get(w->parent) : NULL;
    switch (msg) {
    case 0x112: {
        uint32_t sc = wp & 0xFFF0;
        if (sc == 0xF030 && w) wnd_show(w, 3);
        else if (sc == 0xF120 && w) wnd_show(w, 9);
        else if (sc == 0xF020 && w) wnd_show(w, 6);
        else if (sc == 0xF060) wnd_send(hwnd, 0x10, 0, 0);
        else if (sc == 0xF040 && mc) wnd_send(mc->hwnd, 0x224, hwnd, 0);
        else r = def_window_proc(hwnd, msg, wp, lp);
        break;
    }
    case 0x10: if (mc) wnd_send(mc->hwnd, 0x221, hwnd, 0); break;
    case 0x07: if (mc && mc->mdi_active != hwnd) wnd_send(mc->hwnd, 0x222, hwnd, 0); break;
    case 0x22: if (mc && mc->mdi_active != hwnd) wnd_send(mc->hwnd, 0x222, hwnd, 0); break;   /* WM_CHILDACTIVATE */
    case 0x21: { if (mc && mc->mdi_active != hwnd) wnd_send(mc->hwnd, 0x222, hwnd, 0); r = 1; break; }
    case 0x05: r = def_window_proc(hwnd, msg, wp, lp); break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}
HOSTFN(H_USER32_TranslateMDISysAccel) { c->eax = 0; RET_STD(2); }

/* ================================================================ registration */
void ctl_register_builtin(void) {
    WndClass *k;
    k = class_register("Button", host_fn_addr(H_button_proc), 8, 0, 0, 1);
    k = class_register("Static", host_fn_addr(H_static_proc), 0, 0, 0, 1);
    k = class_register("Edit", host_fn_addr(H_edit_proc), 8, 0, 0, 1);
    k = class_register("ListBox", host_fn_addr(H_listbox_proc), 8, 0, 0, 1);
    k = class_register("ComboLBox", host_fn_addr(H_listbox_proc), 0, 0, 0, 1);
    k = class_register("ComboBox", host_fn_addr(H_combo_proc), 8, 0, 0, 1);
    k = class_register("ScrollBar", host_fn_addr(H_scrollbar_proc), 8, 0, 0, 1);
    k = class_register("MDIClient", host_fn_addr(H_mdiclient_proc), 0, 0, 0, 1);
    k = class_register("#32770", host_fn_addr(H_dialog_proc), 8, 30, 0, 1);
    (void)k;
    class_find("Button")->builtin = 2;   /* hit-test transparency for group boxes */
}
