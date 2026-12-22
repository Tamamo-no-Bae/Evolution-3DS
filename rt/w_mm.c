/* WINMM (mmio, timers, mci), MSACM32 (IMA ADPCM), SMACKW32 and DPLAYX host implementation. */
#include "rt.h"
#include <string.h>

#define A(n) ARG(n)
#define S(n) gstr(ARG(n))

/* ------------------------------------------------------------------ mmio */
/* A host file, or a memory file (MMIOINFO.fccIOProc = 'MEM ', pchBuffer/cchBuffer: the game reads
 * its sounds from Sfx.mrd resources this way - without it, no creature sounds). */
typedef struct { FILE *fp; uint32_t mem, memsz; uint32_t buf, bufsz; int32_t pos; int32_t bufoff; uint32_t bufn; int used, own_buf; } Mmio;   /* own_buf: buf was allocated here (free it); else the game's */
static Mmio mmios[32];
static Mmio *mm_get(uint32_t h) { uint32_t i = h - 0xA000; return (i < 32 && mmios[i].used) ? &mmios[i] : NULL; }
static uint32_t mm_rd(Mmio *m, int32_t pos, void *dst, uint32_t n) {
    if (pos < 0) return 0;
    if (!m->fp) {
        if ((uint32_t)pos >= m->memsz) return 0;
        if (n > m->memsz - (uint32_t)pos) n = m->memsz - (uint32_t)pos;
        memcpy(dst, GPTR(m->mem + (uint32_t)pos), n);
        return n;
    }
    fseek(m->fp, pos, SEEK_SET);
    return (uint32_t)fread(dst, 1, n, m->fp);
}
static int32_t mm_size(Mmio *m) {
    if (!m->fp) return (int32_t)m->memsz;
    fseek(m->fp, 0, SEEK_END); return (int32_t)ftell(m->fp);
}
HOSTFN(H_WINMM_mmioOpenA) {
    uint32_t info = A(1), fl = A(2);
    FILE *fp = NULL; uint32_t mem = 0, memsz = 0;
    if (info && RD32(info + 4) == 0x204D454Du) {           /* FOURCC_MEM */
        mem = RD32(info + 0x18); memsz = RD32(info + 0x14);
        if (!mem) { WR32(info + 0xC, 257); c->eax = 0; RET_STD(3); return; }
    } else {
        fp = A(0) ? ((fl & 3) ? plat_fopen(S(0), "r+b") : plat_fopen(S(0), "rb")) : NULL;
        if (!fp) { if (info) WR32(info + 0xC, 257); c->eax = 0; RET_STD(3); return; }
    }
    for (int i = 0; i < 32; i++) if (!mmios[i].used) {
        Mmio *m = &mmios[i]; memset(m, 0, sizeof *m); m->used = 1; m->fp = fp; m->mem = mem; m->memsz = memsz;
        /* a memory file's I/O buffer is the memory itself (mmioGetInfo -> pchNext reads from it) */
        if (!fp) { m->buf = mem; m->bufsz = memsz; m->bufn = memsz; m->bufoff = 0; }
        else if (fl & 0x10000) { m->bufsz = 8192; m->buf = g_calloc(m->bufsz); m->own_buf = 1; }
        c->eax = 0xA000 + i; RET_STD(3); return;
    }
    if (fp) fclose(fp);
    c->eax = 0; RET_STD(3);
}
HOSTFN(H_WINMM_mmioClose) { Mmio *m = mm_get(A(0)); if (m) { if (m->fp) fclose(m->fp); if (m->buf && m->own_buf) g_free(m->buf); m->used = 0; } c->eax = 0; RET_STD(2); }
HOSTFN(H_WINMM_mmioRead) {
    Mmio *m = mm_get(A(0));
    if (!m) { c->eax = (uint32_t)-1; RET_STD(3); return; }
    uint32_t n = mm_rd(m, m->pos, GPTR(A(1)), A(2));
    m->pos += (int32_t)n;
    c->eax = n; RET_STD(3);
}
HOSTFN(H_WINMM_mmioSeek) {
    Mmio *m = mm_get(A(0));
    if (!m) { c->eax = (uint32_t)-1; RET_STD(3); return; }
    int32_t off = (int32_t)A(1);
    if (A(2) == 0) m->pos = off; else if (A(2) == 1) m->pos += off;
    else m->pos = mm_size(m) + off;
    c->eax = (uint32_t)m->pos; RET_STD(3);
}
HOSTFN(H_WINMM_mmioSetBuffer) {
    Mmio *m = mm_get(A(0));
    if (m) { if (m->buf && m->own_buf) g_free(m->buf); m->bufsz = A(2); m->own_buf = !A(1) && A(2); m->buf = A(1) ? A(1) : (A(2) ? g_calloc(A(2)) : 0); m->bufn = 0; m->bufoff = m->pos; }
    c->eax = 0; RET_STD(4);
}
HOSTFN(H_WINMM_mmioGetInfo) {
    Mmio *m = mm_get(A(0)); uint32_t p = A(1);
    memset(GPTR(p), 0, 0x48);
    if (m) {
        if (m->pos < m->bufoff || m->pos > m->bufoff + (int32_t)m->bufn) { m->bufoff = m->pos; m->bufn = 0; }
        WR32(p + 0x14, m->bufsz); WR32(p + 0x18, m->buf); WR32(p + 0x1C, m->buf + (uint32_t)(m->pos - m->bufoff));
        WR32(p + 0x20, m->buf + m->bufn); WR32(p + 0x24, m->buf + m->bufn);
        WR32(p + 0x28, (uint32_t)m->bufoff); WR32(p + 0x2C, (uint32_t)(m->bufoff + (int32_t)m->bufn)); WR32(p + 0x44, A(0));
    }
    c->eax = 0; RET_STD(3);
}
HOSTFN(H_WINMM_mmioSetInfo) {
    Mmio *m = mm_get(A(0)); uint32_t p = A(1);
    if (m && m->buf) m->pos = m->bufoff + (int32_t)(RD32(p + 0x1C) - m->buf);
    c->eax = 0; RET_STD(3);
}
HOSTFN(H_WINMM_mmioAdvance) {
    Mmio *m = mm_get(A(0)); uint32_t p = A(1);
    if (!m || !m->buf) { c->eax = 258; RET_STD(3); return; }
    if (p) m->pos = m->bufoff + (int32_t)(RD32(p + 0x1C) - m->buf);
    if (!m->fp) {   /* memory file: the buffer already holds everything */
        if (p) { WR32(p + 0x18, m->buf); WR32(p + 0x20, m->buf + m->bufn); WR32(p + 0x24, m->buf + m->bufn); WR32(p + 0x28, 0); WR32(p + 0x2C, m->bufn); }
        c->eax = 0; RET_STD(3); return;
    }
    m->bufoff = m->pos;
    m->bufn = mm_rd(m, m->pos, GPTR(m->buf), m->bufsz);
    if (p) {
        WR32(p + 0x18, m->buf); WR32(p + 0x1C, m->buf); WR32(p + 0x20, m->buf + m->bufn); WR32(p + 0x24, m->buf + m->bufn);
        WR32(p + 0x28, (uint32_t)m->bufoff); WR32(p + 0x2C, (uint32_t)(m->bufoff + (int32_t)m->bufn));
    }
    c->eax = 0; RET_STD(3);
}
static int rd_ck(Mmio *m, uint32_t *id, uint32_t *size) {
    uint8_t h[8];
    if (mm_rd(m, m->pos, h, 8) != 8) return 0;
    *id = h[0] | h[1] << 8 | h[2] << 16 | (uint32_t)h[3] << 24; *size = h[4] | h[5] << 8 | h[6] << 16 | (uint32_t)h[7] << 24;
    return 1;
}
HOSTFN(H_WINMM_mmioDescend) {
    Mmio *m = mm_get(A(0)); uint32_t ck = A(1), parent = A(2), fl = A(3);
    if (!m) { c->eax = 256; RET_STD(4); return; }
    int32_t end = parent ? (int32_t)(RD32(parent + 12) + RD32(parent + 4)) : 0x7FFFFFFF;
    uint32_t want = RD32(ck), wtype = RD32(ck + 8);
    for (;;) {
        uint32_t id, size;
        if (m->pos + 8 > end || !rd_ck(m, &id, &size)) { c->eax = 265; RET_STD(4); return; }   /* MMIOERR_CHUNKNOTFOUND */
        uint32_t type = 0;
        if (id == 0x46464952 || id == 0x5453494C) { uint8_t t[4]; if (mm_rd(m, m->pos + 8, t, 4) == 4) type = t[0] | t[1] << 8 | t[2] << 16 | (uint32_t)t[3] << 24; }
        int match;
        if (fl & 0x20) match = id == 0x46464952 && (!wtype || type == wtype);
        else if (fl & 0x40) match = id == 0x5453494C && (!wtype || type == wtype);
        else if (fl & 0x10) match = id == want;
        else match = 1;
        if (match) {
            WR32(ck, id); WR32(ck + 4, size); WR32(ck + 8, type); WR32(ck + 12, (uint32_t)(m->pos + 8)); WR32(ck + 16, 0);
            m->pos += 8 + ((id == 0x46464952 || id == 0x5453494C) ? 4 : 0);
            c->eax = 0; RET_STD(4); return;
        }
        m->pos += 8 + (int32_t)((size + 1) & ~1u);
    }
}
HOSTFN(H_WINMM_mmioAscend) {
    Mmio *m = mm_get(A(0)); uint32_t ck = A(1);
    if (m) m->pos = (int32_t)(RD32(ck + 12) + ((RD32(ck + 4) + 1) & ~1u));
    c->eax = 0; RET_STD(3);
}

/* ------------------------------------------------------------------ multimedia timers */
typedef struct { int used; uint32_t delay, proc, user, flags; volatile int stop; GThread *t; uint32_t id; } MMTimer;
static MMTimer mmt[16];
static void mmtimer_thread(void *arg) {
    MMTimer *tm = arg;
    cur_thread = tm->t;
    uint64_t next = plat_ticks_us() + (uint64_t)tm->delay * 1000;
    for (;;) {
        uint64_t now = plat_ticks_us();
        if (now < next) { uint32_t ms = (uint32_t)((next - now) / 1000); plat_sleep_ms(ms ? ms : 1); continue; }
        if (tm->stop) break;
        gil_lock();
        if (!tm->stop) {
            if (tm->flags & 0x10) { KObj *k = handle_get_kind(tm->proc, HK_EVENT); if (k) { k->signaled = 1; sync_notify(0); } }   /* TIME_CALLBACK_EVENT_SET: wake waiters */
            else {
                static int logged[16];
                if (rt_verbose && logged[tm->id & 15]++ < 3) rt_log("timer %X callback %08X", tm->id, tm->proc);
                guest_call(tm->proc, 5, (uint32_t[]){ tm->id, 0, tm->user, 0, 0 });
            }
        }
        gil_unlock();
        if (!(tm->flags & 1)) break;
        next += (uint64_t)tm->delay * 1000;
        if (plat_ticks_us() > next + 200000) next = plat_ticks_us();
    }
    /* free the timer's guest stack for reuse: every load sets 4-5 timers; never freed, the 3.9 MB stack
     * area ran out on the second load (HW 2026-12-09: "out of guest stack space") */
    gil_lock(); tm->t->exited = 2; gil_unlock();
    tm->used = 0;
}
HOSTFN(H_WINMM_timeSetEvent) {
    for (int i = 0; i < 16; i++) if (!mmt[i].used) {
        MMTimer *tm = &mmt[i];
        memset(tm, 0, sizeof *tm);
        tm->used = 1; tm->delay = A(0) ? A(0) : 1; tm->proc = A(2); tm->user = A(3); tm->flags = A(4); tm->id = 0x40 + i;
        rt_log("timeSetEvent(delay %u, res %u, proc %08X, user %08X, flags %X)", A(0), A(1), A(2), A(3), A(4));
        tm->t = thread_new(0x40000);
        tm->t->start = 0;
        plat_thread_start(mmtimer_thread, tm, 0x10000);
        c->eax = tm->id; RET_STD(5); return;
    }
    c->eax = 0; RET_STD(5);
}
HOSTFN(H_WINMM_timeKillEvent) {
    rt_log("timeKillEvent(%X)", A(0));
    uint32_t i = A(0) - 0x40;
    if (i < 16 && mmt[i].used) mmt[i].stop = 1;
    c->eax = 0; RET_STD(1);
}
HOSTFN(H_WINMM_timeGetDevCaps) { WR32(A(0), 1); WR32(A(0) + 4, 1000000); c->eax = 0; RET_STD(2); }
HOSTFN(H_WINMM_timeBeginPeriod) { c->eax = 0; RET_STD(1); }
HOSTFN(H_WINMM_timeEndPeriod) { c->eax = 0; RET_STD(1); }
/* MCI: only the CD audio device, played from MUSIC\Track N-1.wav (w_dd.c music_*) */
void mixer_ensure(void); void music_play(int from, int to); void music_stop(void); int music_playing(void);
HOSTFN(H_WINMM_mciSendStringA) {
    const char *cmd = S(0);
    char ret[64] = "";
    int from = 0, to = 0;
    if (strncmp(cmd, "status cdaudio mode", 19)) rt_log("mciSendString(\"%s\")", cmd);
    if (!strncmp(cmd, "play cdaudio", 12)) {
        const char *p = strstr(cmd, "from"), *q = strstr(cmd, " to ");
        if (p) from = atoi(p + 4);
        if (q) to = atoi(q + 4);
        if (from > 0 && !getenv("EVO_NOMUSIC")) { mixer_ensure(); music_play(from, to); }
    } else if (!strncmp(cmd, "stop cdaudio", 12) || !strncmp(cmd, "close cdaudio", 13) || !strncmp(cmd, "pause cdaudio", 13)) music_stop();
    else if (!strncmp(cmd, "status cdaudio mode", 19)) strcpy(ret, music_playing() ? "playing" : "stopped");
    else if (!strncmp(cmd, "status cdaudio number of tracks", 31)) strcpy(ret, "6");
    else if (!strncmp(cmd, "status cdaudio media present", 28)) strcpy(ret, "true");
    if (A(1) && A(2)) { uint32_t n = (uint32_t)strlen(ret); if (n >= A(2)) n = A(2) - 1; memcpy(GPTR(A(1)), ret, n); WR8(A(1) + n, 0); }
    c->eax = 0; RET_STD(4);
}

/* ------------------------------------------------------------------ ACM: IMA ADPCM -> PCM16 */
static const int ima_index[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
static const int ima_step[89] = { 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
typedef struct { int used; int chans, block, spb; } AcmStream;
static AcmStream acms[8];
static inline int16_t ima_nib(int nib, int *pred, int *idx) {
    int step = ima_step[*idx];
    int diff = step >> 3;
    if (nib & 1) diff += step >> 2; if (nib & 2) diff += step >> 1; if (nib & 4) diff += step;
    if (nib & 8) *pred -= diff; else *pred += diff;
    if (*pred > 32767) *pred = 32767; if (*pred < -32768) *pred = -32768;
    *idx += ima_index[nib]; if (*idx < 0) *idx = 0; if (*idx > 88) *idx = 88;
    return (int16_t)*pred;
}
int ima_block(const uint8_t *in, int ch, int spb, int16_t *out) {
    int pred[2], idx[2];
    for (int c = 0; c < ch; c++) {
        pred[c] = (int16_t)(in[4 * c] | in[4 * c + 1] << 8); idx[c] = in[4 * c + 2]; if (idx[c] > 88) idx[c] = 88;
        out[c] = (int16_t)pred[c];
    }
    const uint8_t *p = in + 4 * ch;
    int n = 1;
    while (n < spb) {
        for (int c = 0; c < ch; c++) {
            for (int k = 0; k < 4; k++) {
                uint8_t b = p[c * 4 + k];
                int s0 = n + 2 * k, s1 = n + 2 * k + 1;
                int16_t v0 = ima_nib(b & 15, &pred[c], &idx[c]);
                int16_t v1 = ima_nib(b >> 4, &pred[c], &idx[c]);
                if (s0 < spb) out[s0 * ch + c] = v0;
                if (s1 < spb) out[s1 * ch + c] = v1;
            }
        }
        p += 4 * ch;
        n += 8;
    }
    return spb;
}
HOSTFN(H_MSACM32_acmStreamOpen) {
    uint32_t src = A(2);
    int tag = RD16(src);
    if (tag != 17) { rt_log("acmStreamOpen: unsupported format tag %d", tag); c->eax = 512; RET_STD(8); return; }
    for (int i = 0; i < 8; i++) if (!acms[i].used) {
        AcmStream *s = &acms[i]; s->used = 1; s->chans = RD16(src + 2); s->block = RD16(src + 12);
        s->spb = RD16(src + 16) == 2 ? RD16(src + 18) : (s->block - 4 * s->chans) * 8 / (4 * s->chans) + 1;
        if (A(0)) WR32(A(0), 0xB000 + i);
        c->eax = 0; RET_STD(8); return;
    }
    c->eax = 512; RET_STD(8);
}
HOSTFN(H_MSACM32_acmStreamClose) { uint32_t i = A(0) - 0xB000; if (i < 8) acms[i].used = 0; c->eax = 0; RET_STD(2); }
HOSTFN(H_MSACM32_acmStreamSize) {
    uint32_t i = A(0) - 0xB000; AcmStream *s = i < 8 ? &acms[i] : NULL;
    if (!s) { c->eax = 5; RET_STD(4); return; }
    uint32_t n = A(1);
    if ((A(3) & 1) == 0) WR32(A(2), (n / (uint32_t)s->block) * (uint32_t)(s->spb * s->chans * 2));
    else WR32(A(2), ((n + (uint32_t)(s->spb * s->chans * 2) - 1) / (uint32_t)(s->spb * s->chans * 2)) * (uint32_t)s->block);
    c->eax = 0; RET_STD(4);
}
HOSTFN(H_MSACM32_acmStreamPrepareHeader) { WR32(A(1) + 4, RD32(A(1) + 4) | 0x20000); c->eax = 0; RET_STD(3); }
HOSTFN(H_MSACM32_acmStreamUnprepareHeader) { WR32(A(1) + 4, RD32(A(1) + 4) & ~0x20000u); c->eax = 0; RET_STD(3); }
HOSTFN(H_MSACM32_acmStreamConvert) {
    uint32_t i = A(0) - 0xB000; AcmStream *s = i < 8 ? &acms[i] : NULL; uint32_t h = A(1);
    if (!s) { c->eax = 5; RET_STD(3); return; }
    uint32_t src = RD32(h + 0xC), slen = RD32(h + 0x10), dst = RD32(h + 0x1C), dlen = RD32(h + 0x20);
    uint32_t bo = (uint32_t)(s->spb * s->chans * 2);
    uint32_t used = 0, out = 0;
    static int16_t tmp[8192 * 2];
    while (used + (uint32_t)s->block <= slen && out + bo <= dlen && s->spb <= 8192) {
        ima_block(GPTR(src + used), s->chans, s->spb, tmp);
        memcpy(GPTR(dst + out), tmp, bo);
        used += (uint32_t)s->block; out += bo;
    }
    WR32(h + 0x14, used); WR32(h + 0x24, out);
    WR32(h + 4, RD32(h + 4) | 0x10000);   /* ACMSTREAMHEADER_STATUSF_DONE */
    c->eax = 0; RET_STD(3);
}
HOSTFN(H_MSACM32_acmFormatSuggest) {
    uint32_t src = A(1), dst = A(2);
    WR16(dst, 1); WR16(dst + 2, RD16(src + 2)); WR32(dst + 4, RD32(src + 4));
    WR16(dst + 14, 16); WR16(dst + 12, (uint16_t)(2 * RD16(src + 2))); WR32(dst + 8, RD32(src + 4) * 2 * RD16(src + 2));
    if (A(3) >= 18) WR16(dst + 16, 0);
    c->eax = 0; RET_STD(5);
}
HOSTFN(H_MSACM32_acmFormatTagDetailsA) {
    uint32_t d = A(1);
    WR32(d + 8, 17); WR32(d + 12, 20); WR32(d + 16, 0); WR32(d + 20, 1); gstrcpy(d + 24, "IMA ADPCM", 48);
    c->eax = 0; RET_STD(3);
}

/* ------------------------------------------------------------------ Smacker (movies: not yet supported) */
/* SMACKW32 (ordinals from the game's SMACKW32.DLL): 14 SmackOpen, 18 SmackClose, 19 SmackDoFrame,
 * 21 SmackNextFrame, 23 SmackToBuffer, 28 SmackToBufferRect, 32 SmackWait, 38 SmackSoundUseDirectSound.
 * The decoder is rt/smacker.c. The guest struct follows RAD's layout for the fields the game reads:
 * +4 Width, +8 Height, +0xC Frames, +0x10 MSPerFrame, +0x68 NewPalette, +0x6C Palette[768],
 * +0x374 FrameNum, +0x380..0x38C LastRect x/y/w/h. Audio goes to the mixer (w_dd.c movie_audio_*),
 * the picture also to the platform's full-colour overlay (plat_movie_frame). A or B (3DS) / Esc (PC)
 * skips (the game polls GetAsyncKeyState(VK_ESCAPE)). */
#include "smacker.h"
extern uint8_t rgb_to_index(uint32_t colorref);
void wnd_set_key(int vk, int down);
void desktop_dirty(void);
void mixer_ensure(void); void movie_audio_reset(int rate); void movie_audio_push(const int16_t *smp, uint32_t n, int chans); uint32_t movie_audio_queued(void);
typedef struct { uint32_t g; SmkFile *f; uint32_t w, h, frames; int us; int chans; uint64_t t0, next; int rect_pending; uint8_t remap[256]; uint32_t frame_shown; } Movie;
static Movie mv[2];
static Movie *mv_of(uint32_t g) { for (int i = 0; i < 2; i++) if (mv[i].g && mv[i].g == g) return &mv[i]; return NULL; }
int movie_playing;
HOSTFN(H_SMACKW32_ord14) {   /* SmackOpen(name, flags, extrabuf) */
    const char *name = S(0);
    FILE *fp = plat_fopen(name, "rb");
    if (!fp) {   /* the intro lives in MOVIES\bc (moved there by the user: on Windows it switches the resolution) */
        const char *b = strrchr(name, '\\'); b = b ? b + 1 : name;
        char low[64]; int k = 0; for (; b[k] && k < 63; k++) low[k] = (char)((b[k] >= 'A' && b[k] <= 'Z') ? b[k] + 32 : b[k]); low[k] = 0;
        int n;
        if (sscanf(low, "intro_%d.smk", &n) == 1) {
            char alt[96]; snprintf(alt, sizeof alt, "C:\\EVOLUTION\\MOVIES\\bc\\INTRO_%d.SMK", n);
            fp = plat_fopen(alt, "rb");
        }
    }
    SmkFile *f = fp ? smk_open(fp) : NULL;
    Movie *m = NULL;
    for (int i = 0; i < 2 && f; i++) if (!mv[i].g) { m = &mv[i]; break; }
    if (!f || !m) { rt_log("SmackOpen(%s) -> %s", name, fp ? "not a Smacker file" : "missing"); if (f) smk_close(f); c->eax = 0; RET_STD(3); return; }
    memset(m, 0, sizeof *m);
    m->f = f; smk_info(f, &m->w, &m->h, &m->frames, &m->us);
    int bits = 16; uint32_t rate = smk_audio_rate(f, &m->chans, &bits);
    m->g = g_calloc(0x3C0);
    WR32(m->g, 0x324B4D53); WR32(m->g + 4, m->w); WR32(m->g + 8, m->h); WR32(m->g + 0xC, m->frames); WR32(m->g + 0x10, (uint32_t)(m->us / 1000));
    mixer_ensure(); movie_audio_reset((int)rate);
    m->t0 = plat_ticks_us(); m->next = m->t0;
    movie_playing = 1;
    rt_log("SmackOpen(%s): %ux%u, %u frames, %d us/frame, audio %u Hz %d ch", name, m->w, m->h, m->frames, m->us, rate, m->chans);
    c->eax = m->g; RET_STD(3);
}
HOSTFN(H_SMACKW32_ord18) {   /* SmackClose */
    Movie *m = mv_of(A(0));
    if (m) { rt_log("SmackClose: frame %u of %u", RD32(m->g + 0x374), m->frames); smk_close(m->f); g_free(m->g); memset(m, 0, sizeof *m); }
    movie_audio_reset(0);
    plat_movie_frame(NULL, NULL, 0, 0);
    wnd_set_key(0x1B, 0);
    movie_playing = 0;
    { extern void wnd_invalidate_all(void); wnd_invalidate_all(); }   /* like leaving exclusive mode: everything repaints */
    c->eax = 0; RET_STD(1);
}
HOSTFN(H_SMACKW32_ord19) {   /* SmackDoFrame: decode FrameNum */
    Movie *m = mv_of(A(0));
    if (m) {
        uint32_t n = RD32(m->g + 0x374);
        if (smk_decode(m->f, n)) {
            int chg; const uint8_t *pal = smk_palette(m->f, &chg);
            if (chg) {
                memcpy(GPTR(m->g + 0x6C), pal, 768); WR32(m->g + 0x68, 1);
                for (int i = 0; i < 256; i++) m->remap[i] = rgb_to_index((uint32_t)pal[3 * i] | (uint32_t)pal[3 * i + 1] << 8 | (uint32_t)pal[3 * i + 2] << 16);
            } else WR32(m->g + 0x68, 0);
            uint32_t an; const int16_t *a = smk_audio(m->f, &an);
            if (an) movie_audio_push(a, an, m->chans);
            plat_movie_frame(smk_pixels(m->f), pal, (int)m->w, (int)m->h);
            m->rect_pending = 1;
        }
    }
    c->eax = 0; RET_STD(1);
}
HOSTFN(H_SMACKW32_ord21) {   /* SmackNextFrame */
    Movie *m = mv_of(A(0));
    if (m) { uint32_t n = RD32(m->g + 0x374) + 1; if (n >= m->frames) n = 0; WR32(m->g + 0x374, n); m->next += (uint64_t)m->us; }
    c->eax = 0; RET_STD(1);
}
HOSTFN(H_SMACKW32_ord23) {   /* SmackToBuffer(smk, left, top, pitch, destheight, buf, flags) */
    Movie *m = mv_of(A(0));
    if (m && A(5)) {
        int left = (int)A(1), top = (int)A(2), pitch = (int)A(3), dh = (int)A(4); uint32_t buf = A(5), fl = A(6);
        const uint8_t *px = smk_pixels(m->f); const uint8_t *pal = smk_palette(m->f, NULL);
        for (int y = 0; y < (int)m->h && top + y < dh; y++) {
            const uint8_t *src = px + (size_t)y * m->w;
            if (fl & 0x80000000u) {   /* 16-bit (555 or 565) */
                int is565 = (fl & 0x40000000u) == 0;
                for (uint32_t x = 0; x < m->w; x++) {
                    const uint8_t *c3 = pal + 3 * src[x];
                    uint16_t v = is565 ? (uint16_t)(((c3[0] & 0xF8) << 8) | ((c3[1] & 0xFC) << 3) | (c3[2] >> 3)) : (uint16_t)(((c3[0] & 0xF8) << 7) | ((c3[1] & 0xF8) << 2) | (c3[2] >> 3));
                    WR16(buf + (uint32_t)((top + y) * pitch) + (uint32_t)(left + (int)x) * 2, v);
                }
            } else {
                uint8_t *d = GPTR(buf + (uint32_t)((top + y) * pitch + left));
                for (uint32_t x = 0; x < m->w; x++) d[x] = m->remap[src[x]];
            }
        }
    }
    c->eax = 0; RET_STD(7);
}
HOSTFN(H_SMACKW32_ord28) {   /* SmackToBufferRect(smk, flags): next dirty rectangle (the whole frame once) */
    Movie *m = mv_of(A(0));
    if (m && m->rect_pending) {
        m->rect_pending = 0;
        WR32(m->g + 0x380, 0); WR32(m->g + 0x384, 0); WR32(m->g + 0x388, m->w); WR32(m->g + 0x38C, m->h);
        c->eax = 1;
    } else c->eax = 0;
    RET_STD(2);
}
HOSTFN(H_SMACKW32_ord32) {   /* SmackWait: 1 = not yet time for the next frame */
    Movie *m = mv_of(A(0));
    if (plat_skip_pressed()) wnd_set_key(0x1B, 1);   /* skip the movie */
    uint64_t now = plat_ticks_us();
    if (m && now < m->next) { uint64_t d = m->next - now; plat_sleep_ms(d > 4000 ? 4 : 1); c->eax = 1; }
    else c->eax = 0;
    RET_STD(1);
}
HOSTFN(H_SMACKW32_ord38) { c->eax = 1; RET_STD(1); }   /* SmackSoundUseDirectSound */

