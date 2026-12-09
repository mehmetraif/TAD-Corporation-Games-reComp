// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/scene_trace.h"

#include <algorithm>

namespace tad::editor {

const TracedField *SlotLife::field(int offset) const {
    for (const TracedField &f : fields)
        if (f.offset == offset) return &f;
    return nullptr;
}

const TracedField::Change *SlotLife::change_at(int offset, int f) const {
    const TracedField *t = field(offset);
    if (!t) return nullptr;
    const TracedField::Change *c = nullptr;
    for (const TracedField::Change &x : t->changes) {
        if (x.frame > f) break;
        c = &x;
    }
    return c;
}

std::vector<SlotLife> trace_slots(Game &game, Timeline &timeline, int from, int to, const std::atomic<bool> *stop,
                                  bool put_back) {
    const auto stopped = [&] { return stop && stop->load(std::memory_order_relaxed); };
    std::vector<SlotLife> lives;
    Inspect *ins = game.inspect();
    if (!ins || from >= to) return lives;
    const std::vector<SlotTable> tables = ins->slot_tables();
    if (tables.empty()) return lives;
    u32 lo = ~0u, hi = 0;
    for (const SlotTable &t : tables) {
        lo = std::min(lo, t.base);
        hi = std::max(hi, t.base + t.stride * static_cast<u32>(t.count));
    }
    const u32 points = ins->points_given();
    if (points) {
        lo = std::min(lo, points);
        hi = std::max(hi, points + 4);
    }
    u8 given[4] = {};  // the points as written so far

    const int back = timeline.current();
    while (!timeline.seek_toward(from, Timeline::kInterval))
        if (stopped()) return lives;
    if (timeline.current() != from) return lives;

    std::map<std::pair<int, int>, size_t> open;  // (table, slot) -> its life
    int frame = from;
    std::vector<u32> move_now;  // by life: where its origin field last took a value from
    long last = -1;             // the life written last
    int last_frame = -1;
    auto begin = [&](int t, int slot, int type, u32 made_at) {
        SlotLife l;
        l.table = t;
        l.slot = slot;
        l.type = type;
        l.first = frame;
        l.made_at = made_at;
        if (last >= 0 && last_frame == frame) {
            const SlotLife &p = lives[static_cast<size_t>(last)];
            if (p.table != t || p.slot != slot) {
                l.parent = static_cast<int>(last);
                l.parent_move = move_now[static_cast<size_t>(last)];
            }
        }
        open[{t, slot}] = lives.size();
        lives.push_back(std::move(l));
        move_now.push_back(0);
    };
    auto end = [&](int t, int slot) {
        auto it = open.find({t, slot});
        if (it == open.end()) return;
        lives[it->second].last = frame;
        open.erase(it);
    };
    ins->trace_writes(lo, hi, [&](const TracedWrite &w) {
        if (points && w.address + static_cast<u32>(w.size) > points && w.address < points + 4) {
            for (int i = 0; i < w.size; ++i)
                if (const u32 a = w.address + static_cast<u32>(i); a >= points && a < points + 4)
                    given[a - points] = static_cast<u8>(w.value >> (8 * (w.size - 1 - i)));
            // The long is all there with its last byte: they're given (to
            // what was written last).
            if (w.address + static_cast<u32>(w.size) == points + 4 && last >= 0 && last_frame == frame) {
                SlotLife &l = lives[static_cast<size_t>(last)];
                l.points.push_back({frame - l.first, static_cast<u32>(given[0]) << 24 | given[1] << 16 | given[2] << 8 | given[3]});
            }
            return;
        }
        for (size_t ti = 0; ti < tables.size(); ++ti) {
            const SlotTable &t = tables[ti];
            if (w.address < t.base || w.address >= t.base + t.stride * static_cast<u32>(t.count)) continue;
            const int tn = static_cast<int>(ti);
            const int slot = static_cast<int>((w.address - t.base) / t.stride);
            const int off = static_cast<int>((w.address - t.base) % t.stride);
            if (off == 0) {
                const int type = static_cast<int>(w.size == 2 ? w.value >> 8 : w.value);
                auto it = open.find({tn, slot});
                if (type == 0) {
                    end(tn, slot);
                } else if (it == open.end() || lives[it->second].type != type) {
                    end(tn, slot);
                    begin(tn, slot, type, w.returns_to);
                }
            }
            auto it = open.find({tn, slot});
            if (it == open.end()) return;
            SlotLife &l = lives[it->second];
            last = static_cast<long>(it->second);
            last_frame = frame;
            if (off == t.origin && w.found) move_now[it->second] = w.rom;
            auto f = std::find_if(l.fields.begin(), l.fields.end(), [&](const TracedField &x) { return x.offset == off; });
            const bool kept = off >= 0 && (off == t.frame || off == t.attr || (t.attr >= 0 && off == t.attr + 1) ||
                                           off == t.x || off == t.y || off == t.origin);
            const auto keep = [&](TracedField &field) {
                if (!kept || field.changes.size() >= TracedField::kMostChanges) return;
                const u32 rom = w.found ? w.rom : 0;
                if (!field.changes.empty() && field.changes.back().value == w.value && field.changes.back().size == w.size &&
                    field.changes.back().rom == rom)
                    return;
                field.changes.push_back({frame - l.first, w.value, w.size, rom});
            };
            if (f == l.fields.end()) {
                TracedField n;
                n.offset = off;
                n.size = w.size;
                n.value = w.value;
                n.found = w.found;
                n.rom = w.rom;
                n.immediate = w.immediate;
                n.writes = 1;
                keep(n);
                l.fields.push_back(n);
                if (off == t.origin && w.found) l.origin = w.rom;
            } else {
                ++f->writes;
                keep(*f);
                if (w.found && (!f->found || w.rom != f->rom) && !f->later.count(w.rom)) f->later[w.rom] = frame - l.first;
            }
            return;
        }
    });
    // As the timeline plays them: the game as it runs there (with the
    // players' shield, the writes to RAM), not as the inputs alone would.
    for (; frame < to && !stopped(); ++frame) timeline.step();
    ins->trace_writes(0, 0, {});
    for (SlotLife &l : lives)
        std::sort(l.fields.begin(), l.fields.end(), [](const TracedField &a, const TracedField &b) { return a.offset < b.offset; });

    if (put_back) timeline.seek(back);
    return lives;
}

}  // namespace tad::editor
