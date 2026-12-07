// SPDX-License-Identifier: GPL-3.0-or-later
// What the editors see of a running board: its tile graphics (where they are
// in the ROM regions and how they are laid out), the palette as it is now,
// the tilemaps in video RAM and the sprites on screen.
#pragma once

#include <string>
#include <vector>

#include "common/types.h"
#include "video/gfx.h"

namespace tad {

// A kind of tile in the ROMs: text, background tiles, sprites...
struct GfxBank {
    std::string name;
    std::string region;     // the ROM region holding them
    gfx::Layout layout;
    u32 first = 0;          // tile `first` of the region is this bank's tile 0
    u32 count = 0;          // tiles in the bank
    u32 palette_base = 0;   // pen 0 of colour 0, in palette()
    u32 colours = 16;       // colours its tiles are drawn in, of 1 << planes pens each
    int transparent = 15;   // the pen not drawn, or -1
    bool inverted = false;  // the ROM files hold the data inverted (the region, once loaded, doesn't)
};

// A tilemap in video RAM.
struct TileLayer {
    std::string name;
    int bank = 0;  // into gfx_banks()
    int cols = 0, rows = 0;
    u32 colours = 16;  // colour values a cell holds
};

struct Cell {
    u32 code = 0;  // tile, within the bank
    u32 colour = 0;
};

// A sprite on screen, of w x h tiles.
struct SpriteInfo {
    int index = 0;  // in the board's sprite list
    int bank = 0;
    u32 colour = 0;
    int x = 0, y = 0;  // top left, in the picture
    int w = 1, h = 1;
    bool flip_x = false, flip_y = false;
    std::vector<u32> tiles;  // w * h codes within the bank, row by row, unflipped
};

class Inspect {
public:
    virtual ~Inspect() = default;

    virtual std::vector<GfxBank> gfx_banks() const = 0;
    // XRGB8888 of every pen, as the palette is now.
    virtual std::vector<u32> palette() const = 0;
    // The graphics regions were edited: decode them again.
    virtual void graphics_changed() = 0;

    virtual std::vector<TileLayer> tile_layers() const = 0;
    virtual Cell cell(int layer, int col, int row) const = 0;
    virtual void set_cell(int layer, int col, int row, const Cell &cell) = 0;

    virtual std::vector<SpriteInfo> sprites() const = 0;

    // The layers the picture is drawn from, back to front, and the ones the
    // editor hides (bit n: layer n). Only the picture changes: the game runs
    // the same. Hidden layers show from the next frame drawn.
    virtual std::vector<std::string> layers() const { return {}; }
    virtual void set_hidden_layers(u32 mask) { (void)mask; }
};

}  // namespace tad
