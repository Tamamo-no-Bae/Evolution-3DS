/* KERNEL32.DLL + ADVAPI32.DLL host implementation. */
#include "rt.h"
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>

#define A(n) ARG(n)
#define S(n) gstr(ARG(n))
#define INVALID 0xFFFFFFFFu
static int trace_h(uint32_t h) { return rt_verbose && h >= 0x1040 && h <= 0x1060; }
static void set_err(uint32_t e) { if (cur_thread) cur_thread->last_error = e; }

/* ---------------------------------------------------------------- paths */
static char cwd_guest[260] = "C:\\EVOLUTION";

/* guest path -> path relative to the game root ("" if outside); returns 1 if inside */
static int guest_rel(const char *g, char *rel, int relsz) {
    char full[600];
    if (g[0] && g[1] == ':') snprintf(full, sizeof full, "%s", g);
    else if (g[0] == '\\' || g[0] == '/') snprintf(full, sizeof full, "C:%s", g);
    else snprintf(full, sizeof full, "%s\\%s", cwd_guest, g);
    /* normalise separators, collapse . and .. */
    char parts[64][128]; int np = 0;
    const char *p = full + 2;
    while (*p) {
        while (*p == '\\' || *p == '/') p++;
        if (!*p) break;
        char seg[128]; int k = 0;
        while (*p && *p != '\\' && *p != '/') { if (k < 127) seg[k++] = *p; p++; }
        seg[k] = 0;
        if (!strcmp(seg, ".")) continue;
        if (!strcmp(seg, "..")) { if (np) np--; continue; }
        if (np < 64) strcpy(parts[np++], seg);
    }
    if (np == 0 || strcasecmp(parts[0], "EVOLUTION")) return 0;
    rel[0] = 0;
    for (int i = 1; i < np; i++) {
        if (i > 1) strncat(rel, "/", relsz - strlen(rel) - 1);
        strncat(rel, parts[i], relsz - strlen(rel) - 1);
    }
    return 1;
}

/* Directory listing cache. The game probes ~870 loose override files that don't
 * exist (it falls back to its MRD archives); on the 3DS SD card every failed
 * stat/fopen costs tens of ms, about 24 s of world generation. Listings of the
 * read-only game dir are kept; save-dir listings are dropped on every write. */
#define NDC 48
typedef struct { char dir[600]; char **names; int n, valid; } DirCache;
static DirCache dircache[NDC];
static int dc_rr;
static int under(const char *p, const char *root) { size_t n = strlen(root); return strncmp(p, root, n) == 0; }
void dircache_invalidate(void) {
    const char *sd = plat_save_dir(), *gd = plat_game_dir();
    for (int i = 0; i < NDC; i++) if (dircache[i].valid && under(dircache[i].dir, sd) && !under(dircache[i].dir, gd)) dircache[i].valid = 0;
}
static DirCache *dircache_get(const char *dir) {
    for (int i = 0; i < NDC; i++) if (dircache[i].valid && !strcmp(dircache[i].dir, dir)) return &dircache[i];
    DirCache *d = &dircache[dc_rr++ % NDC];
    for (int i = 0; i < d->n; i++) free(d->names[i]);
    free(d->names); d->names = NULL; d->n = 0;
    snprintf(d->dir, sizeof d->dir, "%s", dir);
    DIR *h = opendir(dir[0] ? dir : ".");
    int cap = 0;
    if (h) {
        struct dirent *e;
        while ((e = readdir(h))) {
            if (d->n == cap) { cap = cap ? cap * 2 : 64; d->names = realloc(d->names, sizeof(char *) * (size_t)cap); }
            d->names[d->n++] = strdup(e->d_name);
        }
        closedir(h);
    }
    d->valid = 1;
    return d;
}
static int host_exists(const char *p) {
    const char *sd = plat_save_dir(), *gd = plat_game_dir();
    if (!under(p, sd) && !under(p, gd)) { struct stat st; return stat(p, &st) == 0; }
    const char *slash = NULL;
    for (const char *q = p; *q; q++) if (*q == '/' || *q == '\\') slash = q;
    char dir[600];
    size_t dl = slash ? (size_t)(slash - p) : 0;
    if (dl >= sizeof dir) dl = sizeof dir - 1;
    memcpy(dir, p, dl); dir[dl] = 0;
    const char *base = slash ? slash + 1 : p;
    if (!*base) { struct stat st; return stat(p, &st) == 0; }
    DirCache *d = dircache_get(dir);
    for (int i = 0; i < d->n; i++) if (!strcasecmp(d->names[i], base)) return 1;
    return 0;
}

/* resolve a path; writing selects the save dir */
int plat_map_path(const char *g, char *out, int outsz) {
    char rel[512];
    if (!guest_rel(g, rel, sizeof rel)) {
        /* outside the game tree: keep only the file name, in the save dir */
        const char *b = g; for (const char *q = g; *q; q++) if (*q == '\\' || *q == '/') b = q + 1;
        snprintf(out, outsz, "%s%s", plat_save_dir(), b);
        return 0;
    }
    snprintf(out, outsz, "%s%s", plat_save_dir(), rel);
    if (host_exists(out)) return 1;
    snprintf(out, outsz, "%s%s", plat_game_dir(), rel);
    return 1;
}

static void map_for_write(const char *g, char *out, int outsz) {
    char rel[512];
    if (!guest_rel(g, rel, sizeof rel)) {
        const char *b = g; for (const char *q = g; *q; q++) if (*q == '\\' || *q == '/') b = q + 1;
        snprintf(out, outsz, "%s%s", plat_save_dir(), b);
        return;
    }
    snprintf(out, outsz, "%s%s", plat_save_dir(), rel);
}

FILE *plat_fopen(const char *g, const char *mode) {
    char hp[600];
    int wr = strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+');
    if (wr) {
        map_for_write(g, hp, sizeof hp);
        if (strchr(mode, '+') && !strchr(mode, 'w') && !host_exists(hp)) {
            /* r+ / a+ on a game file: copy it to the save dir first */
            char src[600]; plat_map_path(g, src, sizeof src);
            FILE *s = fopen(src, "rb");
            if (s) { FILE *d = fopen(hp, "wb"); char b[8192]; size_t n; while (d && (n = fread(b, 1, sizeof b, s)) > 0) fwrite(b, 1, n, d); if (d) fclose(d); fclose(s); }
        }
    } else {
        plat_map_path(g, hp, sizeof hp);
        if (!host_exists(hp)) { if (rt_verbose) rt_log("open %s [%s] -> %s FAIL (cached)", g, mode, hp); return NULL; }
    }
    if (wr) dircache_invalidate();
    FILE *f = fopen(hp, mode);
    if (rt_verbose) rt_log("open %s [%s] -> %s %s", g, mode, hp, f ? "ok" : "FAIL");
    return f;
}

/* ---------------------------------------------------------------- files */
HOSTFN(H_KERNEL32_CreateFileA) {
    const char *g = S(0); uint32_t acc = A(1), disp = A(4);
    int wr = (acc & 0x40000000u) != 0;
    char hp[600];
    FILE *fp = NULL;
    if (!wr) {
        plat_map_path(g, hp, sizeof hp);
        if (disp == 1 || disp == 2) fp = NULL;
        else fp = host_exists(hp) ? fopen(hp, "rb") : NULL;
    } else {
        map_for_write(g, hp, sizeof hp);
        dircache_invalidate();
        int ex = host_exists(hp);
        char src[600]; int gex = (plat_map_path(g, src, sizeof src), host_exists(src));
        switch (disp) {
        case 1: if (!ex && !gex) fp = fopen(hp, "w+b"); break;
        case 2: fp = fopen(hp, "w+b"); break;
        case 3: if (!ex && gex) { FILE *t = plat_fopen(g, "r+b"); if (t) fclose(t); } fp = fopen(hp, "r+b"); break;
        case 4: fp = fopen(hp, "r+b"); if (!fp) { if (gex) { FILE *t = plat_fopen(g, "r+b"); if (t) fclose(t); fp = fopen(hp, "r+b"); } else fp = fopen(hp, "w+b"); } break;
        case 5: fp = (ex || gex) ? fopen(hp, "w+b") : NULL; break;
        }
    }
    if (rt_verbose) rt_log("CreateFileA(%s, %08X, %u) -> %s", g, acc, disp, fp ? "ok" : "FAIL");
    if (!fp) { set_err(2); c->eax = INVALID; RET_STD(7); return; }
    uint32_t h = handle_new(HK_FILE);
    handle_get(h)->fp = fp;
    c->eax = h; RET_STD(7);
}
HOSTFN(H_KERNEL32_ReadFile) {
    KObj *k = handle_get_kind(A(0), HK_FILE);
    uint32_t n = 0;
    if (k) n = (uint32_t)fread(GPTR(A(1)), 1, A(2), k->fp);
    if (A(3)) WR32(A(3), n);
    c->eax = k != NULL; RET_STD(5);
}
HOSTFN(H_KERNEL32_WriteFile) {
    KObj *k = handle_get_kind(A(0), HK_FILE);
    uint32_t n = 0;
    if (k) n = (uint32_t)fwrite(GPTR(A(1)), 1, A(2), k->fp);
    if (A(3)) WR32(A(3), n);
    c->eax = k != NULL; RET_STD(5);
}
HOSTFN(H_KERNEL32_SetFilePointer) {
    KObj *k = handle_get_kind(A(0), HK_FILE);
    if (!k) { c->eax = INVALID; RET_STD(4); return; }
    int64_t d = (int32_t)A(1);
    if (A(2)) d = (int64_t)(((uint64_t)RD32(A(2)) << 32) | A(1));
    fseek(k->fp, (long)d, (int)A(3));
    long p = ftell(k->fp);
    if (A(2)) WR32(A(2), 0);
    c->eax = (uint32_t)p; RET_STD(4);
}
HOSTFN(H_KERNEL32_GetFileSize) {
    KObj *k = handle_get_kind(A(0), HK_FILE);
    if (!k) { c->eax = INVALID; RET_STD(2); return; }
    long cur = ftell(k->fp); fseek(k->fp, 0, SEEK_END); long n = ftell(k->fp); fseek(k->fp, cur, SEEK_SET);
    if (A(1)) WR32(A(1), 0);
    c->eax = (uint32_t)n; RET_STD(2);
}
HOSTFN(H_KERNEL32_FlushFileBuffers) { KObj *k = handle_get_kind(A(0), HK_FILE); if (k) fflush(k->fp); c->eax = 1; RET_STD(1); }
HOSTFN(H_KERNEL32_SetEndOfFile) { c->eax = 1; RET_STD(1); }
HOSTFN(H_KERNEL32_LockFile) { c->eax = 1; RET_STD(5); }
HOSTFN(H_KERNEL32_UnlockFile) { c->eax = 1; RET_STD(5); }
HOSTFN(H_KERNEL32_GetFileTime) { for (int i = 1; i < 4; i++) if (A(i)) { WR32(A(i), 0xD53E8000u); WR32(A(i) + 4, 0x01A8E79Fu); } c->eax = 1; RET_STD(4); }
HOSTFN(H_KERNEL32_SetFileTime) { c->eax = 1; RET_STD(4); }
HOSTFN(H_KERNEL32_CloseHandle) { if (trace_h(A(0))) rt_log("TRACE CloseHandle(%X)", A(0)); handle_close(A(0)); c->eax = 1; RET_STD(1); }
HOSTFN(H_KERNEL32__lopen) {
    FILE *fp = plat_fopen(S(0), (A(1) & 3) ? "r+b" : "rb");
    if (!fp) { c->eax = INVALID; RET_STD(2); return; }
    uint32_t h = handle_new(HK_FILE); handle_get(h)->fp = fp; c->eax = h; RET_STD(2);
}
HOSTFN(H_KERNEL32__lread) { KObj *k = handle_get_kind(A(0), HK_FILE); c->eax = k ? (uint32_t)fread(GPTR(A(1)), 1, A(2), k->fp) : INVALID; RET_STD(3); }
HOSTFN(H_KERNEL32__lclose) { handle_close(A(0)); c->eax = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_GetFileAttributesA) {
    char hp[600]; plat_map_path(S(0), hp, sizeof hp);
    struct stat st;
    if (stat(hp, &st)) { c->eax = INVALID; set_err(2); }
    else c->eax = S_ISDIR(st.st_mode) ? 0x10 : 0x80;
    RET_STD(1);
}
HOSTFN(H_KERNEL32_SetFileAttributesA) { c->eax = 1; RET_STD(2); }
HOSTFN(H_KERNEL32_DeleteFileA) { char hp[600]; map_for_write(S(0), hp, sizeof hp); c->eax = remove(hp) == 0; dircache_invalidate(); RET_STD(1); }
HOSTFN(H_KERNEL32_MoveFileA) {
    char a[600], b[600]; map_for_write(S(0), a, sizeof a); map_for_write(S(1), b, sizeof b);
    c->eax = rename(a, b) == 0; dircache_invalidate(); RET_STD(2);
}
HOSTFN(H_KERNEL32_CopyFileA) {
    char a[600], b[600]; plat_map_path(S(0), a, sizeof a); map_for_write(S(1), b, sizeof b);
    dircache_invalidate();
    FILE *s = fopen(a, "rb"), *d = s ? fopen(b, "wb") : NULL; char buf[8192]; size_t n;
    if (s && d) while ((n = fread(buf, 1, sizeof buf, s)) > 0) fwrite(buf, 1, n, d);
    if (s) fclose(s); if (d) fclose(d);
    c->eax = s && d; RET_STD(3);
}

/* FindFirstFile over the save dir + game dir */
typedef struct { char names[512][64]; uint32_t sizes[512]; uint8_t dirs[512]; int n, pos; } FindState;
static int wild_match(const char *p, const char *s) {
    if (!*p) return !*s;
    if (*p == '*') { for (;; s++) { if (wild_match(p + 1, s)) return 1; if (!*s) return 0; } }
    if (!*s) return 0;
    if (*p != '?' && tolower((uint8_t)*p) != tolower((uint8_t)*s)) return 0;
    return wild_match(p + 1, s + 1);
}
static void find_scan(FindState *fs, const char *dir, const char *pat) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && fs->n < 512) {
        if (!wild_match(pat, e->d_name)) continue;
        int dup = 0;
        for (int i = 0; i < fs->n; i++) if (!strcasecmp(fs->names[i], e->d_name)) dup = 1;
        if (dup) continue;
        char p[700]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st; if (stat(p, &st)) continue;
        snprintf(fs->names[fs->n], 64, "%s", e->d_name);
        fs->sizes[fs->n] = (uint32_t)st.st_size; fs->dirs[fs->n] = S_ISDIR(st.st_mode);
        fs->n++;
    }
    closedir(d);
}
static void find_fill(FindState *fs, uint32_t wfd) {
    memset(GPTR(wfd), 0, 320);
    int i = fs->pos;
    WR32(wfd, fs->dirs[i] ? 0x10 : 0x80);
    WR32(wfd + 32, fs->sizes[i]);
    gstrcpy(wfd + 44, fs->names[i], 260);
}
HOSTFN(H_KERNEL32_FindFirstFileA) {
    const char *g = S(0);
    char rel[512];
    const char *slash = NULL; for (const char *q = g; *q; q++) if (*q == '\\' || *q == '/') slash = q;
    char gdir[512], pat[128];
    if (slash) { int n = (int)(slash - g); memcpy(gdir, g, n); gdir[n] = 0; snprintf(pat, sizeof pat, "%s", slash + 1); }
    else { strcpy(gdir, "."); snprintf(pat, sizeof pat, "%s", g); }
    FindState *fs = calloc(1, sizeof *fs);
    if (guest_rel(gdir, rel, sizeof rel)) {
        char hd[700];
        snprintf(hd, sizeof hd, "%s%s", plat_save_dir(), rel); find_scan(fs, hd, pat);
        snprintf(hd, sizeof hd, "%s%s", plat_game_dir(), rel); find_scan(fs, hd, pat);
    }
    if (!fs->n) { free(fs); set_err(2); c->eax = INVALID; RET_STD(2); return; }
    uint32_t h = handle_new(HK_FIND); handle_get(h)->data = fs;
    find_fill(fs, A(1));
    c->eax = h; RET_STD(2);
}
HOSTFN(H_KERNEL32_FindNextFileA) {
    KObj *k = handle_get_kind(A(0), HK_FIND);
    if (!k) { c->eax = 0; RET_STD(2); return; }
    FindState *fs = k->data;
    if (++fs->pos >= fs->n) { set_err(18); c->eax = 0; RET_STD(2); return; }
    find_fill(fs, A(1)); c->eax = 1; RET_STD(2);
}
HOSTFN(H_KERNEL32_FindClose) { handle_close(A(0)); c->eax = 1; RET_STD(1); }

/* ---------------------------------------------------------------- dirs, system */
HOSTFN(H_KERNEL32_GetCurrentDirectoryA) { gstrcpy(A(1), cwd_guest, A(0)); c->eax = (uint32_t)strlen(cwd_guest); RET_STD(2); }
HOSTFN(H_KERNEL32_SetCurrentDirectoryA) {
    const char *g = S(0);
    if (g[0] && g[1] == ':') snprintf(cwd_guest, sizeof cwd_guest, "%s", g);
    else { char t[260]; snprintf(t, sizeof t, "%s\\%s", cwd_guest, g); snprintf(cwd_guest, sizeof cwd_guest, "%s", t); }
    size_t n = strlen(cwd_guest); if (n > 3 && (cwd_guest[n - 1] == '\\' || cwd_guest[n - 1] == '/')) cwd_guest[n - 1] = 0;
    c->eax = 1; RET_STD(1);
}
HOSTFN(H_KERNEL32_GetFullPathNameA) {
    const char *p = S(0); char out[600];
    if (p[0] && p[1] == ':') snprintf(out, sizeof out, "%s", p);
    else if (p[0] == '\\') snprintf(out, sizeof out, "C:%s", p);
    else snprintf(out, sizeof out, "%s\\%s", cwd_guest, p);
    gstrcpy(A(2), out, A(1));
    if (A(3)) { const char *b = strrchr(out, '\\'); WR32(A(3), A(2) + (uint32_t)((b ? b + 1 : out) - out)); }
    c->eax = (uint32_t)strlen(out); RET_STD(4);
}
HOSTFN(H_KERNEL32_GetShortPathNameA) { gstrcpy(A(1), S(0), A(2)); c->eax = (uint32_t)strlen(S(0)); RET_STD(3); }
HOSTFN(H_KERNEL32_SearchPathA) { c->eax = 0; RET_STD(6); }
HOSTFN(H_KERNEL32_GetTempPathA) { gstrcpy(A(1), "C:\\EVOLUTION\\", A(0)); c->eax = 13; RET_STD(2); }
HOSTFN(H_KERNEL32_GetTempFileNameA) { char b[300]; snprintf(b, sizeof b, "%s\\%.3s%04X.TMP", S(0), S(1), (A(2) ? A(2) : (plat_ticks_ms() & 0xFFFF))); gstrcpy(A(3), b, 260); c->eax = A(2) ? A(2) : 1; RET_STD(4); }
HOSTFN(H_KERNEL32_GetWindowsDirectoryA) { gstrcpy(A(0), "C:\\WINDOWS", A(1)); c->eax = 10; RET_STD(2); }
HOSTFN(H_KERNEL32_GetSystemDirectoryA) { gstrcpy(A(0), "C:\\WINDOWS\\SYSTEM", A(1)); c->eax = 17; RET_STD(2); }
HOSTFN(H_KERNEL32_GetDriveTypeA) { const char *p = S(0); c->eax = (p[0] == 'D' || p[0] == 'd') ? 5 : 3; RET_STD(1); }
HOSTFN(H_KERNEL32_GetLogicalDrives) { c->eax = 0xC; RET_STD(0); }
HOSTFN(H_KERNEL32_GetVolumeInformationA) {
    if (A(1)) gstrcpy(A(1), "EVOLUTION", A(2));
    if (A(3)) WR32(A(3), 0x1997);
    if (A(4)) WR32(A(4), 255);
    if (A(5)) WR32(A(5), 0);
    if (A(6)) gstrcpy(A(6), "FAT", A(7));
    c->eax = 1; RET_STD(8);
}
HOSTFN(H_KERNEL32_GetDiskFreeSpaceA) { if (A(1)) WR32(A(1), 8); if (A(2)) WR32(A(2), 512); if (A(3)) WR32(A(3), 100000); if (A(4)) WR32(A(4), 200000); c->eax = 1; RET_STD(5); }
HOSTFN(H_KERNEL32_GetVersion) { c->eax = 0xC0000004u; RET_STD(0); }
HOSTFN(H_KERNEL32_GetVersionExA) {
    uint32_t p = A(0);
    WR32(p + 4, 4); WR32(p + 8, 0); WR32(p + 12, 950); WR32(p + 16, 1); WR8(p + 20, 0);
    c->eax = 1; RET_STD(1);
}
HOSTFN(H_KERNEL32_GetProcessVersion) { c->eax = 0x00040000; RET_STD(1); }
HOSTFN(H_KERNEL32_GetStartupInfoA) { memset(GPTR(A(0)), 0, 68); WR32(A(0), 68); RET_STD(1); }
HOSTFN(H_KERNEL32_GetModuleFileNameA) {
    uint32_t m = A(0); char b[300];
    snprintf(b, sizeof b, "C:\\EVOLUTION\\%s", (m == 0 || m == 0x400000) ? "EVOLUTION.EXE" : module_file(m));
    gstrcpy(A(1), b, A(2)); c->eax = (uint32_t)strlen(b); RET_STD(3);
}
HOSTFN(H_KERNEL32_GetModuleHandleA) { c->eax = A(0) ? module_by_name(S(0)) : 0x400000; RET_STD(1); }
extern uint32_t vdll_load(const char *name);
extern uint32_t vdll_proc(uint32_t mod, const char *name);
HOSTFN(H_KERNEL32_LoadLibraryA) {
    const char *nm = S(0);
    uint32_t b = vdll_load(nm);
    if (!b) {
        size_t l = strlen(nm);
        const char *base = nm; for (const char *q = nm; *q; q++) if (*q == '\\' || *q == '/') base = q + 1;
        if ((l > 4 && !strcasecmp(nm + l - 4, ".mrd")) || !strcasecmp(base, "Evolution.dll")) b = module_load_data(nm);
    }
    rt_log("LoadLibraryA(%s) -> %08X", S(0), b);
    c->eax = b; RET_STD(1);
}
HOSTFN(H_KERNEL32_FreeLibrary) { c->eax = 1; RET_STD(1); }
HOSTFN(H_KERNEL32_GetProcAddress) {
    uint32_t r = A(1) >= 0x10000 ? vdll_proc(A(0), S(1)) : 0;
    if (!r && A(1) >= 0x10000) rt_log("GetProcAddress(%08X, %s) -> 0", A(0), S(1));
    c->eax = r; RET_STD(2);
}
HOSTFN(H_KERNEL32_SetErrorMode) { c->eax = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_GetLastError) { c->eax = cur_thread->last_error; RET_STD(0); }
HOSTFN(H_KERNEL32_SetLastError) { cur_thread->last_error = A(0); RET_STD(1); }
HOSTFN(H_KERNEL32_OutputDebugStringA) { if (rt_verbose) rt_log("ODS: %s", S(0)); RET_STD(1); }
HOSTFN(H_KERNEL32_Beep) { c->eax = 1; RET_STD(2); }
HOSTFN(H_KERNEL32_GetTickCount) { c->eax = plat_ticks_ms(); RET_STD(0); }
/* FormatMessageA: FROM_STRING inserts (%1, %1!d!, %%, %n), ALLOCATE_BUFFER, va_list or ARGUMENT_ARRAY */
HOSTFN(H_KERNEL32_FormatMessageA) {
    uint32_t fl = A(0), src = A(1), out = A(4), size = A(5), args = A(6);
    if (!(fl & 0x400) || !src) { c->eax = 0; set_err(317); RET_STD(7); return; }
    extern int gfmt(char *out, int max, const char *f, uint32_t ap, int wide);
    const char *f = gstr(src);
    char buf[4096]; int o = 0;
    uint32_t argbase = (fl & 0x2000) ? args : (args ? RD32(args) : 0);
    for (const char *p = f; *p && o < (int)sizeof buf - 1; p++) {
        if (*p != '%') { buf[o++] = *p; continue; }
        p++;
        if (!*p) break;
        if (*p >= '1' && *p <= '9') {
            int n = *p - '0';
            if (p[1] >= '0' && p[1] <= '9') { n = n * 10 + (p[1] - '0'); p++; }
            char spec[32] = "%s";
            if (p[1] == '!') {
                const char *e = strchr(p + 2, '!');
                if (e && e - (p + 2) < 28) { spec[0] = '%'; memcpy(spec + 1, p + 2, e - (p + 2)); spec[1 + (e - (p + 2))] = 0; p = e; }
            }
            if (fl & 0x200) { o += snprintf(buf + o, sizeof buf - o, "%%%d", n); continue; }   /* IGNORE_INSERTS */
            uint32_t ap = g_calloc(8);
            WR32(ap, RD32(argbase + 4 * (uint32_t)(n - 1)));
            char piece[1024];
            gfmt(piece, sizeof piece, spec, ap, 0);
            g_free(ap);
            o += snprintf(buf + o, sizeof buf - o, "%s", piece);
            continue;
        }
        if (*p == 'n') { buf[o++] = '\r'; if (o < (int)sizeof buf - 1) buf[o++] = '\n'; continue; }
        if (*p == '0') break;
        buf[o++] = *p;   /* %% %. %! %space */
    }
    buf[o] = 0;
    if (fl & 0x100) {
        uint32_t m = g_malloc((uint32_t)o + 1 > size ? (uint32_t)o + 1 : size);
        memcpy(GPTR(m), buf, o + 1);
        WR32(out, m);
    } else {
        if ((uint32_t)o + 1 > size) { c->eax = 0; set_err(122); RET_STD(7); return; }
        memcpy(GPTR(out), buf, o + 1);
    }
    c->eax = (uint32_t)o; RET_STD(7);
}
HOSTFN(H_KERNEL32_GetOEMCP) { c->eax = 437; RET_STD(0); }
HOSTFN(H_KERNEL32_GetThreadLocale) { c->eax = 0x409; RET_STD(0); }
HOSTFN(H_KERNEL32_GetUserDefaultLCID) { c->eax = 0x409; RET_STD(0); }
HOSTFN(H_KERNEL32_GetCPInfo) { uint32_t p = A(1); memset(GPTR(p), 0, 20); WR32(p, 1); WR8(p + 4, '?'); c->eax = 1; RET_STD(2); }
HOSTFN(H_KERNEL32_IsDBCSLeadByte) { c->eax = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_GetStringTypeExA) {
    uint32_t s = A(2), n = A(3), out = A(4);
    if ((int32_t)n < 0) n = (uint32_t)strlen(gstr(s));
    for (uint32_t i = 0; i < n; i++) {
        int ch = RD8(s + i); uint16_t t = 0;
        if (isupper(ch)) t |= 1; if (islower(ch)) t |= 2; if (isdigit(ch)) t |= 4; if (isspace(ch)) t |= 8;
        if (ispunct(ch)) t |= 0x10; if (iscntrl(ch)) t |= 0x20; if (ch == ' ') t |= 0x40; if (isxdigit(ch)) t |= 0x80;
        if (isalpha(ch)) t |= 0x100;
        WR16(out + 2 * i, t);
    }
    c->eax = 1; RET_STD(5);
}
HOSTFN(H_KERNEL32_MultiByteToWideChar) {
    uint32_t s = A(2); int32_t n = (int32_t)A(3); uint32_t d = A(4); int32_t dn = (int32_t)A(5);
    if (n < 0) n = (int32_t)strlen(gstr(s)) + 1;
    if (dn == 0) { c->eax = (uint32_t)n; RET_STD(6); return; }
    int k = 0; for (; k < n && k < dn; k++) WR16(d + 2 * k, RD8(s + k));
    c->eax = (uint32_t)k; RET_STD(6);
}
HOSTFN(H_KERNEL32_WideCharToMultiByte) {
    uint32_t s = A(2); int32_t n = (int32_t)A(3); uint32_t d = A(4); int32_t dn = (int32_t)A(5);
    if (n < 0) { n = 0; while (RD16(s + 2 * n)) n++; n++; }
    if (dn == 0) { c->eax = (uint32_t)n; RET_STD(8); return; }
    int k = 0; for (; k < n && k < dn; k++) { uint16_t ch = RD16(s + 2 * k); WR8(d + k, ch < 256 ? ch : '?'); }
    c->eax = (uint32_t)k; RET_STD(8);
}
HOSTFN(H_KERNEL32_MulDiv) {
    int32_t a = (int32_t)A(0), b = (int32_t)A(1), d = (int32_t)A(2);
    if (!d) { c->eax = INVALID; RET_STD(3); return; }
    int64_t p = (int64_t)a * b;
    int64_t r = (p >= 0) == (d > 0) ? (p + (d > 0 ? d : -d) / 2) / d : (p - (d > 0 ? d : -d) / 2) / d;
    c->eax = (uint32_t)(int32_t)r; RET_STD(3);
}
HOSTFN(H_KERNEL32_IsBadReadPtr) { c->eax = A(0) < NULL_PAGE_END || A(0) >= ARENA_SIZE; RET_STD(2); }
HOSTFN(H_KERNEL32_IsBadWritePtr) { c->eax = A(0) < NULL_PAGE_END || A(0) >= ARENA_SIZE; RET_STD(2); }
HOSTFN(H_KERNEL32_IsBadStringPtrA) { c->eax = A(0) < NULL_PAGE_END || A(0) >= ARENA_SIZE; RET_STD(2); }
HOSTFN(H_KERNEL32_IsBadStringPtrW) { c->eax = A(0) < NULL_PAGE_END || A(0) >= ARENA_SIZE; RET_STD(2); }
HOSTFN(H_KERNEL32_VirtualProtect) { if (A(3)) WR32(A(3), 4); c->eax = 1; RET_STD(4); }
HOSTFN(H_KERNEL32_DisableThreadLibraryCalls) { c->eax = 1; RET_STD(1); }
HOSTFN(H_KERNEL32_InterlockedIncrement) { uint32_t v = RD32(A(0)) + 1; WR32(A(0), v); c->eax = v; RET_STD(1); }
HOSTFN(H_KERNEL32_InterlockedDecrement) { uint32_t v = RD32(A(0)) - 1; WR32(A(0), v); c->eax = v; RET_STD(1); }
HOSTFN(H_KERNEL32_FileTimeToLocalFileTime) { WR64(A(1), RD64(A(0))); c->eax = 1; RET_STD(2); }
HOSTFN(H_KERNEL32_LocalFileTimeToFileTime) { WR64(A(1), RD64(A(0))); c->eax = 1; RET_STD(2); }
HOSTFN(H_KERNEL32_FileTimeToSystemTime) {
    uint64_t ft = RD64(A(0)); time_t t = (time_t)(ft / 10000000ull - 11644473600ull);
    struct tm *m = gmtime(&t); uint32_t p = A(1);
    if (!m) { c->eax = 0; RET_STD(2); return; }
    WR16(p, m->tm_year + 1900); WR16(p + 2, m->tm_mon + 1); WR16(p + 4, m->tm_wday); WR16(p + 6, m->tm_mday);
    WR16(p + 8, m->tm_hour); WR16(p + 10, m->tm_min); WR16(p + 12, m->tm_sec); WR16(p + 14, 0);
    c->eax = 1; RET_STD(2);
}
HOSTFN(H_KERNEL32_SystemTimeToFileTime) {
    uint32_t p = A(0); struct tm m; memset(&m, 0, sizeof m);
    m.tm_year = RD16(p) - 1900; m.tm_mon = RD16(p + 2) - 1; m.tm_mday = RD16(p + 6);
    m.tm_hour = RD16(p + 8); m.tm_min = RD16(p + 10); m.tm_sec = RD16(p + 12);
    time_t t = mktime(&m);
    WR64(A(1), ((uint64_t)t + 11644473600ull) * 10000000ull);
    c->eax = 1; RET_STD(2);
}

/* ---------------------------------------------------------------- memory */
HOSTFN(H_KERNEL32_GlobalAlloc) { uint32_t n = A(1) ? A(1) : 1; c->eax = (A(0) & 0x40) ? g_calloc(n) : g_malloc(n); RET_STD(2); }
HOSTFN(H_KERNEL32_GlobalReAlloc) {
    uint32_t p = A(0), n = A(1), fl = A(2);
    if (fl & 0x80) { c->eax = p; RET_STD(3); return; }   /* GMEM_MODIFY */
    uint32_t old = g_msize(p);
    uint32_t q = g_realloc(p, n ? n : 1);
    if (q && (fl & 0x40) && n > old) memset(GPTR(q + old), 0, n - old);
    c->eax = q; RET_STD(3);
}
HOSTFN(H_KERNEL32_GlobalFree) { g_free(A(0)); c->eax = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_GlobalLock) { c->eax = A(0); RET_STD(1); }
HOSTFN(H_KERNEL32_GlobalUnlock) { c->eax = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_GlobalSize) { c->eax = g_msize(A(0)); RET_STD(1); }
HOSTFN(H_KERNEL32_GlobalHandle) { c->eax = A(0); RET_STD(1); }
HOSTFN(H_KERNEL32_GlobalFlags) { c->eax = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_LocalAlloc) { uint32_t n = A(1) ? A(1) : 1; c->eax = (A(0) & 0x40) ? g_calloc(n) : g_malloc(n); RET_STD(2); }
HOSTFN(H_KERNEL32_LocalReAlloc) { c->eax = g_realloc(A(0), A(1) ? A(1) : 1); RET_STD(3); }
HOSTFN(H_KERNEL32_LocalFree) { g_free(A(0)); c->eax = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_LocalLock) { c->eax = A(0); RET_STD(1); }
HOSTFN(H_KERNEL32_LocalUnlock) { c->eax = 0; RET_STD(1); }

/* SmartHeap shim (SH33W32): same heap */
HOSTFN(H_SH33W32_ord10) { c->eax = 0x1234; RET_STD(1); }          /* MemPoolInit */
HOSTFN(H_SH33W32_ord20) { c->eax = 1; RET_STD(2); }
HOSTFN(H_SH33W32_ord22) { c->eax = 1; RET_STD(2); }
HOSTFN(H_SH33W32_ord30) { c->eax = 1; RET_STD(1); }
HOSTFN(H_SH33W32_ord34) { c->eax = 0; RET_STD(1); }
HOSTFN(H_SH33W32_ord46) { c->eax = 0; RET_STD(2); }
HOSTFN(H_SH33W32_ord48) { c->eax = 1; RET_STD(1); }
HOSTFN(H_SH33W32_ord70) { uint32_t n = A(1) ? A(1) : 1; c->eax = (A(2) & 1) ? g_calloc(n) : g_malloc(n); RET_STD(3); }  /* MemAllocPtr(pool,size,flags) */
HOSTFN(H_SH33W32_ord72) { g_free(A(0)); c->eax = 1; RET_STD(1); }      /* MemFreePtr */
HOSTFN(H_SH33W32_ord74) {   /* MemReAllocPtr(ptr, size, flags) */
    uint32_t old = A(0) ? g_msize(A(0)) : 0, n = A(1) ? A(1) : 1;
    uint32_t p = A(0) ? g_realloc(A(0), n) : g_malloc(n);
    if (p && (A(2) & 1) && n > old) memset(GPTR(p + old), 0, n - old);
    c->eax = p; RET_STD(3);
}
HOSTFN(H_SH33W32_ord77) { c->eax = g_msize(A(0)); RET_STD(1); }        /* MemSizePtr */
HOSTFN(H_SH33W32_ord79) { c->eax = 1; RET_STD(2); }
HOSTFN(H_SH33W32_ord298) { c->eax = 1; RET_STD(0); }
HOSTFN(H_SH33W32_ord299) { RET_STD(0); }

/* ---------------------------------------------------------------- resources */
static struct { uint32_t addr, size; } hres[512];
static int nhres;
/* FindResourceA cache: the game looks up its sprite/sound resources by name every frame (5% of the
 * time in Azahar on Cute30: directory walks with name compares in the MRD archives, plus a linear
 * handle scan). Key: module + type + name (ids as "#n", names upper-cased). Misses are cached too. */
#define FRC_N 2048
static struct { uint32_t module; char key[56]; uint32_t ret; } frc[FRC_N];
static void frc_part(char *o, size_t n, uint32_t v) {
    if (v < 0x10000) { snprintf(o, n, "#%u", v); return; }
    const char *g = gstr(v); size_t i = 0;
    for (; g[i] && i + 1 < n; i++) o[i] = (char)((g[i] >= 'a' && g[i] <= 'z') ? g[i] - 32 : g[i]);
    o[i] = 0;
}
HOSTFN(H_KERNEL32_FindResourceA) {
    char kt[24], kn[32], key[56];
    frc_part(kt, sizeof kt, A(2)); frc_part(kn, sizeof kn, A(1));
    snprintf(key, sizeof key, "%s/%s", kt, kn);
    uint32_t mod = A(0) ? A(0) : 0x400000u, h = mod * 2654435761u;
    for (const char *q = key; *q; q++) h = (h ^ (uint8_t)*q) * 16777619u;
    int long_key = strlen(kt) + strlen(kn) + 2 > sizeof key - 1;   /* truncated: don't cache */
    for (int k = 0; !long_key && k < 8; k++) {
        uint32_t i = (h + k) & (FRC_N - 1);
        if (!frc[i].key[0]) break;
        if (frc[i].module == mod && !strcmp(frc[i].key, key)) { c->eax = frc[i].ret; RET_STD(3); return; }
    }
    uint32_t sz = 0;
    uint32_t a = res_find(A(0), A(1), A(2), &sz);
    uint32_t ret = 0;
    if (a) {
        int i; for (i = 0; i < nhres && hres[i].addr != a; i++) ;
        if (i == nhres) { if (nhres >= 512) plat_fatal("resource table full"); hres[nhres].addr = a; hres[nhres].size = sz; nhres++; }
        ret = 0x7000 + i * 4;
    }
    for (int k = 0; !long_key && k < 8; k++) {
        uint32_t i = (h + k) & (FRC_N - 1);
        if (!frc[i].key[0]) { frc[i].module = mod; snprintf(frc[i].key, sizeof frc[i].key, "%s", key); frc[i].ret = ret; break; }
    }
    if (rt_verbose) rt_log("FindResourceA(%08X, %s, %s) -> %s", A(0), A(1) >= 0x10000 ? S(1) : "#", A(2) >= 0x10000 ? S(2) : "#", a ? "ok" : "FAIL");
    c->eax = ret; RET_STD(3);
}
HOSTFN(H_KERNEL32_LoadResource) { uint32_t i = (A(1) - 0x7000) / 4; c->eax = (A(1) >= 0x7000 && i < (uint32_t)nhres) ? hres[i].addr : 0; RET_STD(2); }
HOSTFN(H_KERNEL32_SizeofResource) { uint32_t i = (A(1) - 0x7000) / 4; c->eax = (A(1) >= 0x7000 && i < (uint32_t)nhres) ? hres[i].size : 0; RET_STD(2); }
HOSTFN(H_KERNEL32_LockResource) { c->eax = A(0); RET_STD(1); }

/* ---------------------------------------------------------------- atoms */
static char *atoms[256];
HOSTFN(H_KERNEL32_GlobalAddAtomA) {
    if (A(0) < 0x10000) { c->eax = A(0); RET_STD(1); return; }
    for (int i = 0; i < 256; i++) if (atoms[i] && !strcasecmp(atoms[i], S(0))) { c->eax = 0xC000 + i; RET_STD(1); return; }
    for (int i = 0; i < 256; i++) if (!atoms[i]) { atoms[i] = strdup(S(0)); c->eax = 0xC000 + i; RET_STD(1); return; }
    c->eax = 0; RET_STD(1);
}
HOSTFN(H_KERNEL32_GlobalDeleteAtom) { c->eax = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_GlobalGetAtomNameA) {
    uint32_t a = A(0) & 0xFFFF;
    if (a >= 0xC000 && a < 0xC100 && atoms[a - 0xC000]) { gstrcpy(A(1), atoms[a - 0xC000], A(2)); c->eax = (uint32_t)strlen(atoms[a - 0xC000]); }
    else c->eax = 0;
    RET_STD(3);
}

/* ---------------------------------------------------------------- profile (no ini files) */
HOSTFN(H_KERNEL32_GetPrivateProfileIntA) { c->eax = A(2); RET_STD(4); }
HOSTFN(H_KERNEL32_GetProfileIntA) { c->eax = A(2); RET_STD(3); }
HOSTFN(H_KERNEL32_GetPrivateProfileStringA) { const char *d = A(2) ? S(2) : ""; gstrcpy(A(3), d, A(4)); c->eax = (uint32_t)strlen(d); RET_STD(6); }
HOSTFN(H_KERNEL32_WritePrivateProfileStringA) { c->eax = 1; RET_STD(4); }

/* ---------------------------------------------------------------- strings */
HOSTFN(H_KERNEL32_lstrlenA) { c->eax = A(0) ? (uint32_t)strlen(S(0)) : 0; RET_STD(1); }
HOSTFN(H_KERNEL32_lstrcpyA) { memmove(GPTR(A(0)), S(1), strlen(S(1)) + 1); c->eax = A(0); RET_STD(2); }
HOSTFN(H_KERNEL32_lstrcpynA) {
    uint32_t n = A(2); if (n) { const char *s = S(1); uint32_t i = 0; for (; i + 1 < n && s[i]; i++) WR8(A(0) + i, s[i]); WR8(A(0) + i, 0); }
    c->eax = A(0); RET_STD(3);
}
HOSTFN(H_KERNEL32_lstrcatA) { size_t n = strlen(S(0)); memmove((char *)GPTR(A(0)) + n, S(1), strlen(S(1)) + 1); c->eax = A(0); RET_STD(2); }
HOSTFN(H_KERNEL32_lstrcmpA) { int r = strcmp(S(0), S(1)); c->eax = (uint32_t)(r < 0 ? -1 : r > 0); RET_STD(2); }
HOSTFN(H_KERNEL32_lstrcmpiA) { int r = strcasecmp(S(0), S(1)); c->eax = (uint32_t)(r < 0 ? -1 : r > 0); RET_STD(2); }
HOSTFN(H_KERNEL32_lstrlenW) { uint32_t n = 0; if (A(0)) while (RD16(A(0) + 2 * n)) n++; c->eax = n; RET_STD(1); }
HOSTFN(H_KERNEL32_lstrcpyW) { uint32_t i = 0; do { WR16(A(0) + 2 * i, RD16(A(1) + 2 * i)); } while (RD16(A(1) + 2 * i++)); c->eax = A(0); RET_STD(2); }

/* ---------------------------------------------------------------- threads & sync */
static uint32_t tls_used[2];
HOSTFN(H_KERNEL32_TlsAlloc) {
    for (int i = 0; i < 64; i++) if (!(tls_used[i / 32] & (1u << (i % 32)))) { tls_used[i / 32] |= 1u << (i % 32); c->eax = i; RET_STD(0); return; }
    c->eax = INVALID; RET_STD(0);
}
HOSTFN(H_KERNEL32_TlsFree) { uint32_t i = A(0); if (i < 64) tls_used[i / 32] &= ~(1u << (i % 32)); c->eax = 1; RET_STD(1); }
HOSTFN(H_KERNEL32_TlsGetValue) { uint32_t i = A(0); c->eax = i < 64 ? cur_thread->tls[i] : 0; cur_thread->last_error = 0; RET_STD(1); }
HOSTFN(H_KERNEL32_TlsSetValue) { uint32_t i = A(0); if (i < 64) cur_thread->tls[i] = A(1); c->eax = i < 64; RET_STD(2); }
HOSTFN(H_KERNEL32_GetCurrentThreadId) { c->eax = cur_thread->tid; RET_STD(0); }
HOSTFN(H_KERNEL32_GetCurrentThread) { c->eax = 0xFFFFFFFEu; RET_STD(0); }
HOSTFN(H_KERNEL32_GetCurrentProcess) { c->eax = 0xFFFFFFFFu; RET_STD(0); }
static GThread *thr_of(uint32_t h) { return h == 0xFFFFFFFEu ? cur_thread : thread_by_handle(h); }
HOSTFN(H_KERNEL32_SetThreadPriority) { GThread *t = thr_of(A(0)); if (t) t->priority = (int32_t)A(1); c->eax = t != NULL; RET_STD(2); }
HOSTFN(H_KERNEL32_GetThreadPriority) { GThread *t = thr_of(A(0)); c->eax = t ? (uint32_t)t->priority : 0x7FFFFFFFu; RET_STD(1); }
HOSTFN(H_KERNEL32_ResumeThread) { GThread *t = thr_of(A(0)); uint32_t prev = t ? (uint32_t)t->suspended : 0; if (t && t->suspended) t->suspended--; c->eax = prev; RET_STD(1); }
HOSTFN(H_KERNEL32_SuspendThread) { GThread *t = thr_of(A(0)); uint32_t prev = t ? (uint32_t)t->suspended : 0; if (t) t->suspended++; c->eax = prev; RET_STD(1); }
HOSTFN(H_KERNEL32_DuplicateHandle) {
    uint32_t h = A(1);
    if (h == 0xFFFFFFFEu) h = cur_thread->handle;
    KObj *k = handle_get(h); if (k) k->refs++;
    if (A(3)) WR32(A(3), h);
    c->eax = 1; RET_STD(7);
}

static uint32_t sync_new(int kind, int manual, int signaled, uint32_t name) {
    if (name >= NULL_PAGE_END) {
        for (uint32_t h = 0x1000; h < 0x1000 + 1024 * 4; h += 4) {
            KObj *k = handle_get(h);
            if (k && k->kind == kind && k->name && !strcmp(k->name, gstr(name))) { k->refs++; set_err(183); return h; }
        }
    }
    uint32_t h = handle_new(kind);
    KObj *k = handle_get(h);
    k->manual = manual; k->signaled = signaled;
    if (name >= NULL_PAGE_END) k->name = strdup(gstr(name));
    set_err(0);
    return h;
}
HOSTFN(H_KERNEL32_CreateEventA) {
    if (rt_verbose) rt_log("CreateEventA(manual %u, init %u) from %08X", A(1), A(2), RD32(c->esp)); c->eax = sync_new(HK_EVENT, (int)A(1), (int)A(2), A(3)); RET_STD(4); }
HOSTFN(H_KERNEL32_SetEvent) {
    if (trace_h(A(0))) rt_log("TRACE SetEvent(%X) tid %X from %08X", A(0), cur_thread->tid, RD32(c->esp));
    KObj *k = handle_get_kind(A(0), HK_EVENT);
    if (k) k->signaled = 1;
    c->eax = k != NULL; RET_STD(1);
    if (k) sync_notify(1);
}
HOSTFN(H_KERNEL32_ResetEvent) {
    if (trace_h(A(0))) rt_log("TRACE ResetEvent(%X) tid %X from %08X", A(0), cur_thread->tid, RD32(c->esp));
    { static int n; if (rt_verbose && n++ < 40) rt_log("ResetEvent(%X) by tid %X from %08X", A(0), cur_thread->tid, RD32(c->esp)); } KObj *k = handle_get_kind(A(0), HK_EVENT); if (k) k->signaled = 0; c->eax = k != NULL; RET_STD(1); }
HOSTFN(H_KERNEL32_PulseEvent) {
    if (trace_h(A(0))) rt_log("TRACE PulseEvent(%X) tid %X from %08X", A(0), cur_thread->tid, RD32(c->esp));
    KObj *k = handle_get_kind(A(0), HK_EVENT);
    if (k) { k->count++; k->signaled = 0; }
    c->eax = k != NULL; RET_STD(1);
    if (k) sync_notify(1);
}
HOSTFN(H_KERNEL32_CreateMutexA) {
    uint32_t h = sync_new(HK_MUTEX, 0, 0, A(2));
    KObj *k = handle_get(h);
    if (A(1) && !k->owner) { k->owner = cur_thread->tid; k->count = 1; }
    c->eax = h; RET_STD(3);
}
HOSTFN(H_KERNEL32_ReleaseMutex) {
    KObj *k = handle_get_kind(A(0), HK_MUTEX);
    if (k && k->owner == cur_thread->tid) { if (--k->count == 0) { k->owner = 0; sync_notify(1); } c->eax = 1; }
    else c->eax = 0;
    RET_STD(1);
}
HOSTFN(H_KERNEL32_CreateSemaphoreA) {
    uint32_t h = sync_new(HK_SEM, 0, 0, A(3));
    KObj *k = handle_get(h); k->count = A(1); k->max = A(2);
    c->eax = h; RET_STD(4);
}
HOSTFN(H_KERNEL32_ReleaseSemaphore) {
    KObj *k = handle_get_kind(A(0), HK_SEM);
    if (!k) { c->eax = 0; RET_STD(3); return; }
    if (A(2)) WR32(A(2), k->count);
    k->count += A(1); if (k->count > k->max) k->count = k->max;
    sync_notify(1);
    c->eax = 1; RET_STD(3);
}

/* try to acquire; returns 1 if signaled (and consumes it) */
typedef struct { uint32_t pulse; } WaitCtx;
static int try_acquire(uint32_t h, uint32_t pulse0, int consume) {
    if (h == 0xFFFFFFFEu) return 0;
    KObj *k = handle_get(h);
    if (!k) return 1;   /* not reached: wait_handles rejects invalid handles first */
    switch (k->kind) {
    case HK_EVENT:
        if (k->count != pulse0) return 1;
        if (k->signaled) { if (consume && !k->manual) k->signaled = 0; return 1; }
        return 0;
    case HK_MUTEX:
        if (!k->owner || k->owner == cur_thread->tid) { if (consume) { k->owner = cur_thread->tid; k->count++; } return 1; }
        return 0;
    case HK_SEM:
        if (k->count) { if (consume) k->count--; return 1; }
        return 0;
    case HK_THREAD:
        return k->thread ? k->thread->exited != 0 : 1;
    default:
        return 1;
    }
}
static uint32_t pulse_of(uint32_t h) { KObj *k = handle_get(h); return k ? k->count : 0; }

/* polls handles; wake also when the message queue has input (msgwait) */
extern int msg_input_ready(void);
uint32_t wait_handles(uint32_t n, const uint32_t *hs, int all, uint32_t timeout, int msgwait) {
    uint32_t t0 = plat_ticks_ms();
    uint32_t pulses[64];
    /* An invalid handle fails the wait (WAIT_FAILED), as on Windows. The game's music thread can
     * wait on a not-yet-created event (CMultiLock copied handle 0) and then loops: on Windows it
     * only burns a core; here one guest thread runs at a time, so yield before failing. */
    for (uint32_t i = 0; i < n; i++) if (hs[i] != 0xFFFFFFFEu && !handle_get(hs[i])) {
        static int nl; if (nl++ < 3) rt_log("wait on invalid handle %X (tid %X): WAIT_FAILED", hs[i], cur_thread->tid);
        set_err(6);
        gil_unlock(); plat_sleep_ms(1); gil_lock();
        return 0xFFFFFFFFu;
    }
    for (uint32_t i = 0; i < n && i < 64; i++) pulses[i] = pulse_of(hs[i]);
    int spins = 0;
    for (;;) {
        uint32_t ep = sync_epoch_now();
        if (all) {
            int ok = 1;
            for (uint32_t i = 0; i < n; i++) if (!try_acquire(hs[i], pulses[i], 0)) ok = 0;
            if (ok) { for (uint32_t i = 0; i < n; i++) try_acquire(hs[i], pulses[i], 1); return 0; }
        } else {
            for (uint32_t i = 0; i < n; i++) if (try_acquire(hs[i], pulses[i], 1)) {
                if (trace_h(hs[i])) { KObj *k = handle_get(hs[i]); rt_log("TRACE wait by tid %X got %X (index %u of %u, manual %d)", cur_thread->tid, hs[i], i, n, k ? k->manual : -1); }
                return i;
            }
        }
        if (msgwait && msg_input_ready()) return n;
        if (timeout != INVALID && plat_ticks_ms() - t0 >= timeout) return 0x102;
        if (rt_verbose && spins == 300) {
            for (uint32_t i = 0; i < n; i++) { KObj *k = handle_get(hs[i]); rt_log("tid %X waiting on %X kind %d signaled %d count %u (from %08X)", cur_thread->tid, hs[i], k ? k->kind : -1, k ? k->signaled : -1, k ? k->count : 0, RD32(cur_thread->cpu.esp)); }
        }
        spins++;
        uint32_t left = 20;
        if (timeout != INVALID) { uint32_t el = plat_ticks_ms() - t0; left = el >= timeout ? 0 : timeout - el; if (left > 20) left = 20; }
        sync_wait(ep, left ? left : 1);
        rt_wait_poll();
    }
}
HOSTFN(H_KERNEL32_WaitForSingleObject) { uint32_t h = A(0); uint64_t t0 = prof_on ? plat_ticks_us() : 0; c->eax = wait_handles(1, &h, 0, A(1), 0); if (prof_on) prof_wait(1, RD32(c->esp), A(1), plat_ticks_us() - t0); RET_STD(2); }
HOSTFN(H_KERNEL32_WaitForMultipleObjects) {
    uint32_t n = A(0), hs[64];
    for (uint32_t i = 0; i < n && i < 64; i++) hs[i] = RD32(A(1) + 4 * i);
    uint64_t t0 = prof_on ? plat_ticks_us() : 0;
    c->eax = wait_handles(n, hs, (int)A(2), A(3), 0);
    RET_STD(4);
}
HOSTFN(H_KERNEL32_Sleep) {
    uint32_t ms = A(0);
    uint64_t t0 = prof_on ? plat_ticks_us() : 0;
    if (ms == 0) { gil_unlock(); plat_yield(); gil_lock(); }
    else { gil_unlock(); plat_sleep_ms(ms); gil_lock(); }
    if (prof_on) prof_wait(0, RD32(c->esp), ms, plat_ticks_us() - t0);
    RET_STD(1);
}

/* critical sections, Vista+ layout (LockCount bit 0 set = free) as the mod's try-lock expects */
HOSTFN(H_KERNEL32_InitializeCriticalSection) {
    uint32_t cs = A(0);
    WR32(cs, 0); WR32(cs + 4, 0xFFFFFFFFu); WR32(cs + 8, 0); WR32(cs + 12, 0); WR32(cs + 16, 0); WR32(cs + 20, 0);
    RET_STD(1);
}
HOSTFN(H_KERNEL32_DeleteCriticalSection) { RET_STD(1); }
HOSTFN(H_KERNEL32_EnterCriticalSection) {
    uint32_t cs = A(0), me = cur_thread->tid;
    if (RD32(cs + 12) == me) { WR32(cs + 8, RD32(cs + 8) + 1); RET_STD(1); return; }
    while (!(RD32(cs + 4) & 1)) {
        uint32_t ep = sync_epoch_now();
        if (RD32(cs + 4) & 1) break;
        sync_wait(ep, 20);
    }
    WR32(cs + 4, RD32(cs + 4) & ~1u);
    WR32(cs + 12, me); WR32(cs + 8, 1);
    RET_STD(1);
}
HOSTFN(H_KERNEL32_LeaveCriticalSection) {
    uint32_t cs = A(0);
    uint32_t r = RD32(cs + 8);
    if (r > 1) WR32(cs + 8, r - 1);
    else { WR32(cs + 8, 0); WR32(cs + 12, 0); WR32(cs + 4, RD32(cs + 4) | 1); sync_notify(0); }
    RET_STD(1);
}

/* ---------------------------------------------------------------- registry */
typedef struct RegVal { char key[160], name[64]; uint32_t type, size; uint8_t data[512]; } RegVal;
static RegVal regs[128]; static int nregs;
static char regkeys[64][160]; static int nkeys;
static void reg_set(const char *key, const char *name, uint32_t type, const void *d, uint32_t n) {
    RegVal *v = NULL;
    for (int i = 0; i < nregs; i++) if (!strcasecmp(regs[i].key, key) && !strcasecmp(regs[i].name, name)) v = &regs[i];
    if (!v) { if (nregs >= 128) return; v = &regs[nregs++]; snprintf(v->key, sizeof v->key, "%s", key); snprintf(v->name, sizeof v->name, "%s", name); }
    if (n > sizeof v->data) n = sizeof v->data;
    v->type = type; v->size = n; memcpy(v->data, d, n);
}
static void reg_save(void) {
    char p[600]; snprintf(p, sizeof p, "%sregistry.dat", plat_save_dir());
    dircache_invalidate();
    FILE *f = fopen(p, "wb"); if (!f) return;
    fwrite(&nregs, 4, 1, f); fwrite(regs, sizeof regs[0], nregs, f); fclose(f);
}
static void reg_defaults(void) {
    char p[600]; snprintf(p, sizeof p, "%sregistry.dat", plat_save_dir());
    FILE *f = fopen(p, "rb");
    if (f) { int n = 0; if (fread(&n, 4, 1, f) == 1 && n >= 0 && n <= 128) nregs = (int)fread(regs, sizeof regs[0], n, f); fclose(f); }
    const char *k = "HKCU\\software\\Discovery Multimedia\\Evol_v1.2";
    const char *vals[][2] = { {"EXE_DIR", "C:\\EVOLUTION"}, {"EXE_NAME", "EVOLUTION.EXE"}, {"UNINSTALL", "C:\\EVOLUTION\\"},
                              {"INSTALL_TYPE", "ALLCOLOR"}, {"CDROM_SPEED", "8x"} };
    for (int i = 0; i < 5; i++) reg_set(k, vals[i][0], 1, vals[i][1], (uint32_t)strlen(vals[i][1]) + 1);
}
static int reg_key_id(const char *path) {
    for (int i = 0; i < nkeys; i++) if (!strcasecmp(regkeys[i], path)) return i;
    if (nkeys >= 64) return 0;
    snprintf(regkeys[nkeys], 160, "%s", path);
    return nkeys++;
}
static int reg_key_exists(const char *path) {
    size_t l = strlen(path);
    for (int i = 0; i < nregs; i++) if (!strncasecmp(regs[i].key, path, l) && (regs[i].key[l] == 0 || regs[i].key[l] == '\\')) return 1;
    return 0;
}
static const char *reg_path(uint32_t hkey, const char *sub, char *out, int n) {
    const char *root;
    if (hkey == 0x80000000u) root = "HKCR"; else if (hkey == 0x80000001u) root = "HKCU";
    else if (hkey == 0x80000002u) root = "HKCU";   /* HKLM is redirected like the PC fix */
    else if (hkey >= 0x9000 && hkey < 0x9000 + 64) root = regkeys[hkey - 0x9000];
    else root = "HKCU";
    if (sub && *sub) snprintf(out, n, "%s\\%s", root, sub); else snprintf(out, n, "%s", root);
    return out;
}
static int reg_inited;
static void reg_init(void) { if (!reg_inited) { reg_inited = 1; reg_defaults(); } }
HOSTFN(H_ADVAPI32_RegOpenKeyExA) {
    reg_init();
    char p[300]; reg_path(A(0), S(1), p, sizeof p);
    if (!reg_key_exists(p)) { c->eax = 2; RET_STD(5); return; }
    WR32(A(4), 0x9000 + reg_key_id(p)); c->eax = 0; RET_STD(5);
}
HOSTFN(H_ADVAPI32_RegCreateKeyExA) {
    reg_init();
    char p[300]; reg_path(A(0), S(1), p, sizeof p);
    WR32(A(7), 0x9000 + reg_key_id(p));
    if (A(8)) WR32(A(8), reg_key_exists(p) ? 2 : 1);
    c->eax = 0; RET_STD(9);
}
HOSTFN(H_ADVAPI32_RegCloseKey) { c->eax = 0; RET_STD(1); }
HOSTFN(H_ADVAPI32_RegQueryValueExA) {
    reg_init();
    char p[300]; reg_path(A(0), "", p, sizeof p);
    const char *name = A(1) ? S(1) : "";
#ifdef __3DS__
    /* movie frame rate: "2x" CD speed selects the 15 fps movies (half the decoding work and SD
     * space of the 30 fps ones), whatever an older registry.dat says */
    if (!strcasecmp(name, "CDROM_SPEED") && A(4) && A(5) && RD32(A(5)) >= 3) {
        memcpy(GPTR(A(4)), "2x", 3); WR32(A(5), 3); if (A(3)) WR32(A(3), 1);
        c->eax = 0; RET_STD(6); return;
    }
#endif
    for (int i = 0; i < nregs; i++) if (!strcasecmp(regs[i].key, p) && !strcasecmp(regs[i].name, name)) {
        RegVal *v = &regs[i];
        if (A(3)) WR32(A(3), v->type);
        if (A(4)) {
            uint32_t cap = A(5) ? RD32(A(5)) : 0;
            if (cap < v->size) { WR32(A(5), v->size); c->eax = 234; RET_STD(6); return; }
            memcpy(GPTR(A(4)), v->data, v->size);
        }
        if (A(5)) WR32(A(5), v->size);
        c->eax = 0; RET_STD(6); return;
    }
    c->eax = 2; RET_STD(6);
}
HOSTFN(H_ADVAPI32_RegSetValueExA) {
    reg_init();
    char p[300]; reg_path(A(0), "", p, sizeof p);
    reg_set(p, A(1) ? S(1) : "", A(3), GPTR(A(4)), A(5));
    reg_save();
    c->eax = 0; RET_STD(6);
}
