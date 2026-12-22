/* Runtime core: arena, loader, dispatch, guest heap, threads, callbacks. */
#include "rt.h"
#include <stdarg.h>
#include <string.h>

int rt_verbose = 0;
__thread GThread *cur_thread;
static PMutex gil_m; static PCond gil_cv;
static volatile uint32_t gil_next, gil_serving;
static PMutex sync_m; static PCond sync_cv;
static volatile uint32_t sync_epoch, sync_waiters, sync_pending;

void rt_log(const char *fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    plat_log("%s", buf);
}

/* ------------------------------------------------------------------ dispatch */
#define DCACHE 8192
static struct { uint32_t addr; RecFn fn; } dcache[DCACHE];

static RecFn lookup(uint32_t t) {
    uint32_t lo = 0, hi = func_count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        if (func_table[mid].addr < t) lo = mid + 1; else hi = mid;
    }
    if (lo < func_count && func_table[lo].addr == t) return func_table[lo].fn;
    return NULL;
}

void dispatch(CPU *c, uint32_t t) {
    if (t >= HOST_BASE) {
        uint32_t idx = (t - HOST_BASE) >> 4;
        if (t < 0xF8000000u && idx < host_count) {
            host_table[idx].fn(c); return;
        }
        extern int dyn_dispatch(CPU *c, uint32_t t);
        if (dyn_dispatch(c, t)) return;
    }
    uint32_t h = (t ^ (t >> 13)) & (DCACHE - 1);
    if (dcache[h].addr == t && dcache[h].fn) { dcache[h].fn(c); return; }
    RecFn f = lookup(t);
    if (!f) {
        rt_log("FATAL: indirect transfer to unknown address %08X (in %08X, guest thread %X)", t, c->cur, cur_thread ? cur_thread->tid : 0);
        rt_backtrace(c);
        plat_fatal("unknown code address %08X; add it to tools/extra_entries.txt", t);
    }
    dcache[h].addr = t; dcache[h].fn = f;
    f(c);
}

static int is_code_addr(uint32_t v) { return lookup(v) != NULL || (v >= 0x401000 && v < 0x4DE000) || (v >= 0x601000 && v < 0x698000); }

void rt_backtrace(CPU *c) {
    rt_log("  regs: eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X",
           c->eax, c->ecx, c->edx, c->ebx, c->esp, c->ebp, c->esi, c->edi);
    uint32_t sp = c->esp;
    int n = 0;
    for (uint32_t i = 0; i < 4096 && n < 24; i += 4) {
        uint32_t a = sp + i;
        if (a >= ARENA_SIZE) break;
        uint32_t v = RD32(a);
        if (v >= 0x401000 && v < 0x700000 && is_code_addr(v)) { rt_log("  [esp+%03X] %08X", i, v); n++; }
    }
}

void rt_trap(CPU *c, uint32_t addr, const char *what) {
    rt_log("FATAL: trap at %08X: %s", addr, what);
    rt_backtrace(c);
    plat_fatal("trap at %08X: %s", addr, what);
}

void rt_divzero(CPU *c, uint32_t addr) {
    rt_log("FATAL: divide by zero at %08X", addr);
    rt_backtrace(c);
    plat_fatal("divide by zero at %08X", addr);
}

void rt_cpuid(CPU *c) {
    /* a Pentium without MMX: keeps the game on its plain 8-bit paths */
    if (c->eax == 0) { c->eax = 1; c->ebx = 0x756E6547; c->edx = 0x49656E69; c->ecx = 0x6C65746E; }
    else { c->eax = 0x52C; c->ebx = 0; c->ecx = 0; c->edx = 0x1BF; }
}

static uint8_t unimpl_seen[2048];
extern const char *host_name(uint32_t idx);
void host_unimpl(CPU *c, const char *name) {
    uint32_t h = 0;
    for (const char *p = name; *p; p++) h = h * 31 + (uint8_t)*p;
    h &= 2047;
    if (!unimpl_seen[h]) { unimpl_seen[h] = 1; rt_log("unimplemented: %s (from %08X)", name, RD32(c->esp)); }
}

/* ------------------------------------------------------------------ x87 misc */
double rd_f80(uint32_t ea) {
    uint64_t m = RD64(ea); uint16_t se = RD16(ea + 8);
    int e = se & 0x7FFF; int s = se >> 15;
    if (e == 0 && m == 0) return s ? -0.0 : 0.0;
    double v = ldexp((double)m, e - 16383 - 63);
    return s ? -v : v;
}
void wr_f80(uint32_t ea, double v) {
    uint16_t se = signbit(v) ? 0x8000 : 0; v = fabs(v);
    uint64_t m = 0;
    if (v != 0) { int e; double f = frexp(v, &e); m = (uint64_t)ldexp(f, 64); se |= (uint16_t)(e - 1 + 16383); }
    WR64(ea, m); WR16(ea + 8, se);
}
void fnstenv(CPU *c, uint32_t ea) { WR32(ea, c->fcw); WR32(ea + 4, FSW()); WR32(ea + 8, 0); for (int i = 3; i < 7; i++) WR32(ea + 4 * i, 0); }
void fldenv(CPU *c, uint32_t ea) { c->fcw = RD16(ea); c->fsw = RD16(ea + 4); c->top = (c->fsw >> 11) & 7; }
void fnsave(CPU *c, uint32_t ea) { fnstenv(c, ea); for (int i = 0; i < 8; i++) wr_f80(ea + 28 + 10 * i, ST(i)); fninit(c); }
void frstor(CPU *c, uint32_t ea) { fldenv(c, ea); for (int i = 0; i < 8; i++) ST(i) = rd_f80(ea + 28 + 10 * i); }

/* ------------------------------------------------------------------ strings */
const char *gstr(uint32_t p) {
    if (p < NULL_PAGE_END) return "";
    return (const char *)GPTR(p);
}
int gstr_is_atom(uint32_t p) { return p < 0x10000; }
void gstrcpy(uint32_t dst, const char *src, uint32_t max) {
    if (!max) return;
    uint32_t n = (uint32_t)strlen(src);
    if (n >= max) n = max - 1;
    memcpy(GPTR(dst), src, n); WR8(dst + n, 0);
}

/* ------------------------------------------------------------------ guest heap
 * Boundary-tag allocator with segregated free lists, all inside the arena.
 * chunk: [u32 prev_size][u32 size|flags] payload...   (payload 8-aligned)
 * free chunk payload: [u32 next][u32 prev]
 */
#define H_INUSE 1u
#define H_PREVINUSE 2u
#define NBINS 64
static uint32_t heap_lo, heap_hi, heap_top;   /* top: start of unused wilderness */
static uint32_t bins[NBINS];
static uint32_t heap_used, heap_peak;

#define CSIZE(ch) (RD32((ch) + 4) & ~7u)
#define CFLAGS(ch) (RD32((ch) + 4) & 7u)
#define SETHDR(ch, sz, fl) WR32((ch) + 4, (sz) | (fl))

static int bin_of(uint32_t sz) {
    if (sz < 512) return (int)(sz >> 4);          /* 0..31 exact-ish (16 byte steps) */
    int l = 31 - __builtin_clz(sz);               /* 9.. */
    int b = 32 + (l - 9) * 2 + ((sz >> (l - 1)) & 1);
    return b < NBINS ? b : NBINS - 1;
}
static void bin_insert(uint32_t ch) {
    int b = bin_of(CSIZE(ch));
    uint32_t head = bins[b];
    WR32(ch + 8, head); WR32(ch + 12, 0);
    if (head) WR32(head + 12, ch);
    bins[b] = ch;
}
static void bin_remove(uint32_t ch) {
    uint32_t nx = RD32(ch + 8), pv = RD32(ch + 12);
    if (pv) WR32(pv + 8, nx); else bins[bin_of(CSIZE(ch))] = nx;
    if (nx) WR32(nx + 12, pv);
}

void heap_init(uint32_t lo, uint32_t hi) {
    heap_lo = (lo + 7) & ~7u; heap_hi = hi; heap_top = heap_lo;
    memset(bins, 0, sizeof bins);
    /* sentinel: first chunk's prev is "in use" */
    WR32(heap_top, 0); SETHDR(heap_top, 0, H_PREVINUSE);
}

#ifndef __3DS__
static uint32_t watch_p = 0xFFFFFFFFu;   /* EVO_WATCHFREE=hex payload address: log its malloc/free */
static void watch_log(const char *what, uint32_t p) {
    if (watch_p == 0xFFFFFFFFu) { const char *e = getenv("EVO_WATCHFREE"); watch_p = e ? (uint32_t)strtoul(e, NULL, 16) : 0; }
    if (!watch_p || p != watch_p) return;
    rt_log("watch: %s %08X", what, p);
    if (cur_thread) rt_backtrace(&cur_thread->cpu);
}
/* EVO_HEAPCHECK: remember each allocation's game call site (first exe return address on the stack) */
#define AS_N (1 << 20)
static uint32_t as_key[AS_N], as_site[AS_N];
void alloc_site_set(uint32_t p) {
    extern volatile int g_heapchk;
    if (!g_heapchk || !cur_thread) return;
    uint32_t site = 0, sp = cur_thread->cpu.esp;
    for (int i = 0; i < 96; i++) { uint32_t v = RD32(sp + 4 * i); if (v >= 0x401000u && v < 0x4DB000u) { site = v; break; } }
    uint32_t h = (p >> 3) & (AS_N - 1);
    for (int k = 0; k < 64; k++, h = (h + 1) & (AS_N - 1)) if (!as_key[h] || as_key[h] == p) { as_key[h] = p; as_site[h] = site; return; }
}
uint32_t alloc_site_get(uint32_t p) {
    uint32_t h = (p >> 3) & (AS_N - 1);
    for (int k = 0; k < 64; k++, h = (h + 1) & (AS_N - 1)) if (as_key[h] == p) return as_site[h];
    return 0;
}
#define WATCH(w, p) (watch_log(w, p), (w)[0] == 'm' ? alloc_site_set(p) : (void)0)
#else
#define WATCH(w, p) ((void)0)
#endif
uint32_t g_malloc(uint32_t n) {
    if (n > 0x7FFFFF00u) return 0;
    uint32_t need = (n + 8 + 7) & ~7u;
    if (need < 16) need = 16;
    int b = bin_of(need);
    for (; b < NBINS; b++) {
        uint32_t ch = bins[b];
        uint32_t best = 0;
        int scanned = 0;
        for (; ch && scanned < 64; ch = RD32(ch + 8), scanned++) {
            if (CSIZE(ch) >= need && (!best || CSIZE(ch) < CSIZE(best))) { best = ch; if (CSIZE(ch) == need) break; }
        }
        if (best) {
            bin_remove(best);
            uint32_t sz = CSIZE(best), fl = CFLAGS(best);
            if (sz - need >= 24) {
                uint32_t rest = best + need;
                SETHDR(best, need, fl | H_INUSE);
                SETHDR(rest, sz - need, H_PREVINUSE);
                WR32(rest + sz - need, sz - need);            /* next chunk's prev_size */
                bin_insert(rest);
            } else {
                SETHDR(best, sz, fl | H_INUSE);
                uint32_t nx = best + sz;
                if (nx < heap_top) WR32(nx + 4, RD32(nx + 4) | H_PREVINUSE);
                need = sz;
            }
            heap_used += CSIZE(best);
            if (heap_used > heap_peak) heap_peak = heap_used;
            WATCH("malloc", best + 8);
            return best + 8;
        }
    }
    /* carve from the wilderness */
    if (heap_top + need + 16 > heap_hi) {
        rt_log("guest heap exhausted (request %u, used %u)", n, heap_used);
        return 0;
    }
    uint32_t ch = heap_top;
    uint32_t fl = CFLAGS(ch) & H_PREVINUSE;
    SETHDR(ch, need, fl | H_INUSE);
    heap_top += need;
    SETHDR(heap_top, 0, H_PREVINUSE);
    heap_used += need;
    if (heap_used > heap_peak) heap_peak = heap_used;
    WATCH("malloc", ch + 8);
    return ch + 8;
}

/* Quarantine: a freed block stays reserved and untouched until QUAR_BYTES / QUAR_N later frees
 * have passed. The game writes to objects after freeing them (disaster + extinction, Luma dump 12:
 * heap links overwritten). Its original allocator (SmartHeap) did not reuse a block at once nor
 * put list links into it, so this was harmless on Windows. Flag 4 marks a quarantined chunk; a
 * second free of it is ignored. */
#define H_QUAR 4u
#define QUAR_N 8192
#define QUAR_BYTES (2u << 20)
static uint32_t quar[QUAR_N]; static uint32_t quar_head, quar_count, quar_bytes;
static void g_free_now(uint32_t p);
void g_free(uint32_t p) {
    if (!p) return;
    uint32_t ch = p - 8;
    if (ch < heap_lo || ch >= heap_top || !(CFLAGS(ch) & H_INUSE)) {
        /* rate-limited: a flood of these (thousands per second after loading a big save) stalled the
         * 3DS, where every log line is an SD card write */
        static uint32_t nbad;
        if (++nbad <= 3 || (nbad & 0xFFFF) == 0) { rt_log("g_free: bad pointer %08X (#%u)", p, nbad); if (nbad <= 1 && cur_thread) rt_backtrace(&cur_thread->cpu); }
        return;
    }
    if (CFLAGS(ch) & H_QUAR) { static int n; if (n++ < 5) rt_log("g_free: %08X freed twice (ignored)", p); return; }
    WATCH("free", p);
    /* The main frame keeps its "Updating the World" progress dialog at frame+0xF0 and calls Create
     * on it at the next update. On the 3DS (Azahar: ~250 s in) the object was freed while still
     * referenced -> Create on freed memory -> crash. Clear the stale pointer (a new dialog is made)
     * and log who freed it. */
    { uint32_t fr = RD32(0x501AC4);
      if (fr && fr + 0xF4 < ARENA_SIZE && p == RD32(fr + 0xF0)) {
          static int n; if (n++ < 3) { rt_log("freeing the frame's progress dialog %08X while referenced: pointer cleared", p); if (cur_thread) rt_backtrace(&cur_thread->cpu); }
          WR32(fr + 0xF0, 0);
      } }
    WR32(ch + 4, RD32(ch + 4) | H_QUAR);
    uint32_t sz = CSIZE(ch);
    while (quar_count && (quar_count >= QUAR_N || quar_bytes + sz > QUAR_BYTES)) {
        uint32_t q = quar[(quar_head + QUAR_N - quar_count) % QUAR_N]; quar_count--;
        quar_bytes -= CSIZE(q - 8);
        WR32(q - 8 + 4, RD32(q - 8 + 4) & ~H_QUAR);
        g_free_now(q);
    }
    quar[quar_head] = p; quar_head = (quar_head + 1) % QUAR_N; quar_count++; quar_bytes += sz;
}
static void g_free_now(uint32_t p) {
    if (!p) return;
    uint32_t ch = p - 8;
    if (ch < heap_lo || ch >= heap_top || !(CFLAGS(ch) & H_INUSE)) {
        rt_log("g_free: bad pointer %08X", p);
        return;
    }
    uint32_t sz = CSIZE(ch);
    heap_used -= sz;
    uint32_t fl = CFLAGS(ch) & H_PREVINUSE;
    /* coalesce with previous */
    if (!(fl & H_PREVINUSE)) {
        uint32_t psz = RD32(ch);
        uint32_t prev = ch - psz;
        bin_remove(prev);
        fl = CFLAGS(prev) & H_PREVINUSE;
        ch = prev; sz += psz;
    }
    uint32_t nx = ch + sz;
    if (nx == heap_top) {
        heap_top = ch;
        SETHDR(heap_top, 0, fl);
        return;
    }
    if (!(CFLAGS(nx) & H_INUSE)) {
        bin_remove(nx);
        sz += CSIZE(nx);
        nx = ch + sz;
        if (nx == heap_top) { heap_top = ch; SETHDR(heap_top, 0, fl); return; }
    }
    SETHDR(ch, sz, fl);
    WR32(ch + sz, sz);
    WR32(nx + 4, RD32(nx + 4) & ~H_PREVINUSE);
    bin_insert(ch);
}

/* heap consistency walk (PC debug, EVO_HEAPCHECK): 0 = fine, else the first bad chunk */
uint32_t heap_check_prev;
uint32_t heap_check(void) {
    uint32_t ch = heap_lo; heap_check_prev = 0;
    while (ch < heap_top) {
        uint32_t sz = CSIZE(ch);
        if (sz < 16 || (sz & 7) || ch + sz > heap_top) return ch;
        if (!(CFLAGS(ch) & H_INUSE)) {
            uint32_t nx = RD32(ch + 8), pv = RD32(ch + 12);
            if ((nx && (nx < heap_lo || nx >= heap_top)) || (pv && (pv < heap_lo || pv >= heap_top))) return ch;
            if (RD32(ch + sz) != sz) return ch;   /* next chunk's prev_size */
        }
        heap_check_prev = ch;
        ch += sz;
    }
    return ch == heap_top ? 0 : ch;
}
uint32_t g_msize(uint32_t p) { return p ? CSIZE(p - 8) - 8 : 0; }
uint32_t g_calloc(uint32_t n) { uint32_t p = g_malloc(n); if (p) memset(GPTR(p), 0, n); return p; }
uint32_t g_realloc(uint32_t p, uint32_t n) {
    if (!p) return g_malloc(n);
    if (!n) { g_free(p); return 0; }
    uint32_t old = g_msize(p);
    if (n <= old) return p;
    uint32_t q = g_malloc(n);
    if (!q) return 0;
    memcpy(GPTR(q), GPTR(p), old);
    g_free(p);
    return q;
}
uint32_t g_strdup(const char *s) { uint32_t n = (uint32_t)strlen(s) + 1; uint32_t p = g_malloc(n); if (p) memcpy(GPTR(p), s, n); return p; }
void heap_stats(uint32_t *used, uint32_t *peak) { *used = heap_used; *peak = heap_peak; }

/* ------------------------------------------------------------------ handles */
#define MAXH 1024
static KObj kobjs[MAXH];
uint32_t handle_new(int kind) {
    for (int i = 1; i < MAXH; i++) if (kobjs[i].kind == HK_FREE) {
        memset(&kobjs[i], 0, sizeof kobjs[i]);
        kobjs[i].kind = kind; kobjs[i].refs = 1;
        return 0x1000 + i * 4;
    }
    plat_fatal("out of kernel handles");
    return 0;
}
KObj *handle_get(uint32_t h) {
    if (h < 0x1000 || h >= 0x1000 + MAXH * 4 || (h & 3)) return NULL;
    KObj *k = &kobjs[(h - 0x1000) / 4];
    return k->kind == HK_FREE ? NULL : k;
}
KObj *handle_get_kind(uint32_t h, int kind) { KObj *k = handle_get(h); return k && k->kind == kind ? k : NULL; }
void handle_close(uint32_t h) {
    KObj *k = handle_get(h);
    if (!k) return;
    if (--k->refs > 0) return;
    if (k->fp) fclose(k->fp);
    free(k->name);
    free(k->data);
    k->kind = HK_FREE;
}

/* ------------------------------------------------------------------ threads */
#define MAXT 32
static GThread *threads[MAXT];
static uint32_t next_tid = 0x100;
static uint32_t stack_next = STACK_AREA_LO;

/* Fair (FIFO ticket) global interpreter lock: only one guest thread runs at a time. */
/* Each waiter sleeps on its own semaphore and gil_unlock wakes exactly the next
 * ticket: no broadcast herd, and no lost wake-ups (the 3DS CondVar with timeouts
 * lost some, so waiters slept until the 100 ms fallback). */
static volatile GThread *gil_owner;
static volatile uint32_t gil_since;
volatile int g_preempt;
__thread int host_depth;
#define GQ 64
static PSema *gil_q[GQ];
static __thread PSema *my_sema;
void gil_lock(void) {
    PROF_BEGIN;
    if (!my_sema) { my_sema = malloc(sizeof *my_sema); plat_sema_init(my_sema); }
    plat_mutex_lock(&gil_m);
    uint32_t t = gil_next++;
    if (t != gil_serving) {
        gil_q[t % GQ] = my_sema;
        plat_mutex_unlock(&gil_m);
        plat_sema_wait(my_sema);           /* gil_unlock hands the lock to us */
        plat_mutex_lock(&gil_m);
    }
    gil_owner = cur_thread;
    gil_since = plat_ticks_ms();
    plat_mutex_unlock(&gil_m);
    PROF_END(PZ_GILWAIT);
}
void gil_unlock(void) {
    plat_mutex_lock(&gil_m);
    gil_owner = NULL;
    gil_serving++;
    PSema *next = gil_serving != gil_next ? gil_q[gil_serving % GQ] : NULL;
    if (next) gil_q[gil_serving % GQ] = NULL;
    plat_mutex_unlock(&gil_m);
    if (next) plat_sema_post(next);
}
void gil_yield(void) {
    plat_mutex_lock(&gil_m);
    int others = gil_next != gil_serving + 1;
    plat_mutex_unlock(&gil_m);
    if (!others) return;
    gil_unlock(); gil_lock();
}

/* Time slicing (3DS main loop, once per frame): a guest thread that has held the GIL for SLICE_MS
 * while others queue hands it over at its next function entry (ENTER). On the Old 3DS a long world
 * update kept the UI thread from painting or taking input for seconds (Cute30). */
#define SLICE_MS 20
void gil_check_preempt(void) {
    if (!gil_owner || g_preempt) return;
    if (gil_next == gil_serving + 1) return;               /* nobody waiting */
    if (plat_ticks_ms() - gil_since >= SLICE_MS) g_preempt = 1;
}
void gil_preempt(void) {
    g_preempt = 0;
    if (!cur_thread || gil_owner != cur_thread) return;    /* host-side caller without the lock */
    gil_yield();
}

/* Waits on guest sync objects: block until some object changes (sync_notify) or ms elapse. */
uint32_t sync_epoch_now(void) { return sync_epoch; }
void sync_wait(uint32_t seen, uint32_t ms) {
    gil_unlock();
    plat_mutex_lock(&sync_m);
    if (sync_epoch == seen) {
        sync_waiters++;
        plat_cond_wait(&sync_cv, &sync_m, ms);
        sync_waiters--;
    }
    int handoff = sync_pending > 0;
    plat_mutex_unlock(&sync_m);
    gil_lock();
    if (handoff) { plat_mutex_lock(&sync_m); if (sync_pending) sync_pending--; plat_mutex_unlock(&sync_m); }
}
/* Signal waiters. boost: let the woken threads run before the caller continues
 * (Windows boosts threads released from a wait; the game relies on it). */
void sync_notify(int boost) {
    plat_mutex_lock(&sync_m);
    sync_epoch++;
    uint32_t w = sync_waiters;
    if (boost && w) sync_pending = w;
    plat_cond_broadcast(&sync_cv);
    plat_mutex_unlock(&sync_m);
    if (boost && w) {
        gil_unlock();
        /* wait until every woken waiter has queued for the lock (bounded) */
        uint64_t t0 = plat_ticks_us();
        for (;;) {
            plat_mutex_lock(&sync_m); uint32_t p = sync_pending; plat_mutex_unlock(&sync_m);
            if (!p || plat_ticks_us() - t0 > 3000) break;
            plat_yield();
        }
        plat_mutex_lock(&sync_m); sync_pending = 0; plat_mutex_unlock(&sync_m);
        gil_lock();
    }
}

uint32_t thread_count(void) { return MAXT; }
GThread *thread_at(uint32_t i) { return i < MAXT ? threads[i] : NULL; }

GThread *thread_new(uint32_t stack_size) {
    GThread *t = calloc(1, sizeof *t);
    stack_size = (stack_size + 0xFFFF) & ~0xFFFFu;
    if (stack_size < 0x40000) stack_size = 0x40000;
    /* reuse freed stacks first */
    int slot = -1;
    for (int i = 0; i < MAXT; i++) {
        if (threads[i] && threads[i]->exited == 2 && threads[i]->stack_hi - threads[i]->stack_lo >= stack_size) {   /* was + 0x1000: equal sizes never matched, no stack was ever reused */
            GThread *o = threads[i];
            t->stack_lo = o->stack_lo; t->stack_hi = o->stack_hi; t->teb = o->teb;
            free(o); threads[i] = NULL; slot = i; break;
        }
    }
    if (!t->stack_lo) {
        uint32_t need = stack_size + 0x1000;
        if (stack_next + need > STACK_AREA_HI) {
            int live = 0; for (int i = 0; i < MAXT; i++) if (threads[i]) live++;
            plat_fatal("out of guest stack space (%d threads)", live);
        }
        t->teb = stack_next; t->stack_lo = stack_next + 0x1000; t->stack_hi = stack_next + need;
        stack_next += need;
    }
    if (slot < 0) for (int i = 0; i < MAXT; i++) if (!threads[i]) { slot = i; break; }
    if (slot < 0) plat_fatal("too many threads");
    threads[slot] = t;
    t->tid = next_tid; next_tid += 4;
    memset(GPTR(t->teb), 0, 0x1000);
    WR32(t->teb + 0x00, 0xFFFFFFFFu);
    WR32(t->teb + 0x04, t->stack_hi);
    WR32(t->teb + 0x08, t->stack_lo);
    WR32(t->teb + 0x18, t->teb);
    WR32(t->teb + 0x20, 0x44);
    WR32(t->teb + 0x24, t->tid);
    CPU *c = &t->cpu;
    memset(c, 0, sizeof *c);
    c->fs = t->teb; c->esp = t->stack_hi - 16; c->tid = t->tid; c->thr = t;
    fninit(c);
    t->handle = handle_new(HK_THREAD);
    handle_get(t->handle)->thread = t;
    t->priority = 0;
    return t;
}

GThread *thread_by_tid(uint32_t tid) { for (int i = 0; i < MAXT; i++) if (threads[i] && threads[i]->tid == tid) return threads[i]; return NULL; }
GThread *thread_by_handle(uint32_t h) { KObj *k = handle_get_kind(h, HK_THREAD); return k ? k->thread : NULL; }

static void thread_main(void *arg) {
    GThread *t = arg;
    cur_thread = t;
    gil_lock();
    while (t->suspended) gil_yield();
    uint32_t r = guest_call(t->start, 1, &t->param);
    if (!t->exited) { t->exitcode = r; }
    t->exited = 2;
    KObj *k = handle_get_kind(t->handle, HK_THREAD);
    if (k) k->signaled = 1;
    sync_notify(0);
    gil_unlock();
}

void thread_launch(GThread *t) {
    if (!plat_thread_start(thread_main, t, 0x100000)) plat_fatal("thread start failed");
}

/* ------------------------------------------------------------------ guest calls */
uint32_t guest_call(uint32_t fn, int nargs, const uint32_t *args) {
    CPU *c = &cur_thread->cpu;
    CPU saved = *c;
    uint32_t sp = c->esp;
    sp &= ~3u;
    for (int i = nargs - 1; i >= 0; i--) { sp -= 4; WR32(sp, args[i]); }
    sp -= 4; WR32(sp, 0xFFFF0000u);
    c->esp = sp;
    c->depth++;
    c->host_sym = NULL;          /* guest code runs (profiler) */
    dispatch(c, fn);
    if (c->unwind) return c->eax;    /* an exception is unwinding past this callback */
    uint32_t r = c->eax, r2 = c->edx;
    double st0 = ST(0); uint32_t top = c->top;
    *c = saved;
    c->edx = r2;
    (void)st0; (void)top;
    return r;
}
uint32_t guest_call0(uint32_t fn) { return guest_call(fn, 0, NULL); }
uint32_t guest_call2(uint32_t fn, uint32_t a, uint32_t b) { uint32_t v[2] = {a, b}; return guest_call(fn, 2, v); }
uint32_t guest_call4(uint32_t fn, uint32_t a, uint32_t b, uint32_t c_, uint32_t d) { uint32_t v[4] = {a, b, c_, d}; return guest_call(fn, 4, v); }
uint32_t guest_thiscall(uint32_t fn, uint32_t self, int nargs, const uint32_t *args) {
    CPU *c = &cur_thread->cpu;
    uint32_t old = c->ecx;
    c->ecx = self;
    uint32_t r = guest_call(fn, nargs, args);
    if (!c->unwind) c->ecx = old;
    return r;
}

/* ------------------------------------------------------------------ loader */
typedef struct { uint32_t base, size; char name[64]; char file[64]; } Module;
static Module modules[8];
static int nmodules;

static uint8_t *read_file(const char *name, uint32_t *size) {
    char path[512];
    snprintf(path, sizeof path, "%s%s", plat_game_dir(), name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    fclose(f);
    *size = (uint32_t)n;
    return b;
}

static uint32_t map_pe(const char *file, uint32_t base, int required) {
    uint32_t n;
    uint8_t *b = read_file(file, &n);
    if (!b) { if (required) plat_fatal("missing game file %s", file); return 0; }
    uint32_t pe = *(uint32_t *)(b + 0x3C);
    uint16_t nsec = *(uint16_t *)(b + pe + 6);
    uint16_t optsz = *(uint16_t *)(b + pe + 20);
    uint8_t *opt = b + pe + 24;
    uint32_t pref = *(uint32_t *)(opt + 28);
    uint32_t imgsize = *(uint32_t *)(opt + 56);
    uint32_t hdrsize = *(uint32_t *)(opt + 60);
    if (!base) base = pref;
    if (base + imgsize > ARENA_SIZE) plat_fatal("%s does not fit at %08X", file, base);
    memset(GPTR(base), 0, imgsize);
    memcpy(GPTR(base), b, hdrsize < n ? hdrsize : n);
    uint8_t *sh = opt + optsz;
    for (int i = 0; i < nsec; i++, sh += 40) {
        uint32_t vsz = *(uint32_t *)(sh + 8), va = *(uint32_t *)(sh + 12);
        uint32_t rsz = *(uint32_t *)(sh + 16), rp = *(uint32_t *)(sh + 20);
        uint32_t cnt = rsz; if (vsz && vsz < cnt) cnt = vsz;
        if (rp + cnt > n) cnt = rp < n ? n - rp : 0;
        memcpy(GPTR(base + va), b + rp, cnt);
    }
    int32_t delta = (int32_t)(base - pref);
    uint32_t relrva = *(uint32_t *)(opt + 96 + 5 * 8), relsz = *(uint32_t *)(opt + 96 + 5 * 8 + 4);
    if (delta && relrva) {
        uint32_t p = base + relrva, end = p + relsz;
        while (p < end) {
            uint32_t page = RD32(p), bsz = RD32(p + 4);
            if (!bsz) break;
            for (uint32_t q = p + 8; q < p + bsz; q += 2) {
                uint16_t e = RD16(q);
                if ((e >> 12) == 3) { uint32_t a = base + page + (e & 0xFFF); WR32(a, RD32(a) + delta); }
            }
            p += bsz;
        }
    }
    free(b);
    Module *m = &modules[nmodules++];
    m->base = base; m->size = imgsize;
    snprintf(m->file, sizeof m->file, "%s", file);
    snprintf(m->name, sizeof m->name, "%s", file);
    for (char *q = m->name; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32;
    return base;
}

uint32_t module_by_name(const char *name) {
    if (!name || !*name) return 0x400000;
    const char *s = strrchr(name, '\\'); s = s ? s + 1 : name;
    const char *s2 = strrchr(s, '/'); s = s2 ? s2 + 1 : s;
    char up[64]; int i = 0;
    for (; s[i] && i < 63; i++) up[i] = (s[i] >= 'a' && s[i] <= 'z') ? s[i] - 32 : s[i];
    up[i] = 0;
    for (int k = 0; k < nmodules; k++) {
        if (!strcmp(modules[k].name, up)) return modules[k].base;
        /* match without extension */
        size_t l = strlen(up);
        if (!strchr(up, '.') && !strncmp(modules[k].name, up, l) && modules[k].name[l] == '.') return modules[k].base;
    }
    if (!strcmp(up, "EVOLUTION.EXE")) return 0x400000;
    return 0;
}
const char *module_file(uint32_t base) {
    for (int k = 0; k < nmodules; k++) if (modules[k].base == base) return modules[k].file;
    return "EVOLUTION.EXE";
}

/* Resource-only DLLs (Evolution.dll, *.mrd): only the resource index is kept on the
 * host; each resource is read into the guest heap the first time it is located. */
typedef struct { uint32_t type, name; char tname[24], nname[32]; uint32_t off, size, gaddr; } LazyRes;
typedef struct { uint32_t base; char path[512]; char name[64]; LazyRes *res; int n; FILE *fp; } LazyMod;
static LazyMod lazymods[16];
static uint32_t lazy_loads, lazy_bytes;   /* resources read from the MRD archives (profiler report) */
static int nlazy;
#define LAZY_BASE 0xE0000000u

/* Directory walk reads through a 64 KB window: a seek + tiny fread per entry re-filled the stdio
 * buffer each time, which on the 3DS SD card made indexing the archives take ~11 s at startup. */
static uint8_t lw_buf[65536]; static uint32_t lw_lo, lw_len; static FILE *lw_f;
static int lw_read(FILE *f, uint32_t off, void *dst, uint32_t len) {
    if (len > sizeof lw_buf) return 0;
    if (f != lw_f || off < lw_lo || off + len > lw_lo + lw_len) {
        lw_f = f; lw_lo = off; fseek(f, off, SEEK_SET);
        lw_len = (uint32_t)fread(lw_buf, 1, sizeof lw_buf, f);
        if (off + len > lw_lo + lw_len) return 0;
    }
    memcpy(dst, lw_buf + (off - lw_lo), len);
    return 1;
}
static void lazy_walk(FILE *f, uint32_t rsrc_off, uint32_t rsrc_rva, uint32_t dir, int level, LazyRes *cur, LazyMod *m) {
    uint8_t hd[16];
    if (!lw_read(f, rsrc_off + dir, hd, 16)) return;
    int n = *(uint16_t *)(hd + 12) + *(uint16_t *)(hd + 14);
    uint8_t *ents = malloc(8 * n + 8);
    if (!lw_read(f, rsrc_off + dir + 16, ents, 8 * n)) { free(ents); return; }
    for (int i = 0; i < n; i++) {
        uint32_t nm = *(uint32_t *)(ents + 8 * i), off = *(uint32_t *)(ents + 8 * i + 4);
        LazyRes r = *cur;
        uint32_t id = 0; char sname[32] = "";
        if (nm & 0x80000000u) {
            uint8_t lb[2]; uint32_t so = rsrc_off + (nm & 0x7FFFFFFF);
            if (lw_read(f, so, lb, 2)) {
                int len = lb[0] | lb[1] << 8;
                for (int k = 0; k < len && k < 31; k++) { uint8_t ch[2]; if (!lw_read(f, so + 2 + 2 * k, ch, 2)) break; sname[k] = (char)ch[0]; sname[k + 1] = 0; }
            }
            id = 0xFFFFFFFFu;
        } else id = nm;
        if (level == 0) { r.type = id; snprintf(r.tname, sizeof r.tname, "%s", sname); }
        else if (level == 1) { r.name = id; snprintf(r.nname, sizeof r.nname, "%s", sname); }
        if (off & 0x80000000u) { if (level < 2) lazy_walk(f, rsrc_off, rsrc_rva, off & 0x7FFFFFFF, level + 1, &r, m); }
        else if (level == 2 && i == 0) {
            uint8_t de[16];
            if (lw_read(f, rsrc_off + off, de, 16)) {
                r.off = *(uint32_t *)de - rsrc_rva + rsrc_off; r.size = *(uint32_t *)(de + 4); r.gaddr = 0;
                if ((m->n & 63) == 0) m->res = realloc(m->res, sizeof(LazyRes) * (m->n + 64));
                m->res[m->n++] = r;
            }
        }
    }
    free(ents);
}
static uint32_t lazy_open(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t h[64]; uint32_t pe;
    if (fread(h, 1, 64, f) != 64 || h[0] != 'M' || h[1] != 'Z') { fclose(f); return 0; }
    pe = *(uint32_t *)(h + 0x3C);
    uint8_t ph[24 + 240]; fseek(f, pe, SEEK_SET);
    if (fread(ph, 1, sizeof ph, f) != sizeof ph) { fclose(f); return 0; }
    uint16_t nsec = *(uint16_t *)(ph + 6), optsz = *(uint16_t *)(ph + 20);
    uint32_t rsrc_rva = *(uint32_t *)(ph + 24 + 96 + 16);
    uint32_t rsrc_off = 0;
    fseek(f, pe + 24 + optsz, SEEK_SET);
    for (int i = 0; i < nsec; i++) {
        uint8_t sh[40]; if (fread(sh, 1, 40, f) != 40) break;
        uint32_t va = *(uint32_t *)(sh + 12), vsz = *(uint32_t *)(sh + 8), rp = *(uint32_t *)(sh + 20), rs = *(uint32_t *)(sh + 16);
        if (rsrc_rva >= va && rsrc_rva < va + (vsz > rs ? vsz : rs)) rsrc_off = rp + (rsrc_rva - va);
    }
    if (!rsrc_off || nlazy >= 16) { fclose(f); return 0; }
    LazyMod *m = &lazymods[nlazy];
    memset(m, 0, sizeof *m);
    m->base = LAZY_BASE + (uint32_t)nlazy * 0x00100000u;
    snprintf(m->path, sizeof m->path, "%s", path);
    LazyRes root; memset(&root, 0, sizeof root);
    lazy_walk(f, rsrc_off, rsrc_rva, 0, 0, &root, m);
    lw_f = NULL;
    fclose(f);
    nlazy++;
    rt_log("resource module %s: %d resources", path, m->n);
    return m->base;
}
static LazyMod *lazy_of(uint32_t base) {
    for (int i = 0; i < nlazy; i++) if (lazymods[i].base == base) return &lazymods[i];
    return NULL;
}
static int res_key_match(uint32_t key, uint32_t id, const char *sname) {
    if (key < 0x10000) return id == key;
    const char *want = gstr(key);
    if (want[0] == '#') return id == (uint32_t)atoi(want + 1);
    return id == 0xFFFFFFFFu && !strcasecmp(want, sname);
}
static uint32_t lazy_find(LazyMod *m, uint32_t name, uint32_t type, uint32_t *size) {
    for (int i = 0; i < m->n; i++) {
        LazyRes *r = &m->res[i];
        if (!res_key_match(type, r->type, r->tname) || !res_key_match(name, r->name, r->nname)) continue;
        if (!r->gaddr) {
            /* the archive stays open: an fopen per resource was most of the cost on the 3DS SD card
             * (first sight of each creature/terrain sprite, all through play) */
            if (!m->fp) m->fp = fopen(m->path, "rb");
            FILE *f = m->fp;
            if (!f) return 0;
            uint32_t g = g_malloc(r->size ? r->size : 1);
            if (!g) return 0;
            fseek(f, r->off, SEEK_SET);
            if (fread(GPTR(g), 1, r->size, f) != r->size) rt_log("short read in %s", m->path);
            r->gaddr = g;
            lazy_loads++; lazy_bytes += r->size;
        }
        if (size) *size = r->size;
        return r->gaddr;
    }
    return 0;
}

uint32_t module_load_data(const char *name) {
    uint32_t b = module_by_name(name);
    if (b) return b;
    for (int i = 0; i < nlazy; i++) if (!strcasecmp(lazymods[i].name, name)) return lazymods[i].base;
    char hp[600];
    plat_map_path(name, hp, sizeof hp);
    uint32_t base = lazy_open(hp);
    if (base) snprintf(lazymods[nlazy - 1].name, sizeof lazymods[0].name, "%s", name);
    return base;
}

/* resources */
static uint32_t res_dir_find(uint32_t rsrc, uint32_t dir, uint32_t id) {
    uint16_t nnamed = RD16(dir + 12), nid = RD16(dir + 14);
    uint32_t e = dir + 16;
    for (int i = 0; i < nnamed + nid; i++, e += 8) {
        uint32_t nm = RD32(e), off = RD32(e + 4);
        int match;
        if (id >= 0x10000) {
            if (!(nm & 0x80000000u)) continue;
            uint32_t s = rsrc + (nm & 0x7FFFFFFF);
            uint16_t len = RD16(s);
            const char *want = gstr(id);
            if (want[0] == '#') { match = 0; if ((uint32_t)atoi(want + 1) == 0) continue; }
            match = strlen(want) == len;
            for (int k = 0; match && k < len; k++) {
                int a = RD16(s + 2 + 2 * k), b = (uint8_t)want[k];
                if (a >= 'a' && a <= 'z') a -= 32; if (b >= 'a' && b <= 'z') b -= 32;
                if (a != b) match = 0;
            }
        } else {
            match = !(nm & 0x80000000u) && nm == id;
        }
        if (match) return off;
    }
    return 0xFFFFFFFFu;
}

uint32_t res_find(uint32_t module, uint32_t name, uint32_t type, uint32_t *size) {
    if (!module) module = 0x400000;
    if (module >= LAZY_BASE) { LazyMod *m = lazy_of(module); return m ? lazy_find(m, name, type, size) : 0; }
    if (module < 0x10000 || module >= ARENA_SIZE) return 0;
    if (name >= 0x10000 && RD8(name) == '#') name = (uint32_t)atoi(gstr(name) + 1);
    if (type >= 0x10000 && RD8(type) == '#') type = (uint32_t)atoi(gstr(type) + 1);
    uint32_t pe = module + RD32(module + 0x3C);
    uint32_t rva = RD32(pe + 24 + 96 + 2 * 8);
    if (!rva) return 0;
    uint32_t rsrc = module + rva;
    uint32_t o = res_dir_find(rsrc, rsrc, type);
    if (o == 0xFFFFFFFFu || !(o & 0x80000000u)) return 0;
    uint32_t d2 = rsrc + (o & 0x7FFFFFFF);
    o = res_dir_find(rsrc, d2, name);
    if (o == 0xFFFFFFFFu || !(o & 0x80000000u)) return 0;
    uint32_t d3 = rsrc + (o & 0x7FFFFFFF);
    /* first language */
    if (RD16(d3 + 12) + RD16(d3 + 14) == 0) return 0;
    uint32_t leaf = RD32(d3 + 16 + 4);
    if (leaf & 0x80000000u) return 0;
    uint32_t de = rsrc + leaf;
    if (size) *size = RD32(de + 4);
    return module + RD32(de);    /* data entry rva -> address of data */
}

/* ------------------------------------------------------------------ startup */
void rt_exit(int code) {
    rt_log("guest exit(%d)", code);
    uint32_t used, peak; heap_stats(&used, &peak);
    rt_log("heap: used %u KB, peak %u KB", used / 1024, peak / 1024);
    fflush(stdout);
#ifdef __3DS__
    /* exit() from a guest thread ran libctru's hidExit/gfxExit while the main thread was still
     * in hidScanInput (crash on quit, Luma dump 11): the main loop leaves and exits itself */
    { extern void plat_request_exit(void); plat_request_exit(); }
#endif
    exit(code);
}

extern void win_init(void);
extern void crt_init(void);

static void guest_main(void *arg) {
    (void)arg;
    GThread *t = thread_new(0x100000);
    cur_thread = t;
    gil_lock();
    /* DLL entry points */
    for (uint32_t i = 1; i < image_count; i++) {
        if (!image_table[i].entry) continue;
        uint32_t a[3] = { image_table[i].base, 1, 0 };
        uint32_t r = guest_call(image_table[i].entry, 3, a);
        rt_log("%s DllMain -> %u", image_table[i].file, r);
    }
    rt_log("entering %s", image_table[0].file);
    guest_call(image_table[0].entry, 0, NULL);
    rt_log("guest main returned");
    rt_exit(0);
}

static void sampler(void *arg) {
    uint32_t ms = (uint32_t)(uintptr_t)arg;
    for (;;) {
        plat_sleep_ms(ms);
        for (int i = 0; i < MAXT; i++) {
            GThread *t = threads[i];
            if (!t || t->exited) continue;
            CPU *c = &t->cpu;
            char buf[256]; int o = snprintf(buf, sizeof buf, "sample tid %X cur %08X esp %08X:", t->tid, c->cur, c->esp);
            int n = 0;
            for (uint32_t k = 0; k < 2048 && n < 8; k += 4) {
                uint32_t a = c->esp + k; if (a >= STACK_AREA_HI) break;
                uint32_t v = RD32(a);
                if (v >= 0x401000 && v < 0x6A0000 && is_code_addr(v)) { o += snprintf(buf + o, sizeof buf - o, " %08X", v); n++; }
            }
            rt_log("%s", buf);
        }
    }
}

int rt_main(void) {
    if (!plat_arena_alloc(GBASE, ARENA_SIZE)) plat_fatal("cannot reserve guest memory at %08X", GBASE);
    memset(GPTR(0), 0, NULL_PAGE_END);
    plat_mutex_init(&gil_m); plat_cond_init(&gil_cv);
    plat_mutex_init(&sync_m); plat_cond_init(&sync_cv);
    for (uint32_t i = 0; i < image_count; i++) {
        uint32_t b = map_pe(image_table[i].file, image_table[i].base, 1);
        if (b != image_table[i].base) plat_fatal("%s mapped at %08X", image_table[i].file, b);
    }
    for (uint32_t i = 0; i < iat_count; i++) WR32(iat_table[i].iat, iat_table[i].value);
    heap_init(HEAP_BASE, ARENA_SIZE);
    crt_init();
    win_init();
    rt_log("loaded %u images, %u functions, %u host imports", image_count, func_count, host_count);
#ifndef __3DS__
    { extern void fntrace_init(void); fntrace_init(); }
#endif
    if (!plat_thread_start(guest_main, NULL, 0x800000)) plat_fatal("cannot start guest thread");
    if (getenv("EVO_PROF")) prof_start();
    if (getenv("EVO_SAMPLE")) plat_thread_start(sampler, (void *)(uintptr_t)atoi(getenv("EVO_SAMPLE")), 0x10000);
    return 0;
}

void rt_crash_locate(void *pc) {
    uintptr_t best = 0; const char *kind = "?"; uint32_t which = 0;
    for (uint32_t i = 0; i < func_count; i++) { uintptr_t f = (uintptr_t)func_table[i].fn; if (f <= (uintptr_t)pc && f > best) { best = f; kind = "F_"; which = func_table[i].addr; } }
    for (uint32_t i = 0; i < host_count; i++) { uintptr_t f = (uintptr_t)host_table[i].fn; if (f <= (uintptr_t)pc && f > best) { best = f; kind = host_table[i].name ? host_table[i].name : "host#"; which = host_table[i].ord; } }
    extern void try_run(CPU *, void (*)(CPU *)); extern void dispatch(CPU *, uint32_t);
    struct { void *f; const char *n; } extra[] = { { (void *)try_run, "try_run" }, { (void *)dispatch, "dispatch" }, { (void *)guest_call, "guest_call" } };
    for (int i = 0; i < 3; i++) if ((uintptr_t)extra[i].f <= (uintptr_t)pc && (uintptr_t)extra[i].f > best) { best = (uintptr_t)extra[i].f; kind = extra[i].n; which = 0; }
    rt_log("  host pc is %s%X + 0x%llX", kind, which, (unsigned long long)((uintptr_t)pc - best));
}
/* ------------------------------------------------------------------ profiler */
volatile int prof_on;
static uint64_t prof_zone[PZ_N], prof_t0;
static uint32_t prof_idle, prof_total;
#define PH 8192
static struct { uint32_t addr, n; } prof_h[PH];
static uint32_t prof_tid_n[MAXT];
void prof_add(int zone, uint64_t ticks) { prof_zone[zone] += ticks; }
#define PHS 128
static struct { const char *sym; uint32_t n; } prof_hs[PHS];   /* samples inside host functions, by name */
static uint32_t prof_host;
static void prof_sampler(void *arg) {
    (void)arg;
    uint32_t last_year_ms = 0;
    for (;;) {
        plat_sleep_ms(1);
        GThread *t = (GThread *)gil_owner;
        prof_total++;
        if (!t) prof_idle++;
        else {
            uint32_t a = t->cpu.cur, h = (a * 2654435761u) >> 19;
            for (int k = 0; k < PH; k++, h = (h + 1) & (PH - 1)) {
                if (prof_h[h].addr == a) { prof_h[h].n++; break; }
                if (!prof_h[h].addr) { prof_h[h].addr = a; prof_h[h].n = 1; break; }
            }
            for (int i = 0; i < MAXT; i++) if (threads[i] == t) { prof_tid_n[i]++; break; }
            const char *hs = t->cpu.host_sym;
            if (hs) { int k; for (k = 0; k < PHS && prof_hs[k].sym && prof_hs[k].sym != hs; k++) ; if (k < PHS) { prof_hs[k].sym = hs; prof_hs[k].n++; } prof_host++; }
        }
        uint32_t now = plat_ticks_ms();
        if (now - last_year_ms >= 5000) {
            last_year_ms = now;
            uint32_t w = RD32(0x501AB8);
            if (w) { uint32_t hu, hp; heap_stats(&hu, &hp); rt_log("prof: t=%u ms year %.2f MY, samples %u idle %u, heap %u KB (peak %u, top %u)", now, (double)(int32_t)RD32(w + 0x48) / 1e6, prof_total, prof_idle, hu / 1024, hp / 1024, (heap_top - heap_lo) / 1024); }
        }
    }
}
void prof_start(void) {
    if (prof_on) return;
    memset(prof_zone, 0, sizeof prof_zone); memset(prof_h, 0, sizeof prof_h); memset(prof_tid_n, 0, sizeof prof_tid_n); memset(prof_hs, 0, sizeof prof_hs); prof_host = 0;
    prof_idle = prof_total = 0; prof_t0 = plat_ticks_hr();
    prof_on = 1;
    plat_thread_start(prof_sampler, NULL, 0x4000);
    rt_log("prof: started");
}
/* wait statistics: kind 0 = Sleep, 1 = WaitFor*Object(s), 2 = MsgWait / idle */
#define PW 256
static struct { uint32_t tid, ret, kind, timeout, n; uint64_t us; } prof_w[PW];
static int prof_wn;
void prof_wait(int kind, uint32_t ret, uint32_t timeout, uint64_t us) {
    if (!prof_on) return;
    uint32_t tid = cur_thread ? cur_thread->tid : 0;
    if (cur_thread && !(ret >= 0x401000 && ret < 0x4DE000))   /* attribute to the first caller in the game exe */
        for (uint32_t k = 0; k < 0x200; k += 4) { uint32_t v = RD32(cur_thread->cpu.esp + k); if (v >= 0x401000 && v < 0x4DE000) { ret = v; break; } }
    for (int i = 0; i < prof_wn; i++)
        if (prof_w[i].tid == tid && prof_w[i].ret == ret && prof_w[i].kind == (uint32_t)kind && prof_w[i].timeout == timeout) { prof_w[i].n++; prof_w[i].us += us; return; }
    if (prof_wn < PW) { prof_w[prof_wn].tid = tid; prof_w[prof_wn].ret = ret; prof_w[prof_wn].kind = (uint32_t)kind; prof_w[prof_wn].timeout = timeout; prof_w[prof_wn].n = 1; prof_w[prof_wn].us = us; prof_wn++; }
}
static int prof_cmp(const void *a, const void *b) { uint32_t x = ((const uint32_t *)a)[1], y = ((const uint32_t *)b)[1]; return x < y ? 1 : x > y ? -1 : 0; }
static void prof_report(void) {
    if (!prof_on) return;
    double hz = (double)plat_ticks_hr_hz(), wall = (double)(plat_ticks_hr() - prof_t0) / hz;
    static const char *zn[PZ_N] = { "compose_screen", "plat_present", "draw_screens", "gil wait (all threads)" };
    rt_log("prof: wall %.1f s, %u samples, idle (no guest running) %.1f%%", wall, prof_total, prof_total ? 100.0 * prof_idle / prof_total : 0);
    for (int z = 0; z < PZ_N; z++) rt_log("prof: zone %-24s %8.1f ms (%.1f%% of wall)", zn[z], prof_zone[z] / hz * 1000, 100.0 * prof_zone[z] / hz / wall);
    for (int i = 0; i < MAXT; i++) if (prof_tid_n[i] && threads[i]) rt_log("prof: thread %X start %08X: %u samples", threads[i]->tid, threads[i]->start, prof_tid_n[i]);
    static const char *wk[3] = { "Sleep", "WaitFor", "MsgWait" };
    for (int i = 0; i < prof_wn; i++) if (prof_w[i].n >= 10)
        rt_log("prof: wait tid %X %-7s from %08X timeout %u: %u calls, avg %.2f ms, total %.0f ms", prof_w[i].tid, wk[prof_w[i].kind], prof_w[i].ret, prof_w[i].timeout, prof_w[i].n, prof_w[i].us / 1000.0 / prof_w[i].n, prof_w[i].us / 1000.0);
    static uint32_t top[PH][2]; int n = 0;
    for (int i = 0; i < PH; i++) if (prof_h[i].addr) { top[n][0] = prof_h[i].addr; top[n][1] = prof_h[i].n; n++; }
    qsort(top, (size_t)n, sizeof top[0], prof_cmp);
    for (int i = 0; i < n && i < 60; i++) rt_log("prof: %08X %6u  %.1f%%", top[i][0], top[i][1], 100.0 * top[i][1] / (prof_total ? prof_total : 1));
    /* the same samples by host function (time in the port's own code; the guest address above is then
     * the game function that called it) */
    rt_log("prof: MRD resources read: %u (%u KB) since start", lazy_loads, lazy_bytes / 1024);
    rt_log("prof: in host functions: %u samples (%.1f%%)", prof_host, 100.0 * prof_host / (prof_total ? prof_total : 1));
    for (int r = 0; r < 30; r++) {
        int b = -1;
        for (int k = 0; k < PHS; k++) if (prof_hs[k].sym && prof_hs[k].n && (b < 0 || prof_hs[k].n > prof_hs[b].n)) b = k;
        if (b < 0) break;
        rt_log("prof: host %-40s %6u  %.1f%%", prof_hs[b].sym, prof_hs[b].n, 100.0 * prof_hs[b].n / (prof_total ? prof_total : 1));
        prof_hs[b].n = 0;
    }
}
void rt_stats(void) {
    prof_report();
    uint32_t used, peak; heap_stats(&used, &peak);
    rt_log("guest heap: used %u KB, peak %u KB (arena %u MB, heap starts %08X)", used / 1024, peak / 1024, ARENA_SIZE >> 20, HEAP_BASE);
}
void rt_crash_report(void) {
    GThread *t = cur_thread;
    if (!t) { rt_log("  (not a guest thread)"); return; }
    rt_log("  guest thread %X, last function entered %08X", t->tid, t->cpu.cur);
    rt_backtrace(&t->cpu);
}

