// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/bloodbro/bloodbro_game.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <string>

namespace tad::bloodbro {

namespace {

u32 long_at(std::span<const u8> p, size_t at) {
    return at + 4 <= p.size() ? (u32{p[at]} << 24) | (u32{p[at + 1]} << 16) | (u32{p[at + 2]} << 8) | p[at + 3] : 0;
}
u16 word_at(std::span<const u8> p, size_t at) {
    return at + 2 <= p.size() ? static_cast<u16>((p[at] << 8) | p[at + 1]) : 0;
}
RomValue rom_byte(std::span<const u8> p, u32 at) { return {at, 1, p[at]}; }
RomValue rom_word(std::span<const u8> p, u32 at) { return {at, 2, static_cast<s16>(word_at(p, at))}; }

// The routines and tables that what follows reads the scenes with.
struct Code {
    u32 object_a = 0, object_b = 0;  // put an object's record into its slot (two kinds)
    u32 handlers = 0;                // each enemy type's routine
};

// The objects a scene's setup routine puts on screen, from its start to its
// first rts. It loads them in loops like:
//   lea     records(pc), a0    41fa dddd
//   lea     slot, a1           43f9 xxxx xxxx
//   moveq   #n, d7             7e0n
//   jsr     object_a           4eb9 xxxx xxxx
//   lea     $60(a1), a1        43e9 0060
//   dbra    d7, -12            51cf fff4
// each call taking the next record (a0 goes on from one loop to the next).
std::vector<SceneObject> objects_of(std::span<const u8> p, const Code &code, u32 setup, u32 end) {
    std::vector<SceneObject> out;
    std::optional<u32> a0, a1;
    for (u32 a = setup; a + 6 <= end; a += 2) {
        const u16 w = word_at(p, a);
        if (w == 0x41fa) {
            a0 = a + 2 + static_cast<s16>(word_at(p, a + 2));
        } else if (w == 0x43f9) {
            a1 = long_at(p, a + 2);
        } else if (w == 0x4eb9 && a0 && a1) {
            const u32 routine = long_at(p, a + 2);
            if (routine != code.object_a && routine != code.object_b) continue;
            int count = 1;
            if (a >= 2 && (word_at(p, a - 2) & 0xff00) == 0x7e00 && word_at(p, a + 6) == 0x43e9 &&
                word_at(p, a + 8) == ram::kSlotSize && word_at(p, a + 10) == 0x51cf)
                count = (word_at(p, a - 2) & 0xff) + 1;
            for (int i = 0; i < count && out.size() < 256; ++i) {
                const u32 r = *a0;
                if (r + 26 > p.size()) return out;
                SceneObject o;
                o.record = r;
                o.slot = *a1;
                o.type = p[r];
                o.screen_dy = kScreenDy;
                if (routine == code.object_a) {
                    // type, hp, x, y, half width, half height, and three
                    // longs: points, the tile script its hits run and where
                    // in video RAM (object_looks()).
                    o.tiles = true;
                    o.hp = rom_byte(p, r + 1);
                    o.x = rom_word(p, r + 2);
                    o.y = rom_word(p, r + 4);
                    o.half_w = rom_word(p, r + 6);
                    o.half_h = rom_word(p, r + 8);
                    *a0 += 22;
                } else {
                    // type, -, two words, x, y, a word; from type 2 on, what
                    // can be hit: hp, -, half width, half height, two longs.
                    o.x = rom_word(p, r + 6);
                    o.y = rom_word(p, r + 8);
                    if (o.type >= 2) {
                        o.hp = rom_byte(p, r + 12);
                        o.half_w = rom_word(p, r + 14);
                        o.half_h = rom_word(p, r + 16);
                        *a0 += 26;
                    } else {
                        *a0 += 12;
                    }
                }
                out.push_back(o);
                *a1 += ram::kSlotSize;
            }
        }
    }
    return out;
}

// The first step of a scene's enemy script: its setup routine calls one
// that sets it (move.l #script, $859e4: 23fc xxxx xxxx 0008 59e4).
u32 script_of(std::span<const u8> p, u32 setup, u32 end) {
    for (u32 a = setup; a + 6 <= end; a += 2) {
        if (word_at(p, a) != 0x4eb9) continue;
        const u32 to = long_at(p, a + 2);
        for (u32 b = to; b + 10 <= std::min<size_t>(p.size(), to + 0x40); b += 2) {
            if (word_at(p, b) == 0x4e75) break;
            if (word_at(p, b) == 0x23fc && long_at(p, b + 6) == ram::kScript) return long_at(p, b + 2);
        }
    }
    return 0;
}

// A scene's enemy script, every step it can get to. A step is a byte and
// what follows it:
//   00                 stop
//   01-7f  w  m.l      an enemy of that type, its moves m; w frames to the next
//   80-f0  -  a.l      go to a
//   f1     w           wait w frames
//   f2     -  o.l a.l  if object o (its flags) is broken (bit 2), go to a
//   f3     -  o.l a.l  if object o's bit 1 is clear, go to a
//   f4     n  a.l      if n > RAM 8005a, go to a
//   f5     -  a.l      unless two play, go to a
//   f6     n  a.l      if more than n enemies are left, go to a
//   f7     n  a.l      if n < RAM 8086d + 80f2d, go to a
//   f8     n  a.l      if bit n of RAM 80052 is set, go to a
//   f9-ff  n  a.l      if RAM 8004f & n, go to a
std::vector<SpawnStep> steps_of(std::span<const u8> p, const Code &code, u32 script) {
    std::map<u32, SpawnStep> steps;
    std::vector<u32> work{script};
    const auto valid = [&](u32 a) { return a != 0 && a % 2 == 0 && a + 10 <= p.size(); };
    while (!work.empty() && steps.size() < 4096) {
        u32 a = work.back();
        work.pop_back();
        while (valid(a) && !steps.count(a)) {
            SpawnStep st;
            st.at = a;
            const u8 op = p[a], n = p[a + 1];
            u32 size = 6;
            bool on = true;
            char buf[96];
            if (op == 0) {
                st.kind = SpawnStep::Kind::End;
                st.text = "stop";
                on = false;
            } else if (op < 0x80) {
                st.kind = SpawnStep::Kind::Spawn;
                st.type = rom_byte(p, a);
                st.wait = rom_byte(p, a + 1);
                st.moves = long_at(p, a + 2);
                st.screen_dy = kScreenDy;
                // Its moves begin by putting it on screen: 01, three bytes,
                // then x and y (16.16).
                if (st.moves + 12 <= p.size() && p[st.moves] == 1) {
                    st.x = rom_word(p, st.moves + 4);
                    st.y = rom_word(p, st.moves + 8);
                }
                const u32 routine = long_at(p, code.handlers + 4u * op);
                for (int t = 1; t < 0x50 && code.handlers; ++t)
                    if (long_at(p, code.handlers + 4u * t) == routine) st.alike.push_back(t);
                std::snprintf(buf, sizeof buf, "enemy %02x, then %d frames", op, n);
                st.text = buf;
            } else if (op < 0xf1) {
                st.kind = SpawnStep::Kind::Goto;
                st.target = long_at(p, a + 2);
                st.text = "go to";
                work.push_back(st.target);
                on = false;
            } else if (op == 0xf1) {
                st.kind = SpawnStep::Kind::Wait;
                st.wait = rom_byte(p, a + 1);
                std::snprintf(buf, sizeof buf, "wait %d frames", n);
                st.text = buf;
                size = 2;
            } else {
                st.kind = SpawnStep::Kind::If;
                const u32 object = long_at(p, a + 2);
                if (op == 0xf2 || op == 0xf3) {
                    st.target = long_at(p, a + 6);
                    st.object = object - 1;  // its flags, at +1
                    size = 10;
                    std::snprintf(buf, sizeof buf, op == 0xf2 ? "if object %05x broke" : "if object %05x's bit 1 is clear",
                                  st.object);
                } else {
                    st.target = object;
                    switch (op) {
                    case 0xf4: std::snprintf(buf, sizeof buf, "if %d > RAM 8005a", n); break;
                    case 0xf5: std::snprintf(buf, sizeof buf, "unless two play"); break;
                    case 0xf6: std::snprintf(buf, sizeof buf, "if more than %d enemies are left", n); break;
                    case 0xf7: std::snprintf(buf, sizeof buf, "if %d < RAM 8086d + 80f2d", n); break;
                    case 0xf8: std::snprintf(buf, sizeof buf, "if bit %d of RAM 80052 is set", n); break;
                    default: std::snprintf(buf, sizeof buf, "if RAM 8004f & %02x", n); break;
                    }
                }
                st.text = std::string(buf) + ", go to";
                work.push_back(st.target);
            }
            steps[a] = st;
            if (!on) break;
            a += size;
        }
    }
    std::vector<SpawnStep> out;
    for (auto &[at, st] : steps) out.push_back(std::move(st));
    for (SpawnStep &st : out)
        if (st.kind == SpawnStep::Kind::Spawn)
            st.shared = static_cast<int>(std::count_if(out.begin(), out.end(), [&](const SpawnStep &o) {
                return o.kind == SpawnStep::Kind::Spawn && o.moves == st.moves;
            }));
    return out;
}

// The first even address from `from` where `pattern` matches (-1: a wild
// byte), before `to`.
std::optional<size_t> find(std::span<const u8> p, std::span<const int> pattern, size_t from = 0,
                           size_t to = SIZE_MAX) {
    to = std::min(to, p.size());
    for (size_t at = from; at + pattern.size() <= to; at += 2) {
        size_t i = 0;
        while (i < pattern.size() && (pattern[i] < 0 || p[at + i] == pattern[i])) ++i;
        if (i == pattern.size()) return at;
    }
    return std::nullopt;
}

std::string scene_name(u8 id) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "%d-%d", id >> 4, id & 15);
    return buf;
}

}  // namespace

std::vector<SceneInfo> find_scenes(std::span<const u8> p) {
    // The scene loader:
    //   lea     table, a0          41f9 xxxx xxxx
    //   lea     (a0,d0.w), a0      41f0 0000
    //   move.b  (a0)+, $85c29      13d8 0008 5c29
    // with 8 bytes a scene: its id, the enemy gauge, the left and right
    // limits, and the players' y.
    static constexpr std::array<int, 16> kLoader = {0x41, 0xf9, -1,   -1,   -1,   -1,   0x41, 0xf0,
                                                   0x00, 0x00, 0x13, 0xd8, 0x00, 0x08, 0x5c, 0x29};
    // ... and after it, each scene's setup routine:
    //   lea     routines, a0       41f9 xxxx xxxx
    //   movea.l (a0,d0.w), a0      2070 0000
    //   jsr     (a0)               4e90
    static constexpr std::array<int, 12> kSetups = {0x41, 0xf9, -1, -1, -1, -1, 0x20, 0x70, 0x00, 0x00, 0x4e, 0x90};
    // The routines that copy a 16x16 map into the background and foreground
    // layers: lea $8c000 (or $8d000), a1; move.w #15, d7; move.w #15, d6.
    static constexpr std::array<int, 14> kBgCopy = {0x43, 0xf9, 0x00, 0x08, 0xc0, 0x00, 0x3e,
                                                    0x3c, 0x00, 0x0f, 0x3c, 0x3c, 0x00, 0x0f};
    std::array<int, 14> fg_copy = kBgCopy;
    fg_copy[4] = 0xd0;

    // The routines that put an object's record into its slot:
    //   move.b (a0)+, 0(a1); move.b (a0)+, 3(a1); move.b 3(a1), $4c(a1); ...
    //   move.b (a0)+, 0(a1); lea 1(a0), a0; move.w (a0)+, 6(a1); ...
    static constexpr std::array<int, 18> kObjectA = {0x13, 0x58, 0x00, 0x00, 0x13, 0x58, 0x00, 0x03, 0x13,
                                                     0x69, 0x00, 0x03, 0x00, 0x4c, 0x33, 0x58, 0x00, 0x18};
    static constexpr std::array<int, 16> kObjectB = {0x13, 0x58, 0x00, 0x00, 0x41, 0xe8, 0x00, 0x01,
                                                     0x33, 0x58, 0x00, 0x06, 0x33, 0x58, 0x00, 0x08};
    // Each enemy's routine, by its type, from the loop over the enemies:
    //   lea $818a0, a0 ... lea handlers(pc), a3; movea.l (a3,d0.w), a3; jsr (a3)
    static constexpr std::array<int, 6> kCallHandler = {0x26, 0x73, 0x00, 0x00, 0x4e, 0x93};
    static constexpr std::array<int, 6> kEnemies = {0x41, 0xf9, 0x00, 0x08, 0x18, 0xa0};

    const auto loader = find(p, kLoader);
    if (!loader) return {};
    const auto setups = find(p, kSetups, *loader, *loader + 0x400);
    const auto bg_copy = find(p, kBgCopy), fg_copy_at = find(p, fg_copy);
    if (!setups || !bg_copy || !fg_copy_at) return {};
    const u32 table = long_at(p, *loader + 2), routines = long_at(p, *setups + 2);
    Code code;
    if (const auto a = find(p, kObjectA)) code.object_a = static_cast<u32>(*a);
    if (const auto b = find(p, kObjectB)) code.object_b = static_cast<u32>(*b);
    for (auto at = find(p, kCallHandler); at; at = find(p, kCallHandler, *at + 2)) {
        if (*at < 0x30 || word_at(p, *at - 4) != 0x47fa) continue;
        if (!find(p, kEnemies, *at - 0x30, *at)) continue;
        code.handlers = static_cast<u32>(*at - 2 + static_cast<s16>(word_at(p, *at - 2)));
        break;
    }

    std::vector<SceneInfo> out;
    for (u32 i = 0; i < 64; ++i) {
        const u32 at = table + i * 8;
        if (at + 8 > p.size() || p[at] == 0) break;
        SceneInfo s;
        s.name = scene_name(p[at]);
        s.enemies = p[at + 1];
        s.left = p[at + 2];
        s.right = p[at + 3];
        s.entry = at;
        s.setup = long_at(p, routines + i * 4);
        // In the setup routine, up to its first rts:
        //   lea map, a0; jsr copy     41f9 xxxx xxxx 4eb9 cccc cccc
        if (s.setup + 2 > p.size()) break;
        size_t end = s.setup;
        while (end + 2 <= p.size() && !(p[end] == 0x4e && p[end + 1] == 0x75)) end += 2;
        for (size_t a = s.setup; a + 12 <= end; a += 2) {
            if (p[a] != 0x41 || p[a + 1] != 0xf9 || p[a + 6] != 0x4e || p[a + 7] != 0xb9) continue;
            const u32 map = long_at(p, a + 2), copy = long_at(p, a + 8);
            if (map + 0x200 > p.size()) continue;  // 16 x 16 words
            // Layers 0 and 1 of Board::tile_layers(): the background and
            // the foreground.
            if (copy == *bg_copy) s.maps.push_back({0, map, 16, 16});
            if (copy == *fg_copy_at) s.maps.push_back({1, map, 16, 16});
        }
        if (code.object_a && code.object_b) s.objects = objects_of(p, code, s.setup, static_cast<u32>(end));
        s.script = script_of(p, s.setup, static_cast<u32>(end));
        if (s.script) s.steps = steps_of(p, code, s.script);
        // An object a step looks at, by its record (as the scene's objects
        // are shown) rather than its RAM slot.
        for (SpawnStep &st : s.steps)
            for (const SceneObject &o : s.objects)
                if (st.object && o.slot == st.object) {
                    char ram[16], record[16];
                    std::snprintf(ram, sizeof ram, "%05x", st.object);
                    std::snprintf(record, sizeof record, "%05x", o.record);
                    if (const size_t at = st.text.find(ram); at != std::string::npos) st.text.replace(at, 5, record);
                }
        out.push_back(std::move(s));
    }
    return out;
}

GameState game_state(const RamView &ram, const std::vector<SceneInfo> &scenes) {
    GameState g;
    if (scenes.empty() || ram.words.empty()) return g;
    const u8 flags = ram.byte(ram::kGameFlags), id = ram.byte(ram::kSceneId);
    const int index = ram.byte(ram::kScene);
    const bool in_scene = index < static_cast<int>(scenes.size()) && scenes[static_cast<size_t>(index)].name == scene_name(id);
    if (in_scene) {
        g.scene = index;
        g.enemies = ram.byte(ram::kEnemies);
        g.enemies_left = ram.byte(ram::kEnemiesLeft);
        g.script = (u32{ram.byte(ram::kScript)} << 24) | (u32{ram.byte(ram::kScript + 1)} << 16) |
                   (u32{ram.byte(ram::kScript + 2)} << 8) | ram.byte(ram::kScript + 3);
    }
    if (flags & 0x80) {  // a game
        g.playing = true;
        g.section = id == 0x55 ? "ending" : in_scene ? scene_name(id) : "game";
    } else if ((flags & 0x07) && ram.byte(ram::kAttractScreen) == 1) {
        g.section = in_scene ? "demo " + scene_name(id) : "demo";
    } else {
        switch (ram.byte(ram::kAttractScreen)) {
        case 4: g.section = "TAD logo"; break;
        case 2: g.section = "title"; break;
        default: g.section = "high scores"; break;
        }
        g.scene = -1;
        g.enemies = g.enemies_left = -1;
        g.script = 0;
    }
    return g;
}

std::vector<LiveObject> live_objects(const RamView &ram, const std::vector<SceneInfo> &scenes, int scene) {
    std::vector<LiveObject> out;
    const auto word = [&](u32 a) { return static_cast<int>(static_cast<s16>((ram.byte(a) << 8) | ram.byte(a + 1))); };
    // A slot: its type, flags, x (16.16) at 18, y at 1c, the box's y offset
    // at 46, half its width and height at 48 and 4a, and the hp at 4c. The
    // enemies' hit test (1a648, which 44 of their routines call) has the
    // box's centre at y - offset; the scene objects' (5f16) at y + offset.
    const auto add = [&](LiveObject::Kind kind, u32 slot) {
        LiveObject o;
        o.kind = kind;
        o.slot = slot;
        o.type = ram.byte(slot);
        o.half_w = word(slot + 0x48);
        o.half_h = word(slot + 0x4a);
        if (o.type == 0 || o.half_w <= 0 || o.half_h <= 0) return;
        o.x = word(slot + 0x18);
        const int offset = word(slot + 0x46);
        o.y = word(slot + 0x1c) + (kind == LiveObject::Kind::Object ? offset : -offset) + kScreenDy;
        o.hp = ram.byte(slot + 0x4c);
        o.broken = kind == LiveObject::Kind::Object && (ram.byte(slot + 1) & 0x04);
        out.push_back(o);
    };
    if (scene >= 0 && scene < static_cast<int>(scenes.size()))
        for (const SceneObject &so : scenes[static_cast<size_t>(scene)].objects) add(LiveObject::Kind::Object, so.slot);
    for (int i = 0; i < ram::kEnemyCount; ++i) {
        const u32 slot = ram::kEnemySlots + static_cast<u32>(i) * ram::kSlotSize;
        if (ram.byte(slot) < 0x50) add(LiveObject::Kind::Enemy, slot);
    }
    return out;
}

namespace {
// A tile layer's cells (16 x 16) as a scene's setup leaves them.
using Map = std::array<u16, 256>;

// A tile object's script (record +14 into its slot's +14) runs a step a hit
// (5bc6; also 5c8e, as its scene's routine says, and 5cfe, a blast), each
// step from the object's place in video RAM (record +18 into +34):
//   a word under fff9  a tile, at the next cell
//   fffb n             n bytes on
//   fffa a b c d       a thing comes (debris: 5e90)
//   fff9 n             a routine of the table at 5ef6 (the points it gives)
//   fffd y h           its box's y offset and half height
//   fffc               the step's end
//   fffe, ffff         the last step's end (ffff: it goes)
// The background's cells at 8c000, the foreground's at 8d000; 32 a row (the
// setup copies 16), 16 rows. The object's setup (5adc) writes no cell: as
// set up it is the map's.
void tile_states(std::span<const u8> p, const SceneObject &so, const std::array<Map, 2> &maps,
                 const std::array<int, 2> &banks, ObjectLook &l) {
    if (so.record + 22 > p.size()) return;
    u32 script = long_at(p, so.record + 14);
    const u32 at = long_at(p, so.record + 18);
    const int layer = at >= 0x8d000 && at < 0x8d400 ? 1 : at >= 0x8c000 && at < 0x8c400 ? 0 : -1;
    if (layer < 0) return;
    const u32 base = layer ? 0x8d000 : 0x8c000;
    std::vector<std::vector<std::pair<int, u16>>> steps(1);  // (cell, word) each step writes
    u32 a = at;
    for (int n = 0; n < 4096 && script + 2 <= p.size(); ++n) {
        const u16 w = word_at(p, script);
        script += 2;
        if (w < 0xfff9) {
            const u32 cell = (a - base) / 2;
            if (a >= base && a < base + 0x400 && cell % 32 < 16) steps.back().push_back({static_cast<int>(cell / 32 * 16 + cell % 32), w});
            a += 2;
        } else if (w >= 0xfffe) {
            break;
        } else if (w == 0xfffd) {
            script += 4;
        } else if (w == 0xfffc) {
            steps.emplace_back();
            a = at;
        } else if (w == 0xfffb) {
            a += static_cast<u32>(static_cast<s16>(word_at(p, script)));
            script += 2;
        } else {
            script += w == 0xfffa ? 8 : 2;
        }
    }
    // Its area: the cells its steps write, and its box (x and y as the map
    // has them).
    int c0 = 16, c1 = -1, r0 = 16, r1 = -1;
    auto take = [&](int c, int r) {
        c0 = std::min(c0, c), c1 = std::max(c1, c), r0 = std::min(r0, r), r1 = std::max(r1, r);
    };
    for (const auto &step : steps)
        for (const auto &[cell, w] : step) take(cell % 16, cell / 16);
    if (so.half_w.value > 0 && so.half_h.value > 0) {
        const auto cell = [](int px) { return std::clamp(px < 0 ? (px - 15) / 16 : px / 16, 0, 15); };
        take(cell(so.x.value - so.half_w.value), cell(so.y.value - so.half_h.value));
        take(cell(so.x.value + so.half_w.value - 1), cell(so.y.value + so.half_h.value - 1));
    }
    if (c1 < c0 || r1 < r0) return;
    Map cells = maps[static_cast<size_t>(layer)];
    auto state = [&] {
        std::vector<SpriteInfo> out;
        for (int r = r0; r <= r1; ++r)
            for (int c = c0; c <= c1; ++c) {
                const u16 w = cells[static_cast<size_t>(r * 16 + c)];
                SpriteInfo s;
                s.index = r * 16 + c;
                s.bank = banks[static_cast<size_t>(layer)];
                s.colour = w >> 12;
                s.x = c * 16;
                s.y = r * 16 + kScreenDy;
                s.tiles = {w & 0xfffu};
                out.push_back(std::move(s));
            }
        return out;
    };
    l.layer = layer;
    l.states.push_back(state());
    for (const auto &step : steps) {
        bool changed = false;
        for (const auto &[cell, w] : step) {
            u16 &now = cells[static_cast<size_t>(cell)];
            changed |= now != w;
            now = w;
        }
        if (changed) l.states.push_back(state());
    }
}

// A sprite object's frame (record +4 into its slot's +8), drawn with its
// attribute (+2 into +6) at x, y (+6, +8). From type 2 on, its script (+22
// into +14) gives it the next frame a hit (5d72): a word under 8000 a frame;
// fffd y h its box; fffa a b c d a thing comes; fffe, ffff the end; any
// other a routine and its number.
void frame_states(std::span<const u8> p, const FrameTables &t, const SceneObject &so, ObjectLook &l) {
    const u32 r = so.record;
    if (r + 12 > p.size()) return;
    const u16 attr = word_at(p, r + 2);
    auto state = [&](u16 frame) {
        std::vector<SpriteInfo> out = frame_sprites(p, t, frame, attr);
        for (SpriteInfo &s : out) {
            s.x += so.x.value;
            s.y += so.y.value + kScreenDy;
        }
        return out;
    };
    u16 frame = word_at(p, r + 4);
    if (frame) l.states.push_back(state(frame));
    if (so.type < 2 || r + 26 > p.size()) return;
    u32 script = long_at(p, r + 22);
    for (int n = 0; n < 1024 && script && script + 2 <= p.size(); ++n) {
        const u16 w = word_at(p, script);
        script += 2;
        if (w < 0x8000) {
            if (w && w != frame) l.states.push_back(state(w));
            frame = w;
        } else if (w >= 0xfffe) {
            break;
        } else {
            script += w == 0xfffd ? 4 : w == 0xfffa ? 8 : 2;
        }
    }
}
}  // namespace

// The layers as a scene's setup leaves them: the maps it copies (55c2,
// 55f6), and where it copies none, the scene's before's.
std::vector<ObjectLook> object_looks(const std::vector<SceneInfo> &scenes, int scene, std::span<const u8> program,
                                     const FrameTables &t, const std::array<int, 2> &banks) {
    std::vector<ObjectLook> out;
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) return out;
    std::array<Map, 2> maps{};
    for (int layer = 0; layer < 2; ++layer)
        for (int s = scene; s >= 0; --s) {
            const std::vector<SceneMap> &m = scenes[static_cast<size_t>(s)].maps;
            const auto it = std::find_if(m.begin(), m.end(), [&](const SceneMap &k) { return k.layer == layer; });
            if (it == m.end()) continue;
            if (it->address + 0x200 <= program.size())
                for (size_t i = 0; i < 256; ++i) maps[static_cast<size_t>(layer)][i] = word_at(program, it->address + 2 * i);
            break;
        }
    for (const SceneObject &so : scenes[static_cast<size_t>(scene)].objects) {
        ObjectLook &l = out.emplace_back();
        if (so.tiles) tile_states(program, so, maps, banks, l);
        else frame_states(program, t, so, l);
    }
    return out;
}

// A scene's setup loads its colours into the palette's buffer (5554):
//   lea table, a0; move.b $85c28, d0; andi.l #$ff, d0; mulu.w #$600, d0
// its first 100 words over the buffer's first, the next 200 over its words
// 200 to 3ff; the rest of the buffer is as the game's start loads it (7b6:
// lea table, a0; lea $86c5c, a1; lea $85c3e, a2). The buffer goes to the
// palette RAM in four parts of 100 words (1108: lea $86c5c, a0; then lea
// part, a1; move.w #$7f, d0; move.l (a0)+, (a1)+; dbra d0, ... each).
std::vector<int> scene_palette(std::span<const u8> p, int scene) {
    static constexpr std::array<int, 22> kLoad = {0x41, 0xf9, -1,   -1,   -1,   -1,   0x10, 0x39, 0x00, 0x08, 0x5c,
                                                  0x28, 0x02, 0x80, 0x00, 0x00, 0x00, 0xff, 0xc0, 0xfc, 0x06, 0x00};
    static constexpr std::array<int, 18> kStart = {0x41, 0xf9, -1, -1, -1, -1, 0x43, 0xf9, 0x00,
                                                   0x08, 0x6c, 0x5c, 0x45, 0xf9, 0x00, 0x08, 0x5c, 0x3e};
    static constexpr std::array<int, 12> kUpload = {0x41, 0xf9, 0x00, 0x08, 0x6c, 0x5c, 0x43, 0xf9, -1, -1, -1, -1};
    const auto load = find(p, kLoad), start = find(p, kStart);
    if (!load || !start || scene < 0) return {};
    const u32 table = long_at(p, *load + 2) + static_cast<u32>(scene) * 0x600, first = long_at(p, *start + 2);
    std::optional<size_t> upload;
    for (auto at = find(p, kUpload); at && !upload; at = find(p, kUpload, *at + 2)) {
        bool parts = true;
        for (size_t k = 0; k < 4; ++k)
            parts &= word_at(p, *at + 6 + 16 * k) == 0x43f9 && word_at(p, *at + 12 + 16 * k) == 0x303c &&
                     word_at(p, *at + 14 + 16 * k) == 0x007f && word_at(p, *at + 16 + 16 * k) == 0x22d8;
        if (parts) upload = *at;
    }
    if (!upload || table + 0x600 > p.size() || first + 0x800 > p.size()) return {};
    std::array<u16, 0x400> buffer{};
    for (size_t i = 0; i < buffer.size(); ++i) buffer[i] = word_at(p, first + 2 * i);
    for (size_t i = 0; i < 0x100; ++i) buffer[i] = word_at(p, table + 2 * i);
    for (size_t i = 0; i < 0x200; ++i) buffer[0x200 + i] = word_at(p, table + 0x200 + 2 * i);
    std::vector<int> out(2048, -1);
    for (size_t k = 0; k < 4; ++k) {
        const u32 part = long_at(p, *upload + 8 + 16 * k);
        if (part < 0x8e800 || part + 0x200 > 0x8e800 + 2 * out.size()) return {};
        for (size_t i = 0; i < 0x100; ++i) out[(part - 0x8e800) / 2 + i] = buffer[k * 0x100 + i];
    }
    return out;
}

// The routine that puts an object's frame in the sprite list:
//   andi.w #$3ff,d0; lea alt,a1; bra ...; andi.w #$fff,d0; lea main,a1; lsl.w #2,d0; movea.l (a1,d0.w),a1
FrameTables find_frame_tables(std::span<const u8> p) {
    FrameTables t;
    for (size_t a = 0; a + 14 <= p.size(); a += 2) {
        if (word_at(p, a) != 0x0240 || word_at(p, a + 2) != 0x0fff || word_at(p, a + 4) != 0x43f9 ||
            word_at(p, a + 10) != 0xe548 || word_at(p, a + 12) != 0x2271)
            continue;
        t.main = long_at(p, a + 6);
        for (size_t b = a >= 0x20 ? a - 0x20 : 0; b + 10 <= a; b += 2)
            if (word_at(p, b) == 0x0240 && word_at(p, b + 2) == 0x03ff && word_at(p, b + 4) == 0x43f9) t.alt = long_at(p, b + 6);
        break;
    }
    if (t.main + 4 * 0x1000 > p.size()) t.main = 0;
    if (t.alt + 4 * 0x400 > p.size()) t.alt = 0;
    return t;
}

// A frame is a list of sprites of 4 words: dx, dy, attribute (bit 12: the
// last), tile. The attribute is or-ed with the slot's (its colour...).
std::vector<SpriteInfo> frame_sprites(std::span<const u8> p, const FrameTables &t, u32 frame, u32 attr) {
    std::vector<SpriteInfo> out;
    const u32 table = (frame & 0x1000) ? t.alt : t.main;
    if (!table) return out;
    u32 at = long_at(p, table + 4 * ((frame & 0x1000) ? (frame & 0x3ff) : (frame & 0xfff)));
    for (int n = 0; n < 64 && at + 8 <= p.size(); ++n, at += 8) {
        const u16 a = static_cast<u16>(word_at(p, at + 4) | attr);
        SpriteInfo s;
        s.index = n;
        s.bank = 3;
        s.colour = a & 15;
        s.flip_y = a & 0x4000;
        s.flip_x = a & 0x2000;
        s.behind = a & 0x0800;
        s.w = ((a >> 7) & 7) + 1;
        s.h = ((a >> 4) & 7) + 1;
        s.x = static_cast<s16>(word_at(p, at));
        s.y = static_cast<s16>(word_at(p, at + 2));
        const u32 code = word_at(p, at + 6) & 0x1fff;
        for (int r = 0; r < s.h; ++r)
            for (int c = 0; c < s.w; ++c) s.tiles.push_back(code + static_cast<u32>(c * s.h + r));
        if (code || n) out.push_back(std::move(s));
        if (word_at(p, at + 4) & 0x1000) break;
    }
    return out;
}

// Read from the code: the object draw routine (frame, attribute, position,
// the depth it sorts by), the enemy routines: their moves' commands (handler
// table 1a9fe), the body table (box, points, hits), the animation stepper,
// the hit flash, the shot routine (whom to aim at) and the score routine.
SlotField enemy_field(int offset) {
    using S = SlotField::Shown;
    switch (offset) {
    case 0x00: return {"type", 0, S::Hex};
    case 0x01:
        return {"flags", 0, S::Hex,
                "Bit 0: it flashes after a hit. 2: it falls when what it stands on (+50) breaks. "
                "3: its depth (+0a) stays put as it moves. 4: it's drawn in colour 4."};
    case 0x04: return {"body (its box, points and hits)", 0, S::Number, "A row of the body table at 1ab42."};
    case 0x05: return {"flashes left", 0, S::Number, "Counts down every other frame after a hit."};
    case 0x06: return {"sprite attribute"};
    case 0x07: return {"colour"};
    case 0x08: return {"frame"};
    case 0x0a:
        return {"depth (draw order)", 0, S::Number,
                "Things are drawn from the far depth to the near one; it follows y unless flag 3 holds it. "
                "A fall ends there."};
    case 0x10: return {"animation flags", 0, S::Hex, "Bit 6: its animation came to its end."};
    case 0x11: return {"frames per animation step"};
    case 0x12: return {"frames to the next step"};
    case 0x13: return {"animation step", 0, S::Number, "From 0, as its animation runs; it shoots at some steps."};
    case 0x14: return {"animation (where in the ROM)", 4, S::Hex, "Its next frame number is read from there."};
    case 0x18: return {"x", 4, S::Fixed, "In pixels, with a fraction."};
    case 0x1c: return {"y", 4, S::Fixed, "In pixels, with a fraction. On the picture (as the Enemies tab has it) it's 16 less."};
    case 0x24: return {"x speed", 4, S::Fixed, "Pixels a frame. Some moves add more with the difficulty."};
    case 0x28: return {"y speed", 4, S::Fixed, "Pixels a frame."};
    case 0x30: return {"move", 0, S::Hex, "The command of its moves it's running (10 and up last; below 10 they're done at once)."};
    case 0x31: return {"move flags", 0, S::Hex, "Bit 7: the move just began. 6: the move is done."};
    case 0x32: return {"more flags", 0, S::Hex};
    case 0x34: return {"moves (where in the ROM)", 4, S::Hex};
    case 0x38: return {"where the move ends", 4, S::Fixed, "The move ends as it passes this x (this y, for a jump)."};
    case 0x3c: return {"where it falls to", 0, S::Number, "The depth it falls to if what it stands on breaks."};
    case 0x40: return {"points", 4, S::Bcd, "Added to the score of the player who shoots it (shared by its body)."};
    case 0x44: return {"box x"};
    case 0x46: return {"box y", 0, S::Number, "How far above y the box's centre is (below, for a scene's objects)."};
    case 0x48: return {"box half width"};
    case 0x4a: return {"box half height"};
    case 0x4c: return {"hits it takes"};
    case 0x4d:
        return {"whom it shoots at", 0, S::Number,
                "0: either, by turns. 1: the nearer player. 2: the one with more lives. 3: by another of the "
                "players' counters."};
    case 0x4e: return {"colour as it flashes"};
    case 0x4f: return {"facing", 0, S::Number, "3: right, 7: left."};
    case 0x50:
        return {"what it stands on (in work RAM)", 4, S::Hex,
                "A flags byte of another thing: when its bit 2 is set (it broke), this one falls."};
    default: return {};
    }
}

}  // namespace tad::bloodbro
