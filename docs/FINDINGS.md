# Evolution (1997, modded) → 3DS: findings

Input: `EvolutionContinue.exe` 1.2 (the mod, SHA1 71CC87B6…) + `MFC42.DLL` + `MSVCIRT.DLL`
from `C:\Games\Evolution` (copied to `orig/`). The game data (MRD archives, Evolution.dll,
evocont.tlf, world.wor, music, movies) is read from the game folder at run time.

## 1. Approach: static recompilation

`tools/gen.py orig gen` translates every function of the exe, MFC42 (rebased to
0x00600000) and MSVCIRT (0x00700000) into C (`gen/f_*.c`, 72 files). The C
calls a host runtime (`rt/`) for every Win32 import.

- **Discovery** (`tools/discover.py`): entries = exe entry, DLL entries, imported
  exports, call targets, and every relocated pointer into code (vtables, EH
  tables, function pointers). The result is 21,451 functions and 266K unique
  instructions. Jump tables `jmp [reg*4+tbl]` are read from relocations. Any
  jump to an address is valid as a tail call into a function starting there,
  so dynamic targets only need to be entries. Unknown targets stop with
  "add it to tools/extra_entries.txt".
- **Translation** (`tools/rec.py`):
  - Guest registers are C locals, synced to `CPU` around calls (SAVE/LOAD).
  - Memory is `RD32(a)` = `*(u32*)(GBASE + a)` (unaligned, may_alias).
    GBASE is 0x20000000 on PC and 0x08000000 on 3DS.
  - Flags are lazy. A consumer whose producer is earlier in the same basic
    block reads the producer's saved operands, so `cmp; jl` becomes a signed
    compare. Otherwise producers write the live flags (backward liveness) into
    locals.
  - x87 is decoded from opcode bytes: capstone's names for the reversed
    DC/DE forms are not trustworthy. It uses a dynamic 8-entry double stack.
  - MMX, segment pushes and other junk-decode instructions become TRAP.
- **Imports**: IAT slots get host thunk addresses (0xF0000000 + 16*idx).
  Direct `call [IAT]` is bound statically. Runtime-registered host functions
  (COM vtables, built-in wndprocs, virtual DLL exports) use 0xF8000000+.
- **Arg sizes** for stdcall stubs come from zig's mingw lib32 .def files
  (`tools/mkstubs.py`). Host functions are found by running the preprocessor
  over `rt/*.c`.

## 2. Runtime (rt/)

| File | Content |
|---|---|
| core.c | arena, PE loader (rebase + IAT fill), lazy resource modules (MRD/Evolution.dll: index only, resources read on first use), dispatch, guest heap (boundary tags), threads/TEB, fair GIL, sync waits, guest_call |
| eh.c | MSVC C++ exceptions (FuncInfo/ThrowInfo, unwind maps, catch funclets) |
| crt.c | MSVCRT (printf with guest varargs, stdio on mapped paths, math in ST0, MSVC rand) |
| k32.c | KERNEL32/ADVAPI32 (files, events/mutex/semaphores, Vista-style CRITICAL_SECTION as the mod's try-lock expects, registry with EXE_DIR, FormatMessage) |
| w_wnd.c | window manager: z-order tree, CBT hook (MFC subclassing), message queues, painting, NC area (Win95 look), scroll bars, input routing, compositing |
| w_gdi.c | 8-bit GDI: rect-list regions, DCs, palette, ROP3 blits, DIBs, fonts (fonts.bin) |
| w_ctl.c | Button/Static/Edit/ListBox/ComboBox/ScrollBar, dialog manager, MDI client |
| w_menu.c | menus, accelerators, MessageBox |
| w_comctl.c / w_lv.c | image lists, toolbar, status bar, tooltips, progress, list view, tree view; virtual DLLs for LoadLibrary/GetProcAddress (COMCTL32, COMDLG32, SHELL32) |
| w_cdlg.c | file open/save dialog |
| w_dd.c | DirectDraw (windowed, 8-bit) + DirectSound mixer + DirectPlay lobby (never lobbied) |
| w_mm.c | mmio, multimedia timers (own guest threads), MCI log, ACM IMA ADPCM, Smacker (not yet) |
| plat_win.c | PC host: window or headless, BMP shots, scripted input, waveOut |

### Things that mattered

- **Compositing window manager.** Every top-level window and MDI child has its
  own 8-bit surface, and the screen is composed at present time. Screen-space
  DirectDraw blits to the primary surface are split across the visible windows
  in z-order (`screen_parts`). The game clips with `GetClipList` and does not
  attach the clipper. For the 3DS this means each game window can be placed on
  either screen.
- **C++ exceptions are normal control flow.** For example, "not lobbied"
  throws XDirectPlayException. Unwinding uses a flag (`c->unwind`): every
  generated call site returns while it is set, up to `try_run`, the wrapper of
  the 221 functions with try blocks, which dispatches the continuation.
  `__builtin_setjmp` was broken on Windows x64 clang (corrupted frame after
  resume).
- **Scheduling.** Guest threads run one at a time under a fair FIFO ticket
  lock. Waits block on a condition variable. SetEvent, PulseEvent, ReleaseMutex
  and ReleaseSemaphore *boost*: the signalling thread lets the woken threads
  run first. Without the boost the simulation thread missed a Pause request
  that arrived just before the matching Resume, and deadlocked (game clock
  stuck at 360 MYA).
- **Palette.** `GetDeviceCaps(NUMCOLORS)` must be 20. The game builds an
  identity palette from 10+10 static system colours. 256 gave a confetti map.
- **COMCTL32 / COMDLG32** are loaded with LoadLibrary + GetProcAddress by MFC.
  Without them MFC shows "requires COMCTL32.DLL".
- **FormatMessageA** (FROM_STRING) is used by CString::FormatMessage for
  "%1!d! MY"-style strings. Failure throws CMemoryException ("Out of memory").

## 3. Status (2026-12-06)

PC host: boots to the New Game dialog. Start → a random world generates. Map,
globe and creature command windows; animated creatures; the clock advances
(360 → 359 MYA). After 60 s of play: guest heap 5.5 MB (peak 5.9 MB), CPU
0.5 s user time (about 1 % of one PC core). x64 binary 10 MB.

Known gaps:
- the creature portrait in Creature Command is black;
- Smacker movies are not supported;
- the intro movie name is formatted wrong ("intro_7126572.smC");
- printing, help and multiplayer are not supported.

## 4. Testing

```
sh tools/build_pc.sh                       # PC build -> build/pc/evo.exe
EVO_HEADLESS=1 EVO_QUIT_MS=30000 EVO_SHOT=run/shot EVO_SHOT_MS=3000 EVO_NOSOUND=1 \
  EVO_INPUT="3500:click:274,396" build/pc/evo.exe      # New Game -> Start
```

Env options:
- `EVO_VERBOSE`: log input, events and DirectDraw.
- `EVO_SAMPLE=ms`: guest thread sampler, needs a `REC_TRACE` build:
  `OUT=build/pcdbg EXTRA_CFLAGS="-DREC_TRACE -O1" sh tools/build_pc.sh`.
- `EVO_GAME_DIR`, `EVO_SAVE_DIR`.

`fonts.bin` (`tools/mkfonts.py run/fonts.bin`) is built from the local
sserife.fon/arial.ttf. Its licence needs checking before any release.
Writes (registry.dat, saves) go to `run/`. The game folder is only read.

## 5. 3DS bring-up (2026-12-06, Azahar, Old 3DS mode)

- `rt/plat_3ds.c` + `port3ds/Makefile`.
  - Build: `sh tools/build_3ds.sh` → `port3ds/evolution.3dsx` (9.7 MB code, about 75 s with -j12).
  - Test: `python tools/run_emu.py <out> port3ds/evolution.3dsx <sec> log.txt <autotest.txt>`. This is the project's own Azahar copy. It hardlinks `C:\Games\Evolution` (without MOVIES) into `sdmc:/3ds/evolution/game/` and copies `fonts.bin`.
- **Memory**:
  - newlib heap is pinned at 12 MB (`__ctru_heap_size`) and the linear heap at 4 MB.
  - The guest arena is 24 MB at the fixed address 0x08C00000 (GBASE), right after the newlib heap.
  - The guest heap starts at 0x00720000: resource DLLs are lazy and not mapped.
  - Azahar reports about 70 MB of application memory free at start.
- **Threads**: libctru threads. Guest threads run at priority 0x31. The
  presenter/main thread is 0x30. Timer threads (stack ≤ 64 KB) are 0x2E. Audio
  is 0x18. The GIL is a LightLock + CondVar.
- **Screens (first cut)**:
  - The bottom screen is a 1:1 view of the 640×480 desktop; touch acts as the
    mouse and L+touch as a right click. D-pad or circle pad pans; Y switches
    between 1:1 and the whole desktop.
  - The top screen shows the whole desktop at half size, with the view frame.
  - A sends Enter, B sends Esc, START quits and SELECT takes a screenshot.
  - Autotest steps live in `sdmc:/3ds/evolution/autotest.txt` (`t:click:x,y`,
    `t:shot`, `t:view:x,y`, `t:quit`).
- **Result**: the game boots, the New Game dialog appears, Start generates a world, and the game plays. Creatures move and the windows work. Guest heap 5.4 MB.
- **Speed (Azahar, old 3DS)**: world generation takes about 12 s (PC: 0.15 s),
  and the game clock did not leave 360 MYA within 100 s. Optimisation is
  needed, and timing on real hardware is still unknown.
- **Music**: the game plays CD audio through MCI (`play cdaudio from 6 to 7`).
  It should map onto `MUSIC/Track N.wav` (IMA ADPCM), which is not done yet.
  ndsp needs `sdmc:/3ds/dspfirm.cdc`; without it the game runs silent.

## 6. Navigation: two-screen layout (2026-12-06)

`rt/w_layout.c`. It is on by default on 3DS; preview it on PC with
`EVO_LAYOUT=3ds`. In the preview the mouse on the lower half is touch:
- arrow keys = D-pad, Z/X/C/V = A/B/X/Y, Q/W = L/R;
- Enter = START, Tab = SELECT, I/J/K/L = circle pad.

Test scripts take `btn:mask`, `touch:x,y`, `rtouch:x,y` and `pan:dx,dy` steps.

**What the game needs** (`tools/resdump.py`, `tools/dlgdump.py`):
- Accelerators:
  - Space = pause; M / A / S / C = Move / Attack / Stay / Clear;
  - arrows scroll the map; PgUp / PgDn zoom;
  - F2–F7 open Species, Evolution, Living World, Creature List, Tree of
    Life and Bestiary;
  - Ctrl+C / T / F / M / N / L / S = centre, track, find, new map, new,
    load and save.
- Every command is also in the menu bar. The map's right-click menu offers
  Move/Attack/Stay/Clear plus the info windows.
- Info windows are MDI children 248 px wide and 283–397 px tall. Most dialogs are about 240 px wide; New Game and Game Over are about 350×370.

**Layout**:
- The desktop is 400×660. Rows 0–239 are the top screen.
- The bottom screen is a 320×240 view onto rows 240 and below; the circle pad
  pans it when the content is larger.
- Windows are placed by slot in `wnd_set_pos` (`layout_adjust_pos`):
  - Map: client exactly 320×240 on the bottom screen.
  - Globe (set to the game's Small size): top left.
  - Creature Command: top right.
  - Info windows: on the bottom screen when active, otherwise parked at
    x=3000 (still open).
  - Dialogs: on the bottom screen.
- Composition is clipped per screen, so non-client parts don't bleed across.
- The top screen also gets a status strip (the status bar panes) and a
  button legend.

**Buttons**:

| Button | Action |
|---|---|
| D-pad | scroll the map (pans otherwise; repeats when held) |
| circle pad | pan |
| L tap / R | zoom out / in |
| L held + touch | right click |
| X | Move |
| Y | Stay |
| A | Evolution Information (F3) for the selected creature; again = back to the map; Enter in dialogs |
| B | back to the map; Esc in dialogs |
| START | pause |
| SELECT | the whole menu bar as touch popups, plus "Screens" (the open windows) and "Cheats..." |
| START+SELECT | quit |

Text fields open the system keyboard (swkbd on the main thread via a
mailbox; PC: `EVO_TEXT`).

**Fixed on the way**:
- Activation is restored when a modal closes. Hotkeys did nothing after
  New Game because no window was active.
- `GetClipList` returns the truly visible region (windows above are
  subtracted), so the map no longer draws over windows in front of it.
- WS_EX_TRANSPARENT children aren't clipped out of the parent's drawing area.
  This made the creature portraits black: the static picture control is
  transparent, and the form paints the portrait.
- The menu popup style no longer has a caption.
- The PC script parser looped on steps without ",y".
- PC `plat_ticks_ms` is now relative to start.

**Not yet verified**: the swkbd path (system keyboard), the right-click map
menu with L+touch, and the D-pad map scroll commands (32900–32903).

## 7. Cheats dialog and mod caves (2026-12-06)

**Cheats.** SELECT → "Cheats..." opens a host dialog (`cheats_dialog` in
`rt/w_layout.c`) with three groups. Each button closes the dialog, goes back to
the map and acts on the creature selected there.
- **Cheat codes**: the original codes. In the game they are typed into a hidden
  box behind the Find dialog (Ctrl+F, then hold the left button with Shift+Ctrl
  and right double-click under the title bar). The check is at 0x44527F:
  - `xospawn` → frame Spawn handler 0x414600 (= command 32874);
  - `xobfam` → Boost to 999, 0x415AE0 (= 32910);
  - `xocontrolmagic` → 0x444EE0 (take over the selected enemy species);
  - `xofeedmeseymouria` → 0x444DF0 (new map window, feeding colours, 25% zoom);
  - `xokewldewdz` / `xok00ld00dz` → 0x445360 (developer heads as map objects).
  The last three ignore their `this` (they read globals), so the dialog calls them
  through `guest_thiscall`.
- **Other cheats**: the leftover Cheat menu (the game deletes the menu at startup,
  but the handlers stay in CMainFrame's message map 0x4DEB50): Insta-evolve
  32875, Kill 32883, era-change chance 32938, plus Trigger a Disaster 32795
  (also in the normal menu; kept in the dialog anyway).
- **Change era**: era ids 32877/78/79/82/81.
- **Change Era ends the game in the original exe.** Handlers 0x4146C0–0x414780
  `PostMessage(frame, 0x7FA)` and then call `World::SetEra(n)` (0x4AD8F0,
  this = [0x501AB8], n = 1..5). 0x7FA is the frame's Game Over handler
  (0x415FD0, dialog 0x20B). The dialog's era buttons call SetEra alone,
  through `guest_thiscall`, so the game goes on.
- This is the original game's behaviour (the pristine 1.0 and 1.2 exes do it
  too). The Cheat menu was never visible: CMainFrame::OnCreate removes it
  (1.2 0x412278..0x4122A7). The mod (EvolutionContinue) now skips the 0x7FA
  post (`jmp short +0x10` at handler+4: 0x4146C4/F4, 0x414724/54/84) and adds
  the code `xocheatmenu` to put the menu back. The code box is dialog 0x191,
  opened by a right double-click in the top-left 20×20 of a map view. The
  plain EvolutionFix keeps the original behaviour.
- The port's `orig/EvolutionContinue.exe` is the mod 1.2 exe with SHA1
  1ad18921…; earlier copies are in `orig_old/`. The mod cave that was at
  0x51C774 is now at 0x51C814. The dialog still calls SetEra directly, so it
  works with any exe.
- Verified on PC (all codes except Take control, which needs an enemy selected;
  Permian, Cenozoic, Kill) and in Azahar old-3DS mode.

**Mod caves that return through a register.** The cave at 0x51C774
(`pushad … popad; pop ecx; push 0x5013D0; jmp ecx`, called from 0x41B430)
and the one at 0x4DC730 (`pop eax … jmp eax`) replace a `push imm` and return
by jumping to their caller's return address.
- `discover.py` finds them: a function with no `ret` whose `jmp reg` follows a
  `pop` of the same register. It records them in `prog.pop_ret` and makes the
  return addresses of their callers entries.
- `rec.py` emits calls to them as tail transfers (`F_cave(c); return;`).
  The cave's `jmp ecx` then runs the caller's remainder.
- Before this fix, the remainder ran twice: once from the cave's jump and again
  after the C call returned. The era change then crashed with a wild `ecx`, and
  before that died on "indirect transfer to unknown address 0x41B435".

## 8. Creature info controls (2026-12-06)

The Evolution Information window (A / F3) is taller than the bottom screen; the
circle pad pans to the slider and the "Evolve to" / "Combat vs" lists.
- **Slider**: touch-drag works as a mouse drag (the game captures the mouse).
  Test scripts have `tdown:x,y`, `tmove:x,y`, `tup:x,y` (PC and 3DS autotest).
- **Drop-down lists never kept a choice** (mouse too, not only touch). Fixes:
  - A tap's release (the release of the press that dropped the list) no longer
    closes the list. It closes on a release inside it, or on a press outside it.
  - A press while the mouse is captured doesn't activate the window under it.
  - MFC's `_AfxCancelModes` (from PreTranslateMessage) sends
    CB_SHOWDROPDOWN(FALSE) to the focused combo for any message to another
    window, unless the receiver is a real ComboLBox: WS_CHILD with
    GetParent() == the desktop. GetWindowLong(GWL_STYLE) and GetParent now
    report the dropped list that way (`is_combo_list` in `rt/w_wnd.c`).
- Game behaviour, not a bug: allocating Optimize Combat points without a
  "Combat vs" species shows the game's "No Combat Optimization Target" box
  whenever focus leaves the slider. Pick the target first. At the start the
  list has only "(none)".
- A in a dialog clicks the default push button, else the focused one, else the
  only push/owner-drawn button (`dialog_accept`). The game's message boxes have
  one owner-drawn Close (ids 1 / 1092 / 1198) that Enter did not reach.

## 9. Performance on the Old 3DS (2026-12-06, Azahar old-3DS mode)

Profiler: `prof_start()` (PC `EVO_PROF=1`, 3DS autotest step `prof`; on real
hardware put `500:prof` alone in `sdmc:/3ds/evolution/autotest.txt`). A 1 ms
sampler records the GIL owner's last entered function (`ENTER` is now always
on) or "idle". Zone timers cover compose, present, framebuffer conversion and
GIL wait. Sleep/WaitFor/MsgWait statistics are per thread and game-exe caller,
and the game year is logged every 5 s. The report is written on autotest quit
and on START+SELECT.

**The game paces itself.** On PC the guest is idle about 95%, and the clock
advances 0.4 MY per ~10 s at normal speed. Thread 104 cycles ~10/s, 108 ~32/s,
11C on a 500 ms timer. The 3DS only has to keep up with that pace.

| Step | World gen (Start → clock moves) | In-game clock |
|---|---|---|
| before | ~34 s | 0.4 MY per ~55 s (5× slow) |
| GIL handoff | ~34 s | 0.4 MY per ~12 s |
| dir cache | ~12 s | 0.4 MY per ~10 s (PC pace), guest idle ~71% |
| display | same | framebuffer conversion 8.5% → 3.8% of wall |

1. **GIL handoff** (`gil_lock`/`gil_unlock` in `rt/core.c`). With the 3DS
   CondVar plus timeouts, wake-ups got lost: waiters slept until the 100 ms
   fallback, while nobody held the GIL 60% of the time. Now each waiter sleeps
   on its own semaphore (`plat_sema_*`), and unlock wakes exactly the next
   ticket.
2. **mm timer EVENT_SET** now calls `sync_notify` (waiters used to see it only
   when they next polled).
3. **Directory listing cache** (`host_exists` in `rt/k32.c`). World generation
   probes ~870 loose override files that don't exist (then uses the MRD
   archives). Each probe was a stat plus an fopen on the SD card, about 24 s in
   total. Listings of the game dir are kept; save-dir listings are dropped on
   any write, delete or rename.
4. **Display**: compose at most 30 fps on 3DS (`COMPOSE_MS`); fast path in
   `draw_region` (no per-pixel bounds checks).

Not done yet: real-hardware numbers (Azahar's CPU timing is approximate). The
compose itself (~8% of wall) could be made incremental if hardware needs it.

**Big dialogs** (New Game ~350×370, Game Over): while one is open, the top
screen shows it scaled down with a frame around the part on the bottom screen
(`draw_dialog_overview`). The circle pad / D-pad scroll it.

**SD card**: `python tools/prepare_sd.py E:\` (or no argument for
`run/sd_hw`) writes `3ds/evolution/evolution.3dsx`, `fonts.bin` and `game/` (a
copy of C:\Games\Evolution without MOVIES, the backup folder, manuals, help
and .evo saves; ~150 MB). Launch from the Homebrew Launcher.

## 10. First real-hardware run (2026-12-06): crash on A before a game exists
- log: `FATAL: divide by zero at 0042BFB7`, ~0.3 s after the main-menu timer started. A (= command 32790, F3)
  pressed before the main menu dialog was up reached CMainFrame's F3 handler 0x412740 -> 0x411DD0, which
  builds the info window from `[0x501ABC] + 0x98` with no document (NULL + 0x98); its OnInitDialog
  (0x42BB20 -> 0x42BF70) then divides by the hash size of that bogus map. The PC game never sends the command
  then: its menu/accelerator is grayed by UPDATE_COMMAND_UI. Not a hardware difference - reproduced on PC
  with `EVO_LAYOUT=3ds EVO_INPUT="530:btn:1;560:btn:1;600:btn:1"`.
- fix (rt/w_layout.c `game_running()`: [0x501AB8] world and [0x501ABC] document both set): buttons other than
  SELECT send no game commands without a game; the Cheats dialog neither opens nor acts. SELECT menus are
  fine (WM_INITMENUPOPUP lets the game gray items). Azahar run/emu12 (early A presses + at_info) OK.
- tools/prepare_sd.py now compares small files (3dsx, fonts) byte for byte, not only by size.
- PC test aid: `EVO_DIRTY_ARENA=<hex byte>` fills guest memory before loading (simulates unzeroed RAM).
- Homebrew Launcher metadata: the 3dsx had no embedded SMDH (header 32) until `_3DSXFLAGS += --smdh=...` was
  added to port3ds/Makefile; now title/description/author "Tamamo-no-Bae" and the icon show. Icon =
  port3ds/icon.png, the game's green "e" (EvolutionContinue.exe icon group 101, 32x32 16-colour, glyph cropped
  and scaled to 48x48; source .ico files in port3ds/icon/).

## 11. Second hardware report (2026-12-06 night)
1. **No sound.** Music is CD audio: MCI `play cdaudio from N to N+1` now streams `MUSIC\Track N-1.wav` (IMA ADPCM
   22050 Hz, w_dd.c `music_*`, mixed with DirectSound; `status cdaudio mode` answers playing/stopped). 3DS: the ndsp
   channel mix is now set explicitly (front L/R 1.0) - never exercised before, Azahar had no dspfirm (a copy of the
   user's dspfirm.cdc is now in tools/azahar/.../sdmc/3ds/). Log lines `audio: mixer started`, `audio: DSP ready`,
   `audio: first sound output`. PC: `EVO_NOMUSIC` skips the music.
2. **Radio buttons kept both dots.** radio_group_uncheck tested `builtin == 1`; Button became builtin 2 (group-box
   hit-test). Now matched by class name.
3. **Black map with Historical Earth** (not hardware-specific). Two bugs:
   - MFC DDX_Radio walks a group with GetWindow(GW_HWNDNEXT). Windows adds child controls at the BOTTOM of the
     z-order (creation order); our sibling list is newest-first. GetWindow/GetTopWindow now report creation order
     for non-layered children (w_wnd.c). Before, the New Game dialog's World/Game/Disasters choices could be read
     wrong (Historical Earth -> world type -1 -> no world.wor).
   - The events-file loader (0x4AE630) checks FILE._flag & _IOEOF (0x10) itself after a final fgetc; our guest FILE
     never updated _flag -> error 4 -> loader failure path -> no initial ticks/world update -> empty world.
     crt.c `file_sync` mirrors feof/ferror into _flag after every stdio call.
4. **On-screen command buttons** Move/Stay/Attack/Clear bottom-right of the bottom screen over the map
   (w_layout.c `draw_cmd_buttons`, `layout_touch_intercept`); disabled commands (w_menu.c `menu_cmd_enabled`, via
   WM_INITMENUPOPUP, refreshed every 0.5 s in `layout_idle`) are greyed and ignored.
   Physical buttons freed for windows: A Evolution Info, X Find, Y Tree of Life, L+A Species Information,
   L+X Creature List, L+Y Bestiary, L+B Living World (L is a modifier: B_LMOD 4096); the same button again or B
   goes back. B in a dialog clicks its Close/Cancel button (owner-drawn, not IDCANCEL).
- Found on the way: DestroyWindow re-entry (a WM_DESTROY handler destroying its window again) recursed until the
  guest stack was gone - "All Species Extinct" crashed. wnd_destroy now ignores nested calls (Wnd.destroying).
- "Updating the World" (MDI child, every 4 MY) was treated as an info window and pushed the map off the bottom
  screen; now K_PROGRESS, shown on the top screen.
- Not fixed: the port computes x87 at double precision; the game runs the FPU at single precision (difftest shows
  x86 results with float-precision low words). Results agree to ~7 digits so far.
- Historical Earth's first event builds the continents: 2.2 s on PC, much longer on an Old 3DS (black map until done).

### Differential testing (PC only): tools/difftest.py
`EVO_SNAP="addr:n"` (rt/fntrace.c) dumps guest memory + registers at the n-th entry of a function and after it
returns, and records every host call (HOSTFN wrapper on PC: sequence, result, esp change). difftest.py replays the
ORIGINAL x86 in Unicorn from the snapshot, returns the recorded host results in order (allocations,
memset/memcpy), runs x87 math (_ftol, sin, cos, fmod, acos, ...) and qsort as real x86 stubs, and diffs the memory
the x86 run wrote. `EVO_TRACEFN="a,b"` logs function entries. Needs Python unicorn + keystone.

## 12. Third hardware report (2026-12-07)
1. **Creatures could not be selected.** The map view has no click handlers: the game selects through
   WM_PARENTNOTIFY(WM_LBUTTONDOWN) sent to the map frame (handlers 0x438090 / 0x440F60). post_mouse now sends
   WM_PARENTNOTIFY up the parent chain on button-down (not with WS_EX_NOPARENTNOTIFY), as Windows does.
2. **Cheats hidden.** SELECT > Cheats... only after L+R with the Bestiary on the bottom screen (session only;
   `layout_cheats_unlocked`, notice in the status strip). L is a modifier for A/B/X/Y/R (B_LMOD).
3. **Close in Evolution Information did nothing.** The handler destroys the inner dialog; the MDI frame closes
   on WM_PARENTNOTIFY(WM_DESTROY), which wnd_destroy never sent. Now sent up the chain before WM_DESTROY.
4. **Movie crash / disasters at the start.** Disaster notice (dialog 302) Play Movie: SmackOpen fails and the
   game skips it - no crash on PC or Azahar. Found: with junk-filled guest memory (PC EVO_DIRTY_ARENA) the game
   breaks (black map); Windows zero-fills fresh memory, real 3DS memory may hold leftovers (Azahar zeroes it).
   plat_arena_alloc now memsets the 24 MB arena on 3DS. Likely cause of both; needs a hardware retest.
5. **No creature sounds.** Sounds are WAV resources in Sfx.mrd read with mmioOpen(NULL, {fccIOProc 'MEM ',
   pchBuffer, cchBuffer}); our mmio only knew files (the `open  [rb]` with an empty name). w_mm.c now has memory
   mmio files (mm_rd/mm_size).
6. **Crash on quit** (Luma dump 11, 2026-12-06 20:36): data abort in libctru hidScanInput after hidExit - a guest
   thread called exit() while the main loop polled input. On 3DS rt_exit now asks the main loop to exit
   (plat_request_exit) and parks the guest thread.
- PC test aids: EVO_SEED (fixed srand for repeatable worlds), input `btn:<0x10000+command id>` posts a menu
  command, EVO_TRACEWIN="from,to" (functions entered in a time window), verbose logs for FindResourceA, DirectSound
  plays and captured mouse input.
- Follow-up 2026-12-07: Luma dump 11 = the Play Movie report (guest exit() -> libctru shutdown while the main loop
  polled input). With SmackOpen failing, Play Movie creates no window; on PC/Azahar the game continues. Why the
  game quit on hardware is not known (leftover memory is the main suspect). Logs now record every top-level
  dialog with the world year, `guest exit()` / `PostQuitMessage` callers with backtraces and "guest main
  returned"; the previous 3DS log is kept as log_prev.txt.
- Disaster frequency: PC, Historical Earth + Historical Disasters, 5 min (~12 MY): no disaster. Disasters are
  posted as message 0x7ED (handler 0x416C40 -> dialog 302) from the game's message dispatch (0x4CB970, 0x4D02A0).

## 13. Fourth hardware report (2026-12-07 night)
- **Console crash after the 3rd disaster** (Luma dump 12, data abort in g_malloc: a free-list link pointed into
  .text, 0xCC padding). Reproduced on PC with `EVO_HEAPCHECK=ms` (rt/fntrace.c heap walk after host calls,
  last-calls ring, allocation sites) and disaster cheat + Play Movie: heap damage right after Play Movie,
  none with Resume. The game's movie code corrupts memory when the movie cannot be opened. MOVIE buttons
  (disaster notice, Game Over) are created hidden (w_ctl.c dlg_create).
- **Creature sounds**: 1) memory mmio files must expose the memory as the I/O buffer (mmioGetInfo pchNext);
  the game copied zeros. 2) DuplicateSoundBuffer shares data (refcount) like DirectSound. 3) the 16.16 play
  position is 64-bit (32-bit wrapped after 65536 frames: the 8.5 s ambient loop restarted after 1.5 s).
  mmio frees only buffers it allocated (own_buf).
- **Guest heap quarantine** (core.c): freed blocks stay reserved and intact until 2 MB / 8192 later frees;
  double frees of quarantined blocks are ignored (logged). Mimics SmartHeap's tolerance of use-after-free.
- **Progress dialog freed while referenced** (3DS/Azahar only, every world update): frame+0xF0 kept a freed
  dialog; the next update's CDialog::Create used it (FATAL indirect transfer at ~250 s in Azahar). g_free
  clears frame+0xF0 when that object is freed (logged with backtrace: freed via 0x40815B from MFC).
- **Tile box** on the top screen over Creature Command's button row: the map's hover text (status pane 0,
  "Swamp, 40°C (26m above sea level)") after a touch; follows the selected creature (cyan selection brackets
  in the map view -> synthetic mouse move every 0.5 s while the stylus is up); a tap elsewhere shows that tile.
- Disasters: Azahar 5 min default game: none. HW log (3 in ~4 MY) unexplained; logs now carry the year.
- PC aids: EVO_WATCHFREE=hex (malloc/free of one block), EVO_HEAPCHECK, verbose dsound create/lock/play/stop.

## 14. Movies (2026-12-07 night)
- rt/smacker.c: own Smacker 2/4 decoder (from the format as documented by FFmpeg/libsmacker): Huffman
  big trees with the 3-entry recency cache, 4x4 block types mono/full/skip/fill, palette deltas,
  packed DPCM audio (16-bit stereo 22050 Hz in all Evolution movies). PC check: comet_S_15 decodes all 542
  frames and 36.1 s of audio.
- SMACKW32 host functions (w_mm.c): SmackOpen/Close/DoFrame/NextFrame/ToBuffer/ToBufferRect/Wait/
  SoundUseDirectSound with a guest struct in RAD's layout (Width +4, Height +8, Frames +0xC, Palette +0x6C,
  FrameNum +0x374, LastRect +0x380). Audio goes to the mixer (w_dd.c movie_audio_*). The 3DS shows the frame
  in full colour on the bottom screen (plat_movie_frame overlay); SmackToBuffer gives the game palette-mapped
  pixels. B skips (game polls GetAsyncKeyState(VK_ESCAPE)).
- The movie object checks <CD>\Evolution\Movies\intro_30.smk for "SMK2" before setting its frame rate
  ([obj+0x4C] = 15 if CDROM_SPEED == "2x", else 30); the install has no intro, so the field was garbage
  (comet_S_6388085.smk). MSVCRT fopen of movies\intro_* falls back to Basalt_15/30. On the 3DS
  RegQueryValueEx(CDROM_SPEED) answers "2x" -> 15 fps movies; prepare_sd/run_emu copy only MOVIES\*_15.smk.
- During a movie primary-surface blits are dropped (they wrote black into the windows below); SmackClose
  invalidates all windows.
- The game stays paused after a movie unless: (1) SW_RESTORE/SW_SHOWNORMAL activate the window (main frame
  restored after the movie), and (2) waits on invalid handles fail (WAIT_FAILED) with a 1 ms yield: the
  music thread restarted after the movie waits on a not-yet-created event (CMultiLock copied handle 0) and
  loops - on Windows that burns a core, here it starved the world thread (clock stopped).
- MOVIE buttons are visible again (the heap damage came from the failed-open path, which no longer runs).
- Historical disasters: dates are in the game; a disaster near 359 MYA is history (Late Devonian/Hangenberg).
- Intro (2026-12-07): the user keeps INTRO_15/30.SMK in MOVIES\bc (on Windows the intro changed the
  resolution). SmackOpen of movies\intro_N.smk falls back to MOVIES\bc\INTRO_N.SMK; prepare_sd/run_emu copy
  bc\INTRO_15.SMK. A or B skips any movie on the 3DS; A/B presses are not passed to the game while a movie
  shows (no click on the New Game dialog behind the intro). Autotest step `skip` = skip button for 300 ms.
- 2026-12-08: intro on the SD card lives in MOVIES with the others (prepare_sd copies MOVIES\bc\INTRO_15.SMK
  there and removes an old MOVIES\bc). Black intro on hardware: the 3DS main loop only redrew after the first
  desktop frame (fb_have); the intro plays before it -> also redraw while a movie shows (Azahar screenshots
  read the buffers, so they looked fine). View/Command/... outside a game crashed (null call from the View
  handler 0x412500): the SELECT menu now keeps the bar's greyed top-level popups greyed.

## 15. Cute30 black screen = recompiler flag bug (2026-12-08)
- Hardware: loading Cute30 left every window black; log.txt had thousands of `g_free: bad pointer 006C86B0`
  (the SD log writes stalled the UI; that message is now rate-limited).
- Cause: `CString::Format("%.0f")` (game 0x437D3E) called GetBuffer(0) on the empty string, so vsprintf wrote
  into MFC's shared nil buffer (0x6C86B0): `_afxDataNil` became 0x6C8600 and every empty CString release then
  freed 0x6C86B0. GetBuffer got 0 because FormatV's `cmp eax, edi; jl` at 0x601F55 used garbage flags.
- Generator bug (tools/rec.py emit_flags): a materialisation block without temps was emitted as
  `{ uint32_t _a = _a, _b = _b, _r = _r, ... }` when the producer's own values were named _a/_b/_r - C reads
  the new, uninitialised variables. 378 sites in the whole program. Block locals are now _fa/_fb/_fr/_fc.
  Any odd behaviour seen before 2026-12-08 (e.g. disaster frequency) may come from this and should be
  rechecked on the new build.
- Debug aid: EVO_TRACENIL=1 (needs another fntrace switch such as EVO_WATCHMEM to be active) logs the MFC
  calls inside CString::Format calls 27-29 with the string data header.

## 16. Fifth hardware report: slow Cute30, console crash on quit (2026-12-08)
- **Console crash on quit** (Luma dump 14, `ndspFinalize` faulting on its own stack; dump 13 the same in a
  guest thread): `exit()` did not wait for the audio thread, and libctru's `__libctru_exit` unmaps both
  heaps before `svcExitProcess` while detached threads still run. Now the main loop waits (max 2 s) for the
  audio thread's `ndspExit`, and plat_3ds.c overrides the weak `__libctru_exit`: without a loader return
  address it calls `svcExitProcess` with the heaps still mapped (the kernel stops all threads first).
- **No screen updates while busy**: the GIL had no time slicing, so a long world step or load kept the GUI
  thread from painting for seconds. The main loop now sets `g_preempt` when a thread has held the GIL for
  20 ms with others waiting; the thread yields at its next host call made straight from guest code
  (HOSTFN wrapper, `host_depth == 0`). A check in ENTER instead cost 1.8 MB of code (+130 KB this way).
- **Busy box**: when the GUI thread has not pumped messages for 0.8 s (`wnd_gui_pump_ms`) the bottom screen
  shows LOADING / SAVING / PLEASE WAIT (built-in 5x7 font). The file dialog recomposes the screen at once
  after OK so it no longer stays visible during the load. Azahar screenshots draw the bottom screen
  through the same code (movie, busy box).
- **D-pad** always scrolls the map (32900-32903, verified); a window on the bottom screen goes back to the map
  first; the circle pad scrolls windows; dialogs keep the D-pad. Hold repeat starts after 15 frames.
- Performance: Azahar old-3DS runs Cute30 at about half PC pace with the guest ~50% busy, so real hardware
  (cache misses on 10 MB of generated code) is likely saturated. Hot: SmartHeap alloc/free host calls
  (0x449200/06, 6.6%), MFC IsIdleMessage (UI pump, 7%), qsort comparator 0x480350 (4.4%), 0x4841D0 (7.6%).
  A hardware profile (`500:prof` in autotest.txt, report on START+SELECT) is the next step if still slow.
- Autotest: `char:N` step on the 3DS. run/at_cute30c.txt loads Cute30 (tap the list entry at 160,81:
  tapping the name field opens the system keyboard, which waits forever in Azahar).

## 17. First hardware profile (2026-12-09)
- run/hw_log_1208_prof.txt: real Old 3DS, Cute30. Quit via START+SELECT was clean (no dump): §16 exit fix works.
  World pace 0.2 MY per minute (PC 0.4 per 10 s: 12x slower; Azahar ~2x slower than PC). Guest busy 83%.
  Load took 20 s.
- **qsort was quadratic**: the host qsort (crt.c) used a two-way Lomuto partition; 0x480380 (runs at load)
  sorts ~4,600 entries by a one-byte key -> 4 million guest comparator calls (0x480350). Now three-way
  partition + memcpy swaps: 10k calls. PC load 157 -> 78 ms, Azahar 11 s -> 3.9 s.
- **MRD resources**: read lazily on first FindResource; each read did fopen/fseek/fread/fclose on the SD.
  The archive now stays open (LazyMod.fp). FindResourceA also has a lookup cache (k32.c frc). Azahar: load
  2.8 s, idle 50.9% -> 53.4%.
- Profiler now also reports samples by host function (CPU.host_sym set by the 3DS HOSTFN wrapper, cleared
  in guest_call) and the MRD read count. Remaining Azahar host cost: PeekMessage/GetMessage (= compose at
  30 fps, ~9%), SmartHeap alloc (2%).
- PC: EVO_CALLERS="addr,..." counts entries by return address (logged at the quit timer).

## 18. Out of memory on Cute30, background globe, startup indexing (2026-12-09)
- **Hardware crash** (run/hw_log_1209_oom.txt): after ~50 s of play, scrolling near the map edge,
  `CreateSurface 640x769: out of guest memory` -> unhandled `VXOutOfMemoryException`. The guest heap
  (24 MB arena minus 7 MB images) was full at 16.3 MB. Not a leak: Cute30 sits at 10-12 MB right after
  loading (Azahar runs, peaks up to 15 MB). The console log shows 37.4 MB free before the arena is
  reserved, so the arena is now **32 MB** (rt.h ARENA_SIZE; ~4.6 MB stays free). The 5-second profiler
  line now prints `heap N KB (peak, top)` to watch growth on hardware.
- **Background globe**: the MDI client paints the 640x480 "Evolution" picture centered on the
  400x660 two-screen desktop (BitBlt from 0x43AE1D), so it straddled the screen gap and the 320-wide
  bottom view cut it. In the 3DS layout that one BitBlt is drawn at half size on the bottom screen,
  24 px lower (the globe touches the picture's top edge; its bottom 48 rows are empty) - w_gdi.c.
- **Startup**: indexing the 8 resource archives took ~11 s on hardware (2 s -> 13.6 s in the log):
  the directory walk did a seek + tiny fread per entry, refilling the stdio buffer every time. Now it
  reads through a 64 KB window (core.c lw_read): Azahar 3.8 s -> 0.5 s.
- **Compose**: only the visible desktop areas (top screen + bottom view) are cleared and composed when no
  dialog is open (a dialog's overview thumbnail needs the rows below the view). Azahar Cute30:
  compose 9.0% -> 7.8% of wall.
- Not done: moving the presenter/audio to core 1 - on the old 3DS a core-1 thread powered the console
  off in the WC2 port. The sample profiler attributes time to the last *entered* function (c->cur is
  not restored on return), so small leaf functions (0x6033B2 CString::CopyBeforeWrite) stand in for
  their callers; a caller-aware sampler is the next step for guest hot spots.

## 19. Seventh hardware report (2026-12-09b)
- HW log (run/hw_log_1209b.txt): archive indexing 11 s -> 0.5 s; guest heap peak 15.4 MB in the
  32 MB arena (no OOM). User: "performance improved a little, still somewhat sluggish".
- **Pale border**: the MDI client's sunken edge (WS_EX_CLIENTEDGE, 2 px) framed the top screen and the
  bottom screen's left side. layout_update clears 0x200 on the MDI client once (SWP_FRAMECHANGED).
- **Tile box with no creature selected**: Creature Command's Static controls have no text (the game
  paints them), and the old "selection changed" test (brackets moved > 48 px) also fired when the
  creature walked or the map scrolled. Now: selection = FNV hash of CC's name line (control 1035) in
  its layer surface; a tap processed with no brackets on screen turns following off.
- **Clade window** (Tree of Life > Clade 0, 32802; client 376x266): info windows wider than the bottom
  screen are drawn scaled to 320 wide (compose_layer, darkest-of-2x2 so dark text survives) and
  touches are mapped back (layout_touch_to_desktop, layout_scale_of).
- Tree view: a tap on the +/- box expanded only items that already had children; items with
  cChildren=1 (filled on TVN_ITEMEXPANDING, the clade tree) now expand too (w_lv.c).
- **World update kicked info windows off the bottom screen**: "Updating the World" is created untitled
  (taken for an info window, made bottom_info), then titled -> layout dropped it and fell back to the
  map. Now the previous info window (prev_info) comes back.
- **Draw skip**: plat_present compares the new desktop per screen (top rows / rest) and bumps
  top_ver/bot_ver; draw_screens converts a screen only if the framebuffer being drawn (tracked per
  buffer pointer, double buffered) shows an older version/pan/busy state, and flushes only that one.
- Test scripts: run/at_clade3.txt (clade tree expand), run/at_follow.txt (tile tap), run/at_logo.txt.
- **Globe centred** (2026-12-09d): the earlier placement used the DC's offset inside the main frame's
  surface, which starts ~44 px above the desktop (hidden caption + menu bar), so the picture sat 44 px
  high and the globe's bottom was cut flat. Now placed from the MDI client's desktop origin; measured at
  half size the globe spans x 43-264 / y 39-222 of the picture -> drawn 6 px right, 10 px up: centre
  (160.5, 120.5) on the bottom screen, round top and bottom.

## 20. Black map after loading, crash on the second load (2026-12-09e)
- HW log run/hw_log_1209c.txt: second load -> `FATAL: out of guest stack space` in timeSetEvent.
  Each multimedia timer gets a guest thread (0x41000 bytes of the 3.9 MB stack area); its stack was
  never released (timer thread never set exited = 2), and thread_new's reuse test required
  `size >= request + 0x1000`, which equal-sized stacks never met - no stack was ever reused. A load
  starts 4-5 timers. Fixed both (w_mm.c, core.c); the fatal message now counts live threads.
- Black bottom screen after a load until the D-pad: the game shows an untitled 240x133 MDI child
  after loading (taken for an info window -> bottom_info) and then hides it. bottom_info now counts as
  gone when hidden too (back to the previous info window or the map).
- Test: run/at_reload.txt (5 loads in a row via Close Game > Close Right Away): no crash, map shown
  after each load, heap 9.2 MB.

## 21. Release (2026-12-09)
- `python tools/make_release.py [date]` -> release/Evolution_3DS_<date>.zip (refuses an existing name).
  Contents: 3ds/evolution/{evolution.3dsx, fonts.bin}; PC/EvolutionFix12.zip; PC/EvolutionContinue12.zip
  rebuilt by Evolution-1997-fix/mod/make_mod_package.py from C:\Games\Evolution (checked to yield exe SHA1
  1AD18921..., the one gen/ comes from - the older EvolutionContinue12.zip in Evolution-1997-fix gives
  C60511EA, pre cheat-menu change); PC/Evolution3DS_SD_INSTALL.cmd + .ps1 (tools/release/): checks SHA1 of
  EvolutionContinue.exe/MFC42.DLL/MSVCIRT.DLL, copies the game data like prepare_sd.py (15 fps movies; a
  movie in a MOVIES subfolder only if MOVIES lacks it, e.g. this PC's MOVIES\bc\INTRO_15.SMK), saves not yet
  on the card. README from tools/release/README.txt. No game files in the zip.
- Release 2026-12-09: Evolution_3DS_2026-12-09.zip (4.2 MB); installer tested on a scratch target (wrong
  folder refused; file set = the working HW SD card; second run copies nothing).

## 22. Public repo + Universal-DB packaging (2026-12-22)

- Repo github.com/Tamamo-no-Bae/Evolution-3DS, working copy `Claude_Work/Evolution-3DS` (sources copied from here;
  `gen/`, `orig/` and all game files stay out). The 3dsx holds the converted code and needs the player's own game
  files to run.
- `fonts.bin` is no longer distributed: `tools/release/MakeFonts.cs` (compiled by the SD installer) makes it from the
  player's Windows. MS Sans Serif is identical to mkfonts.py's; Arial is drawn by GDI (true Windows metrics).
- Icon: the game's "e" (user decision; v1.0.0 briefly had an own drawing). Banner docs/img/banner.png = Evolution.dll bitmap 131.
- Missing game files: message on the bottom screen. `plat_fatal` from the main thread used to hang on a black screen
  (it waited for the main thread to show the message).
- Universal-DB rules: no copyrighted content in the app, real-hardware test, LLM use must be declared ("yes": commits
  carry a Claude co-author), and issue/PR text must be written by a person.

## 23. Info window lost after B (HW report 2026-12-30)

A opened Evolution Information, B went back to the map, and then neither A nor the Info menu brought it back. When the
window exists the game (0x411FAD) only calls ShowWindow + BringWindowToTop on its frame. Windows activates an MDI child
on that (WM_CHILDACTIVATE); our BringWindowToTop only changed the z-order, so the layout left it parked off screen.
All info windows (species, creature list, bestiary, tree of life, living world) had it. Fixed in `H_USER32_BringWindowToTop`.
Tests: PC `EVO_LAYOUT=3ds` runs over all window buttons, Azahar `run/at_reopen.txt`.
