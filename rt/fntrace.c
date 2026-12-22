/* PC debug aids hooked into ENTER (rec.h); not built for the 3DS.
 *
 * EVO_TRACEFN="addr,addr,..." (hex): logs the first 20 entries of each function.
 * EVO_SNAP="addr:n" (hex addr, decimal n): at the n-th entry of addr, dumps guest memory and
 *   registers to snap_pre.bin/.txt in the save dir; once that call has returned (the first later
 *   function entry on the same thread with esp above the entry esp) dumps snap_post.*.
 *   tools/difftest.py replays the original x86 from snap_pre in Unicorn and compares.
 */
#ifndef __3DS__
#include "rt.h"
#include <string.h>

volatile int g_fntrace;
static uint32_t ft_addr[32], ft_cnt[32];
static int ft_n;
static uint32_t snap_addr, snap_n, snap_hits, snap_esp, snap_ret;
static CPU *snap_cpu;
static int snap_wait;
/* host import results during the snapshot window (snap_imports.txt): index, eax, edx, esp change.
 * Note: other guest threads keep running while the snapshot's thread is waiting; their effects
 * appear in snap_post too. */
volatile int g_snaprec;
static FILE *snap_rec;
static uint32_t snap_seq;
uint32_t snap_rec_begin(CPU *c) { return c == snap_cpu ? snap_seq++ : 0xFFFFFFFFu; }
void snap_rec_end(CPU *c, uint32_t seq, const char *sym, uint32_t esp_before) {
    if (seq == 0xFFFFFFFFu || !snap_rec) return;
    /* esp_before's slot may be reused by now; the return site is informational only */
    fprintf(snap_rec, "%u %s %u %u %d %u\n", seq, sym, c->eax, c->edx, (int)(c->esp - esp_before), RD32(esp_before));
}

/* EVO_TRACEWIN="from_ms,to_ms[,from2,to2]": log each distinct function first entered in the window(s) */
static uint32_t tw[4]; static int tw_n;
#define TW_N 65536
static uint32_t tw_seen[TW_N];
static void tw_hit(uint32_t a) {
    uint32_t now = plat_ticks_ms(); int in = -1;
    for (int i = 0; i + 1 < tw_n; i += 2) if (now >= tw[i] && now < tw[i + 1]) in = i / 2;
    if (in < 0) return;
    uint32_t key = a ^ ((uint32_t)in << 31), h = (key * 2654435761u) >> 16;
    for (;;) { if (tw_seen[h] == key) return; if (!tw_seen[h]) { tw_seen[h] = key; break; } h = (h + 1) & (TW_N - 1); }
    rt_log("tracewin %d %08X", in, a);
}
static void tw_arg(CPU *c, uint32_t a) {   /* EVO_TRACEARGS: calls whose first arg is in the exe's .rdata */
    uint32_t now = plat_ticks_ms(), a1 = RD32(c->esp + 4);
    for (int i = 0; i + 1 < tw_n; i += 2) if (now >= tw[i] && now < tw[i + 1] && a1 >= 0x4DD000u && a1 < 0x4E8000u) rt_log("twarg %08X a1=%08X ecx=%08X", a, a1, c->ecx);
}
/* EVO_HEAPCHECK=ms: walk the guest heap after host calls (at most every ms); on damage log the
 * last 32 host calls with the game function they were called from, once */
volatile int g_heapchk;
static uint32_t hc_ms, hc_last;
static int hc_done;
static const char *hc_ring[32];
static uint32_t hc_site[32];
static unsigned hc_pos;
void heapchk_after(CPU *c, const char *sym) {
    extern uint32_t heap_check(void);
    hc_ring[hc_pos & 31] = sym; hc_site[hc_pos & 31] = c->cur; hc_pos++;
    if (hc_done) return;
    uint32_t now = plat_ticks_ms();
    if (now - hc_last < hc_ms) return;
    hc_last = now;
    uint32_t bad = heap_check();
    if (!bad) return;
    hc_done = 1;
    rt_log("HEAP DAMAGED at chunk %08X (hdr %08X %08X, next %08X %08X); last host calls:", bad, RD32(bad), RD32(bad + 4), RD32(bad + 8), RD32(bad + 12));
    { extern uint32_t heap_check_prev; extern uint32_t alloc_site_get(uint32_t);
      uint32_t pv = heap_check_prev;
      if (pv) rt_log("  previous chunk %08X size %u %s, allocated from %08X", pv, RD32(pv + 4) & ~7u, (RD32(pv + 4) & 1) ? "in use" : "free", alloc_site_get(pv + 8)); }
    for (unsigned i = 0; i < 32; i++) { unsigned k = (hc_pos + i) & 31; if (hc_ring[k]) rt_log("  %s (in %08X)", hc_ring[k], hc_site[k]); }
    rt_backtrace(c);
}
/* EVO_WATCHMEM=hex: log (once) the first function entered after the dword at that address changes */
static uint32_t wm_addr, wm_val, wm_last_fn; static int wm_on;
static void wm_check(CPU *c, uint32_t a) {
    uint32_t v = RD32(wm_addr);
    if (v != wm_val) {
        rt_log("watchmem: [%08X] %08X -> %08X, changed before entering %08X (previous entry %08X)", wm_addr, wm_val, v, a, wm_last_fn);
        rt_backtrace(c);
        wm_val = v; wm_on = 0;
    }
    wm_last_fn = a;
}
/* EVO_CALLERS="addr,addr": count entries of those functions by return address; logged at exit */
static uint32_t cl_fn[8], cl_ret[8][64], cl_n[8][64]; static int cl_k;
void fntrace_exit(void);
static void cl_dump(void) {
    for (int f = 0; f < cl_k; f++) for (int i = 0; i < 64; i++) if (cl_n[f][i]) rt_log("callers %08X <- %08X: %u", cl_fn[f], cl_ret[f][i], cl_n[f][i]);
}
static void cl_hit(CPU *c, uint32_t a) {
    for (int f = 0; f < cl_k; f++) if (cl_fn[f] == a) {
        uint32_t r = RD32(c->esp);
        for (int i = 0; i < 64; i++) { if (cl_ret[f][i] == r) { cl_n[f][i]++; return; } if (!cl_n[f][i]) { cl_ret[f][i] = r; cl_n[f][i] = 1; return; } }
        return;
    }
}
void fntrace_exit(void) { cl_dump(); }
void fntrace_init(void) {
    { const char *w = getenv("EVO_CALLERS"); while (w && *w && cl_k < 8) { cl_fn[cl_k++] = (uint32_t)strtoul(w, (char **)&w, 16); while (*w == ',') w++; } }
    { const char *w = getenv("EVO_WATCHMEM"); if (w) { wm_addr = (uint32_t)strtoul(w, NULL, 16); wm_val = RD32(wm_addr); wm_on = 1; } }
    { const char *h = getenv("EVO_HEAPCHECK"); if (h) { hc_ms = (uint32_t)atoi(h); g_heapchk = 1; } }
    { const char *w = getenv("EVO_TRACEWIN"); while (w && *w && tw_n < 4) { tw[tw_n++] = (uint32_t)strtoul(w, (char **)&w, 10); while (*w == ',') w++; } }
    const char *sn = getenv("EVO_SNAP");
    if (sn) {
        char *end;
        snap_addr = (uint32_t)strtoul(sn, &end, 16);
        snap_n = *end == ':' ? (uint32_t)atoi(end + 1) : 1;
    }
    const char *e = getenv("EVO_TRACEFN");
    while (e && *e && ft_n < 32) {
        char *end;
        uint32_t a = (uint32_t)strtoul(e, &end, 16);
        if (end == e) break;
        ft_addr[ft_n++] = a;
        e = end;
        while (*e == ',' || *e == ' ') e++;
    }
    g_fntrace = ft_n > 0 || snap_addr != 0 || tw_n >= 2 || wm_on || cl_k;
}

static void snap_dump(CPU *c, const char *tag) {
    char p[600];
    snprintf(p, sizeof p, "%ssnap_%s.bin", plat_save_dir(), tag);
    FILE *f = fopen(p, "wb");
    if (f) { fwrite(GPTR(0), 1, ARENA_SIZE, f); fclose(f); }
    snprintf(p, sizeof p, "%ssnap_%s.txt", plat_save_dir(), tag);
    f = fopen(p, "w");
    if (f) {
        fprintf(f, "eax %u\necx %u\nedx %u\nebx %u\nesp %u\nebp %u\nesi %u\nedi %u\nfs %u\ncur %u\n",
                c->eax, c->ecx, c->edx, c->ebx, c->esp, c->ebp, c->esi, c->edi, c->fs, c->cur);
        fclose(f);
    }
    rt_log("snap %s written (esp %08X)", tag, c->esp);
}

/* entry counts of every function on the snapshot thread during the window (snap_counts.txt) */
#define SC_N 65536
static uint32_t sc_addr[SC_N], sc_cnt[SC_N];
static void sc_add(uint32_t a) {
    uint32_t h = (a * 2654435761u) >> 16;
    for (;;) { if (sc_addr[h] == a) { sc_cnt[h]++; return; } if (!sc_addr[h]) { sc_addr[h] = a; sc_cnt[h] = 1; return; } h = (h + 1) & (SC_N - 1); }
}
static void sc_dump(void) {
    char p[600]; snprintf(p, sizeof p, "%ssnap_counts.txt", plat_save_dir());
    FILE *f = fopen(p, "w"); if (!f) return;
    for (int i = 0; i < SC_N; i++) if (sc_addr[i]) fprintf(f, "%X %u\n", sc_addr[i], sc_cnt[i]);
    fclose(f);
}
void fntrace_hit(CPU *c, uint32_t a) {
    if (wm_on) wm_check(c, a);
    if (cl_k) cl_hit(c, a);
    if (getenv("EVO_TRACENIL")) {   /* calls inside CString::Format #27..#29 */
        static int nf; if (a == 0x601D31) nf++;
        if (nf >= 27 && nf <= 29 && (a == 0x601D31 || a >= 0x600000u)) {
            uint32_t d = c->ecx ? RD32(c->ecx) : 0;
            rt_log("nil#%d %08X ecx=%08X data=%08X refs=%d len=%d alloc=%d a1=%08X ret=%08X", nf, a, c->ecx, d,
                   d > 0x1000 ? (int32_t)RD32(d - 12) : 0, d > 0x1000 ? (int32_t)RD32(d - 8) : 0, d > 0x1000 ? (int32_t)RD32(d - 4) : 0, RD32(c->esp + 4), RD32(c->esp));
        }
    }
    if (tw_n >= 2 && a < 0x4E0000u) tw_hit(a);
    if (tw_n >= 2 && getenv("EVO_TRACEARGS")) tw_arg(c, a);
    /* returned: above the entry esp, or a new call at the entry depth from another site */
    int done = snap_wait && c == snap_cpu && (c->esp > snap_esp || (c->esp == snap_esp && RD32(c->esp) != snap_ret));
    if (snap_wait && c == snap_cpu && !done) sc_add(a);
    if (done) {
        g_snaprec = 0; if (snap_rec) { fclose(snap_rec); snap_rec = NULL; }
        snap_dump(c, "post"); snap_wait = 0; sc_dump();
    }
    if (snap_addr == a && !snap_wait && ++snap_hits == snap_n) {
        snap_cpu = c; snap_esp = c->esp; snap_ret = RD32(c->esp); snap_wait = 1; sc_add(a);
        snap_dump(c, "pre");
        char p[600]; snprintf(p, sizeof p, "%ssnap_imports.txt", plat_save_dir());
        snap_rec = fopen(p, "w"); g_snaprec = 1;
    }
    for (int i = 0; i < ft_n; i++)
        if (ft_addr[i] == a) {
            static int a2set = -1; static uint32_t a2v;
            if (a2set < 0) { const char *e = getenv("EVO_TRACEA2"); a2set = e != NULL; if (e) a2v = (uint32_t)strtoul(e, NULL, 16); }
            ++ft_cnt[i];
            if (a2set) { if (RD32(c->esp + 8) == a2v) rt_log("trace %08X #%u (a2 match) ecx=%08X a1=%08X", a, ft_cnt[i], c->ecx, RD32(c->esp + 4)); return; }
            if (ft_cnt[i] <= 20)
                rt_log("trace %08X #%u ecx=%08X esp=%08X ret=%08X a1=%08X a2=%08X", a, ft_cnt[i], c->ecx, c->esp,
                       RD32(c->esp), RD32(c->esp + 4), RD32(c->esp + 8));
            return;
        }
}
#endif
