/* Platform layer (PC: plat_win.c, 3DS: plat_3ds.c). */
#pragma once
#include <stdint.h>
#include <stdio.h>

void *plat_arena_alloc(uint32_t base, uint32_t size);
void plat_log(const char *fmt, ...);
void plat_fatal(const char *fmt, ...);

typedef struct PMutex { void *h; } PMutex;
void plat_mutex_init(PMutex *m);
void plat_mutex_lock(PMutex *m);
void plat_mutex_unlock(PMutex *m);
typedef struct PCond { void *h; } PCond;
void plat_cond_init(PCond *c);
int plat_cond_wait(PCond *c, PMutex *m, uint32_t ms);   /* returns 0 on timeout */
void plat_cond_broadcast(PCond *c);
/* counting semaphore (GIL handoff: one per host thread) */
typedef struct PSema { void *h; } PSema;
void plat_sema_init(PSema *s);
void plat_sema_wait(PSema *s);
void plat_sema_post(PSema *s);
int plat_thread_start(void (*fn)(void *), void *arg, uint32_t stack);
uint32_t plat_ticks_ms(void);
uint64_t plat_ticks_us(void);
void plat_sleep_ms(uint32_t ms);
void plat_yield(void);
void plat_thread_exit(void);

/* game files */
const char *plat_game_dir(void);    /* directory holding the game files, with trailing slash */
const char *plat_save_dir(void);
FILE *plat_fopen(const char *guest_path, const char *mode);  /* maps a guest path */
int plat_map_path(const char *guest_path, char *out, int outsz);

/* display: an 8-bit desktop with a 256-entry palette (0x00RRGGBB) */
void plat_present(const uint8_t *pix, int w, int h, int pitch, const uint32_t *pal);

enum { PEV_NONE, PEV_MOUSEMOVE, PEV_LDOWN, PEV_LUP, PEV_RDOWN, PEV_RUP, PEV_KEYDOWN, PEV_KEYUP, PEV_CHAR, PEV_QUIT,
       /* two-screen layout input: touch in bottom-screen coords (key=1: right button), buttons (key=mask), pan (x,y) */
       PEV_TOUCHDOWN, PEV_TOUCHMOVE, PEV_TOUCHUP, PEV_BUTTON, PEV_PAN };
typedef struct PEvent { int type; int x, y; int key; } PEvent;
int plat_poll_event(PEvent *e);

/* text entry (3DS: system keyboard); returns 1 if out was filled */
int plat_text_input(const char *hint, const char *initial, char *out, int max);
/* two-screen layout state shared with the platform presenter */
extern int layout_on;
extern volatile int layout_pan_x, layout_pan_y;

/* sound: one 16-bit stereo 22050 Hz output stream filled by a callback */
typedef void (*PAudioFill)(int16_t *buf, int frames);
void plat_audio_start(PAudioFill fill, int rate);
/* ---- profiler (prof_start: 1 ms sampler + host zone timers; report in rt_stats) */
enum { PZ_COMPOSE, PZ_PRESENT, PZ_DRAW, PZ_GILWAIT, PZ_N };
extern volatile int prof_on;
void prof_start(void);
void prof_add(int zone, uint64_t ticks);
void prof_wait(int kind, uint32_t ret, uint32_t timeout, uint64_t us);
uint64_t plat_ticks_hr(void);
uint64_t plat_ticks_hr_hz(void);
#define PROF_BEGIN uint64_t _prof_t0 = prof_on ? plat_ticks_hr() : 0
#define PROF_END(z) do { if (prof_on && _prof_t0) prof_add((z), plat_ticks_hr() - _prof_t0); } while (0)


/* Movie overlay (Smacker playback, w_mm.c): show a w x h palettized frame on the bottom screen
 * in full colour instead of the desktop; pix = NULL ends it. PC: no-op (the game's own surface
 * shows the movie). */
void plat_movie_frame(const uint8_t *pix, const uint8_t *rgb_pal, int w, int h);
int plat_skip_pressed(void);   /* movie skip button held (3DS: A or B, PC: Esc) */
/* 3DS: text of the "busy" box shown while the GUI thread has stopped pumping messages (NULL: PLEASE WAIT) */
void plat_busy_hint(const char *text);
