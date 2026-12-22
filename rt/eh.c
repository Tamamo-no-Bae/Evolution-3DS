/* MSVC C++ exception handling for recompiled code.
 *
 * _CxxThrowException walks the guest SEH chain at fs:[0]. Frames whose handler
 * is a "mov eax, FuncInfo ; jmp __CxxFrameHandler" stub are C++ frames: their
 * try-block maps are searched for a matching catch. Inner frames are unwound
 * (destructor funclets), the catch object is built, the catch funclet runs with
 * ebp = frame ebp, and execution resumes at the continuation it returns:
 * a flag (c->unwind) that makes every call site return up to the try_run of the frame owner,
 * which then dispatches to the continuation address.
 */
#include "rt.h"
#include <string.h>

#define FI_MAGIC 0x19930520u

static uint32_t stub_funcinfo(uint32_t h) {
    if (h < 0x401000 || h >= ARENA_SIZE) return 0;
    if (RD8(h) != 0xB8) return 0;
    uint32_t fi = RD32(h + 1);
    if (fi < 0x401000 || fi >= ARENA_SIZE || RD32(fi) != FI_MAGIC) return 0;
    return fi;
}

/* call a funclet with the frame's ebp; returns eax */
static uint32_t call_funclet(uint32_t fn, uint32_t frame_ebp) {
    CPU *c = &cur_thread->cpu;
    uint32_t old_ebp = c->ebp;
    c->ebp = frame_ebp;
    uint32_t r = guest_call(fn, 0, NULL);
    if (!c->unwind) c->ebp = old_ebp;
    return r;
}

/* run unwind actions of a frame from its current state down to `to` */
static void frame_unwind(uint32_t reg, uint32_t fi, int to) {
    uint32_t ebp = reg + 0xC;
    int state = (int32_t)RD32(reg + 8);
    uint32_t map = RD32(fi + 8);
    int maxs = (int32_t)RD32(fi + 4);
    int guard = 0;
    while (state != to && state >= 0 && state < maxs && guard++ < 10000) {
        int next = (int32_t)RD32(map + 8 * state);
        uint32_t action = RD32(map + 8 * state + 4);
        WR32(reg + 8, (uint32_t)next);
        if (action) call_funclet(action, ebp);
        state = next;
    }
    WR32(reg + 8, (uint32_t)to);
}

static const char *type_name(uint32_t td) { return td ? gstr(td + 8) : "..."; }

static int type_match(uint32_t ht, uint32_t ct) {
    uint32_t hty = RD32(ht + 4), cty = RD32(ct + 4);
    if (!hty) return 1;                                   /* catch (...) */
    if (hty == cty) return 1;
    return !strcmp(type_name(hty), type_name(cty));
}

/* current exception per thread (for rethrow) */
static __thread uint32_t cur_obj, cur_ti;

static void destroy_obj(uint32_t obj, uint32_t ti) {
    uint32_t dtor = ti ? RD32(ti + 4) : 0;
    if (dtor && obj) guest_thiscall(dtor, obj, 0, NULL);
}

int eh_trace = 1;
HOSTFN(H_MSVCRT__CxxThrowException) {
    uint32_t obj = ARG(0), ti = ARG(1);
    uint32_t from = RD32(c->esp);
    if (!obj && !ti) { obj = cur_obj; ti = cur_ti; }      /* throw; */
    uint32_t cta = ti ? RD32(ti + 12) : 0;
    int nct = cta ? (int32_t)RD32(cta) : 0;
    if (eh_trace) rt_log("throw %s from %08X", nct ? type_name(RD32(RD32(cta + 4) + 4)) : "?", from);
    if (eh_trace && nct && strstr(type_name(RD32(RD32(cta + 4) + 4)), "Memory")) rt_backtrace(c);
    /* the throw's own stack frame: esp after the call returns */
    c->esp += 4;   /* drop return address (the stdcall args stay; the stack is discarded anyway) */
    for (uint32_t reg = RD32(c->fs); reg != 0xFFFFFFFFu && reg; reg = RD32(reg)) {
        uint32_t handler = RD32(reg + 4);
        uint32_t fi = stub_funcinfo(handler);
        if (!fi) { if (eh_trace) rt_log("  skipping non-C++ frame %08X (handler %08X)", reg, handler); continue; }
        int state = (int32_t)RD32(reg + 8);
        uint32_t ntry = RD32(fi + 12), tmap = RD32(fi + 16);
        for (uint32_t t = 0; t < ntry; t++) {
            uint32_t te = tmap + 20 * t;
            int lo = (int32_t)RD32(te), hi = (int32_t)RD32(te + 4);
            if (state < lo || state > hi) continue;
            uint32_t nc = RD32(te + 12), harr = RD32(te + 16);
            for (uint32_t h = 0; h < nc; h++) {
                uint32_t ht = harr + 16 * h;
                uint32_t ct = 0;
                int ok = 0;
                if (!RD32(ht + 4)) ok = 1;
                for (int k = 0; k < nct && !ok; k++) { ct = RD32(cta + 4 + 4 * k); if (type_match(ht, ct)) ok = 1; }
                if (!ok) continue;
                uint32_t ebp = reg + 0xC;
                if (eh_trace) rt_log("  caught by frame %08X (ebp %08X) as %s", reg, ebp, type_name(RD32(ht + 4)));
                /* global unwind of inner frames */
                for (uint32_t r2 = RD32(c->fs); r2 != reg && r2 != 0xFFFFFFFFu && r2; r2 = RD32(r2)) {
                    uint32_t fi2 = stub_funcinfo(RD32(r2 + 4));
                    if (fi2) frame_unwind(r2, fi2, -1);
                    WR32(c->fs, RD32(r2));
                }
                WR32(c->fs, reg);
                /* local unwind to the try block's low state */
                frame_unwind(reg, fi, lo);
                /* catch object */
                int32_t disp = (int32_t)RD32(ht + 8);
                if (disp && RD32(ht + 4) && obj) {
                    uint32_t dst = ebp + (uint32_t)disp;
                    uint32_t adj = obj + (ct ? RD32(ct + 8) : 0);
                    if (RD32(ht) & 8) WR32(dst, adj);                       /* by reference */
                    else if (!ct || (RD32(ct) & 1)) memcpy(GPTR(dst), GPTR(adj), ct ? RD32(ct + 20) : 4);   /* simple type */
                    else if (RD32(ct + 24)) guest_thiscall(RD32(ct + 24), dst, 1, &adj);  /* copy ctor */
                    else memcpy(GPTR(dst), GPTR(adj), RD32(ct + 20));
                }
                WR32(reg + 8, (uint32_t)(hi + 1));
                uint32_t po = cur_obj, pt = cur_ti;
                cur_obj = obj; cur_ti = ti;
                uint32_t cont = call_funclet(RD32(ht + 12), ebp);
                cur_obj = po; cur_ti = pt;
                if (c->unwind) return;     /* the catch block threw again; that throw is already unwinding */
                destroy_obj(obj, ti);
                /* resume: owner C activation of this frame */
                TryRec *tr = c->tries;
                while (tr && tr->entry_esp <= reg) tr = tr->prev;
                if (!tr) plat_fatal("C++ catch at %08X has no resumable frame (cont %08X)", reg, cont);
                c->ebp = ebp;
                c->esp = RD32(ebp - 0x10);
                WR32(c->fs, reg);
                c->cont = cont;
                c->tries = tr;
                if (eh_trace) rt_log("  resume at %08X (esp %08X)", cont, c->esp);
                c->unwind = tr;
                return;
            }
        }
    }
    rt_backtrace(c);
    plat_fatal("unhandled C++ exception %s from %08X", nct ? type_name(RD32(RD32(cta + 4) + 4)) : "?", from);
}
HOSTFN(H_MSVCRT___CxxFrameHandler) { plat_fatal("__CxxFrameHandler called directly"); }
HOSTFN(H_MSVCRT__except_handler3) { plat_fatal("_except_handler3 called directly"); }

void try_run(CPU *c, void (*body)(CPU *)) {
    TryRec tr;
    tr.prev = c->tries; tr.entry_esp = c->esp;
    c->tries = &tr;
    body(c);
    while (c->unwind == &tr) {
        c->unwind = NULL;
        c->tries = &tr;
        dispatch(c, c->cont);
    }
    c->tries = tr.prev;
}
