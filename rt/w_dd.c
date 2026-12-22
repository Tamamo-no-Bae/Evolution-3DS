/* DirectDraw (windowed, 8-bit) and DirectSound (software mixer) host implementation. */
#include "w.h"
#include <string.h>

#define A(n) ARG(n)
#define E_NOINTERFACE 0x80004002u
#define DD_OK 0

extern uint32_t dc_new_mem(void);
extern void wnd_abs_origin(Wnd *w, int *x, int *y);

/* ------------------------------------------------------------------ COM helpers */
typedef struct DDObj {
    int kind;              /* 1 dd, 2 surface, 3 palette, 4 clipper, 5 dsound, 6 dsbuffer */
    uint32_t self;         /* guest object address */
    int refs;
    /* surface */
    Surf *surf; int primary; uint32_t clipper, palette; uint32_t ckey_lo, ckey_hi; int has_ckey; uint32_t hdc; uint32_t caps;
    /* palette */
    uint32_t pal[256];
    /* clipper */
    uint32_t hwnd;
    /* sound buffer */
    uint32_t data, size; int bits, chans, rate, freq; int playing, loop; uint64_t pos_fp;  /* play position in frames, 16.16 (64-bit: a 32-bit one wrapped after 65536 frames)*/
    int volume, pan; int primary_buf;
    int *dref;             /* sound data shared by DuplicateSoundBuffer copies: owners count */
} DDObj;
#define MAXDD 512
static DDObj *ddobjs[MAXDD];
static DDObj *dd_of(uint32_t self) {
    if (!self) return NULL;
    uint32_t idx = RD32(self + 4);
    if (idx < MAXDD && ddobjs[idx] && ddobjs[idx]->self == self) return ddobjs[idx];
    return NULL;
}
static uint32_t vt_dd, vt_surf, vt_pal, vt_clip, vt_ds, vt_dsb;
static uint32_t com_new(int kind, uint32_t vt) {
    uint32_t self = g_calloc(16);
    for (uint32_t i = 1; i < MAXDD; i++) if (!ddobjs[i]) {
        DDObj *o = calloc(1, sizeof *o);
        o->kind = kind; o->self = self; o->refs = 1;
        ddobjs[i] = o;
        WR32(self, vt); WR32(self + 4, i);
        return self;
    }
    plat_fatal("too many DirectX objects");
    return 0;
}
static void com_free(DDObj *o) {
    uint32_t idx = RD32(o->self + 4);
    if (o->kind == 2 && o->surf && !o->primary) { g_free(o->surf->gaddr); surf_free(o->surf); }
    if (o->kind == 6 && o->data && (!o->dref || --*o->dref == 0)) { g_free(o->data); free(o->dref); }
    g_free(o->self);
    ddobjs[idx] = NULL;
    free(o);
}
static void unimpl_method(CPU *c, const char *iface, int n, int nargs) {
    char b[64]; snprintf(b, sizeof b, "%s method %d", iface, n);
    host_unimpl(c, b);
    c->eax = 0; RET_STD(nargs);
}
HOSTFN(H_com_AddRef) { DDObj *o = dd_of(A(0)); if (o) o->refs++; c->eax = o ? (uint32_t)o->refs : 0; RET_STD(1); }
HOSTFN(H_com_Release) {
    DDObj *o = dd_of(A(0)); uint32_t r = 0;
    if (o) { r = (uint32_t)--o->refs; if (!o->refs) com_free(o); }
    c->eax = r; RET_STD(1);
}
HOSTFN(H_com_QI) {
    DDObj *o = dd_of(A(0));
    /* only the base interfaces exist; IDirectDrawSurface2/3 share the v1 layout prefix */
    uint32_t g = A(1);
    uint32_t d1 = RD32(g);
    rt_log("QueryInterface(kind %d, {%08X-...})", o ? o->kind : -1, d1);
    if (o && o->kind == 2 && (d1 == 0x57805885 || d1 == 0xDA044E00)) { o->refs++; WR32(A(2), A(0)); c->eax = 0; RET_STD(3); return; }
    WR32(A(2), 0); c->eax = E_NOINTERFACE; RET_STD(3);
}

/* ------------------------------------------------------------------ palette */
static uint32_t primary_palette;
static void pal_apply(DDObj *p) {
    if (rt_verbose) rt_log("DD palette applied: [10]=%06X [100]=%06X [200]=%06X", p->pal[10], p->pal[100], p->pal[200]);
    /* apply to the system palette; keep the 20 static colours like windowed DirectDraw */
    syspal_set(10, 236, p->pal + 10);
}
HOSTFN(H_ddpal_GetCaps) { WR32(A(1), 4 | 0x40); c->eax = 0; RET_STD(2); }
HOSTFN(H_ddpal_GetEntries) {
    DDObj *p = dd_of(A(0)); uint32_t first = A(2), n = A(3), out = A(4);
    for (uint32_t i = 0; p && i < n && first + i < 256; i++) { uint32_t v = p->pal[first + i]; WR8(out + 4 * i, (v >> 16) & 255); WR8(out + 4 * i + 1, (v >> 8) & 255); WR8(out + 4 * i + 2, v & 255); WR8(out + 4 * i + 3, 0); }
    c->eax = 0; RET_STD(5);
}
HOSTFN(H_ddpal_SetEntries) {
    DDObj *p = dd_of(A(0)); uint32_t first = A(2), n = A(3), in = A(4);
    for (uint32_t i = 0; p && i < n && first + i < 256; i++) p->pal[first + i] = (RD8(in + 4 * i) << 16) | (RD8(in + 4 * i + 1) << 8) | RD8(in + 4 * i + 2);
    if (p && p->self == primary_palette) pal_apply(p);
    c->eax = 0; RET_STD(5);
}
HOSTFN(H_ddpal_Initialize) { c->eax = 0; RET_STD(4); }

/* ------------------------------------------------------------------ clipper */
HOSTFN(H_ddclip_GetHWnd) { DDObj *o = dd_of(A(0)); WR32(A(1), o ? o->hwnd : 0); c->eax = 0; RET_STD(2); }
HOSTFN(H_ddclip_SetHWnd) {
    if (rt_verbose) rt_log("Clipper %08X SetHWnd %X", A(0), A(2)); DDObj *o = dd_of(A(0)); if (o) o->hwnd = A(2); c->eax = 0; RET_STD(3); }
HOSTFN(H_ddclip_GetClipList) {
    if (rt_verbose) { DDObj *o0 = dd_of(A(0)); rt_log("GetClipList clipper hwnd %X buf %08X", o0 ? o0->hwnd : 0, A(2)); }
    /* (this, lpRect, lpClipList, lpdwSize): visible client area of the clipper window, screen coords */
    DDObj *o = dd_of(A(0)); Wnd *w = o ? wnd_get(o->hwnd) : NULL;
    Rgn g; g.n = 0;
    if (w) { extern void screen_visible_client(Wnd *w, Rgn *out); screen_visible_client(w, &g); }
    else rgn_set(&g, rc_make(0, 0, screen_w, screen_h));
    if (A(1)) rgn_isect_rc(&g, grect(A(1)));
    uint32_t need = 32 + 16 * (uint32_t)g.n;
    if (!A(2)) { WR32(A(3), need); c->eax = 0; RET_STD(4); return; }
    if (RD32(A(3)) < need) { WR32(A(3), need); c->eax = 0x88760000u + 0x02E4; RET_STD(4); return; }   /* DDERR_REGIONTOOSMALL */
    uint32_t p = A(2);
    WR32(p, 32); WR32(p + 4, 1); WR32(p + 8, (uint32_t)g.n); WR32(p + 12, 16 * (uint32_t)g.n); prect(p + 16, rgn_box(&g));
    for (int i = 0; i < g.n; i++) prect(p + 32 + 16 * i, g.r[i]);
    c->eax = 0; RET_STD(4);
}
HOSTFN(H_ddclip_IsClipListChanged) { WR32(A(1), 0); c->eax = 0; RET_STD(2); }
HOSTFN(H_ddclip_SetClipList) { c->eax = 0; RET_STD(3); }
HOSTFN(H_ddclip_Initialize) { c->eax = 0; RET_STD(3); }

/* ------------------------------------------------------------------ surfaces */
static void fill_desc(DDObj *s, uint32_t d) {
    memset(GPTR(d + 4), 0, 0x6C - 4);
    WR32(d + 4, 1 | 2 | 4 | 8 | 0x1000 | 0x800);
    WR32(d + 8, s->surf->h); WR32(d + 12, s->surf->w); WR32(d + 16, s->surf->pitch);
    WR32(d + 0x24, s->surf->gaddr);
    WR32(d + 0x48, 32); WR32(d + 0x4C, 0x20 | 0x40); WR32(d + 0x54, 8);
    WR32(d + 0x68, s->caps);
}
/* resolve where a primary-surface rect lands: the clipper window's layer surface */
static Surf *primary_target(DDObj *prim, Rc *r, Rgn *clip, int *dx, int *dy) {
    DDObj *cl = dd_of(prim->clipper);
    Wnd *w = cl ? wnd_get(cl->hwnd) : NULL;
    if (!w) { extern Surf *desktop_surf(void); Surf *ds = desktop_surf(); rgn_set(clip, rc_make(0, 0, ds->w, ds->h)); *dx = *dy = 0; desktop_dirty(); return ds; }
    uint32_t hdc = dc_new_window(w->hwnd, 1, NULL);
    DC *d = dc_get(hdc);
    Surf *s = d->surf;
    *clip = d->vis;
    /* screen -> layer surface: layer origin on screen */
    Wnd *L = wnd_layer(w);
    int lx, ly; wnd_abs_origin(L, &lx, &ly);
    *dx = -lx; *dy = -ly;
    dc_release(hdc);
    (void)r;
    desktop_dirty();
    return s;
}
typedef struct { Rc dr; DDObj *src; Rc sr; int colorfill; uint32_t fillcol; int srckey; } BltJob;
static void blt_into(Surf *ds, int ox, int oy, const Rgn *clip, BltJob *j) {
    Rc d2 = rc_off(j->dr, ox, oy);
    if (j->colorfill) {
        for (int i = 0; i < clip->n; i++) {
            Rc x = rc_isect(d2, clip->r[i]); x = rc_isect(x, rc_make(0, 0, ds->w, ds->h));
            for (int y = x.t; y < x.b; y++) memset(ds->pix + (size_t)y * ds->pitch + x.l, (uint8_t)j->fillcol, x.r - x.l);
        }
        return;
    }
    if (!j->src) return;
    Surf *ss = j->src->surf; Rc sr = j->sr;
    int dw = j->dr.r - j->dr.l, dh = j->dr.b - j->dr.t, sw = sr.r - sr.l, sh = sr.b - sr.t;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    uint8_t key = (uint8_t)j->src->ckey_lo;
    for (int i = 0; i < clip->n; i++) {
        Rc x = rc_isect(d2, clip->r[i]); x = rc_isect(x, rc_make(0, 0, ds->w, ds->h));
        for (int y = x.t; y < x.b; y++) {
            int syy = sr.t + (int)((int64_t)(y - d2.t) * sh / dh);
            if (syy < 0 || syy >= ss->h) continue;
            uint8_t *drow = ds->pix + (size_t)y * ds->pitch;
            const uint8_t *srow = ss->pix + (size_t)syy * ss->pitch;
            if (sw == dw && !j->srckey) {
                int sx0 = sr.l + (x.l - d2.l), n = x.r - x.l, xl = x.l;
                if (sx0 < 0) { n += sx0; xl -= sx0; sx0 = 0; }
                if (sx0 + n > ss->w) n = ss->w - sx0;
                if (n > 0) memmove(drow + xl, srow + sx0, n);
                continue;
            }
            for (int xx = x.l; xx < x.r; xx++) {
                int sxx = sr.l + (sw == dw ? xx - d2.l : (int)((int64_t)(xx - d2.l) * sw / dw));
                if (sxx < 0 || sxx >= ss->w) continue;
                uint8_t v = srow[sxx];
                if (j->srckey && v == key) continue;
                drow[xx] = v;
            }
        }
    }
}
static void blt_part(Surf *s, int dx, int dy, const Rgn *clip, void *ctx) { blt_into(s, dx, dy, clip, ctx); }
extern void screen_parts(Rc r, void (*fn)(Surf *, int, int, const Rgn *, void *), void *ctx);
static void surf_blit(DDObj *dst, Rc dr, DDObj *src, Rc sr, uint32_t flags, uint32_t fx, int colorfill, uint32_t fillcol, int srckey) {
    (void)flags; (void)fx;
    BltJob j = { dr, src, sr, colorfill, fillcol, srckey };
    /* during a Smacker movie the platform overlay shows the picture; the game's own blits of the
     * movie to the screen would land in the windows below and leave black blocks behind */
    extern int movie_playing;
    if (dst->primary) { if (!movie_playing) screen_parts(dr, blt_part, &j); return; }
    Rgn clip; rgn_set(&clip, rc_make(0, 0, dst->surf->w, dst->surf->h));
    blt_into(dst->surf, 0, 0, &clip, &j);
}
static Rc rect_or_full(uint32_t p, Surf *s) { return p ? grect(p) : rc_make(0, 0, s->w, s->h); }
static int ddlog_n;
#define DDLOG(...) do { if (rt_verbose && ddlog_n < 400) { ddlog_n++; rt_log(__VA_ARGS__); } } while (0)
HOSTFN(H_dds_Blt) {
    DDObj *d = dd_of(A(0)), *s = dd_of(A(2)); uint32_t fl = A(4), fx = A(5);
    { Rc r = A(1) ? grect(A(1)) : rc_make(0, 0, 0, 0); Rc sr0 = A(3) ? grect(A(3)) : rc_make(0, 0, 0, 0);
      DDLOG("Blt dst %08X%s src %08X fl %X dr %d,%d-%d,%d sr %d,%d-%d,%d", A(0), d && d->primary ? "(primary)" : "", A(2), fl, r.l, r.t, r.r, r.b, sr0.l, sr0.t, sr0.r, sr0.b); }
    if (!d) { c->eax = 0x80070057u; RET_STD(6); return; }
    Rc dr = d->primary ? (A(1) ? grect(A(1)) : rc_make(0, 0, screen_w, screen_h)) : rect_or_full(A(1), d->surf);
    if (fl & 0x400) surf_blit(d, dr, NULL, dr, fl, fx, 1, RD32(fx + 0x50), 0);
    else if (s) surf_blit(d, dr, s, rect_or_full(A(3), s->surf), fl, fx, 0, 0, (fl & 0x8000) != 0 && s->has_ckey);
    c->eax = 0; RET_STD(6);
}
HOSTFN(H_dds_BltFast) {
    DDObj *d = dd_of(A(0)), *s = dd_of(A(3)); uint32_t tr = A(5);
    DDLOG("BltFast dst %08X%s at %d,%d src %08X", A(0), d && d->primary ? "(primary)" : "", (int32_t)A(1), (int32_t)A(2), A(3));
    if (d && s) {
        Rc sr = rect_or_full(A(4), s->surf);
        int x = (int32_t)A(1), y = (int32_t)A(2);
        Rc dr = rc_make(x, y, x + sr.r - sr.l, y + sr.b - sr.t);
        surf_blit(d, dr, s, sr, 0, 0, 0, 0, (tr & 1) && s->has_ckey);
    }
    c->eax = 0; RET_STD(6);
}
HOSTFN(H_dds_Lock) {
    DDObj *s = dd_of(A(0)); uint32_t desc = A(2);
    DDLOG("Lock %08X%s", A(0), s && s->primary ? "(primary)" : "");
    if (!s || s->primary) { rt_log("Lock on %s surface", s ? "primary" : "invalid"); c->eax = 0x88760000u + 30; RET_STD(5); return; }
    fill_desc(s, desc);
    if (A(1)) { Rc r = grect(A(1)); WR32(desc + 0x24, s->surf->gaddr + r.t * s->surf->pitch + r.l); }
    c->eax = 0; RET_STD(5);
}
HOSTFN(H_dds_Unlock) { DDObj *s = dd_of(A(0)); if (s && s->primary) desktop_dirty(); c->eax = 0; RET_STD(2); }
HOSTFN(H_dds_GetSurfaceDesc) { DDObj *s = dd_of(A(0)); if (s) fill_desc(s, A(1)); c->eax = 0; RET_STD(2); }
HOSTFN(H_dds_GetCaps) { DDObj *s = dd_of(A(0)); WR32(A(1), s ? s->caps : 0); c->eax = 0; RET_STD(2); }
HOSTFN(H_dds_GetPixelFormat) { uint32_t p = A(1); memset(GPTR(p), 0, 32); WR32(p, 32); WR32(p + 4, 0x60); WR32(p + 12, 8); c->eax = 0; RET_STD(2); }
HOSTFN(H_dds_SetColorKey) {
    DDObj *s = dd_of(A(0));
    if (s) { if (A(2)) { s->ckey_lo = RD32(A(2)); s->ckey_hi = RD32(A(2) + 4); s->has_ckey = 1; } else s->has_ckey = 0; }
    c->eax = 0; RET_STD(3);
}
HOSTFN(H_dds_GetColorKey) { DDObj *s = dd_of(A(0)); if (s && s->has_ckey) { WR32(A(2), s->ckey_lo); WR32(A(2) + 4, s->ckey_hi); c->eax = 0; } else c->eax = 0x88760000u + 600; RET_STD(3); }
HOSTFN(H_dds_SetClipper) { DDObj *s = dd_of(A(0)); if (s) s->clipper = A(1); c->eax = 0; RET_STD(2); }
HOSTFN(H_dds_GetClipper) { DDObj *s = dd_of(A(0)); WR32(A(1), s ? s->clipper : 0); c->eax = s && s->clipper ? 0 : 0x88760000u + 580; RET_STD(2); }
HOSTFN(H_dds_SetPalette) {
    if (rt_verbose) rt_log("DD SetPalette surf %08X pal %08X", A(0), A(1));
    DDObj *s = dd_of(A(0)); DDObj *p = dd_of(A(1));
    if (s) { s->palette = A(1); if (s->primary && p) { primary_palette = A(1); pal_apply(p); } }
    c->eax = 0; RET_STD(2);
}
HOSTFN(H_dds_GetPalette) { DDObj *s = dd_of(A(0)); WR32(A(1), s ? s->palette : 0); c->eax = s && s->palette ? 0 : 0x88760000u + 610; RET_STD(2); }
HOSTFN(H_dds_GetDC) {
    DDObj *s = dd_of(A(0));
    DDLOG("GetDC %08X%s", A(0), s && s->primary ? "(primary)" : "");
    if (!s) { c->eax = 0x80070057u; RET_STD(2); return; }
    uint32_t h;
    if (s->primary) h = dc_new_window(0, 1, NULL);
    else {
        h = dc_new_mem(); DC *d = dc_get(h);
        d->surf = s->surf; d->bitmap = 0; rgn_set(&d->vis, rc_make(0, 0, s->surf->w, s->surf->h));
    }
    s->hdc = h;
    WR32(A(1), h); c->eax = 0; RET_STD(2);
}
HOSTFN(H_dds_ReleaseDC) { DDObj *s = dd_of(A(0)); if (s) { if (A(1)) dc_release(A(1)); s->hdc = 0; if (s->primary) desktop_dirty(); } c->eax = 0; RET_STD(2); }
HOSTFN(H_dds_IsLost) { c->eax = 0; RET_STD(1); }
HOSTFN(H_dds_Restore) { c->eax = 0; RET_STD(1); }
HOSTFN(H_dds_Flip) { desktop_dirty(); c->eax = 0; RET_STD(3); }
HOSTFN(H_dds_GetBltStatus) { c->eax = 0; RET_STD(2); }
HOSTFN(H_dds_GetFlipStatus) { c->eax = 0; RET_STD(2); }
HOSTFN(H_dds_GetAttachedSurface) { c->eax = 0x88760000u + 0xFF; RET_STD(3); }
HOSTFN(H_dds_Initialize) { c->eax = 0; RET_STD(3); }

/* ------------------------------------------------------------------ DirectDraw object */
static uint32_t make_surface(uint32_t desc) {
    if (rt_verbose) rt_log("CreateSurface flags %X caps %X %ux%u", RD32(desc + 4), RD32(desc + 0x68), RD32(desc + 12), RD32(desc + 8));
    uint32_t fl = RD32(desc + 4), caps = (fl & 1) ? RD32(desc + 0x68) : 0;
    if (rt_verbose) rt_log("CreateSurface caps %X %ux%u", caps, RD32(desc + 12), RD32(desc + 8));
    uint32_t self = com_new(2, vt_surf);
    DDObj *s = dd_of(self);
    s->caps = caps;
    if (caps & 0x200) {
        s->primary = 1;
        s->surf = calloc(1, sizeof(Surf)); s->surf->w = screen_w; s->surf->h = screen_h; s->surf->pitch = screen_w;
        s->caps |= 0x4000 | 0x10000;
    } else {
        int w = (int)RD32(desc + 12), h = (int)RD32(desc + 8);
        if (w < 1) w = 1; if (h < 1) h = 1;
        int pitch = (w + 3) & ~3;
        uint32_t px = g_calloc((uint32_t)(pitch * h));
        if (!px) { rt_log("CreateSurface %dx%d: out of guest memory", w, h); com_free(s); return 0; }
        s->surf = surf_wrap_guest(px, w, h, pitch);
        s->caps |= 0x800 | 0x40;
        if (fl & 0x10000) { s->ckey_lo = RD32(desc + 0x40); s->ckey_hi = RD32(desc + 0x44); s->has_ckey = 1; }
    }
    return self;
}
HOSTFN(H_dd_CreateSurface) {
    uint32_t s = make_surface(A(1));
    WR32(A(2), s);
    c->eax = s ? 0 : 0x8007000Eu; RET_STD(4);
}
HOSTFN(H_dd_CreatePalette) {
    if (rt_verbose) rt_log("DD CreatePalette flags %X", A(1));
    uint32_t self = com_new(3, vt_pal); DDObj *p = dd_of(self);
    uint32_t in = A(2);
    int n = (A(1) & 4) ? 256 : 16;
    for (int i = 0; in && i < n; i++) p->pal[i] = (RD8(in + 4 * i) << 16) | (RD8(in + 4 * i + 1) << 8) | RD8(in + 4 * i + 2);
    WR32(A(3), self); c->eax = 0; RET_STD(5);
}
HOSTFN(H_dd_CreateClipper) { uint32_t self = com_new(4, vt_clip); WR32(A(2), self); c->eax = 0; RET_STD(4); }
HOSTFN(H_dd_SetCooperativeLevel) { c->eax = 0; RET_STD(3); }
HOSTFN(H_dd_SetDisplayMode) { rt_log("SetDisplayMode(%u, %u, %u)", A(1), A(2), A(3)); c->eax = 0; RET_STD(4); }
HOSTFN(H_dd_RestoreDisplayMode) { c->eax = 0; RET_STD(1); }
HOSTFN(H_dd_GetDisplayMode) {
    uint32_t d = A(1); memset(GPTR(d + 4), 0, 0x6C - 4);
    WR32(d + 4, 2 | 4 | 8 | 0x1000); WR32(d + 8, screen_h); WR32(d + 12, screen_w); WR32(d + 16, screen_w);
    WR32(d + 0x48, 32); WR32(d + 0x4C, 0x60); WR32(d + 0x54, 8);
    c->eax = 0; RET_STD(2);
}
HOSTFN(H_dd_GetCaps) {
    for (int k = 1; k <= 2; k++) if (A(k)) { uint32_t p = A(k); uint32_t sz = RD32(p); memset(GPTR(p + 4), 0, sz > 4 ? sz - 4 : 0); WR32(p + 4, 0x40 | 0x400); WR32(p + 0x3C, 0x40 | 0x200 | 0x800); }
    c->eax = 0; RET_STD(3);
}
HOSTFN(H_dd_WaitForVerticalBlank) { c->eax = 0; RET_STD(3); }
HOSTFN(H_dd_GetVerticalBlankStatus) { WR32(A(1), 1); c->eax = 0; RET_STD(2); }
HOSTFN(H_dd_FlipToGDISurface) { c->eax = 0; RET_STD(1); }
HOSTFN(H_dd_EnumDisplayModes) { c->eax = 0; RET_STD(5); }
HOSTFN(H_dd_GetMonitorFrequency) { WR32(A(1), 60); c->eax = 0; RET_STD(2); }
HOSTFN(H_dd_Compact) { c->eax = 0; RET_STD(1); }
HOSTFN(H_dd_Initialize) { c->eax = 0; RET_STD(2); }
HOSTFN(H_dd_GetFourCCCodes) { WR32(A(1), 0); c->eax = 0; RET_STD(3); }
HOSTFN(H_dd_GetScanLine) { WR32(A(1), 0); c->eax = 0; RET_STD(2); }

HOSTFN(H_DDRAW_DirectDrawCreate) {
    uint32_t self = com_new(1, vt_dd);
    WR32(A(1), self);
    c->eax = 0; RET_STD(3);
}

/* ------------------------------------------------------------------ DirectSound */
#define MIXRATE 22050
static PMutex mix_lock; static int mix_inited;
HOSTFN(H_ds_SetCooperativeLevel) { c->eax = 0; RET_STD(3); }
HOSTFN(H_ds_GetCaps) { uint32_t p = A(1); uint32_t sz = RD32(p); memset(GPTR(p + 4), 0, sz > 4 ? sz - 4 : 0); WR32(p + 4, 0xF00); c->eax = 0; RET_STD(2); }
HOSTFN(H_ds_Compact) { c->eax = 0; RET_STD(1); }
HOSTFN(H_ds_GetSpeakerConfig) { WR32(A(1), 4); c->eax = 0; RET_STD(2); }
HOSTFN(H_ds_SetSpeakerConfig) { c->eax = 0; RET_STD(2); }
HOSTFN(H_ds_Initialize) { c->eax = 0; RET_STD(2); }
static void mixer_fill(int16_t *out, int frames);
void mixer_ensure(void);
HOSTFN(H_ds_CreateSoundBuffer) {
    uint32_t desc = A(1);
    uint32_t fl = RD32(desc + 4), bytes = RD32(desc + 8), wfx = RD32(desc + 16);
    uint32_t self = com_new(6, vt_dsb); DDObj *b = dd_of(self);
    b->volume = 0; b->pan = 0;
    if (fl & 1) { b->primary_buf = 1; b->bits = 16; b->chans = 2; b->rate = MIXRATE; }
    else {
        b->chans = wfx ? RD16(wfx + 2) : 1; b->rate = wfx ? (int)RD32(wfx + 4) : 22050; b->bits = wfx ? RD16(wfx + 14) : 8;
        b->size = bytes; b->data = g_calloc(bytes ? bytes : 4); b->freq = b->rate;
    }
    mixer_ensure();
    if (rt_verbose) rt_log("dsound create %08X bytes %u fl %X ch %d rate %d bits %d", self, bytes, fl, b->chans, b->rate, b->bits);
    WR32(A(2), self); c->eax = 0; RET_STD(4);
}
HOSTFN(H_ds_DuplicateSoundBuffer) {
    DDObj *s = dd_of(A(1));
    if (!s) { c->eax = 0x80070057u; RET_STD(3); return; }
    uint32_t self = com_new(6, vt_dsb); DDObj *b = dd_of(self);
    plat_mutex_lock(&mix_lock);
    /* like DirectSound: the duplicate shares the original's sound memory (the game fills the
     * original after duplicating it - copies were silent: no creature sounds) */
    if (!s->dref) { s->dref = malloc(sizeof *s->dref); *s->dref = 1; }
    *b = *s; b->self = self; b->refs = 1; b->playing = 0; b->pos_fp = 0;
    ++*s->dref;
    if (rt_verbose) rt_log("dsound duplicate %08X -> %08X", A(1), self);
    plat_mutex_unlock(&mix_lock);
    WR32(A(2), self); c->eax = 0; RET_STD(3);
}
HOSTFN(H_dsb_GetCaps) { DDObj *b = dd_of(A(0)); uint32_t p = A(1); WR32(p + 4, 0); WR32(p + 8, b ? b->size : 0); c->eax = 0; RET_STD(2); }
static uint32_t frame_bytes(DDObj *b) { return (uint32_t)(b->chans * b->bits / 8); }
HOSTFN(H_dsb_GetCurrentPosition) { { static int n; if (rt_verbose && n++ < 20) rt_log("dsound getpos %08X", A(0)); }
    DDObj *b = dd_of(A(0));
    uint32_t pos = b ? (uint32_t)((b->pos_fp >> 16) * frame_bytes(b)) : 0;
    if (b && b->size) pos %= b->size;
    if (A(1)) WR32(A(1), pos);
    if (A(2)) WR32(A(2), b && b->size ? (pos + frame_bytes(b) * 512) % b->size : 0);
    c->eax = 0; RET_STD(3);
}
HOSTFN(H_dsb_GetFormat) {
    DDObj *b = dd_of(A(0)); uint32_t p = A(1);
    if (p && b) { WR16(p, 1); WR16(p + 2, b->chans); WR32(p + 4, b->rate); WR32(p + 8, b->rate * frame_bytes(b)); WR16(p + 12, frame_bytes(b)); WR16(p + 14, b->bits); if (A(2) >= 18) WR16(p + 16, 0); }
    if (A(3)) WR32(A(3), 16);
    c->eax = 0; RET_STD(4);
}
HOSTFN(H_dsb_SetFormat) {
    DDObj *b = dd_of(A(0)); uint32_t p = A(1);
    if (b && p) { b->chans = RD16(p + 2); b->rate = (int)RD32(p + 4); b->bits = RD16(p + 14); }
    c->eax = 0; RET_STD(2);
}
HOSTFN(H_dsb_GetVolume) { DDObj *b = dd_of(A(0)); WR32(A(1), b ? (uint32_t)b->volume : 0); c->eax = 0; RET_STD(2); }
HOSTFN(H_dsb_GetPan) { DDObj *b = dd_of(A(0)); WR32(A(1), b ? (uint32_t)b->pan : 0); c->eax = 0; RET_STD(2); }
HOSTFN(H_dsb_GetFrequency) { DDObj *b = dd_of(A(0)); WR32(A(1), b ? (uint32_t)b->freq : 0); c->eax = 0; RET_STD(2); }
HOSTFN(H_dsb_GetStatus) { DDObj *b = dd_of(A(0)); WR32(A(1), b && b->playing ? (1 | (b->loop ? 4 : 0)) : 0); c->eax = 0; RET_STD(2); }
HOSTFN(H_dsb_Initialize) { c->eax = 0; RET_STD(3); }
HOSTFN(H_dsb_Lock) {
    DDObj *b = dd_of(A(0));
    uint32_t off = A(1), n = A(2), fl = A(7);
    if (!b || !b->size) { WR32(A(3), 0); WR32(A(4), 0); if (A(5)) WR32(A(5), 0); if (A(6)) WR32(A(6), 0); c->eax = 0; RET_STD(8); return; }
    if (fl & 2) { off = 0; n = b->size; }       /* DSBLOCK_ENTIREBUFFER */
    if (fl & 1) { off = (uint32_t)(((b->pos_fp >> 16) * frame_bytes(b)) % b->size); }   /* FROMWRITECURSOR */
    off %= b->size; if (n > b->size) n = b->size;
    uint32_t n1 = n, n2 = 0;
    if (off + n > b->size) { n1 = b->size - off; n2 = n - n1; }
    if (rt_verbose) rt_log("dsound lock %08X off %u n %u fl %X", A(0), off, n, fl);
    WR32(A(3), b->data + off); WR32(A(4), n1);
    if (A(5)) WR32(A(5), n2 ? b->data : 0);
    if (A(6)) WR32(A(6), n2);
    c->eax = 0; RET_STD(8);
}
HOSTFN(H_dsb_Unlock) { c->eax = 0; RET_STD(5); }
HOSTFN(H_dsb_Play) {
    DDObj *b = dd_of(A(0));
    if (b) { b->playing = 1; b->loop = (A(3) & 1) != 0; static int nlog; if (rt_verbose || nlog++ < 8) {
            int mx = 0; const int16_t *sp = (const int16_t *)GPTR(b->data);
            if (b->bits == 16) for (uint32_t k = 0; k < b->size / 2; k++) { int v = abs(sp[k]); if (v > mx) mx = v; }
            rt_log("dsound play %08X size %u rate %d bits %d ch %d vol %d loop %d peak %d data %08X", A(0), b->size, b->freq, b->bits, b->chans, b->volume, b->loop, mx, b->data); } }
    c->eax = 0; RET_STD(4);
}
HOSTFN(H_dsb_Stop) { if (rt_verbose) rt_log("dsound stop %08X", A(0)); DDObj *b = dd_of(A(0)); if (b) b->playing = 0; c->eax = 0; RET_STD(1); }
HOSTFN(H_dsb_SetCurrentPosition) { if (rt_verbose) rt_log("dsound setpos %08X %u", A(0), A(1)); DDObj *b = dd_of(A(0)); if (b && frame_bytes(b)) b->pos_fp = (uint64_t)(A(1) / frame_bytes(b)) << 16; c->eax = 0; RET_STD(2); }
HOSTFN(H_dsb_SetVolume) { if (rt_verbose) rt_log("dsound vol %08X %d", A(0), (int32_t)A(1)); DDObj *b = dd_of(A(0)); if (b) b->volume = (int32_t)A(1); c->eax = 0; RET_STD(2); }
HOSTFN(H_dsb_SetPan) { DDObj *b = dd_of(A(0)); if (b) b->pan = (int32_t)A(1); c->eax = 0; RET_STD(2); }
HOSTFN(H_dsb_SetFrequency) { if (rt_verbose) rt_log("dsound freq %08X %u", A(0), A(1)); DDObj *b = dd_of(A(0)); if (b) b->freq = A(1) ? (int)A(1) : b->rate; c->eax = 0; RET_STD(2); }
HOSTFN(H_dsb_Restore) { c->eax = 0; RET_STD(1); }

static int db_to_gain(int v) {   /* hundredths of dB -> 0..256 */
    if (v >= 0) return 256;
    if (v <= -10000) return 0;
    return (int)(256.0 * pow(10.0, v / 2000.0));
}
/* ------------------------------------------------------------------ CD audio (MCI cdaudio)
 * The game plays CD tracks 2..6 with "play cdaudio from N to N+1" and polls "status cdaudio mode".
 * CD track N = MUSIC\Track N-1.wav (IMA ADPCM 22050 Hz stereo, 1024-byte blocks), streamed from disk
 * by the mixer in 32-block reads. */
int ima_block(const uint8_t *in, int ch, int spb, int16_t *out);
static PMutex mus_lock;
static FILE *mus_fp;
static int mus_track, mus_last, mus_ch, mus_block, mus_spb, mus_rate;
static uint32_t mus_left;                     /* data bytes not yet read */
static uint8_t mus_raw[32 * 2048]; static int mus_raw_n, mus_raw_pos;
static int16_t mus_pcm[4096 * 2]; static int mus_pos, mus_n;
static volatile int mus_playing;
#define MUS_GAIN 200                          /* of 256 */
static int mus_open(int track) {             /* caller holds mus_lock */
    if (mus_fp) { fclose(mus_fp); mus_fp = NULL; }
    char g[64]; snprintf(g, sizeof g, "C:\\EVOLUTION\\MUSIC\\Track %d.wav", track - 1);
    FILE *fp = plat_fopen(g, "rb");
    if (!fp) { rt_log("cdaudio: track %d (%s) missing", track, g); return 0; }
    uint8_t h[12]; uint32_t data_len = 0; int ok = 0;
    if (fread(h, 1, 12, fp) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) {
        for (;;) {
            uint8_t ck[8]; if (fread(ck, 1, 8, fp) != 8) break;
            uint32_t sz = ck[4] | ck[5] << 8 | ck[6] << 16 | (uint32_t)ck[7] << 24;
            if (!memcmp(ck, "fmt ", 4)) {
                uint8_t f[20] = {0}; uint32_t n = sz < 20 ? sz : 20;
                if (fread(f, 1, n, fp) != n) break;
                if (sz > n) fseek(fp, (long)(sz - n + (sz & 1)), SEEK_CUR); else if (sz & 1) fseek(fp, 1, SEEK_CUR);
                int tag = f[0] | f[1] << 8; mus_ch = f[2] | f[3] << 8; mus_rate = (int)(f[4] | f[5] << 8 | f[6] << 16);
                mus_block = f[12] | f[13] << 8;
                mus_spb = (sz >= 20 && (f[16] | f[17] << 8) == 2) ? (f[18] | f[19] << 8) : (mus_block - 4 * mus_ch) * 8 / (4 * mus_ch) + 1;
                ok = tag == 17 && (mus_ch == 1 || mus_ch == 2) && mus_block > 0 && mus_block <= 2048 && mus_spb <= 4096;
            } else if (!memcmp(ck, "data", 4)) { data_len = sz; break; }
            else fseek(fp, (long)(sz + (sz & 1)), SEEK_CUR);
        }
    }
    if (!ok || !data_len) { rt_log("cdaudio: %s is not IMA ADPCM", g); fclose(fp); return 0; }
    mus_fp = fp; mus_left = data_len; mus_raw_n = mus_raw_pos = 0; mus_pos = mus_n = 0; mus_track = track;
    rt_log("cdaudio: track %d <- %s (%u bytes)", track, g, data_len);
    return 1;
}
void music_play(int from, int to) {
    plat_mutex_lock(&mus_lock);
    mus_last = to > from ? to - 1 : 99;
    mus_playing = mus_open(from);
    plat_mutex_unlock(&mus_lock);
}
void music_stop(void) {
    if (!mix_inited) return;
    plat_mutex_lock(&mus_lock);
    mus_playing = 0; if (mus_fp) { fclose(mus_fp); mus_fp = NULL; }
    plat_mutex_unlock(&mus_lock);
}
int music_playing(void) { return mus_playing; }
static int mus_next_block(void) {            /* decode one block into mus_pcm; 0 at end of the range */
    for (;;) {
        if (mus_raw_pos + mus_block > mus_raw_n) {
            uint32_t want = (uint32_t)(sizeof mus_raw / mus_block) * mus_block;
            if (want > mus_left) want = mus_left - mus_left % mus_block;
            mus_raw_n = want ? (int)fread(mus_raw, 1, want, mus_fp) : 0;
            mus_left -= want; mus_raw_pos = 0;
            if (mus_raw_n < mus_block) {
                if (mus_track < mus_last && mus_open(mus_track + 1)) continue;
                if (mus_fp) { fclose(mus_fp); mus_fp = NULL; }
                return 0;
            }
        }
        mus_n = ima_block(mus_raw + mus_raw_pos, mus_ch, mus_spb, mus_pcm); mus_pos = 0;
        mus_raw_pos += mus_block;
        return 1;
    }
}
static void music_mix(int32_t *acc, int frames) {
    if (!mus_playing) return;
    plat_mutex_lock(&mus_lock);
    for (int f = 0; f < frames && mus_playing; f++) {
        if (mus_pos >= mus_n && !mus_next_block()) { mus_playing = 0; break; }
        int l = mus_pcm[mus_pos * mus_ch], r = mus_ch == 2 ? mus_pcm[mus_pos * 2 + 1] : l;
        mus_pos++;
        acc[2 * f] += l * MUS_GAIN >> 8; acc[2 * f + 1] += r * MUS_GAIN >> 8;
    }
    plat_mutex_unlock(&mus_lock);
}
/* ------------------------------------------------------------------ movie audio (Smacker, w_mm.c)
 * The decoder pushes each frame's samples; the mixer plays them at the mixer rate (nearest-sample
 * resampling when the movie rate differs). */
#define MV_RING (MIXRATE * 2 * 4)        /* 4 s stereo */
static int16_t mv_ring[MV_RING]; static uint32_t mv_rd, mv_wr; static int mv_rate = MIXRATE; static uint32_t mv_frac;
static PMutex mv_lock; static int mv_lock_ok;
void movie_audio_reset(int rate) {
    if (!mv_lock_ok) { plat_mutex_init(&mv_lock); mv_lock_ok = 1; }
    plat_mutex_lock(&mv_lock); mv_rd = mv_wr = 0; mv_frac = 0; mv_rate = rate > 0 ? rate : MIXRATE; plat_mutex_unlock(&mv_lock);
}
uint32_t movie_audio_queued(void) { return (mv_wr - mv_rd) / 2; }   /* stereo frames */
void movie_audio_push(const int16_t *smp, uint32_t n, int chans) {
    if (!mv_lock_ok) return;
    plat_mutex_lock(&mv_lock);
    for (uint32_t i = 0; i + (uint32_t)chans <= n; i += (uint32_t)chans) {
        if (mv_wr - mv_rd >= MV_RING - 2) break;
        int16_t l = smp[i], r = chans == 2 ? smp[i + 1] : l;
        mv_ring[mv_wr % MV_RING] = l; mv_ring[(mv_wr + 1) % MV_RING] = r; mv_wr += 2;
    }
    plat_mutex_unlock(&mv_lock);
}
static void movie_mix(int32_t *acc, int frames) {
    if (!mv_lock_ok || mv_wr == mv_rd) return;
    plat_mutex_lock(&mv_lock);
    uint32_t step = (uint32_t)(((uint64_t)mv_rate << 16) / MIXRATE);
    for (int f = 0; f < frames && mv_rd + 2 <= mv_wr; f++) {
        acc[2 * f] += mv_ring[mv_rd % MV_RING]; acc[2 * f + 1] += mv_ring[(mv_rd + 1) % MV_RING];
        mv_frac += step;
        while (mv_frac >= 0x10000 && mv_rd + 2 <= mv_wr) { mv_frac -= 0x10000; mv_rd += 2; }
    }
    plat_mutex_unlock(&mv_lock);
}
void mixer_ensure(void) {
    if (!mix_inited) { mix_inited = 1; plat_mutex_init(&mix_lock); plat_mutex_init(&mus_lock); plat_audio_start(mixer_fill, MIXRATE); rt_log("audio: mixer started, %d Hz", MIXRATE); }
}

static void mixer_fill(int16_t *out, int frames) {
    static int32_t acc[4096 * 2];
    if (frames > 4096) frames = 4096;
    memset(acc, 0, sizeof(int32_t) * 2 * frames);
    music_mix(acc, frames);
    movie_mix(acc, frames);
    if (mix_inited) plat_mutex_lock(&mix_lock);
    for (int i = 1; i < MAXDD; i++) {
        DDObj *b = ddobjs[i];
        if (!b || b->kind != 6 || !b->playing || !b->size || b->primary_buf) continue;
        int fb = (int)frame_bytes(b);
        if (fb <= 0) continue;
        uint32_t nframes = b->size / (uint32_t)fb;
        uint32_t step = (uint32_t)(((uint64_t)b->freq << 16) / MIXRATE);
        int g = db_to_gain(b->volume);
        int gl = g, gr = g;
        if (b->pan > 0) gl = g * db_to_gain(-b->pan) / 256; else if (b->pan < 0) gr = g * db_to_gain(b->pan) / 256;
        const uint8_t *base = GPTR(b->data);
        for (int f = 0; f < frames; f++) {
            uint32_t fi = (uint32_t)(b->pos_fp >> 16);
            if (fi >= nframes) {
                if (b->loop) { b->pos_fp -= (uint64_t)nframes << 16; fi = (uint32_t)(b->pos_fp >> 16); if (fi >= nframes) { b->pos_fp = 0; fi = 0; } }
                else { b->playing = 0; b->pos_fp = 0; break; }
            }
            int l, r;
            const uint8_t *p = base + fi * fb;
            if (b->bits == 8) { l = ((int)p[0] - 128) << 8; r = b->chans == 2 ? ((int)p[1] - 128) << 8 : l; }
            else { l = (int16_t)(p[0] | p[1] << 8); r = b->chans == 2 ? (int16_t)(p[2] | p[3] << 8) : l; }
            acc[2 * f] += l * gl >> 8; acc[2 * f + 1] += r * gr >> 8;
            { static int peak, logged; int v = abs(l * gl >> 8); if (v > peak) peak = v;
              if (!logged && peak > 2000) { logged = 1; rt_log("audio: first audible effect (peak %d, buffer rate %d)", peak, b->freq); } }
            b->pos_fp += step;
        }
    }
    if (mix_inited) plat_mutex_unlock(&mix_lock);
    for (int f = 0; f < 2 * frames; f++) { int v = acc[f]; if (v > 32767) v = 32767; if (v < -32768) v = -32768; out[f] = (int16_t)v; }
}

HOSTFN(H_DSOUND_DirectSoundCreate) {
    uint32_t self = com_new(5, vt_ds);
    WR32(A(1), self);
    c->eax = 0; RET_STD(3);
}

/* ------------------------------------------------------------------ DirectPlay lobby (single player: never lobbied) */
static uint32_t vt_dpl;
HOSTFN(H_dpl_QI) { DDObj *o = dd_of(A(0)); if (o) o->refs++; WR32(A(2), A(0)); c->eax = 0; RET_STD(3); }
#define DPERR_GENERIC 0x80004005u
HOSTFN(H_dpl_Connect) { WR32(A(2), 0); c->eax = 0x88770000u + 1012; RET_STD(4); }
HOSTFN(H_dpl_CreateAddress) { c->eax = DPERR_GENERIC; RET_STD(7); }
HOSTFN(H_dpl_EnumAddress) { c->eax = DPERR_GENERIC; RET_STD(5); }
HOSTFN(H_dpl_EnumAddressTypes) { c->eax = 0; RET_STD(5); }
HOSTFN(H_dpl_EnumLocalApplications) { c->eax = 0; RET_STD(4); }
HOSTFN(H_dpl_GetConnectionSettings) { c->eax = 0x88770000u + 1012; RET_STD(4); }   /* DPERR_NOTLOBBIED */
HOSTFN(H_dpl_ReceiveLobbyMessage) { c->eax = 0x88770000u + 1012; RET_STD(6); }
HOSTFN(H_dpl_RunApplication) { c->eax = DPERR_GENERIC; RET_STD(5); }
HOSTFN(H_dpl_SendLobbyMessage) { c->eax = DPERR_GENERIC; RET_STD(5); }
HOSTFN(H_dpl_SetConnectionSettings) { c->eax = DPERR_GENERIC; RET_STD(4); }
HOSTFN(H_dpl_SetLobbyMessageEvent) { c->eax = 0; RET_STD(4); }
HOSTFN(H_dpl_CreateCompoundAddress) { c->eax = DPERR_GENERIC; RET_STD(5); }
HOSTFN(H_DPLAYX_ord4) {
    uint32_t self = com_new(7, vt_dpl);
    WR32(A(1), self);
    c->eax = 0; RET_STD(5);
}

/* ------------------------------------------------------------------ vtables */
#define UNIMPL_FN(name, iface, idx, nargs) HOSTFN(name) { unimpl_method(c, iface, idx, nargs); }
UNIMPL_FN(H_dd_DuplicateSurface, "IDirectDraw", 7, 3)
UNIMPL_FN(H_dd_EnumSurfaces, "IDirectDraw", 9, 5)
UNIMPL_FN(H_dd_GetGDISurface, "IDirectDraw", 14, 2)
UNIMPL_FN(H_dds_AddAttachedSurface, "IDirectDrawSurface", 3, 2)
UNIMPL_FN(H_dds_AddOverlayDirtyRect, "IDirectDrawSurface", 4, 2)
UNIMPL_FN(H_dds_BltBatch, "IDirectDrawSurface", 6, 4)
UNIMPL_FN(H_dds_DeleteAttachedSurface, "IDirectDrawSurface", 8, 3)
UNIMPL_FN(H_dds_EnumAttachedSurfaces, "IDirectDrawSurface", 9, 3)
UNIMPL_FN(H_dds_EnumOverlayZOrders, "IDirectDrawSurface", 10, 4)
UNIMPL_FN(H_dds_GetOverlayPosition, "IDirectDrawSurface", 19, 3)
UNIMPL_FN(H_dds_SetOverlayPosition, "IDirectDrawSurface", 30, 3)
UNIMPL_FN(H_dds_UpdateOverlay, "IDirectDrawSurface", 33, 6)
UNIMPL_FN(H_dds_UpdateOverlayDisplay, "IDirectDrawSurface", 34, 2)
UNIMPL_FN(H_dds_UpdateOverlayZOrder, "IDirectDrawSurface", 35, 3)

static uint32_t make_vt(RecFn *fns, int n) {
    uint32_t vt = g_calloc((uint32_t)(4 * n));
    for (int i = 0; i < n; i++) WR32(vt + 4 * i, host_fn_addr(fns[i]));
    return vt;
}
void dx_init(void) {
    RecFn dd[] = { H_com_QI, H_com_AddRef, H_com_Release, H_dd_Compact, H_dd_CreateClipper, H_dd_CreatePalette, H_dd_CreateSurface,
                   H_dd_DuplicateSurface, H_dd_EnumDisplayModes, H_dd_EnumSurfaces, H_dd_FlipToGDISurface, H_dd_GetCaps, H_dd_GetDisplayMode,
                   H_dd_GetFourCCCodes, H_dd_GetGDISurface, H_dd_GetMonitorFrequency, H_dd_GetScanLine, H_dd_GetVerticalBlankStatus,
                   H_dd_Initialize, H_dd_RestoreDisplayMode, H_dd_SetCooperativeLevel, H_dd_SetDisplayMode, H_dd_WaitForVerticalBlank };
    vt_dd = make_vt(dd, 23);
    RecFn sf[] = { H_com_QI, H_com_AddRef, H_com_Release, H_dds_AddAttachedSurface, H_dds_AddOverlayDirtyRect, H_dds_Blt, H_dds_BltBatch,
                   H_dds_BltFast, H_dds_DeleteAttachedSurface, H_dds_EnumAttachedSurfaces, H_dds_EnumOverlayZOrders, H_dds_Flip,
                   H_dds_GetAttachedSurface, H_dds_GetBltStatus, H_dds_GetCaps, H_dds_GetClipper, H_dds_GetColorKey, H_dds_GetDC,
                   H_dds_GetFlipStatus, H_dds_GetOverlayPosition, H_dds_GetPalette, H_dds_GetPixelFormat, H_dds_GetSurfaceDesc,
                   H_dds_Initialize, H_dds_IsLost, H_dds_Lock, H_dds_ReleaseDC, H_dds_Restore, H_dds_SetClipper, H_dds_SetColorKey,
                   H_dds_SetOverlayPosition, H_dds_SetPalette, H_dds_Unlock, H_dds_UpdateOverlay, H_dds_UpdateOverlayDisplay, H_dds_UpdateOverlayZOrder };
    vt_surf = make_vt(sf, 36);
    RecFn pl[] = { H_com_QI, H_com_AddRef, H_com_Release, H_ddpal_GetCaps, H_ddpal_GetEntries, H_ddpal_Initialize, H_ddpal_SetEntries };
    vt_pal = make_vt(pl, 7);
    RecFn cl[] = { H_com_QI, H_com_AddRef, H_com_Release, H_ddclip_GetClipList, H_ddclip_GetHWnd, H_ddclip_Initialize, H_ddclip_IsClipListChanged, H_ddclip_SetClipList, H_ddclip_SetHWnd };
    vt_clip = make_vt(cl, 9);
    RecFn ds[] = { H_com_QI, H_com_AddRef, H_com_Release, H_ds_CreateSoundBuffer, H_ds_GetCaps, H_ds_DuplicateSoundBuffer, H_ds_SetCooperativeLevel,
                   H_ds_Compact, H_ds_GetSpeakerConfig, H_ds_SetSpeakerConfig, H_ds_Initialize };
    vt_ds = make_vt(ds, 11);
    RecFn sb[] = { H_com_QI, H_com_AddRef, H_com_Release, H_dsb_GetCaps, H_dsb_GetCurrentPosition, H_dsb_GetFormat, H_dsb_GetVolume, H_dsb_GetPan,
                   H_dsb_GetFrequency, H_dsb_GetStatus, H_dsb_Initialize, H_dsb_Lock, H_dsb_Play, H_dsb_SetCurrentPosition, H_dsb_SetFormat,
                   H_dsb_SetVolume, H_dsb_SetPan, H_dsb_SetFrequency, H_dsb_Stop, H_dsb_Unlock, H_dsb_Restore };
    vt_dsb = make_vt(sb, 21);
    RecFn dp[] = { H_dpl_QI, H_com_AddRef, H_com_Release, H_dpl_Connect, H_dpl_CreateAddress, H_dpl_EnumAddress, H_dpl_EnumAddressTypes,
                   H_dpl_EnumLocalApplications, H_dpl_GetConnectionSettings, H_dpl_ReceiveLobbyMessage, H_dpl_RunApplication,
                   H_dpl_SendLobbyMessage, H_dpl_SetConnectionSettings, H_dpl_SetLobbyMessageEvent, H_dpl_CreateCompoundAddress };
    vt_dpl = make_vt(dp, 15);
}
