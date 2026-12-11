# TAD reComp

Native programs for the arcade games of TAD Corporation (1987-1990):
**Cabal**, **Toki**, **Blood Bros.** and **Exzisus**. They run on the systems
[OSD/OS](https://github.com/mehmetraif/OSD-OS) runs on.

**Bring your own ROMs.** This repository holds no ROM data, graphics, sound or
game code (the screenshots are of its programs playing a dump). Its programs
read your own dumps of your own boards, check them by CRC32, and play them.
Don't open issues asking for ROMs.

![tadedit playing Blood Bros. 1-1: the game with its hit boxes and the scene's layout, the scene's enemy script, and the timeline with a row for each enemy](docs/images/bloodbro-scene.png)

## Status

| Game | State |
|------|-------|
| Cabal (1988) | Runtime written: 68000 + Z80 (SEI80BU), Seibu sound, YM2151, 2 x MSM5205, video. **Not yet checked against real dumps.** Trackball sets experimental. |
| Toki (1989) | Runtime written: 68000 + Z80 (SEI80BU), Seibu sound with ROM banking, YM3812, MSM6295, video drawn a line at a time. **Not yet checked against real dumps.** |
| Blood Bros. (1990) | Runtime written: 68000 + Z80, Seibu sound with ROM banking, YM3812, MSM6295, Seibu CRTC, SEI0210 sprites with priorities. **Not yet checked against real dumps.** |
| Exzisus (1987) | Runtime written: 4 x Z80 (three game CPUs with shared RAM and ROM banking, sound), PC060HA, YM2151, two TC0010VCUs, PROM palette. Clocks are unconfirmed. **Not yet checked against real dumps.** |

How it works now:
- The programs interpret the original CPUs' code with their own 68000 and Z80 cores. The cores are checked instruction by instruction against the [SingleStepTests](https://github.com/SingleStepTests) suites:
  - Z80: 1,604,000 of 1,604,000 tests, registers, memory and T-states.
  - 68000: every test without an address error passes with exact cycle counts, except 3: two are faulty records in the suite and one is a DIVU edge case. With the address-error tests: 991,057 of 1,000,060.

- The 68000 recompiler, `tadrecomp-gen`, turns the program in *your own* dump into C++ on your machine. Build it into the programs (`-DTADRECOMP_RECOMP_DIR`) and they run it in place of the interpreter, with the same results cycle for cycle. It is checked in lockstep against the interpreter on random code, and on a Blood Bros. dump over 100,000 frames. The code is built locally and never distributed. See [docs/recompiler.md](docs/recompiler.md).

Next steps:
- A tracer that finds the level data behind the tilemaps in the program ROMs, so that stages can be edited too.

## Building

You need CMake 3.20 or newer and a C++20 compiler (GCC 11+, Clang 14+, MSVC 2022). SDL3 is found if installed; otherwise it is downloaded and built (turn that off with `-DTADRECOMP_FETCH_SDL=OFF`).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build
```

| System | Notes |
|--------|-------|
| Linux x86_64 / arm64 (Raspberry Pi OS 64-bit, SteamOS) | for SDL3 from source: the X11/Wayland, ALSA/PulseAudio and DRM/GBM development packages |
| Windows 11 x64 | Visual Studio 2022: `cmake -S . -B build -A x64`, then `cmake --build build --config Release` |
| Windows 11 x64, from Linux | MinGW-w64 (`mingw-w64`, `g++-mingw-w64-x86-64-posix`): `cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release -DTADRECOMP_TESTS=OFF`; the programs need no DLLs beside them |
| Linux arm64, from Linux x86_64 | Debian's or Ubuntu's cross compiler (`g++-aarch64-linux-gnu`) and SDL3's development packages for arm64 (`dpkg --add-architecture arm64`; the list is in `cmake/aarch64-linux-gnu.cmake`): `cmake -S . -B build-arm64 -DCMAKE_TOOLCHAIN_FILE=cmake/aarch64-linux-gnu.cmake -DCMAKE_BUILD_TYPE=Release -DTADRECOMP_TESTS=OFF` |
| macOS (Apple silicon) | Xcode command-line tools |
| FreeBSD 15 | `pkg install cmake-core ninja pkgconf sdl3` |
| OpenBSD 8.0 | `pkg_add cmake ninja sdl3` |

`-DTADRECOMP_EDITOR=OFF` leaves out `tadedit` and its Dear ImGui download; `-DTADRECOMP_LIBRETRO=OFF` the libretro core.

CI builds the programs and `tadedit` on all of them and runs the tests (`.github/workflows/ci.yml`). It doesn't publish binaries yet.

## Playing

There is a program per game, named after its ROM set (`cabal`, `cabalus`, `toki`, `juju`, `bloodbro`, `exzisus`, …), and `tadrecomp`, which plays any set:

```sh
./cabal --roms ~/roms/cabal.zip
./tadrecomp --roms ~/roms          # finds a set it knows in the folder
./tadrecomp --list                 # the sets it knows
```

`--roms` takes a zip, a folder of the set's files, or a folder holding `<set>.zip` or `<set>/`. A clone also looks for its parent's zip beside it. If the set's files aren't all there but another version of the same game's are (`bloodbro` with the Japanese ROMs), that version plays; with no version whole, the one most of whose files are there is the one reported. Files are matched by CRC32 first and then by name. A file found by name with another CRC still loads, with a warning.

| Option | |
|--------|--|
| `--roms PATH` (`--rom`) | your dump |
| `--game SET` | the set to play |
| `--settings FILE` | `settings.ini`: keys, gamepad buttons, DIP switches, display; filled in with the defaults on first run |
| `--saves DIR` | where screenshots go (`screenshots/`), and Blood Bros.'s high scores (below) |
| `--patch FILE` | apply your edits from `tadedit` (a `.tadpatch`); can be given more than once |
| `--fullscreen` | start full screen |
| `--features LIST` | `display_shape=0` (the cabinet's 4:3, default), `=1` (whole pixels), `=2` (fill); `smooth`; `vsync`; `speed=1`, `2`, `4` or `8` (fast forward; also `[game] speed` in `settings.ini`) |

### Controls

| Action | Player 1 | Player 2 |
|--------|----------|----------|
| Move | arrow keys | R F D G |
| Fire / grenade / button 3 | Left Ctrl or Z / Left Alt or X / Space or C | A / S / Q |
| Start / coin | 1 / 5 | 2 / 6 |

Other keys:
- Service: 9.
- Reset: F3.
- Pause: P.
- Fast forward: F9 (1x, 2x, 4x, 8x, then 1x again), Shift+F9 back. The window's title and its top left corner show the speed. The sound keeps its pitch, in pieces.
- Full screen: F11 or Alt+Enter.
- Screenshot: F12.
- Quit: Esc, or Coin and Start held together on a gamepad for two seconds.

Blood Bros.'s high score table is kept between runs, as the board itself can't (it has no battery-backed RAM): in the saves folder (else the current one), `<set>.hi` (`bloodbro.hi`, `bloodbroja.hi`…), and with four or six players `<set>-4p.hi` or `<set>-6p.hi`, so each mode has a table of its own. Delete the file for the game's own table again. A score gets into the table with *Allow Continue* at No too: the game's own program asked for a name then only after a game played to its end (`docs/hardware/bloodbro.md`, A score ranked without continues).

Gamepads:
- D-pad or left stick to move.
- Buttons: A, B, X; Back is coin, Start is start.
- On trackball sets, the mouse or the right stick rolls the trackball.
- `tadedit`'s Game window takes the same pads (and the mouse as trackball, with a button there).

Every binding can be changed in `settings.ini`:
- `[keyboard]`: SDL key names, comma-separated.
- `[gamepad1]` to `[gamepad6]`: SDL gamepad button names, a section a player.
- `[controllers]`: which pad is which player (1 to 6). The games have two;
  pads 3 to 6 play where a mod gives the game more players (Blood Bros.'
  four or six: a pad plugged in takes the first free player).

These are the sections OSD/OS writes. The file also has:
- `[dips.<game>]` (`[dips.bloodbro]`): the game's DIP switches by name, each with the label of its choice (`Lives = 5`). Every game has a section of its own, the same for all its versions.
- `[display]`: `shape` (0, 1 or 2), `smooth` and `vsync` (0 or 1); `[game]`: `speed`. They are `--features`' `display_shape`, `smooth`, `vsync` and `speed`; an option given there comes first.

### Headless runner

`tadrecomp-headless` runs a set without a window. Use it to check a dump, compare runs, or take screenshots:

```sh
./tadrecomp-headless --roms cabal.zip --frames 1200 --press 60:coin1 --press 120:start1 \
    --screenshot cabal.png --wav cabal.wav
```

On Blood Bros., `--agent` lets a player of its own play player 1 through
to the ending (enemies die of one hit, nothing hits it), and `--scene`
begins games at a scene:

```sh
./tadrecomp-headless --roms bloodbro.zip --agent --scene 5-4 --frames 30000 --screenshot end.png
```

### Recompiling your dump's 68000 program

```sh
./bloodbro --roms ~/roms/bloodbro.zip --cover ~/tadgen/bloodbro.cover   # play a while
./tadrecomp-gen --roms ~/roms/bloodbro.zip --cover ~/tadgen/bloodbro.cover --out ~/tadgen/bloodbro
cmake -S . -B build -DTADRECOMP_RECOMP_DIR=$HOME/tadgen/bloodbro && cmake --build build
```

The programs then say `68000: native code generated from …` at start; `--interpret` turns it off. Keep the generated folder to yourself: it is the game's program. Details in [docs/recompiler.md](docs/recompiler.md).

## Editing: tadedit

![Blood Bros. with six players (native mode) in tadedit: all six at the start of 1-1, each in its own colour with its block on the HUD, and the timeline with each player's coin and start lanes](docs/images/bloodbro-six-players.png)

![Blood Bros. in tadedit, Enemy moves: the enemy picked on the timeline, its way across the scene with its pictures along it, and its numbers in the Enemy window](docs/images/bloodbro-enemy-moves.png)

![Blood Bros. in tadedit, the Flow window: stage 1's card picked, and the game on it](docs/images/bloodbro-flow.png)

`tadedit` plays a game and edits its graphics while it runs: sprites, background and foreground tiles, text. Every stroke shows in the running game at once. Your edits are saved as a patch (`.tadpatch`) that the programs apply with `--patch`, as a ROM zip named after your mod (`bloodbro-MyMod-1.0.zip`, *File > Save as ROM*), or as ROM files to burn EPROMs. A native-mode mod (six players, regions grown past the PCB's) saves as a ROM zip too: the room past the PCB's goes in `maincpu.native` and `sprites.native` beside the ROM files, and the TAD reComp programs, `tadedit` and the libretro core play it with `--roms` alone (a PCB or MAME can't). Your dumps are never changed.

```sh
./tadedit --roms ~/roms/bloodbro.zip
./bloodbro --roms ~/roms/bloodbro.zip --patch ~/roms/bloodbro.tadpatch
```

Started without `--roms`, it opens empty: *File > Open ROM...*, or drop the zip on its window.

| Window | |
|--------|--|
| Game | the game, running; click a sprite to open its tiles |
| Tiles | every tile of a bank, in the colours the game uses now; the whole bank as one PNG, out and in |
| Editor | pencil, fill, picker, flip, copy/paste, undo; PNG out and in |
| Tilemaps | the tilemaps in video RAM, to pick tiles from or paint (not saved yet) |
| Sprites | the sprite list; a character's sprites as one PNG, out and in |
| Palette | the palette as the game has it; out as PNG or GIMP palette, and back into the ROMs |
| Database | Blood Bros.: the enemies, people and animals, items, weapons and objects of each level, moving as in the game |

Stage layouts can't be saved yet: they come from level data in the program ROMs, and finding it is the next step. The pictures show a demo set drawn for this project (`tests/editor_demo_set.cpp`) running on the Blood Bros. board, not the games' own graphics. More in [docs/editor.md](docs/editor.md).

## OSD/OS

The programs follow OSD/OS's recomp program contract: a program per set, started as `<set> --roms <rom> --settings <data>/settings.ini --saves <data>/saves --fullscreen --features …`. Its row in `modules/arcade/recomp-projects.json`:

```json
{
  "id": "tadrecomp", "name": "TAD reComp",
  "about": "Native programs for TAD Corporation's Blood Bros., Cabal, Toki and Exzisus, a program per set, with the tadedit editor",
  "license": "GPL-3.0-or-later", "size": "some 140 MB",
  "repo": "mehmetraif/TAD-Corporation-Games-reComp", "pins": "TADRECOMP",
  "archive": "TADreComp", "app": "TAD reComp", "launcher": "tadrecomp",
  "romOption": "--roms", "romFormats": ["zip", "folder"],
  "dataArgs": ["--settings", "{data}/settings.ini", "--saves", "{data}/saves"],
  "dataFolders": ["saves"],
  "shape": { "cabinet": ["--features", "display_shape=0"], "fill": ["--features", "display_shape=2"] },
  "pad": { "settings": "settings.ini", "actions": ["b1", "b2", "b3", "", "", "", "", "", "coin", "start"] },
  "sets": "tadrecomp-sets.json", "tag": "TAD", "prereleases": false
}
```

`games/<id>/game.cfg` is what OSD/OS's `scripts/make-recomp-sets.py` makes its list of sets from, at a release's tag: a file for each parent set's program, its clones as `other_set` lines (that program plays them too: it takes the set whose files are there), and a file of its own for a clone whose sound ROMs aren't its parent's (OSD/OS checks those for each of a game's sets). The `game_cfg` test checks that they are what the set table makes; `game_cfg --write games` writes them after a change to it.

`tools/release/build.sh <system> <out folder> [work folder]` builds a release archive as OSD/OS downloads it, on the system it is for (Windows from Linux with MinGW-w64): a release build with no generated code and no tests, packaged by `scripts/package.sh <build folder> <system> <out folder>`. On Linux, Windows and macOS SDL is built in, from SDL's release archive of the version in `tools/release/lib.sh` (checked against its SHA-256); on FreeBSD and OpenBSD the programs use the system's `sdl3` package. The archives are `TADreComp-windows-x64.zip`, `TADreComp-linux-x86_64.tar.gz`, `TADreComp-linux-arm64.tar.gz`, `TADreComp-macOS.zip`, `TADreComp-freebsd-amd64.tar.gz` and `TADreComp-openbsd-amd64.tar.gz`. Each is one folder, `TADreComp/`, with `tadrecomp` and a program per set beside it, `tadedit`, the libretro core in `libretro/`, and `SOURCE.txt` naming the source's tag (`.../tree/v<version>`; a build that isn't a release's, its commit) and commit. On macOS the programs are in `TAD reComp.app/Contents/MacOS`, where OSD/OS runs them, as one program for Apple silicon and Intel, signed ad hoc; `SOURCE.txt` and the notices are in `Contents/Resources`, and the app opens `tadedit` from the Finder. Then it checks that no file in it names a folder of the computer it was built on, and, on the system it is for, that `tadrecomp` gives its version and sets. A release has the six with `SHA256SUMS.txt`, which OSD/OS pins them by; OSD/OS reads `SDL_VERSION` and `SDL_SHA256` in `tools/release/lib.sh` too, for its SDL for the games on a console.

A release is made on GitHub by `.github/workflows/release.yml`: push a tag `v<major>.<minor>.<patch>`, or publish a release with such a tag on the Releases page. The tag is the version, as in OSD/OS: the builds take it (`-DTADRECOMP_RELEASE=<tag>`, which `tools/release/build.sh` passes from `TADRECOMP_RELEASE`), so no number in the source is changed for a release; a build that isn't one says the version in `CMakeLists.txt`'s `project()`. It builds the six archives (FreeBSD's and OpenBSD's in a VM), runs the tests on every system (`ci.yml`), and publishes the release with them and `SHA256SUMS.txt`; one published on the Releases page waits as a draft until then. The release's notes are its version's part of `CHANGELOG.md`, or its `Unreleased` part if it has none, or else the commits since the previous tag: a release never stops for its notes. Run by hand (Run workflow), it builds the archives alone, as the run's artifacts.

### The libretro core (LAN)

`tadrecomp_libretro` (`.so`, `.dll`, `.dylib`; its `libretro/tadrecomp_libretro.info` beside it) plays the four boards in RetroArch and in OSD/OS's libretro module, whose netplay carries the LAN: the programs have no netcode of their own.

- Content: a set's zip, as `--roms` takes it (a clone's parent zip beside it), or a mod's `.tadpatch`, played on its set's ROMs beside it, else in the frontend's system folder.
- Ports 1-6 are players 1-6 (the games read 1 and 2): the d-pad or left stick, B fire (button 1), A button 2, Y button 3, Select coin, Start start, L3 service. On Cabal's trackball sets the right stick, and port 1's mouse, roll the trackball.
- The DIP switches are core options (each with its default first), under keys with the game's name: `tadrecomp_cabal_lives`.
- Save states are the boards' own: the same size every frame, and a state loaded plays the same frames again, so netplay can roll back. A state with a value the board can't hold (a damaged file) is refused, and the game goes on as it was.

## Layout

| Path | What |
|------|------|
| `src/cpu/m68k`, `src/cpu/z80` | CPU cores |
| `src/sound` | YM2151 and YM3812 (through ymfm), MSM5205, MSM6295 |
| `src/video` | tile graphics decoding, palette formats |
| `src/machine/seibu` | SEI80BU decryption, Seibu sound link and ADPCM, the YM3812/MSM6295 sound board |
| `src/machine/taito` | the PC060HA sound communication chip |
| `src/boards/cabal`, `toki`, `bloodbro`, `exzisus` | each board, its video, its ROM sets |
| `src/romset` | zip/DEFLATE reader, CRC32, set loading |
| `src/frontend` | the SDL3 program, the headless runner, options and settings, PNG |
| `src/recomp` | `tadrecomp-gen`: the 68000 recompiler (the code it generates runs on `src/cpu/m68k/m68k_native.h`) |
| `src/editor` | `tadedit`: the graphics editor (Dear ImGui) and its model |
| `src/libretro` | `tadrecomp_libretro`: the libretro core (`libretro/` its `.info`) |
| `tests` | ROM set tests, a test per board on hand-made programs, the editor's tests and demo set, the recompiler's lockstep tests, CPU test runners (`scripts/fetch-cpu-tests.sh` fetches their data) |
| `games` | a `game.cfg` for each parent set's program, for OSD/OS's list of sets (`tests/game_cfg.cpp` writes them) |
| `tools/release`, `scripts/package.sh`, `cmake/*.cmake` | release archives for every system (`.github/workflows/release.yml` builds and publishes them); cross builds for Windows and Linux arm64 |
| `docs/hardware` | hardware notes; `bloodbro-program.md`: what is where in Blood Bros.' ROMs |
| `docs/images` | the editor's screenshots (`scripts/editor-screenshots.sh` takes them again) |

## License

GPL-3.0-or-later (`LICENSE`). Third-party code and the sources of hardware information are listed in `NOTICE`. TAD Corporation's games, names and trademarks belong to their owners. This project is not affiliated with them.
