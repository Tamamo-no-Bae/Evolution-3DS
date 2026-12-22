/* Shared runtime API between rt modules. */
#pragma once
#include "rec.h"
#include "tables.h"
#include "plat.h"
#include <stdio.h>
#include <stdlib.h>

/* guest address-space layout */
#define NULL_PAGE_END   0x00010000u
#define STACK_AREA_LO   0x00010000u
#define STACK_AREA_HI   0x00400000u
#define EVODLL_BASE     0x00720000u
#ifdef __3DS__
# define HEAP_BASE      0x00720000u   /* resource DLLs are not mapped (lazy), heap follows the images */
#else
# define HEAP_BASE      0x00C00000u
#endif
#ifndef ARENA_SIZE
# ifdef __3DS__
#  define ARENA_SIZE    0x02000000u   /* 32 MB at GBASE 0x08C00000. Old 3DS has ~37 MB free here; 24 MB ran out
                                         * on the big Cute30 save (hardware 2026-12-09: CreateSurface failed at 16 MB heap) */
# else
#  define ARENA_SIZE    0x04000000u   /* 64 MB */
# endif
#endif

/* guest heap */
uint32_t g_malloc(uint32_t n);
uint32_t g_calloc(uint32_t n);
void g_free(uint32_t p);
uint32_t g_realloc(uint32_t p, uint32_t n);
uint32_t g_msize(uint32_t p);
uint32_t g_strdup(const char *s);
void heap_init(uint32_t lo, uint32_t hi);
void heap_stats(uint32_t *used, uint32_t *peak);

/* threads */
typedef struct GThread {
    CPU cpu;
    uint32_t tid, handle, teb;
    uint32_t stack_lo, stack_hi;
    uint32_t start, param;
    volatile int exited, suspended;
    uint32_t exitcode;
    uint32_t last_error;
    uint32_t tls[64];
    int priority;
    struct MsgQueue *mq;
} GThread;
extern __thread GThread *cur_thread;
void gil_lock(void);
void gil_unlock(void);
void gil_yield(void);           /* let other guest threads run */
uint32_t sync_epoch_now(void);
void sync_wait(uint32_t seen, uint32_t ms);   /* GIL held; released while blocked */
void sync_notify(int boost);
GThread *thread_new(uint32_t stack_size);
GThread *thread_by_tid(uint32_t tid);
GThread *thread_by_handle(uint32_t h);
void thread_launch(GThread *t);
uint32_t thread_count(void);
GThread *thread_at(uint32_t i);

/* callbacks into guest code: args[0] is pushed last (first C argument) */
uint32_t guest_call(uint32_t fn, int nargs, const uint32_t *args);
uint32_t guest_call0(uint32_t fn);
uint32_t guest_call2(uint32_t fn, uint32_t a, uint32_t b);
uint32_t guest_call4(uint32_t fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
uint32_t guest_thiscall(uint32_t fn, uint32_t self, int nargs, const uint32_t *args);

/* handles for kernel objects */
enum { HK_FREE, HK_FILE, HK_EVENT, HK_MUTEX, HK_SEM, HK_THREAD, HK_FIND, HK_MAPPING, HK_PROCESS };
typedef struct KObj {
    int kind;
    int refs;
    FILE *fp;
    int manual, signaled;
    uint32_t count, max;    /* semaphore / mutex recursion */
    uint32_t owner;         /* mutex owner tid */
    GThread *thread;
    void *data;
    char *name;
} KObj;
uint32_t handle_new(int kind);
KObj *handle_get(uint32_t h);
KObj *handle_get_kind(uint32_t h, int kind);
void handle_close(uint32_t h);

/* modules */
uint32_t module_by_name(const char *name);      /* image base or 0 */
uint32_t module_load_data(const char *name);    /* maps a resource-only DLL */
const char *module_file(uint32_t base);
uint32_t res_find(uint32_t module, uint32_t name, uint32_t type, uint32_t *size);

/* misc */
const char *gstr(uint32_t p);                    /* guest string -> host pointer ("" for NULL) */
int gstr_is_atom(uint32_t p);                   /* MAKEINTRESOURCE */
void gstrcpy(uint32_t dst, const char *src, uint32_t max);
void host_unimpl(CPU *c, const char *name);
void rt_log(const char *fmt, ...);
extern int rt_verbose;
void rt_exit(int code);
void rt_backtrace(CPU *c);
uint32_t rt_time_ms(void);
uint32_t rt_win_init(void);
void rt_wait_poll(void);        /* used inside blocking waits: pump platform events */

