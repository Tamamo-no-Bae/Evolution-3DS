Evolution: The Game of Intelligent Life - Nintendo 3DS port  (build @DATE@)
=========================================================================

Evolution (Crossover Technologies / Discovery Multimedia, 1997) running on the Nintendo 3DS
as homebrew. The game's Windows program was recompiled to run natively on the console, with
its own Windows layer; the game's data files are your own and are read from the SD card.
This is the modded game (EvolutionContinue: play on after Game Over, climate cycles, the
world ends at 2147 MY) on the 1.2 patch.

Works on Old and New 3DS (made for the Old 3DS). Needs custom firmware with the Homebrew
Launcher (e.g. Luma3DS).

THIS PACKAGE CONTAINS NO GAME FILES. You need your own copy of Evolution (CD or GOG).


Contents
--------
  3ds\evolution\evolution.3dsx         the 3DS program
  PC\EvolutionFix12.zip                PC: 1.2 patch + fix for modern Windows (step 1)
  PC\EvolutionContinue12.zip           PC: the EvolutionContinue mod (step 2)
  PC\Evolution3DS_SD_INSTALL.cmd       PC: copies your game files to the SD card (step 3)
  PC\Evolution3DS_SD.ps1, MakeFonts.cs (used by the .cmd)


Install
-------
1. Patch your PC copy of the game to 1.2: unpack PC\EvolutionFix12.zip into the game folder
   and run EvolutionFix12_INSTALL.cmd (see EvolutionFix12_README.txt). Skip if done already.
2. Install the mod: unpack PC\EvolutionContinue12.zip into the game folder and run
   EvolutionContinue12_INSTALL.cmd. If you installed an earlier EvolutionContinue12, install
   this one over it: the 3DS build needs this exact version.
3. Put the SD card in the PC and run PC\Evolution3DS_SD_INSTALL.cmd. It asks for the game
   folder and the SD card, checks that the game files are the right version, and copies to
   the card:
     - evolution.3dsx (not if Universal-Updater already
       put it at 3ds\evolution.3dsx)                    -> 3ds\evolution\
     - fonts.bin: the two Windows fonts the game's
       dialogs use, converted from your own Windows     -> 3ds\evolution\
     - the game's data (no PDFs/help, 15 fps movies)    -> 3ds\evolution\game\   (~240 MB)
     - your saves (*.evo) that are not on the card yet  -> 3ds\evolution\
   Running it again only copies what changed. It never changes the game folder.
4. Sound: the 3DS needs its DSP firmware dump at sd:\3ds\dspfirm.cdc (run "DSP1" once on
   the console if you have never done it). Without it the game runs silent.
   Music: the game plays its CD audio from game\MUSIC\Track N.wav when present.
5. On the 3DS: Homebrew Launcher -> Evolution.


Screens and controls
--------------------
Top screen: the Globe, Creature Command, a status line and the controls list.
Bottom screen (touch): the map, or the window you opened (info windows, dialogs).
Touch = left mouse button. Hold L while touching = right mouse button.

  D-pad            move the map view (from an info window: back to the map)
  Circle pad       scroll the window on the bottom screen when it is bigger than the screen
  A                Evolution information (F3)        L+A   Species information
  X                Find                              L+X   Creature list
  Y                Tree of Life                      L+Y   Bestiary
  B                back to the map / Cancel          L+B   Living world
  L / R            zoom out / in
  SELECT           the game's menu bar as a list (File, View, Info, World, ...)
  START            pause
  START + SELECT   quit
  In dialogs: A = OK, B = Cancel, D-pad scrolls a dialog that is bigger than the screen.

Touching the map shows the tile's terrain, temperature and height on the top screen; with a
creature selected the box follows that creature until you touch another tile.
Windows wider than the bottom screen (the Tree of Life clade view) are shown slightly scaled
down. Cheats: with the Bestiary on the bottom screen press L+R; SELECT then lists "Cheats...".


Files on the SD card
--------------------
  3ds\evolution\           saves (*.evo), registry.dat (game settings), log.txt (last run;
                           log_prev.txt = the run before). Please include log.txt with any
                           bug report.
  3ds\evolution\game\      the game data copied in step 3


Notes
-----
- Big worlds load slowly on an Old 3DS (Cute30-sized saves: about 20 s), and the world runs
  slower than on a PC. A New 3DS is faster.
- Delete 3ds\evolution\autotest.txt if it exists: it is for scripted test runs.
- The PC game keeps working as before; the 3DS build only reads copies of its files.
