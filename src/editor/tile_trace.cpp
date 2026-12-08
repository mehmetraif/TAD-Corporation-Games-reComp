// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/tile_trace.h"

#include <algorithm>
#include <unordered_map>

namespace tad::editor {

const TileSource *TileSources::at(int layer, int col, int row) const {
    if (layer < 0 || layer >= static_cast<int>(layers.size())) return nullptr;
    const Layer &l = layers[static_cast<size_t>(layer)];
    if (col < 0 || row < 0 || col >= l.cols || row >= l.rows) return nullptr;
    return &l.cells[static_cast<size_t>(row * l.cols + col)];
}

int TileSources::sharing(u32 rom) const {
    int n = 0;
    for (const Layer &l : layers)
        for (const TileSource &s : l.cells)
            if (s.frame >= 0 && s.write.found && s.write.rom == rom) ++n;
    return n;
}

TileSources trace_tiles(Game &game, Timeline &timeline, int from, int to, const std::atomic<bool> *stop,
                        std::atomic<int> *done, bool put_back) {
    const auto stopped = [&] { return stop && stop->load(std::memory_order_relaxed); };
    TileSources out;
    out.from = from;
    out.to = from;
    Inspect *ins = game.inspect();
    if (!ins || from >= to) return out;
    const std::vector<TileLayer> layers = ins->tile_layers();
    // Each cell's word on the bus.
    std::unordered_map<u32, std::pair<int, int>> cell_of;
    u32 lo = ~0u, hi = 0;
    out.layers.resize(layers.size());
    for (size_t l = 0; l < layers.size(); ++l) {
        out.layers[l].cols = layers[l].cols;
        out.layers[l].rows = layers[l].rows;
        out.layers[l].cells.resize(static_cast<size_t>(layers[l].cols) * layers[l].rows);
        for (int r = 0; r < layers[l].rows; ++r)
            for (int c = 0; c < layers[l].cols; ++c)
                if (const u32 a = ins->cell_address(static_cast<int>(l), c, r)) {
                    cell_of[a] = {static_cast<int>(l), r * layers[l].cols + c};
                    lo = std::min(lo, a);
                    hi = std::max(hi, a + 2);
                }
    }
    if (cell_of.empty()) return out;

    const int back = timeline.current();
    while (!timeline.seek_toward(from, Timeline::kInterval))
        if (stopped()) return out;
    if (timeline.current() != from) return out;

    int frame = from;
    ins->trace_writes(lo, hi, [&](const TracedWrite &w) {
        const auto it = cell_of.find(w.address & ~1u);
        if (it == cell_of.end()) return;
        TileSource &s = out.layers[static_cast<size_t>(it->second.first)].cells[static_cast<size_t>(it->second.second)];
        s.frame = frame;
        s.write = w;
    });
    for (; frame < to && !stopped(); ++frame) {
        timeline.step();
        if (done) done->store(frame + 1 - from, std::memory_order_relaxed);
    }
    ins->trace_writes(0, 0, {});
    out.to = frame;

    if (put_back) timeline.seek(back);
    return out;
}

}  // namespace tad::editor
