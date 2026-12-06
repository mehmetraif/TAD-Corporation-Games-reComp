# Cabal hardware, as this project runs it

TAD Corporation, 1988 (trackball) and 1989 (joystick). Board TAD-8710.
Sources: MAME's `cabal.cpp`, `seibusound.cpp` and `sei80bu.cpp` and the PCB
notes in them (see NOTICE). The code is in `src/boards/cabal/`.

## Clocks and timing

| Part | Clock |
|------|-------|
| 68000 (main) | 20 MHz / 2 = 10 MHz |
| Z80 (sound) | 14.31818 MHz / 4 = 3.579545 MHz |
| YM2151 | 3.579545 MHz; one sample per 64 clocks = 55,930 Hz |
| 2 x MSM5205 | 12 MHz / 32 = 375 kHz, prescaler 48: 7,812.5 Hz |
| Screen | 59.60 Hz, 256 lines (15.258 kHz), 256 x 224 visible (lines 16-239) |

The runtime runs the 68000 a scanline at a time (655.4 cycles). The Z80 runs
behind it and catches up when the 68000 touches the sound link and at the end
of every line, so the two always meet in the right order. The YM2151's timers
and samples and the MSM5205s' clocks advance with the Z80's cycles. The
vblank interrupt (level 1, autovector) is raised at line 240 and held until
the 68000 takes it. The frame is drawn at that point.

After raising the sound interrupt (`0e8008`), the 68000 loses 50 µs. MAME
does the same, because otherwise coins "stick".

## Main CPU (68000)

| Address | |
|---------|--|
| 000000-03ffff | program ROM |
| 040000-04ffff | RAM; sprites at 043800-043fff |
| 060000-0607ff | text layer: 32 x 32 tiles, `ccccccTT TTTTTTTT` |
| 080000-0801ff | background: 16 x 16 tiles of 16 x 16, `ccccTTTT TTTTTTTT` (080200-0803ff RAM) |
| 0a0000 | DIP switches (SW1 low byte, SW2 high byte) |
| 0a0008 | joysticks: P1 up/down/left/right bits 8-11, P2 bits 12-15, active low |
| 0a0008-0a000e | trackball boards: two uPD4701 counters (X low/high, Y low/high), P1 on the low byte |
| 0a0010 | buttons: P1 B1/B2 bits 0-1, P2 B1/B2 bits 2-3, bit 12 service / P2 B3, bit 13 P1 B3, start 2/1 bits 14/15 |
| 0c0000-0c0001 | uPD4701 counter reset (trackball) |
| 0c0081 | bit 5: flip screen |
| 0e0000-0e07ff | palette, 1024 x `----BBBB GGGGRRRR` |
| 0e8000-0e800d | Seibu sound link (low byte): 0/1 command, 2/3 reply, 4 raise sound IRQ, 5 reply pending |

## Sound CPU (Z80)

| Address | |
|---------|--|
| 0000-1fff | ROM, encrypted: the SEI80BU decrypts opcode fetches (M1) and data reads differently |
| 2000-27ff | RAM |
| 4001 / 4002 / 4003 | IRQ clear / RST 10h end / RST 18h end |
| 4005-4006, 401a | ADPCM 1 start and end page, control (0, 2, 1 to play) |
| 4008-4009 | YM2151 |
| 4010-4011, 4012 | command from the 68000, reply pending |
| 4013 | coins (bits 0-1, active high, a 4-frame pulse) |
| 4018-4019 | reply to the 68000 |
| 401b | coin counters |
| 6005-6006, 601a | ADPCM 2 |
| 8000-ffff | ROM, plain |

Interrupts are in IM 0: the Seibu chip puts `RST 18h` (0xdf) on the bus for a
command from the 68000 and `RST 10h` (0xd7) for the YM2151's timer.

The ADPCM sample ROMs have their data lines swapped (bits 7,5,3,1,6,4,2,0).
They are put back in order when the set is loaded. The player plays nibbles
from the start page to the end page, high nibble first.

## Video

- Characters: 8 x 8, 2 bits per pixel, 1024 in a 16 KiB ROM. Colours 0-255 (64 x 4); pen 3 is transparent.
- Background tiles: 16 x 16, 4 bits per pixel, 4096. Colours 512-767 (16 x 16); drawn opaque.
- Sprites: 16 x 16, 4 bits per pixel, 4096. Colours 256-511 (16 x 16); pen 15 is transparent. 256 entries of 4 words:
  - word 0: `-------E YYYYYYYY`
  - word 1: `----??TT TTTTTTTT`
  - word 2: `-CCCCF-X XXXXXXXX`

  Entry 0 is drawn on top.
- Order: background, sprites, text. Flip mirrors everything in X and Y.

## Sets

| Set | Board | Notes |
|-----|-------|-------|
| cabal | joystick | World; graphics on a sub-board of 64 KiB EPROMs |
| cabala | joystick | Korea? (Alpha Trading); 32 KiB program ROMs mirrored, 32 KiB character ROM |
| cabalukj | joystick | UK (Electrocoin) |
| cabaluk | trackball | UK (Electrocoin) |
| cabalus | trackball | US set 1 (Fabtek) |
| cabalus2 | trackball | US set 2 (Fabtek) |

The trackball boards' uPD4701 counters are only approximated (12-bit counters
read as they run, no latching or switch bits), so these sets are
**experimental**. The bootleg sets (`cabalbl`, `cabalbl2`), which have other
sound hardware, are not supported.
