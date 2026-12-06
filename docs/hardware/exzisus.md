# Exzisus hardware, as this project runs it

Taito, 1987; the `exzisust` set is TAD Corporation's licence. Sources: MAME's
`exzisus.cpp` (after Raine), `taitosnd.cpp` and `taitoipt.h`, and the RGB 444
PROM palette of `emupal.cpp` (see NOTICE). The code is in
`src/boards/exzisus/` and `src/machine/taito/pc060ha.h`.

Two boards exist: K1100256A, with separate RGB outputs for the background and
the sprites (how the monitor gets one picture from them is not known), and a
later JAMMA board with one output. This project draws the one picture MAME
draws.

## Clocks and timing

MAME marks every clock unconfirmed.

| Part | Clock |
|------|-------|
| Z80 A, B, C (game) | 6 MHz |
| Z80 (sound) | 4 MHz |
| YM2151 | 4 MHz; one sample per 64 clocks = 62,500 Hz |
| Screen | 60 Hz, 256 lines; 256 x 224 visible (lines 16-239) |

The three game CPUs run a scanline at a time each (390.6 cycles), A, then B,
then C, so their shared RAM is never more than a line behind (MAME interleaves
at 600 Hz). The sound CPU follows CPU B and catches up whenever B touches the
PC060HA. At line 240 the picture is drawn and each game CPU gets an interrupt
(IM 1 or RST 38h), held until it takes it.

## CPU A

| Address | |
|---------|--|
| 0000-7fff | program ROM |
| 8000-bfff | ROM bank (16 x 16 KiB of its 256 KiB region) |
| c000-dfff | TC0010VCU 1 RAM |
| e000-efff | RAM shared with CPU C |
| f400 w | bits 0-3: ROM bank; bit 6: flip screen |
| f404 w | resets CPU C (MAME's guess; the RAM test needs a way to stop C) |
| f800-ffff | RAM shared with CPU B |

## CPU B

| Address | |
|---------|--|
| 0000-7fff | program ROM |
| 8000-bfff | ROM bank |
| c000-dfff | TC0010VCU 0 RAM |
| e000-efff | RAM |
| f000 w | PC060HA master port (mode) |
| f001 | PC060HA master data |
| f400 | r: P1 (up, down, right, left, button 1, 2; active low); w: ROM bank and flip as on A |
| f401 r | P2 |
| f402 | r: service 0x01, tilt 0x02, start 1 0x04, start 2 0x08 (active low), coin 1 0x10, coin 2 0x20 (active **high**); w: coin lockouts and counters |
| f404 r | DIP switch A |
| f405 r | DIP switch B |
| f800-ffff | RAM shared with CPU A |

## CPU C

| Address | |
|---------|--|
| 0000-7fff | program ROM |
| 8000-9fff | TC0010VCU 1 RAM |
| a000-afff | RAM shared with CPU A |
| b000-bfff | RAM |

## Sound CPU

| Address | |
|---------|--|
| 0000-7fff | ROM |
| 8000-8fff | RAM |
| 9000-9001 | YM2151 (its IRQ drives the Z80's INT) |
| a000 w | PC060HA slave port (mode) |
| a001 | PC060HA slave data |

The PC060HA passes 4-bit values through four ports each way. Writing the
master's port 1 or 3 sets a "full" flag, which raises the sound CPU's NMI
once the sound CPU has enabled it (slave mode 6; mode 5 disables it). Reading
the port on the other side clears the flag. Mode 4 reads the flags on either
side; a master write in mode 4 sets the sound CPU's reset line (non-zero
holds it in reset).

## Video

Each TC0010VCU has 8 KiB of RAM. Its first 0x600 bytes are 384 objects of 4
bytes (Y, number, X, attributes); all-zero objects are skipped. The rest holds
the objects' tiles, 2 bytes each (little endian), `CCTTTTTT TTTTTTTT`: tile
number, and colour bits ORed into the object's.

- Number bit 7 clear: a 16 x 16 sprite whose 2 x 2 tiles are at
  `(number & 0x7f) * 8`.
- Number bit 7 set: a column 16 pixels wide and 256 high (2 x 32 tiles) at
  `(number & 0x3f) * 128 + 0x400`. With bit 6 set as well it goes 16 pixels
  right of the previous column, which is how a scrolling tilemap is built.
- Attributes: bit 6 is X bit 8, bits 0-3 the colour.
- Y counts up from the bottom: the object's top is at `256 - height - Y`.
- A column's tiles can lie past the end of the chip's RAM; the address wraps
  within it.

Tiles are 8 x 8, 4 bits per pixel, planes 0-1 in the second half of the
chip's ROMs and 2-3 in the first. The ROMs hold the data inverted. VCU 0
draws first with colours 0-255, then VCU 1 with colours 256-511, over pen
1023; pen 15 is transparent.

The palette is three PROMs (or pairs of PROMs) of red, green and blue, each 4
bits through a resistor ladder (0x0e, 0x1f, 0x43, 0x8f).

## Sets

| Set | Notes |
|-----|-------|
| exzisus | Japan, dedicated board (K1100256A) |
| exzisusa | Japan, conversion; MAME marks its green PROM b23-03 a bad dump (D0 stuck) |
| exzisust | TAD licence; the conversion's graphics and PROMs |
