/* COMCTL32 list view (SysListView32) and tree view (SysTreeView32). */
#include "w.h"
#include <string.h>

#define A(n) ARG(n)
extern int draw_text(DC *d, const char *s, int n, Rc *r, uint32_t fmt, int calc_only);
extern WndClass *class_register(const char *name, uint32_t wndproc, uint32_t style, uint32_t wnd_extra, uint32_t bg, int builtin);
extern uint32_t begin_paint(uint32_t, uint32_t);
extern void end_paint(uint32_t, uint32_t);
extern void wnd_nc_dirty(Wnd *w);
extern void wnd_set_pos(Wnd *w, int x, int y, int cx, int cy, int flags);
/* image list access (w_comctl.c) */
typedef struct { int used; int cx, cy, n, cap, masked; Surf *img, *mask; uint32_t bk; } IListX;

static Rc crc(Wnd *w) { return rc_make(0, 0, w->client.r - w->client.l, w->client.b - w->client.t); }
static Font *wfont(Wnd *w) { GObj *f = gdi_get_type(w->font ? w->font : gdi_stock(17), GO_FONT); return f && f->font ? f->font : font_default(); }
static void il_draw_h(uint32_t himl, int i, DC *d, int x, int y) {
    if (!himl || i < 0) return;
    extern void H_IL_Draw(CPU *);
    CPU *cc = &cur_thread->cpu; uint32_t sp = cc->esp;
    cc->esp -= 28; WR32(cc->esp + 4, himl); WR32(cc->esp + 8, (uint32_t)i); WR32(cc->esp + 12, d->handle); WR32(cc->esp + 16, (uint32_t)x); WR32(cc->esp + 20, (uint32_t)y); WR32(cc->esp + 24, 1);
    H_IL_Draw(cc); cc->esp = sp;
}
static void il_size(uint32_t himl, int *cx, int *cy) {
    *cx = *cy = 0; if (!himl) return;
    IListX *l = (IListX *)0; (void)l;
    extern void H_IL_GetImageInfo(CPU *);
    uint32_t info = g_calloc(32);
    CPU *cc = &cur_thread->cpu; uint32_t sp = cc->esp; uint32_t eax = cc->eax;
    cc->esp -= 16; WR32(cc->esp + 4, himl); WR32(cc->esp + 8, 0); WR32(cc->esp + 12, info);
    H_IL_GetImageInfo(cc); if (cc->eax) { Rc r = grect(info + 16); *cx = r.r - r.l; *cy = r.b - r.t; }
    cc->esp = sp; cc->eax = eax; g_free(info);
}
static uint32_t notify(Wnd *w, uint32_t nm) { Wnd *p = wnd_get(w->parent); return p ? wnd_send(p->hwnd, 0x4E, w->id, nm) : 0; }

/* ================================================================ list view */
typedef struct { char *text[16]; uint32_t state, lparam; int32_t image; int cb_text; } LvItem;
typedef struct { char *text; int cx, fmt; } LvCol;
typedef struct { LvItem *it; int n, cap; LvCol col[16]; int ncol; uint32_t il_small, il_large, il_state; int top; uint32_t bk, tx, txbk; int focus; int anchor; } LvState;
static LvState *lvs(Wnd *w) { if (!w->ctl) { LvState *s = calloc(1, sizeof *s); s->bk = 0xFFFFFF; s->tx = 0; s->txbk = 0xFFFFFF; s->focus = -1; w->ctl = s; } return w->ctl; }
static int lv_view(Wnd *w) { return w->style & 3; }
static int lv_rowh(Wnd *w) {
    LvState *s = lvs(w); int h = wfont(w)->height + 2;
    int cx, cy; il_size(s->il_small, &cx, &cy); if (cy + 1 > h) h = cy + 1;
    if (lv_view(w) == 0) { il_size(s->il_large, &cx, &cy); h = (cy ? cy : 32) + wfont(w)->height + 8; }
    return h;
}
static int lv_header_h(Wnd *w) { return (lv_view(w) == 1 && !(w->style & 0x4000)) ? wfont(w)->height + 6 : 0; }
static int lv_rows_visible(Wnd *w) { int h = (w->client.b - w->client.t) - lv_header_h(w); int r = h / lv_rowh(w); return r > 0 ? r : 1; }
static int lv_cols_icon(Wnd *w) { int cw = 75; int n = (w->client.r - w->client.l) / cw; return n > 0 ? n : 1; }
static void lv_update_scroll(Wnd *w) {
    LvState *s = lvs(w);
    int per = lv_view(w) == 0 ? lv_cols_icon(w) : 1;
    int rows = (s->n + per - 1) / per;
    w->scroll[1].min = 0; w->scroll[1].max = rows > 0 ? rows - 1 : 0; w->scroll[1].page = lv_rows_visible(w); w->scroll[1].pos = s->top;
    int need = rows > lv_rows_visible(w);
    int had = (w->style & 0x200000u) != 0;
    if (need != had) { if (need) w->style |= 0x200000u; else { w->style &= ~0x200000u; s->top = 0; } wnd_set_pos(w, 0, 0, 0, 0, 1 | 2 | 4 | 0x20); }
    wnd_nc_dirty(w);
}
static const char *lv_text(Wnd *w, int i, int sub, char *buf, int bufsz) {
    LvState *s = lvs(w); LvItem *it = &s->it[i];
    if (sub < 16 && it->text[sub] && it->text[sub] != (char *)1) return it->text[sub];
    if (sub < 16 && it->text[sub] == (char *)1) {
        /* LPSTR_TEXTCALLBACK: ask the parent */
        uint32_t nm = g_calloc(12 + 48);
        uint32_t tb = g_calloc((uint32_t)bufsz);
        WR32(nm, w->hwnd); WR32(nm + 4, w->id); WR32(nm + 8, (uint32_t)-150);
        WR32(nm + 12, 1); WR32(nm + 16, (uint32_t)i); WR32(nm + 20, (uint32_t)sub); WR32(nm + 32, tb); WR32(nm + 36, (uint32_t)bufsz); WR32(nm + 44, it->lparam);
        notify(w, nm);
        uint32_t p = RD32(nm + 32);
        snprintf(buf, bufsz, "%s", gstr(p));
        g_free(tb); g_free(nm);
        return buf;
    }
    return "";
}
static void lv_paint(Wnd *w, DC *d) {
    LvState *s = lvs(w);
    Rc cr = crc(w);
    d->font = w->font ? w->font : gdi_stock(17);
    dc_fill_rect(d, cr, rgb_to_index(s->bk));
    d->bk_mode = 1;
    int hh = lv_header_h(w), rh = lv_rowh(w);
    char buf[260];
    if (lv_view(w) == 1) {
        if (hh) {
            int x = 0;
            for (int k = 0; k < s->ncol; k++) {
                Rc r = rc_make(x, 0, x + s->col[k].cx, hh);
                dc_fill_rect(d, r, sys_color_index(15)); dc_edge(d, r, 1, 1);
                d->text_color = sys_color(18);
                Rc tr = rc_make(r.l + 4, r.t, r.r - 4, r.b);
                draw_text(d, s->col[k].text ? s->col[k].text : "", -1, &tr, 0x24 | 0x800 | ((s->col[k].fmt & 3) == 1 ? 2 : (s->col[k].fmt & 3) == 2 ? 1 : 0), 0);
                x += s->col[k].cx;
            }
            if (x < cr.r) { Rc r = rc_make(x, 0, cr.r, hh); dc_fill_rect(d, r, sys_color_index(15)); dc_edge(d, r, 1, 1); }
        }
        int y = hh;
        for (int i = s->top; i < s->n && y < cr.b; i++, y += rh) {
            LvItem *it = &s->it[i];
            int sel = (it->state & 2) && (w->style & 8 || focus_hwnd == w->hwnd || 1);
            int x = 0;
            int ix = 0, iy = 0; il_size(s->il_small, &ix, &iy);
            for (int k = 0; k < (s->ncol ? s->ncol : 1); k++) {
                int cw = s->ncol ? s->col[k].cx : cr.r;
                Rc r = rc_make(x, y, x + cw, y + rh);
                int tx = r.l + 2;
                if (k == 0 && s->il_small && it->image >= 0) { il_draw_h(s->il_small, it->image, d, r.l + 2, r.t + (rh - iy) / 2); tx += ix + 2; }
                const char *t = lv_text(w, i, k, buf, sizeof buf);
                Rc tr = rc_make(tx, r.t, r.r - 2, r.b);
                if (sel && (k == 0 || (w->style & 0x20) == 0)) { if (k == 0) { Rc calc = tr; draw_text(d, t, -1, &calc, 0x420, 1); dc_fill_rect(d, rc_make(tr.l - 1, r.t, calc.r + 2 < tr.r ? calc.r + 2 : tr.r, r.b), sys_color_index(13)); } }
                d->text_color = (sel && k == 0) ? sys_color(14) : s->tx;
                draw_text(d, t, -1, &tr, 0x24 | 0x800 | (s->ncol && (s->col[k].fmt & 3) == 1 ? 2 : s->ncol && (s->col[k].fmt & 3) == 2 ? 1 : 0), 0);
                x += cw;
            }
        }
    } else if (lv_view(w) == 0) {
        int per = lv_cols_icon(w), cw = cr.r / per;
        int ix = 0, iy = 0; il_size(s->il_large, &ix, &iy);
        for (int i = s->top * per; i < s->n; i++) {
            int row = i / per - s->top, col = i % per;
            int x = col * cw, y = row * rh;
            if (y > cr.b) break;
            LvItem *it = &s->it[i];
            if (s->il_large && it->image >= 0) il_draw_h(s->il_large, it->image, d, x + (cw - ix) / 2, y + 2);
            const char *t = lv_text(w, i, 0, buf, sizeof buf);
            Rc tr = rc_make(x + 1, y + iy + 4, x + cw - 1, y + rh);
            if (it->state & 2) dc_fill_rect(d, tr, sys_color_index(13));
            d->text_color = (it->state & 2) ? sys_color(14) : s->tx;
            draw_text(d, t, -1, &tr, 0x1 | 0x10 | 0x800, 0);
        }
    } else {
        int y = 0;
        for (int i = s->top; i < s->n && y < cr.b; i++, y += rh) {
            LvItem *it = &s->it[i];
            int ix = 0, iy = 0; il_size(s->il_small, &ix, &iy);
            int tx = 2;
            if (s->il_small && it->image >= 0) { il_draw_h(s->il_small, it->image, d, 2, y + (rh - iy) / 2); tx += ix + 2; }
            const char *t = lv_text(w, i, 0, buf, sizeof buf);
            Rc tr = rc_make(tx, y, cr.r - 2, y + rh);
            if (it->state & 2) dc_fill_rect(d, tr, sys_color_index(13));
            d->text_color = (it->state & 2) ? sys_color(14) : s->tx;
            draw_text(d, t, -1, &tr, 0x24 | 0x800, 0);
        }
    }
}
static int lv_hit(Wnd *w, int x, int y) {
    LvState *s = lvs(w);
    int hh = lv_header_h(w), rh = lv_rowh(w);
    if (y < hh) return -1;
    if (lv_view(w) == 0) { int per = lv_cols_icon(w), cw = (w->client.r - w->client.l) / per; int i = (s->top + y / rh) * per + x / cw; return i < s->n ? i : -1; }
    int i = s->top + (y - hh) / rh;
    return (i >= 0 && i < s->n) ? i : -1;
}
static void lv_send_changed(Wnd *w, int i, uint32_t olds, uint32_t news) {
    LvState *s = lvs(w);
    uint32_t nm = g_calloc(44);
    WR32(nm, w->hwnd); WR32(nm + 4, w->id); WR32(nm + 8, (uint32_t)-101);
    WR32(nm + 12, (uint32_t)i); WR32(nm + 20, news); WR32(nm + 24, olds); WR32(nm + 28, 8); WR32(nm + 40, i >= 0 && i < s->n ? s->it[i].lparam : 0);
    notify(w, nm); g_free(nm);
}
static void lv_set_state(Wnd *w, int i, uint32_t state, uint32_t mask) {
    LvState *s = lvs(w);
    if (i < 0) { for (int k = 0; k < s->n; k++) lv_set_state(w, k, state, mask); return; }
    if (i >= s->n) return;
    uint32_t old = s->it[i].state;
    uint32_t nw = (old & ~mask) | (state & mask);
    if ((nw & 2) && (w->style & 4)) for (int k = 0; k < s->n; k++) if (k != i && (s->it[k].state & 2)) { uint32_t o = s->it[k].state; s->it[k].state &= ~2u; lv_send_changed(w, k, o, s->it[k].state); }
    if (nw == old) return;
    s->it[i].state = nw;
    if (nw & 1) s->focus = i;
    wnd_invalidate(w, NULL, 1);
    lv_send_changed(w, i, old, nw);
}
static void lv_fill_item(Wnd *w, int i, uint32_t li) {
    LvState *s = lvs(w); LvItem *it = &s->it[i];
    uint32_t mask = RD32(li); int sub = (int)RD32(li + 8);
    if (mask & 1) {
        uint32_t p = RD32(li + 20);
        if (sub >= 0 && sub < 16) { if (it->text[sub] != (char *)1) free(it->text[sub]); it->text[sub] = p == 0xFFFFFFFFu ? (char *)1 : strdup(gstr(p)); }
    }
    if (mask & 2) it->image = (int32_t)RD32(li + 28);
    if (mask & 4) it->lparam = RD32(li + 32);
    if (mask & 8) { uint32_t sm = RD32(li + 16); it->state = (it->state & ~sm) | (RD32(li + 12) & sm); }
}
static int lv_cmp_text(Wnd *w, int a, uint32_t li) { LvState *s = lvs(w); const char *x = s->it[a].text[0] && s->it[a].text[0] != (char *)1 ? s->it[a].text[0] : ""; return strcasecmp(x, gstr(RD32(li + 20))); }
HOSTFN(H_listview_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    LvState *s = lvs(w);
    char buf[260];
    switch (msg) {
    case 0x0F: { uint32_t ps = g_calloc(64); uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc); if (d) lv_paint(w, d); end_paint(hwnd, ps); g_free(ps); break; }
    case 0x14: r = 1; break;
    case 0x1000: r = s->bk; break;
    case 0x1001: s->bk = lp == 0xFF000000u ? 0xFFFFFF : lp; wnd_invalidate(w, NULL, 1); r = 1; break;
    case 0x1002: r = wp == 1 ? s->il_small : wp == 2 ? s->il_state : s->il_large; break;
    case 0x1003: if (wp == 1) { r = s->il_small; s->il_small = lp; } else if (wp == 2) { r = s->il_state; s->il_state = lp; } else { r = s->il_large; s->il_large = lp; } wnd_invalidate(w, NULL, 1); break;
    case 0x1004: r = (uint32_t)s->n; break;
    case 0x1005: {   /* LVM_GETITEMA */
        int i = (int32_t)RD32(lp + 4), sub = (int32_t)RD32(lp + 8); uint32_t mask = RD32(lp);
        if (i < 0 || i >= s->n) { r = 0; break; }
        LvItem *it = &s->it[i];
        if (mask & 1) { const char *t = lv_text(w, i, sub, buf, sizeof buf); gstrcpy(RD32(lp + 20), t, RD32(lp + 24)); }
        if (mask & 2) WR32(lp + 28, (uint32_t)it->image);
        if (mask & 4) WR32(lp + 32, it->lparam);
        if (mask & 8) WR32(lp + 12, it->state & RD32(lp + 16));
        r = 1; break;
    }
    case 0x1006: { int i = (int32_t)RD32(lp + 4); if (i >= 0 && i < s->n) { uint32_t old = s->it[i].state; lv_fill_item(w, i, lp); if (old != s->it[i].state) lv_send_changed(w, i, old, s->it[i].state); wnd_invalidate(w, NULL, 1); r = 1; } break; }
    case 0x1007: {   /* LVM_INSERTITEMA */
        int i = (int32_t)RD32(lp + 4);
        if (i < 0 || i > s->n) i = s->n;
        if ((w->style & 0x30) && (RD32(lp) & 1)) {
            int asc = (w->style & 0x10) != 0; i = s->n;
            for (int k = 0; k < s->n; k++) { int cmp = lv_cmp_text(w, k, lp); if (asc ? cmp > 0 : cmp < 0) { i = k; break; } }
        }
        if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 32; s->it = realloc(s->it, s->cap * sizeof(LvItem)); }
        memmove(&s->it[i + 1], &s->it[i], (s->n - i) * sizeof(LvItem));
        memset(&s->it[i], 0, sizeof(LvItem)); s->it[i].image = -1;
        s->n++;
        uint32_t sub = RD32(lp + 8); WR32(lp + 8, 0);
        lv_fill_item(w, i, lp);
        WR32(lp + 8, sub);
        if (s->focus >= i) s->focus++;
        lv_update_scroll(w); wnd_invalidate(w, NULL, 1);
        r = (uint32_t)i; break;
    }
    case 0x1008: {
        int i = (int)wp; if (i < 0 || i >= s->n) break;
        uint32_t nm = g_calloc(44); WR32(nm, hwnd); WR32(nm + 4, w->id); WR32(nm + 8, (uint32_t)-103); WR32(nm + 12, (uint32_t)i); WR32(nm + 40, s->it[i].lparam); notify(w, nm); g_free(nm);
        for (int k = 0; k < 16; k++) if (s->it[i].text[k] != (char *)1) free(s->it[i].text[k]);
        memmove(&s->it[i], &s->it[i + 1], (s->n - i - 1) * sizeof(LvItem)); s->n--;
        if (s->focus == i) s->focus = -1; else if (s->focus > i) s->focus--;
        if (s->top >= s->n && s->top > 0) s->top = s->n - 1 > 0 ? s->n - 1 : 0;
        lv_update_scroll(w); wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x1009: {
        uint32_t nm = g_calloc(44); WR32(nm, hwnd); WR32(nm + 4, w->id); WR32(nm + 8, (uint32_t)-104); WR32(nm + 12, (uint32_t)-1);
        uint32_t skip = notify(w, nm);
        if (!skip) for (int i = 0; i < s->n; i++) { WR32(nm + 8, (uint32_t)-103); WR32(nm + 12, (uint32_t)i); WR32(nm + 40, s->it[i].lparam); notify(w, nm); }
        g_free(nm);
        for (int i = 0; i < s->n; i++) for (int k = 0; k < 16; k++) if (s->it[i].text[k] != (char *)1) free(s->it[i].text[k]);
        s->n = 0; s->top = 0; s->focus = -1; lv_update_scroll(w); wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x100A: r = 0; break;
    case 0x100B: r = 1; break;
    case 0x100C: {   /* LVM_GETNEXTITEM (start, flags) */
        int start = (int32_t)wp; uint32_t fl = lp & 0xFFFF;
        r = (uint32_t)-1;
        for (int i = start + 1; i < s->n; i++) {
            if ((fl & 2) && !(s->it[i].state & 2)) continue;
            if ((fl & 1) && !(s->it[i].state & 1)) continue;
            if (fl & 0x300) { }
            r = (uint32_t)i; break;
        }
        break;
    }
    case 0x100D: {   /* LVM_FINDITEMA */
        uint32_t fl = RD32(lp); r = (uint32_t)-1;
        for (int i = (int32_t)wp + 1; i < s->n; i++) {
            if ((fl & 1) && s->it[i].lparam == RD32(lp + 8)) { r = (uint32_t)i; break; }
            if ((fl & 2) && s->it[i].text[0] && s->it[i].text[0] != (char *)1 && !strcasecmp(s->it[i].text[0], gstr(RD32(lp + 4)))) { r = (uint32_t)i; break; }
            if ((fl & 8) && s->it[i].text[0] && s->it[i].text[0] != (char *)1 && !strncasecmp(s->it[i].text[0], gstr(RD32(lp + 4)), strlen(gstr(RD32(lp + 4))))) { r = (uint32_t)i; break; }
        }
        break;
    }
    case 0x100E: case 0x1038: {   /* GETITEMRECT / GETSUBITEMRECT */
        int i = (int)wp; if (i < 0 || i >= s->n) break;
        int y = lv_header_h(w) + (i - s->top) * lv_rowh(w);
        int x0 = 0, x1 = w->client.r - w->client.l;
        if (msg == 0x1038) { int sub = (int32_t)RD32(lp + 4); x0 = 0; for (int k = 0; k < sub && k < s->ncol; k++) x0 += s->col[k].cx; x1 = x0 + (sub < s->ncol ? s->col[sub].cx : 0); }
        else if (s->ncol) { x1 = 0; for (int k = 0; k < s->ncol; k++) x1 += s->col[k].cx; }
        prect(lp, rc_make(x0, y, x1, y + lv_rowh(w))); r = 1; break;
    }
    case 0x1010: { int i = (int)wp; WR32(lp, 0); WR32(lp + 4, lv_header_h(w) + (i - s->top) * lv_rowh(w)); r = 1; break; }
    case 0x1011: { Font *f = wfont(w); r = (uint32_t)font_text_width(f, gstr(lp), (int)strlen(gstr(lp))); break; }
    case 0x1012: case 0x1039: {   /* HITTEST */
        int x = (int32_t)RD32(lp), y = (int32_t)RD32(lp + 4);
        int i = lv_hit(w, x, y);
        WR32(lp + 8, i >= 0 ? 4 : 1); WR32(lp + 12, (uint32_t)i);
        if (msg == 0x1039) { int sub = 0, xx = 0; for (int k = 0; k < s->ncol; k++) { if (x >= xx && x < xx + s->col[k].cx) { sub = k; break; } xx += s->col[k].cx; } WR32(lp + 16, (uint32_t)sub); }
        r = (uint32_t)i; break;
    }
    case 0x1013: {   /* ENSUREVISIBLE */
        int i = (int)wp, rows = lv_rows_visible(w), per = lv_view(w) == 0 ? lv_cols_icon(w) : 1;
        int row = i / per;
        if (row < s->top) s->top = row; else if (row >= s->top + rows) s->top = row - rows + 1;
        lv_update_scroll(w); wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x1014: { s->top += (int32_t)lp / lv_rowh(w); if (s->top < 0) s->top = 0; lv_update_scroll(w); wnd_invalidate(w, NULL, 1); r = 1; break; }
    case 0x1015: case 0x102A: case 0x1016: wnd_invalidate(w, NULL, 1); r = 1; break;
    case 0x1019: { int k = (int)wp; if (k < 0 || k >= s->ncol) break; uint32_t m = RD32(lp);
        if (m & 1) WR32(lp + 4, (uint32_t)s->col[k].fmt); if (m & 2) WR32(lp + 8, (uint32_t)s->col[k].cx);
        if (m & 4) gstrcpy(RD32(lp + 12), s->col[k].text ? s->col[k].text : "", RD32(lp + 16)); if (m & 8) WR32(lp + 20, (uint32_t)k);
        r = 1; break; }
    case 0x101A: case 0x101B: {   /* SETCOLUMN / INSERTCOLUMN */
        int k = (int)wp; uint32_t m = RD32(lp);
        if (msg == 0x101B) { if (s->ncol >= 16) break; if (k < 0 || k > s->ncol) k = s->ncol; memmove(&s->col[k + 1], &s->col[k], (s->ncol - k) * sizeof(LvCol)); memset(&s->col[k], 0, sizeof(LvCol)); s->col[k].cx = 50; s->ncol++; r = (uint32_t)k; }
        else { if (k < 0 || k >= s->ncol) break; r = 1; }
        if (m & 1) s->col[k].fmt = (int)RD32(lp + 4);
        if (m & 2) s->col[k].cx = (int)RD32(lp + 8);
        if (m & 4) { free(s->col[k].text); s->col[k].text = strdup(gstr(RD32(lp + 12))); }
        wnd_invalidate(w, NULL, 1); break;
    }
    case 0x101C: { int k = (int)wp; if (k >= 0 && k < s->ncol) { free(s->col[k].text); memmove(&s->col[k], &s->col[k + 1], (s->ncol - k - 1) * sizeof(LvCol)); s->ncol--; r = 1; wnd_invalidate(w, NULL, 1); } break; }
    case 0x101D: { int k = (int)wp; r = (k >= 0 && k < s->ncol) ? (uint32_t)s->col[k].cx : 0; break; }
    case 0x101E: { int k = (int)wp; if (k >= 0 && k < s->ncol) { int cx = (int16_t)(lp & 0xFFFF); if (cx < 0) cx = 100; s->col[k].cx = cx; wnd_invalidate(w, NULL, 1); r = 1; } break; }
    case 0x101F: r = 0; break;
    case 0x1022: prect(lp, crc(w)); r = 1; break;
    case 0x1023: r = s->tx; break;
    case 0x1024: s->tx = lp; wnd_invalidate(w, NULL, 1); r = 1; break;
    case 0x1025: r = s->txbk; break;
    case 0x1026: s->txbk = lp; r = 1; break;
    case 0x1027: r = (uint32_t)s->top; break;
    case 0x1028: r = (uint32_t)lv_rows_visible(w); break;
    case 0x1029: WR32(lp, 0); WR32(lp + 4, 0); r = 1; break;
    case 0x102B: lv_set_state(w, (int32_t)wp, RD32(lp + 12), RD32(lp + 16)); r = 1; break;
    case 0x102C: { int i = (int)wp; r = (i >= 0 && i < s->n) ? (s->it[i].state & lp) : 0; break; }
    case 0x102D: { int i = (int)wp; if (i < 0 || i >= s->n) break; const char *t = lv_text(w, i, (int)RD32(lp + 8), buf, sizeof buf); gstrcpy(RD32(lp + 20), t, RD32(lp + 24)); r = (uint32_t)strlen(t); break; }
    case 0x102E: { int i = (int)wp; if (i < 0 || i >= s->n) break; int sub = (int)RD32(lp + 8); if (sub >= 0 && sub < 16) { if (s->it[i].text[sub] != (char *)1) free(s->it[i].text[sub]); uint32_t p = RD32(lp + 20); s->it[i].text[sub] = p == 0xFFFFFFFFu ? (char *)1 : strdup(gstr(p)); } wnd_invalidate(w, NULL, 1); r = 1; break; }
    case 0x102F: r = 1; break;
    case 0x1030: {   /* LVM_SORTITEMS (lParamSort, pfnCompare) */
        uint32_t fn = lp, ps = wp;
        for (int i = 1; i < s->n; i++) {
            LvItem tmp = s->it[i]; int j = i - 1;
            while (j >= 0 && (int32_t)guest_call(fn, 3, (uint32_t[]){ s->it[j].lparam, tmp.lparam, ps }) > 0) { s->it[j + 1] = s->it[j]; j--; }
            s->it[j + 1] = tmp;
        }
        wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x1032: { int n = 0; for (int i = 0; i < s->n; i++) if (s->it[i].state & 2) n++; r = (uint32_t)n; break; }
    case 0x1033: r = (uint32_t)(75 | (lv_rowh(w) << 16)); break;
    case 0x1036: case 0x1037: r = 0; break;
    case 0x115: {
        int code = wp & 0xFFFF, rows = lv_rows_visible(w);
        if (code == 0) s->top--; else if (code == 1) s->top++; else if (code == 2) s->top -= rows; else if (code == 3) s->top += rows; else if (code == 4 || code == 5) s->top = (int)(wp >> 16);
        int per = lv_view(w) == 0 ? lv_cols_icon(w) : 1;
        int maxtop = (s->n + per - 1) / per - rows; if (s->top > maxtop) s->top = maxtop; if (s->top < 0) s->top = 0;
        lv_update_scroll(w); wnd_invalidate(w, NULL, 1); break;
    }
    case 0x201: case 0x203: case 0x204: {
        wnd_set_focus(hwnd);
        int x = (int16_t)(lp & 0xFFFF), y = (int16_t)(lp >> 16);
        if (y < lv_header_h(w)) {
            int xx = 0;
            for (int k = 0; k < s->ncol; k++) { if (x >= xx && x < xx + s->col[k].cx && msg == 0x201) { uint32_t nm = g_calloc(44); WR32(nm, hwnd); WR32(nm + 4, w->id); WR32(nm + 8, (uint32_t)-108); WR32(nm + 12, (uint32_t)-1); WR32(nm + 16, (uint32_t)k); notify(w, nm); g_free(nm); } xx += s->col[k].cx; }
            break;
        }
        int i = lv_hit(w, x, y);
        if (i >= 0) { if (w->style & 4) lv_set_state(w, i, 3, 3); else { for (int k = 0; k < s->n; k++) if (k != i) lv_set_state(w, k, 0, 3); lv_set_state(w, i, 3, 3); } }
        uint32_t nm = g_calloc(44); WR32(nm, hwnd); WR32(nm + 4, w->id); WR32(nm + 8, msg == 0x203 ? (uint32_t)-3 : msg == 0x204 ? (uint32_t)-5 : (uint32_t)-2); WR32(nm + 12, (uint32_t)i); WR32(nm + 32, (uint32_t)x); WR32(nm + 36, (uint32_t)y);
        notify(w, nm); g_free(nm);
        break;
    }
    case 0x100: {
        int i = s->focus;
        if (wp == 0x26) i--; else if (wp == 0x28) i++; else if (wp == 0x24) i = 0; else if (wp == 0x23) i = s->n - 1; else { r = def_window_proc(hwnd, msg, wp, lp); break; }
        if (i < 0) i = 0; if (i >= s->n) i = s->n - 1;
        if (i >= 0) { for (int k = 0; k < s->n; k++) if (k != i) lv_set_state(w, k, 0, 3); lv_set_state(w, i, 3, 3); SendMessageLV: { int rows = lv_rows_visible(w); if (i < s->top) s->top = i; else if (i >= s->top + rows) s->top = i - rows + 1; lv_update_scroll(w); } }
        break;
    }
    case 0x87: r = 1 | 4; break;
    case 0x05: lv_update_scroll(w); r = def_window_proc(hwnd, msg, wp, lp); break;
    case 0x30: w->font = wp; if (lp) wnd_invalidate(w, NULL, 1); break;
    case 0x31: r = w->font; break;
    case 0x07: case 0x08: wnd_invalidate(w, NULL, 0); break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ tree view */
typedef struct TvItem { char *text; int cb; uint32_t state, lparam; int32_t image, simage; int children; uint32_t parent, first, next; int used; } TvItem;
typedef struct { TvItem *it; int n, cap; uint32_t root_first; uint32_t sel; uint32_t il; int top; int indent; } TvState;
#define TVH(i) (0x00800000u + (uint32_t)(i) * 4)
#define TVI(h) ((int)(((h) - 0x00800000u) / 4))
static TvState *tvs(Wnd *w) { if (!w->ctl) { TvState *s = calloc(1, sizeof *s); s->indent = 19; w->ctl = s; } return w->ctl; }
static TvItem *tv_item(TvState *s, uint32_t h) { int i = TVI(h); return (h >= 0x00800000u && i >= 0 && i < s->n && s->it[i].used) ? &s->it[i] : NULL; }
static uint32_t *tv_first_slot(TvState *s, uint32_t parent) { TvItem *p = tv_item(s, parent); return p ? &p->first : &s->root_first; }
static int tv_visible_list(Wnd *w, uint32_t *out, int *depth, int max) {
    TvState *s = tvs(w); int n = 0;
    uint32_t stack[64]; int dstack[64]; int sp = 0;
    uint32_t h = s->root_first; int d = 0;
    while (h || sp) {
        if (!h) { h = stack[--sp]; d = dstack[sp]; continue; }
        TvItem *it = tv_item(s, h);
        if (!it) break;
        if (n < max) { out[n] = h; depth[n] = d; } n++;
        if ((it->state & 0x20) && it->first && sp < 64) { stack[sp] = it->next; dstack[sp] = d; sp++; h = it->first; d++; }
        else h = it->next;
    }
    return n < max ? n : max;
}
static int tv_rowh(Wnd *w) { TvState *s = tvs(w); int h = wfont(w)->height + 3; int cx, cy; il_size(s->il, &cx, &cy); if (cy + 1 > h) h = cy + 1; return h; }
static void tv_notify(Wnd *w, int32_t code, uint32_t hold, uint32_t hnew, uint32_t action) {
    TvState *s = tvs(w);
    uint32_t nm = g_calloc(104);
    WR32(nm, w->hwnd); WR32(nm + 4, w->id); WR32(nm + 8, (uint32_t)code); WR32(nm + 12, action);
    TvItem *o = tv_item(s, hold), *n = tv_item(s, hnew);
    WR32(nm + 16, 0x2C); WR32(nm + 20, hold); if (o) { WR32(nm + 24, o->state); WR32(nm + 52, o->lparam); }
    WR32(nm + 56, 0x2C); WR32(nm + 60, hnew); if (n) { WR32(nm + 64, n->state); WR32(nm + 92, n->lparam); }
    notify(w, nm); g_free(nm);
}
static void tv_paint(Wnd *w, DC *d) {
    TvState *s = tvs(w);
    Rc cr = crc(w);
    d->font = w->font ? w->font : gdi_stock(17);
    dc_fill_rect(d, cr, sys_color_index(5));
    d->bk_mode = 1;
    uint32_t list[1024]; int depth[1024];
    int n = tv_visible_list(w, list, depth, 1024);
    int rh = tv_rowh(w);
    int ix, iy; il_size(s->il, &ix, &iy);
    for (int k = s->top; k < n; k++) {
        int y = (k - s->top) * rh; if (y > cr.b) break;
        TvItem *it = tv_item(s, list[k]);
        int x = depth[k] * s->indent + ((w->style & 4) ? s->indent : 2);
        if ((w->style & 1) && (it->first || it->children)) {
            int bx = x - s->indent + 5, by = y + rh / 2 - 4;
            dc_fill_rect(d, rc_make(bx, by, bx + 9, by + 9), sys_color_index(5)); dc_frame_rect(d, rc_make(bx, by, bx + 9, by + 9), sys_color_index(16));
            dc_fill_rect(d, rc_make(bx + 2, by + 4, bx + 7, by + 5), sys_color_index(8));
            if (!(it->state & 0x20)) dc_fill_rect(d, rc_make(bx + 4, by + 2, bx + 5, by + 7), sys_color_index(8));
        }
        if (s->il && it->image >= 0) { il_draw_h(s->il, list[k] == s->sel ? it->simage : it->image, d, x, y + (rh - iy) / 2); x += ix + 2; }
        char buf[260]; const char *t = it->text ? it->text : "";
        if (it->cb) {
            uint32_t nm = g_calloc(12 + 40); uint32_t tb = g_calloc(260);
            WR32(nm, w->hwnd); WR32(nm + 4, w->id); WR32(nm + 8, (uint32_t)-403);
            WR32(nm + 12, 1); WR32(nm + 16, list[k]); WR32(nm + 28, tb); WR32(nm + 32, 260); WR32(nm + 48, it->lparam);
            notify(w, nm); snprintf(buf, sizeof buf, "%s", gstr(RD32(nm + 28))); t = buf; g_free(tb); g_free(nm);
        }
        Rc tr = rc_make(x, y, cr.r, y + rh);
        Rc calc = tr; draw_text(d, t, -1, &calc, 0x420, 1);
        int sel = list[k] == s->sel;
        if (sel) dc_fill_rect(d, rc_make(x - 1, y, calc.r + 2, y + rh), sys_color_index(13));
        d->text_color = sel ? sys_color(14) : sys_color(8);
        draw_text(d, t, -1, &tr, 0x24 | 0x800, 0);
    }
}
static void tv_select(Wnd *w, uint32_t h) {
    TvState *s = tvs(w);
    if (h == s->sel) return;
    uint32_t old = s->sel;
    tv_notify(w, -401, old, h, 1);
    s->sel = h;
    wnd_invalidate(w, NULL, 1);
    tv_notify(w, -402, old, h, 1);
}
static void tv_expand(Wnd *w, uint32_t h, uint32_t code) {
    TvState *s = tvs(w); TvItem *it = tv_item(s, h);
    if (!it) return;
    int expand = (code & 3) == 2 ? 1 : (code & 3) == 1 ? 0 : !(it->state & 0x20);
    if (expand == !!(it->state & 0x20)) return;
    tv_notify(w, -405, 0, h, expand ? 2 : 1);
    if (expand) it->state |= 0x20; else it->state &= ~0x20u;
    tv_notify(w, -406, 0, h, expand ? 2 : 1);
    wnd_invalidate(w, NULL, 1);
}
static void tv_delete(TvState *s, uint32_t h, Wnd *w) {
    TvItem *it = tv_item(s, h); if (!it) return;
    while (it->first) tv_delete(s, it->first, w);
    tv_notify(w, -409, h, 0, 0);
    uint32_t *slot = tv_first_slot(s, it->parent);
    while (*slot && *slot != h) slot = &tv_item(s, *slot)->next;
    if (*slot == h) *slot = it->next;
    free(it->text); it->used = 0;
    if (s->sel == h) s->sel = 0;
}
HOSTFN(H_treeview_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    TvState *s = tvs(w);
    switch (msg) {
    case 0x0F: { uint32_t ps = g_calloc(64); uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc); if (d) tv_paint(w, d); end_paint(hwnd, ps); g_free(ps); break; }
    case 0x14: r = 1; break;
    case 0x1100: {   /* TVM_INSERTITEMA */
        uint32_t parent = RD32(lp), after = RD32(lp + 4), ti = lp + 8;
        if (parent == 0xFFFF0000u) parent = 0;
        if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 64; s->it = realloc(s->it, s->cap * sizeof(TvItem)); }
        int idx = s->n++;
        TvItem *it = &s->it[idx]; memset(it, 0, sizeof *it); it->used = 1; it->parent = parent; it->image = it->simage = -1;
        uint32_t m = RD32(ti);
        if (m & 1) { uint32_t p = RD32(ti + 16); if (p == 0xFFFFFFFFu) it->cb = 1; else it->text = strdup(gstr(p)); }
        if (m & 2) it->image = (int32_t)RD32(ti + 24);
        if (m & 0x20) it->simage = (int32_t)RD32(ti + 28);
        if (m & 0x40) it->children = (int)RD32(ti + 32);
        if (m & 4) it->lparam = RD32(ti + 36);
        if (m & 8) it->state = RD32(ti + 8) & RD32(ti + 12);
        uint32_t h = TVH(idx);
        uint32_t *slot = tv_first_slot(s, parent);
        if (after == 0xFFFF0001u) { it->next = *slot; *slot = h; }
        else if (after == 0xFFFF0003u && it->text) {
            while (*slot && tv_item(s, *slot)->text && strcasecmp(tv_item(s, *slot)->text, it->text) < 0) slot = &tv_item(s, *slot)->next;
            it->next = *slot; *slot = h;
        } else if (after != 0xFFFF0002u && tv_item(s, after)) { TvItem *a = tv_item(s, after); it->next = a->next; a->next = h; }
        else { while (*slot) slot = &tv_item(s, *slot)->next; *slot = h; }
        wnd_invalidate(w, NULL, 1);
        r = h; break;
    }
    case 0x1101: if (wp == 0 || wp == 0xFFFF0000u) { while (s->root_first) tv_delete(s, s->root_first, w); } else tv_delete(s, wp, w); wnd_invalidate(w, NULL, 1); r = 1; break;
    case 0x1102: tv_expand(w, lp, wp); r = 1; break;
    case 0x1104: {   /* TVM_GETITEMRECT */
        uint32_t h = RD32(lp); uint32_t list[1024]; int depth[1024]; int n = tv_visible_list(w, list, depth, 1024);
        for (int k = 0; k < n; k++) if (list[k] == h) { int y = (k - s->top) * tv_rowh(w); int x = wp ? depth[k] * s->indent + ((w->style & 4) ? s->indent : 2) : 0; prect(lp, rc_make(x, y, wp ? x + 100 : w->client.r - w->client.l, y + tv_rowh(w))); r = 1; break; }
        break;
    }
    case 0x1105: { int n = 0; for (int i = 0; i < s->n; i++) n += s->it[i].used; r = (uint32_t)n; break; }
    case 0x1106: r = (uint32_t)s->indent; break;
    case 0x1107: s->indent = (int)wp; wnd_invalidate(w, NULL, 1); break;
    case 0x1108: r = s->il; break;
    case 0x1109: r = s->il; s->il = lp; wnd_invalidate(w, NULL, 1); break;
    case 0x110A: {   /* TVM_GETNEXTITEM */
        TvItem *it = tv_item(s, lp);
        switch (wp) {
        case 0: r = s->root_first; break;
        case 1: r = it ? it->next : 0; break;
        case 2: if (it) { uint32_t x = *tv_first_slot(s, it->parent), prev = 0; while (x && x != lp) { prev = x; x = tv_item(s, x)->next; } r = prev; } break;
        case 3: r = it ? it->parent : 0; break;
        case 4: r = it ? it->first : (lp == 0 ? s->root_first : 0); break;
        case 5: { uint32_t list[1024]; int depth[1024]; int n = tv_visible_list(w, list, depth, 1024); r = s->top < n ? list[s->top] : 0; break; }
        case 6: case 7: { uint32_t list[1024]; int depth[1024]; int n = tv_visible_list(w, list, depth, 1024); for (int k = 0; k < n; k++) if (list[k] == lp) { int j = wp == 6 ? k + 1 : k - 1; r = (j >= 0 && j < n) ? list[j] : 0; break; } break; }
        case 9: r = s->sel; break;
        default: r = 0;
        }
        break;
    }
    case 0x110B: if ((wp & 0xF) == 9) tv_select(w, lp); r = 1; break;
    case 0x110C: {   /* TVM_GETITEMA */
        TvItem *it = tv_item(s, RD32(lp + 4)); if (!it) break;
        uint32_t m = RD32(lp);
        if (m & 1) gstrcpy(RD32(lp + 16), it->text ? it->text : "", RD32(lp + 20));
        if (m & 2) WR32(lp + 24, (uint32_t)it->image); if (m & 0x20) WR32(lp + 28, (uint32_t)it->simage);
        if (m & 0x40) WR32(lp + 32, (uint32_t)(it->first ? 1 : it->children)); if (m & 4) WR32(lp + 36, it->lparam);
        if (m & 8) WR32(lp + 8, it->state | (RD32(lp + 4) == s->sel ? 2 : 0));
        r = 1; break;
    }
    case 0x110D: {   /* TVM_SETITEMA */
        TvItem *it = tv_item(s, RD32(lp + 4)); if (!it) break;
        uint32_t m = RD32(lp);
        if (m & 1) { free(it->text); uint32_t p = RD32(lp + 16); it->cb = p == 0xFFFFFFFFu; it->text = it->cb ? NULL : strdup(gstr(p)); }
        if (m & 2) it->image = (int32_t)RD32(lp + 24); if (m & 0x20) it->simage = (int32_t)RD32(lp + 28);
        if (m & 0x40) it->children = (int)RD32(lp + 32); if (m & 4) it->lparam = RD32(lp + 36);
        if (m & 8) { uint32_t sm = RD32(lp + 12); it->state = (it->state & ~sm) | (RD32(lp + 8) & sm); }
        wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x1110: r = (uint32_t)((w->client.b - w->client.t) / tv_rowh(w)); break;
    case 0x1111: {   /* TVM_HITTEST */
        int x = (int32_t)RD32(lp), y = (int32_t)RD32(lp + 4); (void)x;
        uint32_t list[1024]; int depth[1024]; int n = tv_visible_list(w, list, depth, 1024);
        int k = s->top + y / tv_rowh(w);
        r = (k >= 0 && k < n) ? list[k] : 0;
        WR32(lp + 8, r ? 4 : 1); WR32(lp + 12, r); break;
    }
    case 0x1113: case 0x1115: r = 1; break;
    case 0x1114: {
        TvItem *it = tv_item(s, lp); if (!it) break;
        for (uint32_t p = it->parent; p; p = tv_item(s, p)->parent) tv_item(s, p)->state |= 0x20;
        uint32_t list[1024]; int depth[1024]; int n = tv_visible_list(w, list, depth, 1024); int rows = (w->client.b - w->client.t) / tv_rowh(w);
        for (int k = 0; k < n; k++) if (list[k] == lp) { if (k < s->top) s->top = k; else if (k >= s->top + rows) s->top = k - rows + 1; }
        wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x201: case 0x203: {
        wnd_set_focus(hwnd);
        int x = (int16_t)(lp & 0xFFFF), y = (int16_t)(lp >> 16);
        uint32_t list[1024]; int depth[1024]; int n = tv_visible_list(w, list, depth, 1024);
        int k = s->top + y / tv_rowh(w);
        if (k >= 0 && k < n) {
            int bx = depth[k] * s->indent + ((w->style & 4) ? 0 : -s->indent);
            if (x >= bx && x < bx + s->indent && (tv_item(s, list[k])->first || tv_item(s, list[k])->children)) tv_expand(w, list[k], 3);   /* children: filled on TVN_ITEMEXPANDING */
            else { tv_select(w, list[k]); if (msg == 0x203) tv_expand(w, list[k], 3); }
        }
        uint32_t nm = g_calloc(12); WR32(nm, hwnd); WR32(nm + 4, w->id); WR32(nm + 8, msg == 0x203 ? (uint32_t)-3 : (uint32_t)-2); notify(w, nm); g_free(nm);
        break;
    }
    case 0x115: {
        int code = wp & 0xFFFF;
        if (code == 0) s->top--; else if (code == 1) s->top++; else if (code == 2) s->top -= 10; else if (code == 3) s->top += 10; else if (code == 4 || code == 5) s->top = (int)(wp >> 16);
        if (s->top < 0) s->top = 0; wnd_invalidate(w, NULL, 1); break;
    }
    case 0x87: r = 1 | 4; break;
    case 0x30: w->font = wp; if (lp) wnd_invalidate(w, NULL, 1); break;
    case 0x31: r = w->font; break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

void listview_init(void) {
    class_register("SysListView32", host_fn_addr(H_listview_proc), 8, 0, 0, 1);
    class_register("SysTreeView32", host_fn_addr(H_treeview_proc), 8, 0, 0, 1);
}
