#pragma once
#include "rec.h"
typedef void (*RecFn)(CPU *c);
typedef struct { uint32_t addr; RecFn fn; } FuncEnt;
typedef struct { const char *dll; const char *name; uint32_t ord; RecFn fn; } HostEnt;
typedef struct { const char *file; uint32_t base, size, entry; const char *sha1; } ImageDesc;
typedef struct { uint32_t iat, value; } IatFill;
extern const FuncEnt func_table[];
extern const uint32_t func_count;
extern const HostEnt host_table[];
extern const uint32_t host_count;
extern const ImageDesc image_table[];
extern const uint32_t image_count;
extern const IatFill iat_table[];
extern const uint32_t iat_count;
#define HOST_BASE 0xF0000000u
