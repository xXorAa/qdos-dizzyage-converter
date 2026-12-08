# DizzyAGE on QDOS

## Run Dizzy Below The Ocean on QDOS

Build the QDOS game from the supplied game ZIP.

```sh
make -C QDOS dizzy_below_qdos.zip
```

Extract the bundle with a QDOS-aware unzip utility, then run this command.
The game uses the QL mode 8 framebuffer and has been tested on
sQLux with Minerva and 4 MiB of RAM.

```basic
EW win1_dizzyage; "win1_dizzy_pakfile"
```

Press Enter at the title screen to start. Use Left/Right or Z/X to walk,
Space or Up to jump, and Enter to interact, select an inventory item, or
advance a message. Use Esc for the game menu and Q to quit. Save slots are
written to the device the PAK was opened from as `save1_gam` through
`save3_gam`.

The executable opens the original PAK v2 archive directly on QDOS. It reads
the map and GS scripts at startup. It decompresses and converts numbered
24-bit or 32-bit TGA tiles on first use and caches them in RAM. The Linux
converter pre-decodes PNG tiles into the graphics cache. Protected archive
members are unsupported.

The QDOS port runs the supplied title and game menus, room and player
handlers, HUD, and item interactions. Dialogs use each PAK's original Dizzy border tiles, font, colors and
scripted placement, rendered in QL mode 8. The QDOS text panel remains
available for runtime errors and packs without a usable dialog font.
Music, sound effects, and exact Windows rendering are outside the current
implementation. The runtime implements the GS operations and native APIs
needed by the tested game paths, with additional Windows built-ins and
dynamic compilation still unavailable.

## Boot a WIN image in sQLux

From the source root, extract the PAK, build the bootable image, and launch
sQLux.

```sh
unzip -p DizzyBelowTheOcean.zip dizzy.pak > QDOS/dizzy_pakfile
QDOS/dizzy-qdos-build QDOS/dizzy_pakfile -o QDOS/dizzy_below_qdos.win
sqlux --ramsize 4096 --device "win1,$PWD/QDOS/dizzy_below_qdos.win,qdos-native" --boot_device win1
```

Use Minerva with Toolkit II loaded for the `LRESPR` and `EW` commands.
`BOOT` loads the QJump Pointer Environment (`ptr_gen`, `wman`, `hot_rext`)
from WIN1 before launching the keyboard-controlled game. Pass `--ptr-dir DIR`
to the converter to supply another set of Pointer Environment binaries.

## Boot the game collection

If you have an existing `dizzy_collection.win` image, mount it as WIN1
with the same Minerva and Toolkit II settings. Use Up and Down to
choose a game and Enter to launch it. You can also press `1` for Below The
Ocean, `2` for Underground, or `3` for Dizzy 3.5. Press Q in a game to return
to the launcher. Press `0` or Escape to leave the launcher.

The three original PAKs share one executable. Saves in the collection use
`ocean_`, `under_`, and `magic_` filename prefixes. The standalone images
still use their original save filenames. The Forgotten Souls ZIP contains a
Windows executable and supplies no standalone PAK for this collection.

The converter uses a host C compiler and zlib to generate a `_cache` file
alongside each original PAK. It stores converted tiles, pre-rendered static
room backgrounds and collision maps, and the draw order for animated
scenery. It also stores Mode 8 words for rooms with synchronised animated
scenery and Mode 8 masks for small sprites. The runtime checks that the cache belongs to the mounted PAK.
Removing the cache file restores direct loading from the original PAK.
Caches built before opaque tile rendering was supported are rebuilt by the
generator. The runtime reads the original PAK if an older cache is present.

## Convert a PAK on Linux

From the repository root, run:

```sh
QDOS/dizzy-qdos-build /path/to/dizzy.pak -o my_game.win
```

The Bash converter runs from the QDOS source checkout. It uses Make,
a host C compiler, zlib and libpng development headers, plus
`qdos-gcc`, `qlzip` and `qxltool` on PATH.
It builds a self-contained WIN image for WIN1 with a 68000 executable,
a BOOT program, the original PAK, and caches for graphics and compiled
GS code. The Linux compiler emits native 68000 blocks for straight-line
integer expressions. On 68000 and 68008 systems, the QDOS runtime also
links each executed GS function to native instruction entries on first
use, including functions loaded from the original PAK scripts. Dynamic
operations such as strings, tables, calls and yields use shared 68000
runtime routines. The runtime still manages script state, including the
operation budget and suspension.

Use `--ptr-dir DIR` to supply `ptr_gen`, `wman` and `hot_rext`.
If omitted, the converter uses these files from the adjacent
`sQLux-master/flp1` checkout when available. It can also make a BOOT
that launches directly without those files. The converter sizes the disk
to fit the PAK and both caches, starting at 8 MiB. Use `--size MiB` to set
an exact size and `--force` to replace an existing image. The converter
checks every packaged file's size before publishing the image. Use
`--bytecode-only` to omit the ahead-of-time integer blocks from the image.
At runtime the 68000/68008 loader validates those blocks against the
bytecode before executing them. CPUs reported as newer use the portable
runtime dispatch.

The QDOS runtime uses the original script sources if the bytecode
cache is missing, damaged, or belongs to a different PAK. The converter
reports compiler diagnostics for unsupported GS features. Game behaviour
has been checked with Below The Ocean, Underground and Dizzy 3.5 v2.
The same asset and GS compilers run for every supported PAK. The generic
HUD can use packed scenery during a full redraw. Game-specific HUD and
script shortcuts still require a verified PAK fingerprint.

Press M during a game to toggle the low-speed mode. It draws once every
six game updates instead of every three. Keyboard input, physics, and
scripts are still processed on each game update. Room and menu changes
draw immediately.

The renderer redraws separate areas when moving sprites are far apart.
It can also keep up to five frames of synchronised scenery animation for
the current room. Once the phases are in memory, the renderer caches the
changed screen word ranges for each phase transition. Single-frame tiles
are treated as static scenery. If a room has mixed
animation timings or memory runs short, its scenery is drawn live.

The engine reads in-bounds collision spans directly from the room's
material grid. It also keeps a list of nearby objects for collision and
drawing and refreshes that list when scripts move or resize objects. Player
sprite masks have a separate cache filled from the tiles already in RAM.

For the three verified original PAKs, the renderer also caches a steady
gameplay HUD as native Mode 8 words and masks. When the room and HUD
stay visually unchanged, the renderer reuses the current screen and
sprite masks. It can copy packed scenery
backgrounds into dirty regions and composite masked sprites without
converting the background pixels again. Regions containing other sprites
use RGB composition to preserve draw order.
Underground's pause menu can reuse the last gameplay frame and its cached
dialog border while the selection highlight animates. Other dialogs,
title screens, and HUD states that run script animations use the general
renderer.

## Sound

On a stock QL, the game plays short effects through the built-in beeper.
If the Q-Sound firmware is installed, the game automatically uses its
AY chip for effects and two-channel music. The port synthesises its own
effects and melodies from the games' sound cues.

In sQLux, enable audio with `--sound 6`. To use Q-Sound, also add
`--qsrom qsound140.rom`, with the ROM in the directory specified by
`--romdir`. The WIN images contain the games and the player. Supply the
Q-Sound ROM separately.

## Other supplied games

Build separate bootable images for Dizzy Underground and Dizzy 3.5 (Into
Magicland). The images keep each game's original PAK and save slots together.

```sh
unzip -p 'DizzyUnderground(DizzyAGERemake).zip' dizzy.pak > underground.pak
unzip -p dizzy3.5_v2.zip dizzy.pak > magicland.pak
QDOS/dizzy-qdos-build underground.pak -o dizzy_underground.win
QDOS/dizzy-qdos-build magicland.pak -o dizzy_35.win
```

Mount either image as WIN1 and boot as above. Both were tested through the
title screen and initial gameplay in sQLux. INI settings used by GS are
kept for the active session.

## Archive tools

The QDOS build uses C and targets the 68000. The PAK v2 utility lists archive
members and extracts individual assets, including members compressed with
zlib. It uses the bundled zlib and reads the original little-endian archive
format on the 68000. Extraction streams member data and requires a new
destination file.

## Build

From the source root, run:

```sh
make -C QDOS
make -C QDOS dizzy_pak.zip dizzy_map.zip
```

The build uses `qdos-gcc`. Override `QDOS_CC` and `QDOS_LIBDIR` if your
toolchain is installed in a different layout. The ZIP target uses `qlzip`
to preserve the QDOS executable metadata. Extract it with a QDOS-aware unzip
utility. The main executable builds to `QDOS/.qdos-build/dizzyage`. sQLux
can launch it from a mapped host directory using the compiler's XTcc trailer.

## Run

With the executable and a PAK archive on `win1_`, use:

```basic
EW win1_dizzy_pak; "list win1_dizzy_pakfile"
EW win1_dizzy_pak; "extract win1_dizzy_pakfile data/example.tga win1_example_tga"
```

Use the member name shown by `list`. Lookup ignores case and accepts either
slash style. Protected members are unsupported. Check the memory requirements
using the intended archive, since the compressed and decompressed directory
are both held in RAM while opening it.

## Map and player code

`dizzy_map` loads a DizzyAGE map file and displays its dimensions and object
counts. Supply room coordinates to list the static brushes intersecting that
room and its 16-pixel border. Extract the map with `dizzy_pak` first if it is
stored in an archive.

```basic
EW win1_dizzy_map; "win1_example_map 0 0"
```

`map.c` provides map loading, room properties, names, object and brush lookup,
and room brush iteration. The room iterator scans the static brush list in file
order so it does not need per-room index allocations.

`player.c` provides the player update and collision logic. The caller supplies
the material map, keys, active collider indices, tile frame counts and script
event handler. The sprite function calculates unscaled draw coordinates and
the source frame for the renderer.

The PAK, map and player code were exercised in sQLux with synthetic fixtures.
The game was also tested with the supplied PAK.

## GS runtime

The QDOS build compiles the C scanner and parser in `QDOS/gs` directly.
Keep the QDOS token and constant definitions in sync when changing the
corresponding definitions in the original engine or game.
The QDOS compiler
resolves includes directly from the PAK and compiles functions for its C VM.
The VM retains its call and value stacks across `stop` and dialog waits.

Build the checker with `make -C QDOS dizzy_gscheck.zip`. It parses each script
and compiles the include tree rooted at `data/scripts/dizzy.gs`. An optional
function argument runs a no-argument function that needs no game API bindings.

```basic
EW win1_dizzy_gscheck; "win1_dizzy_pakfile"
EW win1_dizzy_gscheck; "win1_dizzy_pakfile PlayerCanSwim"
```

The supplied archive compiled 223 functions in sQLux. Tests covered start-up
and the intro, walking and interactions, giving Theo the spellbook page,
save and load, and the finish menu from a prepared 30-star state. A continuous
playthrough from a fresh game to the ending has yet to be verified.
