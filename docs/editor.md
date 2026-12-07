# tadedit: editing the games' graphics

`tadedit` plays a game and lets you edit its graphics while it runs: the
characters' sprites, the background and foreground tiles and the text. Every
change shows in the running game at once. Your edits are saved as a
**patch**, kept apart from your dumps, which the game programs apply when
they start. You can also write out the edited ROM files themselves, to burn
EPROMs for your board.

```sh
./tadedit --roms ~/roms/toki.zip
./tadedit --roms ~/roms/toki.zip --patch ~/roms/toki.tadpatch   # go on editing a patch
./toki --roms ~/roms/toki.zip --patch ~/roms/toki.tadpatch      # play it
```

It takes the programs' options (`--roms`, `--game`, `--patch`, `--saves`...).
With `--saves DIR` it remembers its window layout there. `--open B:CODE[:WxH[c]]`
opens tiles at the start: the bank's number in the Tiles list, the first
tile's code in hex, the block's size, and `c` if its tiles go down columns.

![tadedit with Blood Bros.' sprite tiles: a 2x2 sprite open in the editor](images/tadedit.png)

The screenshots show a demo set drawn for this project
(`tests/editor_demo_set.cpp`) running on the Blood Bros. board, not the
games' own graphics. `scripts/editor-screenshots.sh` takes them again.

## Windows

| Window | |
|--------|--|
| Game | The game, running. Click it to give it the keyboard (the same keys as `tadrecomp`). With *Sprite boxes*, each sprite on screen is outlined. Click a sprite to open its tiles in the editor. F5 pauses, F6 steps a frame, F3 resets. |
| Tiles | Every tile of a bank (text, background, foreground, sprites; each board has its own), in the colour you choose. Click a tile to open it. *W* and *H* open a block of several tiles as one picture. *Down columns* numbers the block's tiles down each column, as Blood Bros.' sprites do. |
| Editor | The open tiles as one picture. Pencil, fill and picker tools: the left button uses one pen and the right button the other; X swaps them. It also has flip, copy/paste and clear, and PNG out and in. |
| Palette | The palette as the game has it at this moment. Click a colour of the bank you're on to draw in it. |
| Tilemaps | A tilemap in video RAM, drawn whole. *Pick* opens a cell's tile; *Paint* puts the open tile into cells. |
| Sprites | The sprites on screen, as the board's sprite list has them. |

Ctrl+Z / Ctrl+Y undo and redo; Ctrl+S saves the patch.

![tadedit with the foreground tiles: a 6x2 block, a stone platform, open in the editor](images/tadedit-tiles.png)

## Colours

Most of these boards keep the palette in RAM, where the game program writes
it. The editor shows tiles in the colours the game uses *now*. Go to the
place in the game where a sprite appears, or pick a colour in the Palette
window, before you judge its colours. *Grey* shows the pens as a grey ramp.
Pen 15 is transparent on most banks (pen 3 for Cabal's 2-bit text); the
editor shows it as the dark backdrop.

## PNG in and out

*PNG out* writes the open block with the colour you see; the transparent pen
gets alpha 0. *PNG in* reads a picture of the same size. Each pixel goes to the
nearest pen of the block's colour, and pixels with alpha below 128 go to the
transparent pen. Draw in any program, but keep to the 16 colours of the
palette entry you exported with, or the colours will be rounded.

## Saving

- **Save patch** (Ctrl+S) writes `<set>.tadpatch` beside your ROMs (or in
  `--saves`), or back to the patch you opened. A patch records each changed
  ROM region's size and CRC32 as dumped, and the changed bytes. It applies
  only to the same ROMs: a patch made on `toki` applies to its clones that
  share the graphics ROMs, and never to a different dump. Its format is
  described in `src/romset/patch.h`.
- **Export ROM files** writes every file of the set, with the edits, into a
  folder: the same names, sizes and layout as the dumps (Exzisus' inverted
  tile ROMs are written inverted again). Their CRC32s no longer match the
  original dumps, so the programs warn when they load them. That is
  expected.

## What it can't do yet

- **Stages (maps).** The tilemaps live in video RAM, which the game program
  fills from level data in its program ROM. Painting cells in the Tilemaps
  window changes video RAM only, and the game redraws over it. Saving stage
  edits needs each game's level format, found in the program ROMs. A tracer
  that records which ROM bytes end up in which tilemap cells is the next step.
- **Palettes**, except Exzisus' PROMs, are written by the game program too,
  so they can't be saved yet either.
