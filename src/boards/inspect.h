// SPDX-License-Identifier: GPL-3.0-or-later
// What the editors see of a running board: its tile graphics (where they are
// in the ROM regions and how they are laid out), the palette as it is now,
// the tilemaps in video RAM and the sprites on screen.
#pragma once

#include <span>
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

// The main CPU's work RAM, as 16-bit words from `base` on its bus: what the
// editor reads the game's state from (the stage, the enemies left...).
struct RamView {
    u32 base = 0;
    std::span<const u16> words;
    u8 byte(u32 address) const {
        const u32 i = (address - base) >> 1;
        if (address < base || i >= words.size()) return 0;
        return static_cast<u8>(address & 1 ? words[i] : words[i] >> 8);
    }
};

// What the game is doing, read from its RAM by a board that knows its game.
struct GameState {
    // The part of the game: "high scores", "title", "demo 1-1", "1-1",
    // "ending"... Empty: the board can't tell.
    std::string section;
    int scene = -1;         // in Inspect::scenes(); -1: none
    int enemies_left = -1;  // the scene's enemy gauge, -1: none
    int enemies = -1;       // ... full
};

// A scene's tile map in the program ROM: the cells of the top left w x h of
// a tile layer, row by row, each a word as video RAM holds it (map_word()).
struct SceneMap {
    int layer = 0;    // in Inspect::tile_layers()
    u32 address = 0;  // in the program ROM, the region "maincpu"
    int w = 16, h = 16;
};

// A scene of the game (one screen of a stage), as its program ROM defines
// it. Addresses are the program ROM's (the 68000's).
struct SceneInfo {
    std::string name;         // "1-1"
    int enemies = 0;          // the enemy gauge: how many to beat
    int left = 0, right = 0;  // the players walk between these x
    u32 entry = 0;            // the scene's entry in the scene table
    u32 setup = 0;            // the routine that sets the scene up
    std::vector<SceneMap> maps;  // a layer without one keeps the scene before's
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

    // The main CPU's work RAM (no video RAM), if the board shows it.
    virtual RamView work_ram() const { return {}; }

    // What the game is doing now, and its scenes, for boards that know
    // their game (empty otherwise).
    virtual GameState game_state() const { return {}; }
    virtual std::vector<SceneInfo> scenes() const { return {}; }
    // Makes the next game started begin at scene `scene` of scenes() (0: as
    // the game does). It changes the game: a timeline has to run again.
    virtual void set_start_scene(int scene) { (void)scene; }
    virtual int start_scene() const { return 0; }
    // A cell as a scene map holds it (the word video RAM has for it).
    virtual u16 map_word(int layer, const Cell &cell) const {
        (void)layer;
        (void)cell;
        return 0;
    }
};

}  // namespace tad
