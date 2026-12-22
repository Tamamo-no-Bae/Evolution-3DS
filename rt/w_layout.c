/* Two-screen layout for the 3DS (also previewable on PC with EVO_LAYOUT=3ds).
 *
 * The desktop becomes 400 x (240 + BOT_H):
 *   rows   0..239  top screen    : Globe (left) + Creature Command (right) + status strip
 *   rows 240..     bottom screen : the window being used (Map by default, an info window,
 *                                  or a dialog), shown 1:1 through a 320x240 view that pans
 * Info windows that are not on the bottom screen are parked off the desktop (still open).
 * Buttons: see layout_button().
 */
#include "w.h"
#include <string.h>
#include <strings.h>

#define TOP_H 240
#define BOT_W 320
#define BOT_H 420
#define PARK_X 3000
extern uint32_t dc_new_mem(void);

int layout_on;
volatile int layout_pan_x, layout_pan_y;
static uint32_t bottom_info;           /* MDI child shown on the bottom screen (0 = map) */
static uint32_t prev_info;             /* the one before it: back to it when bottom_info goes away */
static uint32_t last_content;          /* to reset panning when the bottom content changes */
static int in_layout;

extern void wnd_show(Wnd *w, int cmd);
extern void wnd_bring_top(Wnd *w);
extern void wnd_activate(Wnd *w);
extern uint32_t menu_select_popup(uint32_t bar, uint32_t owner, int x, int y, const char **names, int nnames);

void layout_init(void) {
#ifdef __3DS__
    layout_on = 1;
#else
    const char *e = getenv("EVO_LAYOUT");
    layout_on = e && !strcmp(e, "3ds");
#endif
    if (layout_on) { screen_w = 400; screen_h = TOP_H + BOT_H; }
}

/* ---------------------------------------------------------------- classification */
enum { K_OTHER, K_FRAME, K_MAP, K_GLOBE, K_CC, K_INFO, K_DIALOG, K_PROGRESS };
static Wnd *mdi_client_of(Wnd *frame) {
    for (Wnd *c = wnd_get(frame->first_child); c; c = wnd_get(c->next_sib)) if (c->cls && !strcmp(c->cls->name, "MDIClient")) return c;
    return NULL;
}
static Wnd *main_frame(void) {
    extern Wnd *desk_window(void);
    for (Wnd *w = wnd_get(desk_window()->first_child); w; w = wnd_get(w->next_sib))
        if (!(w->style & 0x40000000u) && mdi_client_of(w)) return w;
    return NULL;
}
static int is_popup_ui(Wnd *w) {
    return w->cls && (!strcmp(w->cls->name, "ComboLBox") || !strcmp(w->cls->name, "#32768") || !strcmp(w->cls->name, "tooltips_class32"));
}
static int kind_of(Wnd *w) {
    if (!w) return K_OTHER;
    if (w->exstyle & 0x40) {
        if (!strncmp(w->text, "Map", 3)) return K_MAP;
        if (!strcmp(w->text, "Globe")) return K_GLOBE;
        if (!strncmp(w->text, "Creature Command", 16)) return K_CC;
        if (!strncmp(w->text, "Updating", 8)) return K_PROGRESS;   /* "Updating the World" (every 4 MY) */
        return K_INFO;
    }
    if (!(w->style & 0x40000000u)) {
        if (mdi_client_of(w)) return K_FRAME;
        if (is_popup_ui(w)) return K_OTHER;
        return K_DIALOG;
    }
    return K_OTHER;
}
static Wnd *bottom_dialog(void) {
    extern Wnd *desk_window(void);
    for (Wnd *w = wnd_get(desk_window()->first_child); w; w = wnd_get(w->next_sib))
        if (w->visible && kind_of(w) == K_DIALOG) return w;
    return NULL;
}
static Wnd *map_window(void) {
    Wnd *f = main_frame(); Wnd *mc = f ? mdi_client_of(f) : NULL;
    if (!mc) return NULL;
    for (Wnd *c = wnd_get(mc->first_child); c; c = wnd_get(c->next_sib)) if (kind_of(c) == K_MAP) return c;
    return NULL;
}

/* ---------------------------------------------------------------- placement */
/* client rect (screen coords) -> window rect in parent coords */
static Rc win_for_client(Wnd *w, Rc cl) {
    int W = w->rect.r - w->rect.l, H = w->rect.b - w->rect.t;
    Rc r = rc_make(cl.l - w->client.l, cl.t - w->client.t, cl.r + (W - w->client.r), cl.b + (H - w->client.b));
    Wnd *p = wnd_get(w->parent);
    if (p && (w->style & 0x40000000u)) {
        int px, py; wnd_abs_origin(p, &px, &py);
        r = rc_off(r, -(px + p->client.l), -(py + p->client.t));
    }
    return r;
}
static int want_rect(Wnd *w, Rc *out) {
    int k = kind_of(w);
    int cw = w->client.r - w->client.l, ch = w->client.b - w->client.t;
    switch (k) {
    case K_FRAME: {
        /* frame client = whole desktop: caption and menu bar sit above row 0 */
        int W = w->rect.r - w->rect.l, H = w->rect.b - w->rect.t;
        *out = rc_make(-w->client.l, -w->client.t, -w->client.l + screen_w + (W - (w->client.r - w->client.l)), -w->client.t + screen_h + (H - (w->client.b - w->client.t)));
        return 1;
    }
    case K_MAP:
        if (bottom_info || w != map_window()) *out = win_for_client(w, rc_make(PARK_X, TOP_H, PARK_X + BOT_W, TOP_H + 240));
        else *out = win_for_client(w, rc_make(0, TOP_H, BOT_W, TOP_H + 240));
        return 1;
    case K_GLOBE: *out = win_for_client(w, rc_make(0, 0, cw, ch)); return 1;
    case K_CC: *out = win_for_client(w, rc_make(400 - cw, 0, 400, ch)); return 1;
    case K_PROGRESS: {   /* top screen, above the status strip; the map stays on the bottom */
        int x = cw < 400 ? (400 - cw) / 2 : 0, y = TOP_H - 16 - ch - 2;
        *out = win_for_client(w, rc_make(x, y, x + cw, y + ch));
        return 1;
    }
    case K_INFO: {
        int x = cw < BOT_W ? (BOT_W - cw) / 2 : 0;
        if (w->hwnd == bottom_info) *out = win_for_client(w, rc_make(x, TOP_H, x + cw, TOP_H + ch));
        else *out = win_for_client(w, rc_make(PARK_X, TOP_H, PARK_X + cw, TOP_H + ch));
        return 1;
    }
    case K_DIALOG: {
        int W = w->rect.r - w->rect.l, H = w->rect.b - w->rect.t;
        int x = W < BOT_W ? (BOT_W - W) / 2 : 0, y = TOP_H + (H < 240 ? (240 - H) / 2 : 0);
        *out = rc_make(x, y, x + W, y + H);
        return 1;
    }
    }
    return 0;
}
/* called by wnd_set_pos: force the layout's position/size */
void layout_adjust_pos(Wnd *w, int *x, int *y, int *cx, int *cy, int *flags) {
    if (!layout_on || in_layout) return;
    Rc r;
    if (!want_rect(w, &r)) return;
    int k = kind_of(w);
    *x = r.l; *y = r.t;
    *flags &= ~2;
    if (k == K_MAP || k == K_FRAME) { *cx = r.r - r.l; *cy = r.b - r.t; *flags &= ~1; }
}
static void place(Wnd *w) {
    Rc r;
    if (!want_rect(w, &r)) return;
    if (r.l == w->rect.l && r.t == w->rect.t && r.r == w->rect.r && r.b == w->rect.b) return;
    in_layout = 1;
    wnd_set_pos(w, r.l, r.t, r.r - r.l, r.b - r.t, 4 | 0x10);
    in_layout = 0;
}
void layout_update(void) {
    if (!layout_on) return;
    Wnd *f = main_frame();
    if (f) {
        if (f->maximized) { f->maximized = 0; f->style &= ~0x01000000u; }
        place(f);
        Wnd *mc = mdi_client_of(f);
        /* no sunken edge on the MDI client: it drew a pale line around the top screen and down the
         * bottom screen's left side (visible behind the "Evolution" globe before a game is loaded) */
        if (mc && (mc->exstyle & 0x200)) {
            mc->exstyle &= ~0x200u;
            wnd_set_pos(mc, mc->rect.l, mc->rect.t, mc->rect.r - mc->rect.l, mc->rect.b - mc->rect.t, 4 | 0x10 | 0x20);
            desktop_dirty();
        }
        /* "Updating the World" is created untitled (taken for an info window), then titled: back to
         * the window that was on the bottom screen, not to the map (HW report 2026-12-09) */
        /* also when hidden: after a load the game shows an untitled message window (taken for an
         * info window) and then hides it - the bottom screen stayed black until the D-pad (HW 12-09) */
        if (bottom_info && (!wnd_get(bottom_info) || !wnd_get(bottom_info)->visible || kind_of(wnd_get(bottom_info)) != K_INFO)) {
            Wnd *p = wnd_get(prev_info);
            bottom_info = (p && p->visible && kind_of(p) == K_INFO) ? prev_info : 0;
            prev_info = 0;
        }
        if (mc) for (Wnd *c = wnd_get(mc->first_child); c; c = wnd_get(c->next_sib)) {
            if (c->maximized) { c->maximized = 0; c->style &= ~0x01000000u; }
            /* the medium globe does not fit next to Creature Command: use the game's small globe */
            static int globe_small;
            if (!globe_small && kind_of(c) == K_GLOBE) { globe_small = 1; wnd_post(f->hwnd, 0x111, 32897, 0); }
            place(c);
        }
    }
    Wnd *d = bottom_dialog();
    if (d) place(d);
    /* pan reset when the bottom content changes */
    uint32_t content = d ? d->hwnd : (bottom_info ? bottom_info : 1);
    if (content != last_content) { last_content = content; layout_pan_x = 0; layout_pan_y = 0; desktop_dirty(); }
}
/* An info window wider than the bottom screen (Tree of Life clade view: 376 wide) is drawn scaled
 * down to the screen width (HW report 2026-12-09: did not fit). Returns the scale (16.16; 0x10000 =
 * 1:1) and the client origin on the desktop, which stays fixed. Touches are mapped back. */
int layout_scale_of(Wnd *w, int *ox, int *oy) {
    if (!layout_on || !w || w->hwnd != bottom_info || bottom_dialog()) return 0x10000;
    int cw = w->client.r - w->client.l;
    if (cw <= BOT_W) return 0x10000;
    int ax, ay; wnd_abs_origin(w, &ax, &ay);
    *ox = ax + w->client.l; *oy = ay + w->client.t;
    return (BOT_W << 16) / cw;
}
/* the area of the bottom content (screen coords), for pan limits */
static Rc bottom_content(void) {
    Wnd *d = bottom_dialog();
    int ax, ay;
    if (d) { wnd_abs_origin(d, &ax, &ay); return rc_make(ax, ay, ax + d->rect.r - d->rect.l, ay + d->rect.b - d->rect.t); }
    Wnd *w = wnd_get(bottom_info);
    if (w) {
        int ox, oy, sc = layout_scale_of(w, &ox, &oy);
        if (sc != 0x10000) return rc_make(ox, oy, ox + (int)(((int64_t)(w->client.r - w->client.l) * sc) >> 16), oy + (int)(((int64_t)(w->client.b - w->client.t) * sc) >> 16));
        wnd_abs_origin(w, &ax, &ay); return rc_off(w->client, ax, ay);
    }
    return rc_make(0, TOP_H, BOT_W, TOP_H + 240);
}
static void pan_by(int dx, int dy) {
    Rc c = bottom_content();
    int mx = c.r - BOT_W > 0 ? c.r - BOT_W : 0, my = c.b - TOP_H - 240 > 0 ? c.b - TOP_H - 240 : 0;
    int nx = layout_pan_x + dx, ny = layout_pan_y + dy;
    if (nx > mx) nx = mx; if (ny > my) ny = my; if (nx < 0) nx = 0; if (ny < 0) ny = 0;
    if (nx != layout_pan_x || ny != layout_pan_y) { layout_pan_x = nx; layout_pan_y = ny; desktop_dirty(); }
}

/* Areas of the desktop that are on screen: the top screen and the bottom view. Rows below the view
 * (the desktop is 660 high) are composed only while a dialog is open: its overview thumbnail on the
 * top screen is drawn from them. Returns 0 = compose everything. */
int layout_visible_rects(Rc *out) {
    if (!layout_on || bottom_dialog()) return 0;
    out[0] = rc_make(0, 0, screen_w, TOP_H);
    out[1] = rc_make(layout_pan_x, TOP_H + layout_pan_y, layout_pan_x + BOT_W, TOP_H + layout_pan_y + 240);
    return 2;
}
/* composition clip for a layered window */
Rc layout_clip(Wnd *w, Rc clip) {
    if (!layout_on) return clip;
    int k = kind_of(w);
    if (k == K_CC) return rc_isect(clip, rc_make(0, 0, 400, TOP_H - 16));
    if (k == K_GLOBE) {
        /* the globe sits left of Creature Command; never draw over it */
        int cx = 400; Wnd *f = main_frame(); Wnd *mc = f ? mdi_client_of(f) : NULL;
        if (mc) for (Wnd *c = wnd_get(mc->first_child); c; c = wnd_get(c->next_sib)) if (kind_of(c) == K_CC) { int ax, ay; wnd_abs_origin(c, &ax, &ay); cx = ax + c->client.l; }
        return rc_isect(clip, rc_make(0, 0, cx, TOP_H - 16));
    }
    if (k == K_MAP || k == K_INFO || k == K_DIALOG) return rc_isect(clip, rc_make(0, TOP_H, screen_w, screen_h));
    if (k == K_PROGRESS) return rc_isect(clip, rc_make(0, 0, 400, TOP_H - 16));
    return clip;
}
/* keep popups (menus, combo lists) inside the visible bottom screen */
void layout_clamp_popup(int *x, int *y, int w, int h) {
    if (!layout_on) return;
    int vx = layout_pan_x, vy = TOP_H + layout_pan_y;
    if (*x + w > vx + BOT_W) *x = vx + BOT_W - w;
    if (*y + h > vy + 240) *y = vy + 240 - h;
    if (*x < vx) *x = vx;
    if (*y < vy) *y = vy;
}

int layout_cheats_unlocked;
static uint32_t notice_until;
static char tile_text[128];   /* last map tile under the stylus (from the status bar's pane 0) */
/* status strip on the top screen: the status bar's text panes */
static void draw_status(Surf *desk) {
    Wnd *f = main_frame(); if (!f) return;
    Wnd *sb = NULL;
    for (Wnd *c = wnd_get(f->first_child); c; c = wnd_get(c->next_sib)) if (c->cls && !strcmp(c->cls->name, "msctls_statusbar32")) sb = c;
    char text[256] = "";
    if (sb) {
        uint32_t buf = g_calloc(256);
        for (int i = 0; i < 6; i++) {
            uint32_t r = wnd_send(sb->hwnd, 0x402, (uint32_t)i, buf);
            if (!(r & 0xFFFF)) continue;
            if (i == 0) {   /* pane 0: the map's hover text ("Swamp, 40ÅãC (26m above sea level)"): keep it for the tile box */
                const char *t = gstr(buf);
                if (strstr(t, "sea level") && strcmp(t, tile_text)) { snprintf(tile_text, sizeof tile_text, "%s", t); }
                continue;
            }
            if (text[0]) strncat(text, "  |  ", sizeof text - strlen(text) - 1);
            strncat(text, gstr(buf), sizeof text - strlen(text) - 1);
        }
        g_free(buf);
    }
    if (notice_until && plat_ticks_ms() < notice_until) strcpy(text, "Cheats unlocked: SELECT > Cheats...");
    else if (notice_until) { notice_until = 0; desktop_dirty(); }
    uint32_t hdc = dc_new_mem(); DC *d = dc_get(hdc);
    d->surf = desk; d->bitmap = 0; rgn_set(&d->vis, rc_make(0, TOP_H - 16, 400, TOP_H));
    dc_fill_rect(d, rc_make(0, TOP_H - 16, 400, TOP_H), sys_color_index(15));
    dc_fill_rect(d, rc_make(0, TOP_H - 16, 400, TOP_H - 15), sys_color_index(16));
    d->bk_mode = 1; d->text_color = 0; d->font = gdi_stock(17);
    dc_text_out(d, 4, TOP_H - 15, text, (int)strlen(text), NULL, 0);
    dc_release(hdc);
}
/* button legend in the free top-left corner under the globe */
static void draw_legend(Surf *desk) {
    Wnd *f = main_frame(); Wnd *mc = f ? mdi_client_of(f) : NULL;
    int top = -1, right = 160;
    if (mc) for (Wnd *c = wnd_get(mc->first_child); c; c = wnd_get(c->next_sib)) {
        int ax, ay; wnd_abs_origin(c, &ax, &ay);
        if (kind_of(c) == K_GLOBE && c->visible) top = ay + c->client.b;
        if (kind_of(c) == K_CC && c->visible) right = ax + c->client.l;
    }
    if (!f || top < 0 || top > TOP_H - 16 - 60 || right < 100) return;
    if (mc) for (Wnd *c = wnd_get(mc->first_child); c; c = wnd_get(c->next_sib)) if (kind_of(c) == K_PROGRESS && c->visible) return;
    static const char *lines[] = { "A evolution info  X find", "Y tree of life  B back", "L+A species  L+X list", "L+Y bestiary  L+B world", "L/R zoom  SELECT menu", "START pause  D-pad map", "L+touch: right click" };
    uint32_t hdc = dc_new_mem(); DC *d = dc_get(hdc);
    d->surf = desk; d->bitmap = 0;
    Rc box = rc_make(0, top + 2, right - 2, TOP_H - 17);
    rgn_set(&d->vis, box);
    dc_fill_rect(d, box, rgb_to_index(0));
    d->bk_mode = 1; d->text_color = 0xC0C0C0; d->font = gdi_stock(17);
    int y = box.t + 3;
    for (int i = 0; i < (int)(sizeof lines / sizeof lines[0]) && y + 13 <= box.b; i++, y += 13) dc_text_out(d, 4, y, lines[i], (int)strlen(lines[i]), NULL, 0);
    dc_release(hdc);
}
/* A dialog bigger than the bottom screen (New Game, Game Over, ...): the top screen
 * shows all of it scaled down, with a frame around the part on the bottom screen. */
static void draw_dialog_overview(Surf *desk) {
    Wnd *dlg = bottom_dialog();
    if (!dlg) return;
    int dx = dlg->rect.l, dy = dlg->rect.t, dw = dlg->rect.r - dlg->rect.l, dh = dlg->rect.b - dlg->rect.t;
    if (dw <= BOT_W && dh <= TOP_H) return;
    if (dx < 0) { dw += dx; dx = 0; }
    if (dx + dw > desk->w) dw = desk->w - dx;
    if (dy + dh > desk->h) dh = desk->h - dy;
    if (dw <= 0 || dh <= 0 || dy < TOP_H) return;
    int area_t = 14, area_h = TOP_H - 17 - area_t;
    uint8_t bg = (uint8_t)rgb_to_index(0), fr = (uint8_t)rgb_to_index(0x00FFFF);
    for (int y = 0; y < TOP_H - 17; y++) memset(desk->pix + (size_t)y * desk->pitch, bg, (size_t)desk->w);
    /* scale (16.16) to fit, never enlarge */
    int sc = (area_h << 16) / dh; if ((400 << 16) / dw < sc) sc = (400 << 16) / dw; if (sc > 0x10000) sc = 0x10000;
    int ow = (dw * sc) >> 16, oh = (dh * sc) >> 16, ox = (400 - ow) / 2, oy = area_t;
    for (int y = 0; y < oh; y++) {
        const uint8_t *src = desk->pix + (size_t)(dy + ((y << 16) / sc)) * desk->pitch + dx;
        uint8_t *dst = desk->pix + (size_t)(oy + y) * desk->pitch + ox;
        for (int x = 0; x < ow; x++) dst[x] = src[(x << 16) / sc];
    }
    /* the bottom-screen view in overview coordinates */
    int vl = ((layout_pan_x - dx) * sc) >> 16, vt = ((TOP_H + layout_pan_y - dy) * sc) >> 16;
    int vr = vl + ((BOT_W * sc) >> 16), vb = vt + ((240 * sc) >> 16);
    if (vl < 0) vl = 0; if (vt < 0) vt = 0; if (vr > ow - 1) vr = ow - 1; if (vb > oh - 1) vb = oh - 1;
    for (int x = vl; x <= vr; x++) { desk->pix[(size_t)(oy + vt) * desk->pitch + ox + x] = fr; desk->pix[(size_t)(oy + vb) * desk->pitch + ox + x] = fr; }
    for (int y = vt; y <= vb; y++) { desk->pix[(size_t)(oy + y) * desk->pitch + ox + vl] = fr; desk->pix[(size_t)(oy + y) * desk->pitch + ox + vr] = fr; }
    uint32_t hdc = dc_new_mem(); DC *d = dc_get(hdc);
    d->surf = desk; d->bitmap = 0;
    rgn_set(&d->vis, rc_make(0, 0, 400, area_t));
    d->bk_mode = 1; d->text_color = 0xC0C0C0; d->font = gdi_stock(17);
    static const char hint[] = "Circle pad: scroll the window below  D-pad: map";
    dc_text_out(d, 4, 1, hint, (int)strlen(hint), NULL, 0);
    dc_release(hdc);
}
/* Tile box: the PC game shows the terrain, temperature and height of the tile under the mouse in
 * the status bar. Touching the map does the same; the last text is shown on the top screen over
 * Creature Command's button row (those buttons are on the bottom screen now). */
static int game_running(void);
static void draw_tile_box(Surf *desk) {
    Wnd *f = main_frame(); Wnd *mc = f ? mdi_client_of(f) : NULL;
    if (!mc || !tile_text[0] || !game_running()) return;
    Wnd *cc = NULL;
    for (Wnd *c = wnd_get(mc->first_child); c; c = wnd_get(c->next_sib)) if (kind_of(c) == K_CC && c->visible) cc = c;
    if (!cc) return;
    /* union of the move/stay/attack/clear buttons inside Creature Command */
    Rc u = { 9999, 9999, -9999, -9999 };
    Wnd *dlg = wnd_get(cc->first_child);
    for (Wnd *b = dlg ? wnd_get(dlg->first_child) : NULL; b; b = wnd_get(b->next_sib)) {
        if (!b->cls || strcmp(b->cls->name, "Button")) continue;
        if (strcasecmp(b->text, "move") && strcasecmp(b->text, "stay") && strcasecmp(b->text, "attack") && strcasecmp(b->text, "clear")) continue;
        int ax, ay; wnd_abs_origin(b, &ax, &ay);
        if (ax < u.l) u.l = ax; if (ay < u.t) u.t = ay;
        if (ax + (b->rect.r - b->rect.l) > u.r) u.r = ax + (b->rect.r - b->rect.l);
        if (ay + (b->rect.b - b->rect.t) > u.b) u.b = ay + (b->rect.b - b->rect.t);
    }
    if (u.r <= u.l || u.b > TOP_H - 16) return;
    uint32_t hdc = dc_new_mem(); DC *d = dc_get(hdc);
    d->surf = desk; d->bitmap = 0; rgn_set(&d->vis, u);
    dc_fill_rect(d, u, rgb_to_index(0));
    d->bk_mode = 1; d->font = gdi_stock(17);
    char l1[128], l2[128] = "";
    snprintf(l1, sizeof l1, "%s", tile_text);
    char *p = strchr(l1, '('); if (p) { snprintf(l2, sizeof l2, "%s", p); while (p > l1 && p[-1] == ' ') p--; *p = 0; }
    d->text_color = 0x00FFFF; dc_text_out(d, u.l + 4, u.t + 2, "Tile:", 5, NULL, 0);
    d->text_color = 0xFFFFFF; dc_text_out(d, u.l + 40, u.t + 2, l1, (int)strlen(l1), NULL, 0);
    d->text_color = 0xC0C0C0; dc_text_out(d, u.l + 40, u.t + 16, l2, (int)strlen(l2), NULL, 0);
    dc_release(hdc);
}
static void draw_cmd_buttons(Surf *desk);
void layout_overlay(Surf *desk) {
    if (!layout_on) return;
    draw_legend(desk);
    draw_status(desk);
    draw_tile_box(desk);
    draw_dialog_overview(desk);
    draw_cmd_buttons(desk);
}

/* ---------------------------------------------------------------- input */
/* a game is loaded: world [0x501AB8] and document [0x501ABC] exist. The game's own menus gray
 * out world commands without one (UPDATE_COMMAND_UI); buttons bypass that, and e.g. F3 then
 * builds its window from a NULL document (divide by zero at 0x42BFB7). */
int menu_cmd_enabled(uint32_t bar, uint32_t owner, uint32_t id);
extern int draw_text(DC *d, const char *s, int n, Rc *r, uint32_t fmt, int calc_only);
static int game_running(void) { return RD32(0x501AB8) != 0 && RD32(0x501ABC) != 0; }
static void frame_command(uint32_t id) {
    Wnd *f = main_frame();
    if (f) wnd_post(f->hwnd, 0x111, id, 0);
}
static void activate_map(void) {
    Wnd *m = map_window(); Wnd *f = main_frame(); Wnd *mc = f ? mdi_client_of(f) : NULL;
    if (m && mc && mc->mdi_active != m->hwnd) wnd_send(mc->hwnd, 0x222, m->hwnd, 0);
}
/* On-screen command buttons in the bottom-right corner of the bottom screen while the map is
 * there: Move / Stay / Attack / Clear (the Command menu; Creature Command's own buttons are on
 * the top screen, which cannot be touched). A command the game has disabled is ignored. */
static const struct { const char *label; uint32_t cmd; } cmd_btns[] = {
    { "Move", 32772 }, { "Stay", 32773 }, { "Attack", 32771 }, { "Clear", 32774 } };
#define N_CMDB 4
#define CMDB_W 42
#define CMDB_H 18
static int cmdb_pressed = -1, cmdb_captured;
static int cmdb_enabled[N_CMDB] = { 1, 1, 1, 1 };
static int cmd_buttons_shown(void) { return layout_on && game_running() && !bottom_info && !bottom_dialog() && map_window(); }
static Rc cmdb_rect(int i) {   /* bottom-screen coordinates */
    int x0 = BOT_W - N_CMDB * CMDB_W - 2;
    return rc_make(x0 + i * CMDB_W, 240 - CMDB_H - 2, x0 + (i + 1) * CMDB_W - 2, 240 - 2);
}
static void draw_cmd_buttons(Surf *desk) {
    if (!cmd_buttons_shown()) return;
    int ox = layout_pan_x, oy = TOP_H + layout_pan_y;
    uint32_t hdc = dc_new_mem(); DC *d = dc_get(hdc);
    d->surf = desk; d->bitmap = 0;
    rgn_set(&d->vis, rc_make(ox, oy, ox + BOT_W, oy + 240));
    d->bk_mode = 1; d->font = gdi_stock(17);
    uint8_t face = sys_color_index(15), hi = sys_color_index(20), sh = sys_color_index(16), dk = (uint8_t)rgb_to_index(0);
    for (int i = 0; i < N_CMDB; i++) {
        Rc r = rc_off(cmdb_rect(i), ox, oy);
        int down = i == cmdb_pressed;
        dc_fill_rect(d, r, face);
        dc_fill_rect(d, rc_make(r.l, r.t, r.r, r.t + 1), down ? dk : hi);
        dc_fill_rect(d, rc_make(r.l, r.t, r.l + 1, r.b), down ? dk : hi);
        dc_fill_rect(d, rc_make(r.l, r.b - 1, r.r, r.b), down ? hi : dk);
        dc_fill_rect(d, rc_make(r.r - 1, r.t, r.r, r.b), down ? hi : dk);
        if (!down) { dc_fill_rect(d, rc_make(r.l + 1, r.b - 2, r.r - 1, r.b - 1), sh); dc_fill_rect(d, rc_make(r.r - 2, r.t + 1, r.r - 1, r.b - 1), sh); }
        Rc tr = rc_off(r, down, down);
        if (!cmdb_enabled[i]) { Rc er = rc_off(tr, 1, 1); d->text_color = 0xFFFFFF; draw_text(d, cmd_btns[i].label, -1, &er, 0x25, 0); }
        d->text_color = cmdb_enabled[i] ? 0 : 0x808080;
        draw_text(d, cmd_btns[i].label, -1, &tr, 0x25, 0);   /* DT_CENTER | DT_VCENTER | DT_SINGLELINE */
    }
    dc_release(hdc);
}
static int cmdb_at(int bx, int by) {
    for (int i = 0; i < N_CMDB; i++) { Rc r = cmdb_rect(i); if (bx >= r.l && bx < r.r && by >= r.t && by < r.b) return i; }
    return -1;
}
/* Tile box follows the selected creature: the game has no "tile of the selected creature" text,
 * only the hover text for a map point. Find the selection brackets (bright cyan) in the map view
 * and send the view a mouse move to their centre, twice a second while the stylus is up. Follows
 * after a tap on the selected creature or a selection change without a tap (Find, Creature List);
 * a tap elsewhere shows that tile instead. */
static int touch_now, tap_pending, follow = 1, last_bx = -1, last_by = -1;
static int tap_x, tap_y;   /* desktop */
/* Selection signature: a hash of Creature Command's name line (control 1035, painted by the game:
 * the Static controls have no text). Changes when another creature is selected. */
static uint32_t cc_signature(void) {
    Wnd *f = main_frame(); Wnd *mc = f ? mdi_client_of(f) : NULL; if (!mc) return 0;
    for (Wnd *c = wnd_get(mc->first_child); c; c = wnd_get(c->next_sib)) if (kind_of(c) == K_CC) {
        Wnd *lay = wnd_layer(c); if (!lay || !lay->surf) return 0;
        Wnd *dlg = wnd_get(c->first_child);
        for (Wnd *b = dlg ? wnd_get(dlg->first_child) : NULL; b; b = wnd_get(b->next_sib)) if (b->id == 1035) {
            int bx, by, lx, ly; wnd_abs_origin(b, &bx, &by); wnd_abs_origin(lay, &lx, &ly);
            int x0 = bx - lx, y0 = by - ly, w = b->rect.r - b->rect.l, h = b->rect.b - b->rect.t;
            Surf *sf = lay->surf; uint32_t hsh = 2166136261u;
            for (int y = y0; y < y0 + h; y++) { if (y < 0 || y >= sf->h) continue;
                for (int x = x0; x < x0 + w; x++) if (x >= 0 && x < sf->w) hsh = (hsh ^ sf->pix[(size_t)y * sf->pitch + x]) * 16777619u; }
            return hsh;
        }
        return 0;
    }
    return 0;
}
static void tile_follow(void) {
    Wnd *frame = map_window(); if (!frame) return;
    Wnd *view = wnd_get(frame->first_child); if (!view) return;
    Wnd *lay = wnd_layer(view); if (!lay || !lay->surf) return;
    int vx, vy, lx, ly; wnd_abs_origin(view, &vx, &vy); wnd_abs_origin(lay, &lx, &ly);
    int ox = vx - lx, oy = vy - ly, w = view->rect.r - view->rect.l, h = view->rect.b - view->rect.t;
    Surf *sf = lay->surf;
    int x0 = 9999, y0 = 9999, x1 = -1, y1 = -1, n = 0;
    for (int y = 0; y < h; y++) {
        int sy = oy + y; if (sy < 0 || sy >= sf->h) continue;
        const uint8_t *row = sf->pix + (size_t)sy * sf->pitch;
        for (int x = 0; x < w; x++) {
            int sx = ox + x; if (sx < 0 || sx >= sf->w) continue;
            if (sys_pal[row[sx]] == 0x00FFFF) { n++; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
        }
    }
    if (rt_verbose) { static int k; if (k++ < 6) rt_log("tile_follow: view %dx%d at layer off %d,%d surf %dx%d cyan %d box %d,%d-%d,%d follow %d", w, h, ox, oy, sf->w, sf->h, n, x0, y0, x1, y1, follow); }
    /* another creature selected (tap, Find, Creature List): Creature Command shows a new name.
     * (Was: the brackets jumping > 48 px, which also happened when the creature walked or the map
     * scrolled - a tapped tile's text was replaced by the old creature's again; HW report 2026-12-09.) */
    static uint32_t sig; uint32_t now_sig = cc_signature();
    int sel_changed = now_sig != sig;
    if (sel_changed) { if (rt_verbose) rt_log("tile_follow: selection signature %08X", now_sig); sig = now_sig; }
    int have = !(n < 8 || x1 - x0 > 96 || y1 - y0 > 96);
    if (tap_pending) {   /* the tap has been processed: was it on the selected creature? */
        tap_pending = 0;
        int tx = tap_x - vx, ty = tap_y - vy;
        follow = have && tx >= x0 - 6 && tx <= x1 + 6 && ty >= y0 - 6 && ty <= y1 + 6;
        if (!follow) return;   /* a tile was tapped: keep showing it */
    } else if (sel_changed) follow = 1;
    if (!have) { last_bx = last_by = -1; return; }
    int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    last_bx = cx; last_by = cy;
    if (follow) { extern void wnd_fake_mouse_move(int sx, int sy); wnd_fake_mouse_move(vx + cx, vy + cy); }
}
/* from the game's message loop (guest UI thread): refresh the buttons' enabled state */
void layout_idle(void) {
    { static uint32_t lastf; uint32_t now = plat_ticks_ms();
      if (now - lastf >= 500 && !touch_now && cmd_buttons_shown()) { lastf = now; tile_follow(); } }
    static uint32_t last;
    uint32_t now = plat_ticks_ms();
    if (now - last < 500 || !cmd_buttons_shown()) return;
    last = now;
    Wnd *f = main_frame(); if (!f) return;
    int changed = 0;
    for (int i = 0; i < N_CMDB; i++) {
        int e = menu_cmd_enabled(f->menu, f->hwnd, cmd_btns[i].cmd);
        if (e != cmdb_enabled[i]) { cmdb_enabled[i] = e; changed = 1; }
    }
    if (changed) desktop_dirty();
}
/* bottom-screen touch events: 1 = taken by the command buttons */
int layout_touch_intercept(int type, int bx, int by) {
    if (type == PEV_TOUCHDOWN) { touch_now = 1; tap_pending = cmd_buttons_shown(); tap_x = layout_pan_x + bx; tap_y = TOP_H + layout_pan_y + by; }
    else if (type == PEV_TOUCHUP) touch_now = 0;
    if (type == PEV_TOUCHDOWN) {
        if (!cmd_buttons_shown()) return 0;
        int i = cmdb_at(bx, by); if (i < 0) return 0;
        cmdb_pressed = i; cmdb_captured = 1; tap_pending = 0; desktop_dirty();
        return 1;
    }
    if (!cmdb_captured) return 0;
    if (type == PEV_TOUCHUP) {
        int i = cmdb_pressed; cmdb_captured = 0; cmdb_pressed = -1; desktop_dirty();
        Wnd *f = main_frame();
        if (i >= 0 && cmdb_at(bx, by) == i && f && game_running() && menu_cmd_enabled(f->menu, f->hwnd, cmd_btns[i].cmd)) {
            activate_map(); frame_command(cmd_btns[i].cmd);
        }
    }
    return 1;
}
void layout_show_on_bottom(uint32_t hwnd) {
    Wnd *w = wnd_get(hwnd);
    int k = kind_of(w);
    if (k == K_INFO) { if (bottom_info != hwnd) prev_info = bottom_info; bottom_info = hwnd; }
    else if (k == K_MAP) { bottom_info = 0; prev_info = 0; }
    else return;
    layout_update();
    desktop_dirty();
}
/* MDI activation hook: a newly activated info window comes to the bottom screen */
void layout_on_mdiactivate(uint32_t hwnd) {
    if (!layout_on || in_layout) return;
    Wnd *w = wnd_get(hwnd);
    if (kind_of(w) == K_INFO && bottom_info != hwnd) { prev_info = bottom_info; bottom_info = hwnd; layout_update(); }
}

enum { B_A = 1, B_B = 2, B_X = 4, B_Y = 8, B_L = 16, B_R = 32, B_START = 64, B_SELECT = 128, B_UP = 256, B_DOWN = 512, B_LEFT = 1024, B_RIGHT = 2048, B_LMOD = 4096 };
static void key_tap(int vk) {
    PEvent e; (void)e;
    extern void layout_key(int type, int vk);
    layout_key(PEV_KEYDOWN, vk); layout_key(PEV_KEYUP, vk);
}
/* ---------------------------------------------------------------- cheats dialog
 * The game removes its Cheat menu at startup, but the handlers are still in the
 * frame's message map: the buttons post those commands. They act on the creature
 * selected on the map, so the dialog closes after each one. */
extern Wnd *wnd_create_dialog_shell(uint32_t cn, uint32_t tn, uint32_t style, uint32_t exstyle, int x, int y, int cx, int cy, uint32_t owner, uint32_t hinst, uint32_t dlgproc);
extern uint32_t create_window_ex_raw(uint32_t exstyle, uint32_t clsp, uint32_t namep, uint32_t style, int32_t x, int32_t y, int32_t cx, int32_t cy, uint32_t parent, uint32_t menu, uint32_t hinst, uint32_t param);
static uint32_t cheat_dlg;
/* The original cheat codes (typed into a hidden box behind the Find dialog)
 * are checked at 0x44527F: xospawn and xobfam call the frame's Spawn/Boost
 * handlers, xocontrolmagic / xofeedmeseymouria / xokewldewdz call 0x444EE0 /
 * 0x444DF0 / 0x445360, which ignore their this pointer (they read globals).
 * era: the debug menu's "Change Era" handlers (0x4146C0..) post 0x7FA (the Game
 * Over screen) to the frame before calling World::SetEra, so that cheat ends
 * the game. The dialog calls SetEra (0x4AD8F0, this = [0x501AB8]) alone. */
static const struct { const char *label; uint32_t cmd, era, fn; int grp; } cheats[] = {
    { "Take control of species", 0, 0, 0x444EE0, 0 }, { "Spawn selected critter", 32874, 0, 0, 0 },
    { "Population to 999", 32910, 0, 0, 0 }, { "Feeding map", 0, 0, 0x444DF0, 0 },
    { "Developer heads", 0, 0, 0x445360, 0 },
    { "Insta-evolve critter...", 32875, 0, 0, 1 }, { "Kill selected critter", 32883, 0, 0, 1 },
    { "Raise era-change chance", 32938, 0, 0, 1 }, { "Trigger a disaster", 32795, 0, 0, 1 },
    { "Carboniferous", 32877, 1, 0, 2 }, { "Permian", 32878, 2, 0, 2 }, { "Early Mesozoic", 32879, 3, 0, 2 },
    { "Cretaceous", 32882, 4, 0, 2 }, { "Cenozoic", 32881, 5, 0, 2 },
};
#define N_CHEATS ((int)(sizeof cheats / sizeof cheats[0]))
HOSTFN(H_cheat_dlgproc) {
    uint32_t hwnd = ARG(0), msg = ARG(1), wp = ARG(2);
    if (msg == 0x111) {
        uint32_t id = wp & 0xFFFF;
        wnd_destroy(hwnd); cheat_dlg = 0;
        if (id >= 100 && id < 100u + N_CHEATS) {
            int i = (int)id - 100;
            bottom_info = 0; activate_map(); layout_update();
            uint32_t era = cheats[i].era, world = RD32(0x501AB8), frame = RD32(0x501AC4);
            if (!game_running()) ;
            else if (era) { if (world) guest_thiscall(0x4AD8F0, world, 1, &era); }
            else if (cheats[i].fn) { if (frame && world) guest_thiscall(cheats[i].fn, frame, 0, NULL); }
            else frame_command(cheats[i].cmd);
        }
        c->eax = 1; RET_STD(4); return;
    }
    if (msg == 0x10) { wnd_destroy(hwnd); cheat_dlg = 0; c->eax = 1; RET_STD(4); return; }
    c->eax = msg == 0x110; RET_STD(4);
}
static void cheats_dialog(void) {
    if (wnd_get(cheat_dlg) || !game_running()) return;
    Wnd *f = main_frame(); if (!f) return;
    int W = BOT_W, H = 240;
    uint32_t cn = g_strdup("#32770"), tn = g_strdup("Cheats");
    Wnd *dlg = wnd_create_dialog_shell(cn, tn, 0x80C80000u, 1, 0, TOP_H, W, H, f->hwnd, 0x400000, host_fn_addr(H_cheat_dlgproc));
    g_free(cn); g_free(tn);
    if (!dlg) return;
    cheat_dlg = dlg->hwnd;
    uint32_t bc = g_strdup("Button"), sc = g_strdup("Static");
    int cw = dlg->client.r - dlg->client.l;
    static const char *heads[] = { "Cheat codes:", "Other cheats:", "Change era:" };
    static const int cols[] = { 2, 2, 3 };
    int y = 2, last_x = 0, last_y = 0;
    for (int g = 0; g < 3; g++) {
        uint32_t lt = g_strdup(heads[g]);
        create_window_ex_raw(0, sc, lt, 0x50000000u, 8, y, 120, 12, dlg->hwnd, 0xFFFF, 0, 0);
        g_free(lt);
        y += 13;
        int k = 0, n = cols[g], bw = cw / n;
        for (int i = 0; i < N_CHEATS; i++) {
            if (cheats[i].grp != g) continue;
            uint32_t t = g_strdup(cheats[i].label);
            last_x = 4 + (k % n) * bw; last_y = y + (k / n) * 23;
            create_window_ex_raw(0, bc, t, 0x50010000u, last_x, last_y, bw - 6, 21, dlg->hwnd, 100 + (uint32_t)i, 0, 0);
            g_free(t);
            k++;
        }
        y += ((k + n - 1) / n) * 23 + 2;
    }
    /* Close: the free cell after the last era button */
    uint32_t ct = g_strdup("Close");
    create_window_ex_raw(0, bc, ct, 0x50010000u, last_x + cw / 3, last_y, cw / 3 - 6, 21, dlg->hwnd, 2, 0, 0);
    g_free(ct); g_free(bc); g_free(sc);
    wnd_show(dlg, 5);
    layout_update();
}

static void select_menu(void) {
    Wnd *f = main_frame(); if (!f || !f->menu) return;
    Wnd *mc = mdi_client_of(f);
    const char *names[32]; uint32_t hw[32]; int n = 0;
    if (mc) for (Wnd *c = wnd_get(mc->first_child); c && n < 30; c = wnd_get(c->next_sib)) {
        int k = kind_of(c);
        if (k == K_MAP || k == K_INFO) { names[n] = c->text; hw[n] = c->hwnd; n++; }
    }
    uint32_t id = menu_select_popup(f->menu, f->hwnd, layout_pan_x, TOP_H + layout_pan_y, names, n);
    if (id == 0xEE00) { cheats_dialog(); return; }
    if (id >= 0xEF00 && id < 0xEF00 + (uint32_t)n) {
        uint32_t h = hw[id - 0xEF00];
        if (kind_of(wnd_get(h)) == K_MAP) { bottom_info = 0; activate_map(); }
        else { bottom_info = h; if (mc) wnd_send(mc->hwnd, 0x222, h, 0); }
        layout_update();
    } else if (id) wnd_post(f->hwnd, id >= 0xF000 ? 0x112 : 0x111, id, 0);
}
/* A in a dialog: the game's message boxes have one owner-drawn Close button with
 * no default style (ids 1, 1092 or 1198), which Enter does not reach. Click the
 * default push button, else the focused push button, else the only one; Enter
 * otherwise. */
static void dialog_accept(Wnd *dlg) {
    Wnd *def = NULL, *foc = NULL, *only = NULL; int n = 0;
    for (Wnd *c = wnd_get(dlg->first_child); c; c = wnd_get(c->next_sib)) {
        if (!c->visible || !c->enabled || !c->cls || strcmp(c->cls->name, "Button")) continue;
        uint32_t t = c->style & 0xF;
        if (t != 0 && t != 1 && t != 0xB) continue;     /* push / default push / owner-drawn */
        if (t == 1) def = c;
        if (c->hwnd == focus_hwnd) foc = c;
        only = c; n++;
    }
    Wnd *b = def ? def : foc ? foc : n == 1 ? only : NULL;
    if (b) wnd_post(dlg->hwnd, 0x111, b->id & 0xFFFF, b->hwnd);   /* BN_CLICKED */
    else key_tap(0x0D);
}
/* B in a dialog: click its Close / Cancel button (the game's owner-drawn ones are not IDCANCEL,
 * so Esc does not reach them), else Esc. */
static void dialog_cancel(Wnd *dlg) {
    for (Wnd *c = wnd_get(dlg->first_child); c; c = wnd_get(c->next_sib)) {
        if (!c->visible || !c->enabled || !c->cls || strcmp(c->cls->name, "Button")) continue;
        if (c->id == 2 || !strncasecmp(c->text, "close", 5) || !strncasecmp(c->text, "cancel", 6)) {
            wnd_post(dlg->hwnd, 0x111, c->id & 0xFFFF, c->hwnd); return;
        }
    }
    key_tap(0x1B);
}
void layout_button(int btn) {
    if (btn & 0x10000) { frame_command((uint32_t)btn & 0xFFFF); return; }   /* test scripts: btn = 0x10000 + command id */
    Wnd *dlg = bottom_dialog();
    int on_map = !bottom_info && !dlg;
    if (!dlg && !game_running() && btn != B_SELECT) return;   /* main menu / startup: no world commands */
    if (btn & (B_UP | B_DOWN | B_LEFT | B_RIGHT)) {
        /* D-pad: the map view (a window on the bottom screen goes back to the map first; the
         * circle pad scrolls windows). Dialogs keep it for scrolling. */
        if (dlg) { pan_by(btn == B_LEFT ? -32 : btn == B_RIGHT ? 32 : 0, btn == B_UP ? -32 : btn == B_DOWN ? 32 : 0); return; }
        if (!on_map) { bottom_info = 0; activate_map(); layout_update(); }
        frame_command(btn == B_UP ? 32900 : btn == B_DOWN ? 32901 : btn == B_LEFT ? 32903 : 32902);
        return;
    }
    if (dlg) {
        if (btn & B_LMOD) return;
        if (btn == B_A) dialog_accept(dlg);
        else if (btn == B_B) dialog_cancel(dlg);
        else if (btn == B_SELECT) select_menu();
        return;
    }
    /* window commands: the same button again goes back to the map (Move/Stay/Attack/Clear are
     * the on-screen buttons). title = start of the window title it opens, for the toggle. */
    static const struct { int btn; uint32_t cmd; const char *title; } wcmd[] = {
        { B_A, 32790, "Evolution Information" }, { B_X, 32785, NULL }, { B_Y, 32800, "Tree of Life" },
        { B_A | B_LMOD, 32789, "Species Information" }, { B_X | B_LMOD, 32872, "Creature List" },
        { B_Y | B_LMOD, 32801, "Bestiary" }, { B_B | B_LMOD, 32793, "Living World" } };
    for (unsigned i = 0; i < sizeof wcmd / sizeof wcmd[0]; i++) if (wcmd[i].btn == btn) {
        Wnd *bw = wnd_get(bottom_info);
        if (bw && wcmd[i].title && !strncmp(bw->text, wcmd[i].title, strlen(wcmd[i].title))) { bottom_info = 0; activate_map(); layout_update(); }
        else { activate_map(); frame_command(wcmd[i].cmd); }
        return;
    }
    /* L+R with the Bestiary on the bottom screen: unlock the Cheats... entry of the SELECT menu
     * for this session (the original hides its cheats behind a typed code too) */
    if (btn == (B_R | B_LMOD)) {
        Wnd *bw = wnd_get(bottom_info);
        if (bw && !strncmp(bw->text, "Bestiary", 8) && !layout_cheats_unlocked) {
            layout_cheats_unlocked = 1; notice_until = plat_ticks_ms() + 4000; desktop_dirty();
        }
        return;
    }
    switch (btn) {
    case B_START: frame_command(32778); break;               /* Pause */
    case B_SELECT: select_menu(); break;
    case B_B: if (bottom_info) { bottom_info = 0; activate_map(); layout_update(); } break;
    case B_L: if (on_map) { activate_map(); frame_command(32891); } break;   /* zoom out */
    case B_R: if (on_map) { activate_map(); frame_command(32892); } break;   /* zoom in */
    }
}
void layout_pan_event(int dx, int dy) { pan_by(dx, dy); }
/* bottom-screen touch -> desktop coordinates */
void layout_touch_to_desktop(int bx, int by, int *x, int *y) {
    *x = layout_pan_x + bx; *y = TOP_H + layout_pan_y + by;
    Wnd *w = wnd_get(bottom_info); int ox, oy, sc = layout_scale_of(w, &ox, &oy);
    if (sc != 0x10000 && *x >= ox && *y >= oy) {   /* scaled info window: back to its real coordinates */
        *x = ox + (int)(((int64_t)(*x - ox) << 16) / sc);
        *y = oy + (int)(((int64_t)(*y - oy) << 16) / sc);
    }
}
