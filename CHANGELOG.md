# Changelog

What each release brings. A release's notes on GitHub are its part of this
file (`.github/workflows/release.yml`): what's done goes under
`## Unreleased`, which a release takes as its notes when there is no
`## <version>` part, and which becomes `## <version> (<date>)` after it.
The version is the tag alone: nothing here or in `CMakeLists.txt` has to
match it.

## Unreleased

- tadedit:
  - A set opens with the patch *Save patch* wrote for it (`<set>.tadpatch` in `--saves`, else beside the ROMs): the edits go on from where they were saved. *File > Open patch...* opens another, *File > Open without its patch* or `--no-patch` the ROMs alone. *Save patch* asks before it writes over a patch that isn't the one opened or saved here.
  - Enemies tab: a step's text and controls wrap in their column and are no longer cut off; a narrow pane scrolls sideways. A type's tooltip, and the Step library's enemy lines, show the enemy's picture.
  - Game: the toolbar's rows wrap in a narrow window, and it says when the keys go to the game. Its button to run the game is *Play*, as Timeline's (it was *Run*). Ctrl+Z and Ctrl+Y say why they did nothing then.
  - Timeline: the ruler stays in view with the lanes scrolled down, and End no longer scrolls them.
  - The lists of Flow, Objects, Sounds and Texts fill their windows. Tooltips wrap. The first window fits a small screen.
  - Players: the pictures keep their colours while the game's palette fades.
  - *Save patch* with several `--patch` files opened writes the set's own patch with all their edits. It wrote over the first of them, which then held the others' edits too, and the same options no longer opened.
  - A mod saved with *Save as ROM* under a name of its own opens as its set, a clone's too: with no set whole by CRC, the set whose file names are all there is taken.
  - Undo and redo of *Duplicate*, *Add empty scene* and a scene moved take *New games begin at* back with them. The timeline's hidden rows stay the same rows when an edit moves their enemies' steps.
  - Fixed: a timeline file with a line that isn't one (a number that isn't hexadecimal, a frame far past the end) closed the editor; it is refused with its line's number. A scene added, moved or given a stage card rewrote the debug tools' stubs, and the Sprite viewer and the Sandbox then loaded another scene than the one played.
  - Fixed: a HUD or text box dragged on Game moved the object under it too. A text typed with *Find* on wasn't written. Flow's scene rows didn't take Game to scenes the timeline hadn't reached. *Browse...* did nothing, silently, where the system has no file chooser. `--ui-script` without a set waited for good.
  - Fixed (Blood Bros.): a program with an address that leads nowhere could freeze or close the editor while its bytes were being edited, and stop a game program at its start. An address near the end of 32 bits (`ffffffff` as a scene's setup, a script's go to, a table's place) passed the check of where the program ends, by a sum that wrapped: the search for the scenes then never ended, or read outside the program. Checked with some 9,000 programs whose addresses and RAM were changed at random, under the address sanitizer, through every list the editor shows and every edit it makes; what they give for the program as it is hasn't changed.
- `settings.ini`:
  - Each game's DIP switches are in a section of its own (`[dips.bloodbro]`). Games share names such as *Lives* and *Bonus Life* with other choices, and with one `[dips]` a game took and overwrote another's. An old `[dips]` is moved over switch by switch, as each game starts.
  - The first run also writes `[display]` (`shape`, `smooth`, `vsync`) and `[game] speed`, so they are there to edit.
  - A file saved as UTF-8 with a byte order mark keeps its first section.
- libretro: a DIP switch's core option key has the game's name in it (`tadrecomp_cabal_lives`, before `tadrecomp_dip_5`), so a choice made for one game no longer sets another game's switch at the same place. Choices made under the old keys have to be made again.
- Save states: a state with a value the board can't hold is refused, and the game goes on as it was. Before, a damaged file could write outside the board's memory (Blood Bros.'s player pair, an ADPCM step) or make one frame run for minutes (a clock far from the others).
- Reset gives the machine as it is switched on: the sound Z80's registers, the FM chips and the ADPCM voices no longer carry over from the game before, so two runs from a reset play the same sound from the first frame.
- A game left running no longer stops after days: the clocks' sums passed 64 bits after about 4.5 days on Exzisus (the sound stopped) and 7 days on Cabal and Blood Bros. (the game stopped).
- Blood Bros. with four or six players: code a mod adds that waits for more than a frame costs the time of the wait, not hundreds of millions of 68000 cycles a frame.
- A `.tadpatch` or a zip that declares a size far beyond a ROM's is refused before memory is taken for it, and unpacking stops at the size declared.
- Faster, with the same picture and sound (the frames, the sound and the save states of 3000-frame runs are the same byte for byte):
  - Blood Bros., Toki and Cabal draw a tile at a time, not a pixel at a time. A frame of Blood Bros. takes 30 to 40% less time (0.78 → 0.46 ms in the attract mode, 0.96 → 0.67 ms with six players, on the machine it was measured on).
  - Frames nobody sees aren't drawn: the frames of a fast forward between the ones shown (F9), and in tadedit the frames the timeline runs on its way to a frame, and the catalog's and the traces' own runs. With the faster drawing, the timeline runs again after an edit in a bit over half the time (0.85 → 0.46 ms a frame) and goes to a frame picked at random in 14 ms on average (29 before). The pictures it keeps (keyframes, sections) are the same.
  - tadedit, with the game paused: a pixel painted, a layer hidden or an edit that begins in the frame on screen shows after that one frame's run, from the state kept of before it, not after a run from the snapshot up to 60 frames back; and only the tile painted is decoded again, not all the graphics. A step of a stroke of the pen took about 75 ms on Blood Bros. before these changes, 30 ms with the faster drawing, and takes under a millisecond now, with the same pictures.
  - tadedit: a byte of the program edited (a value in a list, a step of a script, an undo) has the board look at its program again and no longer decode all its graphics too (Blood Bros. 14 → 1.4 ms an edit; Toki and Cabal have nothing to look at).
  - A game starts sooner. A zip and a loose file are read at once and not a byte at a time, a zip is opened once for a set and not once for each file, a folder's files have their CRCs worked out once, and the graphics are unpacked with each pixel's place worked out once. To the first frame: Blood Bros. from a zip 187 → 58 ms, a set in a folder 135–275 → 12–26 ms.
- Blood Bros.: a score is ranked with *Allow Continue* at No too. The game's own program asked for a name then only after a game played to its end: its continue screen left for the player's end before it had noted the score (`docs/hardware/bloodbro-program.md`, High scores and name entry). The board notes it then; with continues allowed nothing changes. With four or six players too.
- Fixed in the game programs:
  - Cabal's trackball sets: a third or fourth pad's right stick moved player 1's aim and wrote outside the inputs.
  - With `[controllers]`, the first of two pads alike came back as player 2 after it was unplugged or went to sleep.
  - A clone's dump with one bad or missing file was reported as the parent set with the parent's files missing, and didn't start under `--game` or a set's own program where a wrong CRC alone only warns.
  - Windows: a screenshot (F12, `--screenshot`, `--wav`) wasn't written into a folder whose name has a letter outside the system's code page (ı, ş, ğ). F12 now says when a screenshot can't be written.
  - Windows: the programs with a window print to the console they are started from (`--list`, `--help`, the set's name and warnings). Checked under Wine, not on Windows itself.
- A release takes its version from its tag alone, as OSD/OS's does: nothing in the source has to be changed to match it. Its notes are its part of this file, or the Unreleased part, or else the commits since the previous tag. The builds drop the runner's Microsoft apt repositories first, as OSD/OS's do (they stopped v0.0.3's Windows build).

## 0.0.3 (2026-12-11)

- Fast forward in the game programs and tadedit: F9 runs the game at 2x, 4x or 8x, then 1x again, and Shift+F9 goes back; `--features speed=N` or `[game] speed` in `settings.ini` sets the speed to start at. tadedit also has *Game > Speed* and a speed button on Game.
- Blood Bros. with four or six players plays at the PCB's speed in every scene, with any number of players. The 68000 runs at the PCB's 10 MHz, and the turns of players 3 to 6 and the code the four/six-player mode adds take no time. At the 30 MHz of 0.0.2, the game ran faster than the PCB (the attract screens much faster).
- Blood Bros.: the frame's wait loop is passed without running each turn, the same frames bit for bit with less CPU.
- Blood Bros.'s high score table is kept between runs, in the saves folder: `<set>.hi`, and a table of its own for four or six players (`<set>-4p.hi`, `<set>-6p.hi`).

## 0.0.2 (2026-12-10)

- Archives for every system the tests run on: macOS (Apple silicon and Intel, `TAD reComp.app`), FreeBSD 15 amd64 and OpenBSD 8.0 amd64, beside Windows x64 and Linux x86_64 and arm64.
- Blood Bros. with four or six players:
  - Players 3 to 6 start at the title screen with a coin and their own Start, as players 1 and 2 do.
  - Each of players 3 to 6 has a character (Cowboy or Indian) and a colour of its own, a crosshair in that colour, and their block on the HUD.
  - Players 3 to 6 cheer and walk off beside players 1 and 2 at a scene's end. Their names, red birds, dynamite and the ending work for all six.
  - The 68000 runs at 30 MHz, so many sprites cause no slowdown.
- tadedit:
  - Players window: each player's character, colour and crosshair, with a preview. There are six tints, or *Custom* for a colour of the player's own (red, green, blue).
  - Timeline: lanes for players 3 to 6. The enemy picked is drawn bold on Game, and hidden rows hide their sprites.
  - Game: *Enemy moves* draws the picked enemy's path across the scene, with its move steps. A lock keeps the lists from moving Game.
  - Flow, Scenes and Enemies rows take Game to their frame. In Flow, attract screens and scenes are reordered by drag.
  - The Enemy window plays the enemy's animation.
  - With four or six players, the Flow window and the debug tools stay.
- A release published on the Releases page builds its archives too (v0.0.2 had none at first).

## 0.0.1 (2026-12-09)

The first release.

- Programs for Blood Bros., Cabal, Toki and Exzisus: one program per set, and `tadrecomp` for any set. They play your own dumps (`--roms`), checked by CRC32, with SDL 3 built in.
- The 68000 and Z80 cores, checked against the SingleStepTests suites. The 68000 recompiler, `tadrecomp-gen`, makes C++ from your own dump on your machine; none is shipped.
- tadedit, the editor:
  - Graphics, while the game runs: sprites, tiles and palettes, with PNG out and in.
  - Blood Bros.: scenes, enemies and their scripts, a timeline with input keyframes, the Database, flow and demos, the HUD, fonts and text, and sounds.
  - Saves a mod as a patch, a ROM zip or ROM files.
- Blood Bros. native mode: four or six players.
- A libretro core, whose frontend's netplay (RetroArch's, OSD/OS's) carries LAN play; `tadrecomp-headless` for runs without a window; archives for OSD/OS: Windows x64 and Linux x86_64 and arm64.
