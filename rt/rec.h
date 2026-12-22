/* Runtime interface for recompiled x86 code (Evolution 3DS port). */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

typedef struct CPU {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t fs, df;
    uint32_t top;
    uint16_t fsw, fcw;
    double st[8];
    uint32_t cur;          /* entry of the last recompiled function entered */
    uint32_t tid;          /* guest thread id */
    uint32_t depth;
    void *thr;             /* host thread record */
    struct TryRec *tries;  /* active C++ try frames (innermost first) */
    uint32_t cont;         /* catch continuation address */
    struct TryRec *unwind; /* non-NULL while a caught exception unwinds to this try frame */
    const char *host_sym;  /* 3DS: host function running for this thread (profiler); NULL in guest code */
} CPU;
typedef struct TryRec { struct TryRec *prev; uint32_t entry_esp; } TryRec;

/* Guest memory: guest address a lives at host GBASE + a. */
#ifndef GBASE
# if defined(__3DS__)
#  define GBASE 0x08C00000u   /* right after the 12 MB newlib heap */
# else
#  define GBASE 0x20000000u
# endif
#endif
#define GB ((uint8_t *)(uintptr_t)GBASE)
#define GPTR(a) ((void *)(GB + (uint32_t)(a)))

typedef uint16_t u16u __attribute__((aligned(1), may_alias));
typedef uint32_t u32u __attribute__((aligned(1), may_alias));
typedef uint64_t u64u __attribute__((aligned(1), may_alias));
typedef float f32u __attribute__((aligned(1), may_alias));
typedef double f64u __attribute__((aligned(1), may_alias));

#define RD8(a) (*(uint8_t *)(GB + (uint32_t)(a)))
#define RD16(a) (*(u16u *)(GB + (uint32_t)(a)))
#define RD32(a) (*(u32u *)(GB + (uint32_t)(a)))
#define RD64(a) (*(u64u *)(GB + (uint32_t)(a)))
#define WR8(a, v) (*(uint8_t *)(GB + (uint32_t)(a)) = (uint8_t)(v))
#define WR16(a, v) (*(u16u *)(GB + (uint32_t)(a)) = (uint16_t)(v))
#define WR32(a, v) (*(u32u *)(GB + (uint32_t)(a)) = (uint32_t)(v))
#define WR64(a, v) (*(u64u *)(GB + (uint32_t)(a)) = (uint64_t)(v))
static inline double RDF32(uint32_t a) { float f; memcpy(&f, GB + a, 4); return f; }
static inline double RDF64(uint32_t a) { double d; memcpy(&d, GB + a, 8); return d; }
static inline void WRF32(uint32_t a, double v) { float f = (float)v; memcpy(GB + a, &f, 4); }
static inline void WRF64(uint32_t a, double v) { memcpy(GB + a, &v, 8); }

#define REGDECL uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, \
    ebp = c->ebp, esi = c->esi, edi = c->edi
#define SAVE() (c->eax = eax, c->ecx = ecx, c->edx = edx, c->ebx = ebx, c->esp = esp, c->ebp = ebp, \
    c->esi = esi, c->edi = edi)
#define LOAD() (eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, ebp = c->ebp, \
    esi = c->esi, edi = c->edi)
#define PUSH32(v) do { uint32_t _pv = (v); esp -= 4; WR32(esp, _pv); } while (0)
/* last function entered: one store per call; used by the profiler and crash reports */
#ifdef __3DS__
#define ENTER(a) (c->cur = (a))
#else
/* PC debug aid: EVO_TRACEFN="4AA010,4C3CB0" logs entries of those functions (core.c fntrace_hit) */
extern volatile int g_fntrace;
void fntrace_hit(CPU *c, uint32_t a);
#define ENTER(a) (c->cur = (a), g_fntrace ? fntrace_hit(c, (a)) : (void)0)
#endif

void dispatch(CPU *c, uint32_t target);
void rt_trap(CPU *c, uint32_t addr, const char *what);
void rt_divzero(CPU *c, uint32_t addr);
void rt_cpuid(CPU *c);
#define TRAP(a, s) do { SAVE(); rt_trap(c, (a), (s)); return; } while (0)
#define DIVZERO(a) do { SAVE(); rt_divzero(c, (a)); } while (0)

static inline uint32_t parity8(uint32_t v) { return !__builtin_parity(v & 0xFF); }
static inline uint32_t bsf32(uint32_t v) { return (uint32_t)__builtin_ctz(v); }
static inline uint32_t bsr32(uint32_t v) { return 31u - (uint32_t)__builtin_clz(v); }

#define RC_DEF(bits, T) \
static inline uint32_t rcl##bits(uint32_t a, uint32_t n, uint32_t *cf) { \
    n %= (bits + 1); while (n--) { uint32_t hi = (a >> (bits - 1)) & 1; a = ((a << 1) | *cf) & (T)~0u; *cf = hi; } return a; } \
static inline uint32_t rcr##bits(uint32_t a, uint32_t n, uint32_t *cf) { \
    n %= (bits + 1); while (n--) { uint32_t lo = a & 1; a = (a >> 1) | (*cf << (bits - 1)); *cf = lo; } return a; }
RC_DEF(8, uint8_t)
RC_DEF(16, uint16_t)
RC_DEF(32, uint32_t)

static inline void rep_movsd_fwd(uint32_t *esi, uint32_t *edi, uint32_t n) {
    uint32_t s = *esi, d = *edi;
    if (d >= s + 4 * n || s >= d + 4 * n || d <= s) memmove(GB + d, GB + s, 4 * (size_t)n);
    else { for (uint32_t i = 0; i < n; i++) WR32(d + 4 * i, RD32(s + 4 * i)); }
    *esi = s + 4 * n; *edi = d + 4 * n;
}
static inline void rep_movsb_fwd(uint32_t *esi, uint32_t *edi, uint32_t n) {
    uint32_t s = *esi, d = *edi;
    if (d >= s + n || s >= d + n || d <= s) memmove(GB + d, GB + s, n);
    else { for (uint32_t i = 0; i < n; i++) WR8(d + i, RD8(s + i)); }
    *esi = s + n; *edi = d + n;
}
static inline void rep_stosd_fwd(uint32_t *edi, uint32_t v, uint32_t n) {
    uint32_t d = *edi;
    if (v == 0) memset(GB + d, 0, 4 * (size_t)n);
    else for (uint32_t i = 0; i < n; i++) WR32(d + 4 * i, v);
    *edi = d + 4 * n;
}
static inline void rep_stosb_fwd(uint32_t *edi, uint8_t v, uint32_t n) {
    memset(GB + *edi, v, n); *edi += n;
}

/* ---- x87 ---- */
#define ST(i) (c->st[(c->top + (i)) & 7])
#define ST0 ST(0)
#define FPUSH(v) do { double _fv = (v); c->top = (c->top - 1) & 7; ST0 = _fv; } while (0)
#define FPOP() (c->top = (c->top + 1) & 7)
#define FSW() ((uint16_t)((c->fsw & ~0x3800u) | ((c->top & 7u) << 11)))

static inline void fcom(CPU *c, double a, double b) {
    c->fsw &= ~0x4500u;
    if (a != a || b != b) c->fsw |= 0x4500u;
    else if (a < b) c->fsw |= 0x0100u;
    else if (a == b) c->fsw |= 0x4000u;
}
static inline double fround(CPU *c, double v) {
    switch ((c->fcw >> 10) & 3) {
    case 0: return nearbyint(v);   /* host default: round to nearest even */
    case 1: return floor(v);
    case 2: return ceil(v);
    default: return trunc(v);
    }
}
static inline double frndint(CPU *c, double v) { return fround(c, v); }
static inline int32_t fist32(CPU *c, double v) {
    double r = fround(c, v);
    if (!(r >= -2147483648.0 && r <= 2147483647.0)) return (int32_t)0x80000000u;
    return (int32_t)r;
}
static inline int16_t fist16(CPU *c, double v) {
    double r = fround(c, v);
    if (!(r >= -32768.0 && r <= 32767.0)) return (int16_t)0x8000;
    return (int16_t)r;
}
static inline int64_t fist64(CPU *c, double v) {
    double r = fround(c, v);
    if (!(r >= -9223372036854775808.0 && r < 9223372036854775808.0)) return (int64_t)0x8000000000000000ull;
    return (int64_t)r;
}
static inline void fninit(CPU *c) { c->fcw = 0x37F; c->fsw = 0; c->top = 0; }
static inline void fxam(CPU *c) {
    double v = ST0;
    c->fsw &= ~0x4700u;
    if (signbit(v)) c->fsw |= 0x0200u;
    if (v != v) c->fsw |= 0x0100u;
    else if (isinf(v)) c->fsw |= 0x0500u;
    else if (v == 0) c->fsw |= 0x4000u;
    else c->fsw |= 0x0400u;
}
double rd_f80(uint32_t ea);
void wr_f80(uint32_t ea, double v);
void fldenv(CPU *c, uint32_t ea);
void fnstenv(CPU *c, uint32_t ea);
void fnsave(CPU *c, uint32_t ea);
void frstor(CPU *c, uint32_t ea);

/* host API functions */
#ifdef __3DS__
/* Time slicing: g_preempt is set by the main loop when a guest thread has held the GIL too long while
 * others wait (Windows preempts the game's simulation thread). The thread hands the lock over when it
 * next calls a host function straight from guest code (host_depth 0: no host state in flight). A check
 * in every guest function (ENTER) cost 1.8 MB of code. */
extern volatile int g_preempt;
extern __thread int host_depth;
void gil_preempt(void);
#define HOSTFN(sym) static void sym##__b(CPU *c); void sym(CPU *c) { if (g_preempt && !host_depth) gil_preempt(); const char *hs_ = c->host_sym; c->host_sym = #sym; host_depth++; sym##__b(c); host_depth--; c->host_sym = hs_; } static void sym##__b(CPU *c)
#else
/* PC: every host function records its result while a snapshot window is open (rt/fntrace.c) */
extern volatile int g_snaprec;
uint32_t snap_rec_begin(CPU *c);
void snap_rec_end(CPU *c, uint32_t seq, const char *sym, uint32_t esp_before);
extern volatile int g_heapchk;   /* EVO_HEAPCHECK (rt/fntrace.c) */
void heapchk_after(CPU *c, const char *sym);
#define HOSTFN(sym) static void sym##__b(CPU *c);     void sym(CPU *c) { if (!g_snaprec) { sym##__b(c); if (g_heapchk) heapchk_after(c, #sym); return; }         uint32_t e0_ = c->esp, q_ = snap_rec_begin(c); sym##__b(c); snap_rec_end(c, q_, #sym, e0_); }     static void sym##__b(CPU *c)
#endif
#define ARG(n) RD32(c->esp + 4 + 4 * (n))
#define RET_STD(nargs) (c->esp += 4 + 4 * (nargs))
#define RET_CDECL() (c->esp += 4)

/* functions containing C++ try blocks resume here after a catch */
void try_run(CPU *c, void (*body)(CPU *));
#define TRY_WRAPPER(body) try_run(c, body)
