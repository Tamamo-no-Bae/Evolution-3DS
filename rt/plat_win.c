/* PC (Windows) platform layer: development host for the recompiled game.
 * Options (environment):
 *   EVO_GAME_DIR   game folder (default C:/Games/Evolution/)
 *   EVO_SAVE_DIR   writable folder (default ./run/)
 *   EVO_HEADLESS=1 no window; EVO_SHOT=prefix dumps the desktop to BMP every EVO_SHOT_MS
 *   EVO_QUIT_MS    exit after this many milliseconds
 *   EVO_SCALE      window scale (default 1)
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include "plat.h"
#include "rec.h"

static char game_dir[512] = "C:/Games/Evolution/";
static char save_dir[512] = "run/";
static FILE *logfp;
static int headless, scale = 1, lay;   /* lay: 3DS two-screen preview (EVO_LAYOUT=3ds) */
static uint32_t quit_ms, shot_ms = 2000;
static const char *shot_prefix;
static HWND hwnd;
static CRITICAL_SECTION fb_lock;
static uint8_t *fb; static int fb_w, fb_h; static uint32_t fb_pal[256]; static int fb_dirty;
static uint32_t t_start;

void plat_log(const char *fmt, ...) {
    va_list ap; char buf[2048];
    va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    uint32_t t = GetTickCount() - t_start;
    fprintf(stderr, "[%6u.%03u] %s\n", t / 1000, t % 1000, buf);
    if (logfp) { fprintf(logfp, "[%6u.%03u] %s\n", t / 1000, t % 1000, buf); fflush(logfp); }
}
static void dump_bmp(const char *path);
void plat_fatal(const char *fmt, ...) {
    va_list ap; char buf[2048];
    va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    plat_log("FATAL: %s", buf);
    if (shot_prefix) { char p[600]; snprintf(p, sizeof p, "%s_fatal.bmp", shot_prefix); dump_bmp(p); }
    if (!headless) MessageBoxA(NULL, buf, "Evolution (recompiled) - fatal", MB_OK | MB_ICONERROR);
    fflush(NULL);
    ExitProcess(3);
}

void *plat_arena_alloc(uint32_t base, uint32_t size) {
    void *p = VirtualAlloc((void *)(uintptr_t)base, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    const char *f = getenv("EVO_DIRTY_ARENA");   /* test: fresh memory not zeroed (like real 3DS) */
    if (p == (void *)(uintptr_t)base && f) memset(p, (int)strtol(f, NULL, 16), size);
    return p == (void *)(uintptr_t)base ? p : NULL;
}
void plat_mutex_init(PMutex *m) { CRITICAL_SECTION *cs = malloc(sizeof *cs); InitializeCriticalSection(cs); m->h = cs; }
void plat_mutex_lock(PMutex *m) { EnterCriticalSection(m->h); }
void plat_mutex_unlock(PMutex *m) { LeaveCriticalSection(m->h); }
void plat_cond_init(PCond *c) { CONDITION_VARIABLE *cv = malloc(sizeof *cv); InitializeConditionVariable(cv); c->h = cv; }
int plat_cond_wait(PCond *c, PMutex *m, uint32_t ms) { return SleepConditionVariableCS(c->h, m->h, ms) != 0; }
void plat_cond_broadcast(PCond *c) { WakeAllConditionVariable(c->h); }
void plat_sema_init(PSema *s) { s->h = CreateSemaphoreA(NULL, 0, 0x7FFFFFFF, NULL); }
void plat_sema_wait(PSema *s) { WaitForSingleObject(s->h, INFINITE); }
void plat_sema_post(PSema *s) { ReleaseSemaphore(s->h, 1, NULL); }
typedef struct { void (*fn)(void *); void *arg; } TStart;
static DWORD WINAPI tstart(LPVOID p) { TStart s = *(TStart *)p; free(p); s.fn(s.arg); return 0; }
int plat_thread_start(void (*fn)(void *), void *arg, uint32_t stack) {
    TStart *s = malloc(sizeof *s); s->fn = fn; s->arg = arg;
    HANDLE h = CreateThread(NULL, stack, tstart, s, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!h) return 0;
    CloseHandle(h);
    return 1;
}
void plat_thread_exit(void) { ExitThread(0); }
uint32_t plat_ticks_ms(void) { return GetTickCount() - t_start; }
uint64_t plat_ticks_us(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (uint64_t)(c.QuadPart * 1000000.0 / f.QuadPart); }
void plat_sleep_ms(uint32_t ms) { Sleep(ms); }
void plat_yield(void) { SwitchToThread(); }
const char *plat_game_dir(void) { return game_dir; }
const char *plat_save_dir(void) { return save_dir; }

/* ---------------------------------------------------------------- display */
uint64_t plat_ticks_hr(void) { LARGE_INTEGER v; QueryPerformanceCounter(&v); return (uint64_t)v.QuadPart; }
uint64_t plat_ticks_hr_hz(void) { LARGE_INTEGER v; QueryPerformanceFrequency(&v); return (uint64_t)v.QuadPart; }
void plat_present(const uint8_t *pix, int w, int h, int pitch, const uint32_t *pal) {
    EnterCriticalSection(&fb_lock);
    if (fb_w != w || fb_h != h) { free(fb); fb = malloc((size_t)w * h); fb_w = w; fb_h = h; }
    for (int y = 0; y < h; y++) memcpy(fb + (size_t)y * w, pix + (size_t)y * pitch, w);
    memcpy(fb_pal, pal, sizeof fb_pal);
    fb_dirty = 1;
    LeaveCriticalSection(&fb_lock);
    if (hwnd) InvalidateRect(hwnd, NULL, FALSE);
}

/* 3DS view: top = desktop rows 0..239 (400 wide), bottom = 320x240 at the pan offset */
static uint8_t *view_buf(int *vw, int *vh) {
    if (!lay) { *vw = fb_w; *vh = fb_h; return fb; }
    static uint8_t v[400 * 480];
    memset(v, 248, sizeof v);
    for (int y = 0; y < 240 && y < fb_h; y++) memcpy(v + y * 400, fb + y * fb_w, fb_w < 400 ? fb_w : 400);
    for (int y = 0; y < 240; y++) {
        int sy = 240 + layout_pan_y + y; if (sy >= fb_h) break;
        for (int x = 0; x < 320; x++) { int sx = layout_pan_x + x; v[(240 + y) * 400 + x] = sx < fb_w ? fb[sy * fb_w + sx] : 0; }
    }
    *vw = 400; *vh = 480;
    return v;
}
static void dump_bmp(const char *path) {
    EnterCriticalSection(&fb_lock);
    if (!fb) { LeaveCriticalSection(&fb_lock); return; }
    FILE *f = fopen(path, "wb");
    if (f) {
        int w, h; uint8_t *src = view_buf(&w, &h); int rs = (w * 3 + 3) & ~3;
        uint32_t sz = 54 + rs * h;
        uint8_t hd[54] = {'B', 'M'};
        *(uint32_t *)(hd + 2) = sz; *(uint32_t *)(hd + 10) = 54; *(uint32_t *)(hd + 14) = 40;
        *(int32_t *)(hd + 18) = w; *(int32_t *)(hd + 22) = h; *(uint16_t *)(hd + 26) = 1; *(uint16_t *)(hd + 28) = 24;
        fwrite(hd, 1, 54, f);
        uint8_t *row = calloc(1, rs);
        for (int y = h - 1; y >= 0; y--) {
            for (int x = 0; x < w; x++) { uint32_t c = fb_pal[src[y * w + x]]; row[3 * x] = c & 0xFF; row[3 * x + 1] = (c >> 8) & 0xFF; row[3 * x + 2] = (c >> 16) & 0xFF; }
            fwrite(row, 1, rs, f);
        }
        free(row); fclose(f);
    }
    LeaveCriticalSection(&fb_lock);
}

/* ---------------------------------------------------------------- events */
#define EVQ 512
static PEvent evq[EVQ]; static int ev_r, ev_w; static CRITICAL_SECTION ev_lock;
static void ev_push(int type, int x, int y, int key) {
    EnterCriticalSection(&ev_lock);
    int n = (ev_w + 1) % EVQ;
    if (n != ev_r) { evq[ev_w].type = type; evq[ev_w].x = x; evq[ev_w].y = y; evq[ev_w].key = key; ev_w = n; }
    LeaveCriticalSection(&ev_lock);
}
int plat_poll_event(PEvent *e) {
    EnterCriticalSection(&ev_lock);
    int ok = ev_r != ev_w;
    if (ok) { *e = evq[ev_r]; ev_r = (ev_r + 1) % EVQ; }
    LeaveCriticalSection(&ev_lock);
    return ok;
}

static volatile DWORD skip_until;
/* scripted input for automated tests: EVO_INPUT="t_ms:click:x,y;t_ms:key:VK;..." */
static void input_script_thread(void *arg) {
    const char *s = arg;
    uint32_t t0 = GetTickCount();
    while (*s) {
        unsigned t; char kind[16]; int a = 0, b = 0, n = 0;
        char *e;
        t = (unsigned)strtoul(s, &e, 10); if (*e != ':') break; s = e + 1;
        while (*s && *s != ':' && *s != ';' && n < 15) kind[n++] = *s++; kind[n] = 0; n = 0;
        if (*s == ':') { s++; a = (int)strtol(s, &e, 10); s = e; if (*s == ',') { b = (int)strtol(s + 1, &e, 10); s = e; } }
        while (GetTickCount() - t0 < t) Sleep(5);
        if (!strcmp(kind, "click")) { ev_push(PEV_MOUSEMOVE, a, b, 0); ev_push(PEV_LDOWN, a, b, 0); Sleep(60); ev_push(PEV_LUP, a, b, 0); }
        else if (!strcmp(kind, "rclick")) { ev_push(PEV_MOUSEMOVE, a, b, 0); ev_push(PEV_RDOWN, a, b, 0); Sleep(60); ev_push(PEV_RUP, a, b, 0); }
        else if (!strcmp(kind, "dclick")) { for (int i = 0; i < 2; i++) { ev_push(PEV_LDOWN, a, b, 0); Sleep(30); ev_push(PEV_LUP, a, b, 0); Sleep(30); } }
        else if (!strcmp(kind, "move")) ev_push(PEV_MOUSEMOVE, a, b, 0);
        else if (!strcmp(kind, "key")) { ev_push(PEV_KEYDOWN, 0, 0, a); ev_push(PEV_KEYUP, 0, 0, a); }
        else if (!strcmp(kind, "char")) ev_push(PEV_CHAR, 0, 0, a);
        else if (!strcmp(kind, "btn")) ev_push(PEV_BUTTON, 0, 0, a);
        else if (!strcmp(kind, "touch")) { ev_push(PEV_TOUCHDOWN, a, b, 0); Sleep(60); ev_push(PEV_TOUCHUP, a, b, 0); }
        else if (!strcmp(kind, "rtouch")) { ev_push(PEV_TOUCHDOWN, a, b, 1); Sleep(60); ev_push(PEV_TOUCHUP, a, b, 1); }
        else if (!strcmp(kind, "pan")) ev_push(PEV_PAN, a, b, 0);
        else if (!strcmp(kind, "tdown")) ev_push(PEV_TOUCHDOWN, a, b, 0);
        else if (!strcmp(kind, "tmove")) ev_push(PEV_TOUCHMOVE, a, b, 0);
        else if (!strcmp(kind, "tup")) ev_push(PEV_TOUCHUP, a, b, 0);
        else if (!strcmp(kind, "skip")) skip_until = GetTickCount() + 300;   /* movie skip, as if Esc were held */
        else if (!strcmp(kind, "shot")) { char p[600]; snprintf(p, sizeof p, "%s_%d.bmp", shot_prefix ? shot_prefix : "shot", a); dump_bmp(p); }
        while (*s == ';' || *s == ' ') s++;
    }
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    int x = (short)LOWORD(l) / scale, y = (short)HIWORD(l) / scale;
    if (lay) {
        static int down, right;
        int bx = x, by = y - 240;
        switch (m) {
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
            if (by < 0 || bx >= 320) return 0;
            SetCapture(h); down = 1; right = m == WM_RBUTTONDOWN; ev_push(PEV_TOUCHDOWN, bx, by, right); return 0;
        case WM_MOUSEMOVE: if (down) ev_push(PEV_TOUCHMOVE, bx < 0 ? 0 : bx > 319 ? 319 : bx, by < 0 ? 0 : by > 239 ? 239 : by, 0); return 0;
        case WM_LBUTTONUP: case WM_RBUTTONUP: if (down) { ReleaseCapture(); down = 0; ev_push(PEV_TOUCHUP, bx, by, right); } return 0;
        case WM_KEYDOWN: {
            int b = 0;
            switch (w) { case VK_UP: b = 256; break; case VK_DOWN: b = 512; break; case VK_LEFT: b = 1024; break; case VK_RIGHT: b = 2048; break;
                         case 'Z': b = 1; break; case 'X': b = 2; break; case 'C': b = 4; break; case 'V': b = 8; break;
                         case 'Q': b = 16; break; case 'W': b = 32; break; case VK_RETURN: b = 64; break; case VK_BACK: case VK_TAB: b = 128; break;
                         case 'I': ev_push(PEV_PAN, 0, -24, 0); return 0; case 'K': ev_push(PEV_PAN, 0, 24, 0); return 0;
                         case 'J': ev_push(PEV_PAN, -24, 0, 0); return 0; case 'L': ev_push(PEV_PAN, 24, 0, 0); return 0; }
            if (b) { ev_push(PEV_BUTTON, 0, 0, b); return 0; }
            break;
        }
        case WM_CHAR: return 0;
        }
    }
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        EnterCriticalSection(&fb_lock);
        if (fb) {
            int vw, vh; uint8_t *src = view_buf(&vw, &vh);
            struct { BITMAPINFOHEADER h; RGBQUAD p[256]; } bi;
            memset(&bi, 0, sizeof bi);
            bi.h.biSize = sizeof bi.h; bi.h.biWidth = vw; bi.h.biHeight = -vh; bi.h.biPlanes = 1; bi.h.biBitCount = 8;
            bi.h.biClrUsed = 256;
            for (int i = 0; i < 256; i++) { bi.p[i].rgbRed = (fb_pal[i] >> 16) & 0xFF; bi.p[i].rgbGreen = (fb_pal[i] >> 8) & 0xFF; bi.p[i].rgbBlue = fb_pal[i] & 0xFF; }
            uint8_t *tmp = malloc((size_t)((vw + 3) & ~3) * vh);
            int rs = (vw + 3) & ~3;
            for (int yy = 0; yy < vh; yy++) memcpy(tmp + yy * rs, src + yy * vw, vw);
            StretchDIBits(dc, 0, 0, vw * scale, vh * scale, 0, 0, vw, vh, tmp, (BITMAPINFO *)&bi, DIB_RGB_COLORS, SRCCOPY);
            free(tmp);
        }
        LeaveCriticalSection(&fb_lock);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: ev_push(PEV_MOUSEMOVE, x, y, 0); return 0;
    case WM_LBUTTONDOWN: SetCapture(h); ev_push(PEV_LDOWN, x, y, 0); return 0;
    case WM_LBUTTONUP: ReleaseCapture(); ev_push(PEV_LUP, x, y, 0); return 0;
    case WM_RBUTTONDOWN: ev_push(PEV_RDOWN, x, y, 0); return 0;
    case WM_RBUTTONUP: ev_push(PEV_RUP, x, y, 0); return 0;
    case WM_KEYDOWN: ev_push(PEV_KEYDOWN, 0, 0, (int)w); return 0;
    case WM_KEYUP: ev_push(PEV_KEYUP, 0, 0, (int)w); return 0;
    case WM_CHAR: ev_push(PEV_CHAR, 0, 0, (int)w); return 0;
    case WM_CLOSE: ev_push(PEV_QUIT, 0, 0, 0); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

/* ---------------------------------------------------------------- audio (waveOut) */
static PAudioFill audio_fill;
static void audio_thread(void *arg) {
    int rate = (int)(intptr_t)arg;
    WAVEFORMATEX wf = {0};
    wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 2; wf.nSamplesPerSec = rate; wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4; wf.nAvgBytesPerSec = rate * 4;
    HWAVEOUT wo;
    if (waveOutOpen(&wo, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) return;
    enum { NB = 4, FR = 1024 };
    static int16_t bufs[NB][FR * 2];
    WAVEHDR hdr[NB];
    memset(hdr, 0, sizeof hdr);
    for (int i = 0; i < NB; i++) {
        hdr[i].lpData = (LPSTR)bufs[i]; hdr[i].dwBufferLength = FR * 4;
        waveOutPrepareHeader(wo, &hdr[i], sizeof hdr[i]);
        audio_fill(bufs[i], FR);
        waveOutWrite(wo, &hdr[i], sizeof hdr[i]);
    }
    for (;;) {
        for (int i = 0; i < NB; i++) {
            if (hdr[i].dwFlags & WHDR_DONE) {
                audio_fill(bufs[i], FR);
                waveOutWrite(wo, &hdr[i], sizeof hdr[i]);
            }
        }
        Sleep(5);
    }
}
static void silent_audio_thread(void *arg) {
    int rate = (int)(intptr_t)arg; static int16_t buf[1024 * 2];
    for (;;) { audio_fill(buf, 1024); Sleep((DWORD)(1024 * 1000 / rate)); }
}
void plat_audio_start(PAudioFill fill, int rate) {
    audio_fill = fill;
    if (getenv("EVO_NOSOUND")) { plat_thread_start(silent_audio_thread, (void *)(intptr_t)rate, 0x10000); return; }
    plat_thread_start(audio_thread, (void *)(intptr_t)rate, 0x10000);
}

extern int rt_main(void);
extern void rt_crash_report(void);
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep) {
    plat_log("HOST CRASH: code %08lX at %p = exe+%llX (fault address %p)", ep->ExceptionRecord->ExceptionCode,
             ep->ExceptionRecord->ExceptionAddress, (unsigned long long)((char *)ep->ExceptionRecord->ExceptionAddress - (char *)GetModuleHandleA(NULL)),
             (void *)ep->ExceptionRecord->ExceptionInformation[1]);
    extern void rt_crash_locate(void *pc); rt_crash_locate(ep->ExceptionRecord->ExceptionAddress);
    rt_crash_report();
    fflush(NULL);
    ExitProcess(4);
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char **argv) {
    t_start = GetTickCount();
    SetUnhandledExceptionFilter(crash_filter);
    AddVectoredExceptionHandler(1, (PVECTORED_EXCEPTION_HANDLER)crash_filter);
    timeBeginPeriod(1);
    InitializeCriticalSection(&fb_lock);
    InitializeCriticalSection(&ev_lock);
    const char *e;
    if ((e = getenv("EVO_GAME_DIR"))) snprintf(game_dir, sizeof game_dir, "%s", e);
    if ((e = getenv("EVO_SAVE_DIR"))) snprintf(save_dir, sizeof save_dir, "%s", e);
    size_t n = strlen(game_dir); if (n && game_dir[n - 1] != '/' && game_dir[n - 1] != '\\') strcat(game_dir, "/");
    n = strlen(save_dir); if (n && save_dir[n - 1] != '/' && save_dir[n - 1] != '\\') strcat(save_dir, "/");
    CreateDirectoryA(save_dir, NULL);
    headless = getenv("EVO_HEADLESS") != NULL;
    lay = getenv("EVO_LAYOUT") && !strcmp(getenv("EVO_LAYOUT"), "3ds");
    if ((e = getenv("EVO_QUIT_MS"))) quit_ms = (uint32_t)atoi(e);
    if ((e = getenv("EVO_SHOT"))) shot_prefix = e;
    if ((e = getenv("EVO_SHOT_MS"))) shot_ms = (uint32_t)atoi(e);
    if ((e = getenv("EVO_SCALE"))) scale = atoi(e) > 0 ? atoi(e) : 1;
    char lp[600]; snprintf(lp, sizeof lp, "%slog.txt", save_dir);
    logfp = fopen(lp, "w");
    extern int rt_verbose; if (getenv("EVO_VERBOSE")) rt_verbose = 1;
    if (!headless) {
        WNDCLASSA wc = {0};
        wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "EvoRec";
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassA(&wc);
        RECT r = {0, 0, (lay ? 400 : 640) * scale, 480 * scale};
        AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME, FALSE);
        hwnd = CreateWindowA("EvoRec", "Evolution (recompiled)", (WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME) | WS_VISIBLE,
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    }
    if ((e = getenv("EVO_INPUT"))) plat_thread_start(input_script_thread, (void *)e, 0x10000);
    rt_main();
    uint32_t last_shot = GetTickCount(); int shot_n = 0;
    for (;;) {
        MSG m;
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) ExitProcess(0);
            TranslateMessage(&m); DispatchMessageA(&m);
        }
        uint32_t now = GetTickCount();
        if (shot_prefix && now - last_shot >= shot_ms) {
            char p[600]; snprintf(p, sizeof p, "%s_%03d.bmp", shot_prefix, shot_n++); dump_bmp(p); last_shot = now;
        }
        if (quit_ms && now - t_start >= quit_ms) {
            if (shot_prefix) { char p[600]; snprintf(p, sizeof p, "%s_final.bmp", shot_prefix); dump_bmp(p); }
            plat_log("quit timer reached"); { extern void fntrace_exit(void); fntrace_exit(); }
            extern void rt_stats(void); rt_stats();
            FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
            plat_log("process CPU time: user %.2f s, kernel %.2f s over %.1f s", (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime) / 1e7, (((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) / 1e7, (now - t_start) / 1000.0);
            fflush(NULL);
            ExitProcess(0);
        }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    }
}

int plat_text_input(const char *hint, const char *initial, char *out, int max) {
    /* PC: EVO_TEXT supplies the text for automated tests; otherwise keep the field */
    (void)hint; (void)initial;
    const char *t = getenv("EVO_TEXT");
    if (!t) return 0;
    snprintf(out, max, "%s", t);
    return 1;
}

void plat_movie_frame(const uint8_t *pix, const uint8_t *rgb_pal, int w, int h) { (void)pix; (void)rgb_pal; (void)w; (void)h; }
void plat_busy_hint(const char *text) { (void)text; }
int plat_skip_pressed(void) { return (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0 || GetTickCount() < skip_until; }
