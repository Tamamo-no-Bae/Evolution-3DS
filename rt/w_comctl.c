/* COMCTL32 (image lists, toolbar, status bar, tooltips, progress, list/tree views),
 * virtual DLLs for LoadLibrary/GetProcAddress (COMCTL32, COMDLG32, SHELL32). */
#include "w.h"
#include <string.h>

#define A(n) ARG(n)
#define S(n) gstr(ARG(n))

extern int draw_text(DC *d, const char *s, int n, Rc *r, uint32_t fmt, int calc_only);
extern WndClass *class_register(const char *name, uint32_t wndproc, uint32_t style, uint32_t wnd_extra, uint32_t bg, int builtin);
extern uint32_t begin_paint(uint32_t, uint32_t);
extern void end_paint(uint32_t, uint32_t);
extern uint32_t dc_new_mem(void);
extern void wnd_nc_dirty(Wnd *w);

static Rc crc(Wnd *w) { return rc_make(0, 0, w->client.r - w->client.l, w->client.b - w->client.t); }
static void wfont(Wnd *w, DC *d) { if (w->font) d->font = w->font; else d->font = gdi_stock(17); }
static uint32_t send_notify(Wnd *w, uint32_t code, uint32_t extra_size, uint32_t *nm_out) {
    uint32_t nm = g_calloc(12 + extra_size);
    WR32(nm, w->hwnd); WR32(nm + 4, w->id); WR32(nm + 8, code);
    if (nm_out) { *nm_out = nm; return 0; }
    Wnd *p = wnd_get(w->parent);
    uint32_t r = p ? wnd_send(p->hwnd, 0x4E, w->id, nm) : 0;
    g_free(nm);
    return r;
}

/* ================================================================ image lists */
typedef struct { int used; int cx, cy, n, cap, masked; Surf *img, *mask; uint32_t bk; } IList;
static IList ils[64];
#define HIL_BASE 0x00070000u
static IList *il_get(uint32_t h) { uint32_t i = (h - HIL_BASE) / 4; return (h >= HIL_BASE && i < 64 && ils[i].used) ? &ils[i] : NULL; }
static void il_grow(IList *l, int need) {
    if (need <= l->cap) return;
    int nc = need + 8;
    Surf *ni = surf_new(nc * l->cx, l->cy, 0), *nm = surf_new(nc * l->cx, l->cy, 1);
    if (l->img) {
        Rgn all; rgn_set(&all, rc_make(0, 0, ni->w, ni->h));
        blit(ni, 0, 0, l->img->w, l->img->h, l->img, 0, 0, 0xCC0020, &all, 0, 0, NULL);
        blit(nm, 0, 0, l->mask->w, l->mask->h, l->mask, 0, 0, 0xCC0020, &all, 0, 0, NULL);
        surf_free(l->img); surf_free(l->mask);
    }
    l->img = ni; l->mask = nm; l->cap = nc;
}
static int il_add(IList *l, Surf *bm, int key_mode, uint8_t key, Surf *mask) {
    if (!bm) return -1;
    int k = bm->w / (l->cx ? l->cx : 1); if (k < 1) k = 1;
    int first = l->n;
    il_grow(l, l->n + k);
    for (int i = 0; i < k; i++) {
        int dx = (l->n + i) * l->cx;
        for (int y = 0; y < l->cy && y < bm->h; y++) for (int x = 0; x < l->cx && i * l->cx + x < bm->w; x++) {
            uint8_t v = bm->pix[y * bm->pitch + i * l->cx + x];
            l->img->pix[y * l->img->pitch + dx + x] = v;
            int transp = key_mode ? v == key : (mask ? mask->pix[y * mask->pitch + i * l->cx + x] != 0 : 0);
            l->mask->pix[y * l->mask->pitch + dx + x] = (uint8_t)transp;
        }
    }
    l->n += k;
    return first;
}
static void il_draw(IList *l, int i, DC *d, int x, int y, uint32_t style) {
    if (!l || i < 0 || i >= l->n || !d->surf) return;
    Rgn g = d->vis;
    for (int yy = 0; yy < l->cy; yy++) for (int xx = 0; xx < l->cx; xx++) {
        int sx = x + xx + d->ox, sy = y + yy + d->oy;
        int in = 0; for (int k = 0; k < g.n; k++) if (rc_in(&g.r[k], sx, sy)) { in = 1; break; }
        if (!in || sx < 0 || sy < 0 || sx >= d->surf->w || sy >= d->surf->h) continue;
        int transp = l->masked && l->mask->pix[yy * l->mask->pitch + i * l->cx + xx];
        if (transp && !(style & 0x10)) { if (l->bk != 0xFFFFFFFFu && !(style & 1)) d->surf->pix[sy * d->surf->pitch + sx] = rgb_to_index(l->bk); continue; }
        uint8_t v = (style & 0x10) ? (transp ? 255 : 0) : l->img->pix[yy * l->img->pitch + i * l->cx + xx];
        if (style & 4) v = ((sx + sy) & 1) ? sys_color_index(13) : v;   /* ILD_SELECTED: dither */
        d->surf->pix[sy * d->surf->pitch + sx] = v;
    }
    desktop_dirty();
}
HOSTFN(H_IL_Create) {
    for (int i = 0; i < 64; i++) if (!ils[i].used) {
        IList *l = &ils[i]; memset(l, 0, sizeof *l);
        l->used = 1; l->cx = (int)A(0); l->cy = (int)A(1); l->masked = (A(2) & 1) != 0; l->bk = 0xFFFFFFFFu;
        il_grow(l, (int)A(3) > 0 ? (int)A(3) : 4);
        c->eax = HIL_BASE + i * 4; RET_STD(5); return;
    }
    c->eax = 0; RET_STD(5);
}
HOSTFN(H_IL_Destroy) { IList *l = il_get(A(0)); if (l) { surf_free(l->img); surf_free(l->mask); l->used = 0; } c->eax = 1; RET_STD(1); }
HOSTFN(H_IL_GetImageCount) { IList *l = il_get(A(0)); c->eax = l ? (uint32_t)l->n : 0; RET_STD(1); }
HOSTFN(H_IL_Add) {
    IList *l = il_get(A(0)); GObj *b = gdi_get_type(A(1), GO_BITMAP), *m = gdi_get_type(A(2), GO_BITMAP);
    c->eax = (l && b) ? (uint32_t)il_add(l, b->surf, 0, 0, m ? m->surf : NULL) : (uint32_t)-1; RET_STD(3);
}
HOSTFN(H_IL_AddMasked) {
    IList *l = il_get(A(0)); GObj *b = gdi_get_type(A(1), GO_BITMAP);
    c->eax = (l && b) ? (uint32_t)il_add(l, b->surf, 1, rgb_to_index(A(2)), NULL) : (uint32_t)-1; RET_STD(3);
}
HOSTFN(H_IL_Replace) {
    IList *l = il_get(A(0)); int i = (int32_t)A(1); GObj *b = gdi_get_type(A(2), GO_BITMAP);
    if (l && b && i >= 0 && i < l->n) { int n = l->n; l->n = i; il_add(l, b->surf, 0, 0, NULL); l->n = n; }
    c->eax = 1; RET_STD(4);
}
HOSTFN(H_IL_Remove) {
    IList *l = il_get(A(0)); int i = (int32_t)A(1);
    if (l) { if (i < 0) l->n = 0; else if (i < l->n) {
        for (int k = i; k < l->n - 1; k++) for (int y = 0; y < l->cy; y++) {
            memcpy(l->img->pix + y * l->img->pitch + k * l->cx, l->img->pix + y * l->img->pitch + (k + 1) * l->cx, l->cx);
            memcpy(l->mask->pix + y * l->mask->pitch + k * l->cx, l->mask->pix + y * l->mask->pitch + (k + 1) * l->cx, l->cx);
        }
        l->n--; } }
    c->eax = 1; RET_STD(2);
}
HOSTFN(H_IL_ReplaceIcon) { c->eax = (uint32_t)-1; RET_STD(3); }
HOSTFN(H_IL_GetIcon) { c->eax = 0; RET_STD(3); }
HOSTFN(H_IL_SetBkColor) { IList *l = il_get(A(0)); uint32_t o = l ? l->bk : 0; if (l) l->bk = A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_IL_GetBkColor) { IList *l = il_get(A(0)); c->eax = l ? l->bk : 0xFFFFFFFFu; RET_STD(1); }
HOSTFN(H_IL_GetImageInfo) {
    IList *l = il_get(A(0)); int i = (int32_t)A(1); uint32_t p = A(2);
    if (!l || i < 0 || i >= l->n) { c->eax = 0; RET_STD(3); return; }
    WR32(p, 0); WR32(p + 4, 0); WR32(p + 8, 0); WR32(p + 12, 0); prect(p + 16, rc_make(i * l->cx, 0, (i + 1) * l->cx, l->cy));
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_IL_SetOverlayImage) { c->eax = 1; RET_STD(3); }
HOSTFN(H_IL_Draw) { IList *l = il_get(A(0)); DC *d = dc_get(A(2)); if (l && d) il_draw(l, (int32_t)A(1), d, (int32_t)A(3) - d->win_ox + d->vp_ox, (int32_t)A(4) - d->win_oy + d->vp_oy, A(5)); c->eax = 1; RET_STD(6); }
HOSTFN(H_IL_LoadImageA) {
    /* (hi, name, cx, cGrow, crMask, uType, uFlags): bitmap resource only */
    extern void gdi_bitmap_from_dib(uint32_t *out, uint32_t bmi, uint32_t bits, int w, int h);
    uint32_t sz; uint32_t p = res_find(A(0), A(1), 2, &sz);
    if (!p) { c->eax = 0; RET_STD(7); return; }
    uint32_t hs = RD32(p); int w = (int32_t)RD32(p + 4), h = (int32_t)RD32(p + 8), bpp = RD16(p + 14);
    int nc = (int)RD32(p + 32); if (!nc && bpp <= 8) nc = 1 << bpp;
    uint32_t hb; gdi_bitmap_from_dib(&hb, p, p + hs + 4 * (bpp <= 8 ? nc : 0), w, h < 0 ? -h : h);
    int cx = (int)A(2) ? (int)A(2) : (h < 0 ? -h : h);
    uint32_t hl = 0;
    for (int i = 0; i < 64; i++) if (!ils[i].used) { IList *l = &ils[i]; memset(l, 0, sizeof *l); l->used = 1; l->cx = cx; l->cy = h < 0 ? -h : h; l->masked = A(4) != 0xFFFFFFFFu; l->bk = 0xFFFFFFFFu; hl = HIL_BASE + i * 4; break; }
    IList *l = il_get(hl);
    if (l) il_add(l, gdi_get(hb)->surf, l->masked, l->masked ? rgb_to_index(A(4)) : 0, NULL);
    gdi_delete(hb);
    c->eax = hl; RET_STD(7);
}
HOSTFN(H_IL_Merge) { c->eax = 0; RET_STD(6); }
HOSTFN(H_IL_Read) { c->eax = 0; RET_STD(1); }
HOSTFN(H_IL_Write) { c->eax = 0; RET_STD(2); }
HOSTFN(H_IL_BeginDrag) { c->eax = 0; RET_STD(4); }
HOSTFN(H_IL_EndDrag) { RET_STD(0); }
HOSTFN(H_IL_DragEnter) { c->eax = 1; RET_STD(3); }
HOSTFN(H_IL_DragLeave) { c->eax = 1; RET_STD(1); }
HOSTFN(H_IL_DragMove) { c->eax = 1; RET_STD(2); }
HOSTFN(H_IL_DragShowNolock) { c->eax = 1; RET_STD(1); }
HOSTFN(H_IL_SetDragCursorImage) { c->eax = 1; RET_STD(4); }
HOSTFN(H_IL_GetDragImage) { c->eax = 0; RET_STD(2); }
HOSTFN(H_InitCommonControls) { RET_STD(0); }
HOSTFN(H_InitCommonControlsEx) { c->eax = 1; RET_STD(1); }
HOSTFN(H_CreateMappedBitmap) { c->eax = 0; RET_STD(5); }
HOSTFN(H_MakeDragList) { c->eax = 0; RET_STD(1); }
HOSTFN(H_LBItemFromPt) { c->eax = (uint32_t)-1; RET_STD(4); }
HOSTFN(H_PropertySheetA) { rt_log("PropertySheet not supported"); c->eax = (uint32_t)-1; RET_STD(1); }
HOSTFN(H_CreatePropertySheetPageA) { c->eax = 0; RET_STD(1); }
HOSTFN(H_DestroyPropertySheetPage) { c->eax = 1; RET_STD(1); }

/* ================================================================ toolbar */
typedef struct { int32_t bmp, cmd; uint8_t state, style; uint32_t data, str; } TbBtn;
typedef struct { TbBtn *b; int n, cap; int bw, bh, bmw, bmh; uint32_t images; int nimg; uint32_t tips; uint32_t notify; int hot, pressed; } TbState;
static TbState *tbs(Wnd *w) {
    if (!w->ctl) { TbState *t = calloc(1, sizeof *t); t->bw = 23; t->bh = 22; t->bmw = 16; t->bmh = 15; t->hot = t->pressed = -1; w->ctl = t; }
    return w->ctl;
}
static Rc tb_rect(Wnd *w, int i) {
    TbState *t = tbs(w);
    int x = 0;
    for (int k = 0; k < i; k++) x += (t->b[k].style & 1) ? 8 : t->bw;
    return rc_make(x, 2, x + ((t->b[i].style & 1) ? 8 : t->bw), 2 + t->bh);
}
static void tb_paint(Wnd *w, DC *d) {
    TbState *t = tbs(w);
    dc_fill_rect(d, crc(w), sys_color_index(15));
    IList *il = il_get(t->images);
    for (int i = 0; i < t->n; i++) {
        TbBtn *b = &t->b[i];
        if (b->state & 8) continue;   /* hidden */
        Rc r = tb_rect(w, i);
        if (b->style & 1) { dc_fill_rect(d, rc_make(r.l + 3, r.t, r.l + 4, r.b), sys_color_index(16)); dc_fill_rect(d, rc_make(r.l + 4, r.t, r.l + 5, r.b), sys_color_index(20)); continue; }
        int down = (b->state & 1) || (b->state & 2) || t->pressed == i;   /* checked / pressed */
        if (down) dc_edge(d, r, 0, 1); else dc_edge(d, r, 1, 1);
        int bx = r.l + (r.r - r.l - t->bmw) / 2 + down, by = r.t + (r.b - r.t - t->bmh) / 2 + down;
        if (il) il_draw(il, b->bmp, d, bx, by, (b->state & 4) ? 0 : 0);
        if (!(b->state & 4)) {   /* disabled: hatch over */
            for (int y = r.t + 2; y < r.b - 2; y++) for (int x = r.l + 2; x < r.r - 2; x++) if ((x + y) & 1) dc_fill_rect(d, rc_make(x, y, x + 1, y + 1), sys_color_index(15));
        }
    }
}
static int tb_index(TbState *t, uint32_t cmd) { for (int i = 0; i < t->n; i++) if ((uint32_t)t->b[i].cmd == cmd) return i; return -1; }
HOSTFN(H_toolbar_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    TbState *t = tbs(w);
    switch (msg) {
    case 0x01: t->notify = w->parent; break;
    case 0x0F: { uint32_t ps = g_calloc(64); uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc); if (d) tb_paint(w, d); end_paint(hwnd, ps); g_free(ps); break; }
    case 0x14: r = 1; break;
    case 0x41E: break;                                                     /* TB_BUTTONSTRUCTSIZE */
    case 0x420: t->bmw = (int)(lp & 0xFFFF); t->bmh = (int)(lp >> 16); r = 1; break;   /* TB_SETBITMAPSIZE */
    case 0x41F: t->bw = (int)(lp & 0xFFFF); t->bh = (int)(lp >> 16); r = 1; break;     /* TB_SETBUTTONSIZE */
    case 0x413: {   /* TB_ADDBITMAP (n, TBADDBITMAP*) */
        uint32_t hinst = RD32(lp), id = RD32(lp + 4);
        uint32_t hb = id;
        if (hinst) { extern void H_USER32_LoadBitmapA(CPU *); CPU *cc = &cur_thread->cpu; uint32_t sp = cc->esp; cc->esp -= 12; WR32(cc->esp + 4, hinst); WR32(cc->esp + 8, id); H_USER32_LoadBitmapA(cc); hb = cc->eax; cc->esp = sp; }
        GObj *b = gdi_get_type(hb, GO_BITMAP);
        if (!t->images) { CPU *cc = &cur_thread->cpu; uint32_t sp = cc->esp; cc->esp -= 24; WR32(cc->esp + 4, t->bmw); WR32(cc->esp + 8, t->bmh); WR32(cc->esp + 12, 1); WR32(cc->esp + 16, 4); WR32(cc->esp + 20, 4); H_IL_Create(cc); t->images = cc->eax; cc->esp = sp; }
        IList *il = il_get(t->images);
        r = (il && b) ? (uint32_t)il_add(il, b->surf, 1, rgb_to_index(0xC0C0C0), NULL) : (uint32_t)-1;
        break;
    }
    case 0x42B: { IList *il = il_get(t->images); r = il ? (uint32_t)il->n : 0; break; }   /* TB_GETBITMAPFLAGS-ish */
    case 0x414: case 0x415: {   /* TB_ADDBUTTONS (n, TBBUTTON*), TB_INSERTBUTTON (idx, TBBUTTON*) */
        int n = msg == 0x414 ? (int)wp : 1, at = msg == 0x414 ? t->n : (int)wp;
        if (at < 0 || at > t->n) at = t->n;
        if (t->n + n > t->cap) { t->cap = t->n + n + 8; t->b = realloc(t->b, t->cap * sizeof(TbBtn)); }
        memmove(&t->b[at + n], &t->b[at], (t->n - at) * sizeof(TbBtn));
        for (int i = 0; i < n; i++) {
            uint32_t p = lp + 20 * i; TbBtn *b = &t->b[at + i];
            b->bmp = (int32_t)RD32(p); b->cmd = (int32_t)RD32(p + 4); b->state = RD8(p + 8); b->style = RD8(p + 9); b->data = RD32(p + 12); b->str = RD32(p + 16);
        }
        t->n += n; wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x416: { int i = (int)wp; if (i >= 0 && i < t->n) { memmove(&t->b[i], &t->b[i + 1], (t->n - i - 1) * sizeof(TbBtn)); t->n--; wnd_invalidate(w, NULL, 1); r = 1; } break; }
    case 0x417: { int i = (int)wp; if (i >= 0 && i < t->n) { TbBtn *b = &t->b[i]; WR32(lp, b->bmp); WR32(lp + 4, b->cmd); WR8(lp + 8, b->state); WR8(lp + 9, b->style); WR32(lp + 12, b->data); WR32(lp + 16, b->str); r = 1; } break; }
    case 0x418: r = (uint32_t)t->n; break;
    case 0x419: r = (uint32_t)tb_index(t, wp); break;
    case 0x41D: { int i = (int)wp; if (i >= 0 && i < t->n) { prect(lp, tb_rect(w, i)); r = 1; } break; }   /* TB_GETITEMRECT */
    case 0x411: { int i = tb_index(t, wp); if (i >= 0) { t->b[i].state = (uint8_t)lp; wnd_invalidate(w, NULL, 1); r = 1; } break; }  /* TB_SETSTATE */
    case 0x412: { int i = tb_index(t, wp); r = i >= 0 ? t->b[i].state : (uint32_t)-1; break; }
    case 0x401: { int i = tb_index(t, wp); if (i >= 0) { if (lp & 0xFFFF) t->b[i].state |= 4; else t->b[i].state &= ~4; wnd_invalidate(w, NULL, 1); r = 1; } break; }  /* TB_ENABLEBUTTON */
    case 0x402: { int i = tb_index(t, wp); if (i >= 0) { if (lp & 0xFFFF) t->b[i].state |= 1; else t->b[i].state &= ~1; wnd_invalidate(w, NULL, 1); r = 1; } break; }  /* TB_CHECKBUTTON */
    case 0x403: { int i = tb_index(t, wp); if (i >= 0) { if (lp & 0xFFFF) t->b[i].state |= 2; else t->b[i].state &= ~2; wnd_invalidate(w, NULL, 1); r = 1; } break; }  /* TB_PRESSBUTTON */
    case 0x404: { int i = tb_index(t, wp); if (i >= 0) { if (lp & 0xFFFF) t->b[i].state |= 8; else t->b[i].state &= ~8; wnd_invalidate(w, NULL, 1); r = 1; } break; }  /* TB_HIDEBUTTON */
    case 0x409: { int i = tb_index(t, wp); r = i >= 0 ? (t->b[i].state & 4) != 0 : 0; break; }
    case 0x40A: { int i = tb_index(t, wp); r = i >= 0 ? (t->b[i].state & 1) != 0 : 0; break; }
    case 0x40B: { int i = tb_index(t, wp); r = i >= 0 ? (t->b[i].state & 2) != 0 : 0; break; }
    case 0x421: case 0x422: r = 1; break;                                       /* TB_AUTOSIZE / TB_SETBUTTONWIDTH */
    case 0x423: r = t->tips; break;                                             /* TB_GETTOOLTIPS */
    case 0x424: t->tips = wp; break;
    case 0x425: t->notify = wp; break;                                          /* TB_SETPARENT */
    case 0x427: break;                                                          /* TB_SETROWS */
    case 0x428: r = 1; break;
    case 0x42B + 0x10: break;
    case 0x433: r = (uint32_t)(t->bw | (t->bh << 16)); break;                   /* TB_GETBUTTONSIZE */
    case 0x42C: { int i = tb_index(t, wp); if (i >= 0) { t->b[i].bmp = (int32_t)lp; wnd_invalidate(w, NULL, 1); r = 1; } break; }  /* TB_CHANGEBITMAP */
    case 0x201: case 0x203: {
        int x = (int16_t)(lp & 0xFFFF), y = (int16_t)(lp >> 16);
        for (int i = 0; i < t->n; i++) { Rc br = tb_rect(w, i); if (rc_in(&br, x, y) && !(t->b[i].style & 1) && (t->b[i].state & 4)) { t->pressed = i; capture_hwnd = hwnd; wnd_invalidate(w, NULL, 0); break; } }
        break;
    }
    case 0x202: {
        int x = (int16_t)(lp & 0xFFFF), y = (int16_t)(lp >> 16);
        int i = t->pressed;
        t->pressed = -1; if (capture_hwnd == hwnd) capture_hwnd = 0;
        wnd_invalidate(w, NULL, 0);
        if (i >= 0 && i < t->n) { Rc br = tb_rect(w, i); if (rc_in(&br, x, y)) {
            if (t->b[i].style & 2) { if (t->b[i].style & 4) { /* group */ for (int k = 0; k < t->n; k++) if ((t->b[k].style & 6) == 6) t->b[k].state &= ~1; t->b[i].state |= 1; } else t->b[i].state ^= 1; }
            uint32_t to = t->notify ? t->notify : w->parent;
            wnd_post(to, 0x111, (uint32_t)t->b[i].cmd & 0xFFFF, hwnd);
        } }
        break;
    }
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ status bar */
typedef struct { int nparts; int32_t right[32]; char *text[32]; uint32_t flags[32]; int simple; char *stext; int minh; } SbarState;
static SbarState *sbar(Wnd *w) { if (!w->ctl) { SbarState *s = calloc(1, sizeof *s); s->nparts = 1; s->right[0] = -1; w->ctl = s; } return w->ctl; }
static Rc sbar_part(Wnd *w, int i) {
    SbarState *s = sbar(w); Rc cr = crc(w);
    int l = i == 0 ? 2 : s->right[i - 1] + 2;
    int r = s->right[i] < 0 ? cr.r - 2 : s->right[i];
    return rc_make(l, 2, r, cr.b);
}
HOSTFN(H_statusbar_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    SbarState *s = sbar(w);
    switch (msg) {
    case 0x0F: {
        uint32_t ps = g_calloc(64); uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc);
        if (d) {
            wfont(w, d);
            dc_fill_rect(d, crc(w), sys_color_index(15));
            d->bk_mode = 1; d->text_color = sys_color(18);
            int n = s->simple ? 1 : s->nparts;
            for (int i = 0; i < n; i++) {
                Rc pr = s->simple ? rc_make(2, 2, crc(w).r - 2, crc(w).b) : sbar_part(w, i);
                uint32_t fl = s->simple ? 0 : s->flags[i];
                if (!(fl & 0x100)) {
                    dc_fill_rect(d, rc_make(pr.l, pr.t, pr.r, pr.t + 1), sys_color_index(16)); dc_fill_rect(d, rc_make(pr.l, pr.t, pr.l + 1, pr.b), sys_color_index(16));
                    dc_fill_rect(d, rc_make(pr.l, pr.b - 1, pr.r, pr.b), sys_color_index(20)); dc_fill_rect(d, rc_make(pr.r - 1, pr.t, pr.r, pr.b), sys_color_index(20));
                }
                const char *t = s->simple ? s->stext : s->text[i];
                if (fl & 0x1000) {   /* owner draw */
                    uint32_t dis = g_calloc(48);
                    WR32(dis + 4, w->id); WR32(dis + 8, (uint32_t)i); WR32(dis + 20, hwnd); WR32(dis + 24, hdc); prect(dis + 28, rc_make(pr.l + 1, pr.t + 1, pr.r - 1, pr.b - 1)); WR32(dis + 44, (uint32_t)(uintptr_t)0);
                    Wnd *p = wnd_get(w->parent); if (p) wnd_send(p->hwnd, 0x2B, w->id, dis);
                    g_free(dis);
                } else if (t) { Rc tr = rc_make(pr.l + 3, pr.t, pr.r - 2, pr.b); draw_text(d, t, -1, &tr, 0x24 | 0x800, 0); }
            }
        }
        end_paint(hwnd, ps); g_free(ps); break;
    }
    case 0x14: r = 1; break;
    case 0x404: {   /* SB_SETPARTS */
        int n = (int)wp; if (n > 32) n = 32; if (n < 1) n = 1;
        s->nparts = n; for (int i = 0; i < n; i++) s->right[i] = (int32_t)RD32(lp + 4 * i);
        wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x406: { int n = (int)wp; for (int i = 0; i < n && i < s->nparts; i++) WR32(lp + 4 * i, s->right[i]); r = (uint32_t)s->nparts; break; }
    case 0x401: {   /* SB_SETTEXTA */
        int i = (int)(wp & 0xFF);
        if (i == 0xFF || s->simple) { free(s->stext); s->stext = strdup(gstr(lp)); }
        else if (i < 32) { free(s->text[i]); s->text[i] = (wp & 0x1000) ? NULL : strdup(lp ? gstr(lp) : ""); s->flags[i] = wp & 0xFF00; }
        wnd_invalidate(w, NULL, 1); r = 1; break;
    }
    case 0x402: { int i = (int)(wp & 0xFF); const char *t = (i < 32 && s->text[i]) ? s->text[i] : ""; if (lp) gstrcpy(lp, t, 512); r = (uint32_t)strlen(t) | (i < 32 ? s->flags[i] << 16 : 0); break; }
    case 0x403: { int i = (int)(wp & 0xFF); const char *t = (i < 32 && s->text[i]) ? s->text[i] : ""; r = (uint32_t)strlen(t) | (i < 32 ? s->flags[i] << 16 : 0); break; }
    case 0x40A: { int i = (int)wp; if (i < s->nparts) { prect(lp, sbar_part(w, i)); r = 1; } break; }  /* SB_GETRECT */
    case 0x407: WR32(lp, 0); WR32(lp + 4, 2); WR32(lp + 8, 2); r = 1; break;   /* SB_GETBORDERS */
    case 0x408: s->minh = (int)wp; break;
    case 0x409: s->simple = wp != 0; wnd_invalidate(w, NULL, 1); break;
    case 0x05: wnd_invalidate(w, NULL, 1); r = 0; break;
    case 0x0C: { free(s->text[0]); s->text[0] = strdup(gstr(lp)); wnd_invalidate(w, NULL, 1); r = 1; break; }
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    c->eax = r; RET_STD(4);
}

/* ================================================================ tooltips (inert) */
HOSTFN(H_tooltip_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    uint32_t r = 0;
    if (msg >= 0x400 && msg < 0x500) r = (msg == 0x404 || msg == 0x432) ? 1 : 0;   /* TTM_ADDTOOL ok */
    else r = def_window_proc(hwnd, msg, wp, lp);
    c->eax = r; RET_STD(4);
}

/* ================================================================ progress */
typedef struct { int lo, hi, pos, step; } PbState;
HOSTFN(H_progress_proc) {
    uint32_t hwnd = A(0), msg = A(1), wp = A(2), lp = A(3);
    Wnd *w = wnd_get(hwnd); uint32_t r = 0;
    if (!w) { c->eax = 0; RET_STD(4); return; }
    if (!w->ctl) { PbState *p = calloc(1, sizeof *p); p->hi = 100; p->step = 10; w->ctl = p; }
    PbState *p = w->ctl;
    switch (msg) {
    case 0x0F: {
        uint32_t ps = g_calloc(64); uint32_t hdc = begin_paint(hwnd, ps); DC *d = dc_get(hdc);
        if (d) {
            Rc cr = crc(w);
            dc_fill_rect(d, cr, sys_color_index(15));
            dc_edge(d, cr, 0, 0);
            int span = p->hi - p->lo; int wv = span > 0 ? (cr.r - 4) * (p->pos - p->lo) / span : 0;
            for (int x = 2; x < 2 + wv; x += 9) dc_fill_rect(d, rc_make(x, 2, (x + 7 < 2 + wv) ? x + 7 : 2 + wv, cr.b - 2), sys_color_index(13));
        }
        end_paint(hwnd, ps); g_free(ps); break;
    }
    case 0x14: r = 1; break;
    case 0x401: r = (uint32_t)(p->lo | (p->hi << 16)); p->lo = (int)(lp & 0xFFFF); p->hi = (int)(lp >> 16); wnd_invalidate(w, NULL, 0); break;
    case 0x406: r = (uint32_t)(p->lo | (p->hi << 16)); p->lo = (int32_t)wp; p->hi = (int32_t)lp; wnd_invalidate(w, NULL, 0); break;
    case 0x402: r = (uint32_t)p->pos; p->pos = (int32_t)wp; wnd_invalidate(w, NULL, 0); break;
    case 0x403: r = (uint32_t)p->pos; p->pos += (int32_t)wp; wnd_invalidate(w, NULL, 0); break;
    case 0x404: r = (uint32_t)p->step; p->step = (int32_t)wp; break;
    case 0x405: r = (uint32_t)p->pos; p->pos += p->step; if (p->pos > p->hi) p->pos = p->lo; wnd_invalidate(w, NULL, 0); break;
    case 0x408: r = (uint32_t)p->pos; break;
    default: r = def_window_proc(hwnd, msg, wp, lp);
    }
    if (p->pos < p->lo) p->pos = p->lo; if (p->pos > p->hi) p->pos = p->hi;
    c->eax = r; RET_STD(4);
}

/* ================================================================ virtual DLLs */
typedef struct { const char *name; RecFn fn; } VExp;
static const VExp comctl_exp[] = {
    {"InitCommonControls", H_InitCommonControls}, {"InitCommonControlsEx", H_InitCommonControlsEx},
    {"ImageList_Create", H_IL_Create}, {"ImageList_Destroy", H_IL_Destroy}, {"ImageList_GetImageCount", H_IL_GetImageCount},
    {"ImageList_Add", H_IL_Add}, {"ImageList_AddMasked", H_IL_AddMasked}, {"ImageList_Replace", H_IL_Replace}, {"ImageList_Remove", H_IL_Remove},
    {"ImageList_ReplaceIcon", H_IL_ReplaceIcon}, {"ImageList_GetIcon", H_IL_GetIcon}, {"ImageList_SetBkColor", H_IL_SetBkColor},
    {"ImageList_GetBkColor", H_IL_GetBkColor}, {"ImageList_GetImageInfo", H_IL_GetImageInfo}, {"ImageList_SetOverlayImage", H_IL_SetOverlayImage},
    {"ImageList_Draw", H_IL_Draw}, {"ImageList_LoadImageA", H_IL_LoadImageA}, {"ImageList_Merge", H_IL_Merge}, {"ImageList_Read", H_IL_Read},
    {"ImageList_Write", H_IL_Write}, {"ImageList_BeginDrag", H_IL_BeginDrag}, {"ImageList_EndDrag", H_IL_EndDrag},
    {"ImageList_DragEnter", H_IL_DragEnter}, {"ImageList_DragLeave", H_IL_DragLeave}, {"ImageList_DragMove", H_IL_DragMove},
    {"ImageList_DragShowNolock", H_IL_DragShowNolock}, {"ImageList_SetDragCursorImage", H_IL_SetDragCursorImage},
    {"ImageList_GetDragImage", H_IL_GetDragImage}, {"CreateMappedBitmap", H_CreateMappedBitmap}, {"MakeDragList", H_MakeDragList},
    {"LBItemFromPt", H_LBItemFromPt}, {"PropertySheetA", H_PropertySheetA}, {"CreatePropertySheetPageA", H_CreatePropertySheetPageA},
    {"DestroyPropertySheetPage", H_DestroyPropertySheetPage}, {NULL, NULL} };
extern const VExp comdlg_exp[], shell_exp[];
static const struct { const char *dll; uint32_t base; const VExp *exp; } vdlls[] = {
    { "COMCTL32", 0xD0000000u, comctl_exp }, { "COMDLG32", 0xD1000000u, comdlg_exp }, { "SHELL32", 0xD2000000u, shell_exp } };
uint32_t vdll_load(const char *name) {
    const char *b = name; for (const char *p = name; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
    for (size_t i = 0; i < sizeof vdlls / sizeof vdlls[0]; i++) if (!strncasecmp(b, vdlls[i].dll, strlen(vdlls[i].dll))) return vdlls[i].base;
    return 0;
}
uint32_t vdll_proc(uint32_t mod, const char *name) {
    for (size_t i = 0; i < sizeof vdlls / sizeof vdlls[0]; i++) if (vdlls[i].base == mod)
        for (const VExp *e = vdlls[i].exp; e->name; e++) if (!strcmp(e->name, name)) return host_fn_addr(e->fn);
    return 0;
}

void comctl_init(void) {
    class_register("ToolbarWindow32", host_fn_addr(H_toolbar_proc), 8, 0, 0, 1);
    class_register("msctls_statusbar32", host_fn_addr(H_statusbar_proc), 8, 0, 0, 1);
    class_register("tooltips_class32", host_fn_addr(H_tooltip_proc), 0, 0, 0, 1);
    class_register("msctls_progress32", host_fn_addr(H_progress_proc), 0, 0, 0, 1);
    extern void listview_init(void); listview_init();
}
