/* MSVCRT.DLL host implementation. */
#include "rt.h"
#include <ctype.h>
#include <time.h>
#include <string.h>
#include <stdarg.h>

#define A(n) ARG(n)
static double ARGD(CPU *c, int n) { return RDF64(c->esp + 4 + 4 * n); }
#define S(n) gstr(ARG(n))

/* data imports */
static uint32_t g_adjust_fdiv, g_mbctype, g_pioinfo, g_badioinfo, g_iob, g_errno, g_doserrno;
static uint32_t g_acmdln_var, g_commode, g_fmode, g_argc_var, g_argv_var, g_tm, g_cmdline;
static uint32_t onexit_tab[64]; static int n_onexit;

static void patch_data_import(const char *name, uint32_t addr) {
    for (uint32_t i = 0; i < host_count; i++) {
        if (strcmp(host_table[i].dll, "MSVCRT.DLL") || !host_table[i].name || strcmp(host_table[i].name, name)) continue;
        uint32_t thunk = HOST_BASE + (i << 4);
        for (uint32_t k = 0; k < iat_count; k++) if (iat_table[k].value == thunk) WR32(iat_table[k].iat, addr);
    }
}

#define NFILES 64
typedef struct { FILE *fp; uint32_t gfile; int used; } HFile;
static HFile hfiles[NFILES];          /* stdio FILE* table; index stored in guest FILE +0x10 */
static FILE *fds[NFILES];             /* low-level fd table */

void crt_init(void) {
    g_adjust_fdiv = g_calloc(4);
    g_mbctype = g_calloc(260);       /* all single-byte */
    g_pioinfo = g_calloc(64 * 4);
    g_badioinfo = g_calloc(64);
    g_errno = g_calloc(4); g_doserrno = g_calloc(4);
    g_iob = g_calloc(32 * 20);
    g_commode = g_calloc(4); g_fmode = g_calloc(4);
    g_cmdline = g_strdup("EVOLUTION.EXE");
    g_acmdln_var = g_calloc(4); WR32(g_acmdln_var, g_cmdline);
    g_argc_var = g_calloc(4); WR32(g_argc_var, 1);
    uint32_t argv = g_calloc(8); WR32(argv, g_cmdline);
    g_argv_var = g_calloc(4); WR32(g_argv_var, argv);
    g_tm = g_calloc(64);
    patch_data_import("_adjust_fdiv", g_adjust_fdiv);
    patch_data_import("_mbctype", g_mbctype);
    patch_data_import("__pioinfo", g_pioinfo);
    patch_data_import("__badioinfo", g_badioinfo);
    for (int i = 0; i < 3; i++) { hfiles[i].used = 1; hfiles[i].gfile = g_iob + 32 * i; WR32(g_iob + 32 * i + 16, i); }
    hfiles[0].fp = stdin; hfiles[1].fp = stdout; hfiles[2].fp = stderr;
    fds[0] = stdin; fds[1] = stdout; fds[2] = stderr;
}

/* ---- startup / exit ---- */
HOSTFN(H_MSVCRT___set_app_type) { RET_CDECL(); }
HOSTFN(H_MSVCRT___setusermatherr) { RET_CDECL(); }
HOSTFN(H_MSVCRT__setmbcp) { c->eax = 0; RET_CDECL(); }
HOSTFN(H_MSVCRT___p__acmdln) { c->eax = g_acmdln_var; RET_CDECL(); }
HOSTFN(H_MSVCRT___p__commode) { c->eax = g_commode; RET_CDECL(); }
HOSTFN(H_MSVCRT___p__fmode) { c->eax = g_fmode; RET_CDECL(); }
HOSTFN(H_MSVCRT___p___argc) { c->eax = g_argc_var; RET_CDECL(); }
HOSTFN(H_MSVCRT___p___argv) { c->eax = g_argv_var; RET_CDECL(); }
HOSTFN(H_MSVCRT___p__iob) { c->eax = g_iob; RET_CDECL(); }
HOSTFN(H_MSVCRT__errno) { c->eax = g_errno; RET_CDECL(); }
HOSTFN(H_MSVCRT___doserrno) { c->eax = g_doserrno; RET_CDECL(); }
HOSTFN(H_MSVCRT___getmainargs) {
    WR32(A(0), 1); WR32(A(1), RD32(g_argv_var));
    uint32_t env = g_calloc(8); WR32(A(2), env);
    c->eax = 0; RET_CDECL();
}
HOSTFN(H_MSVCRT__initterm) {
    uint32_t a = A(0), b = A(1);
    for (; a < b; a += 4) { uint32_t f = RD32(a); if (f) guest_call0(f); }
    RET_CDECL();
}
HOSTFN(H_MSVCRT__onexit) { if (n_onexit < 64) onexit_tab[n_onexit++] = A(0); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT___dllonexit) { if (n_onexit < 64) onexit_tab[n_onexit++] = A(0); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT_exit) { rt_log("guest exit() called from %08X", RD32(c->esp)); rt_backtrace(c); rt_exit((int)A(0)); }
HOSTFN(H_MSVCRT__exit) { rt_log("guest _exit() called from %08X", RD32(c->esp)); rt_backtrace(c); rt_exit((int)A(0)); }
HOSTFN(H_MSVCRT_abort) { plat_fatal("guest abort() from %08X", RD32(c->esp)); }
HOSTFN(H_MSVCRT__Qterminate_A_AYAXXZ) { plat_fatal("guest terminate() from %08X", RD32(c->esp)); }
HOSTFN(H_MSVCRT__purecall) { rt_backtrace(c); plat_fatal("pure virtual call from %08X", RD32(c->esp)); }
HOSTFN(H_MSVCRT__XcptFilter) { c->eax = 0; RET_CDECL(); }
HOSTFN(H_MSVCRT__controlfp) { c->eax = 0x9001F; RET_CDECL(); }
HOSTFN(H_MSVCRT__Q_Q1type_info_A_AUAE_AXZ) { RET_CDECL(); }
HOSTFN(H_MSVCRT__Q_query_new_handler_A_AYAP6AHI_AZXZ) { c->eax = 0; RET_CDECL(); }
HOSTFN(H_MSVCRT__Q_query_new_mode_A_AYAHXZ) { c->eax = 0; RET_CDECL(); }

/* MFC's _EH_prolog: builds the C++ EH frame and returns into the caller */
HOSTFN(H_MSVCRT__EH_prolog) {
    uint32_t ret = RD32(c->esp);
    uint32_t s = c->esp + 4;
    WR32(s - 4, c->ebp);
    WR32(s - 8, 0xFFFFFFFFu);
    WR32(s - 12, c->eax);
    WR32(s - 16, RD32(c->fs));
    WR32(c->fs, s - 16);
    c->ebp = s - 4;
    c->esp = s - 16;
    c->eax = ret;
}

/* ---- memory ---- */
HOSTFN(H_MSVCRT_malloc) { c->eax = g_malloc(A(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT__Q_Q2_AYAPAXI_AZ) { c->eax = g_malloc(A(0) ? A(0) : 1); RET_CDECL(); }
HOSTFN(H_MSVCRT_calloc) { c->eax = g_calloc(A(0) * A(1)); RET_CDECL(); }
HOSTFN(H_MSVCRT_realloc) { c->eax = g_realloc(A(0), A(1)); RET_CDECL(); }
HOSTFN(H_MSVCRT_free) { g_free(A(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT__Q_Q3_AYAXPAX_AZ) { g_free(A(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT__msize) { c->eax = g_msize(A(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT__expand) { c->eax = (A(1) <= g_msize(A(0))) ? A(0) : 0; RET_CDECL(); }
HOSTFN(H_MSVCRT_memcpy) { memmove(GPTR(A(0)), GPTR(A(1)), A(2)); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT_memmove) { memmove(GPTR(A(0)), GPTR(A(1)), A(2)); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT_memset) { memset(GPTR(A(0)), (int)A(1), A(2)); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT_memcmp) { c->eax = (uint32_t)memcmp(GPTR(A(0)), GPTR(A(1)), A(2)); RET_CDECL(); }

/* ---- strings ---- */
HOSTFN(H_MSVCRT_strlen) { c->eax = (uint32_t)strlen(S(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT_strcpy) { memmove(GPTR(A(0)), S(1), strlen(S(1)) + 1); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT_strncpy) { strncpy(GPTR(A(0)), S(1), A(2)); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT__strdup) { c->eax = A(0) ? g_strdup(S(0)) : 0; RET_CDECL(); }
HOSTFN(H_MSVCRT__mbscmp) { c->eax = (uint32_t)strcmp(S(0), S(1)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsicmp) { c->eax = (uint32_t)strcasecmp(S(0), S(1)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsnbcmp) { c->eax = (uint32_t)strncmp(S(0), S(1), A(2)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsnbicmp) { c->eax = (uint32_t)strncasecmp(S(0), S(1), A(2)); RET_CDECL(); }
static uint32_t gptr_of(uint32_t base, const char *hp, const char *hbase) { return hp ? base + (uint32_t)(hp - hbase) : 0; }
HOSTFN(H_MSVCRT__mbschr) { c->eax = gptr_of(A(0), strchr(S(0), (int)(A(1) & 0xFF)), S(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsrchr) { c->eax = gptr_of(A(0), strrchr(S(0), (int)(A(1) & 0xFF)), S(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsstr) { c->eax = gptr_of(A(0), strstr(S(0), S(1)), S(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbspbrk) { c->eax = gptr_of(A(0), strpbrk(S(0), S(1)), S(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbscspn) { c->eax = (uint32_t)strcspn(S(0), S(1)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsspn) { c->eax = (uint32_t)strspn(S(0), S(1)); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsinc) { c->eax = A(0) + 1; RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsdec) { c->eax = A(1) > A(0) ? A(1) - 1 : 0; RET_CDECL(); }
HOSTFN(H_MSVCRT__mbclen) { c->eax = 1; RET_CDECL(); }
HOSTFN(H_MSVCRT__ismbcspace) { c->eax = isspace((int)(A(0) & 0xFF)) != 0; RET_CDECL(); }
HOSTFN(H_MSVCRT__ismbcdigit) { c->eax = isdigit((int)(A(0) & 0xFF)) != 0; RET_CDECL(); }
HOSTFN(H_MSVCRT__mbslwr) { for (char *p = GPTR(A(0)); A(0) && *p; p++) *p = (char)tolower((uint8_t)*p); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsupr) { for (char *p = GPTR(A(0)); A(0) && *p; p++) *p = (char)toupper((uint8_t)*p); c->eax = A(0); RET_CDECL(); }
HOSTFN(H_MSVCRT__mbsrev) {
    char *s = GPTR(A(0)); size_t n = strlen(s);
    for (size_t i = 0; i < n / 2; i++) { char t = s[i]; s[i] = s[n - 1 - i]; s[n - 1 - i] = t; }
    c->eax = A(0); RET_CDECL();
}
HOSTFN(H_MSVCRT_wcslen) { uint32_t p = A(0), n = 0; while (RD16(p + 2 * n)) n++; c->eax = n; RET_CDECL(); }
HOSTFN(H_MSVCRT_wcscpy) { uint32_t d = A(0), s = A(1), i = 0; do { WR16(d + 2 * i, RD16(s + 2 * i)); } while (RD16(s + 2 * i++)); c->eax = d; RET_CDECL(); }
HOSTFN(H_MSVCRT_tolower) { c->eax = (uint32_t)tolower((int)A(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT_toupper) { c->eax = (uint32_t)toupper((int)A(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT_isspace) { c->eax = isspace((int)(A(0) & 0xFF)) != 0; RET_CDECL(); }
HOSTFN(H_MSVCRT_isdigit) { c->eax = isdigit((int)(A(0) & 0xFF)) != 0; RET_CDECL(); }
HOSTFN(H_MSVCRT_isxdigit) { c->eax = isxdigit((int)(A(0) & 0xFF)) != 0; RET_CDECL(); }
HOSTFN(H_MSVCRT_atoi) { c->eax = (uint32_t)atoi(S(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT_atol) { c->eax = (uint32_t)atol(S(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT_abs) { c->eax = (uint32_t)abs((int32_t)A(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT_labs) { c->eax = (uint32_t)abs((int32_t)A(0)); RET_CDECL(); }
HOSTFN(H_MSVCRT_strtol) {
    char *e; long v = strtol(S(0), &e, (int)A(2));
    if (v > 2147483647L) v = 2147483647L; if (v < -2147483647L - 1) v = -2147483647L - 1;
    if (A(1)) WR32(A(1), A(0) + (uint32_t)(e - S(0)));
    c->eax = (uint32_t)v; RET_CDECL();
}
HOSTFN(H_MSVCRT_strtoul) {
    char *e; unsigned long long v = strtoull(S(0), &e, (int)A(2));
    if (A(1)) WR32(A(1), A(0) + (uint32_t)(e - S(0)));
    c->eax = (uint32_t)(v > 0xFFFFFFFFull ? 0xFFFFFFFFu : v); RET_CDECL();
}
HOSTFN(H_MSVCRT_strtod) {
    char *e; double v = strtod(S(0), &e);
    if (A(1)) WR32(A(1), A(0) + (uint32_t)(e - S(0)));
    FPUSH(v); RET_CDECL();
}
static void itoa_g(uint32_t dst, unsigned long v, int neg, int radix) {
    char tmp[40]; int i = 0;
    do { int d = (int)(v % radix); tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= radix; } while (v);
    char out[42]; int k = 0;
    if (neg) out[k++] = '-';
    while (i) out[k++] = tmp[--i];
    out[k] = 0;
    memcpy(GPTR(dst), out, k + 1);
}
HOSTFN(H_MSVCRT__itoa) { int32_t v = (int32_t)A(0); int r = (int)A(2); if (r == 10 && v < 0) itoa_g(A(1), (unsigned long)(-(int64_t)v), 1, 10); else itoa_g(A(1), (uint32_t)v, 0, r); c->eax = A(1); RET_CDECL(); }
HOSTFN(H_MSVCRT__ltoa) { int32_t v = (int32_t)A(0); int r = (int)A(2); if (r == 10 && v < 0) itoa_g(A(1), (unsigned long)(-(int64_t)v), 1, 10); else itoa_g(A(1), (uint32_t)v, 0, r); c->eax = A(1); RET_CDECL(); }
HOSTFN(H_MSVCRT__ultoa) { itoa_g(A(1), A(0), 0, (int)A(2)); c->eax = A(1); RET_CDECL(); }

/* ---- printf with guest varargs ---- */
int gfmt(char *out, int max, const char *f, uint32_t ap, int wide_args) {
    int o = 0;
#define PUTC(ch) do { if (o < max - 1) out[o] = (char)(ch); o++; } while (0)
    while (*f) {
        if (*f != '%') { PUTC(*f++); continue; }
        const char *start = f++;
        if (*f == '%') { PUTC('%'); f++; continue; }
        char spec[32]; int sl = 0; spec[sl++] = '%';
        while (*f && strchr("-+ #0", *f)) { if (sl < 20) spec[sl++] = *f; f++; }
        if (*f == '*') { int w = (int32_t)RD32(ap); ap += 4; sl += snprintf(spec + sl, 12, "%d", w); f++; }
        else while (isdigit((uint8_t)*f)) { if (sl < 26) spec[sl++] = *f; f++; }
        if (*f == '.') {
            spec[sl++] = *f++;
            if (*f == '*') { int p = (int32_t)RD32(ap); ap += 4; sl += snprintf(spec + sl, 12, "%d", p); f++; }
            else while (isdigit((uint8_t)*f)) { if (sl < 28) spec[sl++] = *f; f++; }
        }
        int lng = 0, sh = 0, i64 = 0;
        for (;;) {
            if (*f == 'l') { lng = 1; f++; }
            else if (*f == 'h') { sh = 1; f++; }
            else if (*f == 'L') { f++; }
            else if (f[0] == 'I' && f[1] == '6' && f[2] == '4') { i64 = 1; f += 3; }
            else break;
        }
        char conv = *f ? *f++ : 0;
        char buf[512];
        int n = 0;
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c': {
            if (i64) {
                uint64_t v = RD64(ap); ap += 8;
                spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = conv; spec[sl] = 0;
                n = snprintf(buf, sizeof buf, spec, v);
            } else {
                uint32_t v = RD32(ap); ap += 4;
                if (sh) v = (conv == 'd' || conv == 'i') ? (uint32_t)(int32_t)(int16_t)v : (uint16_t)v;
                spec[sl++] = conv; spec[sl] = 0;
                n = snprintf(buf, sizeof buf, spec, v);
            }
            break;
        }
        case 'e': case 'E': case 'f': case 'g': case 'G': {
            double v = RDF64(ap); ap += 8;
            spec[sl++] = conv; spec[sl] = 0;
            n = snprintf(buf, sizeof buf, spec, v);
            break;
        }
        case 'p': { uint32_t v = RD32(ap); ap += 4; n = snprintf(buf, sizeof buf, "%08X", v); break; }
        case 's': case 'S': {
            uint32_t p = RD32(ap); ap += 4;
            int wide = (conv == 'S') ^ (wide_args && !sh) ^ (lng && conv == 's');
            if (lng && conv == 's') wide = 1;
            if (sh) wide = 0;
            char tmp[1024];
            if (!p) strcpy(tmp, "(null)");
            else if (wide) { int k = 0; uint16_t ch; while ((ch = RD16(p + 2 * k)) && k < 1023) { tmp[k] = (char)(ch < 256 ? ch : '?'); k++; } tmp[k] = 0; }
            else { snprintf(tmp, sizeof tmp, "%s", gstr(p)); }
            spec[sl++] = 's'; spec[sl] = 0;
            n = snprintf(buf, sizeof buf, spec, tmp);
            break;
        }
        case 'n': ap += 4; break;
        default:
            for (const char *q = start; q < f; q++) PUTC(*q);
            continue;
        }
        if (n > (int)sizeof buf - 1) n = sizeof buf - 1;
        for (int k = 0; k < n; k++) PUTC(buf[k]);
    }
    if (max > 0) out[o < max ? o : max - 1] = 0;
    return o;
#undef PUTC
}
HOSTFN(H_MSVCRT_sprintf) {
    char buf[4096]; int n = gfmt(buf, sizeof buf, S(1), c->esp + 12, 0);
    gstrcpy(A(0), buf, n + 1); c->eax = (uint32_t)n; RET_CDECL();
}
HOSTFN(H_MSVCRT_vsprintf) {
    char buf[4096]; int n = gfmt(buf, sizeof buf, S(1), A(2), 0);
    gstrcpy(A(0), buf, n + 1); c->eax = (uint32_t)n; RET_CDECL();
}
HOSTFN(H_MSVCRT_swprintf) {
    /* wide format string */
    char fmt[1024]; uint32_t p = A(1); int k = 0; uint16_t ch;
    while ((ch = RD16(p + 2 * k)) && k < 1023) { fmt[k] = (char)ch; k++; } fmt[k] = 0;
    char buf[2048]; int n = gfmt(buf, sizeof buf, fmt, c->esp + 12, 1);
    for (int i = 0; i <= n && i < 2047; i++) WR16(A(0) + 2 * i, (uint8_t)buf[i]);
    c->eax = (uint32_t)n; RET_CDECL();
}

/* ---- math (results in ST0) ---- */
#define MATH1(nm, fn) HOSTFN(H_MSVCRT_##nm) { double v = fn(ARGD(c, 0)); FPUSH(v); RET_CDECL(); }
MATH1(sin, sin) MATH1(cos, cos) MATH1(atan, atan) MATH1(acos, acos) MATH1(asin, asin) MATH1(sqrt, sqrt)
MATH1(floor, floor) MATH1(ceil, ceil) MATH1(fabs, fabs)
HOSTFN(H_MSVCRT_atan2) { double v = atan2(ARGD(c, 0), ARGD(c, 2)); FPUSH(v); RET_CDECL(); }
HOSTFN(H_MSVCRT_fmod) { double v = fmod(ARGD(c, 0), ARGD(c, 2)); FPUSH(v); RET_CDECL(); }
HOSTFN(H_MSVCRT_modf) { double ip; double v = modf(ARGD(c, 0), &ip); WRF64(A(2), ip); FPUSH(v); RET_CDECL(); }
HOSTFN(H_MSVCRT__ftol) {
    double v = ST0; FPOP();
    int64_t r;
    if (!(v > -9223372036854775808.0 && v < 9223372036854775808.0)) r = (int64_t)0x8000000000000000ull;
    else r = (int64_t)v;
    c->eax = (uint32_t)r; c->edx = (uint32_t)((uint64_t)r >> 32);
    RET_CDECL();
}
static __thread uint32_t rand_seed = 1;
HOSTFN(H_MSVCRT_srand) { rand_seed = A(0); if (getenv("EVO_SEED")) rand_seed = (uint32_t)atoi(getenv("EVO_SEED")); RET_CDECL(); }   /* EVO_SEED: repeatable worlds for tests */
HOSTFN(H_MSVCRT_rand) { rand_seed = rand_seed * 214013u + 2531011u; c->eax = (rand_seed >> 16) & 0x7FFF; RET_CDECL(); }

/* qsort with guest comparator */
static uint32_t qs_cmp, qs_w;
static void qs_swap(uint32_t a, uint32_t b, uint32_t w) {
    if (a == b) return;
    uint8_t t[256];
    if (w <= sizeof t) { memcpy(t, GPTR(a), w); memmove(GPTR(a), GPTR(b), w); memcpy(GPTR(b), t, w); return; }
    for (uint32_t i = 0; i < w; i++) { uint8_t x = RD8(a + i); WR8(a + i, RD8(b + i)); WR8(b + i, x); }
}
static int qs_call(uint32_t a, uint32_t b) { return (int32_t)guest_call2(qs_cmp, a, b); }
/* Three-way quicksort: keys equal to the pivot are grouped and never compared again. The old two-way
 * (Lomuto) partition went quadratic on many equal keys: loading Cute30 sorts ~4,600 entries by a
 * one-byte key (0x480380 / comparator 0x480350) = 4 million guest comparator calls. */
static void qs_rec(uint32_t base, uint32_t n) {
    while (n > 1) {
        if (n < 8) {
            for (uint32_t i = 1; i < n; i++)
                for (uint32_t j = i; j > 0 && qs_call(base + (j - 1) * qs_w, base + j * qs_w) > 0; j--)
                    qs_swap(base + (j - 1) * qs_w, base + j * qs_w, qs_w);
            return;
        }
        qs_swap(base, base + (n / 2) * qs_w, qs_w);           /* pivot at index 0 */
        uint32_t lt = 1, i = 1, gt = n;                       /* [1,lt) <, [lt,i) ==, [gt,n) > */
        while (i < gt) {
            int r = qs_call(base + i * qs_w, base);
            if (r < 0) { qs_swap(base + lt * qs_w, base + i * qs_w, qs_w); lt++; i++; }
            else if (r > 0) { gt--; qs_swap(base + i * qs_w, base + gt * qs_w, qs_w); }
            else i++;
        }
        qs_swap(base, base + (lt - 1) * qs_w, qs_w);          /* less: [0,lt-1), equal: [lt-1,gt), greater: [gt,n) */
        uint32_t nl = lt - 1, ng = n - gt;
        if (nl < ng) { qs_rec(base, nl); base += gt * qs_w; n = ng; }
        else { qs_rec(base + gt * qs_w, ng); n = nl; }
    }
}
HOSTFN(H_MSVCRT_qsort) {
    uint32_t oc = qs_cmp, ow = qs_w;
    qs_cmp = A(3); qs_w = A(2);
    qs_rec(A(0), A(1));
    qs_cmp = oc; qs_w = ow;
    RET_CDECL();
}

/* ---- time ---- */
HOSTFN(H_MSVCRT_time) { uint32_t t = (uint32_t)time(NULL); if (A(0)) WR32(A(0), t); c->eax = t; RET_CDECL(); }
static void put_tm(struct tm *t) {
    int v[9] = { t->tm_sec, t->tm_min, t->tm_hour, t->tm_mday, t->tm_mon, t->tm_year, t->tm_wday, t->tm_yday, t->tm_isdst };
    for (int i = 0; i < 9; i++) WR32(g_tm + 4 * i, (uint32_t)v[i]);
}
static void get_tm(uint32_t p, struct tm *t) {
    memset(t, 0, sizeof *t);
    t->tm_sec = (int32_t)RD32(p); t->tm_min = (int32_t)RD32(p + 4); t->tm_hour = (int32_t)RD32(p + 8);
    t->tm_mday = (int32_t)RD32(p + 12); t->tm_mon = (int32_t)RD32(p + 16); t->tm_year = (int32_t)RD32(p + 20);
    t->tm_wday = (int32_t)RD32(p + 24); t->tm_yday = (int32_t)RD32(p + 28); t->tm_isdst = (int32_t)RD32(p + 32);
}
HOSTFN(H_MSVCRT_localtime) { time_t t = (time_t)RD32(A(0)); struct tm *r = localtime(&t); if (r) { put_tm(r); c->eax = g_tm; } else c->eax = 0; RET_CDECL(); }
HOSTFN(H_MSVCRT_gmtime) { time_t t = (time_t)RD32(A(0)); struct tm *r = gmtime(&t); if (r) { put_tm(r); c->eax = g_tm; } else c->eax = 0; RET_CDECL(); }
HOSTFN(H_MSVCRT_mktime) { struct tm t; get_tm(A(0), &t); c->eax = (uint32_t)mktime(&t); RET_CDECL(); }
HOSTFN(H_MSVCRT_strftime) {
    struct tm t; get_tm(A(3), &t);
    char buf[512]; size_t n = strftime(buf, sizeof buf, S(2), &t);
    if (n >= A(1)) n = 0; else gstrcpy(A(0), buf, A(1));
    c->eax = (uint32_t)n; RET_CDECL();
}

/* ---- stdio ---- */
static uint32_t file_new(FILE *fp) {
    for (int i = 3; i < NFILES; i++) if (!hfiles[i].used) {
        uint32_t g = g_calloc(32);
        WR32(g + 16, (uint32_t)i); WR32(g + 12, 0x1);
        hfiles[i].used = 1; hfiles[i].fp = fp; hfiles[i].gfile = g;
        return g;
    }
    return 0;
}
static FILE *file_of(uint32_t g) {
    if (!g) return NULL;
    uint32_t i = RD32(g + 16);
    if (i < NFILES && hfiles[i].used && hfiles[i].gfile == g) return hfiles[i].fp;
    return NULL;
}
/* The game reads FILE._flag (offset 12) itself: the events-file loader (0x4AE713) expects
 * _IOEOF (0x10) after its last fgetc, else it reports an error and Historical Earth never gets
 * its continents. Mirror the host stream's EOF/error state after every stdio call. */
static void file_sync(uint32_t g, FILE *fp) {
    if (!g || !fp) return;
    uint32_t fl = RD32(g + 12) & ~0x30u;
    if (feof(fp)) fl |= 0x10;
    if (ferror(fp)) fl |= 0x20;
    WR32(g + 12, fl);
}
HOSTFN(H_MSVCRT_fopen) {
    FILE *fp = plat_fopen(S(0), S(1));
    /* The movie code checks "<CD>:\Evolution\Movies\intro_30.smk" for a Smacker signature before
     * it sets its frame rate; the installed game has no intro movie. Let the check see a movie. */
    if (!fp && !strchr(S(1), 'w')) {
        char low[300]; int k = 0;
        for (const char *q = S(0); *q && k < 299; q++) low[k++] = (char)((*q >= 'A' && *q <= 'Z') ? *q + 32 : *q);
        low[k] = 0;
        if (strstr(low, "movies\\intro_")) {
            static const char *alt[] = { "C:\\EVOLUTION\\MOVIES\\Basalt_15.smk", "C:\\EVOLUTION\\MOVIES\\Basalt_30.smk" };
            for (int i = 0; i < 2 && !fp; i++) fp = plat_fopen(alt[i], "rb");
        }
    }
    if (rt_verbose) rt_log("fopen(%s, %s) -> %p", S(0), S(1), (void *)fp);
    c->eax = fp ? file_new(fp) : 0;
    if (!fp) WR32(g_errno, 2);
    RET_CDECL();
}
HOSTFN(H_MSVCRT__fdopen) { uint32_t fd = A(0); c->eax = (fd < NFILES && fds[fd]) ? file_new(fds[fd]) : 0; RET_CDECL(); }
HOSTFN(H_MSVCRT_fclose) {
    uint32_t g = A(0); FILE *fp = file_of(g);
    if (fp) { uint32_t i = RD32(g + 16); if (i >= 3) { fclose(fp); for (int k = 0; k < NFILES; k++) if (fds[k] == fp) fds[k] = NULL; hfiles[i].used = 0; g_free(g); } }
    c->eax = 0; RET_CDECL();
}
HOSTFN(H_MSVCRT_fread) { FILE *fp = file_of(A(3)); c->eax = fp ? (uint32_t)fread(GPTR(A(0)), A(1), A(2), fp) : 0; file_sync(A(3), fp); RET_CDECL(); }
HOSTFN(H_MSVCRT_fwrite) { FILE *fp = file_of(A(3)); c->eax = fp ? (uint32_t)fwrite(GPTR(A(0)), A(1), A(2), fp) : 0; file_sync(A(3), fp); RET_CDECL(); }
HOSTFN(H_MSVCRT_fseek) { FILE *fp = file_of(A(0)); c->eax = fp ? (uint32_t)fseek(fp, (int32_t)A(1), (int)A(2)) : (uint32_t)-1; file_sync(A(0), fp); RET_CDECL(); }
HOSTFN(H_MSVCRT_ftell) { FILE *fp = file_of(A(0)); c->eax = fp ? (uint32_t)ftell(fp) : (uint32_t)-1; RET_CDECL(); }
HOSTFN(H_MSVCRT_fgetc) { FILE *fp = file_of(A(0)); c->eax = fp ? (uint32_t)fgetc(fp) : (uint32_t)-1; file_sync(A(0), fp); RET_CDECL(); }
HOSTFN(H_MSVCRT_fputc) { FILE *fp = file_of(A(1)); c->eax = fp ? (uint32_t)fputc((int)A(0), fp) : (uint32_t)-1; file_sync(A(1), fp); RET_CDECL(); }
HOSTFN(H_MSVCRT_fputs) { FILE *fp = file_of(A(1)); c->eax = fp ? (uint32_t)fputs(S(0), fp) : (uint32_t)-1; RET_CDECL(); }
HOSTFN(H_MSVCRT_fgets) {
    FILE *fp = file_of(A(2)); char buf[4096]; int n = (int)A(1); if (n > 4096) n = 4096;
    if (fp && fgets(buf, n, fp)) { gstrcpy(A(0), buf, n); c->eax = A(0); } else c->eax = 0;
    file_sync(A(2), fp);
    RET_CDECL();
}
HOSTFN(H_MSVCRT_fflush) { FILE *fp = file_of(A(0)); if (fp) fflush(fp); c->eax = 0; RET_CDECL(); }
HOSTFN(H_MSVCRT_clearerr) { FILE *fp = file_of(A(0)); if (fp) clearerr(fp); file_sync(A(0), fp); RET_CDECL(); }

/* low-level io (MSVCIRT) */
static int fd_new(FILE *fp) { for (int i = 3; i < NFILES; i++) if (!fds[i]) { fds[i] = fp; return i; } return -1; }
HOSTFN(H_MSVCRT__sopen) {
    int fl = (int)A(1);
    const char *mode;
    int acc = fl & 3;
    if (acc == 0) mode = "rb";
    else if (fl & 0x200) mode = acc == 2 ? "w+b" : "wb";        /* O_TRUNC */
    else if (fl & 0x8) mode = acc == 2 ? "a+b" : "ab";          /* O_APPEND */
    else if (fl & 0x100) mode = acc == 2 ? "a+b" : "ab";        /* O_CREAT */
    else mode = acc == 2 ? "r+b" : "r+b";
    FILE *fp = plat_fopen(S(0), mode);
    if (fp && (fl & 0x100) && !(fl & 0x8) && !(fl & 0x200)) fseek(fp, 0, SEEK_SET);
    c->eax = fp ? (uint32_t)fd_new(fp) : (uint32_t)-1;
    RET_CDECL();
}
HOSTFN(H_MSVCRT__read) { uint32_t fd = A(0); c->eax = (fd < NFILES && fds[fd]) ? (uint32_t)fread(GPTR(A(1)), 1, A(2), fds[fd]) : (uint32_t)-1; RET_CDECL(); }
HOSTFN(H_MSVCRT__write) { uint32_t fd = A(0); c->eax = (fd < NFILES && fds[fd]) ? (uint32_t)fwrite(GPTR(A(1)), 1, A(2), fds[fd]) : (uint32_t)-1; RET_CDECL(); }
HOSTFN(H_MSVCRT__lseek) { uint32_t fd = A(0); if (fd < NFILES && fds[fd] && !fseek(fds[fd], (int32_t)A(1), (int)A(2))) c->eax = (uint32_t)ftell(fds[fd]); else c->eax = (uint32_t)-1; RET_CDECL(); }
HOSTFN(H_MSVCRT__close) { uint32_t fd = A(0); if (fd >= 3 && fd < NFILES && fds[fd]) { fclose(fds[fd]); fds[fd] = NULL; } c->eax = 0; RET_CDECL(); }
HOSTFN(H_MSVCRT__setmode) { c->eax = 0x8000; RET_CDECL(); }
HOSTFN(H_MSVCRT__get_osfhandle) { c->eax = (uint32_t)-1; RET_CDECL(); }
HOSTFN(H_MSVCRT__open_osfhandle) { c->eax = (uint32_t)-1; RET_CDECL(); }

/* ---- paths ---- */
HOSTFN(H_MSVCRT__getdrive) { c->eax = 3; RET_CDECL(); }
HOSTFN(H_MSVCRT__getdcwd) {
    uint32_t buf = A(1); const char *d = "C:\\EVOLUTION";
    if (!buf) buf = g_malloc(A(2) ? A(2) : 260);
    gstrcpy(buf, d, A(2) ? A(2) : 260); c->eax = buf; RET_CDECL();
}
HOSTFN(H_MSVCRT__fullpath) {
    char out[260]; const char *p = S(1);
    if (p[0] && p[1] == ':') snprintf(out, sizeof out, "%s", p);
    else if (p[0] == '\\') snprintf(out, sizeof out, "C:%s", p);
    else snprintf(out, sizeof out, "C:\\EVOLUTION\\%s", p);
    uint32_t buf = A(0) ? A(0) : g_malloc(260);
    gstrcpy(buf, out, A(0) ? A(2) : 260); c->eax = buf; RET_CDECL();
}
HOSTFN(H_MSVCRT__splitpath) {
    const char *p = S(0);
    const char *drv_end = (p[0] && p[1] == ':') ? p + 2 : p;
    const char *slash = NULL; for (const char *q = drv_end; *q; q++) if (*q == '\\' || *q == '/') slash = q;
    const char *fn = slash ? slash + 1 : drv_end;
    const char *dot = strrchr(fn, '.');
    if (!dot) dot = fn + strlen(fn);
    char tmp[260];
    if (A(1)) { int n = (int)(drv_end - p); memcpy(tmp, p, n); tmp[n] = 0; gstrcpy(A(1), tmp, 3); }
    if (A(2)) { int n = (int)(fn - drv_end); if (n > 255) n = 255; memcpy(tmp, drv_end, n); tmp[n] = 0; gstrcpy(A(2), tmp, 256); }
    if (A(3)) { int n = (int)(dot - fn); if (n > 255) n = 255; memcpy(tmp, fn, n); tmp[n] = 0; gstrcpy(A(3), tmp, 256); }
    if (A(4)) { gstrcpy(A(4), dot, 256); }
    RET_CDECL();
}
HOSTFN(H_MSVCRT__spawnlp) { rt_log("_spawnlp(%s) ignored", S(1)); c->eax = (uint32_t)-1; RET_CDECL(); }

/* ---- threads ---- */
HOSTFN(H_MSVCRT__beginthreadex) {
    /* (security, stack, start, arg, flags, &tid) */
    GThread *t = thread_new(A(1) ? A(1) : 0x40000);
    t->start = A(2); t->param = A(3);
    if (A(4) & 4) t->suspended = 1;
    if (A(5)) WR32(A(5), t->tid);
    thread_launch(t);
    rt_log("thread %X started at %08X", t->tid, t->start);
    c->eax = t->handle; RET_CDECL();
}
HOSTFN(H_MSVCRT__endthreadex) {
    GThread *t = cur_thread;
    t->exitcode = A(0); t->exited = 2;
    KObj *k = handle_get_kind(t->handle, HK_THREAD); if (k) k->signaled = 1;
    gil_unlock();
    plat_thread_exit();
}

