# Toki hardware, as this project runs it

TAD Corporation, 1989; JuJu Densetsu in Japan. Sources: MAME's `toki.cpp`,
`seibusound.cpp`, `sei80bu.cpp` and `okim6295.cpp` and the PCB notes in them
(see NOTICE). The code is in `src/boards/toki/` and
`src/machine/seibu/seibu_opl_sound.*`.

## Clocks and timing

| Part | Clock |
|------|-------|
| 68000 (main) | 20 MHz / 2 = 10 MHz |
| Z80 (sound) | 14.31818 MHz / 4 = 3.579545 MHz |
| YM3812 | 3.579545 MHz; one sample per 72 clocks = 49,716 Hz |
| MSM6295 | 12 MHz / 12 = 1 MHz, pin 7 high: 7,576 Hz |
| Screen | 6 MHz pixel clock, 390 x 258 total: 59.63 Hz; 256 x 224 visible (lines 16-239) |

The 68000 runs a scanline at a time (650 cycles). Each visible line is drawn
when it ends. The game changes the scroll registers during the frame, and the
picture splits at that line, as on the board. The Z80 follows behind the
68000 and catches up when the 68000 touches the sound link and at the end of
every line. The vblank interrupt (level 1, autovector) is raised at line 240
and held until the 68000 takes it. The sprite list is copied to the sprite
buffer at the same moment. The frame shows the sprites of that copy.

## Main CPU (68000)

| Address | |
|---------|--|
| 000000-05ffff | program ROM |
| 060000-06d7ff | RAM |
| 06d800-06dfff | sprite list, 256 x 4 words |
| 06e000-06e7ff | palette, 1024 x `----BBBB GGGGRRRR` |
| 06e800-06efff | background layer: 32 x 32 tiles of 16 x 16, `ccccTTTT TTTTTTTT` |
| 06f000-06f7ff | foreground layer, the same |
| 06f800-06ffff | text layer: 32 x 32 tiles of 8 x 8 |
| 080000-08000d | Seibu sound link (low byte): 0/1 command, 2/3 reply, 4 raise sound IRQ, 5 reply pending |
| 0a0000-0a005f | scroll and layer control (write only) |
| 0c0000 | DIP switches (SW1 low byte, SW2 high byte) |
| 0c0002 | P1 up/down/left/right/B1/B2 bits 0-5, P2 bits 8-13, active low |
| 0c0004 | service bit 2, start 1/2 bits 3/4, active low |

Scroll registers (word offsets in `0a0000`): the background's X is in words
5 and 6, its Y in words 13 and 14; the foreground's in words 21/22 and 29/30.
Each is 9 bits, `((lo & 0x7f) << 1) | (lo >> 7 & 1) | (hi & 0x10) << 4`.
Word 40: bit 15 clear flips the screen; bit 8 set puts the background behind
the foreground (else the foreground is at the back).

## Sound CPU (Z80)

As on Cabal (see `cabal.md`), with these differences:

| Address | |
|---------|--|
| 0000-1fff | ROM, through the SEI80BU |
| 4000 | reply pending |
| 4007 | ROM bank (bit 0) |
| 4008-4009 | YM3812 |
| 6000 | MSM6295 |
| 8000-ffff | ROM bank: 32 KiB pages of the sound region from 0x10000 |

`RST 10h` is the YM3812's timer interrupt.

The MSM6295 sample ROM has address lines 13 and 15 swapped. They are put back
in order when the set is loaded.

## Video

- Characters: 8 x 8, 4 bits per pixel, 4096. Planes 0-1 are in the second
  half of the ROMs, planes 2-3 in the first. Colours 256-511.
- Background and foreground tiles: 16 x 16, 4 bits per pixel, 4096 each.
  Colours 512-767 and 768-1023.
- Sprites: 16 x 16, 8192 tiles. Colours 0-255.
  - word 0: `-------F XXXXYYYY` (F: flip X; X and Y: offsets in 16s)
  - word 1: `CCCCTTTT TTTTTTTT`
  - word 2: `T------X XXXXXXXX` (T: tile bit 12)
  - word 3: `-------Y YYYYYYYY`

  An entry with word 2 = `f000` or word 0 = `ffff` is not drawn. The last
  entry is drawn first, so entry 0 is on top.
- Pen 15 is transparent in all of them; the back layer is drawn opaque.
- Order: back layer, front layer, sprites, text.

## Sets

| Set | Notes |
|-----|-------|
| toki | World, set 1 |
| tokia | World, set 2 |
| tokiu | US, set 1 (Fabtek) |
| tokiua | US, set 2 (Fabtek) |
| tokip | US prototype? (Fabtek); graphics on 128 KiB EPROMs |
| juju | Japan (JuJu Densetsu) |

The bootlegs (`tokib`, `jujub`, `jujuba`), which have other sound and video
hardware or scrambled program ROMs, are not supported.
