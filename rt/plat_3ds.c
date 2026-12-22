/* Nintendo 3DS platform layer (libctru). Old 3DS target.
 *
 * Files: sdmc:/3ds/evolution/        (fonts.bin, registry.dat, saves, log.txt, autotest.txt, shots/)
 *        sdmc:/3ds/evolution/game/   (the player's Evolution folder: MRD_files, Evolution.dll, ...)
 * Screens: bottom = 1:1 view of the 640x480 desktop (touch = mouse; L+touch = right click;
 *          D-pad/circle pad pan), top = whole desktop scaled to 320x240 with the view frame.
 *          Y toggles the bottom screen between 1:1 and whole-desktop.  START: quit.  SELECT: screenshot.
 */
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/stat.h>
#include "plat.h"
#include "rec.h"

#define BASE_DIR "sdmc:/3ds/evolution/"
u32 __ctru_heap_size = 12 * 1024 * 1024;          /* newlib heap (host side) */
u32 __ctru_linear_heap_size = 4 * 1024 * 1024;    /* gfx + audio */

static FILE *logfp;
static u64 t_start;
static LightLock log_lock;

uint32_t plat_ticks_ms(void) { return (uint32_t)(osGetTime() - t_start); }
uint64_t plat_ticks_us(void) { return svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000ULL); }
void plat_sleep_ms(uint32_t ms) { svcSleepThread((s64)ms * 1000000LL); }
void plat_yield(void) { svcSleepThread(0); }

void plat_log(const char *fmt, ...) {
    va_list ap; char buf[1024];
    va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    LightLock_Lock(&log_lock);
    uint32_t t = plat_ticks_ms();
    if (logfp) { fprintf(logfp, "[%6lu.%03lu] %s\n", (unsigned long)(t / 1000), (unsigned long)(t % 1000), buf); fflush(logfp); }
    LightLock_Unlock(&log_lock);
}
static volatile int fatal_flag; static char fatal_msg[512];
static void show_fatal(void) {   /* main thread only */
    consoleInit(GFX_BOTTOM, NULL);
    printf("\x1b[2J\nEvolution stopped:\n\n%s\n\nSee sdmc:/3ds/evolution/log.txt\nPress START to exit.\n", fatal_msg);
    while (aptMainLoop()) { hidScanInput(); if (hidKeysDown() & KEY_START) break; gfxFlushBuffers(); gfxSwapBuffers(); gspWaitForVBlank(); }
}
void plat_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt); vsnprintf(fatal_msg, sizeof fatal_msg, fmt, ap); va_end(ap);
    plat_log("FATAL: %s", fatal_msg);
    if (!threadGetCurrent()) {   /* the main thread itself (startup): nobody else would show it */
        show_fatal();
        if (logfp) fclose(logfp);
        gfxExit(); exit(1);
    }
    fatal_flag = 1;
    for (;;) svcSleepThread(1000000000LL);   /* the main thread shows the message */
}

void *plat_arena_alloc(uint32_t base, uint32_t size) {
    u32 out = 0;
    plat_log("application memory free: %lu KB", (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024));
    Result r = svcControlMemory(&out, base, 0, size, MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE);
    if (R_FAILED(r)) { plat_log("arena alloc at %08lX (%lu bytes) failed: %08lX", (unsigned long)base, (unsigned long)size, (unsigned long)r); return NULL; }
    /* Windows hands out zeroed fresh memory and the game relies on it (PC test EVO_DIRTY_ARENA:
     * black map). Real 3DS memory can hold leftovers (Azahar zeroes it): clear it. */
    memset((void *)base, 0, size);
    return (void *)base;
}

void plat_mutex_init(PMutex *m) { LightLock *l = malloc(sizeof *l); LightLock_Init(l); m->h = l; }
void plat_mutex_lock(PMutex *m) { LightLock_Lock(m->h); }
void plat_mutex_unlock(PMutex *m) { LightLock_Unlock(m->h); }
void plat_cond_init(PCond *c) { CondVar *cv = malloc(sizeof *cv); CondVar_Init(cv); c->h = cv; }
int plat_cond_wait(PCond *c, PMutex *m, uint32_t ms) { return CondVar_WaitTimeout(c->h, m->h, (s64)ms * 1000000LL) == 0; }
void plat_cond_broadcast(PCond *c) { CondVar_Broadcast(c->h); }
void plat_sema_init(PSema *s) { LightSemaphore *l = malloc(sizeof *l); LightSemaphore_Init(l, 0, 0x7FFF); s->h = l; }
void plat_sema_wait(PSema *s) { LightSemaphore_Acquire(s->h, 1); }
void plat_sema_post(PSema *s) { LightSemaphore_Release(s->h, 1); }

typedef struct { void (*fn)(void *); void *arg; } TStart;
static void tstart(void *p) { TStart s = *(TStart *)p; free(p); s.fn(s.arg); }
static int thread_prio(uint32_t stack) {
    /* guest threads below the presenter; tiny stacks are timer/audio helpers: above guests */
    return stack <= 0x10000 ? 0x2E : 0x31;
}
int plat_thread_start(void (*fn)(void *), void *arg, uint32_t stack) {
    TStart *s = malloc(sizeof *s); s->fn = fn; s->arg = arg;
    uint32_t st = stack > 0x200000 ? 0x200000 : stack < 0x8000 ? 0x8000 : stack;
    if (stack == 0x100000) st = 0x80000;            /* guest worker threads */
    Thread t = threadCreate(tstart, s, st, thread_prio(stack), -2, true);
    if (!t) { plat_log("threadCreate failed (stack %lu)", (unsigned long)st); free(s); return 0; }
    return 1;
}
void plat_thread_exit(void) { threadExit(0); }
static volatile int exit_requested;
void plat_request_exit(void) {   /* from a guest thread: the main loop exits; this thread waits */
    exit_requested = 1;
    for (;;) svcSleepThread(1000000000LL);
}

const char *plat_game_dir(void) { return BASE_DIR "game/"; }
const char *plat_save_dir(void) { return BASE_DIR; }

/* ---------------------------------------------------------------- events */
#define EVQ 256
static PEvent evq[EVQ]; static int ev_r, ev_w; static LightLock ev_lock;
static void ev_push(int type, int x, int y, int key) {
    LightLock_Lock(&ev_lock);
    int n = (ev_w + 1) % EVQ;
    if (n != ev_r) { evq[ev_w].type = type; evq[ev_w].x = x; evq[ev_w].y = y; evq[ev_w].key = key; ev_w = n; }
    LightLock_Unlock(&ev_lock);
}
int plat_poll_event(PEvent *e) {
    LightLock_Lock(&ev_lock);
    int ok = ev_r != ev_w;
    if (ok) { *e = evq[ev_r]; ev_r = (ev_r + 1) % EVQ; }
    LightLock_Unlock(&ev_lock);
    return ok;
}

/* ---------------------------------------------------------------- display */
/* The guest desktop is 400 x 660 in two-screen layout: rows 0..239 = top screen (1:1),
 * the bottom screen shows 320x240 starting at (layout_pan_x, 240 + layout_pan_y). */
static uint8_t *fb8; static int fb_w, fb_h;
static uint32_t fb_pal[256];
static volatile int fb_dirty, fb_have;
static uint32_t top_ver = 1, bot_ver = 1;   /* bumped when that screen's desktop rows change */
static int fb_force = 2;                     /* redraw both buffers of both screens (after the system keyboard) */
static LightLock fb_lock;

uint64_t plat_ticks_hr(void) { return svcGetSystemTick(); }
uint64_t plat_ticks_hr_hz(void) { return SYSCLOCK_ARM11; }
void plat_present(const uint8_t *pix, int w, int h, int pitch, const uint32_t *pal) {
    PROF_BEGIN;
    LightLock_Lock(&fb_lock);
    if (fb_w != w || fb_h != h) { free(fb8); fb8 = malloc((size_t)w * h); fb_w = w; fb_h = h; top_ver++; bot_ver++; }
    /* per-screen change counters: draw_screens converts only a screen whose pixels changed */
    if (memcmp(fb_pal, pal, sizeof fb_pal)) { memcpy(fb_pal, pal, sizeof fb_pal); top_ver++; bot_ver++; }
    if (fb8) {
        int tch = 0, bch = 0;
        for (int y = 0; y < h; y++) {
            uint8_t *d = fb8 + (size_t)y * w; const uint8_t *sp = pix + (size_t)y * pitch;
            if (y < 240 ? !tch : !bch) { if (memcmp(d, sp, w)) { if (y < 240) tch = 1; else bch = 1; memcpy(d, sp, w); } }
            else memcpy(d, sp, w);
        }
        top_ver += tch; bot_ver += bch;
    }
    fb_dirty = 1; fb_have = fb8 != NULL;
    LightLock_Unlock(&fb_lock);
    PROF_END(PZ_PRESENT);
}
static uint16_t lut[256];
static void build_lut(void) {
    for (int i = 0; i < 256; i++) { uint32_t c = fb_pal[i]; lut[i] = (uint16_t)((((c >> 16) & 0xF8) << 8) | (((c >> 8) & 0xFC) << 3) | ((c & 0xF8) >> 3)); }
}
/* framebuffers are rotated: pixel (x,y) of a 240-high screen is at [x*240 + 239-y] */
static void draw_region(u16 *fb, int sw, int sx0, int sy0) {
    if (sx0 >= 0 && sy0 >= 0 && sx0 + sw <= fb_w && sy0 + 240 <= fb_h) {
        /* fast path: the whole region is inside the desktop */
        const uint8_t *base = fb8 + (size_t)sy0 * fb_w + sx0;
        for (int x = 0; x < sw; x++) {
            const uint8_t *src = base + x;
            u16 *col = fb + x * 240 + 239;
            for (int y = 0; y < 240; y += 4) {
                col[0] = lut[src[0]]; col[-1] = lut[src[fb_w]]; col[-2] = lut[src[2 * fb_w]]; col[-3] = lut[src[3 * fb_w]];
                col -= 4; src += 4 * fb_w;
            }
        }
        return;
    }
    for (int x = 0; x < sw; x++) {
        u16 *col = fb + x * 240;
        int sx = sx0 + x;
        if (sx < 0 || sx >= fb_w) { for (int y = 0; y < 240; y++) col[y] = 0; continue; }
        const uint8_t *src = fb8 + sx;
        for (int y = 0; y < 240; y++) { int sy = sy0 + y; col[239 - y] = (sy >= 0 && sy < fb_h) ? lut[src[(size_t)sy * fb_w]] : 0; }
    }
}
/* movie overlay: the bottom screen shows the movie frame in full colour */
static volatile uint64_t skip_until;
static uint8_t *mv_px; static int mv_w, mv_h; static uint16_t mv_lut[256]; static volatile int mv_on;
void plat_movie_frame(const uint8_t *pix, const uint8_t *rgb, int w, int h) {
    LightLock_Lock(&fb_lock);
    if (!pix) { mv_on = 0; }
    else {
        if (mv_w != w || mv_h != h || !mv_px) { free(mv_px); mv_px = malloc((size_t)w * h); mv_w = w; mv_h = h; }
        if (mv_px) {
            memcpy(mv_px, pix, (size_t)w * h);
            for (int i = 0; i < 256; i++) mv_lut[i] = (uint16_t)(((rgb[3 * i] & 0xF8) << 8) | ((rgb[3 * i + 1] & 0xFC) << 3) | (rgb[3 * i + 2] >> 3));
            mv_on = 1;
        }
    }
    fb_dirty = 1;
    LightLock_Unlock(&fb_lock);
}
static void draw_movie(u16 *fb) {
    int ox = (320 - mv_w) / 2, oy = (240 - mv_h) / 2;
    for (int x = 0; x < 320; x++) {
        u16 *col = fb + x * 240;
        int mx = x - ox;
        for (int y = 0; y < 240; y++) {
            int my = y - oy;
            col[239 - y] = (mx >= 0 && mx < mv_w && my >= 0 && my < mv_h) ? mv_lut[mv_px[(size_t)my * mv_w + mx]] : 0;
        }
    }
}
/* busy box: shown on the bottom screen while the GUI thread has not pumped messages for BUSY_MS
 * (loading/saving a game, world updates: seconds on the Old 3DS with no other sign of life) */
#define BUSY_MS 800
static const char *volatile busy_text; static volatile uint32_t busy_hint_ms; static int busy_on, busy_tick;
void plat_busy_hint(const char *t) { busy_hint_ms = plat_ticks_ms(); busy_text = t; }
static const struct { char ch; uint8_t row[7]; } glyphs[] = {
    {'A', {14, 17, 17, 31, 17, 17, 17}}, {'D', {30, 17, 17, 17, 17, 17, 30}}, {'E', {31, 16, 16, 30, 16, 16, 31}},
    {'G', {14, 17, 16, 23, 17, 17, 15}}, {'I', {14, 4, 4, 4, 4, 4, 14}},     {'L', {16, 16, 16, 16, 16, 16, 31}},
    {'N', {17, 25, 21, 19, 17, 17, 17}}, {'O', {14, 17, 17, 17, 17, 17, 14}}, {'P', {30, 17, 17, 30, 16, 16, 16}},
    {'S', {15, 16, 16, 14, 1, 1, 30}},   {'T', {31, 4, 4, 4, 4, 4, 4}},       {'V', {17, 17, 17, 17, 17, 10, 4}},
    {'W', {17, 17, 17, 21, 21, 21, 10}}, {'.', {0, 0, 0, 0, 0, 12, 12}},
};
static void busy_px(u16 *fb, int x, int y, u16 v) { if (x >= 0 && x < 320 && y >= 0 && y < 240) fb[x * 240 + 239 - y] = v; }
static void busy_text_at(u16 *fb, int x, int y, const char *t) {
    for (; *t; t++, x += 12) {
        for (unsigned g = 0; g < sizeof glyphs / sizeof glyphs[0]; g++) if (glyphs[g].ch == *t)
            for (int r = 0; r < 7; r++) for (int b = 0; b < 5; b++) if (glyphs[g].row[r] & (16 >> b))
                for (int k = 0; k < 4; k++) busy_px(fb, x + 2 * b + (k & 1), y + 2 * r + (k >> 1), 0xFFFF);
    }
}
static void draw_busy(u16 *fb) {
    const char *t = busy_text ? busy_text : "PLEASE WAIT";
    int n = (int)strlen(t) + 3, w = n * 12 + 20, h = 34, x0 = (320 - w) / 2, y0 = (240 - h) / 2;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
        busy_px(fb, x0 + x, y0 + y, (x < 2 || y < 2 || x >= w - 2 || y >= h - 2) ? 0xFFFF : 0x0010);   /* white frame, navy */
    char s[40]; snprintf(s, sizeof s, "%s%.*s", t, busy_tick % 4, "...");
    busy_text_at(fb, x0 + 10, y0 + 10, s);
}
/* What each framebuffer (two per screen, double buffered) last showed: a screen is converted only
 * when its content differs from what the buffer being drawn holds (the top screen is mostly still
 * while the map animates; HW profile: draw_screens 7% of wall). */
typedef struct { u16 *fb; uint32_t key[4]; } FbShown;
static FbShown shown[4];
static int fb_needs(u16 *fb, const uint32_t *key) {
    FbShown *e = NULL;
    for (int i = 0; i < 4; i++) if (shown[i].fb == fb) e = &shown[i];
    if (!e) { static int rr; e = &shown[rr++ & 3]; e->fb = fb; memset(e->key, 0xFF, sizeof e->key); }
    if (!fb_force && !memcmp(e->key, key, sizeof e->key)) return 0;
    memcpy(e->key, key, sizeof e->key);
    return 1;
}
static void draw_screens(void) {
    PROF_BEGIN;
    u16 *top = (u16 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), *bot = (u16 *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    uint32_t kt[4] = { top_ver, 0, 0, 0 };
    uint32_t kb[4] = { bot_ver, (uint32_t)layout_pan_x | (uint32_t)layout_pan_y << 16, (uint32_t)busy_on | (uint32_t)busy_tick << 1, (uint32_t)(uintptr_t)busy_text };
    if (fb_needs(top, kt)) { draw_region(top, 400, 0, 0); GSPGPU_FlushDataCache(top, 400 * 240 * 2); }
    if (mv_on) { kb[3] = 0xFFFFFFFFu; fb_needs(bot, kb); }   /* movie frames: always (key forgotten) */
    if (mv_on || fb_needs(bot, kb)) {
        if (mv_on && mv_px) draw_movie(bot);
        else draw_region(bot, 320, layout_pan_x, 240 + layout_pan_y);
        if (busy_on && !mv_on) draw_busy(bot);
        GSPGPU_FlushDataCache(bot, 320 * 240 * 2);
    }
    if (fb_force) fb_force--;
    PROF_END(PZ_DRAW);
}
static void dump_bmp(const char *path) {
    /* the two screens as seen: 400x480, bottom view below the top screen */
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int W = 400, H = 480, rs = W * 3;
    uint8_t hd[54] = {'B', 'M'};
    *(uint32_t *)(hd + 2) = 54 + rs * H; *(uint32_t *)(hd + 10) = 54; *(uint32_t *)(hd + 14) = 40;
    *(int32_t *)(hd + 18) = W; *(int32_t *)(hd + 22) = H; *(uint16_t *)(hd + 26) = 1; *(uint16_t *)(hd + 28) = 24;
    fwrite(hd, 1, 54, f);
    uint8_t *row = malloc(rs);
    u16 *bot = malloc(320 * 240 * 2);   /* bottom screen drawn as on the console (movie, busy box) */
    LightLock_Lock(&fb_lock);
    if (bot) {
        if (fb8) draw_region(bot, 320, layout_pan_x, 240 + layout_pan_y); else memset(bot, 0, 320 * 240 * 2);
        if (mv_on && mv_px) draw_movie(bot);
        if (busy_on && !mv_on) draw_busy(bot);
    }
    for (int y = H - 1; y >= 0; y--) {
        for (int x = 0; x < W; x++) {
            uint32_t c = 0;
            if (y < 240) c = (fb8 && x < fb_w && y < fb_h) ? fb_pal[fb8[(size_t)y * fb_w + x]] : 0;
            else if (x < 320 && bot) {
                uint16_t v = bot[x * 240 + 239 - (y - 240)];
                c = ((uint32_t)((v >> 11) << 3) << 16) | ((uint32_t)(((v >> 5) & 63) << 2) << 8) | (uint32_t)((v & 31) << 3);
            }
            row[3 * x] = c & 255; row[3 * x + 1] = (c >> 8) & 255; row[3 * x + 2] = (c >> 16) & 255;
        }
        fwrite(row, 1, rs, f);
    }
    LightLock_Unlock(&fb_lock);
    free(bot);
    free(row); fclose(f);
}

/* ---------------------------------------------------------------- text entry (system keyboard on the main thread) */
static volatile int kb_req;
static char kb_init[512], kb_out[512]; static int kb_max, kb_ok;
static LightEvent kb_done;
int plat_text_input(const char *hint, const char *initial, char *out, int max) {
    (void)hint;
    snprintf(kb_init, sizeof kb_init, "%s", initial);
    kb_max = max > 511 ? 511 : max;
    LightEvent_Clear(&kb_done);
    kb_req = 1;
    LightEvent_Wait(&kb_done);
    if (kb_ok) snprintf(out, max, "%s", kb_out);
    return kb_ok;
}
static void kb_service(void) {
    if (!kb_req) return;
    SwkbdState sw;
    swkbdInit(&sw, SWKBD_TYPE_NORMAL, 2, kb_max - 1 > 0 ? kb_max - 1 : 1);
    swkbdSetInitialText(&sw, kb_init);
    swkbdSetValidation(&sw, SWKBD_ANYTHING, 0, 0);
    SwkbdButton b = swkbdInputText(&sw, kb_out, sizeof kb_out);
    kb_ok = b == SWKBD_BUTTON_CONFIRM;
    kb_req = 0;
    LightEvent_Signal(&kb_done);
    fb_dirty = 1; fb_force = 2;
}

/* ---------------------------------------------------------------- audio */
static PAudioFill audio_fill;
static int audio_rate;
static volatile int audio_run;
#define ABUF_FRAMES 1024
static ndspWaveBuf wbuf[3];
static int16_t *abuf;
static volatile int audio_done;
static void audio_thread(void *arg) {
    (void)arg;
    int ok = R_SUCCEEDED(ndspInit());
    if (!ok) plat_log("ndspInit failed (no sdmc:/3ds/dspfirm.cdc?): running silent");
    if (ok) {
        ndspSetOutputMode(NDSP_OUTPUT_STEREO);
        ndspChnReset(0);
        ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
        ndspChnSetRate(0, (float)audio_rate);
        ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
        { float mix[12] = { 1.0f, 1.0f };            /* front left/right; the rest silent */
          ndspChnSetMix(0, mix); }
        ndspSetMasterVol(1.0f);
        abuf = linearAlloc(3 * ABUF_FRAMES * 4);
        memset(wbuf, 0, sizeof wbuf);
        for (int i = 0; i < 3; i++) { wbuf[i].data_vaddr = abuf + i * ABUF_FRAMES * 2; wbuf[i].nsamples = ABUF_FRAMES; wbuf[i].status = NDSP_WBUF_DONE; }
        plat_log("audio: DSP ready, %d Hz stereo%s", audio_rate, abuf ? "" : " (no linear memory for buffers!)");
        if (!abuf) ok = 0;
    }
    int heard = 0;
    static int16_t silent[ABUF_FRAMES * 2];
    while (audio_run) {
        if (ok) {
            int any = 0;
            for (int i = 0; i < 3; i++) if (wbuf[i].status == NDSP_WBUF_DONE) {
                audio_fill((int16_t *)wbuf[i].data_vaddr, ABUF_FRAMES);
                if (!heard) { const int16_t *s = (const int16_t *)wbuf[i].data_vaddr; for (int k = 0; k < ABUF_FRAMES * 2; k++) if (s[k]) { heard = 1; plat_log("audio: first sound output"); break; } }
                DSP_FlushDataCache(wbuf[i].data_vaddr, ABUF_FRAMES * 4);
                ndspChnWaveBufAdd(0, &wbuf[i]);
                any = 1;
            }
            svcSleepThread(any ? 2000000LL : 8000000LL);
        } else {
            audio_fill(silent, ABUF_FRAMES);
            svcSleepThread((s64)ABUF_FRAMES * 1000000000LL / audio_rate);
        }
    }
    if (ok) ndspExit();
    audio_done = 1;
}
void plat_audio_start(PAudioFill fill, int rate) {
    audio_fill = fill; audio_rate = rate; audio_run = 1;
    Thread t = threadCreate(audio_thread, NULL, 0x8000, 0x18, -2, true);
    if (!t) plat_log("audio thread failed");
}

/* ---------------------------------------------------------------- autotest */
typedef struct { uint32_t t; char kind[12]; int a, b; } AtStep;
static AtStep at[256]; static int at_n, at_i;
static void autotest_load(void) {
    FILE *f = fopen(BASE_DIR "autotest.txt", "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f) && at_n < 256) {
        AtStep s; memset(&s, 0, sizeof s);
        unsigned t;
        if (sscanf(line, "%u:%11[a-z]:%d,%d", &t, s.kind, &s.a, &s.b) >= 2) { s.t = t; at[at_n++] = s; }
    }
    fclose(f);
    plat_log("autotest: %d steps", at_n);
}
static int at_shots;
static void autotest_step(void) {
    while (at_i < at_n && plat_ticks_ms() >= at[at_i].t) {
        AtStep *s = &at[at_i++];
        if (!strcmp(s->kind, "click")) { ev_push(PEV_MOUSEMOVE, s->a, s->b, 0); ev_push(PEV_LDOWN, s->a, s->b, 0); ev_push(PEV_LUP, s->a, s->b, 0); }
        else if (!strcmp(s->kind, "touch")) { ev_push(PEV_TOUCHDOWN, s->a, s->b, 0); ev_push(PEV_TOUCHUP, s->a, s->b, 0); }
        else if (!strcmp(s->kind, "rtouch")) { ev_push(PEV_TOUCHDOWN, s->a, s->b, 1); ev_push(PEV_TOUCHUP, s->a, s->b, 1); }
        else if (!strcmp(s->kind, "btn")) { ev_push(PEV_BUTTON, 0, 0, s->a); plat_log("autotest: btn %d", s->a); }
        else if (!strcmp(s->kind, "pan")) ev_push(PEV_PAN, s->a, s->b, 0);
        else if (!strcmp(s->kind, "prof")) prof_start();
        else if (!strcmp(s->kind, "tdown")) ev_push(PEV_TOUCHDOWN, s->a, s->b, 0);
        else if (!strcmp(s->kind, "tmove")) ev_push(PEV_TOUCHMOVE, s->a, s->b, 0);
        else if (!strcmp(s->kind, "tup")) ev_push(PEV_TOUCHUP, s->a, s->b, 0);
        else if (!strcmp(s->kind, "skip")) skip_until = osGetTime() + 300;   /* as if A were held (movie skip) */
        else if (!strcmp(s->kind, "rclick")) { ev_push(PEV_MOUSEMOVE, s->a, s->b, 0); ev_push(PEV_RDOWN, s->a, s->b, 0); ev_push(PEV_RUP, s->a, s->b, 0); }
        else if (!strcmp(s->kind, "char")) ev_push(PEV_CHAR, 0, 0, s->a);
        else if (!strcmp(s->kind, "key")) { ev_push(PEV_KEYDOWN, 0, 0, s->a); ev_push(PEV_KEYUP, 0, 0, s->a); }
        else if (!strcmp(s->kind, "shot")) { char p[128]; mkdir(BASE_DIR "shots", 0777); snprintf(p, sizeof p, BASE_DIR "shots/shot_%02d.bmp", at_shots++); dump_bmp(p); plat_log("autotest: shot %s", p); }
        else if (!strcmp(s->kind, "quit")) { extern void rt_stats(void); rt_stats(); plat_log("autotest: quit"); if (logfp) fflush(logfp); }
    }
}

/* ---------------------------------------------------------------- main */
extern int rt_main(void);
enum { B_A = 1, B_B = 2, B_X = 4, B_Y = 8, B_L = 16, B_R = 32, B_START = 64, B_SELECT = 128, B_UP = 256, B_DOWN = 512, B_LEFT = 1024, B_RIGHT = 2048, B_LMOD = 4096 };
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    t_start = osGetTime();
    LightLock_Init(&log_lock); LightLock_Init(&ev_lock); LightLock_Init(&fb_lock); LightEvent_Init(&kb_done, RESET_ONESHOT);
    osSetSpeedupEnable(true);
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    mkdir("sdmc:/3ds", 0777); mkdir(BASE_DIR, 0777);
    remove(BASE_DIR "log_prev.txt"); rename(BASE_DIR "log.txt", BASE_DIR "log_prev.txt");   /* keep the last session's log */
    logfp = fopen(BASE_DIR "log.txt", "w");
    { bool n3 = false; APT_CheckNew3DS(&n3); plat_log("Evolution 3DS: start (%s 3DS)", n3 ? "New" : "Old"); }
    {   /* the program alone (e.g. from Universal-Updater) cannot run: it needs the player's own game */
        static const char *const need[] = { "game/EvolutionContinue.exe", "game/MFC42.DLL", "game/MSVCIRT.DLL", "game/Evolution.dll", "fonts.bin" };
        char p[128]; struct stat st;
        for (unsigned i = 0; i < sizeof need / sizeof need[0]; i++) {
            snprintf(p, sizeof p, BASE_DIR "%s", need[i]);
            if (stat(p, &st)) plat_fatal("Your Evolution game files are not on\nthe SD card. Missing:\n%s\n\nThis port needs your own copy of the\nPC game. Run the PC setup from\ngithub.com/Tamamo-no-Bae/Evolution-3DS\nto put it on the card.", need[i]);
        }
    }
    autotest_load();
    rt_main();
    int touching = 0, l_used = 0, lastx = 0, lasty = 0, hold_frames = 0;
    while (aptMainLoop()) {
        hidScanInput();
        u32 kd = hidKeysDown(), kh = hidKeysHeld(), ku = hidKeysUp();
        if (fatal_flag || exit_requested) break;
        if ((kh & KEY_START) && (kh & KEY_SELECT)) break;           /* START+SELECT: quit */
        static const struct { u32 key; int btn; } map[] = {
            { KEY_A, B_A }, { KEY_B, B_B }, { KEY_X, B_X }, { KEY_Y, B_Y }, { KEY_R, B_R }, { KEY_START, B_START }, { KEY_SELECT, B_SELECT },
            { KEY_DUP, B_UP }, { KEY_DDOWN, B_DOWN }, { KEY_DLEFT, B_LEFT }, { KEY_DRIGHT, B_RIGHT } };
        if (kd & KEY_L) l_used = 0;
        for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++) if (kd & map[i].key) {
            if (mv_on && (map[i].key & (KEY_A | KEY_B))) continue;   /* skips the movie only (no click behind it) */
            int b = map[i].btn;
            if ((kh & KEY_L) && i < 5) { b |= B_LMOD; l_used = 1; }   /* L + A/B/X/Y/R: second command set */
            ev_push(PEV_BUTTON, 0, 0, b);
        }
        /* held D-pad repeats after a short delay */
        if (kh & (KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT)) {
            if (++hold_frames > 15 && (hold_frames % 4) == 0)
                for (unsigned i = 7; i < 11; i++) if (kh & map[i].key) ev_push(PEV_BUTTON, 0, 0, map[i].btn);
        } else hold_frames = 0;
        /* L: a tap zooms out; held while touching = right mouse button */
        if ((ku & KEY_L) && !l_used) ev_push(PEV_BUTTON, 0, 0, B_L);
        circlePosition cp; hidCircleRead(&cp);
        int dx = abs(cp.dx) > 24 ? cp.dx / 10 : 0, dy = abs(cp.dy) > 24 ? -cp.dy / 10 : 0;
        if (dx || dy) ev_push(PEV_PAN, dx, dy, 0);
        touchPosition tp;
        if (kh & KEY_TOUCH) {
            hidTouchRead(&tp);
            if (!touching) { touching = 1 + ((kh & KEY_L) != 0); if (kh & KEY_L) l_used = 1; ev_push(PEV_TOUCHDOWN, tp.px, tp.py, touching == 2); }
            else if (tp.px != lastx || tp.py != lasty) ev_push(PEV_TOUCHMOVE, tp.px, tp.py, 0);
            lastx = tp.px; lasty = tp.py;
        } else if (touching) {
            ev_push(PEV_TOUCHUP, lastx, lasty, touching == 2);
            touching = 0;
        }
        kb_service();
        autotest_step();
        { extern void gil_check_preempt(void); gil_check_preempt(); }
        {   /* busy box */
            extern volatile uint32_t wnd_gui_pump_ms;
            uint32_t now = plat_ticks_ms(), pump = wnd_gui_pump_ms;
            int busy = fb_have && !mv_on && pump && (int32_t)(now - pump) > BUSY_MS;
            if (busy != busy_on) { busy_on = busy; fb_dirty = 1; plat_log("busy %s (%s, pump %u ms ago)", busy ? "on" : "off", busy_text ? busy_text : "-", now - pump); }
            if (!busy && busy_text && (int32_t)(pump - busy_hint_ms) > 0) busy_text = NULL;   /* pumping again: done */
            static int fr; if (busy && ++fr % 20 == 0) { busy_tick++; fb_dirty = 1; }
        }
        if ((fb_have || mv_on) && (fb_dirty || dx || dy)) {   /* the intro plays before the first desktop frame */
            LightLock_Lock(&fb_lock);
            fb_dirty = 0;
            build_lut();
            draw_screens();
            LightLock_Unlock(&fb_lock);
            gfxSwapBuffers();
        }
        gspWaitForVBlank();
    }
    if (fatal_flag) show_fatal();
    { extern void rt_stats(void); extern volatile int prof_on; if (prof_on) rt_stats(); }   /* profiler report on START+SELECT */
    plat_log("exit");
    if (logfp) fclose(logfp);
    /* the DSP must be shut down before the process ends (a half-finalised ndsp crashed the console,
     * Luma dump 14: ndspFinalize on a stack libctru had already unmapped) */
    if (audio_run) { audio_run = 0; for (int i = 0; i < 200 && !audio_done; i++) svcSleepThread(10000000LL); }
    gfxExit();
    exit(0);   /* guest threads are detached and still blocked: leave without joining them (see __libctru_exit) */
}
/* libctru's version unmaps both heaps and only then calls svcExitProcess; detached guest/host threads
 * that wake in between fault on their unmapped stacks (Luma dumps 13/14, sometimes taking the console
 * down). Without a loader return address, end the process with the heaps still mapped: the kernel stops
 * every thread and frees the memory itself. */
extern void (*__system_retAddr)(void);
extern u32 __ctru_heap, __ctru_heap_size, __ctru_linear_heap, __ctru_linear_heap_size;
void envDestroyHandles(void);
void __sync_fini(void);
void __libctru_exit(int rc) {
    (void)rc;
    if (__system_retAddr) {   /* old loader that continues after us: it needs the memory back */
        u32 tmp;
        svcControlMemory(&tmp, __ctru_linear_heap, 0, __ctru_linear_heap_size, MEMOP_FREE, 0);
        svcControlMemory(&tmp, __ctru_heap, 0, __ctru_heap_size, MEMOP_FREE, 0);
        envDestroyHandles();
        __sync_fini();
        __system_retAddr();
    }
    svcExitProcess();
}
int plat_skip_pressed(void) { return (hidKeysHeld() & (KEY_A | KEY_B)) != 0 || osGetTime() < skip_until; }
