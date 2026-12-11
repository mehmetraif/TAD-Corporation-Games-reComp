# Blood Bros.: what is where in the ROMs

What this project found in Blood Bros.' ROMs, with the place of each thing.
It was found on the `bloodbroja` set by reading its 68000 program (with radare2,
Ghidra and the project's own disassembler), tracing which ROM bytes the game reads
as it plays (attract mode, every scene, whole games to the ending with one and two
players, the DIP screen), and patching a copy of the ROM in the emulator to see
what unused code does. Nothing of the ROMs is copied here: only addresses, sizes
and formats.

- Addresses are hex, as the 68000 sees them (program ROM at 000000-07ffff) or,
  for RAM, as the work RAM is mapped (080000-08ffff). Offsets in a chip, object
  types, states, scene ids, sound codes and character and frame numbers are hex
  too, as the game has them. Other numbers are decimal, unless written 0x.
- They are `bloodbroja`'s. In the other sets, 040000-07ffff is the same (the same
  two chips), but code and data under 040000 can sit elsewhere. The editor
  doesn't rely on these addresses: it finds each place by the code around it
  (`src/boards/bloodbro/bloodbro_game.cpp`).
- See [bloodbro.md](bloodbro.md) for the board, and [the editor's
  guide](../editor.md) for the windows that show and change these things.

## The ROM files

The 68000 program is four 128 KiB chips, interleaved by bytes: even addresses in one
chip, odd addresses in the other.

| CPU addresses | Even bytes | Odd bytes | Offset in the chip |
|---|---|---|---|
| 000000-03ffff | `1j.u022.8n` | `2j.u021.7n` | address / 2 |
| 040000-07ffff | `3.u024.8l` (also named `bb_03`) | `4.u023.7l` (`bb_04`) | (address - 040000) / 2 |

For example, the bytes at 03ffe0-03ffff are at 1fff0-1ffff of both `1j` and `2j`.
The chips of 040000-07ffff are the same in every set.

The other ROMs:

| File | What | Places |
|---|---|---|
| `bb_07.u1016.6a` | Z80 sound program, 64 KiB | [Sound](#sound-bb_07-and-bb_08) |
| `bb_08.u095.5a` | MSM6295 samples | [Sound](#sound-bb_07-and-bb_08) |
| `bb_05.u061.6f`, `bb_06.u063.6d` | text layer characters, planes 0-1 and 2-3 | [Text characters](#text-characters-bb_05-and-bb_06) |
| `blood_bros_bk__=c=1990_tad_corp.u064.4d` | background and foreground tiles | the scene maps say which; [Tiles in use](#tiles-in-use-bb_05-bb_06-the-bk-and-obj-roms) |
| `blood_bros_obj__=c=1990_tad_corp.u078.2n` | sprite tiles | the sprite frames say which; [Tiles in use](#tiles-in-use-bb_05-bb_06-the-bk-and-obj-roms) |

## The program at a glance

Of the program's 512 KiB, after every byte was given a class:

| Class | Bytes | % |
|---|---:|---:|
| Code that ran | 91432 | 17.44 |
| Code that exists but never ran in the runs | 6716 | 1.28 |
| Dead code: no caller, or a table entry nothing selects | 4550 | 0.87 |
| Static data (maps, frames, moves, palettes, scripts, tables, text) | 227471 | 43.39 |
| Fill (runs of 00 or ff) | 152233 | 29.04 |
| Leftovers nothing refers to | 41886 | 7.99 |

In address order:

| Addresses | What | Chips |
|---|---|---|
| 000000-0000bf | exception vectors: stack 08b000, reset 000410, vblank (level 4) 00045e | 1j/2j |
| 0000c0-0003ff | fill | 1j/2j |
| 000400-001b64 | system code: start, interrupt, input, sound, fades, sprites; an atan table at 001398; the debug tools at 001438 | 1j/2j |
| 001b66-003d0a | animation lists, 699 of them, one after another | 1j/2j |
| 003d0a-004280 | a colour for each animation (only the debug viewer uses it) | 1j/2j |
| 004280-004d48 | the DIP switch screen: its map (004280, 004480), palette (0044b0), code and strings | 1j/2j |
| 004d48-00592e | game code: scene loading, text printing, HUD | 1j/2j |
| 00592e-005adc | the scene tables (below) | 1j/2j |
| 005adc-0106c6 | scene objects; each scene's setup and per-frame routines, with its object records, object scripts and fall records | 1j/2j |
| 0106c6-0144f2 | attract mode (screens, their maps and palettes), demos, ending (its text pages) | 1j/2j |
| 0144f2-01c000 | the game: play loop, rank, name entry, players, shots, the bonus can, enemy script and moves runners | 1j/2j |
| 01c000-0281d8 | enemy and boss handlers, with their lists: bullets, effects and debris, boss moves, paths, palettes, maps | 1j/2j |
| 0281d8-034bf6 | enemy scripts and enemy moves of the 20 scenes | 1j/2j |
| 034bf6-034e4a | code | 1j/2j |
| 034e4a-03bff0 | leftover: an image of uninitialised RAM | 1j/2j |
| 03bff0-040000 | demo inputs and the leftover tails of their buffers | 1j/2j |
| 040000-040800 | palettes (attract mode) | 3/4 |
| 040800-048000 | colours of the 20 scenes, 0x600 bytes each | 3/4 |
| 048000-04d000 | scene maps, 0x200 bytes each (16 x 16 cells) | 3/4 |
| 04d000-04f800 | stage title cards, 0x800 bytes each | 3/4 |
| 04f800-051600 | ending pictures' maps | 3/4 |
| 051600-053a00 | sprite frame table: a long for each of frames 0-8ff | 3/4 |
| 053a00-05a970 | sprite frame records | 3/4 |
| 05a970-05b970 | sprite frame table: a long for each of frames 1000-13ff | 3/4 |
| 05b970-05e9d8 | sprite frame records | 3/4 |
| 05e9d8-060000 | leftover: noise | 3/4 |
| 060000-07ffff | fill (ff) | 3/4 |

## System routines

| Address | What |
|---|---|
| 000410 | reset |
| 00045e | vblank interrupt; draws the next random number (000500, from 0004f8). 000462: with 08004c bit 7 clear (the loop waits at 000988), the frame's work (0c00c0, 0c0080, calls 000770 to 000576) and 00049c sets the bit; still set (a frame the loop missed), it goes on at 0004a4 (counts 08004d and the timers) |
| 000714 | clears the text layer |
| 0007da | reads the start and coin buttons (0e0004) into 080000/080001 |
| 000980 | waits for the next frame (and holds the hidden pause, below): clears 08004c bit 7, then 000988 loops (`btst #7,$8004c; beq.w`) till the vblank interrupt sets it |
| 000a46 | adds 1 to the frame count (08004e) |
| 000a80 | reads the joysticks (0e0002) into held (080016/080017) and new presses (080018/080019) |
| 000d1a, 000d86, 000d56 | starts the sprite list (08b000), puts the objects in it, clears what is left of the last frame's |
| 000ebc | draws one sprite frame |
| 000f28 | asks the sound CPU for a sound (a queue of 16, count at 08745c) |
| 001000-0010c4 | the palette's fade steps: copy 001000, black 001036, grey 001054, a step 0010c4 |
| 001108 | copies the palette buffer (086c5c) to the palette RAM |
| 001158, 0011c8 | the game's fade in and fade out; 01085e and 0108ee are the attract mode's |
| 004e9c | text printer: a0 the string, a1 where in the text RAM (08d800, 0x40 bytes a row); bytes 00-0f set the colour, ff ends, anything else is a character. 46 calls (see Texts) |
| 0016d0, 01a422, 01a460 | animate an object; step its animation list |
| 019fb0 | clears every object (fired things to enemies): 0800a0-084540, the players' 080820-0815a0 in it |
| 01a0cc | a free enemy slot, searched down from 081fc0 (20 slots) |
| 01a12c | a free scene object slot from 0822c0 (40 slots); nothing calls it |
| 01a648 | the enemies' hit test (44 enemy routines call it) |
| 005f16 | the scene objects' hit test |

## Scenes

Scene table 00592e, read by the loader at 00569e-0056d2: 8 bytes a scene (its id
such as 23 for 2-3, the enemy gauge, the players' left and right limits, their y).
After it are two tables of 20 longs: the setup routine of each scene at 0059ce
(called at 00591e) and the routine of each frame at 005a8c. Each scene's colours
are at 040800 + 0x600 × its place (005554, 00572e): 0x200 bytes to 085c3e, then
0x400 to 08603e.

| Scene | Id | Table entry | Setup | Each frame | Enemy script | Background map | Foreground map | Colours | Scene objects (records) |
|---|---|---|---|---|---|---|---|---|---|
| 1-1 | 11 | 00592e | 006982 | 006a26 | 0281d8 | 048000 | 04a800 | 040800 | 17 (006292-006818) |
| 1-2 | 12 | 005936 | 00a134 | 00a1f8 | 02b680 | 048a00 | 04b200 | 040e00 | 53 (009abc-00a070) |
| 1-3 | 13 | 00593e | 00d86a | 00d900 | 031356 | 049c00 | 04c400 | 041400 | 14 (00d46c-00d802) |
| 1-4 | 14 | 005946 | 00c48e | 00c4d4 | 02f5f0 | 049600 | (1-3's) | 041a00 | 7 (00c43a-00c482) |
| 2-1 | 21 | 00594e | 00f50e | 00f642 | 033028 | 04a200 | 04ca00 | 042000 | 40 (00edb0-00f4a8) |
| 2-2 | 22 | 005956 | 00a7ea | 00a860 | 02bebe | 048c00 | 04b400 | 042600 | 6 (00a46a-00a752) |
| 2-3 | 23 | 00595e | 00d1be | 00d24a | 0308d8 | 049a00 | 04c200 | 042c00 | 17 (00cf04-00d1a0) |
| 2-4 | 24 | 005966 | 008828 | 0088d8 | 02a176 | 048600 | 04ae00 | 043200 | 54 (007f80-0086d2) |
| 3-1 | 31 | 00596e | 007270 | 007376 | 028d8e | 048200 | 04aa00 | 043800 | 25 (006c18-00716c) |
| 3-2 | 32 | 005976 | 00b914 | 00b9c8 | 02dfc8 | 049200 | 04ba00 | 043e00 | 32 (00b1dc-00b70e) |
| 3-3 | 33 | 00597e | 00b08c | 00b104 | 02d61c | 049000 | 04b800 | 044400 | 11 (00acee-00afa4) |
| 3-4 | 34 | 005986 | 00ac70 | 00acd0 | 02c9e0 | (3-3's) | 04b600 | 044a00 | 13 (00a996-00ab18) |
| 4-1 | 41 | 00598e | 00974a | 00980e | 02ac20 | 048800 | 04b000 | 045000 | 48 (0090de-009608) |
| 4-2 | 42 | 005996 | 00cd9a | 00ce64 | 0301f6 | 049800 | 04c000 | 045600 | 27 (00c71c-00cc64) |
| 4-3 | 43 | 00599e | 00c212 | 00c29e | 02e9f6 | 049400 | 04bc00 | 045c00 | 17 (00bc70-00bfe0) |
| 4-4 | 44 | 0059a6 | 00dec0 | 00e01e | 032104 | 049e00 | 04c600 | 046200 | 17 (00dd1a-00de86) |
| 5-1 | 51 | 0059ae | 007d18 | 007dd0 | 029826 | 048400 | 04ac00 | 046800 | 34 (007600-007bd0) |
| 5-2 | 52 | 0059b6 | 00e762 | 00e7d6 | 032984 | 04a000 | 04c800 | 046e00 | 8 (00e540-00e728) |
| 5-3 | 53 | 0059be | 00fd02 | 00fd78 | 03375a | 04a400 | 04cc00 | 047400 | 13 (00f8a0-00fcba) |
| 5-4 | 54 | 0059c6 | 010426 | 010492 | 0340e6 | 04a600 | 04ce00 | 047a00 | 6 (00ff8c-01041a) |

- Maps are copied to the background (08c000) by 0055c2 and to the foreground
  (08d000) by 0055f6. Two map slots are unused and blank: 048e00 (where 3-4's
  background would be) and 04be00 (1-4's foreground).
- The setup (00565a) adds 1 to the scene (085c28) and loads it. 005920 then places
  the scene's bonus can (0158ae) and 00547c follows.
- Stage title cards: 04d000 + 0x800 × the stage, read at 0056fe: a background
  map, a foreground map (0x200 bytes each) and a palette (0x400). The card shows
  only in a game, at each stage's first scene (0056da); it holds for as many
  frames as the word at 005784 says (60) or until a button.
- Scene objects (what can be shot to pieces): 0822c0 on, 0x60 bytes each. Their
  frame steps are run by 005d72; tile patch steps by 005bc6; debris by 005e90; what
  they drop by the routines of table 005ef6 (see [Points and drops](#points-and-drops)).
  Falls: 006164 (a sprite sinks), 006206 (tiles put in, then the foreground
  sinks), 00625a (the foreground sinks); sinking itself is 0060e6 and 006198.
- Scene 1-4's routine (00c4d4) only calls 030170. The older routine right after it
  (00c4dc) is dead: see [Unused](#unused-and-cut-content).

### Points and drops

A scene object's record (read by 005adc for tile objects, 005b26 for sprites)
holds the points it gives and the script its hits run:

| Kind | Record |
|---|---|
| tile objects (005adc) | type, hits, x, y, half width, half height (+0-+9); points (+10, a long of BCD digits, into the slot's +40); hit script (+14, into +14); place in video RAM (+18, into +34): 22 bytes |
| sprites (005b26) | type, -, two words (+06, +08), x, y, a word (+0a): 12 bytes; from type 2 on also hits (+12), -, half width, half height, points (+18) and hit script (+22): 26 bytes |

Each time its hits run out (+4c, reloaded from +03), the object runs its hit
script on to the next stop, a word a command: 005b96 (from 005bce) for tile
objects, 005d90 (from 005dc8) and 005e24 (from 005e36) for sprites.

| Word | Command |
|---|---|
| 0000-7fff | tile objects: the next cell of its tiles; sprites: its picture (+08), then a stop |
| ffff | it's gone (type 0); fffe: it stays as it is and takes no more hits |
| fffd y h | its box's y offset and half height (+46, +4a) |
| fffc | tile objects: a stop |
| fffb n | tile objects: n bytes on in video RAM |
| fffa a b c d | debris, in an enemy slot (005e90) |
| fff9 i | a drop: 005ecc calls routine i of the table at 005ef6. Sprites take any other negative word for this, and drop nothing if an enemy broke them (+31 bit 2, set at 00609a and by the enemy move command at 01abdc) |

The drop table 005ef6, 8 routines (its 5th to 7th the same as the 4th):

| Index | Routine | Drop |
|---|---|---|
| 0, 1, 2 | 015204, 015216, 015228 | item 6 worth 1000, 5000, 7000 points |
| 3-6 | 01523a | item 6 worth 10000 |
| 7 | 0151c6 | item 2 |

In bloodbroja the drops are at 006528 (1-1's first object: index 3 on its 12th
hit), 00659e, 00667c, 006710, 00683a, 00686e, 0068a2, 0068d6 and on in the
other scenes' scripts; the editor's Objects tab lists them per object.

The item routines 0151b6-015270 (the same the bonus can's rewards call) are each
`move.b #item, d0; moveq #0, d1` (or `move.l #points, d1`, the long at the
routine's +6, e.g. 01520a); `move.l #animation, d2`; then 015280 puts the item in
a falling slot (01a114, 0815a0 on): none while the enemy gauge (085c21) is 0.
Picked up (0150f6), its points (+40) go to 085c18 and 014f5e adds them to the
score of the player at 085c1c; then by its type (01514e): 1 and 2 a gun (+54 of
the player's slot; +5e, its time, gets 0x18 more, 0x14 for item 2 while
085c26 bit 4 is set, and counts down every 32 frames at 015e66; the gun picks
the shot sound at 017184), 3 a dynamite (+4d, up to 99), 4 a life (+4c); 5
and 6 nothing more. An enemy shot down gives its +40 the same way: a shot that
hits it (01a74a) takes the shot's +4c off the enemy's +4c and sets its +05
(flashes left) to 3, or, with 1 or fewer hits left, shoots it down (01a786).

## Enemies

| Address | What |
|---|---|
| 0182ee | the enemy script, once a frame; 018306 counts the wait down (0859e8) |
| 018324 | runs the script's steps from 0859e4; step formats are in `bloodbro_game.cpp` |
| 0184b4 | a spawn: an enemy into a slot with its type and moves |
| 0184ee | runs each slot's handler (types 01-4f) |
| 0181c2-0182e6 | handler table: a long for each type 00-48, read at 018504 |
| 01aa9e | the moves runner of types 11 and 12 (most spawns) |
| 01a9fe | its command table (commands 01-27); the body table (box, points, hits) at 01ab42 |
| 018880 | fires an enemy's bullet: type 04 in the fired slots (operand 018889); called by moves commands 14, 20, 21 and 25 (01ae42, 01b28e, 01b38a, 01b78a) and by types 18 (01c5e4) and 1a/1b (01cbd4) |
| 018984 | throws type 08 in an arc (operand 01898d), by moves command 22 (01b428) |
| 01a2c4 | fires an enemy's bullet list (pointer at +50 of the slot; frames to the next entry at +33) |
| 01a0fc | an explosion in the fired-things slots (0800a0) |

Other moves runners: 01541c, 01bb6a, 01c6ee, 01cefa, 01e24a, 01f17a, 020e4a. A bullet
list is 10 bytes an entry (type, wait, dx, dy, vx, vy; type 0 ends it). Lists in
use: 01c37e (type 18, set at 01c280), 01d81e and 01d9d8 (type 1f, 01d73c/01d74e),
021012 and 02126c (the 2-4 boss, 0216f6/021700), 027d4a (027b60).

Handlers by type (table 0181c2):

| Handler | Types |
|---|---|
| 0182e6 | 03 04 06 0b 0e 0f 10 33 34 42 43 46 47 48 |
| 018568 | 01 |
| 018634 | 02 |
| 018700 | 05 07 08 09 0a |
| 018798 | 0c |
| 0223bc | 0d |
| 01aa9e | 11 12 |
| 01bbaa | 13 14 |
| 01bd78 | 15 16 |
| 01c0f4 | 17 |
| 01c3fc | 18 |
| 01c846 | 19 |
| 01ca70 | 1a 1b |
| 01cc78 | 1c (the 5-4 boss's keg) |
| 01ce3a | 1d (the rolling barrel) |
| 01d062 | 1e |
| 01d49a | 1f |
| 01db42 | 20 |
| 01f1aa, 01f41a, 01f58a, 01f85c, 01fa4a, 01fc2e, 01fe0c, 01ffea, 0201c8, 0203b0, 020484, 020724, 02094c, 020a7e | 21, 22, 23, 24, 25, 26, 27, 28, 29, 2a, 2b, 2c, 2d, 2e |
| 01c024 | 2f (a bull nothing sends: see [Unused](#unused-and-cut-content)) |
| 01c920 | 30 |
| 01df82 | 31 |
| 01e14a | 32 |
| 01541c | 35 36 37 |
| 01572a | 38 (the bonus can) |
| 015b20, 015bf8, 015ca2 | 39, 3a, 3b |
| 02056a, 020828, 020b44, 020cc0 | 3c, 3d, 3e, 3f |
| 015644 | 40 |
| 01e2be | 41 (the red bird) |
| 01e836 | 44 |
| 01ec84 | 45 |

### The red bird

Type 41 isn't in any scene's script. Each scene's routine calls 01e7ac, which
counts down the word at 0859f0. The scene's setup sets the first delay there and
the interval at 080088 (1800 frames; 3600 in a boss scene). When it runs out, a bird
comes for each player in (type 41 in a slot from 01a0cc) and the timer gets
another 1200 frames for each. Birds stay until shot, so their number grows the
longer a player waits. None come once the enemy gauge is empty (085c26 bit 6).

### The bonus can

Type 38, the can that gives a reward when it's shot about. 0158ae puts one in
each scene, from the records at 01594e: 20 of 8 bytes (type, attribute, colour, x,
y, depth, first reward, later reward; type 00: none). Scenes 1-3 and 2-3 have none.
Its handler is 01572a and its hit test 015a4c, which reacts only to gunshots
(shot type 4, made at 018024; dynamite is type 8, made at 01807a, and does
nothing to it). Every seventh hit, 0159ee gives the reward from the table at
015a1c, indexed by the record's first reward the first time and its later
reward after that:

| Index | Routine | Reward |
|---|---|---|
| 0-4 | 0151b6, 0151c6, 0151d6, 0151e6, 0151f6 | item 1, 2, 3, 4, 5 |
| 5-11 | 015204, 015216, 015228, 01523a, 01524c, 01525e, 015270 | points: 1000, 5000, 7000, 10000, 20000, 50000, 70000 |

The records use only 0, 1, 3, 8 and 9. Types 24-29 also throw cans (019914).

0158ae is called from one place, 005920, right after the scene's setup. It
takes a free enemy slot (01a0cc, from 081fc0 down), then the record by the
scene's place (085c28); its body from 0158ce copies the record in and points
the slot at its rewards. The editor's Database puts more cans in a scene
through a block of its own that this call goes to (see
[the editor's page](../editor.md#bonus-cans)).

### Bosses

- Gauge: 0173de, from the table at 01743c by the stage (017442 at the top
  difficulty level, below). Music by the stage: 015f62.
- 2-4: its states cycle through 020ef4 (4 bytes each, 0xffff ends, read at
  0214c6). In state 2 (0216d8) it fires the bullet list 02126c at the top level
  and 021012 otherwise.
- 5-4 (type 50 in slot 0818a0): it picks its next state at random from the 16
  bytes at 02802c (at 027ffa; 4 of them are 5). State 5 (0277d0) throws the
  keg, type 1c, at its animation's step 9 (02818a).
- Boss part setup that nothing calls: 024c4a.

## Players and shots

| Address | What |
|---|---|
| 080820, 080ee0 | player 1 and 2 (lives at +4c, dynamite at +4d) |
| 015e20 | the players' routine each frame |
| 015da0, 015de0 | the state tables of player 1 (state at 080850) and player 2 (080f10) |
| 017fde | the shots each frame: 0808e0 (player 1) and 080fa0 (player 2), 16 each |
| 018818-019d74 | shot speed and direction tables |
| 016dea | state 34: the cheer at a scene's end |
| 016eca, 016f2a | state 38: after an x-4 boss (player 1, player 2) |
| 017312, 017370 | the walk off after a scene, along the paths at 017448 (player 1) and 017498 (player 2) |
| 016052 | puts player 1 in: its colour 1 (operand at 016066), its first frame from 001d62 (operand at 016070) |
| 0160ce | puts player 2 in: its colour 2 (operand at 0160e2), its first frame from 001ec6 (operand at 0160ea) |
| 001c68-001dcf, 001dd0-001f31 | the animation lists of player 1's character and player 2's: the same animations in the same order (the n-th list of one is the n-th of the other, 0x168 on, 0x164 from the walk lists at 001d44 and 001ea8) |
| 005826, 0058c6 | the scene setup puts each player's crosshair in: `move.w ($1b66).l,$80888` (player 1's, object at 080880, frame at +8) and `move.w ($1b78).l,$80f48` (player 2's, object at 080f40), colour 0; the crosshair's shape is the side's, not the character's |
| 001b66, 001b78 | the crosshairs' animation lists: 006a 006b fffa (player 1's) and 006c 006d fffa (player 2's), two frames each, one after the other every 8 frames; pens 0-2 (player 1's) and 5-7 (player 2's) of palette 0 |
| 016052-017e20 | each player's code (a copy each) and the walk-off records name its own lists, 19 each; the scene setup copies the first frames too (operands at 0057f6 and 005896) |

## Rank and difficulty

- 08000c is the difficulty level now, not the DIP switch: it starts at the DIP's
  value (08000a, through the table at 004c92: Easy 0x00, Normal 0x14, Hard 0x28,
  Very hard 0x3c; at 0149ac), goes up by 0x14 each time the timer at 080060 runs
  out (014b18, to 0x3c only from 2-2 on), and down by 0x14 at each death
  (014a84). The demos set it to 0x3c (012d22). So the game's tests for 0x3c are
  tests for the top level, which a long game reaches on any setting.
- The rank (08005a) is set as a scene begins (014a32) from the table at 014828,
  by the scene and the level (more with two players); it goes up by 1 every
  08005c frames (table 0148c8, by the stage). 014ae6 counts the timers down.
- Read by: script steps f4, the moves branch at 01a228, bullet speed 019dd8, enemy
  speed 01ae6e and 01b45a, the fire delay 01bb42.

## Game flow

| Address | What |
|---|---|
| 010772 | the title's Starts, each frame of the attract screens (from 01074c, after the frame's wait): P2 Start (080000 bit 4) with two credits (08002d) or free play (08002a bit 7) brings both players in (080058 = 0x87, 019fb0, 016052, 0160ce, scores 085be4 and 085bf6 0, 08003e counted); else P1 Start (bit 3) with a credit, two if 08002a bit 6 is set, brings player 1 in (080058 = 0x81, 019fb0, 016052, 085be4 0, 08003c counted); the credits taken (sbcd at 01084c) and 085aea bit 7 set: the attract leaves for 0144f2 |
| 0144f2 | the start button: the title fades out, the game begins |
| 01451e | each scene: its setup (00565a), its music (sound 10, at 0057b2), fade in (014584) |
| 0145aa | the play loop, until 080058 bit 6 |
| 015f0c | the enemy gauge is empty (085c21 = 0): sounds 03 and 13, the players cheer |
| 0173d4 | the players are off screen: 080058 bit 6 |
| 014686 | the scene fades out |
| 01472c | 5-4 (085c29 = 54)? Then the ending (0147b8), else the next scene |
| 0147cc | no players left: sound 16, fade out, back to the attract mode |
| 014b56 | name entry, each frame of the play and the ending |

## Attract mode and demos

The attract loop is at 0106c6. Each screen sets 085aeb, and a coin (085aea bit 7)
leaves for the game (0144f2):

| 085aeb | Routine | Screen | Its data |
|---|---|---|---|
| 0 | 010e86 | high scores | maps, palette 010b8e, colour cycles at 01098e-010e86 |
| 1 | 01123e | notice | its first instruction skips the hidden scene select and the warning (0112f6) |
| 4 | 011da0 | TAD logo | a text layer screen at 011582-011d82 |
| 2 | 012a0e | title | maps, palettes 0125a2 and 0127a2, text 01220a and 0122fa, at 011e0a-012862 |
| 1 | 012b88 | a demo | below |

- The hidden scene select (behind the skip at 01123e): hold up, right and both
  buttons (input 0x39); its keys at 011294, its last scene at 0112ba.
- Demo pick (012b88): n = 085aea & 3 gives the scene from the 4 bytes at 012b84
  (1-1, 2-3, 3-2, 2-4) and the input from the 4 longs at 03bff0. Not random: they
  take turns.
- Demo setup 012cc4: level 0x3c, random seed 0x12345678, two players; 012c82
  restores them. Input playback 012dc8; the loop at 012c06 runs until input
  0xffff.
- Demo inputs (input word, frames word): 03c000 (1632 frames), 03d000 (1476),
  03e000 (2273), 03f000 (1307). Each had a 4 KiB buffer; the rest of each is
  leftover.

## The ending

0147b8 sets 085c29 = 55 and calls 01323c. Music 1b (01330c), then six pictures,
each faded in, held (the byte at its hold, counted in 0859ed) and faded out. No
button skips it.

| Picture | Routine | Hold (frames) at | Maps |
|---|---|---|---|
| 1 | 01344c | 01344f (150) | background 04f800, 04fa00 or 04fc00 |
| 2 | 01353e | 013541 (50) | background 04fe00; foreground 050000, 050200 or 050400 |
| 3 | 0135e8 | 0135eb (50) | background 050600; foreground 050800, 050a00 or 050c00 |
| 4 | 013866 | 013869 (200) | background 050e00, foreground 051000; scrolls |
| 5 | 013a20 | 013a23 (200) | foreground 051200 and a text page |
| 6 | 013ade | 013ae1 (100) | waits for the name entry, then back to the attract mode |

- Which of the three maps: 0859ec, set at 0132b4: 0 both players, 1 player 1
  alone, 2 player 2 alone (only when player 1 dropped out of a two-player game).
- Text pages: 013b82, 013d18, 013eae, 014044, 0141da, 014370, 386 bytes each
  (a colour byte, 384 characters, 0xff), printed by 013b6e, 013d04, 013e9a, 014030,
  0141c6, 01435c to 08dc00.
- Palettes 012e00 and 013000.

## High scores and name entry

- Default table at 010d8e: 20 entries of 8 bytes (score in BCD, 3 letters, area).
  010f36 (called once, from 000442) copies it to 085b44 at power on, its best to
  085c14 (010f48: the HI that 0052fa draws, raised by 014fd6), and the top line's
  text from 010e2e to 085b04. The programs keep the table between runs over these
  copies (bloodbro.md, High scores kept between runs).
- Name entry 014b56: 014d00 compares with the table's last (085bdc); the clock is
  the byte at 014d35 (0x60: 60 seconds in BCD), the idle limit at 014d41 and 014ddc;
  input 014d5a; 014e74 puts the name in.
- What is ranked is a player's record (085be4 for player 1, 085bf6 for player
  2), not its score (the player's +40: 080860, 080f20). 014b56 looks at it, once,
  when bit 5 of the player's +1 (080821, 080ee1) is set: by the player's end
  (016d92, 016dbe) or by the ending (013260, 01329c). A player's start clears the
  record (004df0, 004e90; the title's 0107d6, 0107e0 and 01083e); it takes the
  score, if that is the higher (`cmp.l`, `bcs`), in the continue screen's first
  frame (016aac-016ab8, 016bc4-016bd0) and at the ending (013266-013272,
  0132a2-0132ae).
- A fault of the program: the continue screen (016a62 for player 1, 016b7a for
  player 2) tests *Allow Continue* before that (016a6c and 016b84: `btst #6,
  $80002`), and at No goes (016a74, 016b8c) to the player's end at 016b74 and
  016c8c, past the copy. The record is still 0 when the name entry looks, in the
  same frame (014d00: not past the table's last), and so without continues no
  score is ranked but that of a game played to its end. These programs see to the
  record themselves then (bloodbro.md, A score ranked without continues).

## Hidden and debug code

- Hidden pause and frame step in 000980: on when 080048 bit 7 is set and there
  are no credits (08002d). The boot DIP screen sets it: hold a button at power on,
  then press P1 up, down, right, left, B1, B2, B1, B1+B2. In play, P1 Start
  pauses; P2 Start runs 08004b frames.
- Sprite viewer 001456 (its loop at 0014c6) and animation sandbox 001906 (its loop
  at 001992): endless loops that nothing calls.
- Rank line 0148f0 (its strings at 01497c): prints the level, the scene, the
  restarts, the timers and the rank at row 27. Nothing calls it.
- Demo recorder 012d80 and its start 012c98. Nothing calls them.
- The editor's Debug and Attract windows patch these in.

## Unused and cut content

| Address | What |
|---|---|
| 001438-001b64 | the debug viewer and sandbox, their helpers |
| 00143c | writes 0xffff to 0c00c0 and 0c0080: not on this board (on Cabal's, 0c0080 is the flip latch) |
| 004ed6, 004efe | printers of the big fonts: 004ed6 a 16 x 16 letter, 2 x 2 characters from 100 + (letter - 0x41) × 4; 004efe a 32 x 32 one, 4 x 4 from 180 + (letter - 0x41) × 16. Both would draw this ROM's fonts right; nothing calls them |
| 004faa, 004fba, 004fde | hex and decimal number printers for the debug code (004f9e is used by the HUD) |
| 000a4e, 000fe8, 001018, 00108c, 01075c, 01a12c, 024c4a | a wait, palette copies, a fade, an attract wait, a slot search, a boss part setup: no callers |
| 00c4dc-00c71c | scene 1-4's older routine of each frame: three objects break and drop pieces. Alone, the boss never comes |
| 011242-011528 | the hidden scene select, a coin count screen (01149e prints 03ffe0) and the warning screen, with their strings |
| 01101e-01123e | the warning's text layer block |
| 016f90, 017006 | player state 3c, which nothing sets |
| 01c024-01c0f4 | type 2f: a bull walking along the ground, with no hit test; no script sends it (with 1-1's step at 0281fc as 2f, not 1d, it walks in 1-1) |
| 01abcc | moves command 06 (used in 3-1); 01ac1c: command 0c, used by no list |
| 01efcc-01f136 | a bullet list, a copy of 01d9d8, that nothing points to |
| 02cbd6, 02cc6a, 02d1e8, 02d3c4, 02d3f0, 02d41c, 02d478, 02f9b8, 02fa16 | complete enemy moves lists that nothing points to (and children 02f9da, 02fa38) |
| 0151f6, 01525e, 015270 | can rewards no record uses: item 5, 50000 and 70000 points |
| 008bcc, 025a68 | palette words and a frame list nothing refers to |
| 03ffe0-03ffff | a 32-byte title string printed by the coin count screen. Half erased: `2j` is 0xff from offset 1fe00 (CPU 03fc01) to its end, so only the even characters remain |

## Leftovers

| Addresses | What |
|---|---|
| 034e4a-03bff0 | an image of uninitialised RAM (a half of 0x00, a half of 0xff, stray bits) |
| 03c938-040000 | the unused tails of the four demo buffers (with the title string above) |
| 05e9d8-060000 | noise: matches the tails of other sets' demo buffers in places, likely the power-on contents of the development RAM |

## Data formats

- Sprite frames: two tables of longs, the address of each frame's record:
  051600 (frames 0-8ff, 2304 of them) and 05a970 (frames 1000-13ff, 1024).
  000ebc draws one. 2809 records (053a00-05a970 and 05b970-05e9d8), several
  frames to some. A record is pieces of 4 words: dx, dy (signed, from the
  object's place), attribute, tile. Attribute bits: 4000 flip y, 2000 flip
  x, 1000 the last piece, 0800 behind the foreground, 0380 width - 1, 0070
  height - 1 (in tiles of 16 x 16, numbered down each column), 000f colour.
  The tile is the word's low 13 bits.
- Spare frame numbers: 215 of frames 0-8ff point at the empty record 053a00
  (one piece, tile 0, the last), and 306 of frames 1000-13ff at frame 1000's
  record 05b970. The editor writes new records into the fill from 060000.
- Animation lists: 699, one after another from 001b66 up to the colour
  table at 003d0a (a word each, the debug viewer's). Each is frame numbers,
  up to a 0 (it stays on its last frame) or a negative word (it goes back
  that many bytes, from the word after it). 01a460 steps an object's list
  (its slot's +14 the pointer, +11 the frames a step, +08 the frame shown;
  at a 0 it sets bit 6 of +10). 306 stop, 392 loop on themselves, and
  one goes back to a place before it. 001b1a goes back to the start of the
  list, 001b2e to the one before, 001b50 to the next (the animation
  sandbox's keys); the sandbox starts at 0022da.
- Enemy scripts and moves: 0281d8-034bf6. The editor's Enemies window shows their
  steps; `bloodbro_game.cpp` has the formats.
- Boss data, 020ef4-02802c: moves 020ef4, 021a76, 025124; paths 0230c6 and
  023168; tile blocks 022c4e; palettes 0219b6 and 026692; map 0266f2.
- Bullet and debris lists: 01c336-01db42 (read by 01a2c4, 01a384 and 01a508).

## Work RAM

| Address | What |
|---|---|
| 080000, 080001 | start and coin buttons: new presses, held (bit 3 P1 Start, 4 P2 Start) |
| 08000a, 08000c | the difficulty: the DIP's, and the level now |
| 08002d | credits |
| 080048 bit 7, 08004b | hidden pause on; frames a step runs |
| 08004e | frame count (word) |
| 080052, 080054 | random byte; random number |
| 080058 | game flags: 7 a game is on, 6 the scene is cleared, 2 both players in, 0 player 1 alone |
| 08005a, 08005c, 080060 | rank; frames between its steps; frames to the next level step |
| 080088 | the red bird's interval |
| 0800a0 | fired and thrown things, 20 slots |
| 080820, 080ee0 | player 1, player 2 |
| 0808e0, 080fa0 | their shots, 16 slots each |
| 0815a0 | falling things, 8 slots |
| 0818a0 | enemies, 27 slots of 0x60 bytes |
| 0822c0 | scene objects, 0x60 bytes each |
| 0859e4, 0859e8 | the enemy script's step and wait |
| 0859ec, 0859ed | the ending's map choice; its hold count |
| 0859f0 | the red bird's timer |
| 085aea, 085aeb | the demo count (bit 7: a coin); the attract screen |
| 085aee | the demo's input pointer |
| 085b04, 085b44 | the top line's text; the high score table (kept between runs by the programs) |
| 085c14 | the HI score (BCD), the table's best at power on |
| 085be4, 085bf6 | player 1's and player 2's record: the score the name entry ranks (BCD) and the name as entered, 0x12 bytes each |
| 085c18, 085c1c | the points being given (a long of BCD digits) and the player they go to: 014f5e adds them to its score |
| 085c22 | kills, 0 to 2 round: an enemy shot down adds 1 (01a7c4, 01a874) as its move becomes 16 (from 12-16), 1b (a shot) or 1c (dynamite) |
| 085c20, 085c21 | the enemy gauge: full, left |
| 085c24 | the first scene: a new game begins at the one after it (0xff: 1-1) |
| 085c26 | scene flags: 6 the gauge is empty, 4 and 7 the boss's gauge |
| 085c28, 085c29 | the scene: its place (from 0), its id |
| 085c3e, 08603e, 086c5c | palette buffers |
| 086c5a | the fade (1-3 while fading) |
| 087800-08ae00 | unused by the game (the editor's demo recorder keeps its data there) |
| 08b000 | the sprite list; the stack grows down from it |

## Limits

How many things the program keeps at once, and where it stops.

| What | How many | Where |
|---|---|---|
| sprite list entries | 256 of the board's 512 (08b000-08bfff, 8 bytes each; an entry is up to 8x8 tiles) | `cmpa.l #$08b800, a6` after each entry: 000eac (operand 000eae) in 000e64, 000f12 (operand 000f14) in 000ebc |
| objects drawn | 64 slots at 0800a0 (fired things, players, their shots, falling things) and 67 at 0818a0 (enemies, scene objects) | 000d92, 000db8; the 67 go through 320 depth lists (084fd4) with 66 links (0857d4) |
| enemies | 20 slots for the script and the red bird (01a0cc, down from 081fc0) and 7 more (01a0e4, up from 082020; called at 024dea and 024eda) | with none free the script waits a frame and tries again (018310-018318): no enemy is lost |
| scene objects | 92 (0822c0-084540): the first 40 drawn as sprites, those after them tile objects | each scene's setup puts its own in |
| fired and thrown | 20 (01a0fc) | |
| players' shots | 16 each | |
| falling things | 8 | |

Measured on bloodbroja: 50,000 frames of attract mode, with its four
two-player demos at Very Hard, used at most 72 sprite list entries. Both
operands set to 08c000 give the whole 512, on the board too. The slot counts
are set by where the tables sit in work RAM (one right after the other) and by
the loops that walk them (their dbra counts): more slots means moving a table
(087800-08ae00 is free) and changing every loop that walks it.

## Sound (bb_07 and bb_08)

- `bb_07` is Seibu's usual sound program. The Z80 sees 0000-1fff of the file, and
  bank 0 (selected at reset) is the file's second half at Z80 8000-ffff, so in
  bank 0 a Z80 address is the file offset.
- Bank 0 header at 8000: instruments at 8010 (110 of 40 bytes), the command table
  at 9140 (112 entries of 20 bytes; type & 7: 1 music, 2 FM effect, 5 or 6 a sample),
  sequences at 9a00-e332.
- The 68000 sends sound codes through 000f28 from 132 places. It sends only the
  play command (80); the Z80's handling of the others (81, 84...) never runs.
- `bb_08`: 27 sample phrases in the MSM6295's table at 0000-03ff, data from 0400.
  Phrase 23 is in no sequence.

Every byte of both, as found by playing every sound code 00-ff on the sound
board alone (music to 4 minutes) and tracing the Z80's fetches and reads:

| `bb_07` offsets | What | Bytes |
|---|---|---:|
| 0000-147f | the Z80 program, code and its tables: 4360 bytes ran or were read; 888 never were: 0031-006f (padding and the NMI handler at 0066), the commands the 68000 doesn't send (from 0252), and cases no sound reaches (the most at 05d3-06f6, 292 bytes) | 5248 |
| 1480-1fff | fill (ff) | 2944 |
| 2000-7fff | fill (ff). Only bank 1 shows it (at Z80 a000-ffff); of all of it the trace read one byte, 7709 | 24576 |
| 8000-800f | bank 0's header: the places of the tables below and the instrument count | 16 |
| 8010-913f | 110 instruments of 40 bytes: 66 used. Never used: 00, 01, 04-06, 08, 09, 11, 17, 20, 23, 29, 2a, 2b, 32, 34, 37, 3a, 3b, 3f, 44, 49, 4b, 4c, 4f-54, 59, 5a, 62-6d | 4400 |
| 9140-99ff | the command table, 112 entries of 20 bytes, every entry read; 1697 bytes are slots of channels the sound leaves unused | 2240 |
| 9a00-e332 | sequences: all read but 48 single bytes | 18739 |
| e333-ffff | fill (ff) | 7373 |

That is 8.0% program, 38.8% bank data and 53.2% fill.

| `bb_08` offsets | What | Bytes |
|---|---|---:|
| 00000-003ff | the phrase table: 128 entries of 8 bytes, 1-27 used (start and end), the rest 00 | 1024 |
| 00400-1e320 | phrases 1-27, one right after the other: 1 at 00400, ... 23 at 1c320-1c960 (unplayed), ... 27 at 1daf0-1e320 | 122657 |
| 1e321-1ffff | fill (88, silence for the MSM6295) | 7391 |

## Text characters (bb_05 and bb_06)

Character n is 16 bytes at n × 0x10 in both chips (`bb_05` planes 0-1, `bb_06` planes
2-3).

| Characters | Offsets | What |
|---|---|---|
| 000-0ff | 0000-0fff | 8 x 8 characters; the printer (004e9c) takes ASCII codes: 20-7e the letters, a0-fe the same bold (a few signs differ), 00-1f and 80-9f the HUD's pieces |
| 100-17f | 1000-17ff | a 16 x 16 font, 2 x 2 characters each, column by column: A-Z ! ? & and the name entry's space, rub and end (32 letters) |
| 180-33f | 1800-33ff | a 32 x 32 font, 4 x 4 characters each: A-Z ! ? (28 letters). A letter is four 16 x 16 quarters, each column by column, the quarters column by column too (004efe's order: top row +0 +2 +8 +a) |
| 340-3ff | 3400-3fff | whole words as characters |
| 400-4ff | 4000-4fff | pieces of pictures the text layer shows |
| 500-5ff | 5000-5fff | pieces of pictures, some never shown |
| 600-67f | 6000-67ff | a second 8 x 8 font, each letter at 600 + its ASCII code; never shown |
| 680-6df | 6800-6dff | 16 x 16 letters, 2 x 2 characters each; never shown |
| 6e0-88f | 6e00-88ff | pieces of pictures the text layer shows |
| 890-fff | 8900-ffff | filler: a 16 x 16 box in 4 characters, 475 times over |

### Texts

The strings 004e9c prints, found by its calls: each loads the string into a0
just before (lea abs.l, or lea d16(pc) where noted), and mostly where it goes
into a1. A string loaded by a long can move: the editor's Texts window puts a
longer one into free space and changes the long. Where it goes moves the same
way: the long of `lea abs.l,a1` (at the lea + 2) is its text RAM address,
08d800 + row * 0x40 + column * 2, and the editor writes a new one there. Of the
51 strings in bloodbroja, 33 have such a lea; the rest go on from where the
string before ended (a1 left by the printer) or get a1 some other way.

| Strings | Printed by | What |
|---|---|---|
| 0046c8-004d3a (27) | 0046c0-004d26 | the DIP switch screen's labels and settings |
| 005504 (pc) | 005522; 00554e clears it with 004eb6 | the stage card's word before the number |
| 010e6e (pc) | 010eae | the high score table's header |
| 0114ac-01151e (9) | 0112d6-0114a4 | the coin count screen's labels and the hidden scene select's prompt |
| 0129a2, 0129c0 (pc) | 012aa4, 012ab4 | the title's two company lines |
| 013b82-014370 (6) | 013b7a-014368 | the ending's text pages (see The ending) |
| 01497c-0149a3 | 01490c | the rank line's difficulty names: 4 of 10 bytes, picked by 08000c / 2 |
| 03ffe0 | 0114a4 | one character of the ROM's last bytes (the coin count screen) |

### HUD

The HUD is on the text layer too (08d800, 32 characters a row; rows 2-29 are on
screen), drawn by a routine for each part that loads where it goes with
`lea abs.l,a1`. 014fe2 (from 0145f6) draws it all; 014f0e (from 004dea, 004e8a,
014522) draws the scores, lives and dynamite again as they change. The editor's
HUD window moves a part by changing its leas and the other places below.

| Part | Routine | Its leas | Cells | What it draws |
|---|---|---|---|---|
| TOP | 0052ec | 0052ee | row 2, columns 11-20 | 0006 0007, then 085c14's 8 digits (0052ba) |
| 1UP score | 005304 | 005306 | row 2, 0-9 | 1002 1003, then 080860's |
| 2UP score | 00531c | 00531e | row 2, 22-31 | 2004 2005, then 080f20's |
| 1UP lives | 005334 | 00533e, 00536e | rows 28-29, 0-2 | 1364 for each life but the one in play (08086c), three a row |
| 2UP lives | 00539e | 0053a8, 0053d8 | rows 28-29, 29-31 | 2364 for 080f2c's, right to left: its leas point one past each row |
| 1UP dynamite | 005408 | 00540a, 005418, 005426 | rows 25-27, 0-1 | 1360 1362 over 1361 1363, then 08086d's 2 digits |
| 2UP dynamite | 005442 | 005444, 005452, 005460 | rows 25-27, 30-31 | the same in 236x, then 080f2d's |
| Enemy gauge | 00547c | 00547e | row 28, 4-28 | FOE (0365-0368), then 0369 for each two left (085c21), 036a for an odd one, 036b for the rest of the full gauge (085c20) / 2: up to 21 |
| Credits | 00526a | 00526c | row 29, 12-18 | FREE PLAY (0398-039c) with 08002a bit 7 set, else CREDIT (036c-) or CREDITS (0371-) and 08002d's 2 digits; from 004d48 and 0050fa (title and attract) |

Other places that hold these cells:

- 01463c-014670 keeps the lives' second rows (08df40-08df44, 08df7a-08df7e) in
  085c08-085c12 while 014680's loop runs (080058 bit 6; 0054d8 keeps the top line
  too); 014532-01456c and 01477a-0147b4 put them back.
- Name entry: 014b7a-014b94 and 014c4e-014c68 blank the dynamite (move.l #0);
  014b98 and 014c6c point the name at 08df40 and 08df7a (where the lives were).
- 017424 and 034de0 blank the gauge's bars (lea 08df10, 21 characters, 004ecc)
  before 00547c draws it.
- The top line: 010f52 copies its picture, 32 words at 010e2e (1UP, TOP and 2UP
  with zeros), to 085b04 at power on; 0054d8 keeps row 2 there (from 014636 and
  0147d6) and 0054ee puts it back on the attract screens (010eb8, 012ada,
  012bd8, 01333e). Only row 2 comes back there: the live scores (080860,
  080f20) are zero by then. A part moved along row 2 moves in the picture
  too. Once TOP, 1UP or 2UP leaves row 2, the editor makes copies of 0054d8
  and 0054ee in free ROM (their first lea a jmp to the copy): each copies
  the three parts' 10 cells, from and to where each is, to and from the
  columns its letters have in the picture (085b04 + 2 x column), and the
  picture stays as it is. Without room it falls back to taking the part out
  of the picture.
- 0053e6, in 2UP lives, writes its blank with `(a1)+` where the rest go `-(a1)`:
  with 4 lives or fewer the blank lands on 08df80 (row 30, off screen) and the
  next two one cell late, so 08df7a and 08df7c are never blanked. The editor sets
  it to `-(a1)` (333c) when it moves the part, where the stray blank would show.
- The dead debug code at 0017dc-0017fa, 0015ec and 004698 writes on rows 2, 28
  and 29 too; nothing calls it, and the editor leaves it.

## Tiles in use (bb_05, bb_06, the bk and obj ROMs)

Which characters and tiles the game shows, found by tracing every cell of the
three tile layers and every sprite, frame by frame, through 40000 frames of the
attract mode and a whole one-player game to the ending and on (the agent playing
player 1), then adding what the ROM's tables name that those runs didn't show:
the sprite frames of both frame tables, and the ending's maps for the other two
ways it can end (both players, player 2 alone). Filler is a tile of one pen, or
one of a picture repeated 4 times or more among the unused (placeholder boxes).
What is left is art nothing in the program draws.

| ROM | Tiles | Shown | Named by a table only | Filler | Left over |
|---|---:|---:|---:|---:|---:|
| `bb_05` + `bb_06`, text characters 000-fff | 4096 | 839 (20.5%) | 0 | 2121 (51.8%) | 1136 (27.7%) |
| bk ROM 00000-7ffff, background tiles 000-fff | 4096 | 3663 (89.4%) | 5 (0.1%) | 172 (4.2%) | 256 (6.2%) |
| bk ROM 80000-fffff, foreground tiles 000-fff | 4096 | 2991 (73.0%) | 81 (2.0%) | 695 (17.0%) | 329 (8.0%) |
| obj ROM, sprite tiles 0000-1fff | 8192 | 6510 (79.5%) | 1569 (19.2%) | 24 (0.3%) | 89 (1.1%) |

A character n is at n × 0x10 in both text chips; a background tile t at t × 0x80
of the bk ROM and a foreground tile t at 80000 + t × 0x80; a sprite tile t at
t × 0x80 of the obj ROM.

- Text characters by part (see [Text characters](#text-characters-bb_05-and-bb_06)):
  000-0ff 46 shown, 173 not (the runs don't open the DIP switch screen, whose
  labels use some of them); 100-17f and 180-33f none (the 16 x 16 and 32 x 32 fonts, whose
  printers 004ed6 and 004efe nothing calls); 340-3ff 45 shown of 192; 400-4ff 240
  of 256; 500-5ff 84; 600-6df none (the second 8 x 8 font and the 16 x 16
  letters); 6e0-88f 424 of 432; 890-fff filler.
- Background, left over: 00f1-00f9 (a name label), 0302-0309, 0787-0793,
  07c0-07e6, 0c19-0c72, 0c9d-0ca8, and 85 tiles in shorter runs. Filler: 0f86-0fef
  and 66 more. Named only by the ending's other maps: 0f59, 0f5f, 0f82-0f84.
- Foreground, left over: 0010-0017 (a name label), 0258-0263, 0265-027e,
  0390-03a3, 03a5-03b6, 05e7-05f4, 05f7-0603, 062b-06a3, 06a5-06c8, 0781-07a7, and
  22 in shorter runs. Filler: 03b7-03ff, 0aaa-0b22, 0b90-0bfe, 0f12-0ffe and more.
  Named only by the ending's other maps: 81 tiles from 0e50.
- Sprites, left over: 0010-0017 (a name label), 1530-1539, 17a4-17b7, and 51 in
  shorter runs. The 1569 named only by a table are pieces of frames the runs
  didn't show.
