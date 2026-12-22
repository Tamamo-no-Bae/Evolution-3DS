/* COMDLG32 (file open/save dialogs) and SHELL32 stubs. */
#include "w.h"
#include <string.h>
#include <dirent.h>

#define A(n) ARG(n)
#define S(n) gstr(ARG(n))

extern Wnd *wnd_create_dialog_shell(uint32_t cn, uint32_t tn, uint32_t style, uint32_t exstyle, int x, int y, int cx, int cy, uint32_t owner, uint32_t hinst, uint32_t dlgproc);
extern uint32_t create_window_ex_raw(uint32_t exstyle, uint32_t clsp, uint32_t namep, uint32_t style, int32_t x, int32_t y, int32_t cx, int32_t cy, uint32_t parent, uint32_t menu, uint32_t hinst, uint32_t param);
extern void wnd_show(Wnd *w, int cmd);
extern int plat_map_path(const char *g, char *out, int outsz);

typedef struct { const char *name; RecFn fn; } VExp;

static int fd_done, fd_ok;
static uint32_t fd_list, fd_edit;
static void fill_edit_from_list(void) {
    int i = (int)wnd_send(fd_list, 0x188, 0, 0);
    if (i < 0) return;
    uint32_t b = g_calloc(260);
    wnd_send(fd_list, 0x189, (uint32_t)i, b);
    wnd_send(fd_edit, 0x0C, 0, b);
    g_free(b);
}
HOSTFN(H_filedlg_proc) {
    uint32_t msg = A(1), wp = A(2);
    if (msg == 0x111) {
        uint32_t id = wp & 0xFFFF, code = wp >> 16;
        if (id == 1) { fd_ok = 1; fd_done = 1; }
        else if (id == 2) { fd_ok = 0; fd_done = 1; }
        else if (id == 100 && code == 1) fill_edit_from_list();
        else if (id == 100 && code == 2) { fill_edit_from_list(); fd_ok = 1; fd_done = 1; }
        c->eax = 1; RET_STD(4); return;
    }
    c->eax = msg == 0x110; RET_STD(4);
}

static int wild(const char *p, const char *s) {
    if (!*p) return !*s;
    if (*p == '*') { for (;; s++) { if (wild(p + 1, s)) return 1; if (!*s) return 0; } }
    if (!*s) return 0;
    if (*p != '?' && (*p | 32) != (*s | 32)) return 0;
    return wild(p + 1, s + 1);
}
static int file_dialog(CPU *c, uint32_t ofn, int save) {
    (void)c;
    uint32_t filter = RD32(ofn + 0xC), fidx = RD32(ofn + 0x18), file = RD32(ofn + 0x1C), nfile = RD32(ofn + 0x20);
    uint32_t title = RD32(ofn + 0x30), defext = RD32(ofn + 0x3C);
    /* pattern from the filter list: pairs of strings, index 1-based */
    char pat[64] = "*.*";
    if (filter) {
        uint32_t p = filter; int k = 1;
        while (RD8(p)) {
            const char *desc = gstr(p); p += (uint32_t)strlen(desc) + 1;
            const char *spec = gstr(p); p += (uint32_t)strlen(spec) + 1;
            if (k == (int)(fidx ? fidx : 1)) { snprintf(pat, sizeof pat, "%s", spec); char *semi = strchr(pat, ';'); if (semi) *semi = 0; break; }
            k++;
        }
    }
    int W = 300, H = 260;
    uint32_t cn = g_strdup("#32770"), tn = g_strdup(title ? gstr(title) : (save ? "Save As" : "Open"));
    Wnd *dlg = wnd_create_dialog_shell(cn, tn, 0x80C80000u, 1, (screen_w - W) / 2, (screen_h - H) / 2, W, H, RD32(ofn + 4), 0x400000, host_fn_addr(H_filedlg_proc));
    g_free(cn); g_free(tn);
    if (!dlg) return 0;
    uint32_t sc = g_strdup("Static"), lb = g_strdup("ListBox"), ed = g_strdup("Edit"), bt = g_strdup("Button");
    uint32_t t1 = g_strdup("File &name:"), t2 = g_strdup("OK"), t3 = g_strdup("Cancel"), empty = g_strdup("");
    create_window_ex_raw(0, sc, t1, 0x50000000u, 10, 8, 200, 14, dlg->hwnd, 0xFFFF, 0, 0);
    fd_edit = create_window_ex_raw(0x200, ed, file && RD8(file) ? file : empty, 0x50010080u, 10, 24, W - 26, 20, dlg->hwnd, 101, 0, 0);
    fd_list = create_window_ex_raw(0x200, lb, empty, 0x50A10003u, 10, 50, W - 26, H - 120, dlg->hwnd, 100, 0, 0);
    create_window_ex_raw(0, bt, t2, 0x50010001u, W - 180, H - 62, 75, 23, dlg->hwnd, 1, 0, 0);
    create_window_ex_raw(0, bt, t3, 0x50010000u, W - 96, H - 62, 75, 23, dlg->hwnd, 2, 0, 0);
    g_free(sc); g_free(lb); g_free(ed); g_free(bt); g_free(t1); g_free(t2); g_free(t3); g_free(empty);
    /* list matching files from the save dir and the game dir */
    char dirs[2][600]; snprintf(dirs[0], sizeof dirs[0], "%s", plat_save_dir()); snprintf(dirs[1], sizeof dirs[1], "%s", plat_game_dir());
    for (int k = 0; k < 2; k++) {
        DIR *d = opendir(dirs[k]); struct dirent *e;
        if (!d) continue;
        while ((e = readdir(d))) {
            if (!wild(pat, e->d_name)) continue;
            uint32_t s = g_strdup(e->d_name);
            if ((int32_t)wnd_send(fd_list, 0x1A2, (uint32_t)-1, s) < 0) wnd_send(fd_list, 0x180, 0, s);
            g_free(s);
        }
        closedir(d);
    }
    Wnd *owner = wnd_get(RD32(ofn + 4));
    Wnd *otop = owner ? wnd_layer(owner) : NULL;
    int was = otop ? otop->enabled : 0;
    if (otop) otop->enabled = 0;
    wnd_show(dlg, 5);
    wnd_set_focus(fd_edit);
    fd_done = 0; fd_ok = 0;
    uint32_t h = dlg->hwnd;
    msg_pump_modal(h, &fd_done);
    int ok = fd_ok;
    if (ok) {
        uint32_t b = g_calloc(260);
        wnd_send(fd_edit, 0x0D, 260, b);
        char name[260]; snprintf(name, sizeof name, "%s", gstr(b));
        g_free(b);
        if (!name[0]) ok = 0;
        else {
            if (!strchr(name, '.') && defext && RD8(defext)) { strncat(name, ".", sizeof name - strlen(name) - 1); strncat(name, gstr(defext), sizeof name - strlen(name) - 1); }
            char full[300]; snprintf(full, sizeof full, "C:\\EVOLUTION\\%s", name);
            if (file) gstrcpy(file, full, nfile);
            const char *base = strrchr(full, '\\') + 1;
            WR16(ofn + 0x38, (uint16_t)(base - full));
            const char *dot = strrchr(base, '.');
            WR16(ofn + 0x3A, (uint16_t)(dot ? dot + 1 - full : strlen(full)));
            if (RD32(ofn + 0x24)) gstrcpy(RD32(ofn + 0x24), base, RD32(ofn + 0x28));
        }
    }
    if (otop && wnd_get(otop->hwnd)) otop->enabled = was;
    if (wnd_get(h)) wnd_destroy(h);
    if (ok) {   /* the game now loads/saves without pumping messages: show the screen without the dialog */
        extern void wnd_compose_now(void);
        plat_busy_hint(save ? "SAVING" : "LOADING");
        wnd_compose_now();
    }
    return ok;
}
HOSTFN(H_GetOpenFileNameA) { c->eax = (uint32_t)file_dialog(c, A(0), 0); RET_STD(1); }
HOSTFN(H_GetSaveFileNameA) { c->eax = (uint32_t)file_dialog(c, A(0), 1); RET_STD(1); }
HOSTFN(H_CommDlgExtendedError) { c->eax = 0; RET_STD(0); }
HOSTFN(H_GetFileTitleA) { const char *p = S(0); const char *b = p; for (const char *q = p; *q; q++) if (*q == '\\' || *q == '/' || *q == ':') b = q + 1; gstrcpy(A(1), b, A(2)); c->eax = 0; RET_STD(3); }
HOSTFN(H_ChooseColorA) { c->eax = 0; RET_STD(1); }
HOSTFN(H_ChooseFontA) { c->eax = 0; RET_STD(1); }
HOSTFN(H_PrintDlgA) { c->eax = 0; RET_STD(1); }
HOSTFN(H_PageSetupDlgA) { c->eax = 0; RET_STD(1); }
HOSTFN(H_FindTextA) { c->eax = 0; RET_STD(1); }
HOSTFN(H_ReplaceTextA) { c->eax = 0; RET_STD(1); }
const VExp comdlg_exp[] = {
    {"GetOpenFileNameA", H_GetOpenFileNameA}, {"GetSaveFileNameA", H_GetSaveFileNameA}, {"CommDlgExtendedError", H_CommDlgExtendedError},
    {"GetFileTitleA", H_GetFileTitleA}, {"ChooseColorA", H_ChooseColorA}, {"ChooseFontA", H_ChooseFontA}, {"PrintDlgA", H_PrintDlgA},
    {"PageSetupDlgA", H_PageSetupDlgA}, {"FindTextA", H_FindTextA}, {"ReplaceTextA", H_ReplaceTextA}, {NULL, NULL} };

HOSTFN(H_DragAcceptFiles) { RET_STD(2); }
HOSTFN(H_DragFinish) { RET_STD(1); }
HOSTFN(H_DragQueryFileA) { c->eax = 0; RET_STD(4); }
HOSTFN(H_SHGetFileInfoA) { c->eax = 0; RET_STD(5); }
HOSTFN(H_ExtractIconA) { c->eax = 0; RET_STD(3); }
const VExp shell_exp[] = {
    {"DragAcceptFiles", H_DragAcceptFiles}, {"DragFinish", H_DragFinish}, {"DragQueryFileA", H_DragQueryFileA},
    {"SHGetFileInfoA", H_SHGetFileInfoA}, {"ExtractIconA", H_ExtractIconA}, {NULL, NULL} };
