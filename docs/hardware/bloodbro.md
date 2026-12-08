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
