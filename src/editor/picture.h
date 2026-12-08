// SPDX-License-Identifier: GPL-3.0-or-later
// The graphics as pictures, for PNG files, and back: a block of tiles, a
// whole bank as a sheet, sprites put together as the game draws them (a
// character's frame), and the palette. Pictures are ARGB8888 with the
// transparent pen as alpha 0. Going back, a pixel with alpha below 128 is
// the transparent pen, and any other the nearest pen of its colour (a pen
// already of that exact colour stays, so pens of the same colour keep
// apart). No UI here.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "boards/inspect.h"
#include "editor/document.h"

namespace tad::editor {

struct Picture {
    int w = 0, h = 0;
    std::vector<u32> px;  // ARGB, row by row
};

// The colour (XRGB) a pen of one of a bank's colours is shown in.
using PenColour = std::function<u32(const GfxBank &bank, u32 colour, int pen)>;

// What putting a picture back into the tiles did. The tiles change as one
// undo step.
struct PutResult {
    int pixels = 0;   // pens changed
    int tiles = 0;    // tiles changed
    int outside = 0;  // opaque pixels on no tile, left out
    int clashes = 0;  // pixels of a tile shown twice that were given two pens (the first kept)
};

// A block, (w * tile width) x (h * tile height).
Picture block_picture(const Document &doc, const Block &block, const PenColour &pen);
bool put_block_picture(Document &doc, const Block &block, const Picture &picture, const PenColour &pen,
                       PutResult &result, std::string &error);

// How a sheet groups its tiles: cells of w x h tiles (a font's letters),
// numbered across rows, or down columns. 1 x 1: a tile a cell.
struct SheetCells {
    int w = 1, h = 1;
    bool columns = false;
    std::vector<int> order;  // if not empty: each place's tile in the cell, row by row (TextFont::order)
};
// Tiles [first, first + count) of a bank in one colour, `per_row` cells to
// a row (the cells past the end are transparent and read nothing).
Picture sheet_picture(const Document &doc, int bank, u32 first, u32 count, int per_row, u32 colour,
                      const PenColour &pen, const SheetCells &cells = {});
bool put_sheet_picture(Document &doc, int bank, u32 first, u32 count, int per_row, u32 colour,
                       const Picture &picture, const PenColour &pen, PutResult &result, std::string &error,
                       const SheetCells &cells = {});

// Sprites as the game puts them together, the first on top: a frame of a
// character's animation (Inspect::frame_sprites), or sprites on screen. The
// picture holds every sprite's tiles whole; (x, y) is its top left where
// the sprites are. Going back, a pixel goes to the sprite that shows it:
// the first whose pen there isn't transparent, else the first over it. A
// tile the sprites show twice (or flipped) takes the pixel that changed.
struct SpritesPicture {
    Picture picture;
    int x = 0, y = 0;
};
SpritesPicture sprites_picture(const Document &doc, const std::vector<SpriteInfo> &sprites, const PenColour &pen);
bool put_sprites_picture(Document &doc, const std::vector<SpriteInfo> &sprites, const Picture &picture,
                         const PenColour &pen, PutResult &result, std::string &error);

// An animation of sprites (ObjectLook::play) on one canvas: the box all its
// pictures fall in (x, y its top left where the sprites are), and one of
// them drawn there.
struct PlayBox {
    int x = 0, y = 0, w = 0, h = 0;
};
PlayBox play_box(const Document &doc, const std::vector<LookFrame> &play);
Picture play_picture(const Document &doc, const std::vector<SpriteInfo> &sprites, const PlayBox &box,
                     const PenColour &pen);
// Its frames for a GIF, `rate` game frames a second, each a 50th of a
// second (2 hundredths) or more, a picture kept while it doesn't change.
struct PlayFrame {
    Picture picture;
    int delay = 2;  // hundredths of a second
};
std::vector<PlayFrame> play_frames(const Document &doc, const std::vector<LookFrame> &play, const PenColour &pen,
                                   double rate = 60.0);

// The palette as a picture: 16 pens a row, each `cell` pixels square.
Picture palette_picture(const std::vector<u32> &palette, int cell);
// The colours of such a picture, of any cell size: `pens` of them.
bool palette_from_picture(const Picture &picture, size_t pens, std::vector<u32> &colours, std::string &error);
// The palette as a GIMP palette (.gpl: GIMP, Aseprite, Krita...), and back.
std::string palette_gpl(const std::vector<u32> &palette, const std::string &name);
bool palette_from_gpl(const std::string &text, std::vector<u32> &colours, std::string &error);

// What putting colours into the ROMs did. The bytes change as one undo
// step; the game shows them once it loads its palette again (the editor
// runs the timeline again from the start).
struct PaletteResult {
    int pens = 0;        // pens whose colour changed
    int written = 0;     // of them, written into the ROMs
    int places = 0;      // places in the ROMs written
    std::vector<int> missed;  // pens whose colour wasn't found in the ROMs
};
// `colours` (XRGB, as Inspect::palette() gives them) into the ROMs the
// board's palette comes from (Inspect::palette_source()). A colour the
// hardware can't show is rounded to the nearest it can. With a palette
// the program fills (Program), a row of 16 pens is found as the program's
// table holding it now (every copy of it changes), or a pen as the
// instruction setting it; pens found neither way are missed. Pass the
// palette as it is once the scene shows, not in a fade.
bool put_palette(Document &doc, const std::vector<u32> &colours, PaletteResult &result, std::string &error);

}  // namespace tad::editor
