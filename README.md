<img src="docs/img/banner.png" width="480" alt="Evolution">

# Evolution 3DS

A Nintendo 3DS homebrew port of **Evolution: The Game of Intelligent Life** (Crossover Technologies /
Discovery Multimedia, 1997). Guide your species from the first land animals to intelligent life, on a world whose
continents and climate keep changing.

**You need your own copy of the PC game**. The program reads the game's files from the SD card and does
not run without them.

<img src="docs/img/map.png" width="270"> <img src="docs/img/evolution_info.png" width="270"> <img src="docs/img/tree_of_life.png" width="270">

- The whole game: all scenarios, random and historical worlds, saves, sound, music and movies
- Two-screen layout: globe, Creature Command and tile information on top; map and windows on the touch screen
- Includes the EvolutionContinue mod: play on after Game Over, climate cycles, the world ends at 2147 MY
- PC saves (`.evo`) work

It runs on Old and New 3DS with custom firmware and was tested on a real Old 3DS.

## Install

Download from [Releases](https://github.com/Tamamo-no-Bae/Evolution-3DS/releases). `Evolution_3DS_<date>.zip` has
everything. If you installed `evolution.3dsx` through Universal-Updater, you still need the zip's `PC` folder once.

1. Patch your PC copy of the game: unpack `PC\EvolutionFix12.zip` into the game folder and run
   `EvolutionFix12_INSTALL.cmd`, then do the same with `PC\EvolutionContinue12.zip`
   (`EvolutionContinue12_INSTALL.cmd`).
2. Put the SD card in the PC and run `PC\Evolution3DS_SD_INSTALL.cmd`. It checks the game's version and copies its
   files (about 240 MB) and your saves to `3ds/evolution/` on the card. It only reads the game folder.
3. For sound, the console needs its DSP firmware dump at `sd:/3ds/dspfirm.cdc` (run DSP1 once).
4. Start Evolution from the Homebrew Launcher.

## Controls

| Button | Action | With L held |
|---|---|---|
| Touch | left click | right click |
| D-pad | move the map | |
| Circle Pad | scroll a large window | |
| A | Evolution information | Species information |
| X | Find | Creature list |
| Y | Tree of Life | Bestiary |
| B | back to the map / Cancel | Living world |
| L / R | zoom out / in | |
| SELECT | the game's menus | |
| START | pause | |
| START + SELECT | quit | |

Big worlds load slowly on an Old 3DS (about 20 seconds). For bug reports, please open an issue and attach
`sd:/3ds/evolution/log.txt`.

## How it works

The game is a 32-bit Windows program. `tools/gen.py` translates its machine code (and the MFC library it uses) into C,
which is compiled for the 3DS. `rt/` is a from-scratch replacement for the parts of Windows the game needs: windows,
dialogs and controls, GDI, DirectDraw, DirectSound, files, threads, C++ exceptions and Smacker video.
[docs/FINDINGS.md](docs/FINDINGS.md) has the details.

## Building

This repository contains no game files and no translated game code; that is made from your own copy.
You need Windows, devkitPro with 3DS support in `C:\devkitPro`, and Python 3 with
`pip install capstone pefile pillow ziglang`.

1. Patch the game as in Install step 1, then copy `EvolutionContinue.exe`, `MFC42.DLL` and `MSVCIRT.DLL` into `orig/`.
2. `python tools/gen.py orig gen`
3. `sh tools/build_3ds.sh` (in Git Bash) makes `port3ds/evolution.3dsx`. `tools/build_pc.sh` builds a PC version for
   debugging; it needs `fonts.bin` from `tools/mkfonts.py`.

## Credits and licence

This port was written with an AI assistant (Claude): most of the code and the documentation.

The source code in this repository is under the [MIT licence](LICENSE). Evolution and its code, art (including the icon and logo shown here), sound and data
belong to their rights holders and are not covered by it. This is an unofficial fan project.
Built with [devkitPro](https://devkitpro.org) and libctru.
