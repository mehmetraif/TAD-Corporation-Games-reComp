# Blood Bros. hardware, as this project runs it

TAD Corporation, 1990; board BLOOD BROTHERS-A, made by Seibu. Sources: MAME's
`bloodbro.cpp`, `seibu_crtc.cpp`, `sei021x_sei0220_spr.cpp`, `seibusound.cpp`
and `okim6295.cpp` and the PCB notes in them (see NOTICE). The code is in
`src/boards/bloodbro/` and `src/machine/seibu/seibu_opl_sound.*`.

## Clocks and timing

| Part | Clock |
|------|-------|
| 68000 (main) | 20 MHz / 2 = 10 MHz |
| Z80 (sound) | 7.15909 MHz / 2 = 3.579545 MHz |
| YM3812 | 3.579545 MHz; one sample per 72 clocks = 49,716 Hz |
| MSM6295 | 12 MHz / 12 = 1 MHz, pin 7 high: 7,576 Hz |
| Screen | 59.39 Hz (measured 59.41), 256 lines; 256 x 224 visible (lines 16-239) |

The 68000 runs a scanline at a time (657.7 cycles) and the Z80 follows, as on
Toki. The frame is drawn at line 240, where the vblank interrupt (level 4,
autovector) is raised. It is held until the 68000 takes it.

## Main CPU (68000)

| Address | |
|---------|--|
| 000000-07ffff | program ROM |
| 080000-08ffff | RAM, with: |
| 08b000-08bfff | sprite list, 512 x 4 words |
| 08c000-08c3ff | background layer: 32 x 16 tiles of 16 x 16, `ccccTTTT TTTTTTTT` |
| 08d000-08d3ff | foreground layer, the same (tiles from 0x1000 of the tile ROM) |
| 08d800-08dfff | text layer: 32 x 32 tiles of 8 x 8 |
| 08e800-08f7ff | palette, 2048 x `----BBBB GGGGRRRR` |
| 0a0000-0a000d | Seibu sound link (low byte) |
| 0c0000-0c004f | Seibu CRTC registers |
| 0e0000 | DIP switches (SW1 low byte, SW2 high byte) |
| 0e0002 | P1 up/down/left/right/fire/roll/dynamite bits 0-6, P2 bits 8-14, active low |
| 0e0004 | start 1 bit 0, start 2 bit 4, service bit 12, active low |
| 100000-1fffff | not on the board: native mode's program past the ROM (below) |

CRTC registers used: `1c` disables layers (bit 0 background, 1 foreground,
3 text, 4 sprites); `20`/`22` scroll the background (X, Y), `24`/`26` the
foreground.

## Sound CPU (Z80)

The Seibu sound map as on Toki (see `toki.md`), without the SEI80BU: the ROM
is not encrypted. The 64 KiB sound EPROM's first half is the Z80's
0000-7fff (of which 0000-1fff is visible) and bank 1 of 8000-ffff. Its second
half is bank 0, selected at reset.

## Video

- Characters: 8 x 8, 4 bits per pixel, 4096. Planes 0-1 are in the first
  ROM, planes 2-3 in the second. Colours 1792-2047.
- Tiles: 16 x 16, 4 bits per pixel, 8192 in one mask ROM. The background uses
  tiles 0-4095 (colours 1024-1279), the foreground 4096-8191 (colours
  1280-1535).
- Sprites (SEI0210): 16 x 16 tiles, colours 0-255, 512 entries:
  - word 0: `DYXP--WW WHHHCCCC` (D: disabled; flip Y, X; P: priority; width
    and height in tiles, minus 1; colour)
  - word 1: `---TTTTT TTTTTTTT` (first tile; the next ones run down each
    column, then across)
  - word 2: `-------X XXXXXXXX`, word 3: `-------Y YYYYYYYY` (from 0x180 up,
    negative)
- Order: background (opaque), foreground, sprites, text; pen 15 is
  transparent. A sprite with its priority bit goes behind the foreground. An
  earlier sprite in the list covers a later one.

## Native mode (these programs only)

What tadedit's *Native mode* adds to the board, for mods too big for its ROMs
(`docs/editor.md`):

- The program region grows from 512 KiB to 2 MiB (0xff filled). The 68000
  reads 100000-1fffff from it as ROM (080000-0fffff stay RAM and the chips);
  the editor's free space goes on at 100000 once 000000-07ffff is full.
- The sprite region grows from 1 MiB to 2 MiB: tiles 2000-3fff. A sprite
  word 1 below the tile count (4000) is the tile itself; a higher one keeps
  its low 13 bits, as on the board. Four of the program's frame pieces
  have bits 14-15 set and still read as tiles 0-1fff: in bloodbroja the
  tile words at 0575b6 and 0575be (frame 4af, record 0575b0) and at 0575de
  and 0575e6 (frame 4b3, record 0575d8).

### High scores kept between runs

The board has no battery-backed RAM: at power on 010f36 (called once, from
000442) copies the table at 010d8e to 085b44 (20 scores of 8 bytes: the
score's 8 BCD digits, the name's 3 letters, the area), its best to 085c14
(the HI the HUD draws, 0052fa; a score beyond it goes there, 014fd6), and
the top line's text from 010e2e to 085b04 (the HI's 8 digits are its words
13-20, each a word's low byte). The programs (not tadedit, the headless
runner or the libretro core) keep the table in the saves folder: once
that copy is done (the table, 085c14 and the HI digits all as the program
has them), they put the one kept in its place, its best in 085c14 and the
top line's digits, and again after a reset (F3). They write it out when
it changes (looked at each second) and at the end, as 160 bytes: in
`<set>.hi`, or with four or six players in `<set>-4p.hi` or `<set>-6p.hi`,
a table for each. A file that isn't such a table (20 scores in BCD, the
best first, names of the letters the name entry has) is passed over.

### A score ranked without continues

With *Allow Continue* at No the program ranks no score but that of a game
played to its end: its continue screen goes to the player's end before it
has put the score in the record the name entry reads (085be4, 085bf6; the
places are in bloodbro-program.md, High scores and name entry). So at No
(bit 6 of the program's copy of the switches at 080002), in a game (080058
bit 7: not the attract mode's demo), the board puts each playing player's
score (080860, 080f20) in its record when it is the higher of the two, the
rule of the program's own copy: before each frame's interrupt, with the
68000 in the frame's wait (000980), for the pair picked and, with four or
six players, the pairs put aside. The ROM stays as it is. With continues
allowed nothing is done: the program's own copy is there. Nor is anything
done for a program without that code: the board looks for both players'
test of the switch with the copy past it (`btst #6, $80002`, `bne.w`, and
within 0x80 bytes `move.l $40(a0), d0`, `cmp.l` with the record, `bcs.s`,
`move.l d0` to the record).

### Four or six players

tadedit's *Players* (native mode only) gives the game two or three pairs of
players: 1, 3 and 5 on player 1's side (cowboys), 2, 4 and 6 on player 2's
(Indians). With four, the hooks are the same, for pairs 0 and 1 only. The board keeps what the program has for its two players once
for each pair, and 68000 code in native mode's room runs the program's
play for each pair.

The board, in native mode only:

| Address | |
|---------|--|
| 0e0010 | read/write: the pair (0-2) whose players are in RAM. Writing another swaps its RAM in |
| 0e0012 | read: bit 8 + pair, that pair has something going (a slot in 080820-08159f in use, a name to enter, or a player in); bit 15, pair 1 or 2 has; bit 2 x pair + n, its player n+1 is in |
| 0b0000-0b5fff | pair n's 080000-081fff at 0b0000 + n x 2000, picked or not |
| sprite list, word 1 | top bits 01 or 10: the sprite's colours from palette bank 1 or 2 (pens 256-511, 512-767, at 08ea00 and 08ec00), and bits 0-13 the tile. 00 and 11 are as on the PCB (four of the program's frame pieces have 11) |

The program never writes pens 256-1023: its palette upload (001108)
copies 256 pens each to 08e800, 08f600, 08f000 and 08f200, and its own
writes to the sprite palettes (00eaa8, 0219a0, 02667c) stay in 11 to 14.
Bank 3's pens (768-1023, 08ee00-08efff), which no layer shows, are the
code's own RAM: the copy of palettes 0-2 at 08ee00-08ee5f, the attract
byte at 08ee60, the kept scores at 08ee64-08ee7b.

A pair's RAM: 080000-080001 (the Starts, new and held), 080016-080019 (the
sticks and buttons), 080820-08159f (the two players with their shots,
6c0 bytes each), 085be4-085c07 (their last scores and names as entered),
and bits 0-1 of 080058 (player 1 in, player 2 in). With pair n picked,
0e0002 and 0e0004 read players 2n+1 and 2n+2. Players 3 and 5 put their
coins in the first slot, 4 and 6 in the second.

Where the code goes in bloodbroja's program (it finds the places by their
code; tried on bloodbroja only):

| Address | What runs for each live pair |
|---------|--|
| 010772 | the title's Starts (each frame of the attract screens, from 010752), first a hook (over its `move.b $8002d, d0`): for pairs 1 and 2, each pair's Starts (7da, the pair picked) and, for one pressed whose player isn't in (080820 or 080ee0 clear), the credits as the title's Start 1 takes them (none with free play, 08002a bit 7; two with 08002a bit 6, else one; 08003c or 08003e counted), then, if the game isn't on its way (085aea bit 7 clear), the game begun as Start 1 begins it with pair 0's players out (pair 0's 080058 0x80, 019fb0, 085aea bit 7); then the player in: its 0x6c0 bytes cleared, 080058 bit 0 or 1 and bit 7 (the pair's), its pair's copy of 016052 or 0160ce, its score 0 (085be4 or 085bf6). Back with d0 the credits, as the routine goes on with pair 0's Starts |
| 0145b0 | the play loop's join (4d48): each pair's Starts (7da) and the join's tests, without its texts; one who joins stands 24 pixels (0x18) from their side's player. Pairs 1 and 2 have a copy that puts a player in through the pair's copy of the players' code (the join's calls of 16052 and 160ce, at 004de6 and 004e86) |
| 0145b6, 0145c6 | the sticks (a80), the shots (17fde) |
| 0145c0 | the players (15e20; pairs 1 and 2 their copies, below), with d3-d7 kept around each call (the players' code uses any register); 080058 bit 3 (all walking off) and bit 5 (all down in a continue: a boss starts over, 2ab92) over every pair; the gauge's emptying (15f0c, its cheer, move 34, and after an x-4 boss its pose, move 38) for all. The walk off after the cheer goes beside pair 0's, 5 3 1 2 4 6: the paths (017448 and 017498, a long a scene, each a list of 16-byte steps: frames, facing, x, y, the speeds as longs and the animation, until frames past 7f; 0174e8-017e1f) are in the players' code, so each pair's copy has its own, with each step's x moved out from its player's by as much as players 1 and 2 are apart there, or the depth has them (32 pixels at y 224, 12 at y 136), 32 at most, within the screen. The scene's end (080058 bit 6, from 0173d4 at a walk's end or 016ffc and 017072 at a pose's) waits, while the gauge is empty (085c26 bit 6), until every pair with a player in that cheers or poses has set it, 120 frames at most: the pairs out at 08ee7c (bit n, pair n), the frames waited at 08ee7d |
| 0145de, 013afe, 013b1e, 013b40 | the name entry (014b56), in the play and in the ending's last picture: pair 0's as it was (the bottom line, its players' score and name at 085be4 and 085bf6); then each other pair with a name to enter (080821 or 080ee1 bit 5 in its window) picked, in a copy of 014b56-014f0d of its own. A pair's 085be4 and 085bf6 and its keys are its own, so only where it draws moves: its players enter their names in their HUD blocks, the name 3 letters in (for 014b98 and 014c6c's 08df40 and 08df7a), the clock 8 in (the leas at 014d98 and 014ece, a line over the name, made 10(a1)), the blanks at 014b7a and 014c4e those of the block, and the blinking prompt (0521a and 05242, at 08df46 and 08df6a; called at 014bec and 014cc0, cleared at 014c0c and 014ce0) in the player's lives and dynamite place under the blocks. The copies take the blocks' places from the HUD's code (where the editor moves them). The scores go into the one table (085b44) as players 1's and 2's do |
| 0145f6 | the HUD (14fe2, past its first call): six blocks of 1UP's size, all on top: 1P 2P 3P on the top line (08d880, 08d896, 08d8ac) and 4P 5P 6P on the line under it (08d8c0, 08d8d6, 08d8ec), each with its player's number (1P to 6P, in text palettes 1, 5, 4, 2, 3 and 6: blue, red, green, yellow, magenta, cyan) and score (080860 and 080f20 in the pair's window); the credits (526a) and the continue texts (51b2, 51e6 from 016b48 and 016c60) left out, as the blocks have them; a block of players 3-6 whose player enters a name (+1 bit 5) left as the name entry has it, but its number; players 3-6's lives and dynamite (the game's letters 364 and 361, a ball and a stick), each after its number, on the line under the blocks (08d900, 08d910, 08d920, 08d930). With four: 1P and 2P at 08d880 and 08d8ac, 3P and 4P at 08d8c0 and 08d8ec, their lives and dynamite at 08d900 and 08d92c |
| 0052ec, 005304, 00531c | the program's own TOP and hi score, 1UP and its score, 2UP and its score: an rts each (the blocks draw them) |
| 0054d8 | the top line kept as a game ends (from 014636 and 0147d6): a jmp to code that keeps each player's score (in the pair's window) at 08ee64 + 4 x (player - 1), a long each |
| 0054ee | the top line put back on the attract screens (010eb8, 012ada, 012bd8, 01333e): a jmp to the blocks' code with 08ee60 set, so each block has its player's number and kept score, and players 3-6's lives and dynamite are left out (both rows of blocks come back, not row 2 alone) |
| 014606, 014616, 013b46 | the play's end: it goes on while any pair's player is in, or entering a name; so does the ending's last picture (while anyone enters a name) |
| 01323c | the ending (from 0147c0): each pair's players out to their names, as 01323c-0132b3 does pair 0's (a copy run with each pair picked); then the maps (0859ec): 0 (both) if no one dropped out (080058 bit 2, as it was) or if a cowboy and an Indian are still in (0e0013, by each player's character), else 1 (a cowboy alone) or 2 (an Indian alone); then pairs 1 and 2's bits 0-1 of 080058 cleared (their game is over). Back at 0132e4 |
| 01e7d0 | the red bird (its timer at 0859f0 run out, from 01e7ac): a bird (type 41, slot from 01a0cc) for every player in, of every pair, its target (+50) the player in the pair's window (0b0820 + 2000 x pair), and 1200 frames more on the timer for each |
| 01c676 | type 18's test of the players' moves 8 and c (080850 and 080f10): every player's, in the pairs' windows |
| 01843c | the script's f7 step (if the players have more than n dynamite: 08086d + 080f2d): pair 0's players' dynamite added up, and each other pair's with a player in (0e0013), then shared out among those pairs, so n is for two players as it was |
| 000da6 | the sprite list (after 800a0's slots): pairs 1 and 2's players and shots, in each player's colours. For pair n, bank n is made from the program's palettes as they are (so it fades with them) whenever palettes 0-2 aren't as their copy at 08ee00 (bank 3's pens, never shown) has them: the pair's first player's crosshair in palette 0 and clothes in 1, its second's crosshair in 11 and clothes in 2: the crosshair from its side's pens (palette 0's 0-2 for the first player, the cowboy's side, 5-7 for the second, the Indian's side, as the crosshair's shape is the side's, whatever the player's character), the clothes from its character's (the cowboy's 10-14 of his own palette, the Indian's 0-5 of hers), each pen's red, green and blue taken from its own as the player's colour has it (the character's brightest channel, the cowboy's blue or the Indian's red, for the colour's channels, its dimmest for the others; the character's own colour as it is) or, in a colour of its own, made from its brightest and dimmest (below); then each player's sprites get bank n, in those palettes |
| 0057c8 | a scene's setup of the players: for pairs 1 and 2, a copy that calls the pair's copy of the players' code (its first frames, from 0057f6 and 005896) |
| 0279e6 | the last boss's million points |
| 019bd4 | what hits a player at its x |
| 01a94c | the enemies' aim: a pair picked by the enemy's slot and the frame count, among those with a player in |
| 005f16, 0150b2, 015a4c, 01a65a, 01a88e, 024f4a | the tests of what the shots hit, and pick up, until one pair's does: 15a4c and 24f4a say so in Z; 5f16, 1a65a and 1a88e set +31 bit 7 of what they test (their Z can come from an empty shot slot); 150b2 clears its +0 |

With pairs 1 and 2 empty each of these goes straight to the program's own
code, so a two-player game runs as on the PCB, frame for frame. A table
at the code's start (TADSIX, the players' count and the patches', a byte
each, 0 players being six, and the code's size, then
each patch's address, length and the bytes it replaced) lets tadedit take
them out again. The code starts with players 3 to 6's looks: LOOK, then
each one's character (0 the cowboy, 1 the Indian) and colour (0-5: blue,
red, green, yellow, magenta, cyan; 6 a colour of its own), a byte each;
then, if one has a colour of its own, OWNC and each one's colour (0xRGB,
4 bits a channel), a word each. A pen in a colour of its own gets, for
each of its red, green and blue, the pen's dimmest channel plus the
colour's share (0-15 fifteenths, rounded) of how far its brightest is
over it, the cowboy's brightest blue and dimmest red, the Indian's the
other way (the six colours are the shares 0 and 15); its number on the
HUD takes the text palette of the nearest of the six, or text palette 7
(the game's grey, white to 999) for a grey: the text layer's 16 palettes
have none to spare. A block without LOOK is
from before players 3 to 6 had looks of their own, and they look as the
game has them: 3 a green cowboy, 4 a yellow Indian, 5 a magenta cowboy, 6
a cyan Indian.

The players' code, 015da0-017e20 in bloodbroja, has the two players'
state tables (015da0 and 015de0, 16 routines each), the players' routine
(015e20, called from 0145c0) and the routines that put a player in
(016052 and 0160ce). Each of pairs 1 and 2 runs a copy of it of its own,
after the looks, so its players can play either character whatever
players 1 and 2 do. In the copy, what the code names in it moves with it:
the state tables' longs, the walk-off records' (017448 and 017498, a path
or 0, from the leas at 016e44 and 016eb4) and the leas at 017404 and
01740c (of the byte tables at 01743c and 017442); its calls out stay as
they are (jsr's, and two bsr.w's to 017e20), and its branches out (to
017e20, 017e8e and 017ec0) go through a jmp to them after the copy. Its
players' characters are set as the editor's *Players* sets player 1's
and 2's (see *Players and shots* in `bloodbro-program.md`): the copy's
pointers to the other character's animation lists moved to the
character it plays, its colour operand (016066 and 0160e2 in the
original) made that character's palette.
The six-player patches inside it (the continue texts' jsr's at 016b48 and
016c60) go into each copy too. The program's own calls of 016052 and
0160ce from elsewhere (00195c, 0107ca, 010838, 012d58, 0107d0, 012d66)
stay as they are: pair 0's.

With three pairs in, the 68000 at the PCB's 10 MHz doesn't keep up with
every frame: the play loop's count (08004e) stands still on a frame the
loop didn't finish in time. Six players playing each of bloodbroja's 20
scenes from its start, 2400 frames each (the scenes picked with *New games
begin at*, everyone firing and walking): 1-2, 1-3, 2-1, 2-3, 2-4, 3-1,
3-2, 4-1, 4-2 and 5-1 missed 650 to 910 of their frames (a third to half:
the game at half speed), 3-3, 4-3, 4-4 and 5-4 240 to 400, the others
below 100, 3-4 none; two players in native mode miss none in 1-2. Which
frames a slow 68000 misses moves with any change in the code's length, so
two builds of the patch couldn't be held frame by frame against each other
at 10 MHz.

The game counts time in turns of its loop (one a frame, 000980), not in
frames: a frame the loop misses is a frame the game stands still, so the
frames missed set the game's speed. Release 0.0.2 ran the 68000 at 30 MHz
with four or six players: no frame missed, but the game ran faster than
the PCB's (one player, 30000 frames from power on: the PCB's 10 MHz missed
18.6% of all frames, the high scores 37.7%, the TAD logo 54%, the title
31%; at 30 MHz 1.9%, and the TAD logo lasted 1540 frames for the PCB's
2427). A clock by the pairs playing (10, 20 or 30 MHz) left 2-4 15% faster
than the PCB's with three players or more (59.1 frames a second for 51.3).

So in native mode the 68000 runs at the PCB's 10 MHz, and two kinds of its
cycles take no time (`Board::main_cycles()`, the time the lines and the
sound follow): those run while pair 1 or 2 is picked (from the write of
0e0010 that picks one to the write that picks pair 0 again), and those of
the code native mode adds, from 100000 (from the first instruction fetched
there to the first fetched below it; not while code generated from the
ROM runs, as it fetches nothing). They run within the line they begin in
(a frame's cycles of them at most a frame), so the lines and pair 0's time
keep in step. What takes time is the PCB's own program for pair 0, as in
a game of two. Each of bloodbroja's 20 scenes from its start, 2400 frames,
everyone firing and walking, counting the frames in play that the loop's
count (08004e) didn't move, against the PCB's program with two players
(frames a second, 59.39 with none missed): two players in four- or
six-player mode play within 0.5 of it in 19 scenes, three to six within
0.5 in 18 or 19. The others are 2-4, where the PCB itself misses 13.6%
(51.3), and 2-3 (58.7): four players 51.9 and 59.4, six 52.3 and 59.4
(with other inputs the PCB 52.9 and six 56.1 in 2-4: more players shooting,
fewer enemies). Over the 20 scenes: the PCB's 58.92, two players 58.96,
four 59.01, six 59.03. The scenes' intros take the same frames in every
mode, give or take 3. A frame with six players takes the host 1.05 ms in
the interpreter (1.24 at 30 MHz).

The frame's wait: 000980 clears bit 7 of 08004c (`bclr #7`), then 000988
loops on it (`btst #7,$8004c; beq.w 000988`) until the vblank interrupt
(00045e) does the frame's work and sets it (00049c); a frame the loop
missed finds the bit still set, and the interrupt skips that work (000462 to
0004a4). Nothing else writes 08004c in the loop, so while no interrupt is
held the board passes the loop's turns by whole turns, their cycles added
as if run (`Board::skip_wait`): the same RAM, frames and sound bit for bit,
and 5-15% less host time a frame (the interpreter: bloodbroja 0.79 to
0.75 ms, six players 1.35 to 1.24 ms).

The editor's debug tools (see `docs/editor.md`) hook three calls of the
play loop: the sprite viewer's at 0145b0 (the join's above), the animation
sandbox's at 0145cc and the rank line's at 0145f6 (the HUD's). With four or
six players a tool's stub calls what the call calls then, this code, and
tadedit finds the play loop (by its end at 014606) and the game's flow in
the program as it is without these patches. The tools ticked before or
after the players give the same program.

## Sets

| Set | Notes |
|-----|-------|
| bloodbro | World? |
| bloodbroj | Japan, rev A |
| bloodbroja | Japan |
| bloodbrou | US (Fabtek) |
| bloodbrok | Korea; another sound program |

The bootlegs (`weststry`, `weststrya`) have other video and sound hardware and
are not supported. Sky Smasher runs on the same board but is Nihon System's
game, not TAD's.

## The program

[bloodbro-program.md](bloodbro-program.md) says what is where in the game's
ROMs: the chip and address of each routine, table and piece of data found, the
scenes, enemies, rank, attract mode, ending, unused code and leftovers, and the
work RAM.
