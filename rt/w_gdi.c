/* GDI32 host implementation: 8-bit palettised GDI. */
#include "w.h"
#include <string.h>
#include <stdlib.h>

#define A(n) ARG(n)
#define S(n) gstr(ARG(n))

/* ================================================================ regions */
void rgn_set(Rgn *g, Rc r) { g->n = 0; if (!rc_empty(&r)) g->r[g->n++] = r; }
void rgn_isect_rc(Rgn *g, Rc r) {
    int k = 0;
    for (int i = 0; i < g->n; i++) { Rc x = rc_isect(g->r[i], r); if (!rc_empty(&x)) g->r[k++] = x; }
    g->n = k;
}
void rgn_sub_rc(Rgn *g, Rc s) {
    Rgn o; o.n = 0;
    for (int i = 0; i < g->n; i++) {
        Rc a = g->r[i];
        Rc x = rc_isect(a, s);
        if (rc_empty(&x)) { if (o.n < RGN_MAX) o.r[o.n++] = a; continue; }
        Rc parts[4] = { {a.l, a.t, a.r, x.t}, {a.l, x.b, a.r, a.b}, {a.l, x.t, x.l, x.b}, {x.r, x.t, a.r, x.b} };
        for (int k = 0; k < 4; k++) if (!rc_empty(&parts[k]) && o.n < RGN_MAX) o.r[o.n++] = parts[k];
    }
    *g = o;
}
void rgn_add_rc(Rgn *g, Rc r) {
    if (rc_empty(&r)) return;
    Rgn t; rgn_set(&t, r);
    for (int i = 0; i < g->n; i++) rgn_sub_rc(&t, g->r[i]);
    for (int i = 0; i < t.n && g->n < RGN_MAX; i++) g->r[g->n++] = t.r[i];
    if (g->n >= RGN_MAX) { Rc b = rgn_box(g); rgn_set(g, b); }
}
void rgn_isect(Rgn *g, const Rgn *o) {
    Rgn res; res.n = 0;
    for (int i = 0; i < g->n; i++) for (int j = 0; j < o->n; j++) {
        Rc x = rc_isect(g->r[i], o->r[j]);
        if (!rc_empty(&x) && res.n < RGN_MAX) res.r[res.n++] = x;
    }
    *g = res;
}
void rgn_sub(Rgn *g, const Rgn *o) { for (int j = 0; j < o->n; j++) rgn_sub_rc(g, o->r[j]); }
void rgn_union(Rgn *g, const Rgn *o) { for (int j = 0; j < o->n; j++) rgn_add_rc(g, o->r[j]); }
Rc rgn_box(const Rgn *g) { Rc b = {0, 0, 0, 0}; for (int i = 0; i < g->n; i++) b = rc_union(b, g->r[i]); return b; }
void rgn_offset(Rgn *g, int dx, int dy) { for (int i = 0; i < g->n; i++) g->r[i] = rc_off(g->r[i], dx, dy); }

/* ================================================================ surfaces */
Surf *surf_new(int w, int h, int mono) {
    Surf *s = calloc(1, sizeof *s);
    if (w < 1) w = 1; if (h < 1) h = 1;
    s->w = w; s->h = h; s->pitch = (w + 3) & ~3; s->mono = mono; s->own = 1;
    s->pix = calloc(1, (size_t)s->pitch * h);
    if (mono) memset(s->pix, 0, (size_t)s->pitch * h);
    return s;
}
Surf *surf_wrap_guest(uint32_t g, int w, int h, int pitch) {
    Surf *s = calloc(1, sizeof *s);
    s->w = w; s->h = h; s->pitch = pitch; s->pix = GPTR(g); s->gaddr = g;
    return s;
}
void surf_free(Surf *s) { if (!s) return; if (s->own) free(s->pix); free(s); }
void surf_resize(Surf *s, int w, int h) {
    if (w < 1) w = 1; if (h < 1) h = 1;
    if (s->w == w && s->h == h) return;
    int pitch = (w + 3) & ~3;
    uint8_t *p = calloc(1, (size_t)pitch * h);
    for (int y = 0; y < h && y < s->h; y++) memcpy(p + (size_t)y * pitch, s->pix + (size_t)y * s->pitch, w < s->w ? w : s->w);
    if (s->own) free(s->pix);
    s->pix = p; s->w = w; s->h = h; s->pitch = pitch; s->own = 1;
}

/* ================================================================ palette */
uint32_t sys_pal[256];
int sys_pal_serial = 1;
static uint8_t nearest_cache[32768];
static int nearest_serial;
static const uint32_t static_cols[20] = {
    0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0, 0xC0DCC0, 0xA6CAF0,
    0xFFFBF0, 0xA0A0A4, 0x808080, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF };

static void syspal_init(void) {
    for (int i = 0; i < 256; i++) {
        /* a 6x6x6 cube in the middle until the game sets its palette */
        int k = i - 10;
        if (k >= 0 && k < 216) sys_pal[i] = ((k / 36) * 51) << 16 | (((k / 6) % 6) * 51) << 8 | ((k % 6) * 51);
        else sys_pal[i] = 0;
    }
    for (int i = 0; i < 10; i++) sys_pal[i] = static_cols[i];
    for (int i = 0; i < 10; i++) sys_pal[246 + i] = static_cols[10 + i];
}
void syspal_set(int first, int n, const uint32_t *rgb) {
    for (int i = 0; i < n; i++) {
        int k = first + i;
        if (k < 0 || k > 255) continue;
        sys_pal[k] = rgb[i] & 0xFFFFFF;
    }
    sys_pal_serial++;
    desktop_dirty();
}
static uint8_t nearest(uint32_t rgb) {
    int r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < 256; i++) {
        int dr = r - (int)((sys_pal[i] >> 16) & 255), dg = g - (int)((sys_pal[i] >> 8) & 255), db = b - (int)(sys_pal[i] & 255);
        int d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (d < bd) { bd = d; best = i; if (!d) break; }
    }
    return (uint8_t)best;
}
/* COLORREF: 0x00BBGGRR; 0x01000000|i = PALETTEINDEX; 0x02xxxxxx = PALETTERGB */
uint8_t rgb_to_index(uint32_t cr) {
    if ((cr >> 24) == 1) return (uint8_t)cr;
    uint32_t rgb = ((cr & 0xFF) << 16) | (cr & 0xFF00) | ((cr >> 16) & 0xFF);
    /* exact static colours first so UI greys stay on the static entries */
    for (int i = 0; i < 20; i++) if (static_cols[i] == rgb) { int k = i < 10 ? i : 236 + i; if (sys_pal[k] == rgb) return (uint8_t)k; }
    if (nearest_serial != sys_pal_serial) { memset(nearest_cache, 0, sizeof nearest_cache); nearest_serial = sys_pal_serial; }
    int key = ((rgb >> 9) & 0x7C00) | ((rgb >> 6) & 0x3E0) | ((rgb >> 3) & 0x1F);
    uint8_t v = nearest_cache[key];
    if (v && v != 0xFF) { uint32_t p = sys_pal[v - 1 < 0 ? 0 : v]; (void)p; }
    /* cache stores index+1 is not possible for 255; store separately */
    static uint16_t cache2[32768]; static int c2serial;
    if (c2serial != sys_pal_serial) { memset(cache2, 0, sizeof cache2); c2serial = sys_pal_serial; }
    if (cache2[key]) return (uint8_t)(cache2[key] - 1);
    uint8_t n = nearest(rgb);
    cache2[key] = (uint16_t)(n + 1);
    return n;
}
uint32_t index_to_colorref(uint8_t i) { uint32_t p = sys_pal[i]; return ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF); }

/* ================================================================ objects */
#define MAXGO 4096
static GObj *gobjs[MAXGO];
#define GO_BASE 0x00010000u
uint32_t gdi_new(int type) {
    for (int i = 1; i < MAXGO; i++) if (!gobjs[i]) {
        gobjs[i] = calloc(1, sizeof(GObj));
        gobjs[i]->type = type;
        return GO_BASE + i * 4;
    }
    rt_log("GDI object table full");
    return 0;
}
GObj *gdi_get(uint32_t h) {
    if (h < GO_BASE || h >= GO_BASE + MAXGO * 4 || (h & 3)) return NULL;
    return gobjs[(h - GO_BASE) / 4];
}
GObj *gdi_get_type(uint32_t h, int t) { GObj *o = gdi_get(h); return o && o->type == t ? o : NULL; }
void gdi_delete(uint32_t h) {
    GObj *o = gdi_get(h);
    if (!o || o->stock) return;
    if (o->type == GO_BITMAP) surf_free(o->surf);
    free(o);
    gobjs[(h - GO_BASE) / 4] = NULL;
}

static uint32_t stock[20];
uint32_t gdi_stock(int i) { return (i >= 0 && i < 20) ? stock[i] : 0; }
static uint32_t mk_stock(int type) { uint32_t h = gdi_new(type); gdi_get(h)->stock = 1; return h; }
static uint32_t def_bitmap;

/* fonts */
static Font **fonts; static int nfonts;
static void fonts_load(void) {
    char p[600]; snprintf(p, sizeof p, "%sfonts.bin", plat_save_dir());
    FILE *f = fopen(p, "rb");
    if (!f) { plat_fatal("missing %s (run the PC setup)", p); return; }
    char magic[4]; uint32_t n;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "EVFN", 4) || fread(&n, 4, 1, f) != 1) plat_fatal("bad fonts.bin");
    fonts = calloc(n, sizeof *fonts);
    for (uint32_t i = 0; i < n; i++) {
        Font *ft = calloc(1, sizeof *ft);
        int32_t hd[4];
        if (fread(ft->face, 1, 32, f) != 32 || fread(hd, 4, 4, f) != 4 || fread(ft->w, 1, 256, f) != 256) break;
        ft->height = hd[0]; ft->ascent = hd[1]; ft->weight = hd[2]; ft->maxw = hd[3];
        ft->descent = ft->height - ft->ascent;
        uint32_t stride; if (fread(&stride, 4, 1, f) != 1) break;
        ft->stride = (int)stride;
        size_t sz = (size_t)256 * ft->height * stride;
        ft->bits = malloc(sz);
        if (fread(ft->bits, 1, sz, f) != sz) break;
        int tot = 0; for (int c = 'a'; c <= 'z'; c++) tot += ft->w[c];
        ft->avgw = (tot * 10 / 26 + 5) / 10;
        fonts[nfonts++] = ft;
    }
    fclose(f);
}
Font *font_get(const char *face, int height, int weight) {
    /* height < 0: character (em) height; > 0: cell height */
    int want = height < 0 ? -height : height;
    int is_em = height < 0;
    if (want == 0) want = 13, is_em = 0;
    int sans = !face || !*face || !strcasecmp(face, "MS Sans Serif") || !strcasecmp(face, "System") || !strcasecmp(face, "Helv") || !strcasecmp(face, "MS Shell Dlg");
    Font *best = NULL; int bd = 1 << 30;
    for (int i = 0; i < nfonts; i++) {
        Font *f = fonts[i];
        int fsans = !strcmp(f->face, "MS Sans Serif");
        if (sans != fsans) continue;
        int fh = is_em ? (fsans ? f->ascent - (f->height >= 16 ? 2 : 2) + 0 : f->height * 87 / 100) : f->height;
        int d = abs(fh - want) * 4;
        if (fsans) d += (weight >= 600) ? 0 : 0;
        else d += abs((weight >= 600 ? 700 : 400) - f->weight) / 50;
        if (d < bd) { bd = d; best = f; }
    }
    if (!best) best = fonts[0];
    if (sans && weight >= 600) {
        /* synthesise a bold MS Sans Serif once per size */
        static Font *bold[16];
        int idx = (int)(best - fonts[0]) >= 0 ? 0 : 0;
        for (int i = 0; i < nfonts && i < 16; i++) if (fonts[i] == best) idx = i;
        if (!bold[idx]) {
            Font *b = malloc(sizeof *b); *b = *best;
            b->weight = 700;
            int ns = (best->maxw + 1 + 7) / 8;
            b->stride = ns; b->maxw = best->maxw + 1;
            b->bits = calloc((size_t)256 * b->height, ns);
            for (int ch = 0; ch < 256; ch++) {
                b->w[ch] = best->w[ch] ? best->w[ch] + 1 : 0;
                for (int y = 0; y < b->height; y++) {
                    for (int x = 0; x < best->w[ch]; x++) {
                        int on = (best->bits[(ch * best->height + y) * best->stride + x / 8] >> (7 - x % 8)) & 1;
                        if (on) for (int dx = 0; dx < 2; dx++) b->bits[(ch * b->height + y) * ns + (x + dx) / 8] |= 0x80 >> ((x + dx) % 8);
                    }
                }
            }
            int tot = 0; for (int c = 'a'; c <= 'z'; c++) tot += b->w[c];
            b->avgw = (tot * 10 / 26 + 5) / 10;
            bold[idx] = b;
        }
        return bold[idx];
    }
    return best;
}
Font *font_default(void) { return fonts[0]; }
int font_text_width(Font *f, const char *s, int n) { int w = 0; for (int i = 0; i < n; i++) w += f->w[(uint8_t)s[i]]; return w; }

/* ================================================================ DCs */
#define MAXDC 512
static DC *dcs[MAXDC];
#define DC_BASE 0x00050000u
DC *dc_get(uint32_t h) {
    if (h < DC_BASE || h >= DC_BASE + MAXDC * 4 || (h & 3)) return NULL;
    return dcs[(h - DC_BASE) / 4];
}
static uint32_t dc_alloc(void) {
    for (int i = 1; i < MAXDC; i++) if (!dcs[i]) {
        DC *d = calloc(1, sizeof *d);
        d->handle = DC_BASE + i * 4;
        d->pen = stock[7]; d->brush = stock[0]; d->font = stock[13]; d->palette = stock[15];
        d->text_color = 0; d->bk_color = 0xFFFFFF; d->bk_mode = 2; d->rop2 = 13; d->stretch_mode = 1;
        d->map_mode = 1; d->win_ex = d->win_ey = d->vp_ex = d->vp_ey = 1; d->poly_fill = 1;
        dcs[i] = d;
        return d->handle;
    }
    plat_fatal("out of DCs");
    return 0;
}
static void dc_free(uint32_t h) {
    DC *d = dc_get(h);
    if (!d) return;
    while (d->saved) { DC *s = d->saved; d->saved = s->saved; free(s); }
    free(d);
    dcs[(h - DC_BASE) / 4] = NULL;
}
uint32_t dc_new_mem(void) {
    uint32_t h = dc_alloc();
    DC *d = dc_get(h);
    d->is_mem = 1;
    d->bitmap = def_bitmap;
    d->surf = gdi_get(def_bitmap)->surf;
    rgn_set(&d->vis, rc_make(0, 0, 1, 1));
    return h;
}
void dc_release(uint32_t h) { dc_free(h); }

/* effective clip in surface coords */
static Rgn eff;
static const Rgn *dc_eff(DC *d) {
    eff = d->vis;
    if (d->has_clip) { Rgn c = d->clip; rgn_offset(&c, d->ox, d->oy); rgn_isect(&eff, &c); }
    if (d->surf) rgn_isect_rc(&eff, rc_make(0, 0, d->surf->w, d->surf->h));
    return &eff;
}
/* logical -> device */
static inline int LX(DC *d, int x) { return d->map_mode == 1 ? x - d->win_ox + d->vp_ox : (int)((int64_t)(x - d->win_ox) * d->vp_ex / (d->win_ex ? d->win_ex : 1)) + d->vp_ox; }
static inline int LY(DC *d, int y) { return d->map_mode == 1 ? y - d->win_oy + d->vp_oy : (int)((int64_t)(y - d->win_oy) * d->vp_ey / (d->win_ey ? d->win_ey : 1)) + d->vp_oy; }
static inline int LW(DC *d, int w) { return d->map_mode == 1 ? w : (int)((int64_t)w * d->vp_ex / (d->win_ex ? d->win_ex : 1)); }
static inline int LH(DC *d, int h) { return d->map_mode == 1 ? h : (int)((int64_t)h * d->vp_ey / (d->win_ey ? d->win_ey : 1)); }
static Rc LR(DC *d, Rc r) { Rc o = { LX(d, r.l), LY(d, r.t), LX(d, r.r), LY(d, r.b) }; if (o.l > o.r) { int t = o.l; o.l = o.r; o.r = t; } if (o.t > o.b) { int t = o.t; o.t = o.b; o.b = t; } return o; }
static inline int DPX(DC *d, int x) { return d->map_mode == 1 ? x - d->vp_ox + d->win_ox : (int)((int64_t)(x - d->vp_ox) * d->win_ex / (d->vp_ex ? d->vp_ex : 1)) + d->win_ox; }
static inline int DPY(DC *d, int y) { return d->map_mode == 1 ? y - d->vp_oy + d->win_oy : (int)((int64_t)(y - d->vp_oy) * d->win_ey / (d->vp_ey ? d->vp_ey : 1)) + d->win_oy; }

static void mark_dirty(DC *d) { if (d->is_window) desktop_dirty(); }

uint8_t dc_color(DC *d, uint32_t cr) {
    (void)d;
    return rgb_to_index(cr);
}

/* ---- primitives in device coords ---- */
static void pix_rop(uint8_t *p, uint8_t c, int rop2) {
    switch (rop2) {
    case 13: *p = c; break;              /* R2_COPYPEN */
    case 1: *p = 0; break;
    case 16: *p = 255; break;
    case 6: *p = ~*p; break;             /* R2_NOT */
    case 7: *p ^= c; break;              /* R2_XORPEN */
    case 11: *p = *p; break;             /* R2_NOP */
    case 9: *p &= c; break;              /* R2_MASKPEN */
    case 15: *p |= c; break;             /* R2_MERGEPEN */
    case 4: *p = ~c; break;              /* R2_NOTCOPYPEN */
    case 10: *p = ~(*p ^ c); break;      /* R2_NOTXORPEN */
    default: *p = c; break;
    }
}
void dc_fill_rect(DC *d, Rc r, uint8_t col) {
    if (!d->surf) return;
    r = rc_off(r, d->ox, d->oy);
    const Rgn *g = dc_eff(d);
    Surf *s = d->surf;
    for (int i = 0; i < g->n; i++) {
        Rc x = rc_isect(r, g->r[i]);
        if (rc_empty(&x)) continue;
        for (int y = x.t; y < x.b; y++) memset(s->pix + (size_t)y * s->pitch + x.l, s->mono ? (col ? 1 : 0) : col, x.r - x.l);
    }
    mark_dirty(d);
}
static void dc_fill_rect_rop(DC *d, Rc r, uint8_t col, int rop2) {
    if (rop2 == 13) { dc_fill_rect(d, r, col); return; }
    if (!d->surf) return;
    r = rc_off(r, d->ox, d->oy);
    const Rgn *g = dc_eff(d);
    for (int i = 0; i < g->n; i++) {
        Rc x = rc_isect(r, g->r[i]);
        for (int y = x.t; y < x.b; y++) for (int xx = x.l; xx < x.r; xx++) pix_rop(d->surf->pix + (size_t)y * d->surf->pitch + xx, col, rop2);
    }
    mark_dirty(d);
}
static uint8_t hatch_bits[6][8] = {
    {0, 0, 0, 0xFF, 0, 0, 0, 0}, {8, 8, 8, 8, 8, 8, 8, 8}, {0x80, 0x40, 0x20, 0x10, 8, 4, 2, 1},
    {1, 2, 4, 8, 0x10, 0x20, 0x40, 0x80}, {8, 8, 8, 0xFF, 8, 8, 8, 8}, {0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81} };
void dc_fill_brush(DC *d, Rc r, GObj *b) {
    if (!b || b->style == 1) return;   /* BS_NULL */
    if (b->style == 0) { dc_fill_rect(d, r, dc_color(d, b->color)); return; }
    if (!d->surf) return;
    r = rc_off(r, d->ox, d->oy);
    const Rgn *g = dc_eff(d);
    uint8_t fg = dc_color(d, b->color), bg = dc_color(d, d->bk_color);
    for (int i = 0; i < g->n; i++) {
        Rc x = rc_isect(r, g->r[i]);
        for (int y = x.t; y < x.b; y++) {
            uint8_t *row = d->surf->pix + (size_t)y * d->surf->pitch;
            for (int xx = x.l; xx < x.r; xx++) {
                int px = (xx - d->ox - d->brush_ox) & 7, py = (y - d->oy - d->brush_oy) & 7;
                if (b->style == 2) {   /* hatch */
                    if ((hatch_bits[b->hatch % 6][py] >> (7 - px)) & 1) row[xx] = fg;
                    else if (d->bk_mode == 2) row[xx] = bg;
                } else if (b->pattern && b->pattern->surf) {
                    Surf *ps = b->pattern->surf;
                    uint8_t v = ps->pix[(py % ps->h) * ps->pitch + (px % ps->w)];
                    row[xx] = ps->mono ? (v ? bg : dc_color(d, d->text_color)) : v;
                } else row[xx] = fg;
            }
        }
    }
    mark_dirty(d);
}
void dc_hline(DC *d, int x0, int x1, int y, uint8_t c) { if (x1 < x0) { int t = x0; x0 = x1; x1 = t; } dc_fill_rect_rop(d, rc_make(x0, y, x1 + 1, y + 1), c, d->rop2); }
void dc_vline(DC *d, int x, int y0, int y1, uint8_t c) { if (y1 < y0) { int t = y0; y0 = y1; y1 = t; } dc_fill_rect_rop(d, rc_make(x, y0, x + 1, y1 + 1), c, d->rop2); }
void dc_frame_rect(DC *d, Rc r, uint8_t c) {
    dc_fill_rect(d, rc_make(r.l, r.t, r.r, r.t + 1), c);
    dc_fill_rect(d, rc_make(r.l, r.b - 1, r.r, r.b), c);
    dc_fill_rect(d, rc_make(r.l, r.t, r.l + 1, r.b), c);
    dc_fill_rect(d, rc_make(r.r - 1, r.t, r.r, r.b), c);
}
static void plot(DC *d, int x, int y, uint8_t c, const Rgn *g) {
    int sx = x + d->ox, sy = y + d->oy;
    for (int i = 0; i < g->n; i++) if (rc_in(&g->r[i], sx, sy)) { pix_rop(d->surf->pix + (size_t)sy * d->surf->pitch + sx, c, d->rop2); return; }
}
void dc_line(DC *d, int x0, int y0, int x1, int y1, GObj *pen) {
    if (!pen || pen->style == 5 || !d->surf) return;   /* PS_NULL */
    uint8_t c = dc_color(d, pen->color);
    int w = pen->width > 1 ? pen->width : 1;
    const Rgn *gg = dc_eff(d); Rgn g = *gg;
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    int n = 0;
    for (;;) {
        if (x0 == x1 && y0 == y1) break;   /* end point excluded */
        int dot = pen->style == 1 ? ((n / 6) & 1) == 0 : pen->style == 2 ? ((n / 2) & 1) == 0 : 1;
        if (dot) {
            if (w == 1) plot(d, x0, y0, c, &g);
            else for (int a = -(w / 2); a < w - w / 2; a++) for (int b = -(w / 2); b < w - w / 2; b++) plot(d, x0 + a, y0 + b, c, &g);
        }
        n++;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
    mark_dirty(d);
}
/* Win95 3D edge */
void dc_edge(DC *d, Rc r, int raised, int thick) {
    uint8_t hi = sys_color_index(20), sh = sys_color_index(16), dk = sys_color_index(21), lt = sys_color_index(22);
    uint8_t a = raised ? hi : sh, b = raised ? dk : hi;
    uint8_t a2 = raised ? lt : dk, b2 = raised ? sh : lt;
    if (!raised && thick) { a = sh; b = hi; a2 = dk; b2 = lt; }
    if (raised && thick) { a = lt; b = dk; a2 = hi; b2 = sh; }
    dc_fill_rect(d, rc_make(r.l, r.t, r.r - 1, r.t + 1), a);
    dc_fill_rect(d, rc_make(r.l, r.t, r.l + 1, r.b - 1), a);
    dc_fill_rect(d, rc_make(r.l, r.b - 1, r.r, r.b), b);
    dc_fill_rect(d, rc_make(r.r - 1, r.t, r.r, r.b), b);
    if (thick) {
        dc_fill_rect(d, rc_make(r.l + 1, r.t + 1, r.r - 2, r.t + 2), a2);
        dc_fill_rect(d, rc_make(r.l + 1, r.t + 1, r.l + 2, r.b - 2), a2);
        dc_fill_rect(d, rc_make(r.l + 1, r.b - 2, r.r - 1, r.b - 1), b2);
        dc_fill_rect(d, rc_make(r.r - 2, r.t + 1, r.r - 1, r.b - 1), b2);
    }
}

static Font *dc_font(DC *d) {
    GObj *f = gdi_get_type(d->font, GO_FONT);
    return (f && f->font) ? f->font : font_default();
}
/* draw text at device coords (x,y = top-left of cell); returns width */
int dc_text_out(DC *d, int x, int y, const char *s, int n, const Rc *opaque, int opaque_fill) {
    Font *f = dc_font(d);
    GObj *fo = gdi_get_type(d->font, GO_FONT);
    int width = font_text_width(f, s, n) + d->text_extra * n;
    if (!d->surf) return width;
    uint8_t fg = dc_color(d, d->text_color), bg = dc_color(d, d->bk_color);
    if (opaque && opaque_fill) dc_fill_rect(d, *opaque, bg);
    else if (d->bk_mode == 2) dc_fill_rect(d, rc_make(x, y, x + width, y + f->height), bg);
    const Rgn *gg = dc_eff(d); Rgn g = *gg;
    if (opaque) { Rgn o; rgn_set(&o, rc_off(*opaque, d->ox, d->oy)); rgn_isect(&g, &o); }
    Rc box = rgn_box(&g);
    int cx = x + d->ox;
    for (int i = 0; i < n; i++) {
        uint8_t ch = (uint8_t)s[i];
        int w = f->w[ch];
        for (int yy = 0; yy < f->height; yy++) {
            int sy = y + d->oy + yy;
            if (sy < box.t || sy >= box.b) continue;
            const uint8_t *row = f->bits + ((size_t)ch * f->height + yy) * f->stride;
            for (int xx = 0; xx < w; xx++) {
                if (!((row[xx >> 3] >> (7 - (xx & 7))) & 1)) continue;
                int sx = cx + xx;
                if (sx < box.l || sx >= box.r) continue;
                for (int k = 0; k < g.n; k++) if (rc_in(&g.r[k], sx, sy)) { d->surf->pix[(size_t)sy * d->surf->pitch + sx] = d->surf->mono ? 0 : fg; break; }
            }
        }
        if (fo && fo->lfUnderline) for (int xx = 0; xx < w; xx++) {
            int sx = cx + xx, sy = y + d->oy + f->ascent + 1;
            for (int k = 0; k < g.n; k++) if (rc_in(&g.r[k], sx, sy)) { d->surf->pix[(size_t)sy * d->surf->pitch + sx] = fg; break; }
        }
        cx += w + d->text_extra;
    }
    mark_dirty(d);
    return width;
}

/* ---- blits ---- */
static inline uint8_t rop3(uint32_t rop, uint8_t P, uint8_t Sv, uint8_t D) {
    uint8_t r = (uint8_t)(rop >> 16), out = 0;
    switch (r) {
    case 0xCC: return Sv;
    case 0xF0: return P;
    case 0x00: return 0;
    case 0xFF: return 0xFF;
    case 0x88: return Sv & D;
    case 0xEE: return Sv | D;
    case 0x66: return Sv ^ D;
    case 0x33: return ~Sv;
    case 0x55: return ~D;
    case 0x5A: return P ^ D;
    case 0xC0: return P & Sv;
    case 0xBB: return ~Sv | D;
    case 0x44: return Sv & ~D;
    case 0x22: return ~Sv & D;
    case 0xB8: return (Sv & P) | (~Sv & D);    /* PSDPxax: transparent mask */
    case 0xE2: return (Sv & D) | (~Sv & P);
    }
    for (int i = 0; i < 8; i++) if (r & (1 << i)) out |= ((i & 4) ? P : ~P) & ((i & 2) ? Sv : ~Sv) & ((i & 1) ? D : ~D);
    return out;
}
void blit(Surf *dst, int dx, int dy, int w, int h, Surf *src, int sx, int sy, uint32_t rop, const Rgn *clip, uint8_t fg, uint8_t bg, GObj *brush) {
    int uses_src = ((rop >> 2) ^ rop) & 0x330000;
    int uses_pat = ((rop >> 4) ^ rop) & 0x0F0000;
    uint8_t pc = 0;
    if (uses_pat && brush) pc = brush->style == 0 ? rgb_to_index(brush->color) : rgb_to_index(brush->color);
    for (int i = 0; i < clip->n; i++) {
        Rc x = rc_isect(rc_make(dx, dy, dx + w, dy + h), clip->r[i]);
        x = rc_isect(x, rc_make(0, 0, dst->w, dst->h));
        if (rc_empty(&x)) continue;
        for (int y = x.t; y < x.b; y++) {
            uint8_t *dr = dst->pix + (size_t)y * dst->pitch;
            int yy = y - dy + sy;
            const uint8_t *sr = NULL;
            if (uses_src) { if (!src || yy < 0 || yy >= src->h) continue; sr = src->pix + (size_t)yy * src->pitch; }
            if ((rop >> 16) == 0xCC && sr && src->mono == dst->mono) {
                int x0 = x.l, x1 = x.r, s0 = x0 - dx + sx;
                if (s0 < 0) { x0 -= s0; s0 = 0; }
                if (s0 + (x1 - x0) > src->w) x1 = x0 + (src->w - s0);
                if (x1 > x0) memcpy(dr + x0, sr + s0, x1 - x0);
                continue;
            }
            for (int xx = x.l; xx < x.r; xx++) {
                uint8_t S = 0;
                if (sr) {
                    int sxx = xx - dx + sx;
                    if (sxx < 0 || sxx >= src->w) continue;
                    S = sr[sxx];
                    if (src->mono && !dst->mono) S = S ? bg : fg;
                    else if (!src->mono && dst->mono) S = (S == bg) ? 1 : 0;
                }
                uint8_t P = pc;
                if (uses_pat && brush && brush->style == 3 && brush->pattern && brush->pattern->surf) {
                    Surf *ps = brush->pattern->surf;
                    uint8_t v = ps->pix[(y & 7) % ps->h * ps->pitch + (xx & 7) % ps->w];
                    P = ps->mono ? (v ? bg : fg) : v;
                }
                if (dst->mono) { P = P ? 1 : 0; uint8_t r = rop3(rop, P ? 0xFF : 0, S ? 0xFF : 0, dr[xx] ? 0xFF : 0); dr[xx] = r & 1; }
                else dr[xx] = rop3(rop, P, S, dr[xx]);
            }
        }
    }
}

/* ================================================================ init */
extern void gdi_stock_init(void);
void gdi_init(void) {
    syspal_init();
    fonts_load();
    for (int i = 0; i < 20; i++) stock[i] = 0;
    /* WHITE_BRUSH 0, LTGRAY 1, GRAY 2, DKGRAY 3, BLACK 4, NULL 5, WHITE_PEN 6, BLACK_PEN 7, NULL_PEN 8,
       OEM_FIXED 10, ANSI_FIXED 11, ANSI_VAR 12, SYSTEM_FONT 13, DEVICE_DEFAULT 14, DEFAULT_PALETTE 15, SYSTEM_FIXED 16, DEFAULT_GUI 17 */
    uint32_t bc[5] = { 0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0 };
    for (int i = 0; i < 5; i++) { stock[i] = mk_stock(GO_BRUSH); gdi_get(stock[i])->color = bc[i]; }
    stock[5] = mk_stock(GO_BRUSH); gdi_get(stock[5])->style = 1;
    stock[6] = mk_stock(GO_PEN); gdi_get(stock[6])->color = 0xFFFFFF; gdi_get(stock[6])->width = 1;
    stock[7] = mk_stock(GO_PEN); gdi_get(stock[7])->color = 0; gdi_get(stock[7])->width = 1;
    stock[8] = mk_stock(GO_PEN); gdi_get(stock[8])->style = 5;
    for (int i = 10; i <= 17; i++) if (i != 15) {
        stock[i] = mk_stock(GO_FONT); GObj *f = gdi_get(stock[i]);
        f->font = font_get("MS Sans Serif", 13, (i == 13) ? 700 : 400); f->lfHeight = 13; f->lfWeight = (i == 13) ? 700 : 400;
        strcpy(f->face, "MS Sans Serif");
    }
    stock[15] = mk_stock(GO_PALETTE);
    { GObj *p = gdi_get(stock[15]); p->npal = 20; for (int i = 0; i < 20; i++) p->pal[i] = static_cols[i]; }
    def_bitmap = mk_stock(GO_BITMAP);
    gdi_get(def_bitmap)->surf = surf_new(1, 1, 1);
    gdi_get(def_bitmap)->bmbpp = 1;
}

/* ================================================================ GDI32 API */
HOSTFN(H_GDI32_GetStockObject) { c->eax = gdi_stock((int)A(0)); RET_STD(1); }
HOSTFN(H_GDI32_DeleteObject) {
    uint32_t h = A(0);
    /* refuse to delete objects selected into a DC (Windows fails too) */
    for (int i = 1; i < MAXDC; i++) if (dcs[i] && (dcs[i]->bitmap == h)) { c->eax = 0; RET_STD(1); return; }
    gdi_delete(h); c->eax = 1; RET_STD(1);
}
HOSTFN(H_GDI32_UnrealizeObject) { c->eax = 1; RET_STD(1); }
HOSTFN(H_GDI32_GetObjectType) {
    GObj *o = gdi_get(A(0));
    static const int t[] = { 0, 1, 2, 6, 7, 5, 8, 3 };
    c->eax = o ? (uint32_t)t[o->type] : (dc_get(A(0)) ? (dc_get(A(0))->is_mem ? 10 : 3) : 0);
    RET_STD(1);
}
HOSTFN(H_GDI32_CreatePen) {
    uint32_t h = gdi_new(GO_PEN); GObj *o = gdi_get(h);
    o->style = (int)A(0); o->width = (int)A(1); o->color = A(2);
    c->eax = h; RET_STD(3);
}
HOSTFN(H_GDI32_ExtCreatePen) {
    uint32_t h = gdi_new(GO_PEN); GObj *o = gdi_get(h);
    o->style = (int)(A(0) & 0xF); o->width = (int)A(1); o->color = A(2) ? RD32(A(2) + 4) : 0;
    c->eax = h; RET_STD(5);
}
HOSTFN(H_GDI32_CreateSolidBrush) { uint32_t h = gdi_new(GO_BRUSH); gdi_get(h)->color = A(0); c->eax = h; RET_STD(1); }
HOSTFN(H_GDI32_CreateHatchBrush) { uint32_t h = gdi_new(GO_BRUSH); GObj *o = gdi_get(h); o->style = 2; o->hatch = (int)A(0); o->color = A(1); c->eax = h; RET_STD(2); }
HOSTFN(H_GDI32_CreatePatternBrush) {
    uint32_t h = gdi_new(GO_BRUSH); GObj *o = gdi_get(h);
    o->style = 3; o->pattern = gdi_get_type(A(0), GO_BITMAP);
    if (o->pattern) { /* copy so the bitmap may be deleted */
        GObj *cp = calloc(1, sizeof *cp); *cp = *o->pattern; cp->stock = 1;
        cp->surf = surf_new(o->pattern->surf->w, o->pattern->surf->h, o->pattern->surf->mono);
        for (int y = 0; y < cp->surf->h; y++) memcpy(cp->surf->pix + y * cp->surf->pitch, o->pattern->surf->pix + y * o->pattern->surf->pitch, cp->surf->w);
        o->pattern = cp;
    }
    c->eax = h; RET_STD(1);
}
HOSTFN(H_GDI32_CreateDIBPatternBrushPt) {
    uint32_t h = gdi_new(GO_BRUSH); GObj *o = gdi_get(h); o->color = 0x808080;
    c->eax = h; RET_STD(2);
}
HOSTFN(H_GDI32_CreateFontIndirectA) {
    uint32_t lf = A(0);
    uint32_t h = gdi_new(GO_FONT); GObj *o = gdi_get(h);
    o->lfHeight = (int32_t)RD32(lf); o->lfWeight = (int32_t)RD32(lf + 16);
    o->lfItalic = RD8(lf + 20); o->lfUnderline = RD8(lf + 21);
    snprintf(o->face, sizeof o->face, "%s", gstr(lf + 28));
    o->font = font_get(o->face, o->lfHeight, o->lfWeight);
    c->eax = h; RET_STD(1);
}
HOSTFN(H_GDI32_GetObjectA) {
    GObj *o = gdi_get(A(0)); uint32_t n = A(1), p = A(2);
    if (!o) { c->eax = 0; RET_STD(3); return; }
    uint8_t buf[64]; memset(buf, 0, sizeof buf); uint32_t sz = 0;
    switch (o->type) {
    case GO_BITMAP: {
        Surf *s = o->surf;
        int bpp = o->bmbpp ? o->bmbpp : 8;
        *(int32_t *)(buf + 4) = s->w; *(int32_t *)(buf + 8) = s->h;
        *(int32_t *)(buf + 12) = bpp == 1 ? ((s->w + 15) / 16) * 2 : (s->w + 1) & ~1;
        *(uint16_t *)(buf + 16) = 1; *(uint16_t *)(buf + 18) = (uint16_t)bpp;
        sz = 24; break;
    }
    case GO_PEN: *(uint32_t *)buf = (uint32_t)o->style; *(int32_t *)(buf + 4) = o->width; *(uint32_t *)(buf + 12) = o->color; sz = 16; break;
    case GO_BRUSH: *(uint32_t *)buf = (uint32_t)o->style; *(uint32_t *)(buf + 4) = o->color; *(uint32_t *)(buf + 8) = (uint32_t)o->hatch; sz = 12; break;
    case GO_FONT: {
        *(int32_t *)buf = o->lfHeight; *(int32_t *)(buf + 16) = o->lfWeight;
        buf[20] = o->lfItalic; buf[21] = o->lfUnderline;
        memcpy(buf + 28, o->face, 32); sz = 60; break;
    }
    case GO_PALETTE: *(uint16_t *)buf = (uint16_t)o->npal; sz = 2; break;
    }
    if (p && n) memcpy(GPTR(p), buf, n < sz ? n : sz);
    c->eax = p ? (n < sz ? n : sz) : sz;
    RET_STD(3);
}

/* bitmaps */
static uint32_t bitmap_new(int w, int h, int bpp) {
    uint32_t hb = gdi_new(GO_BITMAP); GObj *o = gdi_get(hb);
    o->surf = surf_new(w, h, bpp == 1);
    o->bmbpp = bpp == 1 ? 1 : 8;
    if (bpp == 1) memset(o->surf->pix, 0, (size_t)o->surf->pitch * o->surf->h);
    return hb;
}
static void bitmap_set_bits(GObj *o, uint32_t bits, int bpp, int widthbytes) {
    Surf *s = o->surf;
    for (int y = 0; y < s->h; y++) {
        uint32_t row = bits + (uint32_t)(y * widthbytes);
        for (int x = 0; x < s->w; x++) {
            if (bpp == 1) s->pix[y * s->pitch + x] = (RD8(row + x / 8) >> (7 - x % 8)) & 1;
            else s->pix[y * s->pitch + x] = RD8(row + x);
        }
    }
}
HOSTFN(H_GDI32_CreateBitmap) {
    int w = (int)A(0), h = (int)A(1), bpp = (int)A(3);
    uint32_t hb = bitmap_new(w, h, bpp);
    if (A(4)) bitmap_set_bits(gdi_get(hb), A(4), bpp, bpp == 1 ? ((w + 15) / 16) * 2 : ((w * bpp / 8 + 1) & ~1));
    c->eax = hb; RET_STD(5);
}
HOSTFN(H_GDI32_CreateBitmapIndirect) {
    uint32_t p = A(0);
    int w = (int32_t)RD32(p + 4), h = (int32_t)RD32(p + 8), wb = (int32_t)RD32(p + 12), bpp = RD16(p + 18);
    uint32_t hb = bitmap_new(w, h, bpp);
    if (RD32(p + 20)) bitmap_set_bits(gdi_get(hb), RD32(p + 20), bpp, wb);
    c->eax = hb; RET_STD(1);
}
HOSTFN(H_GDI32_CreateCompatibleBitmap) {
    DC *d = dc_get(A(0));
    int mono = d && d->is_mem && d->surf && d->surf->mono;
    c->eax = bitmap_new((int)A(1), (int)A(2), mono ? 1 : 8); RET_STD(3);
}
HOSTFN(H_GDI32_SetBitmapBits) {
    GObj *o = gdi_get_type(A(0), GO_BITMAP);
    if (o) bitmap_set_bits(o, A(2), o->bmbpp, o->bmbpp == 1 ? ((o->surf->w + 15) / 16) * 2 : ((o->surf->w + 1) & ~1));
    c->eax = A(1); RET_STD(3);
}
HOSTFN(H_GDI32_GetBitmapBits) {
    GObj *o = gdi_get_type(A(0), GO_BITMAP);
    uint32_t n = 0;
    if (o) {
        Surf *s = o->surf; int wb = o->bmbpp == 1 ? ((s->w + 15) / 16) * 2 : ((s->w + 1) & ~1);
        for (int y = 0; y < s->h && n + wb <= A(1); y++, n += wb)
            for (int x = 0; x < wb; x++) {
                if (o->bmbpp == 1) { uint8_t b = 0; for (int k = 0; k < 8; k++) if (x * 8 + k < s->w && s->pix[y * s->pitch + x * 8 + k]) b |= 0x80 >> k; WR8(A(2) + n + x, b); }
                else WR8(A(2) + n + x, x < s->w ? s->pix[y * s->pitch + x] : 0);
            }
    }
    c->eax = n; RET_STD(3);
}

/* DIB conversion: header at bmi, bits at guest address. map: colour table -> system index */
typedef struct { int w, h, bpp, topdown, ncolors, compression; uint32_t stride; uint8_t map[256]; } DibInfo;
static int dib_info(uint32_t bmi, int usage, DibInfo *di, DC *d) {
    uint32_t hs = RD32(bmi);
    if (hs == 12) { di->w = RD16(bmi + 4); di->h = (int16_t)RD16(bmi + 6); di->bpp = RD16(bmi + 10); di->compression = 0; di->ncolors = 0; }
    else { di->w = (int32_t)RD32(bmi + 4); di->h = (int32_t)RD32(bmi + 8); di->bpp = RD16(bmi + 14); di->compression = (int)RD32(bmi + 16); di->ncolors = (int)RD32(bmi + 32); }
    di->topdown = di->h < 0; if (di->h < 0) di->h = -di->h;
    if (di->bpp <= 8 && !di->ncolors) di->ncolors = 1 << di->bpp;
    di->stride = (uint32_t)(((di->w * di->bpp + 31) / 32) * 4);
    uint32_t ct = bmi + hs;
    for (int i = 0; i < 256; i++) di->map[i] = (uint8_t)i;
    if (di->bpp <= 8) {
        for (int i = 0; i < di->ncolors && i < 256; i++) {
            if (usage == 1) {  /* DIB_PAL_COLORS: indices into the DC palette (identity-realised) */
                uint16_t ix = RD16(ct + 2 * i);
                GObj *pal = d ? gdi_get_type(d->palette, GO_PALETTE) : NULL;
                if (pal && pal->stock) di->map[i] = (uint8_t)(ix < 10 ? ix : ix >= 10 && ix < 20 ? 236 + ix : ix);
                else di->map[i] = (uint8_t)ix;
            } else {
                uint32_t q = hs == 12 ? (RD8(ct + 3 * i) | RD8(ct + 3 * i + 1) << 8 | RD8(ct + 3 * i + 2) << 16) : RD32(ct + 4 * i);
                uint32_t cr = ((q & 0xFF) << 16) | (q & 0xFF00) | ((q >> 16) & 0xFF);
                di->map[i] = rgb_to_index(cr);
            }
        }
    }
    return di->compression == 0 || di->compression == 3;
}
static uint8_t dib_px(const DibInfo *di, uint32_t bits, int x, int y) {
    uint32_t row = bits + (uint32_t)((di->topdown ? y : di->h - 1 - y) * di->stride);
    switch (di->bpp) {
    case 8: return di->map[RD8(row + x)];
    case 4: return di->map[(RD8(row + x / 2) >> ((x & 1) ? 0 : 4)) & 15];
    case 1: return di->map[(RD8(row + x / 8) >> (7 - (x & 7))) & 1];
    case 16: { uint16_t v = RD16(row + 2 * x); uint32_t cr = ((v >> 10) & 31) << 3 | ((v >> 5) & 31) << 11 | (v & 31) << 19; return rgb_to_index(cr); }
    case 24: { uint32_t a = row + 3 * x; return rgb_to_index(RD8(a + 2) | RD8(a + 1) << 8 | RD8(a) << 16); }
    case 32: { uint32_t v = RD32(row + 4 * x); return rgb_to_index(((v >> 16) & 255) | (v & 0xFF00) | (v & 255) << 16); }
    }
    return 0;
}
/* fast path for 8-bit DIBs with an identity map */
static int map_identity(const DibInfo *di) { if (di->bpp != 8) return 0; for (int i = 0; i < di->ncolors && i < 256; i++) if (di->map[i] != i) return 0; return 1; }

static void dib_to_surf(Surf *s, int dx, int dy, int dw, int dh, const DibInfo *di, uint32_t bits, int sx, int sy, int sw, int sh, const Rgn *clip, uint32_t rop) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    int ident = map_identity(di);
    for (int i = 0; i < clip->n; i++) {
        Rc x = rc_isect(rc_make(dx, dy, dx + dw, dy + dh), clip->r[i]);
        x = rc_isect(x, rc_make(0, 0, s->w, s->h));
        for (int y = x.t; y < x.b; y++) {
            int syy = sy + (int)((int64_t)(y - dy) * sh / dh);
            if (syy < 0 || syy >= di->h) continue;
            uint8_t *dr = s->pix + (size_t)y * s->pitch;
            if (ident && sw == dw && (rop >> 16) == 0xCC) {
                uint32_t row = bits + (uint32_t)((di->topdown ? syy : di->h - 1 - syy) * di->stride);
                int sx0 = sx + (x.l - dx);
                int n = x.r - x.l;
                if (sx0 < 0) continue;
                if (sx0 + n > di->w) n = di->w - sx0;
                if (n > 0) memcpy(dr + x.l, GPTR(row + sx0), n);
                continue;
            }
            for (int xx = x.l; xx < x.r; xx++) {
                int sxx = sx + (int)((int64_t)(xx - dx) * sw / dw);
                if (sxx < 0 || sxx >= di->w) continue;
                uint8_t v = dib_px(di, bits, sxx, syy);
                dr[xx] = (rop >> 16) == 0xCC ? v : rop3(rop, 0, v, dr[xx]);
            }
        }
    }
}
HOSTFN(H_GDI32_StretchDIBits) {
    DC *d = dc_get(A(0));
    int dx = (int32_t)A(1), dy = (int32_t)A(2), dw = (int32_t)A(3), dh = (int32_t)A(4);
    int sx = (int32_t)A(5), sy = (int32_t)A(6), sw = (int32_t)A(7), sh = (int32_t)A(8);
    uint32_t bits = A(9), bmi = A(10), usage = A(11), rop = A(12);
    DibInfo di;
    if (rt_verbose && getenv("EVO_BLTLOG")) rt_log("StretchDIBits dc %X mem %d (%d,%d %dx%d) src (%d,%d %dx%d) bmi bpp %u comp %u usage %u from %08X", A(0), d ? d->is_mem : -1, dx, dy, dw, dh, sx, sy, sw, sh, RD16(bmi + 14), RD32(bmi + 16), usage, RD32(c->esp));
    if (!d || !d->surf || !dib_info(bmi, (int)usage, &di, d)) { c->eax = 0; RET_STD(13); return; }
    /* source y is measured from the bottom for bottom-up DIBs */
    int syt = di.topdown ? sy : di.h - sy - sh;
    Rc r = LR(d, rc_make(dx, dy, dx + dw, dy + dh));
    int flipx = dw < 0, flipy = dh < 0; (void)flipx; (void)flipy;
    dib_to_surf(d->surf, r.l + d->ox, r.t + d->oy, r.r - r.l, r.b - r.t, &di, bits, sx, syt, sw, sh, dc_eff(d), rop);
    mark_dirty(d);
    c->eax = (uint32_t)sh; RET_STD(13);
}
HOSTFN(H_GDI32_SetDIBits) {
    GObj *o = gdi_get_type(A(1), GO_BITMAP); DC *d = dc_get(A(0));
    if (rt_verbose && getenv("EVO_BLTLOG")) rt_log("SetDIBits bmp %X lines %u bpp %u comp %u usage %u from %08X", A(1), A(3), RD16(A(5) + 14), RD32(A(5) + 16), A(6), RD32(c->esp));
    uint32_t start = A(2), lines = A(3), bits = A(4), bmi = A(5), usage = A(6);
    DibInfo di;
    if (!o || !dib_info(bmi, (int)usage, &di, d)) { c->eax = 0; RET_STD(7); return; }
    Surf *s = o->surf;
    for (uint32_t l = 0; l < lines; l++) {
        int dibrow = (int)(start + l);             /* bottom-up scan index */
        int y = di.topdown ? dibrow : s->h - 1 - dibrow;
        if (y < 0 || y >= s->h) continue;
        DibInfo one = di; one.h = 1; one.topdown = 1;
        uint32_t row = bits + l * di.stride;
        for (int x = 0; x < s->w && x < di.w; x++) {
            uint8_t v = dib_px(&one, row, x, 0);
            s->pix[y * s->pitch + x] = s->mono ? (v == rgb_to_index(0xFFFFFF)) : v;
        }
    }
    c->eax = lines; RET_STD(7);
}
HOSTFN(H_GDI32_CreateDIBitmap) {
    uint32_t bih = A(1), init = A(2), bits = A(3), bmi = A(4), usage = A(5);
    if (rt_verbose && getenv("EVO_BLTLOG")) rt_log("CreateDIBitmap %dx%d init %X bpp %u comp %u usage %u from %08X", RD32(bih + 4), RD32(bih + 8), init, bmi ? RD16(bmi + 14) : 0, bmi ? RD32(bmi + 16) : 0, usage, RD32(c->esp));
    int w = (int32_t)RD32(bih + 4), h = (int32_t)RD32(bih + 8); if (h < 0) h = -h;
    uint32_t hb = bitmap_new(w, h, 8);
    if ((init & 4) && bits && bmi) {
        DibInfo di; DC *d = dc_get(A(0));
        if (dib_info(bmi, (int)usage, &di, d)) {
            Rgn all; rgn_set(&all, rc_make(0, 0, w, h));
            dib_to_surf(gdi_get(hb)->surf, 0, 0, w, h, &di, bits, 0, 0, w, h, &all, 0xCC0020);
        }
    }
    if (getenv("EVO_DUMPDIB") && w == 138) {
        Surf *sf = gdi_get(hb)->surf; FILE *f = fopen("run/dbg_dib.ppm", "wb");
        if (f) { fprintf(f, "P6 %d %d 255\n", sf->w, sf->h); for (int y = 0; y < sf->h; y++) for (int x = 0; x < sf->w; x++) { uint32_t q = sys_pal[sf->pix[y * sf->pitch + x]]; fputc(q >> 16, f); fputc((q >> 8) & 255, f); fputc(q & 255, f); } fclose(f); }
        rt_log("dumped dib: bits %08X bmi %08X hs %u first bytes %02X %02X %02X", bits, bmi, RD32(bmi), RD8(bits), RD8(bits + 1), RD8(bits + 2));
    }
    c->eax = hb; RET_STD(6);
}
HOSTFN(H_GDI32_GetDIBits) {
    GObj *o = gdi_get_type(A(1), GO_BITMAP);
    if (rt_verbose && getenv("EVO_BLTLOG")) rt_log("GetDIBits bmp %X (%s %dx%d) start %u lines %u bits %08X bpp %u hdr %u h %d from %08X", A(1), o ? "ok" : "BAD", o ? o->surf->w : 0, o ? o->surf->h : 0, A(2), A(3), A(4), RD16(A(5) + 14), RD32(A(5)), (int32_t)RD32(A(5) + 8), RD32(c->esp));
    uint32_t start = A(2), lines = A(3), bits = A(4), bmi = A(5);
    if (!o) { c->eax = 0; RET_STD(7); return; }
    Surf *s = o->surf;
    if (!bits) {
        WR32(bmi + 4, s->w); WR32(bmi + 8, s->h); WR16(bmi + 12, 1);
        if (!RD16(bmi + 14)) WR16(bmi + 14, 8);
        WR32(bmi + 16, 0); WR32(bmi + 20, ((s->w + 3) & ~3) * s->h);
        c->eax = 1; RET_STD(7); return;
    }
    int bpp = RD16(bmi + 14);
    uint32_t hs = RD32(bmi);
    if (bpp == 8) for (int i = 0; i < 256; i++) { uint32_t p = sys_pal[i]; WR32(bmi + hs + 4 * i, p); }
    uint32_t stride = (uint32_t)(((s->w * bpp + 31) / 32) * 4);
    int td = (int32_t)RD32(bmi + 8) < 0;
    for (uint32_t l = 0; l < lines; l++) {
        int y = td ? (int)(start + l) : s->h - 1 - (int)(start + l);
        if (y < 0 || y >= s->h) continue;
        uint32_t row = bits + l * stride;
        for (int x = 0; x < s->w; x++) {
            uint8_t v = s->pix[y * s->pitch + x];
            if (bpp == 8) WR8(row + x, v);
            else if (bpp == 24) { uint32_t p = sys_pal[v]; WR8(row + 3 * x, p & 255); WR8(row + 3 * x + 1, (p >> 8) & 255); WR8(row + 3 * x + 2, (p >> 16) & 255); }
            else if (bpp == 32) WR32(row + 4 * x, sys_pal[v]);
        }
    }
    c->eax = lines; RET_STD(7);
}

/* DCs */
HOSTFN(H_GDI32_CreateCompatibleDC) { c->eax = dc_new_mem(); RET_STD(1); }
HOSTFN(H_GDI32_CreateDCA) {
    /* "DISPLAY": a DC on the screen; we give a memory DC with screen size */
    uint32_t h = dc_new_mem();
    c->eax = h; RET_STD(4);
}
HOSTFN(H_GDI32_DeleteDC) { dc_free(A(0)); c->eax = 1; RET_STD(1); }
HOSTFN(H_GDI32_SaveDC) {
    DC *d = dc_get(A(0));
    if (!d) { c->eax = 0; RET_STD(1); return; }
    DC *s = malloc(sizeof *s); *s = *d; s->saved = d->saved; d->saved = s; d->saved_depth++;
    c->eax = (uint32_t)d->saved_depth; RET_STD(1);
}
HOSTFN(H_GDI32_RestoreDC) {
    DC *d = dc_get(A(0)); int32_t n = (int32_t)A(1);
    if (!d) { c->eax = 0; RET_STD(2); return; }
    int target = n < 0 ? d->saved_depth + n : n - 1;
    while (d->saved && d->saved_depth > target) {
        DC *s = d->saved;
        uint32_t handle = d->handle; Surf *surf = d->surf; Rgn vis = d->vis; int ox = d->ox, oy = d->oy;
        *d = *s; d->handle = handle; d->vis = vis; d->ox = ox; d->oy = oy;
        if (!d->is_mem) d->surf = surf;
        else { GObj *b = gdi_get_type(d->bitmap, GO_BITMAP); d->surf = b ? b->surf : surf; if (b) rgn_set(&d->vis, rc_make(0, 0, b->surf->w, b->surf->h)); }
        free(s);
    }
    c->eax = 1; RET_STD(2);
}
HOSTFN(H_GDI32_SelectObject) {
    DC *d = dc_get(A(0)); uint32_t h = A(1);
    GObj *o = gdi_get(h);
    if (!d || !o) {
        if (d && h >= 0x10000 && h < 0x20000 && !o) { c->eax = 0; RET_STD(2); return; }
        c->eax = 0; RET_STD(2); return;
    }
    uint32_t old = 0;
    switch (o->type) {
    case GO_PEN: old = d->pen; d->pen = h; break;
    case GO_BRUSH: old = d->brush; d->brush = h; break;
    case GO_FONT: old = d->font; d->font = h; break;
    case GO_BITMAP:
        if (!d->is_mem) { c->eax = 0; RET_STD(2); return; }
        old = d->bitmap; d->bitmap = h; d->surf = o->surf;
        rgn_set(&d->vis, rc_make(0, 0, o->surf->w, o->surf->h));
        break;
    case GO_REGION: {
        d->has_clip = 1; d->clip = o->rgn;
        old = 1; /* SIMPLEREGION */
        break;
    }
    case GO_PALETTE: old = d->palette; d->palette = h; break;
    }
    c->eax = old; RET_STD(2);
}
HOSTFN(H_GDI32_SetTextColor) { DC *d = dc_get(A(0)); uint32_t o = d ? d->text_color : 0; if (d) d->text_color = A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_GetTextColor) { DC *d = dc_get(A(0)); c->eax = d ? d->text_color : 0; RET_STD(1); }
HOSTFN(H_GDI32_SetBkColor) { DC *d = dc_get(A(0)); uint32_t o = d ? d->bk_color : 0; if (d) d->bk_color = A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_GetBkColor) { DC *d = dc_get(A(0)); c->eax = d ? d->bk_color : 0; RET_STD(1); }
HOSTFN(H_GDI32_SetBkMode) { DC *d = dc_get(A(0)); uint32_t o = d ? (uint32_t)d->bk_mode : 0; if (d) d->bk_mode = (int)A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_GetBkMode) { DC *d = dc_get(A(0)); c->eax = d ? (uint32_t)d->bk_mode : 0; RET_STD(1); }
HOSTFN(H_GDI32_SetROP2) { DC *d = dc_get(A(0)); uint32_t o = d ? (uint32_t)d->rop2 : 0; if (d) d->rop2 = (int)A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_GetROP2) { DC *d = dc_get(A(0)); c->eax = d ? (uint32_t)d->rop2 : 0; RET_STD(1); }
HOSTFN(H_GDI32_SetTextAlign) { DC *d = dc_get(A(0)); uint32_t o = d ? (uint32_t)d->text_align : 0; if (d) d->text_align = (int)A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_GetTextAlign) { DC *d = dc_get(A(0)); c->eax = d ? (uint32_t)d->text_align : 0; RET_STD(1); }
HOSTFN(H_GDI32_SetStretchBltMode) { DC *d = dc_get(A(0)); uint32_t o = d ? (uint32_t)d->stretch_mode : 0; if (d) d->stretch_mode = (int)A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_GetStretchBltMode) { DC *d = dc_get(A(0)); c->eax = d ? (uint32_t)d->stretch_mode : 0; RET_STD(1); }
HOSTFN(H_GDI32_SetPolyFillMode) { DC *d = dc_get(A(0)); uint32_t o = d ? (uint32_t)d->poly_fill : 0; if (d) d->poly_fill = (int)A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_GetPolyFillMode) { DC *d = dc_get(A(0)); c->eax = d ? (uint32_t)d->poly_fill : 0; RET_STD(1); }
HOSTFN(H_GDI32_SetMapMode) { DC *d = dc_get(A(0)); uint32_t o = d ? (uint32_t)d->map_mode : 0; if (d) { d->map_mode = (int)A(1); if (A(1) == 1) d->win_ex = d->win_ey = d->vp_ex = d->vp_ey = 1; } c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_GetMapMode) { DC *d = dc_get(A(0)); c->eax = d ? (uint32_t)d->map_mode : 0; RET_STD(1); }
HOSTFN(H_GDI32_SetMapperFlags) { c->eax = 0; RET_STD(2); }
HOSTFN(H_GDI32_SetArcDirection) { c->eax = 1; RET_STD(2); }
HOSTFN(H_GDI32_SetColorAdjustment) { c->eax = 1; RET_STD(2); }
HOSTFN(H_GDI32_SetTextCharacterExtra) { DC *d = dc_get(A(0)); uint32_t o = d ? (uint32_t)d->text_extra : 0; if (d) d->text_extra = (int)A(1); c->eax = o; RET_STD(2); }
HOSTFN(H_GDI32_SetTextJustification) { c->eax = 1; RET_STD(3); }
HOSTFN(H_GDI32_SetBrushOrgEx) { DC *d = dc_get(A(0)); if (A(3) && d) { WR32(A(3), d->brush_ox); WR32(A(3) + 4, d->brush_oy); } if (d) { d->brush_ox = (int32_t)A(1); d->brush_oy = (int32_t)A(2); } c->eax = 1; RET_STD(4); }

#define ORGFN(NAME, fx, fy) \
HOSTFN(H_GDI32_Set##NAME##OrgEx) { DC *d = dc_get(A(0)); if (!d) { c->eax = 0; RET_STD(4); return; } if (A(3)) { WR32(A(3), d->fx); WR32(A(3) + 4, d->fy); } d->fx = (int32_t)A(1); d->fy = (int32_t)A(2); c->eax = 1; RET_STD(4); } \
HOSTFN(H_GDI32_Get##NAME##OrgEx) { DC *d = dc_get(A(0)); if (!d) { c->eax = 0; RET_STD(2); return; } WR32(A(1), d->fx); WR32(A(1) + 4, d->fy); c->eax = 1; RET_STD(2); } \
HOSTFN(H_GDI32_Offset##NAME##OrgEx) { DC *d = dc_get(A(0)); if (!d) { c->eax = 0; RET_STD(4); return; } if (A(3)) { WR32(A(3), d->fx); WR32(A(3) + 4, d->fy); } d->fx += (int32_t)A(1); d->fy += (int32_t)A(2); c->eax = 1; RET_STD(4); }
ORGFN(Window, win_ox, win_oy)
ORGFN(Viewport, vp_ox, vp_oy)
#define EXTFN(NAME, fx, fy) \
HOSTFN(H_GDI32_Set##NAME##ExtEx) { DC *d = dc_get(A(0)); if (!d) { c->eax = 0; RET_STD(4); return; } if (A(3)) { WR32(A(3), d->fx); WR32(A(3) + 4, d->fy); } if (d->map_mode >= 7) { d->fx = (int32_t)A(1); d->fy = (int32_t)A(2); } c->eax = 1; RET_STD(4); } \
HOSTFN(H_GDI32_Get##NAME##ExtEx) { DC *d = dc_get(A(0)); if (!d) { c->eax = 0; RET_STD(2); return; } WR32(A(1), d->fx); WR32(A(1) + 4, d->fy); c->eax = 1; RET_STD(2); } \
HOSTFN(H_GDI32_Scale##NAME##ExtEx) { DC *d = dc_get(A(0)); if (!d) { c->eax = 0; RET_STD(6); return; } if (A(5)) { WR32(A(5), d->fx); WR32(A(5) + 4, d->fy); } if (d->map_mode >= 7 && A(2) && A(4)) { d->fx = d->fx * (int32_t)A(1) / (int32_t)A(2); d->fy = d->fy * (int32_t)A(3) / (int32_t)A(4); } c->eax = 1; RET_STD(6); }
EXTFN(Window, win_ex, win_ey)
EXTFN(Viewport, vp_ex, vp_ey)
HOSTFN(H_GDI32_LPtoDP) { DC *d = dc_get(A(0)); for (uint32_t i = 0; d && i < A(2); i++) { uint32_t p = A(1) + 8 * i; WR32(p, LX(d, (int32_t)RD32(p))); WR32(p + 4, LY(d, (int32_t)RD32(p + 4))); } c->eax = 1; RET_STD(3); }
HOSTFN(H_GDI32_DPtoLP) { DC *d = dc_get(A(0)); for (uint32_t i = 0; d && i < A(2); i++) { uint32_t p = A(1) + 8 * i; WR32(p, DPX(d, (int32_t)RD32(p))); WR32(p + 4, DPY(d, (int32_t)RD32(p + 4))); } c->eax = 1; RET_STD(3); }

HOSTFN(H_GDI32_GetDeviceCaps) {
    static const struct { int i, v; } caps[] = {
        {0, 0x300}, {2, 1}, {4, 240}, {6, 180}, {8, 640}, {10, 480}, {12, 8}, {14, 1}, {16, -1}, {18, 0},
        {20, 0}, {22, 0}, {24, 20}, {26, 0}, {28, 0}, {30, 0}, {32, 0}, {34, 0}, {36, 0}, {38, 0x7E99},
        {40, 36}, {42, 36}, {44, 51}, {88, 96}, {90, 96}, {104, 256}, {106, 20}, {108, 18}, {110, 0},
        {112, 0}, {114, 0}, {116, 60}, {118, 640}, {120, 480},
    };
    int idx = (int)A(1); int v = 0;
    for (size_t i = 0; i < sizeof caps / sizeof caps[0]; i++) if (caps[i].i == idx) v = caps[i].v;
    if (idx == 8) v = screen_w; if (idx == 10) v = screen_h;
    if (idx == 38) v = 0x7E99 | 0x100;   /* RC_PALETTE */
    c->eax = (uint32_t)v; RET_STD(2);
}

/* drawing */
HOSTFN(H_GDI32_MoveToEx) { DC *d = dc_get(A(0)); if (d) { if (A(3)) { WR32(A(3), d->cur_x); WR32(A(3) + 4, d->cur_y); } d->cur_x = (int32_t)A(1); d->cur_y = (int32_t)A(2); } c->eax = d != NULL; RET_STD(4); }
HOSTFN(H_GDI32_GetCurrentPositionEx) { DC *d = dc_get(A(0)); if (d) { WR32(A(1), d->cur_x); WR32(A(1) + 4, d->cur_y); } c->eax = d != NULL; RET_STD(2); }
HOSTFN(H_GDI32_LineTo) {
    DC *d = dc_get(A(0));
    if (d) { dc_line(d, LX(d, d->cur_x), LY(d, d->cur_y), LX(d, (int32_t)A(1)), LY(d, (int32_t)A(2)), gdi_get_type(d->pen, GO_PEN)); d->cur_x = (int32_t)A(1); d->cur_y = (int32_t)A(2); }
    c->eax = d != NULL; RET_STD(3);
}
HOSTFN(H_GDI32_Polyline) {
    DC *d = dc_get(A(0)); uint32_t p = A(1), n = A(2);
    for (uint32_t i = 1; d && i < n; i++) {
        int x0 = (int32_t)RD32(p + 8 * (i - 1)), y0 = (int32_t)RD32(p + 8 * (i - 1) + 4), x1 = (int32_t)RD32(p + 8 * i), y1 = (int32_t)RD32(p + 8 * i + 4);
        dc_line(d, LX(d, x0), LY(d, y0), LX(d, x1), LY(d, y1), gdi_get_type(d->pen, GO_PEN));
    }
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_GDI32_PolylineTo) {
    DC *d = dc_get(A(0)); uint32_t p = A(1), n = A(2);
    for (uint32_t i = 0; d && i < n; i++) {
        int x1 = (int32_t)RD32(p + 8 * i), y1 = (int32_t)RD32(p + 8 * i + 4);
        dc_line(d, LX(d, d->cur_x), LY(d, d->cur_y), LX(d, x1), LY(d, y1), gdi_get_type(d->pen, GO_PEN));
        d->cur_x = x1; d->cur_y = y1;
    }
    c->eax = 1; RET_STD(3);
}
HOSTFN(H_GDI32_PolyBezierTo) { c->eax = 1; RET_STD(3); }
HOSTFN(H_GDI32_PolyDraw) { c->eax = 1; RET_STD(4); }
HOSTFN(H_GDI32_ArcTo) { c->eax = 1; RET_STD(9); }
HOSTFN(H_GDI32_Rectangle) {
    DC *d = dc_get(A(0));
    if (d) {
        Rc r = LR(d, rc_make((int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4)));
        GObj *pen = gdi_get_type(d->pen, GO_PEN);
        int pw = (pen && pen->style != 5) ? (pen->width > 1 ? pen->width : 1) : 0;
        dc_fill_brush(d, rc_make(r.l + pw, r.t + pw, r.r - pw, r.b - pw), gdi_get_type(d->brush, GO_BRUSH));
        if (pw) { uint8_t col = dc_color(d, pen->color); for (int k = 0; k < pw; k++) dc_frame_rect(d, rc_make(r.l + k, r.t + k, r.r - k, r.b - k), col); }
    }
    c->eax = d != NULL; RET_STD(5);
}
HOSTFN(H_GDI32_PatBlt) {
    DC *d = dc_get(A(0)); uint32_t rop = A(5);
    if (d && d->surf) {
        Rc r = LR(d, rc_make((int32_t)A(1), (int32_t)A(2), (int32_t)A(1) + (int32_t)A(3), (int32_t)A(2) + (int32_t)A(4)));
        GObj *b = gdi_get_type(d->brush, GO_BRUSH);
        if (rop == 0xF00021 && b && b->style != 2 && b->style != 3) dc_fill_brush(d, r, b);
        else if (rop == 0xF00021 && b) dc_fill_brush(d, r, b);
        else {
            uint8_t fg = dc_color(d, d->text_color), bg = dc_color(d, d->bk_color);
            blit(d->surf, r.l + d->ox, r.t + d->oy, r.r - r.l, r.b - r.t, NULL, 0, 0, rop, dc_eff(d), fg, bg, b);
            mark_dirty(d);
        }
    }
    c->eax = 1; RET_STD(6);
}
static void do_blt(DC *dd, int dx, int dy, int dw, int dh, DC *sd, int sx, int sy, int sw, int sh, uint32_t rop) {
    if (rt_verbose && getenv("EVO_BLTLOG")) { static int n; if (n++ < 300) rt_log("blt dst hwnd %X mem %d (%d,%d %dx%d) <- src mem %d guest %08X (%d,%d %dx%d) rop %06X vis %d", dd ? dd->hwnd : 0, dd ? dd->is_mem : -1, dx, dy, dw, dh, sd ? sd->is_mem : -1, sd && sd->surf ? sd->surf->gaddr : 0, sx, sy, sw, sh, rop >> 16, dd ? dd->vis.n : -1); }
    if (!dd || !dd->surf) return;
    Rc r = LR(dd, rc_make(dx, dy, dx + dw, dy + dh));
    uint8_t fg = dc_color(dd, dd->text_color), bg = dc_color(dd, dd->bk_color);
    Surf *src = sd ? sd->surf : NULL;
    if (sd && src && src->mono == 0 && dd->surf->mono) bg = dc_color(sd, sd->bk_color);
    int ssx = sd ? LX(sd, sx) + sd->ox : 0, ssy = sd ? LY(sd, sy) + sd->oy : 0;
    int rw = r.r - r.l, rh = r.b - r.t;
    if (sd && (sw != dw || sh != dh) && sw > 0 && sh > 0) {
        /* stretch: nearest neighbour through a temporary */
        Surf *tmp = surf_new(rw, rh, src->mono);
        for (int y = 0; y < rh; y++) {
            int yy = ssy + (int)((int64_t)y * sh / rh);
            if (yy < 0 || yy >= src->h) continue;
            for (int x = 0; x < rw; x++) {
                int xx = ssx + (int)((int64_t)x * sw / rw);
                if (xx >= 0 && xx < src->w) tmp->pix[y * tmp->pitch + x] = src->pix[yy * src->pitch + xx];
            }
        }
        blit(dd->surf, r.l + dd->ox, r.t + dd->oy, rw, rh, tmp, 0, 0, rop, dc_eff(dd), fg, bg, gdi_get_type(dd->brush, GO_BRUSH));
        surf_free(tmp);
    } else {
        if (src == dd->surf) {
            /* overlapping copy on the same surface */
            Surf *tmp = surf_new(rw, rh, src->mono);
            Rgn all; rgn_set(&all, rc_make(0, 0, rw, rh));
            blit(tmp, 0, 0, rw, rh, src, ssx, ssy, 0xCC0020, &all, 0, 0, NULL);
            blit(dd->surf, r.l + dd->ox, r.t + dd->oy, rw, rh, tmp, 0, 0, rop, dc_eff(dd), fg, bg, gdi_get_type(dd->brush, GO_BRUSH));
            surf_free(tmp);
        } else
            blit(dd->surf, r.l + dd->ox, r.t + dd->oy, rw, rh, src, ssx, ssy, rop, dc_eff(dd), fg, bg, gdi_get_type(dd->brush, GO_BRUSH));
    }
    mark_dirty(dd);
}
extern int layout_on;
HOSTFN(H_GDI32_BitBlt) {
    /* The MDI client's background ("Evolution" globe + title, 640x480) is centered on the client.
     * In the 3DS layout the client spans both screens (400x660), so the picture straddled the gap
     * and the 320-wide bottom view cut it. Draw it at half size filling the bottom screen. */
    if (layout_on && RD32(c->esp) == 0x0043AE1Du && A(3) == 640 && A(4) == 480) {
        DC *d = dc_get(A(0));
        if (d && !d->is_mem) {
            /* globe centred on the bottom screen: at half size it spans x 43-264 / y 39-222 of the
             * picture, centre (154.5, 130.5): 6 px right, 10 px up (the 20 source rows above are empty) */
            Wnd *mw = wnd_get(d->hwnd); int cx = 0, cy = 0;   /* client origin on the desktop */
            if (mw) { wnd_abs_origin(mw, &cx, &cy); cx += mw->client.l; cy += mw->client.t; }
            do_blt(d, 6 - cx, 240 - cy, 320 - 6, 240 - 10, dc_get(A(5)), (int32_t)A(6), (int32_t)A(7) + 20, 640 - 12, 480 - 20, A(8));
            c->eax = 1; RET_STD(9); return;
        }
    }
    do_blt(dc_get(A(0)), (int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4), dc_get(A(5)), (int32_t)A(6), (int32_t)A(7), (int32_t)A(3), (int32_t)A(4), A(8));
    c->eax = 1; RET_STD(9);
}
HOSTFN(H_GDI32_StretchBlt) {
    do_blt(dc_get(A(0)), (int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4), dc_get(A(5)), (int32_t)A(6), (int32_t)A(7), (int32_t)A(8), (int32_t)A(9), A(10));
    c->eax = 1; RET_STD(11);
}
HOSTFN(H_GDI32_GetPixel) {
    DC *d = dc_get(A(0)); int x = LX(d, (int32_t)A(1)) + d->ox, y = LY(d, (int32_t)A(2)) + d->oy;
    if (!d || !d->surf || x < 0 || y < 0 || x >= d->surf->w || y >= d->surf->h) { c->eax = 0xFFFFFFFFu; RET_STD(3); return; }
    uint8_t v = d->surf->pix[y * d->surf->pitch + x];
    c->eax = d->surf->mono ? (v ? 0xFFFFFF : 0) : index_to_colorref(v); RET_STD(3);
}

/* text */
static void text_pos(DC *d, int *x, int *y, int width) {
    Font *f = dc_font(d);
    int ta = d->text_align;
    if (ta & 1) { *x = d->cur_x; *y = d->cur_y; }   /* TA_UPDATECP: logical cur pos */
    int dx = LX(d, *x), dy = LY(d, *y);
    if ((ta & 6) == 6) dx -= width / 2; else if (ta & 2) dx -= width;
    if ((ta & 0x18) == 0x18) dy -= f->ascent; else if (ta & 8) dy -= f->height;
    if (ta & 1) d->cur_x += width;
    *x = dx; *y = dy;
}
HOSTFN(H_GDI32_TextOutA) {
    DC *d = dc_get(A(0)); int x = (int32_t)A(1), y = (int32_t)A(2); const char *s = S(3); int n = (int32_t)A(4);
    if (d && n > 0) { int w = font_text_width(dc_font(d), s, n); text_pos(d, &x, &y, w); dc_text_out(d, x, y, s, n, NULL, 0); }
    c->eax = 1; RET_STD(5);
}
HOSTFN(H_GDI32_ExtTextOutA) {
    DC *d = dc_get(A(0)); int x = (int32_t)A(1), y = (int32_t)A(2); uint32_t opt = A(3); uint32_t prc = A(4);
    const char *s = S(5); int n = (int32_t)A(6);
    if (d) {
        Rc r; int has = 0;
        if (prc && (opt & 6)) { r = LR(d, grect(prc)); has = 1; }
        int w = n > 0 ? font_text_width(dc_font(d), s, n) : 0;
        text_pos(d, &x, &y, w);
        if (has && (opt & 2) && n <= 0) dc_fill_rect(d, r, dc_color(d, d->bk_color));
        if (n > 0) {
            if (has) {
                int obm = d->bk_mode;
                if (opt & 2) { dc_fill_rect(d, r, dc_color(d, d->bk_color)); d->bk_mode = 1; }
                dc_text_out(d, x, y, s, n, (opt & 4) ? &r : NULL, 0);
                d->bk_mode = obm;
            } else dc_text_out(d, x, y, s, n, NULL, 0);
        }
    }
    c->eax = 1; RET_STD(8);
}
HOSTFN(H_GDI32_GetTextExtentPoint32A) {
    DC *d = dc_get(A(0)); Font *f = d ? dc_font(d) : font_default();
    int w = font_text_width(f, S(1), (int32_t)A(2)) + (d ? d->text_extra * (int32_t)A(2) : 0);
    WR32(A(3), w); WR32(A(3) + 4, f->height);
    c->eax = 1; RET_STD(4);
}
HOSTFN(H_GDI32_GetTextExtentPointA) { H_GDI32_GetTextExtentPoint32A(c); }
HOSTFN(H_GDI32_GetCharWidthA) {
    DC *d = dc_get(A(0)); Font *f = d ? dc_font(d) : font_default();
    for (uint32_t ch = A(1); ch <= A(2) && ch < 256; ch++) WR32(A(3) + 4 * (ch - A(1)), f->w[ch]);
    c->eax = 1; RET_STD(4);
}
HOSTFN(H_GDI32_GetTextMetricsA) {
    DC *d = dc_get(A(0)); Font *f = d ? dc_font(d) : font_default(); uint32_t p = A(1);
    memset(GPTR(p), 0, 53);
    WR32(p, f->height); WR32(p + 4, f->ascent); WR32(p + 8, f->descent);
    WR32(p + 12, !strcmp(f->face, "MS Sans Serif") ? 2 : f->height / 8);
    WR32(p + 16, 0); WR32(p + 20, f->avgw); WR32(p + 24, f->maxw); WR32(p + 28, f->weight);
    WR32(p + 36, 96); WR32(p + 40, 96);
    WR8(p + 44, 32); WR8(p + 45, 255); WR8(p + 46, '?'); WR8(p + 47, ' ');
    WR8(p + 51, 0x22);   /* variable pitch, swiss */
    c->eax = 1; RET_STD(2);
}
HOSTFN(H_GDI32_GetTextFaceA) {
    DC *d = dc_get(A(0)); GObj *fo = d ? gdi_get_type(d->font, GO_FONT) : NULL;
    const char *face = fo && fo->face[0] ? fo->face : "MS Sans Serif";
    if (A(2)) gstrcpy(A(2), face, A(1));
    c->eax = (uint32_t)strlen(face); RET_STD(3);
}
HOSTFN(H_GDI32_EnumFontFamiliesA) { c->eax = 1; RET_STD(4); }

/* palettes */
HOSTFN(H_GDI32_CreatePalette) {
    uint32_t lp = A(0);
    uint32_t h = gdi_new(GO_PALETTE); GObj *o = gdi_get(h);
    o->npal = RD16(lp + 2); if (o->npal > 256) o->npal = 256;
    for (int i = 0; i < o->npal; i++) { uint32_t e = RD32(lp + 4 + 4 * i); o->pal[i] = ((e & 0xFF) << 16) | (e & 0xFF00) | ((e >> 16) & 0xFF); o->palflags[i] = (uint8_t)(e >> 24); }
    c->eax = h; RET_STD(1);
}
HOSTFN(H_GDI32_GetPaletteEntries) {
    GObj *o = gdi_get_type(A(0), GO_PALETTE); uint32_t first = A(1), n = A(2), p = A(3);
    if (!o) { c->eax = 0; RET_STD(4); return; }
    if (!p) { c->eax = (uint32_t)o->npal; RET_STD(4); return; }
    uint32_t k = 0;
    for (; k < n && first + k < (uint32_t)o->npal; k++) { uint32_t v = o->pal[first + k]; WR32(p + 4 * k, ((v >> 16) & 255) | (v & 0xFF00) | ((v & 255) << 16) | ((uint32_t)o->palflags[first + k] << 24)); }
    c->eax = k; RET_STD(4);
}
HOSTFN(H_GDI32_GetSystemPaletteEntries) {
    uint32_t first = A(1), n = A(2), p = A(3);
    if (!p) { c->eax = 256; RET_STD(4); return; }
    for (uint32_t k = 0; k < n && first + k < 256; k++) { uint32_t v = sys_pal[first + k]; WR32(p + 4 * k, ((v >> 16) & 255) | (v & 0xFF00) | ((v & 255) << 16)); }
    c->eax = n; RET_STD(4);
}
HOSTFN(H_GDI32_GetNearestPaletteIndex) {
    GObj *o = gdi_get_type(A(0), GO_PALETTE); uint32_t cr = A(1);
    int best = 0, bd = 1 << 30;
    int r = cr & 255, g = (cr >> 8) & 255, b = (cr >> 16) & 255;
    for (int i = 0; o && i < o->npal; i++) {
        int dr = r - (int)((o->pal[i] >> 16) & 255), dg = g - (int)((o->pal[i] >> 8) & 255), db = b - (int)(o->pal[i] & 255);
        int d = dr * dr + dg * dg + db * db; if (d < bd) { bd = d; best = i; }
    }
    c->eax = (uint32_t)best; RET_STD(2);
}
HOSTFN(H_GDI32_GetNearestColor) { c->eax = index_to_colorref(rgb_to_index(A(1))); RET_STD(2); }
HOSTFN(H_GDI32_SelectPalette) { DC *d = dc_get(A(0)); uint32_t o = d ? d->palette : 0; if (d && gdi_get_type(A(1), GO_PALETTE)) d->palette = A(1); c->eax = o; RET_STD(3); }
HOSTFN(H_GDI32_RealizePalette) {
    DC *d = dc_get(A(0)); GObj *o = d ? gdi_get_type(d->palette, GO_PALETTE) : NULL;
    if (rt_verbose && o && !o->stock) rt_log("RealizePalette n=%d [0]=%06X [10]=%06X [100]=%06X flags10=%X", o->npal, o->pal[0], o->pal[10], o->pal[100], o->palflags[10]);
    uint32_t n = 0;
    if (o && !o->stock) {
        /* identity realisation of the non-static entries */
        for (int i = 10; i < o->npal && i < 246; i++) { sys_pal[i] = o->pal[i]; n++; }
        if (o->npal <= 236 && o->npal > 0) { for (int i = 0; i < o->npal && i + 10 < 246; i++) sys_pal[i + 10] = o->pal[i]; }
        sys_pal_serial++; desktop_dirty();
    }
    c->eax = n; RET_STD(1);
}

/* regions and clipping */
static uint32_t rgn_new_rc(Rc r) { uint32_t h = gdi_new(GO_REGION); rgn_set(&gdi_get(h)->rgn, r); return h; }
HOSTFN(H_GDI32_CreateRectRgn) { c->eax = rgn_new_rc(rc_make((int32_t)A(0), (int32_t)A(1), (int32_t)A(2), (int32_t)A(3))); RET_STD(4); }
HOSTFN(H_GDI32_CreateRectRgnIndirect) { c->eax = rgn_new_rc(grect(A(0))); RET_STD(1); }
HOSTFN(H_GDI32_SetRectRgn) { GObj *o = gdi_get_type(A(0), GO_REGION); if (o) rgn_set(&o->rgn, rc_make((int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4))); c->eax = o != NULL; RET_STD(5); }
HOSTFN(H_GDI32_OffsetRgn) { GObj *o = gdi_get_type(A(0), GO_REGION); if (o) rgn_offset(&o->rgn, (int32_t)A(1), (int32_t)A(2)); c->eax = o ? (o->rgn.n ? (o->rgn.n > 1 ? 3 : 2) : 1) : 0; RET_STD(3); }
HOSTFN(H_GDI32_CombineRgn) {
    GObj *d = gdi_get_type(A(0), GO_REGION), *a = gdi_get_type(A(1), GO_REGION), *b = gdi_get_type(A(2), GO_REGION);
    if (!d || !a) { c->eax = 0; RET_STD(4); return; }
    Rgn r = a->rgn;
    switch (A(3)) {
    case 1: if (b) rgn_isect(&r, &b->rgn); break;     /* AND */
    case 2: if (b) rgn_union(&r, &b->rgn); break;     /* OR */
    case 3: if (b) { Rgn i = r; rgn_isect(&i, &b->rgn); Rgn u = r; rgn_union(&u, &b->rgn); rgn_sub(&u, &i); r = u; } break;  /* XOR */
    case 4: if (b) rgn_sub(&r, &b->rgn); break;       /* DIFF */
    case 5: break;                                    /* COPY */
    }
    d->rgn = r;
    c->eax = r.n ? (r.n > 1 ? 3 : 2) : 1; RET_STD(4);
}
HOSTFN(H_GDI32_GetRegionData) {
    GObj *o = gdi_get_type(A(0), GO_REGION); uint32_t n = A(1), p = A(2);
    uint32_t need = 32 + 16 * (o ? o->rgn.n : 0);
    if (!o) { c->eax = 0; RET_STD(3); return; }
    if (p && n >= need) {
        WR32(p, 32); WR32(p + 4, 1); WR32(p + 8, o->rgn.n); WR32(p + 12, 16 * o->rgn.n); prect(p + 16, rgn_box(&o->rgn));
        for (int i = 0; i < o->rgn.n; i++) prect(p + 32 + 16 * i, o->rgn.r[i]);
    }
    c->eax = need; RET_STD(3);
}
HOSTFN(H_GDI32_SelectClipRgn) {
    DC *d = dc_get(A(0)); GObj *o = gdi_get_type(A(1), GO_REGION);
    if (d) { if (o) { d->has_clip = 1; d->clip = o->rgn; } else d->has_clip = 0; }
    c->eax = 2; RET_STD(2);
}
HOSTFN(H_GDI32_ExtSelectClipRgn) {
    DC *d = dc_get(A(0)); GObj *o = gdi_get_type(A(1), GO_REGION); uint32_t mode = A(2);
    if (d) {
        if (!o && mode == 5) d->has_clip = 0;
        else if (o) {
            if (!d->has_clip || mode == 5) { d->clip = o->rgn; d->has_clip = 1; }
            else if (mode == 1) rgn_isect(&d->clip, &o->rgn);
            else if (mode == 2) rgn_union(&d->clip, &o->rgn);
            else if (mode == 4) rgn_sub(&d->clip, &o->rgn);
        }
    }
    c->eax = 2; RET_STD(3);
}
HOSTFN(H_GDI32_SelectClipPath) { c->eax = 0; RET_STD(2); }
static void ensure_clip(DC *d) {
    if (!d->has_clip) { d->clip = d->vis; rgn_offset(&d->clip, -d->ox, -d->oy); d->has_clip = 1; }
}
HOSTFN(H_GDI32_IntersectClipRect) {
    DC *d = dc_get(A(0));
    if (d) { ensure_clip(d); rgn_isect_rc(&d->clip, LR(d, rc_make((int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4)))); }
    c->eax = 2; RET_STD(5);
}
HOSTFN(H_GDI32_ExcludeClipRect) {
    DC *d = dc_get(A(0));
    if (d) { ensure_clip(d); rgn_sub_rc(&d->clip, LR(d, rc_make((int32_t)A(1), (int32_t)A(2), (int32_t)A(3), (int32_t)A(4)))); }
    c->eax = 2; RET_STD(5);
}
HOSTFN(H_GDI32_OffsetClipRgn) { DC *d = dc_get(A(0)); if (d && d->has_clip) rgn_offset(&d->clip, (int32_t)A(1), (int32_t)A(2)); c->eax = 2; RET_STD(3); }
HOSTFN(H_GDI32_GetClipBox) {
    DC *d = dc_get(A(0));
    if (!d) { c->eax = 0; RET_STD(2); return; }
    Rgn e = *dc_eff(d); rgn_offset(&e, -d->ox, -d->oy);
    Rc b = rgn_box(&e);
    /* back to logical */
    Rc l = { DPX(d, b.l), DPY(d, b.t), DPX(d, b.r), DPY(d, b.b) };
    prect(A(1), l);
    c->eax = e.n ? (e.n > 1 ? 3 : 2) : 1; RET_STD(2);
}
HOSTFN(H_GDI32_GetClipRgn) {
    DC *d = dc_get(A(0)); GObj *o = gdi_get_type(A(1), GO_REGION);
    if (!d || !o || !d->has_clip) { c->eax = 0; RET_STD(2); return; }
    o->rgn = d->clip; c->eax = 1; RET_STD(2);
}
HOSTFN(H_GDI32_PtVisible) {
    DC *d = dc_get(A(0));
    int x = LX(d, (int32_t)A(1)) + d->ox, y = LY(d, (int32_t)A(2)) + d->oy;
    const Rgn *g = dc_eff(d); int v = 0;
    for (int i = 0; i < g->n; i++) if (rc_in(&g->r[i], x, y)) v = 1;
    c->eax = (uint32_t)v; RET_STD(3);
}
HOSTFN(H_GDI32_RectVisible) {
    DC *d = dc_get(A(0));
    Rc r = rc_off(LR(d, grect(A(1))), d->ox, d->oy);
    const Rgn *g = dc_eff(d); int v = 0;
    for (int i = 0; i < g->n; i++) { Rc x = rc_isect(r, g->r[i]); if (!rc_empty(&x)) v = 1; }
    c->eax = (uint32_t)v; RET_STD(2);
}

/* printing / metafiles: unsupported */
HOSTFN(H_GDI32_Escape) { c->eax = 0; RET_STD(5); }
HOSTFN(H_GDI32_StartDocA) { c->eax = 0; RET_STD(2); }
HOSTFN(H_GDI32_EndDoc) { c->eax = 0; RET_STD(1); }
HOSTFN(H_GDI32_AbortDoc) { c->eax = 0; RET_STD(1); }
HOSTFN(H_GDI32_StartPage) { c->eax = 0; RET_STD(1); }
HOSTFN(H_GDI32_EndPage) { c->eax = 0; RET_STD(1); }
HOSTFN(H_GDI32_SetAbortProc) { c->eax = 0; RET_STD(2); }
HOSTFN(H_GDI32_CreateMetaFileA) { c->eax = 0; RET_STD(1); }
HOSTFN(H_GDI32_CloseMetaFile) { c->eax = 0; RET_STD(1); }
HOSTFN(H_GDI32_DeleteMetaFile) { c->eax = 1; RET_STD(1); }
HOSTFN(H_GDI32_CopyMetaFileA) { c->eax = 0; RET_STD(2); }
HOSTFN(H_GDI32_PlayMetaFile) { c->eax = 1; RET_STD(2); }
HOSTFN(H_GDI32_PlayMetaFileRecord) { c->eax = 1; RET_STD(4); }
HOSTFN(H_GDI32_EnumMetaFile) { c->eax = 1; RET_STD(4); }

void gdi_bitmap_from_dib(uint32_t *out, uint32_t bmi, uint32_t bits, int w, int h) {
    uint32_t hb = bitmap_new(w, h, 8);
    DibInfo di;
    if (dib_info(bmi, 0, &di, NULL)) {
        Rgn all; rgn_set(&all, rc_make(0, 0, w, h));
        dib_to_surf(gdi_get(hb)->surf, 0, 0, w, h, &di, bits, 0, 0, w, h, &all, 0xCC0020);
    }
    *out = hb;
}
