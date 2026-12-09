// SPDX-License-Identifier: GPL-3.0-or-later
// What the game's slots (Inspect::slot_tables) held over a run of the
// timeline, and where in the program ROM each value came from: each life of
// a slot (from the frame its type was set to the frame it was cleared), its
// fields' values and their ROM sources. The editor shows them per enemy and
// edits the ROM there.
#pragma once

#include <atomic>
#include <map>
#include <vector>

#include "boards/game.h"
#include "boards/inspect.h"
#include "editor/timeline.h"

namespace tad::editor {

struct TracedField {
    int offset = 0;
    int size = 1;
    u32 value = 0;  // the first value written, in the frame the life began
    bool found = false;  // value came from the ROM, at:
    u32 rom = 0;
    bool immediate = false;
    int writes = 0;  // over the life
    // Other ROM places it took values from later (offset in the ROM ->
    // the frame since the life began).
    std::map<u32, int> later;
    // For the table's look and place (SlotTable::frame, attr, x, y; attr+1
    // too) and its origin field: each value written that changed it (or, for
    // the origin, came from another ROM place: each step of an enemy's
    // moves), from the first, in order (frames since the life began; at
    // most kMostChanges).
    struct Change {
        int frame = 0;
        u32 value = 0;
        int size = 1;
        u32 rom = 0;  // where it came from in the ROM (0: not from there)
    };
    static constexpr size_t kMostChanges = 4096;
    std::vector<Change> changes;
};

struct SlotLife {
    int table = 0, slot = 0;
    int type = 0;
    int first = 0;       // timeline frame it began
    int last = -1;       // and ended (-1: still on at the end of the run)
    u32 origin = 0;      // the ROM the first move came from (an enemy's moves: SpawnStep::moves)
    // What put it in its slot, if another slot's thing (it fired or left
    // this): that life's index in the trace's lives, and where in the ROM
    // its SlotTable::origin field last took a value from (the move it was
    // running; 0: none).
    int parent = -1;
    u32 parent_move = 0;
    // Where the routine that wrote its type returns to (TracedWrite::
    // returns_to): just after the call that put it in (0: not known).
    u32 made_at = 0;
    // The points it gave (Inspect::points_given(): as the game puts them for
    // a player's score, the thing it wrote last): the frames since it began,
    // and the points (BCD digits).
    std::vector<std::pair<int, u32>> points;
    std::vector<TracedField> fields;  // by offset
    const TracedField *field(int offset) const;
    // A field kept (TracedField::changes) as it was `f` frames after the
    // life began: the last write by then (null: none yet).
    const TracedField::Change *change_at(int offset, int f) const;
};

// A life's parent is the thing whose slot the game wrote last before this
// one's type, in the same frame: a routine that fires or drops something
// works on its own slot first (an enemy's bullet: 18880 sets a flag of the
// enemy's, then the bullet's type).
// Runs the game over timeline frames [from, to) as the timeline plays them
// (Timeline::step(): with the shield, the writes to RAM), interpreted,
// tracing the slot tables, then puts it back where the timeline has it.
// `from` must have been run (it has a snapshot or is reached by seeking).
// `stop`, set (from another thread), ends it early with what it has. A
// copy of the timeline (Timeline::copy(), on another thread) needn't be put
// back: `put_back` false leaves it at `to`.
std::vector<SlotLife> trace_slots(Game &game, Timeline &timeline, int from, int to,
                                  const std::atomic<bool> *stop = nullptr, bool put_back = true);

}  // namespace tad::editor
