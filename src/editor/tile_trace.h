// SPDX-License-Identifier: GPL-3.0-or-later
// Where the tilemaps' cells got their words: the last main CPU write to
// each cell over a run of the timeline, and where in the program ROM its
// value was read from just before (a map, a table of blocks, an
// instruction's operand). On boards whose stage maps aren't known, this
// is how they are found: the cells on screen lead to the ROM that holds
// them, and a cell painted there stays.
#pragma once

#include <atomic>
#include <vector>

#include "boards/game.h"
#include "boards/inspect.h"
#include "editor/timeline.h"

namespace tad::editor {

struct TileSource {
    int frame = -1;  // the timeline frame of the cell's last write (-1: none in the run)
    TracedWrite write;
};

struct TileSources {
    int from = 0, to = 0;  // the frames run
    struct Layer {
        int cols = 0, rows = 0;
        std::vector<TileSource> cells;  // row * cols + col
    };
    std::vector<Layer> layers;  // as Inspect::tile_layers()
    const TileSource *at(int layer, int col, int row) const;
    // The cells whose last write came from the ROM at `rom`.
    int sharing(u32 rom) const;
};

// Runs the game over timeline frames [from, to) as the timeline plays them,
// interpreted, tracing the writes to the cells (Inspect::cell_address()),
// and puts it back where the timeline has it unless `put_back` is false.
// `stop` (set from another thread) ends it early; `done` counts the frames run.
TileSources trace_tiles(Game &game, Timeline &timeline, int from, int to, const std::atomic<bool> *stop = nullptr,
                        std::atomic<int> *done = nullptr, bool put_back = true);

}  // namespace tad::editor
