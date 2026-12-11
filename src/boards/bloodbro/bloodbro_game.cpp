// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/bloodbro/bloodbro_game.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>

namespace tad::bloodbro {

namespace {

u32 long_at(std::span<const u8> p, size_t at) {
    return at + 4 <= p.size() ? (u32{p[at]} << 24) | (u32{p[at + 1]} << 16) | (u32{p[at + 2]} << 8) | p[at + 3] : 0;
}
u16 word_at(std::span<const u8> p, size_t at) {
    return at + 2 <= p.size() ? static_cast<u16>((p[at] << 8) | p[at + 1]) : 0;
}
RomValue rom_byte(std::span<const u8> p, u32 at) { return at < p.size() ? RomValue{at, 1, p[at]} : RomValue{}; }
RomValue rom_word(std::span<const u8> p, u32 at) { return {at, 2, static_cast<s16>(word_at(p, at))}; }

// The routines and tables that what follows reads the scenes with.
struct Code {
    u32 object_a = 0, object_b = 0;  // put an object's record into its slot (two kinds)
    u32 handlers = 0;                // each enemy type's routine
    // What a scene's routine of each frame calls to make things fall
    // (falls_of()): with a record (a0) and a slot (a1), each kind of
    // SceneFall::Kind; and with a slot (a0), run its script's next step or
    // clear its first step's cells.
    std::array<u32, 3> fall{};
    u32 run_step = 0, clear_cells = 0;
    // The routine of the enemies whose moves' commands are the handler
    // table's, 08 among them: lea 1(a6), a6; movea.l (a6), a6 (go on
    // there). Most enemies' (11, 12...); the others run commands of their
    // own, with another 08 or none.
    u32 moves_runner = 0;
};

// The objects a scene's setup routine puts on screen, from its start to its
// first rts. It loads them in loops like:
//   lea     records(pc), a0    41fa dddd     (lea records, a0 in a copy)
//   lea     slot, a1           43f9 xxxx xxxx
//   moveq   #n, d7             7e0n
//   jsr     object_a           4eb9 xxxx xxxx
//   lea     $60(a1), a1        43e9 0060
//   dbra    d7, -12            51cf fff4
// each call taking the next record (a0 goes on from one loop to the next).
// A call the editor sent through a stub (hide_objects()): the records it
// skips, each tested in turn, then on to the routine:
//   cmpa.l #record, a0   b1fc rrrr rrrr
//   beq.w  skip          6700 dddd
//   ...
//   jmp    routine       4ef9 xxxx xxxx
// and at each skip, the slot left empty (type 0: the objects' loop at
// 5b96 passes it by) and a0 past the record:
//   clr.b  (a1)          4211
//   lea    n(a0), a0     41e8 00nn
//   rts                  4e75
struct Stub {
    u32 routine = 0;
    std::vector<u32> hidden;
};
Stub stub_at(std::span<const u8> p, const Code &code, u32 a) {
    Stub s;
    for (int i = 0; i < 256 && u64{a} + 10 <= p.size(); ++i, a += 10) {
        if (word_at(p, a) == 0x4ef9) {
            const u32 r = long_at(p, a + 2);
            if (r == code.object_a || r == code.object_b) s.routine = r;
            return s.routine ? s : Stub{};
        }
        if (word_at(p, a) != 0xb1fc || word_at(p, a + 6) != 0x6700) return {};
        s.hidden.push_back(long_at(p, a + 2));
    }
    return {};
}

// The script an object's hits run (from its slot's +14, at 5b96 for tile
// objects and 5d90/5e24 for sprites): each time its hits run out, the
// commands on to the next stop, a word each:
//   0000-7fff  tile objects: the next cell of its tiles (+34 on); sprites:
//              its picture (+08), then stop till the next time
//   ffff       it's gone; fffe: it stays as it is, hit no more
//   fffd w w   its box (+46, +4a)
//   fffc       tile objects: stop till the next time
//   fffb n     tile objects: n bytes on in its tiles
//   fffa ...   put a thing in (5e90: an enemy slot, 4 words)
//   fff9 i     drop the reward i of the table 5ecc reads (5ef6): sprites take
//              any other negative word for this, and drop nothing when an
//              enemy broke them (+31 bit 2: 060042, 01abdc)
// Other words, on tile objects: cells too.
std::vector<ObjectDrop> drops_of(std::span<const u8> p, u32 script, bool tiles, int hp) {
    std::vector<ObjectDrop> out;
    int stage = 1;
    hp = std::max(hp, 1);
    for (u32 a = script, n = 0; u64{a} + 2 <= p.size() && n < 512; ++n) {
        const u16 w = word_at(p, a);
        a += 2;
        if (!(w & 0x8000)) {
            if (!tiles) ++stage;
        } else if (w == 0xffff || w == 0xfffe) {
            break;
        } else if (w == 0xfffd) {
            a += 4;
        } else if (w == 0xfffa) {
            a += 8;
        } else if (tiles && w == 0xfffc) {
            ++stage;
        } else if (tiles && w == 0xfffb) {
            a += 2;
        } else if (!tiles || w == 0xfff9) {
            out.push_back({rom_word(p, a), stage * hp});
            a += 2;
        }
    }
    return out;
}

std::vector<SceneObject> objects_of(std::span<const u8> p, const Code &code, u32 setup, u32 end) {
    std::vector<SceneObject> out;
    std::optional<u32> a0, a1;
    for (u32 a = setup; a + 6 <= end; a += 2) {
        const u16 w = word_at(p, a);
        if (w == 0x41fa) {
            a0 = a + 2 + static_cast<s16>(word_at(p, a + 2));
        } else if (w == 0x41f9) {  // in a setup add_scene() copied
            a0 = long_at(p, a + 2);
        } else if (w == 0x43f9) {
            a1 = long_at(p, a + 2);
        } else if (w == 0x4eb9 && a0 && a1) {
            u32 routine = long_at(p, a + 2);
            Stub stub;
            if (routine != code.object_a && routine != code.object_b) {
                stub = stub_at(p, code, routine);
                if (!stub.routine) continue;
                routine = stub.routine;
            }
            int count = 1;
            if (a >= 2 && (word_at(p, a - 2) & 0xff00) == 0x7e00 && word_at(p, a + 6) == 0x43e9 &&
                word_at(p, a + 8) == ram::kSlotSize && word_at(p, a + 10) == 0x51cf)
                count = (word_at(p, a - 2) & 0xff) + 1;
            for (int i = 0; i < count && out.size() < 256; ++i) {
                const u32 r = *a0;
                if (u64{r} + 26 > p.size()) return out;
                SceneObject o;
                o.record = r;
                o.slot = *a1;
                o.type = p[r];
                o.screen_dy = kScreenDy;
                o.call = a;
                o.hidden = std::find(stub.hidden.begin(), stub.hidden.end(), r) != stub.hidden.end();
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
                    o.points = {r + 10, 4, static_cast<int>(long_at(p, r + 10))};
                    o.script = long_at(p, r + 14);
                    o.drops = drops_of(p, o.script, true, o.hp.value);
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
                        o.points = {r + 18, 4, static_cast<int>(long_at(p, r + 18))};
                        o.script = long_at(p, r + 22);
                        o.drops = drops_of(p, o.script, false, o.hp.value);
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
// that sets it (move.l #script, $859e4: 23fc xxxx xxxx 0008 59e4), or (a
// scene add_scene() made) sets it itself, last.
u32 script_of(std::span<const u8> p, u32 setup, u32 end) {
    u32 script = 0;
    // (Places in 64 bits: one from an edited program can be near the end of 32.)
    for (u64 a = setup; a + 6 <= end && a + 6 <= p.size(); a += 2) {
        if (a + 10 <= end && word_at(p, a) == 0x23fc && long_at(p, a + 6) == ram::kScript) script = long_at(p, a + 2);
        if (word_at(p, a) != 0x4eb9) continue;
        const u64 to = long_at(p, a + 2);
        for (u64 b = to; b + 10 <= std::min<u64>(p.size(), to + 0x40); b += 2) {
            if (word_at(p, b) == 0x4e75) break;
            if (word_at(p, b) == 0x23fc && long_at(p, b + 6) == ram::kScript) {
                script = long_at(p, b + 2);
                break;
            }
        }
    }
    return script;
}

// A spawn the editor hid (edit_script()) is the wait the spawn had, a jump
// over it, then the spawn as it was:
//   f1 w  80 48 (a + 14).l  t w m.l      (a wait of w > 0 frames)
//         80 48 (a + 12).l  t 0 m.l      (none)
// The jump's second byte, which the game skips, marks it: the game's own
// jumps are f0 ff.
constexpr u8 kHideJump = 0x80, kHideMark = 0x48;

// Where a hidden spawn's spawn is, and the step's size; 0 if the step at
// `a` isn't one.
std::pair<u32, u32> hidden_spawn(std::span<const u8> p, u32 a) {
    if (u64{a} + 14 <= p.size() && p[a] == 0xf1 && p[a + 2] == kHideJump && p[a + 3] == kHideMark &&
        long_at(p, a + 4) == a + 14 && p[a + 8] > 0 && p[a + 8] < 0x80)
        return {a + 8, 14};
    if (u64{a} + 12 <= p.size() && p[a] == kHideJump && p[a + 1] == kHideMark && long_at(p, a + 2) == a + 12 &&
        p[a + 6] > 0 && p[a + 6] < 0x80)
        return {a + 6, 12};
    return {0, 0};
}

// A scene's enemy script, every step it can get to. A step is a byte and
// what follows it:
//   00                 stop
//   01-7f  w  m.l      an enemy of that type, its moves m; w frames to the next
//   80-f0  -  a.l      go to a
//   f1     w           wait w frames
//   f2     -  o.l a.l  if object o (its flags) is broken (bit 2), go to a
//   f3     -  o.l a.l  if object o's bit 1 is clear, go to a
//   f4     n  a.l      if n > RAM 8005a (the rank), go to a
//   f5     -  a.l      unless bit 2 of RAM 80058 (two play), go to a
//   f6     n  a.l      if n < RAM 85c21 (the enemies left), go to a
//   f7     n  a.l      if n < RAM 8086d + 80f2d (the players' dynamite), go to a
//   f8     n  a.l      if bit n of RAM 80052 (a random byte) is set, go to a
//   f9-ff  n  a.l      if RAM 8004f (the frame count) & n, go to a
// (the interpreter at 18324; ram_names() says what the RAM is).
std::vector<SpawnStep> steps_of(std::span<const u8> p, const Code &code, u32 script) {
    std::map<u32, SpawnStep> steps;
    std::vector<u32> work{script};
    const auto valid = [&](u32 a) { return a != 0 && a % 2 == 0 && u64{a} + 10 <= p.size(); };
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
            if (const auto [spawn, hidden_size] = hidden_spawn(p, a); spawn) {
                st.kind = SpawnStep::Kind::Spawn;
                st.hidden = true;
                st.type = rom_byte(p, spawn);
                // Its wait is the wait step's (none: 0, which can't change
                // in place).
                if (op == 0xf1) st.wait = rom_byte(p, a + 1);
                else st.wait.value = 0;
                st.moves = long_at(p, spawn + 2);
                st.screen_dy = kScreenDy;
                if (u64{st.moves} + 12 <= p.size() && p[st.moves] == 1) {
                    st.x = rom_word(p, st.moves + 4);
                    st.y = rom_word(p, st.moves + 8);
                }
                const u32 routine = long_at(p, code.handlers + 4u * p[spawn]);
                for (int t = 1; t < 0x50 && code.handlers; ++t)
                    if (long_at(p, code.handlers + 4u * t) == routine) st.alike.push_back(t);
                st.own_moves = code.moves_runner && routine == code.moves_runner;
                std::snprintf(buf, sizeof buf, "enemy %02x, hidden, then %d frames", p[spawn], st.wait.value);
                st.text = buf;
                size = hidden_size;
            } else if (op == 0) {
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
                if (u64{st.moves} + 12 <= p.size() && p[st.moves] == 1) {
                    st.x = rom_word(p, st.moves + 4);
                    st.y = rom_word(p, st.moves + 8);
                }
                const u32 routine = long_at(p, code.handlers + 4u * op);
                for (int t = 1; t < 0x50 && code.handlers; ++t)
                    if (long_at(p, code.handlers + 4u * t) == routine) st.alike.push_back(t);
                st.own_moves = code.moves_runner && routine == code.moves_runner;
                std::snprintf(buf, sizeof buf, "enemy %02x, then %d frames", op, n);
                st.text = buf;
            } else if (op < 0xf1) {
                st.kind = SpawnStep::Kind::Goto;
                st.target = long_at(p, a + 2);
                st.jump = {a + 2, 4, static_cast<int>(st.target)};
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
                    st.jump = {a + 6, 4, static_cast<int>(st.target)};
                    st.object = object - 1;  // its flags, at +1
                    st.reads = {object};
                    size = 10;
                    std::snprintf(buf, sizeof buf, op == 0xf2 ? "if object %05x broke" : "if object %05x's bit 1 is clear",
                                  st.object);
                } else {
                    st.target = object;
                    st.jump = {a + 2, 4, static_cast<int>(st.target)};
                    if (op != 0xf5) st.value = rom_byte(p, a + 1);
                    switch (op) {
                    case 0xf4:
                        std::snprintf(buf, sizeof buf, "if the rank is under %d", n);
                        st.reads = {0x8005a};
                        break;
                    case 0xf5:
                        std::snprintf(buf, sizeof buf, "unless two play");
                        st.reads = {ram::kGameFlags};
                        break;
                    case 0xf6:
                        std::snprintf(buf, sizeof buf, "if more than %d enemies are left", n);
                        st.reads = {ram::kEnemiesLeft};
                        break;
                    case 0xf7:
                        std::snprintf(buf, sizeof buf, "if the players have more than %d dynamite", n);
                        st.reads = {0x8086d, 0x80f2d};
                        break;
                    case 0xf8:
                        std::snprintf(buf, sizeof buf, "at random (bit %d of the random byte)", n);
                        st.reads = {0x80052};
                        break;
                    default:
                        std::snprintf(buf, sizeof buf, "if the frame count & %02x", n);
                        st.reads = {0x8004f};
                        break;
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

bool slot_flags(u32 a) { return (a & 1) && a >= 0x80001 && a < 0x86000; }

// What a scene's routine of each frame makes fall: blocks like
//   btst    #2, guard+1        0839 0002 xxxx xxxx   (falling: no more)
//   bne     next
//   btst    #6, $85c26         (the scene's enemies all beaten)
//   bne     go
//   btst    #1, trigger+1      0839 0001 xxxx xxxx   (or lea trigger, a0;
//   beq     next                                     btst #1, 1(a0))
// go: things that come (smoke, blasts), then any of
//   lea     record(pc), a0; lea slot, a1; jsr fall     41fa dddd 43f9 ... 4eb9 ...
//   lea     slot, a1; move.w #n, d7; moveq #0, d0; move.b d0, 0(a1);
//           lea $60(a1), a1; dbra d7      (n + 1 slots freed)
//   clr.b   slot (move.b #0)             13fc 0000 xxxx xxxx
//   lea     slot, a0; jsr run_step       (its script's next step)
//   lea     slot, a0; move.l #script, $14(a0); jsr clear_cells
// till the next block, or the routine's rts.
std::vector<SceneFall> falls_of(std::span<const u8> p, const Code &code, u32 from, u32 end) {
    std::vector<SceneFall> out;
    std::optional<SceneFall> b;
    auto close = [&] {
        if (b && (!b->starts.empty() || !b->cleared.empty())) out.push_back(std::move(*b));
        b.reset();
    };
    u32 a0 = 0, a1 = 0, script = 0;
    int count = -1;
    bool zero = false;
    for (u32 a = from; a + 2 <= end; a += 2) {
        const u16 w = word_at(p, a);
        const auto at = [&](u32 k) { return a + k + 2 <= end ? word_at(p, a + k) : u16{0}; };
        const auto long_of = [&](u32 k) { return a + k + 4 <= end ? long_at(p, a + k) : 0u; };
        if (w == 0x0839 && at(2) == 2 && slot_flags(long_of(4))) {
            close();
            b = SceneFall{};
            b->at = a;
            continue;
        }
        if (!b) continue;
        if (w == 0x0839 && at(2) == 1 && slot_flags(long_of(4)) && !b->trigger) b->trigger = long_of(4) - 1;
        if (w == 0x41f9) {
            a0 = long_of(2);
            script = 0;
            if (at(6) == 0x0828 && at(8) == 1 && at(10) == 1 && !b->trigger) b->trigger = a0;
        }
        if (w == 0x43f9) {
            a1 = long_of(2);
            count = -1;
            zero = false;
        }
        if (w == 0x41fa && at(4) == 0x43f9 && at(10) == 0x4eb9) {
            const u32 to = long_of(12);
            for (size_t k = 0; k < code.fall.size(); ++k)
                if (code.fall[k] && to == code.fall[k])
                    b->starts.push_back({long_of(6), a + 2 + static_cast<u32>(static_cast<s16>(at(2))),
                                         static_cast<SceneFall::Kind>(k)});
        }
        if (w == 0x217c && at(6) == 0x0014) script = long_of(2);
        if (w == 0x4eb9 && a0) {
            const u32 to = long_of(2);
            if (to && to == code.run_step) {
                auto it = std::find_if(b->steps.begin(), b->steps.end(), [&](const auto &k) { return k.first == a0; });
                if (it == b->steps.end()) b->steps.push_back({a0, 1});
                else ++it->second;
            }
            if (to && to == code.clear_cells) b->cleared.push_back({a0, script});
        }
        if ((w & 0xff00) == 0x7e00) count = w & 0xff;
        if (w == 0x3e3c) count = at(2);
        if (w == 0x7000) zero = true;
        if (w == 0x1340 && at(2) == 0 && at(4) == 0x43e9 && at(6) == ram::kSlotSize && at(8) == 0x51cf && a1 &&
            count >= 0 && zero)
            for (int i = 0; i <= count && i < 256; ++i) b->removed.push_back(a1 + static_cast<u32>(i) * ram::kSlotSize);
        if (w == 0x13fc && at(2) == 0 && slot_flags(long_of(4) + 1)) b->removed.push_back(long_of(4));
    }
    close();
    return out;
}

// The game reads its scenes by their place in its tables (kScene, counted
// from 0; 565a adds 1 to go on to the next): the scene loader
//   lea     table, a0          41f9 xxxx xxxx
//   lea     (a0,d0.w), a0      41f0 0000
//   move.b  (a0)+, $85c29      13d8 0008 5c29
// with 8 bytes a scene: its id, the enemy gauge, the left and right
// limits, and the players' y; and after it, each scene's setup routine:
//   lea     routines, a0       41f9 xxxx xxxx
//   movea.l (a0,d0.w), a0      2070 0000
//   jsr     (a0)               4e90
constexpr std::array<int, 16> kLoader = {0x41, 0xf9, -1,   -1,   -1,   -1,   0x41, 0xf0,
                                         0x00, 0x00, 0x13, 0xd8, 0x00, 0x08, 0x5c, 0x29};
constexpr std::array<int, 12> kSetups = {0x41, 0xf9, -1, -1, -1, -1, 0x20, 0x70, 0x00, 0x00, 0x4e, 0x90};
// The routine each frame, by the scene, as the setups' are called:
//   move.b $85c28, d0; andi.w #$ff, d0; lsl.w #2, d0
//   lea routines, a0; movea.l (a0,d0.w), a0; jsr (a0)
constexpr std::array<int, 24> kPerFrame = {0x10, 0x39, 0x00, 0x08, 0x5c, 0x28, 0x02, 0x40, 0x00, 0xff, 0xe5, 0x48,
                                           0x41, 0xf9, -1,   -1,   -1,   -1,   0x20, 0x70, 0x00, 0x00, 0x4e, 0x90};

// What else reads the scene's place reads tables of the game's 20 scenes
// with it: the colours (5554, 572e: 40800 + 600 a scene), the stage's title
// when a stage begins (56da: each fourth scene; 56fe: 4d000 + 200), the
// rank (14a34: 14828, by the difficulty too), the bosses' gauge (173ee:
// by the stage) and others (158b8, 17318). A scene the editor adds
// (add_scene()) has them as the scene it was made from: the tables, longer,
// go into a block in the free space, and those reads go through a routine
// of the block that gives that scene's place instead:
//   look:  move.l a0, -(a7); moveq #0, d0; move.b $85c28, d0
//          lea look(pc), a0; move.b (a0,d0.w), d0; movea.l (a7)+, a0; rts
//   intro: the same from `intro`: 0 where a stage begins (its title first)
//   add:   for the rank's add.b $85c28, d0: move.l a0, -(a7); move.w d1, -(a7)
//          moveq #0, d1; move.b $85c28, d1; lea look(pc), a0
//          add.b (a0,d1.w), d0; move.w (a7)+, d1; movea.l (a7)+, a0; rts
//   last:  for the check after a scene, cmpi.b #$54, $85c29 (5-4: the
//          ending next, else the next scene), which becomes jsr last; nop:
//          movem.l d0/a0, -(a7); moveq #0, d0; move.b $85c28, d0;
//          lsl.w #3, d0; lea scenes+8(pc), a0; tst.b (a0,d0.w);
//          movem.l (a7)+, d0/a0; rts (equal: no scene after it, so the
//          ending; a scene added after 5-4 plays first)
// then "TADSCN" and the count (a word), and the tables: the scenes (8 bytes
// each, then 8 zero bytes), the setups (longs), the routines of each frame
// (longs), look and intro (a byte a scene each; bit 7: a scene the editor
// added, which has intro 82; 80 or 84 if it has a stage card).
// Then, even, "TADCOL" and the colours routine, which gives a0 the scene's
// colours from a table of longs after it:
//   colours: moveq #0, d0; move.b $85c28, d0; lsl.w #2, d0
//            lea table(pc), a0; movea.l (a0,d0.w), a0; rts
// The setups' reads of the colours (5554, 572e: lea $40800, a0; move.b
// $85c28, d0; andi.l #$ff, d0; mulu.w #$600, d0; lea (a0,d0.l), a0) become
// jsr colours; moveq #0, d0; nop; nop: the andi, mulu and lea keep a0.
constexpr std::array<u8, 6> kBlockMagic = {'T', 'A', 'D', 'S', 'C', 'N'};
constexpr std::array<u8, 6> kColoursMagic = {'T', 'A', 'D', 'C', 'O', 'L'};
constexpr u32 kLookCode = 0, kIntroCode = 22, kAddCode = 44, kLastCode = 70, kBlockHead = 106, kColoursLen = 20;
constexpr u8 kAddedIntro = 0x82, kAdded = 0x80;
constexpr u32 kColoursSize = 0x600, kMapSize = 0x200;
// andi.l #$ff, d0; mulu.w #$600, d0 after a colours read's first 12 bytes
constexpr std::array<int, 10> kColourRead = {0x02, 0x80, 0x00, 0x00, 0x00, 0xff, 0xc0, 0xfc, 0x06, 0x00};

struct SceneTables {
    u32 loader = 0, setups_lea = 0;  // where the leas of the scene table and the setups are
    std::vector<u32> frame_leas;     // ... of the routines of each frame
    u32 table = 0, setups = 0, frames = 0;
    size_t count = 0;
    std::vector<u8> look, intro;  // each scene's
    u32 block = 0, block_end = 0; // the editor's block, if it has written one
    std::vector<u32> colours;     // each scene's colours (kColoursSize bytes); none: not found
    u32 colours_code = 0;         // the block's colours routine, if it has one
    std::vector<u32> colour_reads;  // where the setups read the colours (12 bytes each)
};

std::optional<SceneTables> scene_tables(std::span<const u8> p) {
    const auto loader = find(p, kLoader);
    if (!loader) return std::nullopt;
    const auto setups = find(p, kSetups, *loader, *loader + 0x400);
    if (!setups) return std::nullopt;
    SceneTables t;
    t.loader = static_cast<u32>(*loader);
    t.setups_lea = static_cast<u32>(*setups);
    t.table = long_at(p, t.loader + 2);
    t.setups = long_at(p, t.setups_lea + 2);
    for (auto at = find(p, kPerFrame); at; at = find(p, kPerFrame, *at + 2)) {
        const u32 routines = long_at(p, *at + 14);
        if (routines == t.setups || (t.frames && routines != t.frames)) continue;
        t.frames = routines;
        t.frame_leas.push_back(static_cast<u32>(*at + 12));
    }
    while (t.count < 0xfe && t.table + t.count * 8 + 8 <= p.size() && p[t.table + t.count * 8] != 0) ++t.count;
    if (t.table >= kBlockHead && t.table <= p.size() &&
        std::equal(kBlockMagic.begin(), kBlockMagic.end(), p.begin() + t.table - 8) &&
        word_at(p, t.table - 2) == t.count) {
        const u32 look = t.table + static_cast<u32>((t.count + 1) * 8 + t.count * 8);
        if (look + 2 * t.count <= p.size()) {
            t.block = t.table - kBlockHead;
            t.look.assign(p.begin() + look, p.begin() + look + t.count);
            t.intro.assign(p.begin() + look + t.count, p.begin() + look + 2 * t.count);
            t.block_end = look + static_cast<u32>(2 * t.count);
            t.block_end += t.block_end & 1;
        }
    }
    if (!t.block)
        for (size_t i = 0; i < t.count; ++i) {
            t.look.push_back(static_cast<u8>(i));
            t.intro.push_back(static_cast<u8>(i & 3));
        }
    // The colours: the block's table, or the game's (a place's 0x600 bytes).
    u32 base = 0;
    for (auto at = find(p, kColourRead); at; at = find(p, kColourRead, *at + 2)) {
        if (*at < 12) continue;
        const u32 s = static_cast<u32>(*at) - 12;
        const u16 w = word_at(p, s), w6 = word_at(p, s + 6);
        if (w == 0x41f9 && ((w6 == 0x1039 && long_at(p, s + 8) == ram::kScene) || w6 == 0x4eb9)) {
            base = long_at(p, s + 2);
            t.colour_reads.push_back(s);
        } else if (w == 0x4eb9 && w6 == 0x7000 && word_at(p, s + 8) == 0x4e71 && word_at(p, s + 10) == 0x4e71) {
            t.colour_reads.push_back(s);
        }
    }
    if (t.block && t.block_end + 6 + kColoursLen + 4 * t.count <= p.size() &&
        std::equal(kColoursMagic.begin(), kColoursMagic.end(), p.begin() + t.block_end)) {
        t.colours_code = t.block_end + 6;
        const u32 table = t.colours_code + kColoursLen;
        for (size_t i = 0; i < t.count; ++i) t.colours.push_back(long_at(p, table + 4 * static_cast<u32>(i)));
        t.block_end = table + 4 * static_cast<u32>(t.count);
    } else if (base) {
        for (size_t i = 0; i < t.count; ++i) t.colours.push_back(base + kColoursSize * t.look[i]);
    }
    return t;
}

}  // namespace

std::vector<SceneInfo> find_scenes(std::span<const u8> p) {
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
    // What falls (falls_of()). Each starts: move.l a2, $50(a1); bset #2, 1(a1)
    // then the sprite's: move.w (a0)+, 8(a1); move.w (a0)+, $1c(a1)
    // the layer's: move.l #0, $18(a1); move.l #0, $1c(a1), and with its
    // tiles: movea.l $34(a1), a4; movea.l (a0)+, a3; without: move.w (a0)+, $24(a1)
    static constexpr std::array<int, 18> kFallSprite = {0x23, 0x4a, 0x00, 0x50, 0x08, 0xe9, 0x00, 0x02, 0x00,
                                                        0x01, 0x33, 0x58, 0x00, 0x08, 0x33, 0x58, 0x00, 0x1c};
    static constexpr std::array<int, 30> kFallPut = {0x23, 0x4a, 0x00, 0x50, 0x08, 0xe9, 0x00, 0x02, 0x00, 0x01,
                                                     0x23, 0x7c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x23, 0x7c,
                                                     0x00, 0x00, 0x00, 0x00, 0x00, 0x1c, 0x28, 0x69, 0x00, 0x34};
    std::array<int, 30> fall_tiles = kFallPut;
    fall_tiles[26] = 0x33, fall_tiles[27] = 0x58, fall_tiles[28] = 0x00, fall_tiles[29] = 0x24;
    // move.b #0, 0(a0); moveq #0, d0; movea.l $14(a0), a1; movea.l $34(a0), a2; move.w (a1)+, d1; bmi; move.w d0, (a2)+
    static constexpr std::array<int, 22> kClearCells = {0x11, 0x7c, 0x00, 0x00, 0x00, 0x00, 0x70, 0x00, 0x22, 0x68, 0x00,
                                                        0x14, 0x24, 0x68, 0x00, 0x34, 0x32, 0x19, 0x6b, 0x04, 0x34, 0xc0};
    // tst.b 0(a0); beq; btst #1, 1(a0); bne; movea.l $14(a0), a1; movea.l $34(a0), a2; move.w (a1)+, d0; bmi; move.w d0, (a2)+
    // movea.l $34(a0), a6; moveq #0, d0; move.b $30(a0), d0; lsl.l #2, d0;
    // lea handlers(pc), a3; movea.l (a3,d0.w), a3; jsr (a3)
    static constexpr std::array<int, 22> kMovesRunner = {0x2c, 0x68, 0x00, 0x34, 0x70, 0x00, 0x10, 0x28,
                                                         0x00, 0x30, 0xe5, 0x88, 0x47, 0xfa, -1,   -1,
                                                         0x26, 0x73, 0x00, 0x00, 0x4e, 0x93};
    static constexpr std::array<int, 28> kRunStep = {0x4a, 0x28, 0x00, 0x00, 0x67, -1,   0x08, 0x28, 0x00, 0x01,
                                                     0x00, 0x01, 0x66, -1,   0x22, 0x68, 0x00, 0x14, 0x24, 0x68,
                                                     0x00, 0x34, 0x30, 0x19, 0x6b, 0x04, 0x34, 0xc0};

    const std::optional<SceneTables> tables = scene_tables(p);
    const auto bg_copy = find(p, kBgCopy), fg_copy_at = find(p, fg_copy);
    if (!tables || !bg_copy || !fg_copy_at) return {};
    const u32 table = tables->table, routines = tables->setups, per_frame = tables->frames;
    Code code;
    if (const auto a = find(p, kObjectA)) code.object_a = static_cast<u32>(*a);
    if (const auto b = find(p, kObjectB)) code.object_b = static_cast<u32>(*b);
    for (auto at = find(p, kCallHandler); at; at = find(p, kCallHandler, *at + 2)) {
        if (*at < 0x30 || word_at(p, *at - 4) != 0x47fa) continue;
        if (!find(p, kEnemies, *at - 0x30, *at)) continue;
        code.handlers = static_cast<u32>(*at - 2 + static_cast<s16>(word_at(p, *at - 2)));
        break;
    }
    if (const auto a = find(p, kFallSprite)) code.fall[0] = static_cast<u32>(*a);
    if (const auto a = find(p, kFallPut)) code.fall[1] = static_cast<u32>(*a);
    if (const auto a = find(p, fall_tiles)) code.fall[2] = static_cast<u32>(*a);
    if (const auto a = find(p, kClearCells)) code.clear_cells = static_cast<u32>(*a);
    if (const auto a = find(p, kRunStep)) code.run_step = static_cast<u32>(*a);
    if (const auto a = find(p, kMovesRunner)) {
        const u32 table = static_cast<u32>(*a + 14 + static_cast<s16>(word_at(p, *a + 14)));
        const u32 jump = table + 8 * 4 + 4 <= p.size() ? long_at(p, table + 8 * 4) : 0;
        static constexpr std::array<int, 8> kJump = {0x4d, 0xee, 0x00, 0x01, 0x2c, 0x56, 0x4e, 0x75};
        if (jump && find(p, kJump, jump, jump + 8)) code.moves_runner = static_cast<u32>(*a);
    }

    std::vector<SceneInfo> out;
    for (u32 i = 0; i < tables->count; ++i) {
        const u32 at = table + i * 8;
        SceneInfo s;
        s.id = p[at];
        s.name = scene_name(p[at]);
        s.look = tables->look[i];
        s.added = tables->intro[i] & kAdded;
        s.card = (tables->intro[i] & 3) == 0;
        if (i < tables->colours.size()) s.colours = tables->colours[i];
        if (s.added) {
            // 1-1b, 1-1c...: after the scenes of that id before it.
            const auto same = std::count_if(out.begin(), out.end(), [&](const SceneInfo &o) { return o.id == s.id; });
            s.name += static_cast<char>('a' + std::min<std::ptrdiff_t>(same, 25));
        }
        s.enemies = p[at + 1];
        s.gauge = rom_byte(p, at + 1);
        s.left = p[at + 2];
        s.right = p[at + 3];
        s.entry = at;
        s.setup = long_at(p, routines + i * 4);
        // In the setup routine, up to its first rts:
        //   lea map, a0; jsr copy     41f9 xxxx xxxx 4eb9 cccc cccc
        if (u64{s.setup} + 2 > p.size()) break;
        size_t end = s.setup;
        while (u64{end} + 2 <= p.size() && !(p[end] == 0x4e && p[end + 1] == 0x75)) end += 2;
        for (size_t a = s.setup; a + 12 <= end; a += 2) {
            if (p[a] != 0x41 || p[a + 1] != 0xf9 || p[a + 6] != 0x4e || p[a + 7] != 0xb9) continue;
            const u32 map = long_at(p, a + 2), copy = long_at(p, a + 8);
            if (u64{map} + 0x200 > p.size()) continue;  // 16 x 16 words
            // Layers 0 and 1 of Board::tile_layers(): the background and
            // the foreground.
            if (copy == *bg_copy) s.maps.push_back({0, map, 16, 16, static_cast<u32>(a)});
            if (copy == *fg_copy_at) s.maps.push_back({1, map, 16, 16, static_cast<u32>(a)});
        }
        if (code.object_a && code.object_b) s.objects = objects_of(p, code, s.setup, static_cast<u32>(end));
        s.script = script_of(p, s.setup, static_cast<u32>(end));
        if (per_frame && per_frame + i * 4 + 4 <= p.size()) {
            s.routine = long_at(p, per_frame + i * 4);
            size_t to = s.routine;
            while (u64{to} + 2 <= p.size() && !(p[to] == 0x4e && p[to + 1] == 0x75)) to += 2;
            if (s.routine < p.size()) s.falls = falls_of(p, code, s.routine, static_cast<u32>(to));
        }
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

// The first even place from free_from with n bytes of 0xff, and 16 more
// round them.
std::optional<u32> free_place(const std::vector<u8> &rom, u32 free_from, size_t n) {
    constexpr size_t kMargin = 16;
    size_t run = 0;
    for (size_t a = free_from; a < rom.size(); ++a) {
        // Native mode's room goes on at 100000: work RAM and chips between.
        if (a >= kPcbProgramEnd && a < kNativeProgram) {
            a = kNativeProgram - 1;
            run = 0;
            continue;
        }
        run = rom[a] == 0xff ? run + 1 : 0;
        if (run < n + 2 * kMargin + 1) continue;
        size_t at = a + 1 - run + kMargin;
        at += at & 1;
        if (at + n + kMargin <= a + 1) return static_cast<u32>(at);
    }
    return std::nullopt;
}

// The bytes of `rom` that aren't as `p` has them, a run at a time.
void changes(std::span<const u8> p, const std::vector<u8> &rom, ScriptWrites &out) {
    for (size_t a = 0; a < rom.size();) {
        if (rom[a] == p[a]) {
            ++a;
            continue;
        }
        size_t end = a + 1, same = 0;
        while (end < rom.size() && same < 8) {
            same = rom[end] == p[end] ? same + 1 : 0;
            ++end;
        }
        end -= same;
        out.writes.push_back({static_cast<u32>(a), std::vector<u8>(rom.begin() + a, rom.begin() + end)});
        a = end;
    }
}

// The script is written again, whole, in the order its steps are in now,
// each step pointed at where those it goes to went. A hidden spawn is as
// hidden_spawn() says. A copy comes right after its spawn, which then waits
// none (the copy waits what it did, so the steps after come as they did),
// with moves of its own: the spawn's first move (01: where it comes in),
// kCopyDx to the right, then a jump (08) on to the spawn's moves after it
// (only for the types that SpawnStep::own_moves says read that jump).
bool edit_script(std::span<const u8> p, int scene, const ScriptEdit &edit, u32 free_from, ScriptWrites &out,
                 std::string &error) {
    constexpr int kCopyDx = 16;
    using K = SpawnStep::Kind;
    out = {};
    const std::vector<SceneInfo> scenes = find_scenes(p);
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) {
        error = "There's no such scene.";
        return false;
    }
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    const std::vector<SpawnStep> &steps = sc.steps;  // in address order
    if (!sc.script || steps.empty()) {
        error = "The scene's enemy script wasn't found.";
        return false;
    }
    const auto has = [](const std::vector<u32> &v, u32 a) { return std::find(v.begin(), v.end(), a) != v.end(); };
    for (const SpawnStep &st : steps)
        if (st.kind == K::Spawn && st.x && !st.own_moves && has(edit.copy, st.at)) {
            char buf[160];
            std::snprintf(buf, sizeof buf,
                          "Enemy %02x can't be copied: its type reads its moves its own way, so a copy can't have "
                          "moves of its own yet.",
                          st.type.value);
            error = buf;
            return false;
        }

    // Each step's size. One that goes on to the next has to have it right
    // after, as they'll be written one after the other.
    std::vector<u32> size(steps.size());
    for (size_t i = 0; i < steps.size(); ++i) {
        const SpawnStep &st = steps[i];
        const u8 op = p[st.at];
        size[i] = st.hidden                                  ? hidden_spawn(p, st.at).second
                  : st.kind == K::Wait || st.kind == K::End ? 2
                  : st.kind == K::If && op <= 0xf3          ? 10
                                                            : 6;
        const bool on = st.kind == K::Spawn || st.kind == K::Wait || st.kind == K::If;
        const bool last = i + 1 == steps.size();
        if ((!last && steps[i + 1].at < st.at + size[i]) || (on && (last || steps[i + 1].at != st.at + size[i]))) {
            error = "The scene's enemy script has steps in each other: it can't be moved.";
            return false;
        }
    }

    // The steps as they'll be: as the edit lays them out, or as they are.
    std::map<u32, size_t> index;  // a step's address -> its place in `steps`
    for (size_t i = 0; i < steps.size(); ++i) index[steps[i].at] = i;
    std::vector<ScriptItem> items = edit.order;
    if (items.empty())
        for (const SpawnStep &st : steps) items.push_back({st.at, {}, 0});
    {
        std::set<u32> seen;
        for (const ScriptItem &it : items) {
            if (it.at && (!index.count(it.at) || !seen.insert(it.at).second)) {
                error = "A step of the new order isn't one of the script's, or is in it twice.";
                return false;
            }
            if (it.at) continue;
            // A new step: its size as its first byte says (the list above steps_of()).
            const u8 op = it.bytes.empty() ? 0xff : it.bytes[0];
            const size_t want = op == 0 || op == 0xf1 ? 2 : op == 0xf2 || op == 0xf3 ? 10 : 6;
            if (it.bytes.size() != want) {
                error = "A new step isn't as the game's steps are.";
                return false;
            }
        }
    }

    std::vector<u8> code;        // the script as it'll be, from where it goes
    std::map<u32, size_t> to;    // a step's address now -> where it'll be in `code`
    std::vector<std::pair<size_t, u32>> links;    // a long in `code` that points at a step (its address now)
    std::vector<std::pair<size_t, size_t>> owns;  // ... at a place in `code`
    std::vector<std::pair<size_t, size_t>> own_moves;  // ... at copy_moves[i]
    std::vector<std::vector<u8>> copy_moves;
    std::map<u32, size_t> fresh_moves;  // a spawn's moves -> their copy in copy_moves (ScriptEdit::fresh)
    std::vector<size_t> copies;
    const auto put8 = [&](u8 b) { code.push_back(b); };
    const auto put32 = [&](u32 v) {
        for (int sh = 24; sh >= 0; sh -= 8) code.push_back(static_cast<u8>(v >> sh));
    };
    // A spawn; where its moves' long is.
    const auto spawn = [&](u8 type, u8 wait, u32 moves, bool hidden) {
        if (hidden) {
            if (wait) {
                put8(0xf1);
                put8(wait);
            }
            const size_t jump = code.size();
            put8(kHideJump);
            put8(kHideMark);
            owns.push_back({code.size(), jump + 12});
            put32(0);
        }
        put8(type);
        put8(wait);
        const size_t m = code.size();
        put32(moves);
        return m;
    };
    std::vector<size_t> added;
    bool falls = false;  // the step written last goes on to the one after it
    for (const ScriptItem &item : items) {
        if (!item.at) {
            const u8 op = item.bytes[0];
            added.push_back(code.size());
            code.insert(code.end(), item.bytes.begin(), item.bytes.end());
            // An If or a go to: where it goes, the step after it unless
            // it says.
            if (op >= 0x80 && op != 0xf1) {
                if (item.target) links.push_back({code.size() - 4, item.target});
                else owns.push_back({code.size() - 4, code.size()});
            }
            falls = op != 0 && !(op >= 0x80 && op <= 0xf0);
            continue;
        }
        const size_t i = index[item.at];
        const SpawnStep &st = steps[i];
        to[st.at] = code.size();
        falls = st.kind != K::Goto && st.kind != K::End;
        if (st.kind != K::Spawn) {
            code.insert(code.end(), p.begin() + st.at, p.begin() + st.at + size[i]);
            if (st.kind == K::End) code[code.size() - 1] = 0;
            if (st.kind == K::Goto || st.kind == K::If) links.push_back({code.size() - 4, st.target});
            continue;
        }
        const u8 type = p[st.hidden ? hidden_spawn(p, st.at).first : st.at];
        const u8 wait = static_cast<u8>(st.wait.value);
        const bool hidden = (st.hidden || has(edit.hide, st.at)) && !has(edit.show, st.at);
        const bool copy = has(edit.copy, st.at);
        const size_t m0 = spawn(type, copy ? 0 : wait, st.moves, hidden);
        if (edit.fresh && st.x && st.own_moves && u64{st.moves} + 12 <= p.size()) {
            // Moves of its own (one for the spawns that shared them).
            if (!fresh_moves.count(st.moves)) {
                std::vector<u8> mv(p.begin() + st.moves, p.begin() + st.moves + 12);
                const u32 rest = st.moves + 12;
                for (const u8 b : {u8{0x08}, u8{0}, static_cast<u8>(rest >> 24), static_cast<u8>(rest >> 16),
                                   static_cast<u8>(rest >> 8), static_cast<u8>(rest)})
                    mv.push_back(b);
                fresh_moves[st.moves] = copy_moves.size();
                copy_moves.push_back(std::move(mv));
            }
            own_moves.push_back({m0, fresh_moves[st.moves]});
        }
        if (!copy) continue;
        copies.push_back(code.size());
        const size_t m = spawn(type, wait, st.moves, false);
        if (st.x && u64{st.moves} + 12 <= p.size()) {
            std::vector<u8> mv(p.begin() + st.moves, p.begin() + st.moves + 12);
            const u16 x = static_cast<u16>(word_at(p, st.moves + 4) + kCopyDx);
            mv[4] = static_cast<u8>(x >> 8);
            mv[5] = static_cast<u8>(x);
            const u32 rest = st.moves + 12;
            for (const u8 b : {u8{0x08}, u8{0}, static_cast<u8>(rest >> 24), static_cast<u8>(rest >> 16),
                               static_cast<u8>(rest >> 8), static_cast<u8>(rest)})
                mv.push_back(b);
            own_moves.push_back({m, copy_moves.size()});
            copy_moves.push_back(std::move(mv));
        }
    }

    // The last step doesn't run on into what follows: a stop after it. The
    // steps taken out: what went to one goes to the step after it.
    const auto stop = [&] {
        code.push_back(0);
        code.push_back(0);
        return code.size() - 2;
    };
    if (falls) stop();
    std::optional<size_t> after;
    for (size_t i = steps.size(); i-- > 0;) {
        if (const auto it = to.find(steps[i].at); it != to.end()) {
            after = it->second;
            continue;
        }
        if (!after) after = stop();
        to[steps[i].at] = *after;
    }

    std::vector<u8> rom(p.begin(), p.end());
    // Where the editor put the script before: free again.
    if (!edit.fresh && std::all_of(steps.begin(), steps.end(), [&](const SpawnStep &st) { return st.at >= free_from; }))
        for (size_t i = 0; i < steps.size(); ++i)
            std::fill(rom.begin() + steps[i].at, rom.begin() + steps[i].at + size[i], u8{0xff});
    const auto place = [&](size_t n) { return free_place(rom, free_from, n); };
    const auto set32 = [](std::vector<u8> &v, size_t at, u32 value) {
        for (int i = 0; i < 4; ++i) v[at + i] = static_cast<u8>(value >> (24 - 8 * i));
    };
    std::vector<u32> moves_at(copy_moves.size());
    for (size_t i = 0; i < copy_moves.size(); ++i) {
        const std::optional<u32> m = place(copy_moves[i].size());
        if (!m) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        std::copy(copy_moves[i].begin(), copy_moves[i].end(), rom.begin() + *m);
        moves_at[i] = *m;
    }
    for (auto &[at, i] : own_moves) set32(code, at, moves_at[i]);
    const std::optional<u32> base = place(code.size());
    if (!free_from || !base) {
        error = "The program ROM has no room left for it.";
        return false;
    }
    for (const auto &[at, step] : links)
        if (const auto it = to.find(step); it != to.end()) set32(code, at, *base + static_cast<u32>(it->second));
    for (const auto &[at, place_in_code] : owns) set32(code, at, *base + static_cast<u32>(place_in_code));
    std::copy(code.begin(), code.end(), rom.begin() + *base);
    // What sets the script (move.l #step, $859e4) of a step that moved;
    // in a new order, the scene's begins with its first step.
    for (size_t a = 0; u64{a} + 10 <= rom.size() && !edit.fresh; a += 2) {
        if (word_at(rom, a) != 0x23fc || long_at(rom, a + 6) != ram::kScript) continue;
        if (!edit.order.empty() && long_at(rom, a + 2) == sc.script) set32(rom, a + 2, *base);
        else if (const auto it = to.find(long_at(rom, a + 2)); it != to.end())
            set32(rom, a + 2, *base + static_cast<u32>(it->second));
    }

    for (const auto &[at, place_in_code] : to) out.moved.push_back({at, *base + static_cast<u32>(place_in_code)});
    for (const size_t c : copies) out.copies.push_back(*base + static_cast<u32>(c));
    for (const size_t a : added) out.added.push_back(*base + static_cast<u32>(a));
    changes(p, rom, out);
    return true;
}

namespace {

// A scene's setup routine, copied to run from anywhere: up to its first rts,
// a pc-relative lea made absolute (lea d16(pc), An: 41fa -> lea abs.l, An:
// 41f9), a bsr.w a jsr, a dbra pointed at where its loop went, a call
// through a stub of hide_objects() through a copy of the stub (put in
// `rom`); and the script set where the scene's is (script_of()): move.l
// #script, $859e4 after the call that sets it, or in place of the setup's
// own (else before the rts). What else setups have is copied as it is;
// anything other: nullopt.
std::optional<std::vector<u8>> copy_setup(std::vector<u8> &rom, u32 setup, u32 script, u32 free_from,
                                          std::string &error) {
    std::vector<u8> out;
    const auto w16 = [&](u32 v) {
        out.push_back(static_cast<u8>(v >> 8));
        out.push_back(static_cast<u8>(v));
    };
    const auto w32 = [&](u32 v) {
        w16(v >> 16);
        w16(v);
    };
    std::map<u32, size_t> where;                // an instruction's address -> where its copy is
    std::vector<std::pair<size_t, u32>> dbras;  // a dbra's displacement in `out`, where it went
    const auto set_script = [&] {
        w16(0x23fc);
        w32(script);
        w32(ram::kScript);
    };
    bool set = false;
    u32 a = setup;
    for (int n = 0;; ++n) {
        if (n > 1000 || u64{a} + 10 > rom.size()) {
            error = "The scene's setup routine doesn't end where the editor can see.";
            return std::nullopt;
        }
        where[a] = out.size();
        const u16 w = word_at(rom, a);
        const auto copy = [&](size_t k) {
            out.insert(out.end(), rom.begin() + a, rom.begin() + a + k);
            a += static_cast<u32>(k);
        };
        if (w == 0x4e75) {
            if (!set) set_script();
            w16(0x4e75);
            break;
        }
        if (w == 0x4eb9) {
            u32 to = long_at(rom, a + 2);
            if (word_at(rom, to) == 0xb1fc) {
                // hide_objects()'s stub: its tests, its jmp, its skips.
                u32 b = to;
                size_t k = 0;
                while (u64{b} + 10 <= rom.size() && word_at(rom, b) == 0xb1fc && word_at(rom, b + 6) == 0x6700) b += 10, ++k;
                if (word_at(rom, b) != 0x4ef9) {
                    error = "The setup's call goes somewhere the editor didn't put it.";
                    return std::nullopt;
                }
                const std::vector<u8> stub(rom.begin() + to, rom.begin() + to + k * 18 + 6);
                const std::optional<u32> at = free_place(rom, free_from, stub.size());
                if (!at) {
                    error = "The program ROM has no room left for it.";
                    return std::nullopt;
                }
                std::copy(stub.begin(), stub.end(), rom.begin() + *at);
                to = *at;
            }
            w16(0x4eb9);
            w32(to);
            if (script_of(rom, a, a + 6)) {
                set_script();
                set = true;
            }
            a += 6;
        } else if (w == 0x23fc && long_at(rom, a + 6) == ram::kScript) {
            set_script();
            set = true;
            a += 10;
        } else if (w == 0x6100) {  // bsr.w: jsr
            w16(0x4eb9);
            w32(a + 2 + static_cast<u32>(static_cast<s16>(word_at(rom, a + 2))));
            a += 4;
        } else if ((w & 0xf1ff) == 0x41fa) {  // lea d16(pc), An: lea abs.l, An
            w16(w - 1u);
            w32(a + 2 + static_cast<u32>(static_cast<s16>(word_at(rom, a + 2))));
            a += 4;
        } else if ((w & 0xfff8) == 0x51c8) {  // dbra
            w16(w);
            dbras.push_back({out.size(), a + 2 + static_cast<u32>(static_cast<s16>(word_at(rom, a + 2)))});
            w16(0);
            a += 4;
        } else if ((w & 0xf100) == 0x7000 || w == 0x4e71) {  // moveq, nop
            copy(2);
        } else if ((w & 0xf1f8) == 0x41e8 || (w & 0xf1ff) == 0x117c || (w & 0xf1ff) == 0x317c) {
            copy(4 + ((w & 0xf1f8) == 0x41e8 ? 0 : 2));  // lea d16(An), An; move.b/w #, d16(An)
        } else if ((w & 0xf1ff) == 0x41f9) {  // lea abs.l, An
            copy(6);
        } else if (w == 0x08f9 || w == 0x08b9 || w == 0x0879 || w == 0x0839 || w == 0x13fc || w == 0x33fc ||
                   (w & 0xf1ff) == 0x217c) {  // bset/bclr/bchg/btst #n, abs.l; move.b/w #, abs.l; move.l #, d16(An)
            copy(8);
        } else if (w == 0x23fc) {  // move.l #, abs.l
            copy(10);
        } else {
            char why[96];
            std::snprintf(why, sizeof why, "The scene's setup routine has code the editor can't copy (%04x at %05x).", w, a);
            error = why;
            return std::nullopt;
        }
    }
    for (const auto &[at, to] : dbras) {
        const auto it = where.find(to);
        if (it == where.end()) {
            error = "A loop of the scene's setup routine goes outside it.";
            return std::nullopt;
        }
        const u16 d = static_cast<u16>(static_cast<s32>(it->second) - static_cast<s32>(at));
        out[at] = static_cast<u8>(d >> 8);
        out[at + 1] = static_cast<u8>(d);
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// The palette's fades: the game's (1158 in, 11c8 out) and the attract mode's
// own pair (108ee, 1085e). What fades calls one once a frame, its state
// byte set to 1, till it's ff:
//   1: the range (the whole palette); in: the target the scene's colours
//      (copy, 1000); then grey (each colour its brightest channel, 1054);
//      on to 2
//   2: a step to the target (10c4: each channel 1 nearer; $86c54 set: no
//      change, it's there); there: in: the target the colours again, out:
//      black (1036); on to 3
//   3: (some once in 2 or 4 frames) a step; there: ff (out: once it has
//      cleared the sprites and the layers)
// The editor's fades are copies of these in free space, in a block of its
// own: the routine jumps to its copy, or a call goes to one of its own.
// ---------------------------------------------------------------------------
namespace {

bool matches(std::span<const u8> p, u32 a, std::span<const int> pattern) { return find(p, pattern, a, a + pattern.size()).has_value(); }
u32 short_target(std::span<const u8> p, u32 a) { return static_cast<u32>(a + 2 + static_cast<s8>(p[a + 1])); }
u32 word_target(std::span<const u8> p, u32 a) { return static_cast<u32>(a + 2 + static_cast<s16>(word_at(p, a + 2))); }

// move.w #0, $86c56; move.w #$3ff, $86c58: the whole palette.
constexpr std::array<int, 16> kFadeRange = {0x33, 0xfc, 0x00, 0x00, 0x00, 0x08, 0x6c, 0x56,
                                            0x33, 0xfc, 0x03, 0xff, 0x00, 0x08, 0x6c, 0x58};
// tst.b $86c54: the step changed nothing.
constexpr std::array<int, 6> kStepDone = {0x4a, 0x39, 0x00, 0x08, 0x6c, 0x54};
constexpr std::array<u8, 6> kFadeMagic = {'T', 'A', 'D', 'F', 'A', 'D'};
constexpr u32 kFadeTarget = 0x8643e, kFadeWork = 0x86c5c;  // the target's colours, and those shown

struct FadeCode {
    u32 routine = 0;
    bool in = true;
    u32 state = 0;
    u32 copy = 0, grey = 0, step = 0, black = 0;
    std::vector<u8> after_copy;  // in: what follows each copy (the TAD logo's colour 0)
    u32 done = 0;                // out: the clean up as it's over (it sets ff, then returns)
    Fade game;
};

// A call at `a` (bsr.b, bsr.w or jsr): where to, and its length (0: none).
std::pair<u32, u32> call_at(std::span<const u8> p, u32 a, bool short_ok = true) {
    if (u64{a} + 4 > p.size()) return {0, 0};
    const u16 w = word_at(p, a);
    if (w == 0x6100) return {word_target(p, a), 4};
    if (short_ok && (w >> 8) == 0x61 && (w & 0xff) != 0xff) return {short_target(p, a), 2};
    if (w == 0x4eb9 && u64{a} + 6 <= p.size()) return {long_at(p, a + 2), 6};
    return {0, 0};
}

// A branch's length at `a` (bcc.b or bcc.w of condition `op`; 0: none).
u32 branch_at(std::span<const u8> p, u32 a, u8 op) {
    if (u64{a} + 2 > p.size() || p[a] != op) return 0;
    return p[a + 1] ? 2 : 4;
}

// A frame check at `a`: move.w $8004e, d0; andi.w #m, d0; bne: on once in
// m + 1 frames. Its length (0: none).
u32 frame_check(std::span<const u8> p, u32 a, int &every) {
    static constexpr std::array<int, 9> k = {0x30, 0x39, 0x00, 0x08, 0x00, 0x4e, 0x02, 0x40, 0x00};
    if (u64{a} + 14 > p.size() || !matches(p, a, k) || p[a + 10] != 0x66) return 0;
    every = p[a + 9] + 1;
    return p[a + 11] ? 12 : 14;
}

bool addq_state(std::span<const u8> p, u32 a, u32 state) {
    return a + 6 <= p.size() && word_at(p, a) == 0x5239 && long_at(p, a + 2) == state;
}

// The fade routine at `a`, its first 6 bytes the game's (cmpi.b #1, state)
// or the editor's jmp to its copy.
std::optional<FadeCode> fade_code(std::span<const u8> p, u32 a) {
    FadeCode f;
    f.routine = a;
    u32 c = a + 8, n;
    if (u64{c} + 0x40 > p.size()) return std::nullopt;
    if (!(n = branch_at(p, c, 0x65))) return std::nullopt;
    c += n;
    if (!(n = branch_at(p, c, 0x67))) return std::nullopt;
    c += n;
    if (word_at(p, c) != 0x0c39 || word_at(p, c + 2) != 3) return std::nullopt;
    f.state = long_at(p, c + 4);
    if ((f.state & 0xffff) != word_at(p, a + 6)) return std::nullopt;
    if (!(word_at(p, a) == 0x4ef9 || (word_at(p, a) == 0x0c39 && word_at(p, a + 2) == 1 && word_at(p, a + 4) == f.state >> 16)))
        return std::nullopt;
    c += 8;
    if (!(n = branch_at(p, c, 0x65))) return std::nullopt;
    c += n;
    if (!(n = branch_at(p, c, 0x67))) return std::nullopt;
    c += n;
    if (word_at(p, c) != 0x4e75 || !matches(p, c + 2, kFadeRange)) return std::nullopt;
    c += 18;
    // 1: in: copy, what follows it, grey; out: grey.
    auto [t1, n1] = call_at(p, c);
    if (!n1) return std::nullopt;
    c += n1;
    if (!addq_state(p, c, f.state)) {
        f.copy = t1;
        const u32 from = c;
        u32 t2 = 0, n2 = 0;
        for (; c < from + 0x20 && u64{c} + 6 <= p.size(); c += 2) {
            std::tie(t2, n2) = call_at(p, c, false);
            if (n2 && addq_state(p, c + n2, f.state)) break;
            n2 = 0;
        }
        if (!n2) return std::nullopt;
        f.after_copy.assign(p.begin() + from, p.begin() + c);
        f.grey = t2;
        c += n2;
    } else {
        f.in = false;
        f.grey = t1;
    }
    c += 6;
    // 2: steps to grey; then in: copy again, out: black.
    if ((n = frame_check(p, c, f.game.grey_every))) c += n;
    auto [st, ns] = call_at(p, c);
    if (!ns || !matches(p, c + ns, kStepDone)) return std::nullopt;
    f.step = st;
    c += ns + 6;
    if (!(n = branch_at(p, c, 0x67))) return std::nullopt;
    c += n;
    if (f.in) {
        auto [cp, nc] = call_at(p, c);
        if (!nc || cp != f.copy || c + nc + f.after_copy.size() > p.size() ||
            !std::equal(f.after_copy.begin(), f.after_copy.end(), p.begin() + c + nc))
            return std::nullopt;
        c += nc + static_cast<u32>(f.after_copy.size());
    } else {
        if (word_at(p, c) != 0x303c || word_at(p, c + 2) != 0) return std::nullopt;
        auto [bl, nb] = call_at(p, c + 4);
        if (!nb) return std::nullopt;
        f.black = bl;
        c += 4 + nb;
    }
    if (!addq_state(p, c, f.state)) return std::nullopt;
    c += 6;
    // 3: steps to the colours (or black); then ff.
    if ((n = frame_check(p, c, f.game.every))) c += n;
    auto [s3, n3] = call_at(p, c);
    if (!n3 || s3 != f.step || !matches(p, c + n3, kStepDone)) return std::nullopt;
    c += n3 + 6;
    if (!(n = branch_at(p, c, 0x67))) return std::nullopt;
    c += n;
    const auto ends = [&](u32 e) {
        return e + 10 <= p.size() && word_at(p, e) == 0x13fc && word_at(p, e + 2) == 0x00ff && long_at(p, e + 4) == f.state &&
               word_at(p, e + 8) == 0x4e75;
    };
    if (f.in) {
        if (!ends(c)) return std::nullopt;
    } else {
        f.done = c;
        u32 e = c;
        while (e < c + 0x40 && !ends(e)) e += 2;
        if (e >= c + 0x40) return std::nullopt;
    }
    return f;
}

// Every fade routine of the program, by address.
std::vector<FadeCode> fade_codes(std::span<const u8> p) {
    std::vector<FadeCode> out;
    for (auto r = find(p, kFadeRange); r; r = find(p, kFadeRange, *r + 2))
        for (u32 back = 26; back <= 32 && back <= *r; back += 2)
            if (std::optional<FadeCode> f = fade_code(p, static_cast<u32>(*r - back))) {
                out.push_back(std::move(*f));
                break;
            }
    return out;
}

std::string fade_name(const FadeCode &f) {
    const std::string kind = f.in ? "fade in" : "fade out";
    if (f.state == ram::kFade) return f.in ? "Fade in" : "Fade out";
    return "Attract mode's " + kind;
}

// The editor's block of fades: the magic, the count, its length, then 12
// bytes a copy (the routine, its code, flags: 1 grey, 2 cut; frames a grey
// step, a last step; 0), then their code.
struct FadeBlock {
    u32 block = 0, end = 0;
    struct Copy {
        u32 routine = 0, code = 0;
        Fade fade;
    };
    std::vector<Copy> copies;
};

std::optional<FadeBlock> fade_block(std::span<const u8> p) {
    const auto m = std::search(p.begin(), p.end(), kFadeMagic.begin(), kFadeMagic.end());
    if (m == p.end()) return std::nullopt;
    FadeBlock b;
    b.block = static_cast<u32>(m - p.begin());
    if (b.block & 1 || u64{b.block} + 12 > p.size()) return std::nullopt;
    const u16 n = word_at(p, b.block + 6);
    b.end = b.block + long_at(p, b.block + 8);
    if (b.end > p.size() || b.block + 12 + 12u * n > b.end) return std::nullopt;
    for (u16 i = 0; i < n; ++i) {
        const u32 e = b.block + 12 + 12u * i;
        FadeBlock::Copy c;
        c.routine = long_at(p, e);
        c.code = long_at(p, e + 4);
        c.fade.grey = p[e + 8] & 1;
        c.fade.cut = p[e + 8] & 2;
        c.fade.grey_every = p[e + 9];
        c.fade.every = p[e + 10];
        b.copies.push_back(c);
    }
    return b;
}

// A copy of fade routine `f` that fades as `fade` asks (its code, which
// goes anywhere).
std::vector<u8> fade_copy(const FadeCode &f, const Fade &fade) {
    std::vector<u8> b;
    const auto w = [&](u32 v) {
        b.push_back(static_cast<u8>(v >> 8));
        b.push_back(static_cast<u8>(v));
    };
    const auto l = [&](u32 v) {
        w(v >> 16);
        w(v & 0xffff);
    };
    enum Label { kOut, kS1, kS2, kS3, kLabels };
    std::array<u32, kLabels> at{};
    std::vector<std::pair<u32, Label>> fix;
    const auto br = [&](u16 op, Label to) {  // bcc.w
        w(op);
        fix.emplace_back(static_cast<u32>(b.size()), to);
        w(0);
    };
    const auto jsr = [&](u32 to) {
        w(0x4eb9);
        l(to);
    };
    const auto check = [&](int every) {  // once in `every` frames, else out
        if (every <= 1) return;
        for (const u32 v : {0x3039u, 0x0008u, 0x004eu, 0x0240u, static_cast<u32>(every - 1)}) w(v);
        br(0x6600, kOut);
    };
    const auto step = [&]() {  // a step, out unless it's there
        jsr(f.step);
        for (const int v : kStepDone) b.push_back(static_cast<u8>(v));
        br(0x6700, kOut);
    };
    const auto set_state = [&](u32 v) {
        w(0x13fc);
        w(v);
        l(f.state);
    };
    const auto addq = [&]() {
        w(0x5239);
        l(f.state);
    };
    const auto copy = [&]() {
        jsr(f.copy);
        b.insert(b.end(), f.after_copy.begin(), f.after_copy.end());
    };
    const auto black = [&]() {
        w(0x303c);
        w(0);
        jsr(f.black);
    };
    const auto shown_target = [&]() {  // the colours shown the target's, at once
        for (const u32 v : {0x41f9u, kFadeTarget >> 16, kFadeTarget & 0xffff, 0x43f9u, kFadeWork >> 16, kFadeWork & 0xffff,
                            0x3e3cu, 0x01ffu, 0x22d8u, 0x51cfu, 0xfffcu})
            w(v);
        jsr(f.step);  // ... which it puts in the palette RAM
    };
    w(0x0c39);
    w(1);
    l(f.state);
    br(0x6500, kOut);
    br(0x6700, kS1);
    w(0x0c39);
    w(3);
    l(f.state);
    br(0x6500, kS2);
    br(0x6700, kS3);
    at[kOut] = static_cast<u32>(b.size());
    w(0x4e75);
    at[kS1] = static_cast<u32>(b.size());
    for (const int v : kFadeRange) b.push_back(static_cast<u8>(v));
    if (f.in) {
        copy();
        if (fade.cut) {
            shown_target();
            set_state(0xff);
            w(0x4e75);
        } else if (fade.grey) {
            jsr(f.grey);
            addq();
        } else {
            set_state(3);
            br(0x6000, kS3);
        }
        at[kS2] = static_cast<u32>(b.size());
        check(fade.grey_every);
        step();
        copy();
        addq();
        at[kS3] = static_cast<u32>(b.size());
        check(fade.every);
        step();
        set_state(0xff);
        w(0x4e75);
    } else {
        if (fade.cut) {
            black();
            shown_target();
            w(0x4ef9);
            l(f.done);
        } else if (fade.grey) {
            jsr(f.grey);
            addq();
        } else {
            black();
            set_state(3);
            br(0x6000, kS3);
        }
        at[kS2] = static_cast<u32>(b.size());
        check(fade.grey_every);
        step();
        black();
        addq();
        at[kS3] = static_cast<u32>(b.size());
        check(fade.every);
        step();
        w(0x4ef9);
        l(f.done);
    }
    for (const auto &[pos, to] : fix) {
        const u32 d = (at[to] - pos) & 0xffff;
        b[pos] = static_cast<u8>(d >> 8);
        b[pos + 1] = static_cast<u8>(d);
    }
    return b;
}

bool fade_ok(const Fade &f) {
    const auto ok = [](int n) { return n == 1 || n == 2 || n == 4 || n == 8 || n == 16; };
    return ok(f.grey_every) && ok(f.every);
}

// The calls (jsr) of the program to `to`.
std::vector<u32> calls_of(std::span<const u8> p, u32 to) {
    std::vector<u32> out;
    for (u32 a = 0; u64{a} + 6 <= p.size(); a += 2)
        if (word_at(p, a) == 0x4eb9 && long_at(p, a + 2) == to) out.push_back(a);
    return out;
}

}  // namespace

Fades fades(std::span<const u8> p) {
    Fades out;
    const std::optional<FadeBlock> blk = fade_block(p);
    for (const FadeCode &f : fade_codes(p)) {
        FadeRoutine r;
        r.routine = f.routine;
        r.name = fade_name(f);
        r.in = f.in;
        r.fade = r.game = f.game;
        r.calls = calls_of(p, f.routine);
        if (blk)
            for (const FadeBlock::Copy &c : blk->copies) {
                if (c.routine != f.routine) continue;
                if (word_at(p, f.routine) == 0x4ef9 && long_at(p, f.routine + 2) == c.code) r.fade = c.fade;
                for (const u32 at : calls_of(p, c.code)) {
                    r.calls.push_back(at);
                    out.own.push_back({at, f.routine, c.fade});
                }
            }
        std::sort(r.calls.begin(), r.calls.end());
        out.routines.push_back(std::move(r));
    }
    std::sort(out.own.begin(), out.own.end(), [](const FadeCall &a, const FadeCall &b) { return a.at < b.at; });
    return out;
}

bool edit_fades(std::span<const u8> p, const Fades &want, u32 free_from, ScriptWrites &out, std::string &error) {
    out = {};
    const std::vector<FadeCode> codes = fade_codes(p);
    if (codes.empty()) {
        error = "The fades weren't found.";
        return false;
    }
    const auto code_of = [&](u32 routine) -> const FadeCode * {
        for (const FadeCode &f : codes)
            if (f.routine == routine) return &f;
        return nullptr;
    };
    std::vector<u8> rom(p.begin(), p.end());
    const auto put16 = [&](u32 at, u32 v) {
        rom[at] = static_cast<u8>(v >> 8);
        rom[at + 1] = static_cast<u8>(v);
    };
    const auto put32 = [&](u32 at, u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v & 0xffff);
    };
    // The game's fades again: the routines as they were, the calls to them.
    if (const std::optional<FadeBlock> blk = fade_block(p)) {
        for (const FadeBlock::Copy &c : blk->copies) {
            const FadeCode *f = code_of(c.routine);
            if (!f) continue;
            for (const u32 at : calls_of(p, c.code)) put32(at + 2, c.routine);
            if (word_at(p, c.routine) == 0x4ef9 && long_at(p, c.routine + 2) == c.code) {
                put16(c.routine, 0x0c39);
                put16(c.routine + 2, 1);
                put16(c.routine + 4, f->state >> 16);
            }
        }
        std::fill(rom.begin() + blk->block, rom.begin() + blk->end, u8{0xff});
    }
    // The copies the fades asked for need.
    std::vector<std::pair<u32, Fade>> copies;  // routine, fade
    const auto copy_of = [&](u32 routine, const Fade &fade) {
        for (size_t i = 0; i < copies.size(); ++i)
            if (copies[i].first == routine && copies[i].second == fade) return i;
        copies.emplace_back(routine, fade);
        return copies.size() - 1;
    };
    std::vector<std::pair<u32, size_t>> jumps, calls;  // the routine (or the call), its copy
    std::map<u32, Fade> routine_fade;
    for (const FadeRoutine &r : want.routines) {
        const FadeCode *f = code_of(r.routine);
        if (!f) {
            error = "A fade isn't one of the game's.";
            return false;
        }
        if (!fade_ok(r.fade)) {
            error = "A fade's steps can take 1, 2, 4, 8 or 16 frames.";
            return false;
        }
        routine_fade[r.routine] = r.fade;
        if (!(r.fade == f->game)) jumps.emplace_back(r.routine, copy_of(r.routine, r.fade));
    }
    for (const FadeCall &c : want.own) {
        const FadeCode *f = code_of(c.routine);
        if (!f || u64{c.at} + 6 > rom.size() || word_at(rom, c.at) != 0x4eb9 || long_at(rom, c.at + 2) != c.routine) {
            error = "A call of a fade isn't one.";
            return false;
        }
        if (!fade_ok(c.fade)) {
            error = "A fade's steps can take 1, 2, 4, 8 or 16 frames.";
            return false;
        }
        const auto rf = routine_fade.find(c.routine);
        const Fade &base = rf != routine_fade.end() ? rf->second : f->game;
        if (!(c.fade == base)) calls.emplace_back(c.at, copy_of(c.routine, c.fade));
    }
    if (!copies.empty()) {
        if (!free_from) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        std::vector<std::vector<u8>> code;
        u32 size = 12 + 12 * static_cast<u32>(copies.size());
        for (const auto &[routine, fade] : copies) {
            code.push_back(fade_copy(*code_of(routine), fade));
            size += static_cast<u32>(code.back().size());
        }
        const std::optional<u32> block = free_place(rom, free_from, size);
        if (!block) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        std::copy(kFadeMagic.begin(), kFadeMagic.end(), rom.begin() + *block);
        put16(*block + 6, static_cast<u32>(copies.size()));
        put32(*block + 8, size);
        std::vector<u32> where;
        u32 at = *block + 12 + 12 * static_cast<u32>(copies.size());
        for (size_t i = 0; i < copies.size(); ++i) {
            const u32 e = *block + 12 + 12 * static_cast<u32>(i);
            const Fade &fade = copies[i].second;
            put32(e, copies[i].first);
            put32(e + 4, at);
            rom[e + 8] = static_cast<u8>((fade.grey ? 1 : 0) | (fade.cut ? 2 : 0));
            rom[e + 9] = static_cast<u8>(fade.grey_every);
            rom[e + 10] = static_cast<u8>(fade.every);
            rom[e + 11] = 0;
            std::copy(code[i].begin(), code[i].end(), rom.begin() + at);
            where.push_back(at);
            at += static_cast<u32>(code[i].size());
        }
        for (const auto &[routine, i] : jumps) {
            put16(routine, 0x4ef9);
            put32(routine + 2, where[i]);
        }
        for (const auto &[call, i] : calls) put32(call + 2, where[i]);
    }
    changes(p, rom, out);
    return true;
}

// ---------------------------------------------------------------------------
// The attract mode: its screens, one after another in a loop (106c6), the
// last of them a demo (12b88). Found by their code, like the scenes.
// ---------------------------------------------------------------------------
namespace {

// A screen of the loop:
//   move.b #screen, $85aeb; jsr routine; btst #7, $85aea (a coin: on to the
//   game); bne.b out (the last: beq.b back to the first)
// The editor's loop has bne.w out, and goes back with bra.w.
constexpr std::array<int, 22> kFlowStep = {0x13, 0xfc, 0x00, -1,   0x00, 0x08, 0x5a, 0xeb, 0x4e, 0xb9, -1,
                                           -1,   -1,   -1,   0x08, 0x39, 0x00, 0x07, 0x00, 0x08, 0x5a, 0xea};
// The way out to the game: bclr #7, $85aea; jmp game
constexpr std::array<int, 10> kFlowOut = {0x08, 0xb9, 0x00, 0x07, 0x00, 0x08, 0x5a, 0xea, 0x4e, 0xf9};
// The notice screen (1123e): bra.w its end (the hidden scene select: off),
// move.w $e0002, d0; not.w d0; cmpi.w #$39, d0; bne.w fbi (up, right and
// both buttons: the coin counts and the scene select).
constexpr std::array<int, 18> kNotice = {-1,   -1,   -1,   -1,   0x30, 0x39, 0x00, 0x0e, 0x00,
                                         0x02, 0x46, 0x40, 0x0c, 0x40, -1,   -1,   0x66, 0x00};
// The scene select's buttons (11294): btst #next, $80019 (player 1's
// presses); bne.b up; btst #back, $80019; beq.b (none: on)
constexpr std::array<int, 20> kSelectKeys = {0x08, 0x39, 0x00, -1,   0x00, 0x08, 0x00, 0x19, 0x66, -1,
                                             0x08, 0x39, 0x00, -1,   0x00, 0x08, 0x00, 0x19, 0x67, -1};
constexpr std::array<u8, 6> kFlowMagic = {'T', 'A', 'D', 'F', 'L', 'W'};
// How a screen ends (the title's, 12b64): a frame (1074c), a step of the
// fade out (1085e), till it's over:
//   jsr frame; btst #7, $85aea; bne.b out; jsr fade; tst.b $86c52; bpl.b back
constexpr std::array<int, 30> kFadeOut = {0x4e, 0xb9, -1,   -1,   -1,   -1,   0x08, 0x39, 0x00, 0x07,
                                          0x00, 0x08, 0x5a, 0xea, 0x66, -1,   0x4e, 0xb9, -1,   -1,
                                          -1,   -1,   0x4a, 0x39, 0x00, 0x08, 0x6c, 0x52, 0x6a, -1};

// The demo's routines. Its playback's start: the first (input, frames)
// from the data (12caa); the setup's first instruction calls it.
constexpr std::array<int, 26> kPlayInit = {0x20, 0x79, 0x00, 0x08, 0x5a, 0xee, 0x33, 0xd8, 0x00,
                                           0x08, 0x5a, 0xf4, 0x33, 0xd8, 0x00, 0x08, 0x5a, 0xf2,
                                           0x23, 0xc8, 0x00, 0x08, 0x5a, 0xee, 0x4e, 0x75};
// The recorder's start (12c98, called by nothing): input 0, 1 frame.
constexpr std::array<int, 18> kRecordInit = {0x33, 0xfc, 0x00, 0x00, 0x00, 0x08, 0x5a, 0xf4, 0x33,
                                             0xfc, 0x00, 0x01, 0x00, 0x08, 0x5a, 0xf2, 0x4e, 0x75};
// A frame's input (d6) from the data (12dc8), or from the controls, kept
// in the data as it goes (12d80, called by nothing).
constexpr std::array<int, 18> kPlayer = {0x48, 0xe7, 0x00, 0x80, 0x3c, 0x39, 0x00, 0x0e, 0x00,
                                         0x02, 0x46, 0x46, 0x53, 0x79, 0x00, 0x08, 0x5a, 0xf2};
constexpr std::array<int, 18> kRecorder = {0x48, 0xe7, 0x00, 0x80, 0x3c, 0x39, 0x00, 0x0e, 0x00,
                                           0x02, 0x46, 0x46, 0xbc, 0x79, 0x00, 0x08, 0x5a, 0xf4};
// The setup's difficulty: move.b #d, $8000c; move.l #$12345678, $80054
// (the random number's seed). The editor's: jsr (its block); nop.
constexpr std::array<int, 18> kForce = {0x13, 0xfc, 0x00, -1,   0x00, 0x08, 0x00, 0x0c, 0x23,
                                        0xfc, 0x12, 0x34, 0x56, 0x78, 0x00, 0x08, 0x00, 0x54};
constexpr std::array<int, 18> kForceCall = {0x4e, 0xb9, -1,   -1,   -1,   -1,   0x4e, 0x71, 0x23,
                                            0xfc, 0x12, 0x34, 0x56, 0x78, 0x00, 0x08, 0x00, 0x54};
// The pick (12b88): n = $85aea & 3; the scene (its place - 1; 565a adds 1)
// and the data from two tables:
//   move.b $85aea, d0; andi.w #3, d0; lea scenes(pc), a0; move.b (a0,d0.w), $85c28;
//   lsl.w #2, d0; lea datas, a0; move.l (a0,d0.w), $85aee; addq.b #1, $85aea; andi.b #$83, $85aea
constexpr std::array<int, 18> kDemo = {0x10, 0x39, 0x00, 0x08, 0x5a, 0xea, 0x02, 0x40, 0x00,
                                       0x03, 0x41, 0xfa, -1,   -1,   0x13, 0xf0, 0x00, 0x00};
constexpr std::array<u8, 6> kDemoMagic = {'T', 'A', 'D', 'D', 'M', 'O'};
// The editor's demo block: its pick, the difficulty's routine, then the
// magic, the count and the table (8 bytes a demo: the scene's place - 1,
// the difficulty as $8000c has it, 0, the data), then the data of those
// recorded in the editor.
constexpr u32 kPickCode = 0, kForceCode = 70, kDemoHead = 116;
constexpr int kMaxDemos = 127;  // the pick counts them in $85aea's bits 0-6
constexpr u8 kLevelStep = 0x14;  // $8000c: 0, 14, 28, 3c (where Easy to Very hard begin)

struct FlowCode {
    u32 entry = 0, out = 0;           // the loop's first screen and the way out to the game
    u32 block = 0, block_end = 0;     // the editor's loop in free space (the entry jumps to it)
    std::vector<std::pair<int, u32>> steps;   // screen, routine
    std::vector<std::pair<int, u32>> screens; // every screen the game's own loop has
    u32 notice = 0;                   // kNotice's routine
    u32 fbi = 0, fbi_end = 0;         // its branch past the FBI's screen, and where to
    u32 keys = 0;                     // the scene select's buttons (kSelectKeys)
};

// The steps of a loop from `a`, and where they end.
u32 flow_steps(std::span<const u8> p, u32 a, std::vector<std::pair<int, u32>> &steps) {
    while (u64{a} + 26 <= p.size() && matches(p, a, kFlowStep)) {
        steps.emplace_back(p[a + 3], long_at(p, a + 10));
        const u16 w = word_at(p, a + 22);
        if (w == 0x6600) {
            a += 26;
            continue;
        }
        if ((w >> 8) == 0x66 && (w & 0xff)) {
            a += 24;
            continue;
        }
        if ((w >> 8) == 0x67 && (w & 0xff)) a += 24;
        break;
    }
    return a;
}

std::optional<FlowCode> flow_code(std::span<const u8> p) {
    const auto out = find(p, kFlowOut);
    if (!out) return std::nullopt;
    FlowCode f;
    f.out = static_cast<u32>(*out);
    for (u32 a = f.out > 0x100 ? f.out - 0x100 : 0; a < f.out; a += 2) {
        if (word_at(p, a) == 0x4ef9 && matches(p, long_at(p, a + 2), kFlowStep)) {
            f.entry = a;
            f.block = long_at(p, a + 2);
            break;
        }
        if (matches(p, a, kFlowStep) && ((p[a + 22] == 0x66 && short_target(p, a + 22) == f.out) ||
                                          (p[a + 22] == 0x67 && short_target(p, a + 22) == a))) {
            f.entry = a;
            break;
        }
    }
    if (!f.entry) return std::nullopt;
    if (f.block) {
        u32 end = flow_steps(p, f.block, f.steps);
        if (word_at(p, end) != 0x6000 || word_at(p, end + 4) != 0x4ef9 ||
            !std::equal(kFlowMagic.begin(), kFlowMagic.end(), p.begin() + end + 10))
            return std::nullopt;
        end += 16;
        const u16 n = word_at(p, end);
        end += 2;
        for (u16 i = 0; i < n && u64{end} + 6 <= p.size(); ++i, end += 6)
            f.screens.emplace_back(word_at(p, end), long_at(p, end + 2));
        f.block_end = end;
    } else {
        flow_steps(p, f.entry, f.steps);
        f.screens = f.steps;
    }
    if (f.steps.empty()) return std::nullopt;
    for (const auto &[screen, routine] : f.screens)
        if (u64{routine} + kNotice.size() <= p.size() && matches(p, routine, kNotice)) {
            f.notice = routine;
            f.fbi = word_target(p, routine + 16);
            if (u64{f.fbi} + 4 > p.size() || (word_at(p, f.fbi) != 0x6000 && word_at(p, f.fbi) != 0x4e71)) {
                f.fbi = 0;
                break;
            }
            // Its end: the routine's rts.
            for (u32 a = f.fbi + 4; a < f.fbi + 0x200 && u64{a} + 2 <= p.size(); a += 2)
                if (word_at(p, a) == 0x4e75) {
                    f.fbi_end = a;
                    break;
                }
            if (!f.fbi_end) f.fbi = 0;
            if (f.fbi)
                if (const auto k = find(p, kSelectKeys, routine + 18, f.fbi)) f.keys = static_cast<u32>(*k);
            break;
        }
    return f;
}

// The calls of fades of the screen at `routine` (in [routine, to)): the
// first in, and the first out after.
std::pair<u32, u32> screen_fades(std::span<const u8> p, const Fades &fades, u32 routine, u32 to) {
    std::map<u32, bool> in;  // the calls, and whether they fade in
    for (const FadeRoutine &r : fades.routines)
        for (const u32 c : r.calls) in[c] = r.in;
    u32 a_in = 0, a_out = 0;
    for (u32 a = routine; a + 6 <= std::min<size_t>(to, p.size()); a += 2) {
        const auto c = in.find(a);
        if (c == in.end()) continue;
        if (c->second) {
            if (!a_in) a_in = a;
        } else {
            a_out = a;
            break;
        }
    }
    return {a_in, a_out};
}

struct DemoCode {
    u32 pick = 0, after_pick = 0;  // the demo's routine picks one (12b88), then goes on (12bbc)
    u32 setup = 0;                 // its call of the playback's start (12cc4)
    u32 frame_call = 0;            // its call of each frame's input (12d76)
    u32 record_init = 0, recorder = 0;
    u32 force = 0;                 // the setup's difficulty (12d22)
    u32 scenes = 0, datas = 0;     // the game's own tables (by kDemo)
    int count = 0;
    u32 block = 0, table = 0, block_end = 0;  // the editor's
};

std::optional<DemoCode> demo_code(std::span<const u8> p) {
    DemoCode d;
    const auto init = find(p, kPlayInit);
    if (!init) return std::nullopt;
    d.setup = static_cast<u32>(*init + kPlayInit.size());
    if (p[d.setup] != 0x61 || !p[d.setup + 1] || short_target(p, d.setup) != *init) return std::nullopt;
    const auto player = find(p, kPlayer);
    if (!player) return std::nullopt;
    for (u32 a = *player > 0x100 ? static_cast<u32>(*player) - 0x100 : 0; a < *player; a += 2)
        if (p[a] == 0x61 && p[a + 1] && short_target(p, a) == *player) d.frame_call = a;
    for (u32 a = 6; a + 4 <= d.setup; a += 2)
        if (word_at(p, a) == 0x6100 && word_target(p, a) == d.setup && word_at(p, a - 6) == 0x4eb9) {
            d.after_pick = a - 6;
            break;
        }
    if (const auto f = find(p, kForce, d.setup, d.setup + 0x100)) d.force = static_cast<u32>(*f);
    else if (const auto c = find(p, kForceCall, d.setup, d.setup + 0x100)) d.force = static_cast<u32>(*c);
    if (!d.frame_call || !d.after_pick || !d.force) return std::nullopt;
    if (const auto r = find(p, kRecordInit)) d.record_init = static_cast<u32>(*r);
    if (const auto r = find(p, kRecorder)) d.recorder = static_cast<u32>(*r);
    // The pick: the game's, or a call of the editor's.
    const u32 from = d.after_pick > 0x40 ? d.after_pick - 0x40 : 0;
    if (const auto at = find(p, kDemo, from, d.after_pick); at && word_at(p, *at + 0x18) == 0x41f9) {
        d.pick = static_cast<u32>(*at);
        d.scenes = word_target(p, d.pick + 10);
        d.datas = long_at(p, d.pick + 0x1a);
        d.count = (word_at(p, d.pick + 8) & 0x7f) + 1;
        if (d.scenes + static_cast<u32>(d.count) > p.size() || d.datas + 4u * static_cast<u32>(d.count) > p.size())
            return std::nullopt;
        return d;
    }
    for (u32 a = from; a + 10 <= d.after_pick; a += 2) {
        const u32 b = long_at(p, a + 2);
        if (word_at(p, a) != 0x4eb9 || word_at(p, a + 6) != 0x6000 || word_target(p, a + 6) != d.after_pick ||
            u64{b} + kDemoHead > p.size() || !std::equal(kDemoMagic.begin(), kDemoMagic.end(), p.begin() + b + kDemoHead - 8))
            continue;
        d.pick = a;
        d.block = b;
        d.table = b + kDemoHead;
        d.count = word_at(p, b + kDemoHead - 2);
        if (d.count < 1 || d.count > kMaxDemos || d.table + 8u * static_cast<u32>(d.count) > p.size()) return std::nullopt;
        // The data recorded in the editor come after the table, one after
        // another.
        u32 end = d.table + 8u * static_cast<u32>(d.count);
        for (bool more = true; more;) {
            more = false;
            for (int k = 0; k < d.count; ++k)
                if (long_at(p, d.table + 8u * static_cast<u32>(k) + 4) == end) {
                    u32 a2 = end;
                    while (u64{a2} + 4 <= p.size() && word_at(p, a2) != 0xffff) a2 += 4;
                    end = std::min<u32>(a2 + 4, static_cast<u32>(p.size()));
                    more = true;
                    break;
                }
        }
        d.block_end = end;
        return d;
    }
    return std::nullopt;
}

// A demo's data from `a`: its bytes with the end, and its frames.
std::pair<u32, int> demo_length(std::span<const u8> p, u32 a) {
    int frames = 0;
    u32 at = a;
    while (u64{at} + 4 <= p.size() && word_at(p, at) != 0xffff) {
        frames += word_at(p, at + 2);
        at += 4;
    }
    return {at + 4 - a, frames};
}

std::string screen_name(const FlowCode &f, const DemoCode *d, int screen, u32 routine) {
    if (d && routine == d->pick) return "Demo";
    if (routine == f.notice) return "Notice";
    switch (screen) {
    case 0: return "High scores";
    case 2: return "Title";
    case 4: return "TAD logo";
    default: return "Screen " + std::to_string(screen);
    }
}

}  // namespace

std::vector<DemoInfo> demos(std::span<const u8> p) {
    std::vector<DemoInfo> out;
    const std::optional<DemoCode> d = demo_code(p);
    if (!d) return out;
    const size_t scenes = find_scenes(p).size();
    for (int k = 0; k < d->count; ++k) {
        DemoInfo i;
        const u32 at = d->block ? d->table + 8u * static_cast<u32>(k) : 0;
        const u8 place = static_cast<u8>((d->block ? p[at] : p[d->scenes + static_cast<u32>(k)]) + 1);
        i.scene = place < scenes ? place : -1;
        const u8 level = d->block ? p[at + 1] : p[d->force + 3];
        i.difficulty = std::min(level / kLevelStep, 3);
        i.data = d->block ? long_at(p, at + 4) : long_at(p, d->datas + 4u * static_cast<u32>(k));
        if (u64{i.data} + 4 > p.size()) i.data = 0;
        if (i.data) std::tie(i.bytes, i.frames) = demo_length(p, i.data);
        i.own = d->block && i.data >= d->table && i.data < d->block_end;
        out.push_back(i);
    }
    return out;
}

bool edit_demos(std::span<const u8> p, const std::vector<DemoEdit> &list, u32 free_from, ScriptWrites &out,
                std::string &error) {
    out = {};
    const std::optional<DemoCode> d = demo_code(p);
    if (!d) {
        error = "The game's demos weren't found.";
        return false;
    }
    if (list.empty()) {
        error = "The attract mode needs a demo: take the Demo screen out of its screens instead.";
        return false;
    }
    if (static_cast<int>(list.size()) > kMaxDemos) {
        error = "The game can't have more demos.";
        return false;
    }
    const std::vector<DemoInfo> old = demos(p);
    const size_t scenes = find_scenes(p).size();
    // Each one's data: the program ROM's (where it is), or bytes for the block.
    std::vector<std::vector<u8>> bytes(list.size());
    for (size_t k = 0; k < list.size(); ++k) {
        const DemoEdit &e = list[k];
        if (e.scene < 0 || static_cast<size_t>(e.scene) >= scenes || e.difficulty < 0 || e.difficulty > 3) {
            error = "A demo's scene or difficulty isn't one the game has.";
            return false;
        }
        if (!e.data) {
            if (e.inputs.size() < 8 || e.inputs.size() % 4 || word_at(e.inputs, e.inputs.size() - 4) != 0xffff) {
                error = "A demo's recording is empty.";
                return false;
            }
            bytes[k] = e.inputs;
            continue;
        }
        const auto was = std::find_if(old.begin(), old.end(), [&](const DemoInfo &i) { return i.data == e.data; });
        if (was == old.end()) {
            error = "A demo's data isn't one of the game's.";
            return false;
        }
        if (was->own) bytes[k].assign(p.begin() + was->data, p.begin() + was->data + was->bytes);
    }
    if (!free_from) {
        error = "The program ROM has no room left for it.";
        return false;
    }
    std::vector<u8> rom(p.begin(), p.end());
    if (d->block) std::fill(rom.begin() + d->block, rom.begin() + d->block_end, u8{0xff});

    std::vector<u8> b;
    const auto b16 = [&](u32 v) {
        b.push_back(static_cast<u8>(v >> 8));
        b.push_back(static_cast<u8>(v));
    };
    const u32 n = static_cast<u32>(list.size());
    // The pick: n = $85aea & $7f (0 past the last), the scene and the data
    // from the table, $85aea's count n + 1 (its bit 7, a coin, kept).
    for (const u32 v : {0x48e7u, 0x8080u, 0x7000u, 0x1039u, 0x0008u, 0x5aeau, 0x0200u, 0x007fu, 0x0c00u, n, 0x6502u,
                        0x7000u, 0x41fau})
        b16(v);
    b16(kDemoHead - static_cast<u32>(b.size()));
    for (const u32 v : {0xe748u, 0x13f0u, 0x0000u, ram::kScene >> 16, ram::kScene & 0xffff, 0x23f0u, 0x0004u, 0x0008u,
                        0x5aeeu, 0xe648u, 0x5200u, 0x0239u, 0x0080u, 0x0008u, 0x5aeau, 0x8139u, 0x0008u, 0x5aeau,
                        0x4cdfu, 0x0101u, 0x4e75u})
        b16(v);
    // The difficulty: the table's, of the demo picked ($85aea's count - 1).
    for (const u32 v : {0x48e7u, 0x8080u, 0x7000u, 0x1039u, 0x0008u, 0x5aeau, 0x0200u, 0x007fu, 0x5300u, 0x41fau})
        b16(v);
    b16(kDemoHead - static_cast<u32>(b.size()));
    for (const u32 v : {0xe748u, 0x13f0u, 0x0001u, 0x0008u, 0x000cu, 0x4cdfu, 0x0101u, 0x4e75u}) b16(v);
    b.insert(b.end(), kDemoMagic.begin(), kDemoMagic.end());
    b16(n);
    if (b.size() != kDemoHead) {
        error = "The editor's demo block came out wrong.";
        return false;
    }
    size_t size = b.size() + 8 * n;
    for (const auto &bs : bytes) size += bs.size();
    const std::optional<u32> block = free_place(rom, free_from, size);
    if (!block) {
        error = "The program ROM has no room left for it.";
        return false;
    }
    u32 data_at = *block + kDemoHead + 8 * n;
    std::vector<u8> datas;
    for (size_t k = 0; k < list.size(); ++k) {
        const DemoEdit &e = list[k];
        b.push_back(static_cast<u8>(e.scene - 1));
        b.push_back(static_cast<u8>(e.difficulty * kLevelStep));
        b16(0);
        const u32 at = bytes[k].empty() ? e.data : data_at;
        b16(at >> 16);
        b16(at & 0xffff);
        datas.insert(datas.end(), bytes[k].begin(), bytes[k].end());
        data_at += static_cast<u32>(bytes[k].size());
    }
    b.insert(b.end(), datas.begin(), datas.end());
    std::copy(b.begin(), b.end(), rom.begin() + *block);

    // The game picks through it, and sets the difficulty by it.
    const auto put16 = [&](u32 at, u32 v) {
        rom[at] = static_cast<u8>(v >> 8);
        rom[at + 1] = static_cast<u8>(v);
    };
    put16(d->pick, 0x4eb9);
    put16(d->pick + 2, (*block + kPickCode) >> 16);
    put16(d->pick + 4, (*block + kPickCode) & 0xffff);
    put16(d->pick + 6, 0x6000);
    put16(d->pick + 8, (d->after_pick - (d->pick + 8)) & 0xffff);
    put16(d->force, 0x4eb9);
    put16(d->force + 2, (*block + kForceCode) >> 16);
    put16(d->force + 4, (*block + kForceCode) & 0xffff);
    put16(d->force + 6, 0x4e71);
    changes(p, rom, out);
    return true;
}

std::vector<std::pair<u32, std::vector<u8>>> record_patches(std::span<const u8> p, int scene, int difficulty, u32 buffer) {
    const std::optional<FlowCode> f = flow_code(p);
    const std::optional<DemoCode> d = demo_code(p);
    if (!f || !d || !d->record_init || !d->recorder || scene < 0 || scene >= static_cast<int>(find_scenes(p).size()))
        return {};
    const auto bsr = [&](u32 at, u32 to) -> std::vector<u8> {
        const s32 disp = static_cast<s32>(to) - static_cast<s32>(at + 2);
        if (disp < -128 || disp > 127 || !disp) return {};
        return {0x61, static_cast<u8>(disp)};
    };
    const auto fade = find(p, kFadeOut);
    if (!fade) return {};
    const u32 frame = long_at(p, *fade + 2), fade_step = long_at(p, *fade + 18);
    std::vector<std::pair<u32, std::vector<u8>>> out;
    // From reset straight to the demo, of the scene asked for, kept from
    // `buffer` on; when it's over, nothing more. It begins as it does after
    // a screen of the attract mode, at the same time in the frame: as the
    // screen's fade out ends. (The frames' interrupts the demo's setup
    // counts from then, $8004d, move some enemies.)
    std::vector<u8> code;
    const auto c16 = [&](u32 v) {
        code.push_back(static_cast<u8>(v >> 8));
        code.push_back(static_cast<u8>(v));
    };
    for (const u32 v : {0x13fcu, 0x0001u, 0x0008u, 0x6c52u, 0x4eb9u, frame >> 16, frame & 0xffff, 0x4eb9u,
                        fade_step >> 16, fade_step & 0xffff, 0x4a39u, 0x0008u, 0x6c52u, 0x6aecu})
        c16(v);
    for (const u32 v : {0x13fcu, 0x0001u, 0x0008u, 0x5aebu, 0x13fcu, static_cast<u32>((scene - 1) & 0xff), 0x0008u,
                        0x5c28u, 0x23fcu, buffer >> 16, buffer & 0xffff, 0x0008u, 0x5aeeu, 0x4eb9u, d->after_pick >> 16,
                        d->after_pick & 0xffff, 0x60feu})
        c16(v);
    out.emplace_back(f->entry, code);
    // Its setup starts the recorder, not the playback; its frames read the
    // controls through the recorder; it forces the difficulty asked for.
    out.emplace_back(d->setup, bsr(d->setup, d->record_init));
    out.emplace_back(d->frame_call, bsr(d->frame_call, d->recorder));
    out.push_back({d->force, {0x13, 0xfc, 0x00, static_cast<u8>(std::clamp(difficulty, 0, 3) * kLevelStep), 0x00, 0x08,
                              0x00, 0x0c}});
    for (const auto &[at, bytes] : out)
        if (bytes.empty()) return {};
    return out;
}

Attract attract(std::span<const u8> p) {
    Attract a;
    const std::optional<FlowCode> f = flow_code(p);
    if (!f) return a;
    const std::optional<DemoCode> d = demo_code(p);
    const Fades fd = fades(p);
    const auto step = [&](int screen, u32 routine) {
        AttractStep s{screen, routine, screen_name(*f, d ? &*d : nullptr, screen, routine)};
        std::tie(s.fade_in, s.fade_out) = screen_fades(p, fd, routine, routine + 0x400);
        if (routine == f->notice) s.fade_in = 0;  // the parts', below
        return s;
    };
    for (const auto &[screen, routine] : f->steps) a.steps.push_back(step(screen, routine));
    for (const auto &[screen, routine] : f->screens) a.screens.push_back(step(screen, routine));
    if (f->notice) {
        a.select = word_at(p, f->notice) == 0x4e71 ? 1 : 0;
        a.select_hold = word_at(p, f->notice + 14);
        a.select_fade = f->fbi ? screen_fades(p, fd, f->notice, f->fbi).first : 0;
    }
    if (f->fbi) {
        a.fbi = word_at(p, f->fbi) == 0x4e71 ? 1 : 0;
        a.fbi_fade = screen_fades(p, fd, f->fbi, f->fbi_end).first;
    }
    if (f->keys) {
        a.select_next = p[f->keys + 3];
        a.select_back = p[f->keys + 13];
    }
    return a;
}

bool edit_attract(std::span<const u8> p, const Attract &flow, u32 free_from, ScriptWrites &out, std::string &error) {
    out = {};
    const std::optional<FlowCode> f = flow_code(p);
    if (!f) {
        error = "The attract mode's screens weren't found.";
        return false;
    }
    if (flow.steps.empty()) {
        error = "The attract mode needs a screen.";
        return false;
    }
    for (const AttractStep &s : flow.steps)
        if (std::none_of(f->screens.begin(), f->screens.end(),
                         [&](const auto &k) { return k.first == s.screen && k.second == s.routine; })) {
            error = "A screen isn't one of the game's.";
            return false;
        }
    std::vector<u8> rom(p.begin(), p.end());
    const auto put16 = [&](u32 at, u32 v) {
        rom[at] = static_cast<u8>(v >> 8);
        rom[at + 1] = static_cast<u8>(v);
    };
    // The screens: as the game has them, or in a loop of the editor's.
    std::vector<std::pair<int, u32>> steps;
    for (const AttractStep &s : flow.steps) steps.emplace_back(s.screen, s.routine);
    if (steps == f->screens) {
        if (f->block) {
            std::fill(rom.begin() + f->block, rom.begin() + f->block_end, u8{0xff});
            put16(f->entry, 0x13fc);
            put16(f->entry + 2, static_cast<u32>(f->screens[0].first));
            put16(f->entry + 4, 0x0008);
        }
    } else if (!f->block || steps != f->steps) {
        if (f->block) std::fill(rom.begin() + f->block, rom.begin() + f->block_end, u8{0xff});
        if (!free_from) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        std::vector<u8> b;
        const auto b16 = [&](u32 v) {
            b.push_back(static_cast<u8>(v >> 8));
            b.push_back(static_cast<u8>(v));
        };
        const u32 n = static_cast<u32>(steps.size()), exit = 26 * n + 4;
        for (const auto &[screen, routine] : steps) {
            for (const u32 v : {0x13fcu, static_cast<u32>(screen), 0x0008u, 0x5aebu, 0x4eb9u, routine >> 16, routine & 0xffff,
                                0x0839u, 0x0007u, 0x0008u, 0x5aeau, 0x6600u})
                b16(v);
            b16(exit - static_cast<u32>(b.size()));
        }
        b16(0x6000);
        b16((0u - static_cast<u32>(b.size())) & 0xffff);
        for (const u32 v : {0x4ef9u, f->out >> 16, f->out & 0xffff}) b16(v);
        b.insert(b.end(), kFlowMagic.begin(), kFlowMagic.end());
        b16(static_cast<u32>(f->screens.size()));
        for (const auto &[screen, routine] : f->screens) {
            b16(static_cast<u32>(screen));
            b16(routine >> 16);
            b16(routine & 0xffff);
        }
        const std::optional<u32> block = free_place(rom, free_from, b.size());
        if (!block) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        std::copy(b.begin(), b.end(), rom.begin() + *block);
        put16(f->entry, 0x4ef9);
        put16(f->entry + 2, *block >> 16);
        put16(f->entry + 4, *block & 0xffff);
    }
    // The notice's hidden screens.
    if (f->notice && flow.select >= 0) {
        if (flow.select) {
            put16(f->notice, 0x4e71);
            put16(f->notice + 2, 0x4e71);
        } else {
            put16(f->notice, 0x6000);
            put16(f->notice + 2, (f->fbi - (f->notice + 2)) & 0xffff);
        }
    }
    if (f->fbi && flow.fbi >= 0) {
        if (flow.fbi) {
            put16(f->fbi, 0x4e71);
            put16(f->fbi + 2, 0x4e71);
        } else {
            put16(f->fbi, 0x6000);
            put16(f->fbi + 2, (f->fbi_end - (f->fbi + 2)) & 0xffff);
        }
    }
    // The scene select's controls.
    if (f->notice && flow.select_hold >= 0) {
        if (flow.select_hold == 0 || flow.select_hold > 0xffff) {
            error = "The scene select needs something held.";
            return false;
        }
        put16(f->notice + 14, static_cast<u32>(flow.select_hold));
    }
    if (f->keys && (flow.select_next >= 0 || flow.select_back >= 0)) {
        const int next = flow.select_next >= 0 ? flow.select_next : p[f->keys + 3];
        const int back = flow.select_back >= 0 ? flow.select_back : p[f->keys + 13];
        if (next > 7 || back > 7 || next == back) {
            error = "The scene select's next and back need two buttons of their own.";
            return false;
        }
        rom[f->keys + 3] = static_cast<u8>(next);
        rom[f->keys + 13] = static_cast<u8>(back);
    }
    changes(p, rom, out);
    return true;
}

// The game around its scenes (game_flow()). From the start button (144f2):
// the title fades out, then for each scene (1451e): its setup (565a) shows
// the stage's card where a stage begins in a game (56da: each fourth scene,
// its title on a picture of its own with sound 15; it fades in, stays $3c
// frames or till a button, fades out), asks for the scene's music (57b2),
// and the scene fades in (14584). The play (145aa) runs till $80058 bit 6:
// once the enemy gauge is empty (15f0c), sounds 03 and 13 and the players
// cheer (state 34: 16dea, an animation of 7 pictures $18 frames each, $30
// in 5-4), then walk off along a path (17312) and set bit 6 as they're out
// (173d4). A stage's last scene (x-4) brings its boss as the gauge empties
// (15f62: its music by the stage, 173de: a gauge of its own, from a table
// by the stage, another at the top level); once that empties too, sound 18 and
// the players cheer (state 38: 16eca, $20 frames a picture) and the scene
// ends with no walk off (16fcc). Then it fades out (14686), and 5-4 goes
// on to the ending (147b8). With no players left (147cc): sound 16, the
// fade out and the attract mode. A player out whose score beats the
// table's last gives it a name first (14b56, each frame of the play).
namespace {

// The calls of the fades, and whether each fades in.
std::map<u32, bool> fade_calls(const Fades &fd) {
    std::map<u32, bool> in;
    for (const FadeRoutine &r : fd.routines)
        for (const u32 c : r.calls) in[c] = r.in;
    return in;
}

// The first call in [from, to) that fades in (`in`) or out: 0, none.
u32 first_fade(const std::map<u32, bool> &calls, u32 from, u32 to, bool in) {
    for (auto c = calls.lower_bound(from); c != calls.end() && c->first < to; ++c)
        if (c->second == in) return c->first;
    return 0;
}
u32 last_fade(const std::map<u32, bool> &calls, u32 from, u32 to, bool in) {
    u32 at = 0;
    for (auto c = calls.lower_bound(from); c != calls.end() && c->first < to; ++c)
        if (c->second == in) at = c->first;
    return at;
}

// move.w #n, d0 at `a` (n: the sound the next jsr asks for).
RomValue sound_word(std::span<const u8> p, u32 a) {
    return a + 4 <= p.size() && word_at(p, a) == 0x303c ? rom_word(p, a + 2) : RomValue{};
}
// Each move.w #n, d0 in [from, to).
std::vector<RomValue> sound_words(std::span<const u8> p, u32 from, u32 to) {
    std::vector<RomValue> out;
    for (u32 a = from; a + 4 <= std::min<size_t>(to, p.size()); a += 2)
        if (word_at(p, a) == 0x303c) out.push_back(rom_word(p, a + 2));
    return out;
}

// The pictures of an animation list (1a460): words to the first 0 (one
// below 0 loops).
int pictures(std::span<const u8> p, u32 list) {
    int n = 0;
    for (u32 a = list; u64{a} + 2 <= p.size() && n < 256; a += 2) {
        const u16 w = word_at(p, a);
        if (w == 0 || (w & 0x8000)) break;
        ++n;
    }
    return n;
}

FlowValue flow_value(std::string name, std::vector<RomValue> at, std::string about, int min = 0, int max = 255) {
    FlowValue v;
    v.name = std::move(name);
    std::erase_if(at, [](const RomValue &r) { return !r; });
    v.at = std::move(at);
    v.about = std::move(about);
    v.min = min;
    v.max = max;
    return v;
}
FlowValue sound_value(std::string name, RomValue at, std::string about) {
    FlowValue v = flow_value(std::move(name), {at}, std::move(about), 0, 0xff);
    v.hex = v.sound = true;
    return v;
}

// cmpi.b #3 after the scene's place, then a game on: the stage's card.
//   andi.b #3, d0; bne.w no_card; btst #7, $80058; beq.w no_card; move.w #s, d0
constexpr std::array<int, 22> kCard = {0x02, 0x00, 0x00, 0x03, 0x66, 0x00, -1,   -1,   0x08, 0x39, 0x00,
                                       0x07, 0x00, 0x08, 0x00, 0x58, 0x67, 0x00, -1,   -1,   0x30, 0x3c};
// move.w #n, $80050; jsr wait: n frames, or till a button.
constexpr std::array<int, 10> kHold = {0x33, 0xfc, -1, -1, 0x00, 0x08, 0x00, 0x50, 0x4e, 0xb9};
// The play's end: btst #6, $80058; bne.b cleared; move.b $80820, d0; or.b $80ee0, d0
constexpr std::array<int, 22> kPlayEnd = {0x08, 0x39, 0x00, 0x06, 0x00, 0x08, 0x00, 0x58, 0x66, -1,   0x10,
                                          0x39, 0x00, 0x08, 0x08, 0x20, 0x80, 0x39, 0x00, 0x08, 0x0e, 0xe0};
// Game over: move.w #s, d0; jsr sound; jsr; move.b #1, $86c5a
constexpr std::array<int, 24> kOver = {0x30, 0x3c, -1,   -1,   0x4e, 0xb9, -1,   -1,   -1,   -1,   0x4e, 0xb9,
                                       -1,   -1,   -1,   -1,   0x13, 0xfc, 0x00, 0x01, 0x00, 0x08, 0x6c, 0x5a};
// move.b #$55, $85c29; jsr ending
constexpr std::array<int, 10> kEnding = {0x13, 0xfc, 0x00, 0x55, 0x00, 0x08, 0x5c, 0x29, 0x4e, 0xb9};
// The gauge empty: tst.b $85c21; bne.w; bsr.w; bset #6, $85c26
constexpr std::array<int, 22> kClear = {0x4a, 0x39, 0x00, 0x08, 0x5c, 0x21, 0x66, 0x00, -1,   -1,   0x61,
                                        0x00, -1,   -1,   0x08, 0xf9, 0x00, 0x06, 0x00, 0x08, 0x5c, 0x26};
// The cheer's start (state 34): move.b #d, $11(a0); move.b #1, $12(a0);
// move.b #0, $13(a0); move.l #list, $14(a0); cmpi.b #$54, $85c29; bne.b;
// move.b #d54, $11(a0)
constexpr std::array<int, 42> kCheer = {0x11, 0x7c, 0x00, -1,   0x00, 0x11, 0x11, 0x7c, 0x00, 0x01, 0x00,
                                        0x12, 0x11, 0x7c, 0x00, 0x00, 0x00, 0x13, 0x21, 0x7c, -1,   -1,
                                        -1,   -1,   0x00, 0x14, 0x0c, 0x39, 0x00, 0x54, 0x00, 0x08, 0x5c,
                                        0x29, 0x66, 0x06, 0x11, 0x7c, 0x00, -1,   0x00, 0x11};
// The boss beaten (state 38): move.b $85c29, d0; andi.b #$f, d0; cmpi.b #4,
// d0; beq.b; move.b #d, $11(a0); bra.b; move.b #d4, $11(a0)
constexpr std::array<int, 30> kBossCheer = {0x10, 0x39, 0x00, 0x08, 0x5c, 0x29, 0x02, 0x00, 0x00, 0x0f,
                                            0x0c, 0x00, 0x00, 0x04, 0x67, 0x08, 0x11, 0x7c, 0x00, -1,
                                            0x00, 0x11, 0x60, 0x06, 0x11, 0x7c, 0x00, -1,   0x00, 0x11};
// The boss's gauge: bset #7, $85c26; bset #4, $85c26
constexpr std::array<int, 16> kBossGauge = {0x08, 0xf9, 0x00, 0x07, 0x00, 0x08, 0x5c, 0x26,
                                            0x08, 0xf9, 0x00, 0x04, 0x00, 0x08, 0x5c, 0x26};
// The name entry's start: move.l $85bdc, d0 (the table's last); cmp.l 0(a6), d0
constexpr std::array<int, 18> kEntry = {0x20, 0x39, 0x00, 0x08, 0x5b, 0xdc, 0xb0, 0xae, 0x00,
                                        0x00, 0x65, 0x06, 0x44, 0xfc, 0x00, 0xfb, 0x4e, 0x75};
// The high scores at power on: lea table(pc), a0; lea $85b44, a1; moveq #$27, d7; move.l (a0)+, (a1)+
constexpr std::array<int, 14> kScoreInit = {0x41, 0xfa, -1, -1, 0x43, 0xf9, 0x00, 0x08, 0x5b, 0x44, 0x7e, 0x27, 0x22, 0xd8};
// ... and the top line's text (the HI score among it): lea text(pc), a0; lea $85b04, a1; moveq #$1f, d7
constexpr std::array<int, 14> kHudInit = {0x41, 0xfa, -1, -1, 0x43, 0xf9, 0x00, 0x08, 0x5b, 0x04, 0x7e, 0x1f, 0x32, 0xd8};
constexpr int kScores = 20, kScoreSize = 8, kHiDigits = 13;  // the HI score's 8 digits: words 13-20 of the text
constexpr u8 kAllArea = 0x55;
constexpr std::string_view kNameLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.!- ";

u32 pc_target(std::span<const u8> p, u32 at) { return at + 2 + static_cast<u32>(static_cast<s16>(word_at(p, at + 2))); }

}  // namespace

GameFlow game_flow(std::span<const u8> program, const std::vector<SceneInfo> &scenes) {
    GameFlow g;
    // The play loop as the program has it, under four or six players' hooks.
    const std::vector<u8> own = without_players(program);
    const std::span<const u8> p = own;
    const std::optional<SceneTables> t = scene_tables(p);
    const auto play = find(p, kPlayEnd);
    if (!t || !play || scenes.empty()) return g;
    const std::map<u32, bool> calls = fade_calls(fades(p));
    const u32 L = static_cast<u32>(*play);
    const u32 cleared = L + 10 + static_cast<u32>(static_cast<s8>(p[L + 9]));
    const u32 scene_in = last_fade(calls, L > 0x100 ? L - 0x100 : 0, L, true);
    const u32 start_out = scene_in ? last_fade(calls, scene_in > 0x100 ? scene_in - 0x100 : 0, scene_in, false) : 0;
    const u32 scene_out = first_fade(calls, cleared, cleared + 0x100, false);

    // The card, and the scene's music after it.
    u32 card_in = 0, card_out = 0, music = 0;
    RomValue card_sound, hold;
    if (const auto c = find(p, kCard)) {
        const u32 no_card = static_cast<u32>(*c + 6 + static_cast<s16>(word_at(p, *c + 6)));
        card_sound = rom_word(p, static_cast<u32>(*c + 0x16));
        card_in = first_fade(calls, static_cast<u32>(*c), no_card, true);
        if (const auto h = find(p, kHold, card_in, no_card)) {
            hold = rom_word(p, static_cast<u32>(*h + 2));
            card_out = first_fade(calls, static_cast<u32>(*h), no_card, false);
        }
        music = no_card;
    }
    const RomValue scene_sound = sound_word(p, music);

    // The scene's end.
    std::vector<RomValue> clear_sounds, boss_music;
    RomValue beaten_sound;
    if (const auto k = find(p, kClear)) {
        const u32 K = static_cast<u32>(*k);
        // btst #2, $85c29; bne.b boss
        u32 boss = 0;
        for (u32 a = K + 22; a + 2 <= K + 0x40 && u64{a} + 2 <= p.size(); a += 2)
            if (p[a] == 0x66 && word_at(p, a - 8) == 0x0839) {
                boss = a + 2 + p[a + 1];
                clear_sounds = sound_words(p, a + 2, boss);
                break;
            }
        if (boss) {
            const std::vector<RomValue> s = sound_words(p, boss, boss + 0x60);
            if (s.size() >= 4) {
                boss_music.assign(s.begin(), s.begin() + 3);
                beaten_sound = s[3];
            }
        }
    }
    std::vector<RomValue> cheer, cheer_last;
    int cheer_pictures = 0;
    for (auto c = find(p, kCheer); c; c = find(p, kCheer, *c + 2)) {
        cheer.push_back(rom_byte(p, static_cast<u32>(*c + 3)));
        cheer_last.push_back(rom_byte(p, static_cast<u32>(*c + 0x27)));
        if (!cheer_pictures) cheer_pictures = pictures(p, long_at(p, *c + 0x14));
    }
    std::vector<RomValue> boss_cheer;
    int boss_pictures = 0;
    for (auto c = find(p, kBossCheer); c; c = find(p, kBossCheer, *c + 2)) {
        boss_cheer.push_back(rom_byte(p, static_cast<u32>(*c + 0x1b)));
        // Player 2's sets $10 after it, whatever the scene (so its cheer is shorter).
        u32 a = static_cast<u32>(*c + 0x1e);
        if (word_at(p, a) == 0x117c && word_at(p, a + 4) == 0x0011) {
            boss_cheer.push_back(rom_byte(p, a + 3));
            a += 6;
        }
        for (u32 e = a + 0x20; a + 6 <= e; a += 2)
            if (word_at(p, a) == 0x217c && !boss_pictures) boss_pictures = pictures(p, long_at(p, a + 2));
    }
    std::vector<RomValue> boss_gauge, boss_gauge_hard;  // by the stage
    if (const auto b = find(p, kBossGauge)) {
        std::vector<u32> tables;
        for (u32 a = static_cast<u32>(*b + 16); a + 6 <= *b + 0x50 && tables.size() < 2; a += 2)
            if (word_at(p, a) == 0x43f9) tables.push_back(long_at(p, a + 2));
        if (tables.size() == 2)
            for (u32 s = 0; s < 8 && tables[1] + s < p.size(); ++s) {
                boss_gauge.push_back(rom_byte(p, tables[0] + s));
                boss_gauge_hard.push_back(rom_byte(p, tables[1] + s));
            }
    }
    const auto at = [](const std::vector<RomValue> &v, size_t i) { return i < v.size() ? v[i] : RomValue{}; };
    const auto value_of = [](const std::vector<RomValue> &v) { return v.empty() ? 0 : v.front().value; };

    // From the start button.
    if (start_out)
        g.start.push_back({"Title fades out", "A start button pressed: the title goes, and the game begins at its first scene.", 0,
                           start_out, {}, 0});

    for (size_t i = 0; i < scenes.size(); ++i) {
        const SceneInfo &sc = scenes[i];
        std::vector<FlowStep> st;
        const bool card = i < t->intro.size() && (t->intro[i] & 3) == 0 && card_in && card_out;
        const int stage = sc.look >= 0 ? sc.look >> 2 : static_cast<int>(i >> 2);
        const bool boss = (sc.id & 4) != 0;
        const bool last = t->block ? i + 1 == scenes.size() : sc.id == 0x54;
        if (card) {
            FlowStep s{"Stage " + std::to_string(sc.id >> 4) + "'s card",
                       "Where a stage begins, in a game (not in a demo): the stage's title on a picture of its own, "
                       "with a sound. It fades in, stays, and fades out; a button cuts it short.",
                       card_in, card_out, {}, hold.value};
            s.values.push_back(flow_value("frames it stays", {hold}, "Every stage's card: how long it stays once it has faded in.", 1, 0x7fff));
            s.values.push_back(sound_value("its sound", card_sound, "Every stage's card asks for it as it comes."));
            st.push_back(std::move(s));
        }
        {
            FlowStep s{"Fades in", "The scene's picture from black; its music begins.", scene_in, 0, {}, 0};
            s.values.push_back(sound_value("music", scene_sound, "Every scene asks for it as it's set up."));
            st.push_back(std::move(s));
        }
        {
            FlowStep s{"Play", "Till the enemy gauge is empty: its enemies come as the scene's enemy script sends them.", 0, 0, {}, -1};
            s.values.push_back(flow_value("enemies to beat", {sc.gauge}, "This scene's enemy gauge (0: it ends at once)."));
            st.push_back(std::move(s));
        }
        if (boss && !boss_music.empty()) {
            const size_t m = sc.id <= 0x24 ? 0 : sc.id < 0x44 ? 1 : sc.id == 0x44 ? 2 : 0;
            FlowStep s{"Boss",
                       "The gauge empty, the stage's boss comes with its music and a gauge of its own, by the stage: "
                       "beat that many of its parts.",
                       0, 0, {}, -1};
            s.values.push_back(flow_value("its gauge", {at(boss_gauge, static_cast<size_t>(stage))},
                                          "The boss gauge of stage " + std::to_string(stage + 1) + " (and of every scene that has its place)."));
            s.values.push_back(flow_value("at the top level", {at(boss_gauge_hard, static_cast<size_t>(stage))},
                                          "... when the difficulty level is at its top (3c, where Very hard begins: a long "
                                          "game gets there on any setting)."));
            s.values.push_back(sound_value("music", boss_music[m],
                                           m == 0   ? "Stages 1, 2 and 5's bosses (stages up to 2, and past 4)."
                                           : m == 1 ? "Stage 3's boss."
                                                    : "Stage 4's boss."));
            st.push_back(std::move(s));
        }
        if (boss && !last) {
            const int d = value_of(boss_cheer);
            FlowStep s{"Cheer",
                       "The boss beaten: a sound, and the players cheer (" + std::to_string(boss_pictures) +
                           " pictures); the scene ends as they're done, with no walk off.",
                       0, 0, {}, boss_pictures * d};
            s.values.push_back(sound_value("sound", beaten_sound, "As a boss is beaten (but 5-4's)."));
            s.values.push_back(flow_value("frames a picture", boss_cheer,
                                          "Each picture of the cheer, both players' (player 2's code sets it twice: both are changed).", 1, 255));
            st.push_back(std::move(s));
        } else {
            const std::vector<RomValue> &delay = last ? cheer_last : cheer;
            const int d = value_of(delay);
            FlowStep s{"Cheer",
                       std::string(last ? "The last boss beaten" : "The gauge empty") + ": what's left of the enemies goes, two sounds, "
                           "and the players cheer (" + std::to_string(cheer_pictures) + " pictures).",
                       0, 0, {}, cheer_pictures * d};
            s.values.push_back(sound_value("sound", at(clear_sounds, 0), "As every scene ends (5-4 too)."));
            s.values.push_back(sound_value("then", at(clear_sounds, 1), "... and with it."));
            s.values.push_back(flow_value("frames a picture", delay,
                                          last ? "Each picture of the cheer in 5-4, both players'."
                                               : "Each picture of the cheer, both players' (every scene but 5-4).",
                                          1, 255));
            st.push_back(std::move(s));
            st.push_back({"Walk off", "They walk off the picture along a path of the scene's; the scene ends as they're out.",
                          0, 0, {}, -1});
        }
        st.push_back({last ? "Fades out, the end of the game" : "Fades out", last ? "Then the end of the game." : "Then the next scene.", 0,
                      scene_out, {}, 0});
        g.scenes.push_back(std::move(st));
    }

    // With the players out.
    if (const auto e = find(p, kEntry)) {
        RomValue time;
        std::vector<RomValue> idle;
        for (u32 a = static_cast<u32>(*e); a + 6 <= *e + 0x200 && u64{a} + 6 <= p.size(); a += 2) {
            if (word_at(p, a) != 0x1d7c || p[a + 2] != 0) continue;
            if (word_at(p, a + 4) == 0x000d && !time) time = rom_byte(p, a + 3);
            if (word_at(p, a + 4) == 0x0010) idle.push_back(rom_byte(p, a + 3));
        }
        FlowStep s{"Name entry",
                   "A player out of the game whose score beats the table's last gives it a name, at the top where the "
                   "score was, while the game goes on: left and right go through the letters (A-Z . ! back and a space), a "
                   "button takes one, start ends it. Its clock goes down 1 a 64 frames, and 8 times faster once "
                   "nothing has been touched for a while; at 0 it ends as it is.",
                   0, 0, {}, -1};
        FlowValue clock = flow_value("its clock", {time}, "What the clock begins at (in BCD: 60 is 60).", 0, 0x99);
        clock.hex = true;
        s.values.push_back(std::move(clock));
        s.values.push_back(flow_value("till it hurries", idle, "Clock counts with nothing touched before it goes 8 times faster.", 1, 255));
        g.over.push_back(std::move(s));
    }
    if (const auto o = find(p, kOver, L, L + 0x400)) {
        FlowStep s{"Game over", "No player left: a sound, the picture fades out, and the attract mode begins again.", 0,
                   first_fade(calls, static_cast<u32>(*o), static_cast<u32>(*o + 0x80), false), {}, 0};
        s.values.push_back(sound_value("sound", sound_word(p, static_cast<u32>(*o)), "As the game ends with no player left."));
        g.over.push_back(std::move(s));
    }

    // After the last scene (1323c): its music, then six pictures one after
    // another, each with a page of text under it; each fades in, stays its
    // frames (move.b #n, $859ed) and fades out. The name entry goes on
    // through them, and the last waits for it to end. No button cuts them.
    if (const auto e = find(p, kEnding, L, L + 0x400)) {
        const u32 E = long_at(p, *e + 10);
        static constexpr std::array<const char *, 6> kNames = {"Treasure cave", "Close-up", "On horseback",
                                                               "Into the sunset", "Staff", "The end"};
        static constexpr std::array<const char *, 6> kAbout = {
            "The players walk in the treasure cave (a picture for one player each, or both), with the first page of text.",
            "Player 1 with the treasure, or both shaking hands; the second page.",
            "The brothers on horseback; the third page.",
            "They ride off: the picture scrolls under them (its layers at 1 and 2 pixels a frame); the fourth page.",
            "The staff over the setting sun.",
            "THE END; it waits for a name entry still going, then fades out and the attract mode begins."};
        std::vector<FlowStep> pics;
        u32 first_hold = 0;
        for (u32 a = E; a + 8 <= E + 0x1000 && u64{a} + 8 <= p.size(); a += 2) {
            if (word_at(p, a) == 0x13fc && p[a + 2] == 0 && long_at(p, a + 4) == 0x859ed) {
                if (!first_hold) first_hold = a;
                const size_t k = pics.size();
                FlowStep s{k < kNames.size() ? kNames[k] : "Picture " + std::to_string(k + 1), k < kAbout.size() ? kAbout[k] : "",
                           0, 0, {}, p[a + 3]};
                s.values.push_back(flow_value("frames it stays", {rom_byte(p, a + 3)}, "Once it has faded in.", 1, 255));
                pics.push_back(std::move(s));
            } else if (!pics.empty()) {
                const auto c = calls.find(a);
                if (c == calls.end()) continue;
                u32 &slot = c->second ? pics.back().fade_in : pics.back().fade_out;
                if (!slot) slot = a;
            }
            if (word_at(p, a) == 0x4e75 && pics.size() >= 2 && pics.back().fade_in) break;  // its rts
        }
        if (first_hold) {
            const std::vector<RomValue> m = sound_words(p, E, first_hold);
            FlowStep s{"Music", "As the last scene ends: the ending's music; the players still in the game give their "
                                "scores a name (Name entry) as it goes.",
                       0, 0, {}, 0};
            if (!m.empty()) s.values.push_back(sound_value("music", m.front(), "The ending's."));
            g.ending.push_back(std::move(s));
        }
        for (FlowStep &s : pics) g.ending.push_back(std::move(s));
        // 1323c picks the maps of the first three pictures by $80058 (bit 2:
        // two play, bit 0: player 1 in, bit 1: player 2 in) into $859ec, and
        // takes the players in away (player 1: 80820, its crosshair 80880);
        // the play ends, cleared, with its bit 6. The new game is player 1's.
        if (!pics.empty()) {
            g.endings = {
                {"Both players", "A two-player game cleared with both still in.", {{0x80058, 0xb8, 0x47}}},
                {"Player 1 alone", "Player 1's game cleared, or a two-player game with player 2 out.", {{0x80058, 0xb8, 0x41}}},
                {"Player 2 alone", "A two-player game cleared with player 1 out.",
                 {{0x80058, 0xb8, 0x42}, {0x80820, 0, 0}, {0x80880, 0, 0}}},
            };
        }
    }
    return g;
}

HighScores high_scores(std::span<const u8> p) {
    HighScores h;
    const auto init = find(p, kScoreInit);
    if (!init) return h;
    const u32 table = pc_target(p, static_cast<u32>(*init));
    if (table + kScores * kScoreSize > p.size()) return h;
    for (int i = 0; i < kScores; ++i) {
        const u32 a = table + static_cast<u32>(i * kScoreSize);
        HighScore e;
        const u32 bcd = long_at(p, a);
        for (int d = 7; d >= 0; --d) e.score = e.score * 10 + ((bcd >> (4 * d)) & 15) % 10;
        for (int c = 0; c < 3; ++c) e.name += static_cast<char>(p[a + 4 + static_cast<u32>(c)]);
        e.area = p[a + 7];
        h.entries.push_back(std::move(e));
    }
    h.all = kAllArea;
    h.letters = kNameLetters;
    return h;
}

std::optional<ScoreSources> score_sources(std::span<const u8> p) {
    const auto init = find(p, kScoreInit);
    if (!init) return std::nullopt;
    ScoreSources out;
    out.table = pc_target(p, static_cast<u32>(*init));
    if (out.table + ram::kHighScoreBytes > p.size()) return std::nullopt;
    if (const auto hud = find(p, kHudInit)) {
        const u32 digits = pc_target(p, static_cast<u32>(*hud)) + 2 * kHiDigits;
        bool ok = u64{digits} + 16 <= p.size();
        for (u32 d = 0; ok && d < 8; ++d) ok = p[digits + 2 * d + 1] >= '0' && p[digits + 2 * d + 1] <= '9';
        if (ok) out.hi_digits = digits;
    }
    return out;
}

bool score_table_valid(std::span<const u8> t) {
    if (t.size() != ram::kHighScoreBytes) return false;
    u32 before = 0xffffffff;
    for (u32 i = 0; i < kScores; ++i) {
        const std::span<const u8> e = t.subspan(i * kScoreSize, kScoreSize);
        const u32 bcd = static_cast<u32>(e[0]) << 24 | static_cast<u32>(e[1]) << 16 | static_cast<u32>(e[2]) << 8 | e[3];
        for (int d = 0; d < 8; ++d)
            if (((bcd >> (4 * d)) & 15) > 9) return false;
        if (bcd > before) return false;  // (BCD keeps the order)
        before = bcd;
        for (int c = 4; c < 7; ++c)
            if (kNameLetters.find(static_cast<char>(e[static_cast<size_t>(c)])) == std::string_view::npos) return false;
    }
    return true;
}

bool edit_high_scores(std::span<const u8> p, const std::vector<HighScore> &entries, ScriptWrites &out, std::string &error) {
    out = {};
    const auto init = find(p, kScoreInit);
    if (!init) {
        error = "The high score table wasn't found.";
        return false;
    }
    if (entries.size() != kScores) {
        error = "The table has 20 scores.";
        return false;
    }
    const u32 table = pc_target(p, static_cast<u32>(*init));
    std::vector<u8> rom(p.begin(), p.end());
    for (int i = 0; i < kScores; ++i) {
        const HighScore &e = entries[static_cast<size_t>(i)];
        if (e.score > 99999999) {
            error = "A score has 8 digits at most.";
            return false;
        }
        if (e.name.size() > 3 || e.name.find_first_not_of(kNameLetters) != std::string::npos) {
            error = "A name has 3 letters: A-Z, 0-9, . ! - or a space.";
            return false;
        }
        if (e.area < 0 || e.area > 0xff) {
            error = "An area is a scene's (or all).";
            return false;
        }
        const u32 a = table + static_cast<u32>(i * kScoreSize);
        u32 bcd = 0;
        for (u32 n = e.score, d = 0; d < 8; ++d, n /= 10) bcd |= (n % 10) << (4 * d);
        for (int b = 0; b < 4; ++b) rom[a + static_cast<u32>(b)] = static_cast<u8>(bcd >> (24 - 8 * b));
        for (int c = 0; c < 3; ++c)
            rom[a + 4 + static_cast<u32>(c)] = static_cast<u8>(c < static_cast<int>(e.name.size()) ? e.name[static_cast<size_t>(c)] : ' ');
        rom[a + 7] = static_cast<u8>(e.area);
    }
    // The top line's HI score, shown till a game puts its own there: the best.
    if (const auto hud = find(p, kHudInit)) {
        const u32 digits = pc_target(p, static_cast<u32>(*hud)) + 2 * kHiDigits;
        bool ok = u64{digits} + 16 <= p.size();
        for (u32 d = 0; ok && d < 8; ++d) ok = p[digits + 2 * d + 1] >= '0' && p[digits + 2 * d + 1] <= '9';
        for (u32 d = 0, n = entries[0].score; ok && d < 8; ++d, n /= 10) rom[digits + 2 * (7 - d) + 1] = static_cast<u8>('0' + n % 10);
    }
    changes(p, rom, out);
    return true;
}

// ---------------------------------------------------------------------------
// The debug tools the game's code keeps and never runs: a sprite viewer
// (1456) and an animation sandbox (1906), each an endless loop of its own,
// and a line with the difficulty, the scene and the rank (148f0). The
// editor reaches them through stubs in free space, each called by a jsr of
// the play loop that it takes the place of (the stub makes that call
// first). The tools go in when player 1 holds Start, both buttons and up
// (the viewer) or down (the sandbox), and leave to a new one-player game at
// the scene when both Starts are held. The frame routine (980) has a pause
// and a frame step, live but behind a flag that only a button code at the
// power-on DIP screen sets: the patch skips its test. Scene 1-4 has an old
// routine of each frame (c4dc) that nothing calls.
// ---------------------------------------------------------------------------
namespace {

enum DebugId : u8 { kRankLine, kViewer, kSandbox, kPause, kOld14, kDebugTools };

// The editor's block: the magic, the count of patches, its length, then 10
// bytes a patch (where: the 4 bytes it wrote over; those bytes as they were;
// its tool; 0), then the stubs.
constexpr std::array<u8, 6> kDebugMagic = {'T', 'A', 'D', 'D', 'B', 'G'};
constexpr u32 kDebugHead = 12, kDebugPatch = 10;
// RAM the stubs read and set.
constexpr u32 kHeldSystem = 0x80001;  // the Starts held (bit 3 P1, bit 4 P2)
constexpr u32 kHeldP1 = 0x80017;      // player 1's stick and buttons held
constexpr u32 kSceneNow = 0x85c28, kSceneLoad = 0x85c24;  // the scene's place, and the one a tool loads (-1)
constexpr u32 kGameFlags = 0x80058;   // bit 7: a game on (the card shows), bit 0: player 1 in
constexpr u8 kComboUp = 0x31, kComboDown = 0x32;  // B1 + B2 + up / down, of the mask 33

// The rank line's routine: lea $8dec8, a1 (row 27 of the text); move.b $8000c, d0
constexpr std::array<int, 12> kRankRoutine = {0x43, 0xf9, 0x00, 0x08, 0xde, 0xc8, 0x10, 0x39, 0x00, 0x08, 0x00, 0x0c};
// The frame routine's pause: btst #7, $80048; beq.w (none); tst.b $8002d (the credits)
constexpr std::array<int, 18> kPauseTest = {0x08, 0x39, 0x00, 0x07, 0x00, 0x08, 0x00, 0x48, 0x67,
                                            0x00, -1,   -1,   0x4a, 0x39, 0x00, 0x08, 0x00, 0x2d};
// ... and the button code's (at the DIP switch screen): bset #7, $80048;
// move.b #step, $8004b (the frames a step runs)
constexpr std::array<int, 16> kPauseOn = {0x08, 0xf9, 0x00, 0x07, 0x00, 0x08, 0x00, 0x48,
                                          0x13, 0xfc, 0x00, -1,   0x00, 0x08, 0x00, 0x4b};
constexpr u32 kStepFrames = 0x8004b;
// A tool's start: jsr clear (every object); move.b #1, $86c5a (fade out)
constexpr std::array<int, 14> kToolStart = {0x4e, 0xb9, -1, -1, -1, -1, 0x13, 0xfc, 0x00, 0x01, 0x00, 0x08, 0x6c, 0x5a};
// Scene 1-4's routine: jsr routine; rts, then the old one: lea $822c0, a0; moveq #$f, d7
constexpr std::array<int, 16> kOld14Call = {0x4e, 0xb9, -1, -1, -1, -1, 0x4e, 0x75,
                                        0x41, 0xf9, 0x00, 0x08, 0x22, 0xc0, 0x7e, 0x0f};

struct DebugPatch {
    u32 at = 0, was = 0;
    u8 tool = 0;
    int stub = -1;  // where its stub is in the block's code (-1: `now` as it is)
    u32 now = 0;
};
struct DebugBlock {
    u32 block = 0, end = 0;
    std::vector<DebugPatch> patches;
};

std::optional<DebugBlock> debug_block(std::span<const u8> p) {
    const auto m = std::search(p.begin(), p.end(), kDebugMagic.begin(), kDebugMagic.end());
    if (m == p.end()) return std::nullopt;
    DebugBlock b;
    b.block = static_cast<u32>(m - p.begin());
    if (b.block & 1 || u64{b.block} + kDebugHead > p.size()) return std::nullopt;
    const u16 n = word_at(p, b.block + 6);
    b.end = b.block + long_at(p, b.block + 8);
    if (b.end > p.size() || b.block + kDebugHead + kDebugPatch * n > b.end) return std::nullopt;
    for (u16 i = 0; i < n; ++i) {
        const u32 e = b.block + kDebugHead + kDebugPatch * i;
        DebugPatch d;
        d.at = long_at(p, e);
        d.was = long_at(p, e + 4);
        d.tool = p[e + 8];
        if (u64{d.at} + 4 > p.size() || d.tool >= kDebugTools) return std::nullopt;
        b.patches.push_back(d);
    }
    return b;
}

// The places the patches need, in the program as the game has it.
struct DebugPlaces {
    u32 frame = 0, input = 0;                             // the routines of a frame and of the controls
    u32 rank_call = 0, viewer_call = 0, sandbox_call = 0;  // jsr's of the play loop the stubs go in for
    u32 rank = 0;                                          // the rank line
    u32 viewer = 0, viewer_loop = 0, sandbox = 0, sandbox_loop = 0;  // the tools, their loops (jsr frame)
    u32 clear = 0, player1 = 0, start = 0, stack = 0;      // what a new game at the scene needs
    u32 pause = 0;                                         // its test of the flag (btst; beq.w)
    u8 step = 8;                                           // the frames a step runs, at first
    u32 old14_call = 0, old14 = 0;
    bool has(int tool) const {
        const bool game = clear && player1 && start && stack;
        switch (tool) {
        case kRankLine: return rank_call && rank;
        case kViewer: return viewer_call && viewer && viewer_loop && game;
        case kSandbox: return sandbox_call && sandbox && sandbox_loop && game;
        case kPause: return pause;
        case kOld14: return old14_call && old14;
        default: return false;
        }
    }
};

void put_long(std::vector<int> &v, u32 x) {
    for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<int>((x >> s) & 0xff));
}

DebugPlaces debug_places(std::span<const u8> p) {
    DebugPlaces d;
    const auto jsr_at = [&](u32 a) { return a + 6 <= p.size() && word_at(p, a) == 0x4eb9; };
    // The play loop: from its head (jsr frame; jsr; jsr controls; ...) to
    // the end (jsr; the play's end ...; bne.w head).
    if (const auto end = find(p, kPlayEnd); end && *end >= 6 && *end + 0x18 <= p.size() && word_at(p, *end + 0x16) == 0x6600) {
        const u32 L = static_cast<u32>(*end), head = pc_target(p, L + 0x16);
        if (head < L && L - head < 0x100 && jsr_at(head) && jsr_at(head + 6) && jsr_at(head + 12) && jsr_at(head + 0x22) &&
            jsr_at(L - 6)) {
            d.frame = long_at(p, head + 2);
            d.input = long_at(p, head + 14);
            d.viewer_call = head + 6;
            d.sandbox_call = head + 0x22;
            d.rank_call = L - 6;
        }
    }
    if (const auto r = find(p, kRankRoutine)) d.rank = static_cast<u32>(*r);
    // Each tool's loop: jsr frame; jsr controls; then the viewer's jsr text;
    // bsr.w, the sandbox's btst #3, $80000 (P1 Start). The tool starts
    // 70 / 8c bytes before.
    const auto tool = [&](bool sandbox, u32 &entry, u32 &loop) {
        if (!d.frame || !d.input) return;
        std::vector<int> pat = {0x4e, 0xb9};
        put_long(pat, d.frame);
        pat.insert(pat.end(), {0x4e, 0xb9});
        put_long(pat, d.input);
        if (sandbox) pat.insert(pat.end(), {0x08, 0x39, 0x00, 0x03, 0x00, 0x08, 0x00, 0x00});
        else pat.insert(pat.end(), {0x4e, 0xb9, -1, -1, -1, -1, 0x61, 0x00});
        const u32 back = sandbox ? 0x8c : 0x70;
        for (auto m = find(p, pat); m; m = find(p, pat, *m + 2))
            if (*m >= back && find(p, kToolStart, *m - back, *m - back + kToolStart.size())) {
                entry = static_cast<u32>(*m - back);
                loop = static_cast<u32>(*m);
                return;
            }
    };
    tool(false, d.viewer, d.viewer_loop);
    tool(true, d.sandbox, d.sandbox_loop);
    // A new game at the scene: clear every object; put player 1 in (jsr
    // clear; jsr player 1; move.l #0, $85be4: the score); its start (the
    // attract mode's way out); the stack as at power on.
    if (d.viewer || d.sandbox) {
        d.clear = long_at(p, (d.viewer ? d.viewer : d.sandbox) + 2);
        std::vector<int> pat = {0x4e, 0xb9};
        put_long(pat, d.clear);
        pat.insert(pat.end(), {0x4e, 0xb9, -1, -1, -1, -1, 0x23, 0xfc, 0, 0, 0, 0, 0x00, 0x08, 0x5b, 0xe4});
        if (const auto m = find(p, pat)) d.player1 = long_at(p, *m + 8);
    }
    if (const auto out = find(p, kFlowOut)) d.start = long_at(p, *out + 10);
    if (p.size() >= 4 && !(long_at(p, 0) & 1) && long_at(p, 0) > 0x80000) d.stack = long_at(p, 0);
    if (const auto m = find(p, kPauseTest)) d.pause = static_cast<u32>(*m);
    if (const auto m = find(p, kPauseOn); m && p[*m + 11]) d.step = p[*m + 11];
    if (const auto m = find(p, kOld14Call)) {
        d.old14_call = static_cast<u32>(*m);
        d.old14 = d.old14_call + 8;
    }
    return d;
}

// The program without the editor's patches (and the block, if any).
std::vector<u8> without_debug(std::span<const u8> p, std::array<bool, kDebugTools> *on = nullptr) {
    std::vector<u8> rom(p.begin(), p.end());
    if (const std::optional<DebugBlock> b = debug_block(p)) {
        for (const DebugPatch &d : b->patches) {
            for (int i = 0; i < 4; ++i) rom[d.at + static_cast<u32>(i)] = static_cast<u8>(d.was >> (24 - 8 * i));
            if (on) (*on)[d.tool] = true;
        }
        std::fill(rom.begin() + b->block, rom.begin() + b->end, u8{0xff});
    }
    return rom;
}

}  // namespace

std::vector<u8> without_debug_tools(std::span<const u8> p, std::vector<bool> &on) {
    std::array<bool, kDebugTools> tools{};
    std::vector<u8> rom = without_debug(p, &tools);
    on.assign(tools.begin(), tools.end());
    return rom;
}

std::vector<DebugTool> debug_tools(std::span<const u8> p) {
    std::array<bool, kDebugTools> on{};
    const std::vector<u8> rom = without_debug(p, &on);
    const DebugPlaces d = debug_places(without_players(rom));
    if (!d.has(kRankLine) && !d.has(kViewer) && !d.has(kSandbox) && !d.has(kPause) && !d.has(kOld14)) return {};
    std::vector<DebugTool> t(kDebugTools);
    t[kRankLine].name = "Rank line";
    t[kRankLine].about =
        "A line at the bottom of the screen in play: the difficulty, the scene, how many times a player came back, the "
        "frames to the next step of difficulty, the seconds a step of rank takes, and the rank. The game has the routine "
        "and never calls it.";
    t[kViewer].name = "Sprite viewer";
    t[kViewer].about =
        "The game's own sprite viewer, never reached: the scene's background, a sprite frame by its number (player 1) "
        "and an animation (player 2), with their pieces and numbers on the text layer. It loads the scene being played. "
        "Leaving starts a new one-player game at that scene, with no score.";
    t[kViewer].controls = {{"P1 Start + B1 + B2 + Up, held in play", "Go in"},
                           {"P1 B1 / B2", "Frame +1 / -1 (0-8ff, 1000-12ff)"},
                           {"P1 B1 + B2", "Frame 0 again, where it began"},
                           {"P1 stick", "Moves the frame"},
                           {"P1 Start", "The frame's colour +1"},
                           {"P2 B1 / B2", "Animation +1 / -1 (0-2ba)"},
                           {"P2 B3", "Its speed +1"},
                           {"P2 B1 + B2", "Animation 0 again, where it began"},
                           {"P2 stick", "Moves the animation"},
                           {"P2 Start", "The animation's colour +1"},
                           {"P1 Start + P2 Start, held", "Leave: a new one-player game at the scene"}};
    t[kViewer].enter = {"start1", "p1_b1", "p1_b2", "p1_up"};
    t[kViewer].leave = {"start1", "start2"};
    t[kSandbox].name = "Animation sandbox";
    t[kSandbox].about =
        "The game's own sandbox, never reached: the scene with player 1 playing and the scene's own moving parts, but "
        "none of its enemies. Player 2 puts animations in the enemies' places and changes the one picked, which "
        "flashes. Leaving starts a new one-player game at that scene, with no score.";
    t[kSandbox].controls = {{"P1 Start + B1 + B2 + Down, held in play", "Go in"},
                            {"P2 Start", "A new animation, picked"},
                            {"P1 Start", "Picks the next (the scene's own objects too)"},
                            {"P2 B1 / B2", "The picked one's animation +1 / -1"},
                            {"P2 B3", "Its speed +1"},
                            {"P2 B1 + B2", "Puts it back as it began"},
                            {"P2 stick", "Moves it"},
                            {"P1 B1", "Behind the foreground, or in front"},
                            {"P1 B2 / B3", "Its y offset +1 / -1"},
                            {"P1 stick, B1-B3", "Player 1 plays too"},
                            {"P1 Start + P2 Start, held", "Leave: a new one-player game at the scene"}};
    t[kSandbox].enter = {"start1", "p1_b1", "p1_b2", "p1_down"};
    t[kSandbox].leave = {"start1", "start2"};
    t[kPause].name = "Pause and frame step";
    t[kPause].about =
        "Live code of the routine every frame waits in, behind a flag that only a button code sets: hold a button at "
        "power on, then at the DIP switch screen P1 Up, Down, Right, Left, B1, B2, B1, B1 + B2. The patch skips the "
        "flag. It works while there are no credits. Its Starts get in the way of the viewer's and the sandbox's.";
    t[kPause].controls = {{"P1 Start", "Pause, or go on"},
                          {"P2 Start", "Runs a step of frames (8 at first), then pauses"},
                          {"P1 B1 / B2, held while paused", "A step's frames +1 / -1"}};
    t[kOld14].name = "Scene 1-4's old routine";
    t[kOld14].about =
        "A routine of each frame for scene 1-4 that nothing calls, from an earlier version of the scene: it breaks "
        "three of its objects, which drop pieces. The scene as it is has one of them, the tall bush, which falls at "
        "once. The patch runs it, then the scene's own routine, so the rest plays as it does.";
    for (int i = 0; i < kDebugTools; ++i) {
        t[static_cast<size_t>(i)].found = d.has(i);
        t[static_cast<size_t>(i)].on = on[static_cast<size_t>(i)];
    }
    return t;
}

bool set_debug_tools(std::span<const u8> p, const std::vector<bool> &want, u32 free_from, ScriptWrites &out,
                     std::string &error) {
    out = {};
    // The places as the program has them; a hook calls what the call calls
    // now, which with four or six players is their code for it.
    std::vector<u8> rom = without_debug(p);
    const DebugPlaces d = debug_places(without_players(rom));
    std::vector<u8> code;
    const auto w16 = [&](u32 v) {
        code.push_back(static_cast<u8>(v >> 8));
        code.push_back(static_cast<u8>(v));
    };
    const auto w32 = [&](u32 v) {
        w16(v >> 16);
        w16(v & 0xffff);
    };
    std::vector<DebugPatch> patches;
    // A jsr of the game's that calls a stub instead (which makes that call).
    const auto hook = [&](u32 call, u8 tool) {
        DebugPatch h;
        h.at = call + 2;
        h.was = long_at(rom, h.at);
        h.tool = tool;
        h.stub = static_cast<int>(code.size());
        patches.push_back(h);
        return h.was;
    };
    // In play: the call it goes in for; then, the combo held, the tool at
    // the scene being played.
    //   jsr call; btst #3, $80001; beq.b out; move.b $80017, d0; andi.b #$33, d0;
    //   cmpi.b #combo, d0; bne.b out; move.b $85c28, d0; subq.b #1, d0;
    //   move.b d0, $85c24; clr.b $80058; jmp tool; out: rts
    const auto go_in = [&](u32 call, u8 tool, u8 combo, u32 entry) {
        const u32 was = hook(call, tool);
        w16(0x4eb9), w32(was);
        w16(0x0839), w16(3), w32(kHeldSystem);
        w16(0x672a);
        w16(0x1039), w32(kHeldP1);
        w16(0x0200), w16(0x33);
        w16(0x0c00), w16(combo);
        w16(0x661a);
        w16(0x1039), w32(kSceneNow);
        w16(0x5300);
        w16(0x13c0), w32(kSceneLoad);
        w16(0x4239), w32(kGameFlags);
        w16(0x4ef9), w32(entry);
        w16(0x4e75);
    };
    // In the tool's loop: its frame; then, both Starts held, a new
    // one-player game at the scene.
    //   jsr frame; move.b $80001, d0; andi.b #$18, d0; cmpi.b #$18, d0; beq.b on;
    //   rts; on: lea stack, a7; move.b #$81, $80058; jsr clear; jsr player 1; jmp start
    const auto leave = [&](u32 loop, u8 tool) {
        const u32 was = hook(loop, tool);
        w16(0x4eb9), w32(was);
        w16(0x1039), w32(kHeldSystem);
        w16(0x0200), w16(0x18);
        w16(0x0c00), w16(0x18);
        w16(0x6702);
        w16(0x4e75);
        w16(0x4ff9), w32(d.stack);
        w16(0x13fc), w16(0x81), w32(kGameFlags);
        w16(0x4eb9), w32(d.clear);
        w16(0x4eb9), w32(d.player1);
        w16(0x4ef9), w32(d.start);
    };
    for (int i = 0; i < kDebugTools; ++i) {
        if (static_cast<size_t>(i) >= want.size() || !want[static_cast<size_t>(i)]) continue;
        if (!d.has(i)) {
            error = "That tool isn't in this program.";
            return false;
        }
        const u8 tool = static_cast<u8>(i);
        switch (i) {
        case kRankLine: {  // jsr call; jmp rank line
            const u32 was = hook(d.rank_call, tool);
            w16(0x4eb9), w32(was);
            w16(0x4ef9), w32(d.rank);
            break;
        }
        case kViewer:
            go_in(d.viewer_call, tool, kComboUp, d.viewer);
            leave(d.viewer_loop, tool);
            break;
        case kSandbox:
            go_in(d.sandbox_call, tool, kComboDown, d.sandbox);
            leave(d.sandbox_loop, tool);
            break;
        case kPause: {
            // The flag's test (btst; beq.w) as: nop; jsr stub; nop; nop. The
            // stub sets the frames a step runs, as the button code does,
            // while they're 0:
            //   tst.b $8004b; bne.b out; move.b #step, $8004b; out: rts
            for (u32 i = 0; i < 3; ++i) {
                DebugPatch h;
                h.at = d.pause + 4 * i;
                h.was = long_at(rom, h.at);
                h.tool = tool;
                h.now = i == 0 ? 0x4e714eb9 : 0x4e714e71;
                if (i == 1) h.stub = static_cast<int>(code.size());
                patches.push_back(h);
            }
            w16(0x4a39), w32(kStepFrames);
            w16(0x6608);
            w16(0x13fc), w16(d.step), w32(kStepFrames);
            w16(0x4e75);
            break;
        }
        case kOld14: {  // jsr old routine; jmp the scene's
            const u32 now = long_at(rom, d.old14_call + 2);
            DebugPatch h;
            h.at = d.old14_call + 2;
            h.was = now;
            h.tool = tool;
            h.stub = static_cast<int>(code.size());
            patches.push_back(h);
            w16(0x4eb9), w32(d.old14);
            w16(0x4ef9), w32(now);
            break;
        }
        }
    }
    if (!patches.empty()) {
        const u32 size = kDebugHead + kDebugPatch * static_cast<u32>(patches.size()) + static_cast<u32>(code.size());
        const std::optional<u32> block = free_from ? free_place(rom, free_from, size) : std::nullopt;
        if (!block) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        const auto put = [&](u32 at, u32 v, int bytes) {
            for (int i = 0; i < bytes; ++i) rom[at + static_cast<u32>(i)] = static_cast<u8>(v >> (8 * (bytes - 1 - i)));
        };
        std::copy(kDebugMagic.begin(), kDebugMagic.end(), rom.begin() + *block);
        put(*block + 6, static_cast<u32>(patches.size()), 2);
        put(*block + 8, size, 4);
        const u32 stubs = *block + kDebugHead + kDebugPatch * static_cast<u32>(patches.size());
        std::copy(code.begin(), code.end(), rom.begin() + stubs);
        for (size_t i = 0; i < patches.size(); ++i) {
            const DebugPatch &h = patches[i];
            const u32 e = *block + kDebugHead + kDebugPatch * static_cast<u32>(i);
            put(e, h.at, 4);
            put(e + 4, h.was, 4);
            put(e + 8, static_cast<u32>(h.tool) << 8, 2);
            put(h.at, h.stub >= 0 ? stubs + static_cast<u32>(h.stub) : h.now, 4);
        }
    }
    changes(p, rom, out);
    return true;
}

// ---------------------------------------------------------------------------
// The bonus can (type 38): after a scene's setup, 158ae puts one in, from a
// record of the game's table (8 bytes a scene: type, attribute, colour, x,
// y, depth, the first reward, the later one). Gunshots kick it up; every
// seventh, 159ee gives a reward from the table at 15a1c, by the record's
// first reward the first time and its later one after. The editor puts a
// scene's other cans in a block of its own, which the call goes through.
// ---------------------------------------------------------------------------
namespace {

// The placer: jsr slot (a free enemy slot in a1); bne.w out; the scene's
// place (move.b $85c28, d0, or the scene block's jsr look); andi.w #$ff, d0;
// lsl.w #3, d0; lea records, a0; lea (a0,d0.w), a0; then its body, from a0:
// move.b (a0)+, 0(a1); move.b (a0)+, 6(a1)
constexpr std::array<int, 40> kCanPlacer = {0x4e, 0xb9, -1,   -1,   -1,   -1,   0x66, 0x00, -1,   -1,
                                            -1,   -1,   -1,   -1,   -1,   -1,   0x02, 0x40, 0x00, 0xff,
                                            0xe7, 0x48, 0x41, 0xf9, -1,   -1,   -1,   -1,   0x41, 0xf0,
                                            0x00, 0x00, 0x13, 0x58, 0x00, 0x00, 0x13, 0x58, 0x00, 0x06};
constexpr u32 kCanRecords = 24, kCanBody = 32;
// The reward's call (159ee): ... move.b 1(a1), d3 (the later one); lsl.w #2, d3;
// lea table, a3; movea.l (a3,d3.w), a3; jsr (a3)
constexpr std::array<int, 18> kCanRewards = {0x16, 0x29, 0x00, 0x01, 0xe5, 0x4b, 0x47, 0xf9, -1,
                                             -1,   -1,   -1,   0x26, 0x73, 0x30, 0x00, 0x4e, 0x93};
constexpr std::array<u8, 6> kCanMagic = {'T', 'A', 'D', 'C', 'A', 'N'};
// The block: the magic, the count of lists (a word), its length (a long),
// the code, a long a list (0: none), the lists: 8 bytes a can, 00 00 last.
constexpr u32 kCanHead = 12, kCanCode = 68;
constexpr int kMostCans = 8;

struct CanPlaces {
    u32 placer = 0, records = 0, body = 0, slot = 0;
    u32 call = 0;        // the jsr to the placer (or to the block)
    u32 rewards = 0;
    u32 block = 0, block_end = 0;
    int lists = 0;
};

CanPlaces can_places(std::span<const u8> p) {
    CanPlaces c;
    const auto m = find(p, kCanPlacer);
    if (!m) return c;
    c.placer = static_cast<u32>(*m);
    c.slot = long_at(p, c.placer + 2);
    c.records = long_at(p, c.placer + kCanRecords);
    c.body = c.placer + kCanBody;
    if (const auto r = find(p, kCanRewards)) c.rewards = long_at(p, *r + 8);
    const auto b = std::search(p.begin(), p.end(), kCanMagic.begin(), kCanMagic.end());
    if (b != p.end() && !((b - p.begin()) & 1)) {
        const u32 at = static_cast<u32>(b - p.begin()), end = at + long_at(p, at + 8);
        const int lists = word_at(p, at + 6);
        if (end <= p.size() && at + kCanHead + kCanCode + 4u * static_cast<u32>(lists) <= end &&
            long_at(p, at + kCanHead + 2) == c.placer) {
            c.block = at;
            c.block_end = end;
            c.lists = lists;
        }
    }
    const u32 to = c.block ? c.block + kCanHead : c.placer;
    for (u32 a = 0; u64{a} + 6 <= p.size(); a += 2)
        if (word_at(p, a) == 0x4eb9 && long_at(p, a + 2) == to && !(c.block && a >= c.block && a < c.block_end)) {
            c.call = a;
            break;
        }
    return c;
}

// A reward's routine: move.b #item, d0; moveq #0, d1 (or move.l #points,
// d1); move.l #animation, d2; bra
std::optional<BonusReward> can_reward(std::span<const u8> p, u32 at) {
    if (u64{at} + 4 > p.size() || word_at(p, at) != 0x103c) return std::nullopt;
    BonusReward r;
    r.item = p[at + 3];
    r.routine = at;
    r.item_rom = rom_byte(p, at + 3);
    u32 a = at + 4, points = 0;
    if (word_at(p, a) == 0x7200) {
        a += 2;
    } else if (word_at(p, a) == 0x223c) {
        points = long_at(p, a + 2);
        r.points_rom = {a + 2, 4, static_cast<int>(points)};
        a += 6;
    } else {
        return std::nullopt;
    }
    if (word_at(p, a) != 0x243c) return std::nullopt;
    // The points as the score has them: a digit a nibble.
    for (int s = 28; s >= 0; s -= 4) r.points = r.points * 10 + static_cast<int>((points >> s) & 15);
    // Picked up (150f6, by the item at 1514e): 1 and 2 a gun (+54 of the
    // player's slot) for 24 more counts of +5e (each 32 frames, at 15e66),
    // 3 a dynamite (+4d, up to 99), 4 a life (+4c); the points go to the
    // score first (14f5e).
    static constexpr const char *kWhat[] = {"", "gun 1 for a while", "gun 2 for a while", "a dynamite",
                                             "a life", "nothing", "points"};
    if (r.item < 7) r.what = kWhat[r.item];
    const u32 list = long_at(p, a + 2);
    for (u32 l = list; u64{l} + 2 <= p.size() && r.frames.size() < 16; l += 2) {
        const u16 w = word_at(p, l);
        if (w == 0 || (w & 0x8000)) break;
        r.frames.push_back(w);
    }
    return r;
}

// The program without the editor's block (the call back to the placer).
std::vector<u8> without_cans(std::span<const u8> p, const CanPlaces &c) {
    std::vector<u8> rom(p.begin(), p.end());
    if (!c.block) return rom;
    std::fill(rom.begin() + c.block, rom.begin() + c.block_end, u8{0xff});
    if (c.call)
        for (int i = 0; i < 4; ++i) rom[c.call + 2 + static_cast<u32>(i)] = static_cast<u8>(c.placer >> (24 - 8 * i));
    return rom;
}

}  // namespace

std::vector<BonusReward> object_drops(std::span<const u8> p) {
    // 5ecc: move.w (a1)+, d3; move.l $1c(a0), d0; movem.l d0-d7/a0-a6, -(a7);
    // move.w $46(a0), d0; add.w d0, $1c(a0); lsl.w #2, d3; lea table, a3;
    // movea.l (a3,d3.w), a3; jsr (a3)
    static constexpr std::array<int, 28> kDrop = {0x36, 0x19, 0x20, 0x28, 0x00, 0x1c, 0x48, 0xe7, 0xff, 0xfe,
                                                  0x30, 0x28, 0x00, 0x46, 0xd1, 0x68, 0x00, 0x1c, 0xe5, 0x4b,
                                                  0x47, 0xf9, -1,   -1,   -1,   -1,   0x26, 0x73};
    std::vector<BonusReward> out;
    const auto at = find(p, kDrop);
    if (!at) return out;
    for (u32 a = long_at(p, *at + 22); u64{a} + 4 <= p.size() && out.size() < 64; a += 4) {
        const std::optional<BonusReward> r = can_reward(p, long_at(p, a));
        if (!r) break;
        out.push_back(*r);
    }
    return out;
}

BonusCans bonus_cans(std::span<const u8> p) {
    BonusCans out;
    const CanPlaces c = can_places(p);
    const std::optional<SceneTables> t = scene_tables(p);
    if (!c.placer || !c.call || !c.rewards || !t) return out;
    out.most = kMostCans;
    for (u32 a = c.rewards; u64{a} + 4 <= p.size() && out.rewards.size() < 64; a += 4) {
        const std::optional<BonusReward> r = can_reward(p, long_at(p, a));
        if (!r) break;
        out.rewards.push_back(*r);
    }
    // The can's animation: move.l #list, $14(a1) in the body.
    for (u32 a = c.body; u64{a} + 8 <= p.size() && a < c.body + 0x80; a += 2)
        if (word_at(p, a) == 0x237c && word_at(p, a + 6) == 0x0014) {
            for (u32 l = long_at(p, a + 2); u64{l} + 2 <= p.size() && out.frames.size() < 16; l += 2) {
                const u16 w = word_at(p, l);
                if (w == 0 || (w & 0x8000)) break;
                out.frames.push_back(w);
            }
            break;
        }
    // Each scene's: its record (by the scene its tables have it as), then
    // the block's list.
    int lists = 0;
    for (const u8 l : t->look) lists = std::max(lists, l + 1);
    out.own.assign(t->count, false);
    std::vector<int> scene_of(static_cast<size_t>(lists), -1);
    for (size_t i = 0; i < t->count; ++i)
        if (scene_of[t->look[i]] < 0) {
            scene_of[t->look[i]] = static_cast<int>(i);
            out.own[i] = true;
        }
    const auto can = [&](int scene, u32 r) {
        BonusCan k;
        k.scene = scene;
        k.attr = (p[r + 1] << 8) | p[r + 2];
        k.x = p[r + 3];
        k.y = p[r + 4];
        k.depth = p[r + 5];
        k.first = p[r + 6];
        k.later = p[r + 7];
        out.cans.push_back(k);
    };
    for (int l = 0; l < lists; ++l) {
        const int scene = scene_of[static_cast<size_t>(l)];
        if (scene < 0) continue;
        const u32 r = c.records + 8 * static_cast<u32>(l);
        if (u64{r} + 8 > p.size()) break;
        if (p[r]) {
            if (!out.type) out.type = p[r];
            can(scene, r);
        }
        if (l < c.lists)
            if (u32 a = long_at(p, c.block + kCanHead + kCanCode + 4 * static_cast<u32>(l)); a)
                for (; a + 8 <= c.block_end && p[a]; a += 8) can(scene, a);
    }
    if (!out.type) out.type = 0x38;
    out.found = !out.rewards.empty();
    return out;
}

bool set_bonus_cans(std::span<const u8> p, const std::vector<BonusCan> &cans, u32 free_from, ScriptWrites &out,
                    std::string &error) {
    out = {};
    const BonusCans now = bonus_cans(p);
    const CanPlaces c = can_places(p);
    const std::optional<SceneTables> t = scene_tables(p);
    if (!now.found || !t) {
        error = "The game's bonus cans weren't found.";
        return false;
    }
    int lists = 0;
    for (const u8 l : t->look) lists = std::max(lists, l + 1);
    std::vector<std::vector<const BonusCan *>> by(static_cast<size_t>(lists));
    for (const BonusCan &k : cans) {
        if (k.scene < 0 || k.scene >= static_cast<int>(t->count)) {
            error = "A can is in no scene.";
            return false;
        }
        if (k.first < 0 || k.later < 0 || k.first >= static_cast<int>(now.rewards.size()) ||
            k.later >= static_cast<int>(now.rewards.size())) {
            error = "A can's reward isn't one of the game's.";
            return false;
        }
        std::vector<const BonusCan *> &l = by[t->look[static_cast<size_t>(k.scene)]];
        if (static_cast<int>(l.size()) >= kMostCans) {
            error = "A scene can have " + std::to_string(kMostCans) + " cans at most.";
            return false;
        }
        l.push_back(&k);
    }
    std::vector<u8> rom = without_cans(p, c);
    const auto record = [&](std::vector<u8> &v, size_t at, const BonusCan &k) {
        const u8 r[8] = {static_cast<u8>(now.type), static_cast<u8>(k.attr >> 8), static_cast<u8>(k.attr),
                         static_cast<u8>(std::clamp(k.x, 0, 255)), static_cast<u8>(std::clamp(k.y, 0, 255)),
                         static_cast<u8>(std::clamp(k.depth, 0, 255)), static_cast<u8>(k.first), static_cast<u8>(k.later)};
        std::copy(r, r + 8, v.begin() + static_cast<std::ptrdiff_t>(at));
    };
    // A scene's first can goes in its record of the game's table if that
    // has a can (or had this one: its type alone was taken out), the rest
    // in the block. None: the record's type alone goes, the rest stays.
    bool extra = false;
    std::vector<size_t> skip(static_cast<size_t>(lists), 0);  // the cans of each list the record has
    for (int l = 0; l < lists; ++l) {
        const size_t r = c.records + 8 * static_cast<size_t>(l);
        const std::vector<const BonusCan *> &list = by[static_cast<size_t>(l)];
        if (list.empty()) {
            rom[r] = 0;
            continue;
        }
        std::vector<u8> mine(8);
        record(mine, 0, *list.front());
        if (rom[r] || std::equal(mine.begin() + 1, mine.end(), rom.begin() + static_cast<std::ptrdiff_t>(r) + 1)) {
            std::copy(mine.begin(), mine.end(), rom.begin() + static_cast<std::ptrdiff_t>(r));
            skip[static_cast<size_t>(l)] = 1;
        }
        extra |= list.size() > skip[static_cast<size_t>(l)];
    }
    if (extra) {
        // The block's code (from kCanHead):
        //   jsr placer; move.l a2, -(a7); move.b $85c28, d0 (or jsr look);
        //   andi.w #$ff, d0; lsl.w #2, d0; cmpi.w #lists*4, d0; bcc.b done;
        //   lea lists(pc), a2; movea.l (a2,d0.w), a2; move.l a2, d0; beq.b done
        //   loop: tst.b (a2); beq.b done; jsr slot; bne.b done; movea.l a2, a0;
        //   jsr body; lea 8(a2), a2; bra.b loop
        //   done: movea.l (a7)+, a2; rts
        std::vector<u8> b(kCanMagic.begin(), kCanMagic.end());
        const auto w16 = [&](u32 v) {
            b.push_back(static_cast<u8>(v >> 8));
            b.push_back(static_cast<u8>(v));
        };
        const auto w32 = [&](u32 v) {
            w16(v >> 16);
            w16(v & 0xffff);
        };
        w16(static_cast<u32>(lists));
        w32(0);  // the length, below
        w16(0x4eb9), w32(c.placer);
        w16(0x2f0a);
        if (t->block) w16(0x4eb9), w32(t->block);  // the scene block's look
        else w16(0x1039), w32(ram::kScene);
        w16(0x0240), w16(0x00ff), w16(0xe548);
        w16(0x0c40), w16(static_cast<u32>(lists) * 4), w16(0x6426);
        w16(0x45fa), w16(kCanCode - 28);
        w16(0x2472), w16(0x0000), w16(0x200a), w16(0x671a);
        w16(0x4a12), w16(0x6716);
        w16(0x4eb9), w32(c.slot), w16(0x660e);
        w16(0x204a), w16(0x4eb9), w32(c.body);
        w16(0x45ea), w16(0x0008), w16(0x60e6);
        w16(0x245f), w16(0x4e75);
        if (b.size() != kCanHead + kCanCode) {
            error = "The bonus can block's code is the wrong size.";
            return false;
        }
        const size_t table = b.size();
        b.resize(b.size() + 4 * static_cast<size_t>(lists), 0);
        std::vector<size_t> starts(static_cast<size_t>(lists), 0);
        for (int l = 0; l < lists; ++l) {
            const std::vector<const BonusCan *> &list = by[static_cast<size_t>(l)];
            if (list.size() <= skip[static_cast<size_t>(l)]) continue;
            starts[static_cast<size_t>(l)] = b.size();
            for (size_t i = skip[static_cast<size_t>(l)]; i < list.size(); ++i) {
                b.resize(b.size() + 8);
                record(b, b.size() - 8, *list[i]);
            }
            w16(0);
        }
        const std::optional<u32> at = free_from ? free_place(rom, free_from, b.size()) : std::nullopt;
        if (!at) {
            error = "The program ROM has no room left for the cans.";
            return false;
        }
        const auto put = [&](size_t o, u32 v) {
            for (int i = 0; i < 4; ++i) b[o + static_cast<size_t>(i)] = static_cast<u8>(v >> (24 - 8 * i));
        };
        put(8, static_cast<u32>(b.size()));
        for (int l = 0; l < lists; ++l)
            if (const size_t s = starts[static_cast<size_t>(l)]) put(table + 4 * static_cast<size_t>(l), *at + static_cast<u32>(s));
        std::copy(b.begin(), b.end(), rom.begin() + *at);
        for (int i = 0; i < 4; ++i) rom[c.call + 2 + static_cast<u32>(i)] = static_cast<u8>((*at + kCanHead) >> (24 - 8 * i));
    }
    changes(p, rom, out);
    return true;
}

// ---------------------------------------------------------------------------
// The players' looks. Each player's object is set up by a routine of its
// own (16052 and 160ce in bloodbroja): lea $80820,a0 (player 2: $80ee0);
// bset #n,0(a0); move.w #colour,6(a0) (1 and 2); bsr ...; move.w (first).l,
// 8(a0), its first frame from its walk lists (1d62 and 1ec6). Each player's
// code after them, a copy each, names its own animation lists (player 1's
// at 1c68-1dcf, player 2's at 1dd0-1f31: standing, walking, firing,
// dodging, falling, cheering, walking off), as do the walk-off records
// (17448) and the scene setup's copies of the first frames (565a). The two
// sets of lists hold the same animations in the same order, so the n-th
// list of one is the n-th of the other: a player plays the other's
// character with its pointers moved to the other's lists.
// ---------------------------------------------------------------------------
std::span<const u8> as_dumped(std::span<const u8> program, std::span<const u8> dump) {
    return dump.empty() || dump.size() > program.size() ? program : dump;
}

PlayerPlaces player_places(std::span<const u8> p) {
    PlayerPlaces pp;
    constexpr u32 kObject[2] = {0x80820, 0x80ee0};
    u32 setup[2] = {};
    for (int n = 0; n < 2; ++n)
        for (size_t a = 0; u64{a} + 32 <= p.size() && !setup[n]; a += 2) {
            if (word_at(p, a) != 0x41f9 || long_at(p, a + 2) != kObject[n] || word_at(p, a + 6) != 0x08e8 ||
                word_at(p, a + 8) != static_cast<u32>(n) || word_at(p, a + 10) != 0 || word_at(p, a + 12) != 0x317c ||
                word_at(p, a + 16) != 6)
                continue;
            for (size_t b = a + 18; b <= a + 22; b += 2)
                if (word_at(p, b) == 0x3179 && word_at(p, b + 6) == 8) {
                    setup[n] = static_cast<u32>(a);
                    pp.colour[n] = static_cast<u32>(a + 14);
                    pp.first[n] = long_at(p, b + 2);
                }
        }
    if (!setup[0] || !setup[1]) return pp;
    constexpr u32 kCrosshairFrame[2] = {0x80888, 0x80f48};  // the crosshairs' +8
    for (int n = 0; n < 2; ++n)
        for (u32 a = 0; u64{a} + 10 <= p.size() && !pp.crosshair[n]; a += 2)
            if (word_at(p, a) == 0x33f9 && long_at(p, a + 6) == kCrosshairFrame[n] && long_at(p, a + 2) + 2 <= p.size())
                pp.crosshair[n] = long_at(p, a + 2);
    // Longs that point near the lists: in the players' code (the 8 KiB
    // from their setups), and the copies of the first frames anywhere
    // (move.w (first).l,...).
    const u32 lo = std::min(pp.first[0], pp.first[1]) - 0x100, hi = std::max(pp.first[0], pp.first[1]) + 0x100;
    std::vector<std::pair<u32, u32>> refs;
    const u32 from = std::min(setup[0], setup[1]);
    for (u32 a = from; u64{a} + 4 <= p.size() && a < from + 0x2000; a += 2)
        if (const u32 v = long_at(p, a); v >= lo && v < hi) refs.push_back({a, v});
    for (u32 a = 0; u64{a} + 6 <= p.size(); a += 2)
        if (word_at(p, a) == 0x33f9 && (long_at(p, a + 2) == pp.first[0] || long_at(p, a + 2) == pp.first[1]) &&
            (a + 2 < from || a + 2 >= from + 0x2000))
            refs.push_back({a + 2, long_at(p, a + 2)});
    std::set<u32> values;
    for (const auto &r : refs) values.insert(r.second);
    if (values.empty() || values.size() % 2) return pp;
    const std::vector<u32> vs(values.begin(), values.end());
    const size_t half = vs.size() / 2;
    const int low = pp.first[0] < pp.first[1] ? 0 : 1;  // whose lists come first
    if (pp.first[low] >= vs[half] || pp.first[1 - low] < vs[half]) return pp;
    for (size_t i = 0; i < half; ++i) {
        const u32 a = vs[i], b = vs[i + half];
        if (b - a < 0x100 || b - a >= 0x200) return pp;
        pp.other[low][a] = b;
        pp.other[1 - low][b] = a;
    }
    for (const auto &[site, v] : refs) pp.sites[v < vs[half] ? low : 1 - low].push_back(site);
    pp.found = true;
    return pp;
}

PlayerLooks player_looks(std::span<const u8> p, std::span<const u8> dump) {
    PlayerLooks out;
    dump = as_dumped(p, dump);
    const PlayerPlaces pp = player_places(dump);
    if (!pp.found) return out;
    for (int n = 0; n < 2; ++n) {
        PlayerLook now, game;
        game.character = n;
        game.colour = word_at(dump, pp.colour[n]) & 15;
        now.colour = word_at(p, pp.colour[n]) & 15;
        int own = 0, others = 0;
        for (const u32 site : pp.sites[n]) {
            const u32 was = long_at(dump, site), v = long_at(p, site);
            if (v == was) ++own;
            else if (v == pp.other[n].at(was)) ++others;
        }
        const int all = static_cast<int>(pp.sites[n].size());
        now.character = own == all ? n : others == all ? 1 - n : -1;
        out.players.push_back(now);
        out.game.push_back(game);
        out.frames.push_back(word_at(dump, pp.first[n]));
        if (pp.crosshair[0] && pp.crosshair[1]) {
            // Its frames up to the list's end mark (fffa: round again).
            std::vector<u32> frames;
            for (u32 a = pp.crosshair[n]; a + 2 <= dump.size() && frames.size() < 8 && word_at(dump, a) < 0x8000; a += 2)
                frames.push_back(word_at(dump, a));
            out.crosshairs.push_back(frames);
        }
    }
    const int count = players(p);
    if (count > 2) {
        const std::vector<PlayerLook> more = six_looks(p);
        out.players.insert(out.players.end(), more.begin(), more.end());
        for (int n = 3; n <= count; ++n) out.game.push_back(six_look(n));
        out.tints = kTints;
        out.tinted_pens = {tinted_pens(0), tinted_pens(1)};
        out.crosshair_pens = {crosshair_pens(0), crosshair_pens(1)};
        for (int t = 0; t < static_cast<int>(kTints.size()); ++t) out.tint_channels.push_back({tint_channels(0, t), tint_channels(1, t)});
        out.custom = true;
        out.custom_channels = {custom_channels(0), custom_channels(1)};
    }
    out.found = true;
    return out;
}

bool set_player_looks(std::span<const u8> p, std::span<const u8> dump, const std::vector<PlayerLook> &looks,
                      u32 free_from, ScriptWrites &out, std::string &error) {
    out = {};
    dump = as_dumped(p, dump);
    const PlayerPlaces pp = player_places(dump);
    const int count = players(p);
    if (!pp.found || (looks.size() != 2 && looks.size() != static_cast<size_t>(count))) {
        error = "The players' looks weren't found.";
        return false;
    }
    std::vector<u8> rom(p.begin(), p.end());
    for (int n = 0; n < 2; ++n) {
        const PlayerLook &l = looks[static_cast<size_t>(n)];
        if (l.character != 0 && l.character != 1) {
            error = "A player's character is 1 or 2.";
            return false;
        }
        for (const u32 site : pp.sites[n]) {
            const u32 was = long_at(dump, site), v = l.character == n ? was : pp.other[n].at(was);
            for (int i = 0; i < 4; ++i) rom[site + static_cast<u32>(i)] = static_cast<u8>(v >> (24 - 8 * i));
        }
        const u32 c = pp.colour[n];
        const u16 w = static_cast<u16>((word_at(p, c) & ~15u) | (static_cast<u32>(l.colour) & 15));
        rom[c] = static_cast<u8>(w >> 8);
        rom[c + 1] = static_cast<u8>(w);
    }
    if (looks.size() > 2) {
        const std::vector<PlayerLook> more(looks.begin() + 2, looks.end());
        if (more != six_looks(rom)) {
            ScriptWrites six;
            if (!set_players(rom, dump, count, more, free_from, six, error)) return false;
            for (const ScriptWrites::Write &w : six.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
        }
    }
    changes(p, rom, out);
    return true;
}

// ---------------------------------------------------------------------------
// What a database scan doesn't meet: the bull (type 2f, 1c024 in
// bloodbroja: it walks along the ground, with no hit test) no script
// sends; the 5-4 boss's keg
// (type 1c), thrown in its state 5, which the scan's one-hit boss never
// gets to; a bullet list nothing points to, a copy of another; and the
// title string the dead coin count screen prints.
// ---------------------------------------------------------------------------
namespace {

// The 5-4 boss's next state: move.b $80052, d0; andi.w #$f, d0; lea table,
// a1; move.b (a1,d0.w), $30(a0)
constexpr std::array<int, 20> kBossStates = {0x10, 0x39, 0x00, 0x08, 0x00, 0x52, 0x02, 0x40, 0x00, 0x0f,
                                             0x43, 0xf9, -1,   -1,   -1,   -1,   0x11, 0x71, 0x00, 0x00};
// The coin count screen's title: lea string, a0; jsr print (at 11498).
constexpr std::array<int, 8> kTitlePrint = {0x41, 0xf9, 0x00, 0x03, 0xff, 0xe0, 0x4e, 0xb9};
constexpr u8 kBull = 0x2f, kKeg = 0x1c, kKegState = 5;

}  // namespace

std::vector<CatalogExtra> catalog_extras(std::span<const u8> p, const std::vector<SceneInfo> &scenes) {
    std::vector<CatalogExtra> out;
    char at[64];
    // The bull: 1-1's first enemy 1d sends it instead.
    if (!scenes.empty())
        for (const SpawnStep &st : scenes.front().steps)
            if (st.kind == SpawnStep::Kind::Spawn && st.type && st.type.value == 0x1d) {
                CatalogExtra e;
                e.name = "Bull";
                e.about = "Type 2f: a bull that walks along the ground; shots pass it by (it has no hit test, and 99 "
                          "hits). No scene's script sends it: seen here in " + scenes.front().name +
                          ", its first enemy 1d made one.";
                std::snprintf(at, sizeof at, "%s's step at %06x as 2f", scenes.front().name.c_str(), st.at);
                e.address = at;
                e.scene = 0;
                e.patches.push_back({st.type.address, {kBull}});
                e.type = kBull;
                out.push_back(std::move(e));
                break;
            }
    // The keg: the boss in state 5 each time.
    const auto boss = std::find_if(scenes.begin(), scenes.end(), [](const SceneInfo &s) { return s.id == 0x54; });
    if (const auto m = find(p, kBossStates); m && boss != scenes.end()) {
        const u32 table = long_at(p, static_cast<u32>(*m) + 12);
        if (u64{table} + 16 <= p.size()) {
            CatalogExtra e;
            e.name = "Keg";
            e.about = "Type 1c: the keg the 5-4 boss throws in its state 5, one of the 16 its next state is picked "
                      "from at random. In play, but the scan's boss goes down before it throws one: seen here with the "
                      "boss left its hits and state 5 picked each time.";
            std::snprintf(at, sizeof at, "the boss's states at %06x, all 5", table);
            e.address = at;
            e.scene = static_cast<int>(boss - scenes.begin());
            e.patches.push_back({table, std::vector<u8>(16, kKegState)});
            e.type = kKeg;
            e.spare = ram::kEnemySlots;
            e.in_play = true;
            out.push_back(std::move(e));
        }
    }
    // A bullet list nothing points to: the same bytes as one an enemy's
    // routine sets (move.l #list, $50(a0)), elsewhere.
    for (u32 a = 0; u64{a} + 8 <= p.size() && a < 0x40000; a += 2) {
        if (word_at(p, a) != 0x217c || word_at(p, a + 6) != 0x0050) continue;
        const u32 list = long_at(p, a + 2);
        if (u64{list} + 64 > p.size() || list >= 0x40000) continue;
        for (u32 c = 0; c + 64 <= 0x40000 && u64{c} + 64 <= p.size(); c += 2) {
            if (c == list || !std::equal(p.begin() + list, p.begin() + list + 64, p.begin() + c)) continue;
            bool pointed = false;
            for (u32 q = 0; u64{q} + 4 <= p.size() && !pointed; q += 2) pointed = long_at(p, q) == c;
            if (pointed) continue;
            u32 n = 64;
            while (c + n < p.size() && list + n < c && p[list + n] == p[c + n]) ++n;
            CatalogExtra e;
            e.name = "Bullet list";
            char about[160];
            std::snprintf(about, sizeof about,
                          "%u bytes the same as the bullet list at %06x (set at %06x), which nothing points to: what it "
                          "fires is that one's.",
                          n, list, a);
            e.about = about;
            std::snprintf(at, sizeof at, "%06x-%06x", c, c + n);
            e.address = at;
            out.push_back(std::move(e));
            break;
        }
        if (out.size() && out.back().name == "Bullet list") break;
    }
    // The title string.
    if (const auto m = find(p, kTitlePrint); m && 0x40000u <= p.size()) {
        CatalogExtra e;
        e.name = "Title string";
        int lost = 0;
        for (u32 a = 0x3ffe0; a < 0x40000; ++a) {
            e.text += p[a] == 0xff ? '_' : (p[a] >= 0x20 && p[a] < 0x7f) ? static_cast<char>(p[a]) : '?';
            lost += p[a] == 0xff;
        }
        std::snprintf(at, sizeof at, "03ffe0-040000 (printed at %06x)", static_cast<u32>(*m));
        e.address = at;
        e.about = "32 characters the coin count screen prints, a screen nothing shows.";
        if (lost) e.about += " Half erased: 2j (the odd bytes) is ff from 01fe00 to its end, so only every other "
                             "character is left.";
        out.push_back(std::move(e));
    }
    return out;
}

namespace {

// The tables of the scenes, scene by scene, as the editor's block holds them.
struct SceneSet {
    std::vector<std::array<u8, 8>> entries;
    std::vector<u32> setups, frames, colours;
    std::vector<u8> look, intro;
};

SceneSet scene_set(std::span<const u8> p, const SceneTables &t) {
    SceneSet s;
    s.entries.resize(t.count);
    for (size_t i = 0; i < t.count; ++i) {
        std::copy(p.begin() + t.table + i * 8, p.begin() + t.table + i * 8 + 8, s.entries[i].begin());
        s.setups.push_back(long_at(p, t.setups + static_cast<u32>(i) * 4));
        s.frames.push_back(long_at(p, t.frames + static_cast<u32>(i) * 4));
    }
    s.colours = t.colours;
    s.look = t.look;
    s.intro = t.intro;
    return s;
}

// Writes `s` as the editor's block into `rom` (made from `p`, whose tables
// `t` are), freeing the block written before, and points the game's reads
// of the scene's place at it: the loader, the setups' and each frame's
// tables, and the routines of the block (above) for the other tables. The
// scene that was at place i is at place[i] now (-1: gone): the attract
// mode's demos and the hidden level select go with them.
bool write_scenes(std::span<const u8> p, std::vector<u8> &rom, const SceneTables &t, const SceneSet &s,
                  const std::vector<int> &place, u32 free_from, std::string &error) {
    const size_t n = s.entries.size();
    const bool colours = !s.colours.empty() && !t.colour_reads.empty();
    if (n == 0 || n >= 0xfe || s.setups.size() != n || s.frames.size() != n || s.look.size() != n ||
        s.intro.size() != n || (colours && s.colours.size() != n) || place.size() != t.count) {
        error = "The editor's scene tables came out wrong.";
        return false;
    }
    const auto set32 = [&](size_t at, u32 v) {
        for (int i = 0; i < 4; ++i) rom[at + static_cast<size_t>(i)] = static_cast<u8>(v >> (24 - 8 * i));
    };
    // The demos' scenes (their places - 1; 565a adds 1), in the game's table
    // or the editor's.
    std::vector<std::pair<u32, u8>> demos;
    if (const std::optional<DemoCode> d = demo_code(p)) {
        for (int k = 0; k < d->count; ++k) {
            const u32 a = d->block ? d->table + 8u * static_cast<u32>(k) : d->scenes + static_cast<u32>(k);
            const size_t was = static_cast<u8>(p[a] + 1);
            if (was >= t.count) continue;
            if (place[was] < 0) {
                error = "The attract mode's demo " + std::to_string(k + 1) +
                        " plays it: take the demo out first (Flow, Demos).";
                return false;
            }
            demos.push_back({a, static_cast<u8>(place[was] - 1)});
        }
    }

    // The block written before: free again (after what reads the scene's
    // place is found: its routines are in it).
    const auto in_old = [&](u32 a) { return t.block && a >= t.block && a < t.block_end; };
    const auto in_colour_read = [&](u32 a) {
        return std::any_of(t.colour_reads.begin(), t.colour_reads.end(), [&](u32 r) { return a >= r && a < r + 12; });
    };
    constexpr u32 kColours = 0xffff;  // a colours read (its address in the block is known later)
    std::vector<std::pair<u32, u32>> reads;  // where the scene's place is read, the routine (kLookCode...) it'll go through
    // The debug tools' stubs read the scene's place to load a scene by it,
    // not its look: they stay as they are. One that an earlier version of
    // this turned into a call of the look routine is a read again.
    const std::optional<DebugBlock> debug = debug_block(p);
    for (u32 a = 0; u64{a} + 16 <= p.size(); a += 2) {
        if (in_old(a)) continue;
        if (debug && a >= debug->block && a < debug->end) {
            if (t.block && word_at(p, a) == 0x4eb9 && long_at(p, a + 2) == t.block + kLookCode) {
                const u32 read[] = {0x1039, ram::kScene >> 16, ram::kScene & 0xffff};
                for (u32 i = 0; i < 3; ++i) rom[a + 2 * i] = static_cast<u8>(read[i] >> 8), rom[a + 2 * i + 1] = static_cast<u8>(read[i]);
            }
            continue;
        }
        if (colours && in_colour_read(a)) continue;
        const u16 w = word_at(p, a);
        if (w == 0x4eb9 && t.block) {
            const u32 to = long_at(p, a + 2);
            if (to == t.block + kLookCode || to == t.block + kIntroCode || to == t.block + kAddCode ||
                to == t.block + kLastCode)
                reads.push_back({a, to - t.block});
            continue;
        }
        // The check for the last scene: cmpi.b #$54, $85c29; bne.w next.
        if (w == 0x0c39 && word_at(p, a + 2) == 0x0054 && long_at(p, a + 4) == ram::kSceneId &&
            word_at(p, a + 8) == 0x6600) {
            reads.push_back({a, kLastCode});
            continue;
        }
        if ((w != 0x1039 && w != 0xd039) || long_at(p, a + 2) != ram::kScene) continue;
        if (w == 0xd039) {
            reads.push_back({a, kAddCode});
            continue;
        }
        const u32 b = a + 6;
        if (word_at(p, b) == 0x0200 && word_at(p, b + 2) == 0x0003) {
            reads.push_back({a, kIntroCode});
            continue;
        }
        // One of the tables (as the loader, the setups' call and the
        // routine of each frame read them): the scene's own place.
        const u32 to = long_at(p, b + 8);
        if (word_at(p, b) == 0x0240 && word_at(p, b + 2) == 0x00ff &&
            (word_at(p, b + 4) == 0xe748 || word_at(p, b + 4) == 0xe548) && word_at(p, b + 6) == 0x41f9 &&
            (to == t.table || to == t.setups || to == t.frames))
            continue;
        reads.push_back({a, kLookCode});
    }
    if (colours)
        for (const u32 r : t.colour_reads) reads.push_back({r, kColours});
    if (t.block) std::fill(rom.begin() + t.block, rom.begin() + t.block_end, u8{0xff});

    // The block.
    std::vector<u8> b;
    const auto b16 = [&](u32 v) {
        b.push_back(static_cast<u8>(v >> 8));
        b.push_back(static_cast<u8>(v));
    };
    const u32 table_at = kBlockHead, setups_at = table_at + static_cast<u32>((n + 1) * 8),
              frames_at = setups_at + static_cast<u32>(n * 4), look_at = frames_at + static_cast<u32>(n * 4),
              intro_at = look_at + static_cast<u32>(n);
    for (const u32 table : {look_at, intro_at}) {  // look, intro
        for (const u32 v : {0x2f08u, 0x7000u, 0x1039u, ram::kScene >> 16, ram::kScene & 0xffff, 0x41fau})
            b16(v);
        b16(table - static_cast<u32>(b.size()));
        for (const u32 v : {0x1030u, 0x0000u, 0x205fu, 0x4e75u})
            b16(v);
    }
    for (const u32 v : {0x2f08u, 0x3f01u, 0x7200u, 0x1239u, ram::kScene >> 16, ram::kScene & 0xffff, 0x41fau}) b16(v);
    b16(look_at - static_cast<u32>(b.size()));
    for (const u32 v : {0xd030u, 0x1000u, 0x321fu, 0x205fu, 0x4e75u}) b16(v);
    for (const u32 v : {0x48e7u, 0x8080u, 0x7000u, 0x1039u, ram::kScene >> 16, ram::kScene & 0xffff, 0xe748u, 0x41fau})
        b16(v);
    b16(table_at + 8 - static_cast<u32>(b.size()));
    for (const u32 v : {0x4a30u, 0x0000u, 0x4cdfu, 0x0101u, 0x4e75u}) b16(v);
    b.insert(b.end(), kBlockMagic.begin(), kBlockMagic.end());
    b16(static_cast<u32>(n));
    if (b.size() != kBlockHead) {
        error = "The editor's scene block came out wrong.";
        return false;
    }
    for (const auto &e : s.entries) b.insert(b.end(), e.begin(), e.end());
    b.insert(b.end(), 8, u8{0});
    const auto b32 = [&](u32 v) {
        b16(v >> 16);
        b16(v & 0xffff);
    };
    for (const u32 v : s.setups) b32(v);
    for (const u32 v : s.frames) b32(v);
    b.insert(b.end(), s.look.begin(), s.look.end());
    b.insert(b.end(), s.intro.begin(), s.intro.end());
    if (b.size() & 1) b.push_back(0xff);
    const u32 colours_code = static_cast<u32>(b.size()) + 6;
    if (colours) {
        b.insert(b.end(), kColoursMagic.begin(), kColoursMagic.end());
        for (const u32 v : {0x7000u, 0x1039u, ram::kScene >> 16, ram::kScene & 0xffff, 0xe548u, 0x41fau, 8u, 0x2070u,
                            0x0000u, 0x4e75u})
            b16(v);
        for (const u32 v : s.colours) b32(v);
    }
    const std::optional<u32> block = free_place(rom, free_from, b.size());
    if (!block) {
        error = "The program ROM has no room left for it.";
        return false;
    }
    std::copy(b.begin(), b.end(), rom.begin() + *block);

    // The game reads them there.
    set32(t.loader + 2, *block + table_at);
    set32(t.setups_lea + 2, *block + setups_at);
    for (const u32 l : t.frame_leas) set32(l + 2, *block + frames_at);
    for (const auto &[a, routine] : reads) {
        rom[a] = 0x4e;
        rom[a + 1] = 0xb9;
        set32(a + 2, *block + (routine == kColours ? colours_code : routine));
        if (routine == kLastCode) {  // the cmpi's last word
            rom[a + 6] = 0x4e;
            rom[a + 7] = 0x71;
        }
        if (routine == kColours) {
            static constexpr std::array<u8, 6> kKeepA0 = {0x70, 0x00, 0x4e, 0x71, 0x4e, 0x71};
            std::copy(kKeepA0.begin(), kKeepA0.end(), rom.begin() + a + 6);
        }
    }
    for (const auto &[a, v] : demos) rom[a] = v;
    // The hidden level select's last scene (cmpi.b #n, $85c24: n + 1).
    static constexpr std::array<int, 8> kSelect = {0x0c, 0x39, 0x00, -1, 0x00, 0x08, 0x5c, 0x24};
    for (auto a = find(p, kSelect); a; a = find(p, kSelect, *a + 2))
        if (p[*a + 3] + 2u == t.count) rom[*a + 3] = static_cast<u8>(n - 2);
    return true;
}

}  // namespace


bool add_scene(std::span<const u8> p, int scene, bool empty, u32 free_from, ScriptWrites &out, std::string &error) {
    out = {};
    const std::vector<SceneInfo> scenes = find_scenes(p);
    const std::optional<SceneTables> t = scene_tables(p);
    if (!t || t->frame_leas.empty() || scenes.size() != t->count) {
        error = "The game's scene tables weren't found.";
        return false;
    }
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) {
        error = "There's no such scene.";
        return false;
    }
    if (t->count >= 0xfe) {
        error = "The game can't have more scenes.";
        return false;
    }
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    if (!sc.setup || (!empty && !sc.script)) {
        error = "The scene's setup or enemy script wasn't found.";
        return false;
    }
    if (!free_from) {
        error = "The program ROM has no room left for it.";
        return false;
    }
    std::vector<u8> rom(p.begin(), p.end());
    const auto put = [&](const std::vector<u8> &bytes) -> std::optional<u32> {
        const std::optional<u32> at = free_place(rom, free_from, bytes.size());
        if (at) std::copy(bytes.begin(), bytes.end(), rom.begin() + *at);
        return at;
    };

    // Its enemy script: a copy of the scene's, or a stop.
    u32 script = 0;
    if (empty) {
        if (const auto at = put({0x00, 0x00})) script = *at;
    } else {
        ScriptEdit e;
        e.fresh = true;
        ScriptWrites w;
        if (!edit_script(rom, scene, e, free_from, w, error)) return false;
        for (const ScriptWrites::Write &wr : w.writes) std::copy(wr.bytes.begin(), wr.bytes.end(), rom.begin() + wr.address);
        for (const auto &[from, to] : w.moved)
            if (from == sc.script) script = to;
    }
    if (!script) {
        error = "The program ROM has no room left for it.";
        return false;
    }
    // Its setup.
    const std::optional<std::vector<u8>> setup_code = copy_setup(rom, sc.setup, script, free_from, error);
    if (!setup_code) return false;
    const std::optional<u32> setup = put(*setup_code);
    if (!setup) {
        error = "The program ROM has no room left for it.";
        return false;
    }

    // The tables, with it after the scene.
    const size_t at = static_cast<size_t>(scene) + 1;
    SceneSet set = scene_set(rom, *t);
    const auto ins = [&](auto &v, auto value) { v.insert(v.begin() + static_cast<std::ptrdiff_t>(at), value); };
    ins(set.entries, set.entries[static_cast<size_t>(scene)]);
    if (empty) set.entries[at][1] = 0;  // no enemies to beat: it ends at once till it has some
    ins(set.setups, *setup);
    ins(set.frames, set.frames[static_cast<size_t>(scene)]);
    ins(set.look, set.look[static_cast<size_t>(scene)]);
    ins(set.intro, kAddedIntro);
    if (!set.colours.empty()) ins(set.colours, set.colours[static_cast<size_t>(scene)]);
    std::vector<int> place(t->count);
    for (size_t i = 0; i < t->count; ++i) place[i] = static_cast<int>(i < at ? i : i + 1);
    if (!write_scenes(p, rom, *t, set, place, free_from, error)) return false;
    changes(p, rom, out);
    return true;
}

namespace {

// The scene tables and the scenes of `p`, or an error.
std::optional<SceneTables> tables_of(std::span<const u8> p, int scene, std::vector<SceneInfo> &scenes, std::string &error) {
    scenes = find_scenes(p);
    std::optional<SceneTables> t = scene_tables(p);
    if (!t || t->frame_leas.empty() || scenes.size() != t->count) {
        error = "The game's scene tables weren't found.";
        return std::nullopt;
    }
    if (scene < -1 || scene >= static_cast<int>(scenes.size())) {
        error = "There's no such scene.";
        return std::nullopt;
    }
    return t;
}

}  // namespace

bool arrange_scenes(std::span<const u8> p, const std::vector<int> &order, u32 free_from, ScriptWrites &out,
                    std::string &error) {
    out = {};
    std::vector<SceneInfo> scenes;
    const std::optional<SceneTables> t = tables_of(p, -1, scenes, error);
    if (!t) return false;
    if (order.empty()) {
        error = "The game needs a scene.";
        return false;
    }
    std::vector<int> place(t->count, -1);
    for (size_t k = 0; k < order.size(); ++k) {
        const int i = order[k];
        if (i < 0 || i >= static_cast<int>(t->count) || place[static_cast<size_t>(i)] >= 0) {
            error = "Each scene can come once.";
            return false;
        }
        place[static_cast<size_t>(i)] = static_cast<int>(k);
    }
    std::vector<u8> rom(p.begin(), p.end());
    const SceneSet was = scene_set(rom, *t);
    SceneSet set;
    for (const int i : order) {
        const size_t k = static_cast<size_t>(i);
        set.entries.push_back(was.entries[k]);
        set.setups.push_back(was.setups[k]);
        set.frames.push_back(was.frames[k]);
        set.look.push_back(was.look[k]);
        set.intro.push_back(was.intro[k]);
        if (!was.colours.empty()) set.colours.push_back(was.colours[k]);
    }
    if (!write_scenes(p, rom, *t, set, place, free_from, error)) return false;
    changes(p, rom, out);
    return true;
}

bool set_stage_card(std::span<const u8> p, int scene, bool card, u32 free_from, ScriptWrites &out, std::string &error) {
    out = {};
    std::vector<SceneInfo> scenes;
    const std::optional<SceneTables> t = tables_of(p, scene, scenes, error);
    if (!t) return false;
    if (scene < 0) {
        error = "There's no such scene.";
        return false;
    }
    std::vector<u8> rom(p.begin(), p.end());
    SceneSet set = scene_set(rom, *t);
    u8 &intro = set.intro[static_cast<size_t>(scene)];
    // Bit 7 says the editor added it; the low 2 bits 0: a card.
    intro = static_cast<u8>((intro & kAdded) | (card ? 0 : 2));
    std::vector<int> place(t->count);
    for (size_t i = 0; i < t->count; ++i) place[i] = static_cast<int>(i);
    if (!write_scenes(p, rom, *t, set, place, free_from, error)) return false;
    changes(p, rom, out);
    return true;
}

bool set_scene_map(std::span<const u8> p, int scene, int layer, u32 map, u32 free_from, ScriptWrites &out,
                   std::string &error) {
    out = {};
    std::vector<SceneInfo> scenes;
    const std::optional<SceneTables> t = tables_of(p, scene, scenes, error);
    if (!t) return false;
    if (scene < 0) {
        error = "There's no such scene.";
        return false;
    }
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    const auto m = std::find_if(sc.maps.begin(), sc.maps.end(), [&](const SceneMap &x) { return x.layer == layer; });
    if (m == sc.maps.end() || !m->lea) {
        error = "The scene keeps the map of the scene before it on that layer: its setup loads none.";
        return false;
    }
    if (std::count_if(scenes.begin(), scenes.end(), [&](const SceneInfo &o) { return o.setup == sc.setup; }) > 1) {
        error = "Another scene runs the same setup: its map would change too.";
        return false;
    }
    std::vector<u8> rom(p.begin(), p.end());
    if (!map) {
        // A copy of its own of the map it has.
        if (u64{m->address} + kMapSize > p.size()) {
            error = "The scene's map wasn't found.";
            return false;
        }
        const std::optional<u32> at = free_from ? free_place(rom, free_from, kMapSize) : std::nullopt;
        if (!at) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        std::copy(p.begin() + m->address, p.begin() + m->address + kMapSize, rom.begin() + *at);
        map = *at;
    } else if (u64{map} + kMapSize > p.size() || (map & 1)) {
        error = "There's no map there.";
        return false;
    }
    for (int i = 0; i < 4; ++i) rom[m->lea + 2 + static_cast<u32>(i)] = static_cast<u8>(map >> (24 - 8 * i));
    // The copy it had of its own (in the free space, no other scene's): free.
    if (m->address >= free_from && free_from && m->address != map &&
        std::none_of(scenes.begin(), scenes.end(), [&](const SceneInfo &o) {
            return &o != &sc && std::any_of(o.maps.begin(), o.maps.end(), [&](const SceneMap &x) { return x.address == m->address; });
        }))
        std::fill(rom.begin() + m->address, rom.begin() + m->address + kMapSize, u8{0xff});
    changes(p, rom, out);
    return true;
}

bool set_scene_colours(std::span<const u8> p, int scene, u32 colours, u32 free_from, ScriptWrites &out,
                       std::string &error) {
    out = {};
    std::vector<SceneInfo> scenes;
    const std::optional<SceneTables> t = tables_of(p, scene, scenes, error);
    if (!t) return false;
    if (scene < 0) {
        error = "There's no such scene.";
        return false;
    }
    if (t->colours.size() != t->count || t->colour_reads.empty()) {
        error = "The scenes' colours weren't found.";
        return false;
    }
    std::vector<u8> rom(p.begin(), p.end());
    SceneSet set = scene_set(rom, *t);
    const u32 had = set.colours[static_cast<size_t>(scene)];
    if (!colours) {
        if (u64{had} + kColoursSize > p.size()) {
            error = "The scene's colours weren't found.";
            return false;
        }
        const std::optional<u32> at = free_from ? free_place(rom, free_from, kColoursSize) : std::nullopt;
        if (!at) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        std::copy(p.begin() + had, p.begin() + had + kColoursSize, rom.begin() + *at);
        colours = *at;
    } else if (u64{colours} + kColoursSize > p.size() || (colours & 1)) {
        error = "There are no colours there.";
        return false;
    }
    set.colours[static_cast<size_t>(scene)] = colours;
    // Its own copy before (in the free space, no other scene's): free.
    if (free_from && had >= free_from && had != colours &&
        std::count(set.colours.begin(), set.colours.end(), had) == 0)
        std::fill(rom.begin() + had, rom.begin() + had + kColoursSize, u8{0xff});
    std::vector<int> place(t->count);
    for (size_t i = 0; i < t->count; ++i) place[i] = static_cast<int>(i);
    if (!write_scenes(p, rom, *t, set, place, free_from, error)) return false;
    changes(p, rom, out);
    return true;
}

std::vector<u8> object_stub(u32 routine, const std::vector<std::pair<u32, u16>> &skip) {
    std::vector<u8> stub;
    const auto w = [&](u32 v) {
        stub.push_back(static_cast<u8>(v >> 8));
        stub.push_back(static_cast<u8>(v));
    };
    const size_t n = skip.size(), head = n * 10 + 6;
    for (size_t i = 0; i < n; ++i) {
        w(0xb1fc);
        w(skip[i].first >> 16);
        w(skip[i].first);
        w(0x6700);
        w(static_cast<u32>(head + i * 8 - (i * 10 + 8)));  // from the beq's extension word
    }
    w(0x4ef9);
    w(routine >> 16);
    w(routine);
    for (const auto &[record, size] : skip) {
        w(0x4211);
        w(0x41e8);
        w(size);
        w(0x4e75);
    }
    return stub;
}

bool hide_objects(std::span<const u8> p, int scene, const std::vector<u32> &hide, const std::vector<u32> &show,
                  u32 free_from, ScriptWrites &out, std::string &error) {
    const std::vector<SceneInfo> scenes = find_scenes(p);
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) {
        error = "There's no such scene.";
        return false;
    }
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    const auto in = [](const std::vector<u32> &v, u32 a) { return std::find(v.begin(), v.end(), a) != v.end(); };
    // Each call of the setup that puts objects in: those it skips now, and
    // those it is to skip.
    std::map<u32, std::vector<const SceneObject *>> calls;
    for (const SceneObject &o : sc.objects) calls[o.call].push_back(&o);
    std::vector<u8> rom(p.begin(), p.end());
    const auto set32 = [&](size_t at, u32 v) {
        for (int i = 0; i < 4; ++i) rom[at + i] = static_cast<u8>(v >> (24 - 8 * i));
    };
    struct Change {
        u32 call = 0, routine = 0;
        std::vector<const SceneObject *> skip;
    };
    std::vector<Change> todo;
    for (const auto &[call, list] : calls) {
        std::vector<const SceneObject *> skip;
        bool changed = false;
        for (const SceneObject *o : list) {
            const bool hidden = (o->hidden || in(hide, o->record)) && !in(show, o->record);
            changed |= hidden != o->hidden;
            if (hidden) skip.push_back(o);
        }
        if (!changed) continue;
        // The routine: called, or the one the stub goes on to.
        u32 routine = long_at(p, call + 2);
        if (word_at(p, routine) == 0xb1fc) {
            u32 a = routine;
            size_t n = 0;
            while (u64{a} + 10 <= p.size() && word_at(p, a) == 0xb1fc && word_at(p, a + 6) == 0x6700) a += 10, ++n;
            if (word_at(p, a) != 0x4ef9) {
                error = "The setup's call goes somewhere the editor didn't put it.";
                return false;
            }
            // The stub, free again (if it's in the free space).
            if (routine >= free_from) std::fill(rom.begin() + routine, rom.begin() + routine + n * 18 + 6, u8{0xff});
            routine = long_at(p, a + 2);
        }
        todo.push_back({call, routine, std::move(skip)});
    }
    for (const Change &c : todo) {
        if (c.skip.empty()) {
            set32(c.call + 2, c.routine);
            continue;
        }
        // Each record's size, as the routine reads it.
        std::vector<std::pair<u32, u16>> skip;
        for (const SceneObject *o : c.skip) skip.push_back({o->record, static_cast<u16>(o->tiles ? 22 : o->type >= 2 ? 26 : 12)});
        const std::vector<u8> stub = object_stub(c.routine, skip);
        const std::optional<u32> at = free_place(rom, free_from, stub.size());
        if (!free_from || !at) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        std::copy(stub.begin(), stub.end(), rom.begin() + *at);
        set32(c.call + 2, *at);
    }
    changes(p, rom, out);
    return true;
}

GameState game_state(const RamView &ram, const std::vector<SceneInfo> &scenes) {
    GameState g;
    if (scenes.empty() || ram.words.empty()) return g;
    const u8 flags = ram.byte(ram::kGameFlags), id = ram.byte(ram::kSceneId);
    const int index = ram.byte(ram::kScene);
    g.fading = ram.byte(ram::kFade) >= 1 && ram.byte(ram::kFade) <= 3;
    const bool in_scene = index < static_cast<int>(scenes.size()) && scenes[static_cast<size_t>(index)].id == id;
    if (in_scene) {
        g.scene = index;
        g.enemies = ram.byte(ram::kEnemies);
        g.enemies_left = ram.byte(ram::kEnemiesLeft);
        g.script = (u32{ram.byte(ram::kScript)} << 24) | (u32{ram.byte(ram::kScript + 1)} << 16) |
                   (u32{ram.byte(ram::kScript + 2)} << 8) | ram.byte(ram::kScript + 3);
        g.script_wait = ram.byte(ram::kScriptWait);
        // As 14a32 left them: the main loop (145aa) hasn't counted them down
        // yet. (Both come round to it together only every so many seconds.)
        g.intro = ram.word(ram::kRankTimer) == 0x3c && ram.word(ram::kRankStepTimer) == ram.word(ram::kRankStep);
    }
    if (flags & 0x80) {  // a game
        g.playing = true;
        g.section = id == 0x55 ? "ending" : in_scene ? scenes[static_cast<size_t>(index)].name : "game";
    } else if ((flags & 0x07) && ram.byte(ram::kAttractScreen) == 1) {
        g.section = in_scene ? "demo " + scenes[static_cast<size_t>(index)].name : "demo";
    } else {
        switch (ram.byte(ram::kAttractScreen)) {
        case 4: g.section = "TAD logo"; break;
        case 2: g.section = "title"; break;
        default: g.section = "high scores"; break;
        }
        g.scene = -1;
        g.enemies = g.enemies_left = -1;
        g.script = 0;
        g.script_wait = -1;
    }
    return g;
}

// Read from the code (the address that writes or reads each).
std::vector<RamName> ram_names() {
    return {
        {0x8004e, 2, "frame count", "Goes up by 1 a frame (a46). The script's f9-ff steps test its low byte."},
        {0x8004f, 1, "frame count, low byte", "Tested by the script's f9-ff steps (if it & n), and bit 0 by the hit tests (every other frame)."},
        {0x80052, 1, "random byte", "The low byte of the random number at 80054, drawn again each frame by 500 (from the interrupt). The script's f8 steps test a bit."},
        {0x80054, 4, "random number"},
        {0x80058, 1, "game flags", "Bit 7: a game is on. Bit 2: two play. Bits 0-2: the attract mode's demo."},
        {0x8005a, 1, "rank", "How hard the game is now: set as a scene begins (by the scene, the difficulty, more with two players), "
                             "1 more every few seconds, 16 less when a player dies. The script's f4 steps test it.", true},
        {0x80821, 1, "player 1 flags", "Bit 1: it can't be hit (as just after it comes back)."},
        {0x80825, 1, "player 1 can't be hit for", "Frames, counted down.", true},
        {0x8086c, 1, "player 1 lives", "", true},
        {0x8086d, 1, "player 1 dynamite", "Shown under its icon at the bottom (5424). The script's f7 steps test both players'.", true},
        {0x80ee1, 1, "player 2 flags"},
        {0x80f2c, 1, "player 2 lives", "", true},
        {0x80f2d, 1, "player 2 dynamite", "", true},
        {ram::kEnemySlots, static_cast<int>(ram::kSlotSize) * ram::kEnemyCount, "enemy slots",
         "27 slots of 96 bytes: the Enemy window says what each byte is."},
        {ram::kScript, 4, "enemy script step", "The step the scene's enemy script runs next."},
        {ram::kScriptWait, 1, "enemy script wait", "Frames till it runs that step (1: the next frame).", true},
        {ram::kAttractScreen, 1, "attract screen", "0 high scores, 4 TAD logo, 2 title, 1 demo."},
        {ram::kEnemies, 1, "enemy gauge, full", "", true},
        {ram::kEnemiesLeft, 1, "enemies left", "The script's f6 steps test it.", true},
        {ram::kFirstScene, 1, "first scene", "A new game begins at the scene after this one (ff: the first)."},
        {ram::kScene, 1, "scene", "Counted from 0.", true},
        {ram::kSceneId, 1, "scene id", "Stage and screen: 23 is 2-3; 55 the ending."},
        {ram::kFade, 1, "palette fade", "1-3 while it fades in or out."},
    };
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
// A tile layer's cells (16 x 16) as a scene's setup leaves them, and which
// of them to show.
using Map = std::array<u16, 256>;
using Mask = std::array<bool, 256>;

// The background's cells at 8c000, the foreground's at 8d000; 32 a row (the
// setup copies 16), 16 rows. The layer of an address in them, and its cell
// of the 16 x 16 (r * 16 + c), or -1.
constexpr u32 kBgCells = 0x8c000, kFgCells = 0x8d000;
int layer_at(u32 a) { return a >= kFgCells && a < kFgCells + 0x400 ? 1 : a >= kBgCells && a < kBgCells + 0x400 ? 0 : -1; }
int cell_at(u32 a) {
    const int layer = layer_at(a);
    if (layer < 0) return -1;
    const u32 cell = (a - (layer ? kFgCells : kBgCells)) / 2;
    return cell % 32 < 16 ? static_cast<int>(cell / 32 * 16 + cell % 32) : -1;
}

struct Write {
    int layer = 0, cell = 0;
    u16 word = 0;
};

// A tile object's script (record +14 into its slot's +14) runs a step a hit
// (5bc6; also 5c8e, as its scene's routine says, and 5cfe, a blast), each
// step from the object's place in video RAM (record +18 into +34):
//   a word under fff9  a tile, at the next cell
//   fffb n             n bytes on
//   fffa a b c d       a thing comes (debris: 5e90)
//   fff9 n             a drop: the reward n of the table at 5ef6 (drops_of())
//   fffd y h           its box's y offset and half height
//   fffc               the step's end
//   fffe, ffff         the last step's end (ffff: it goes)
// The cells each step writes.
std::vector<std::vector<Write>> script_steps(std::span<const u8> p, u32 script, u32 at) {
    std::vector<std::vector<Write>> steps(1);
    u32 a = at;
    for (int n = 0; n < 4096 && script && u64{script} + 2 <= p.size(); ++n) {
        const u16 w = word_at(p, script);
        script += 2;
        if (w < 0xfff9) {
            if (const int cell = cell_at(a); cell >= 0) steps.back().push_back({layer_at(a), cell, w});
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
    return steps;
}

// A tile object's place: the layer and the video RAM its script writes
// from (its record's +18), its steps, and its area: the cells its steps
// write and its box, columns c0-c1 and rows r0-r1 of the 16 x 16.
struct TileArea {
    int layer = -1;
    u32 at = 0;
    std::vector<std::vector<Write>> steps;
    int c0 = 16, c1 = -1, r0 = 16, r1 = -1;
    bool empty() const { return layer < 0 || c1 < c0 || r1 < r0; }
};

TileArea tile_area(std::span<const u8> p, const SceneObject &so) {
    TileArea t;
    if (u64{so.record} + 22 > p.size()) return t;
    t.at = long_at(p, so.record + 18);
    t.layer = layer_at(t.at);
    if (t.layer < 0) return t;
    t.steps = script_steps(p, long_at(p, so.record + 14), t.at);
    auto take = [&](int c, int r) {
        t.c0 = std::min(t.c0, c), t.c1 = std::max(t.c1, c), t.r0 = std::min(t.r0, r), t.r1 = std::max(t.r1, r);
    };
    for (const auto &step : t.steps)
        for (const Write &k : step)
            if (k.layer == t.layer) take(k.cell % 16, k.cell / 16);
    if (so.half_w && so.half_h && so.half_w.value > 0 && so.half_h.value > 0) {
        const auto cell = [](int px) { return std::clamp(px < 0 ? (px - 15) / 16 : px / 16, 0, 15); };
        take(cell(so.x.value - so.half_w.value), cell(so.y.value - so.half_h.value));
        take(cell(so.x.value + so.half_w.value - 1), cell(so.y.value + so.half_h.value - 1));
    }
    return t;
}

// One of a scene's objects, as the looks and the falls need it.
struct Piece {
    const SceneObject *so = nullptr;
    // A tile object: its layer, its place in video RAM, its steps, its area
    // (the cells its steps write and its box), and the steps each state has
    // had.
    int layer = -1;
    u32 at = 0;
    std::vector<std::vector<Write>> steps;
    Mask area{};
    // A sprite object: its attribute, its depth, and each state's frame.
    u16 attr = 0;
    int depth = 0;
    std::vector<u16> frames;
    std::vector<int> state_steps;  // either kind: the steps of its script each state has had
};

void put_cells(std::vector<SpriteInfo> &out, const Map &cells, const Mask &shown, int bank, int dx, int dy) {
    for (int i = 0; i < 256; ++i) {
        if (!shown[static_cast<size_t>(i)]) continue;
        const u16 w = cells[static_cast<size_t>(i)];
        SpriteInfo s;
        s.index = i;
        s.bank = bank;
        s.colour = w >> 12;
        s.x = i % 16 * 16 + dx;
        s.y = i / 16 * 16 + kScreenDy + dy;
        s.tiles = {w & 0xfffu};
        out.push_back(std::move(s));
    }
}

void apply(std::array<Map, 2> &cells, const std::vector<Write> &step) {
    for (const Write &k : step) cells[static_cast<size_t>(k.layer)][static_cast<size_t>(k.cell)] = k.word;
}

// A tile object: as set up the area is the map's; then a state each time a
// step changes it.
void tile_states(std::span<const u8> p, const std::array<Map, 2> &maps, const std::array<int, 2> &banks, Piece &pc,
                 ObjectLook &l) {
    TileArea t = tile_area(p, *pc.so);
    pc.at = t.at;
    pc.layer = t.layer;
    pc.steps = std::move(t.steps);
    if (t.empty()) return;
    for (int r = t.r0; r <= t.r1; ++r)
        for (int c = t.c0; c <= t.c1; ++c) pc.area[static_cast<size_t>(r * 16 + c)] = true;
    std::array<Map, 2> cells = maps;
    auto state = [&] {
        std::vector<SpriteInfo> out;
        put_cells(out, cells[static_cast<size_t>(pc.layer)], pc.area, banks[static_cast<size_t>(pc.layer)], 0, 0);
        return out;
    };
    l.layer = pc.layer;
    l.states.push_back(state());
    pc.state_steps.push_back(0);
    for (size_t i = 0; i < pc.steps.size(); ++i) {
        bool changed = false;
        for (const Write &k : pc.steps[i]) {
            u16 &now = cells[static_cast<size_t>(k.layer)][static_cast<size_t>(k.cell)];
            changed |= k.layer == pc.layer && now != k.word;
            now = k.word;
        }
        if (changed) {
            l.states.push_back(state());
            pc.state_steps.push_back(static_cast<int>(i) + 1);
        }
    }
}

std::vector<SpriteInfo> frame_at(std::span<const u8> p, const FrameTables &t, u16 frame, u16 attr, int x, int y) {
    std::vector<SpriteInfo> out = frame_sprites(p, t, frame, attr);
    for (SpriteInfo &s : out) {
        s.x += x;
        s.y += y + kScreenDy;
    }
    return out;
}

// A sprite object's frame (record +4 into its slot's +8), drawn with its
// attribute (+2 into +6) at x, y (+6, +8); its depth +10 (into +0a). From type 2 on, its script (+22
// into +14) gives it the next frame a hit (5d72): a word under 8000 a frame;
// fffd y h its box; fffa a b c d a thing comes; fffe, ffff the end; any
// other a routine and its number.
void frame_states(std::span<const u8> p, const FrameTables &t, Piece &pc, ObjectLook &l) {
    const SceneObject &so = *pc.so;
    const u32 r = so.record;
    if (u64{r} + 12 > p.size()) return;
    pc.attr = word_at(p, r + 2);
    pc.depth = word_at(p, r + 10);
    auto add = [&](u16 frame, int steps) {
        l.states.push_back(frame_at(p, t, frame, pc.attr, so.x.value, so.y.value));
        pc.frames.push_back(frame);
        pc.state_steps.push_back(steps);
    };
    u16 frame = word_at(p, r + 4);
    if (frame) add(frame, 0);
    if (so.type < 2 || u64{r} + 26 > p.size()) return;
    u32 script = long_at(p, r + 22);
    int steps = 0;
    for (int n = 0; n < 1024 && script && u64{script} + 2 <= p.size(); ++n) {
        const u16 w = word_at(p, script);
        script += 2;
        if (w < 0x8000) {
            ++steps;
            if (w && w != frame) add(w, steps);
            frame = w;
        } else if (w >= 0xfffe) {
            break;
        } else {
            script += w == 0xfffd ? 4 : w == 0xfffa ? 8 : 2;
        }
    }
}

// What a fall's pictures show: the sprites and the cells of the objects it
// takes along, as they are now.
struct Group {
    std::array<Map, 2> cells;
    std::array<Mask, 2> shown{};
    struct Sprite {
        u32 slot = 0;
        int x = 0, y = 0;
        u16 frame = 0, attr = 0;
        int depth = 0;  // +0a: drawn from the far depth to the near one
        bool on = true;
    };
    std::vector<Sprite> sprites;  // by slot
    int fg_x = 0, fg_y = 0;       // the foreground's scroll (85c38, 85c3a)
    int changes = 0;              // the cells' writes so far

    std::vector<SpriteInfo> picture(std::span<const u8> p, const FrameTables &t, const std::array<int, 2> &banks) const {
        std::vector<SpriteInfo> out;
        // The nearest first (on top).
        std::vector<const Sprite *> near;
        for (const Sprite &s : sprites)
            if (s.on && s.frame) near.push_back(&s);
        std::stable_sort(near.begin(), near.end(), [](const Sprite *a, const Sprite *b) { return a->depth > b->depth; });
        for (const Sprite *s : near)
            for (SpriteInfo &k : frame_at(p, t, s->frame, s->attr, s->x, s->y)) out.push_back(std::move(k));
        put_cells(out, cells[1], shown[1], banks[1], -fg_x, -fg_y);
        put_cells(out, cells[0], shown[0], banks[0], 0, 0);
        return out;
    }
    // What tells two pictures apart.
    std::vector<int> key() const {
        std::vector<int> k = {fg_x, fg_y, changes};
        for (const Sprite &s : sprites) k.insert(k.end(), {s.x, s.y, s.frame, s.depth, s.on});
        return k;
    }
    Sprite *sprite(u32 slot) {
        for (Sprite &s : sprites)
            if (s.slot == slot) return &s;
        return nullptr;
    }
    void add(const Piece &pc, int state) {
        if (pc.layer >= 0) {
            for (size_t i = 0; i < 256; ++i) shown[static_cast<size_t>(pc.layer)][i] |= pc.area[i];
        } else if (!pc.frames.empty() && !sprite(pc.so->slot)) {
            const size_t k = static_cast<size_t>(std::clamp(state, 0, static_cast<int>(pc.frames.size()) - 1));
            sprites.push_back({pc.so->slot, pc.so->x.value, pc.so->y.value, pc.frames[k], pc.attr, pc.depth, true});
            std::sort(sprites.begin(), sprites.end(), [](const Sprite &a, const Sprite &b) { return a.slot < b.slot; });
        }
    }
    void clear(int layer, int cell) {
        if (layer < 0 || cell < 0) return;
        cells[static_cast<size_t>(layer)][static_cast<size_t>(cell)] = 0;
        shown[static_cast<size_t>(layer)][static_cast<size_t>(cell)] = true;
        ++changes;
    }
};

// A thing falling, as its routine runs it each frame.
struct Motion {
    SceneFall::Kind kind = SceneFall::Kind::Sprite;
    u32 slot = 0;
    u32 list = 0;     // where it reads on in the program ROM
    s32 y = 0;        // 16.16: the sprite's y, or the foreground's scroll
    s32 target = 0;   // ... till this
    u32 speed = 0;    // a frame
    s16 x = 0, dx = 0;  // the foreground's scroll x; the shake, every 4 frames
    bool done = false;
};

constexpr int kStateFrames = 40;   // how long `play` shows each state
constexpr int kFallFrames = 3600;  // the longest fall it plays
constexpr int kEndFrames = 60;     // ... and how long its end shows
constexpr int kAll = 1 << 20;      // all of a script's steps

// A sprite sinks (60e6): y goes on by the speed till the target, the sprite
// shaking every 4 frames; then its record goes on:
//   frame, y, depth, target    (frame under 8000)
//   8000+, dx, target          x moves by dx
//   ffff                       it goes
void sink_sprite(std::span<const u8> p, Group &g, Motion &m, int frame) {
    Group::Sprite *s = g.sprite(m.slot);
    if (!s || u64{m.list} + 8 > p.size()) {
        m.done = true;
        return;
    }
    const u32 next = static_cast<u32>(m.y) + m.speed;
    if (next < static_cast<u32>(m.target)) {
        m.y = static_cast<s32>(next);
        if ((frame & 3) == 0) {
            s->x = static_cast<s16>(s->x - m.dx);
            m.dx = static_cast<s16>(-m.dx);
        }
    } else {
        const u16 w = word_at(p, m.list);
        if (!(w & 0x8000)) {
            s->frame = w;
            s->depth = word_at(p, m.list + 4);
            m.y = static_cast<s32>((u32{word_at(p, m.list + 2)} << 16) | (static_cast<u32>(m.y) & 0xffff));
            m.target = static_cast<s32>(u32{word_at(p, m.list + 6)} << 16);
            m.list += 8;
        } else if (w != 0xffff) {
            s->x = static_cast<s16>(s->x + static_cast<s16>(word_at(p, m.list + 2)));
            m.target = static_cast<s32>(u32{word_at(p, m.list + 4)} << 16);
            m.list += 6;
        } else {
            s->on = false;
            m.done = true;
        }
    }
    s->y = static_cast<s16>(static_cast<u32>(m.y) >> 16);
}

// The foreground sinks (6198): its scroll y goes down by the speed till the
// target, the layer shaking every 4 frames; then the record goes on:
//   address.l, n, target       n + 1 cells from the address go to 0
// a target of 0 the end.
void sink_layer(std::span<const u8> p, Group &g, Motion &m, int frame) {
    if (u64{m.list} + 8 > p.size()) {
        m.done = true;
        return;
    }
    const s32 next = m.y - static_cast<s32>(m.speed);
    if (next > m.target) {
        m.y = next;
        g.fg_y = static_cast<s16>(static_cast<u32>(m.y) >> 16);
        if ((frame & 3) == 0) {
            m.x = static_cast<s16>(m.x - m.dx);
            g.fg_x = m.x;
            m.dx = static_cast<s16>(-m.dx);
        }
        return;
    }
    const u32 a = long_at(p, m.list);
    const int n = word_at(p, m.list + 4);
    for (int i = 0; i <= n; ++i) g.clear(layer_at(a + 2 * static_cast<u32>(i)), cell_at(a + 2 * static_cast<u32>(i)));
    const u16 to = word_at(p, m.list + 6);
    m.list += 8;
    m.target = static_cast<s32>(u32{to} << 16);
    if (!to) m.done = true;
}

// The cells the foreground's fall clears, from its record's list on: to
// show them from the start.
void show_cleared(std::span<const u8> p, Group &g, u32 list) {
    for (int n = 0; n < 256 && u64{list} + 8 <= p.size(); ++n, list += 8) {
        const u32 a = long_at(p, list);
        const int count = word_at(p, list + 4);
        for (int i = 0; i <= count; ++i) {
            const u32 at = a + 2 * static_cast<u32>(i);
            if (layer_at(at) >= 0 && cell_at(at) >= 0) g.shown[static_cast<size_t>(layer_at(at))][static_cast<size_t>(cell_at(at))] = true;
        }
        if (!word_at(p, list + 6)) break;
    }
}

// Starts a fall (6164, 6206, 625a) from its record:
//   Sprite:    frame, y, depth, target, dx, speed, then its list
//   PutTiles:  tiles.l, dx, speed, target, then its list; the tiles go in
//              from the object's place as a script step's do (words under
//              8000; fffb n: n bytes on)
//   Tiles:     dx, speed, target, then its list
std::optional<Motion> start(std::span<const u8> p, Group &g, const SceneFall::Start &st, const Piece *pc) {
    Motion m;
    m.kind = st.kind;
    m.slot = st.slot;
    u32 r = st.record;
    if (u64{r} + 14 > p.size()) return std::nullopt;
    if (st.kind == SceneFall::Kind::Sprite) {
        Group::Sprite *s = g.sprite(st.slot);
        if (!s) return std::nullopt;
        s->frame = word_at(p, r);
        s->y = static_cast<s16>(word_at(p, r + 2));
        s->depth = word_at(p, r + 4);
        m.y = static_cast<s32>(u32{word_at(p, r + 2)} << 16);
        m.target = static_cast<s32>(u32{word_at(p, r + 6)} << 16);
        m.dx = static_cast<s16>(word_at(p, r + 8));
        m.speed = word_at(p, r + 10);
        m.list = r + 12;
        return m;
    }
    if (st.kind == SceneFall::Kind::PutTiles) {
        if (!pc || pc->layer < 0) return std::nullopt;
        u32 tiles = long_at(p, r), a = pc->at;
        for (int n = 0; n < 4096 && u64{tiles} + 2 <= p.size(); ++n) {
            const u16 w = word_at(p, tiles);
            tiles += 2;
            if (!(w & 0x8000)) {
                if (const int cell = cell_at(a); cell >= 0) {
                    g.cells[static_cast<size_t>(layer_at(a))][static_cast<size_t>(cell)] = w;
                    g.shown[static_cast<size_t>(layer_at(a))][static_cast<size_t>(cell)] = true;
                    ++g.changes;
                }
                a += 2;
            } else if (w == 0xfffb) {
                a += static_cast<u32>(static_cast<s16>(word_at(p, tiles)));
                tiles += 2;
            } else {
                break;
            }
        }
        r += 4;
    }
    m.dx = static_cast<s16>(word_at(p, r));
    m.speed = word_at(p, r + 2);
    m.target = static_cast<s32>(u32{word_at(p, r + 4)} << 16);
    m.list = r + 6;
    show_cleared(p, g, m.list);
    return m;
}

// Adds a fall's pictures to `out`, frame by frame, from the group as it is
// at its start (`motions` started); merged while nothing changes.
void play_fall(std::span<const u8> p, const FrameTables &t, const std::array<int, 2> &banks, Group &g,
               std::vector<Motion> &motions, std::vector<LookFrame> &out) {
    std::vector<int> last;
    auto add = [&] {
        std::vector<int> k = g.key();
        if (!out.empty() && k == last) {
            ++out.back().frames;
            return;
        }
        last = std::move(k);
        out.push_back({g.picture(p, t, banks), 1});
    };
    out.push_back({g.picture(p, t, banks), 1});
    last = g.key();
    for (int f = 1; f <= kFallFrames; ++f) {
        if (std::all_of(motions.begin(), motions.end(), [](const Motion &m) { return m.done; })) break;
        // The game moves the sprites before the tile objects each frame.
        for (Motion &m : motions)
            if (!m.done && m.kind == SceneFall::Kind::Sprite) sink_sprite(p, g, m, f);
        for (Motion &m : motions)
            if (!m.done && m.kind != SceneFall::Kind::Sprite) sink_layer(p, g, m, f);
        add();
    }
    out.back().frames += kEndFrames;
}
}  // namespace

// The layers as a scene's setup leaves them: the maps it copies (55c2,
// 55f6), and where it copies none, the scene's before's. Then what falls
// (SceneInfo::falls): the object that starts a fall (its trigger, else its
// first slot's) plays its states with what goes with it, then the fall as
// the game's frames have it; each of the others plays its own.
std::vector<ObjectLook> object_looks(const std::vector<SceneInfo> &scenes, int scene, std::span<const u8> program,
                                     const FrameTables &t, const std::array<int, 2> &banks) {
    std::vector<ObjectLook> out;
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) return out;
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    std::array<Map, 2> maps{};
    for (int layer = 0; layer < 2; ++layer)
        for (int s = scene; s >= 0; --s) {
            const std::vector<SceneMap> &m = scenes[static_cast<size_t>(s)].maps;
            const auto it = std::find_if(m.begin(), m.end(), [&](const SceneMap &k) { return k.layer == layer; });
            if (it == m.end()) continue;
            if (u64{it->address} + 0x200 <= program.size())
                for (size_t i = 0; i < 256; ++i) maps[static_cast<size_t>(layer)][i] = word_at(program, it->address + 2 * i);
            break;
        }
    std::vector<Piece> pieces(sc.objects.size());
    for (size_t i = 0; i < sc.objects.size(); ++i) {
        ObjectLook &l = out.emplace_back();
        Piece &pc = pieces[i];
        pc.so = &sc.objects[i];
        if (pc.so->tiles) tile_states(program, maps, banks, pc, l);
        else frame_states(program, t, pc, l);
    }
    auto piece = [&](u32 slot) -> int {
        for (size_t i = 0; i < pieces.size(); ++i)
            if (pieces[i].so->slot == slot) return static_cast<int>(i);
        return -1;
    };
    // The cells a piece's state has, on the maps.
    auto cells_at = [&](std::array<Map, 2> &cells, const Piece &pc, int steps) {
        for (int i = 0; i < steps && i < static_cast<int>(pc.steps.size()); ++i) apply(cells, pc.steps[static_cast<size_t>(i)]);
    };
    auto run = [&](const SceneFall &f, const std::vector<int> &members, int lead, bool with_states) {
        std::vector<LookFrame> frames;
        // Each piece's steps as the fall starts: the trigger's all (it's
        // done), then those the block runs.
        std::vector<int> done(pieces.size(), 0);
        if (lead >= 0 && f.trigger == pieces[static_cast<size_t>(lead)].so->slot) done[static_cast<size_t>(lead)] = kAll;
        for (const auto &[slot, n] : f.steps)
            if (const int k = piece(slot); k >= 0 && done[static_cast<size_t>(k)] < kAll) done[static_cast<size_t>(k)] += n;
        if (with_states && lead >= 0) {
            const Piece &pl = pieces[static_cast<size_t>(lead)];
            for (size_t s = 0; s < pl.state_steps.size(); ++s) {
                if (s > 0 && pl.state_steps[s] > done[static_cast<size_t>(lead)]) break;
                Group g;
                g.cells = maps;
                cells_at(g.cells, pl, pl.state_steps[s]);
                g.add(pl, static_cast<int>(s));
                for (int k : members) g.add(pieces[static_cast<size_t>(k)], 0);
                frames.push_back({g.picture(program, t, banks), s ? kStateFrames : kStateFrames * 3 / 2});
            }
        }
        Group g;
        g.cells = maps;
        std::vector<int> all = members;
        if (lead >= 0) all.insert(all.begin(), lead);
        for (int k : all) {
            const Piece &pc = pieces[static_cast<size_t>(k)];
            cells_at(g.cells, pc, done[static_cast<size_t>(k)]);
            int state = 0;
            for (size_t s = 0; s < pc.state_steps.size(); ++s)
                if (pc.state_steps[s] <= done[static_cast<size_t>(k)]) state = static_cast<int>(s);
            g.add(pc, state);
        }
        for (const auto &[slot, script] : f.cleared)
            if (const int k = piece(slot); k >= 0) {
                const Piece &pc = pieces[static_cast<size_t>(k)];
                const u32 s = script ? script : long_at(program, pc.so->record + 14);
                const std::vector<std::vector<Write>> steps = script_steps(program, s, pc.at);
                for (const Write &w : steps.front()) g.clear(w.layer, w.cell);
            }
        for (u32 slot : f.removed)
            if (Group::Sprite *s = g.sprite(slot)) s->on = false;
        std::vector<Motion> motions;
        for (const SceneFall::Start &st : f.starts) {
            const int k = piece(st.slot);
            if (std::find(all.begin(), all.end(), k) == all.end()) continue;
            if (auto m = start(program, g, st, k >= 0 ? &pieces[static_cast<size_t>(k)] : nullptr)) motions.push_back(*m);
        }
        play_fall(program, t, banks, g, motions, frames);
        return frames;
    };
    std::vector<bool> leads(pieces.size());
    for (const SceneFall &f : sc.falls) {
        std::vector<int> members;
        auto take = [&](u32 slot) {
            const int k = piece(slot);
            if (k >= 0 && std::find(members.begin(), members.end(), k) == members.end()) members.push_back(k);
        };
        for (const SceneFall::Start &st : f.starts) take(st.slot);
        for (const auto &c : f.cleared) take(c.first);
        for (const auto &s : f.steps) take(s.first);
        for (u32 slot : f.removed) take(slot);
        int lead = f.trigger ? piece(f.trigger) : -1;
        if (lead < 0 && !members.empty()) lead = members.front();
        if (lead < 0) continue;
        members.erase(std::remove(members.begin(), members.end(), lead), members.end());
        ObjectLook &ll = out[static_cast<size_t>(lead)];
        if (!leads[static_cast<size_t>(lead)]) {
            leads[static_cast<size_t>(lead)] = true;
            ll.play = run(f, members, lead, true);
            ll.falls = true;
            for (int k : members) ll.with.push_back(pieces[static_cast<size_t>(k)].so->record);
        }
        for (int k : members) {
            ObjectLook &l = out[static_cast<size_t>(k)];
            if (leads[static_cast<size_t>(k)] || l.lead) continue;
            l.lead = pieces[static_cast<size_t>(lead)].so->record;
            const bool moves = std::any_of(f.starts.begin(), f.starts.end(), [&](const SceneFall::Start &st) {
                return st.slot == pieces[static_cast<size_t>(k)].so->slot;
            });
            if (!moves) continue;
            // Its own fall, alone: its states, then how it goes down.
            SceneFall own;
            own.trigger = pieces[static_cast<size_t>(k)].so->slot;
            for (const SceneFall::Start &st : f.starts)
                if (st.slot == pieces[static_cast<size_t>(k)].so->slot) own.starts.push_back(st);
            l.falls = true;
            l.play.clear();
            for (size_t s = 0; s < l.states.size(); ++s) l.play.push_back({l.states[s], s ? kStateFrames : kStateFrames * 3 / 2});
            for (LookFrame &fr : run(own, {}, k, false)) l.play.push_back(std::move(fr));
        }
    }
    // The rest: their states, each a while.
    for (ObjectLook &l : out)
        if (l.play.empty() && l.states.size() > 1)
            for (size_t s = 0; s < l.states.size(); ++s) l.play.push_back({l.states[s], s ? kStateFrames : kStateFrames * 3 / 2});
    return out;
}

// An enemy's slot as the object draw routine reads it: its frame at +08,
// its attribute and colour at +06, x and y at +18 and +1c; its sprites are
// 16 by 16 tiles.
std::vector<LivePicture> enemy_pictures(const RamView &ram, std::span<const u8> p, const FrameTables &t) {
    std::vector<LivePicture> out;
    const auto word = [&](u32 a) { return static_cast<u16>((ram.byte(a) << 8) | ram.byte(a + 1)); };
    for (int i = 0; i < ram::kEnemyCount; ++i) {
        const u32 slot = ram::kEnemySlots + static_cast<u32>(i) * ram::kSlotSize;
        const int type = ram.byte(slot);
        if (type == 0 || type >= 0x50) continue;
        const std::vector<SpriteInfo> parts = frame_at(p, t, word(slot + 0x08), word(slot + 0x06),
                                                       static_cast<s16>(word(slot + 0x18)), static_cast<s16>(word(slot + 0x1c)));
        LivePicture l;
        l.slot = slot;
        l.type = type;
        l.x = static_cast<s16>(word(slot + 0x18));
        l.y = static_cast<s16>(word(slot + 0x1c)) + kScreenDy;
        l.x0 = l.x1 = l.x;
        l.y0 = l.y1 = l.y;
        for (size_t k = 0; k < parts.size(); ++k) {
            const SpriteInfo &s = parts[k];
            l.x0 = k ? std::min(l.x0, s.x) : s.x, l.y0 = k ? std::min(l.y0, s.y) : s.y;
            l.x1 = std::max(k ? l.x1 : s.x, s.x + 16 * s.w), l.y1 = std::max(k ? l.y1 : s.y, s.y + 16 * s.h);
        }
        l.parts = parts;
        out.push_back(l);
    }
    return out;
}

SlotsBefore slots_before(const RamView &ram) {
    SlotsBefore b;
    b.script = static_cast<u32>(ram.byte(ram::kScript) << 24 | ram.byte(ram::kScript + 1) << 16 |
                                ram.byte(ram::kScript + 2) << 8 | ram.byte(ram::kScript + 3));
    for (int i = 0; i < ram::kEnemyCount; ++i)
        b.types[static_cast<size_t>(i)] = ram.byte(ram::kEnemySlots + static_cast<u32>(i) * ram::kSlotSize);
    return b;
}

// A slot holds an enemy while its type is 01-4f (the loop at 184ee). One
// that came in during a frame came from a spawn the script ran in it, if it
// ran any (its step moved on): from the step it was at, on through spawns
// that don't wait, go-tos and either way of an If, to a wait or a spawn
// that waits (18324). A spawn (184b4) puts the enemy where its moves begin
// (01: x and y), so of those of its type, the nearest is its own; the moves
// it is on (its +34) settle the rest.
std::vector<Birth> births(const RamView &ram, std::span<const u8> p, const SlotsBefore &before) {
    std::vector<Birth> out;
    const auto word = [&](u32 a) { return static_cast<u16>((ram.byte(a) << 8) | ram.byte(a + 1)); };
    const auto on = [](int type) { return type > 0 && type < 0x50; };
    for (int i = 0; i < ram::kEnemyCount; ++i) {
        const u32 slot = ram::kEnemySlots + static_cast<u32>(i) * ram::kSlotSize;
        const int type = ram.byte(slot);
        if (on(type) && type != before.types[static_cast<size_t>(i)]) out.push_back({slot, 0});
    }
    const u32 script = static_cast<u32>(word(ram::kScript) << 16 | word(ram::kScript + 2));
    if (out.empty() || script == before.script) return out;
    std::vector<u32> spawns, work{before.script};
    std::vector<u32> seen;
    while (!work.empty() && seen.size() < 64) {
        u32 a = work.back();
        work.pop_back();
        while (a && a % 2 == 0 && u64{a} + 10 <= p.size() && std::find(seen.begin(), seen.end(), a) == seen.end() &&
               seen.size() < 64) {
            seen.push_back(a);
            const u8 op = p[a];
            if (op == 0 || op == 0xf1) break;
            if (op < 0x80) {
                spawns.push_back(a);
                if (p[a + 1]) break;
                a += 6;
            } else if (op < 0xf1) {
                a = long_at(p, a + 2);
            } else if (op == 0xf2 || op == 0xf3) {
                work.push_back(long_at(p, a + 6));
                a += 10;
            } else {
                work.push_back(long_at(p, a + 2));
                a += 6;
            }
        }
    }
    std::vector<bool> used(spawns.size());
    for (Birth &b : out) {
        const int type = ram.byte(b.slot);
        const int x = static_cast<s16>(word(b.slot + 0x18)), y = static_cast<s16>(word(b.slot + 0x1c));
        const u32 moves = static_cast<u32>(word(b.slot + 0x34) << 16 | word(b.slot + 0x36));
        long best = -1;
        u64 least = ~u64{0};
        for (size_t k = 0; k < spawns.size(); ++k) {
            const u32 s = spawns[k];
            if (used[k] || p[s] != type) continue;
            const u32 m = long_at(p, s + 2);
            u64 d = 0;
            if (u64{m} + 12 <= p.size() && p[m] == 1)
                d = static_cast<u64>(std::abs(x - static_cast<s16>(word_at(p, m + 4))) +
                                     std::abs(y - static_cast<s16>(word_at(p, m + 8))))
                    << 32;
            d += moves >= m ? moves - m : 0xffffffffu;
            if (d < least) least = d, best = static_cast<long>(k);
        }
        if (best < 0) continue;
        used[static_cast<size_t>(best)] = true;
        b.step = spawns[static_cast<size_t>(best)];
    }
    return out;
}

// A tile object moved by whole cells: in each row of its area the block
// of its cells comes out and goes in again dc cells on (the cells it moves
// over close up behind it), then the same in each column, dr cells on; its
// box and the place in video RAM its script writes from go along. The
// whole map is written, and the fields, changed or not: written over an
// earlier move of the same drag, they put back what that one changed.
bool move_tile_object(std::span<const u8> p, int scene, int object, int dx, int dy, ScriptWrites &out,
                      std::string &error) {
    const std::vector<SceneInfo> scenes = find_scenes(p);
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) {
        error = "There is no such scene.";
        return false;
    }
    const SceneInfo &sc = scenes[static_cast<size_t>(scene)];
    if (object < 0 || object >= static_cast<int>(sc.objects.size()) || !sc.objects[static_cast<size_t>(object)].tiles) {
        error = "That object isn't one of the scene's tile objects.";
        return false;
    }
    const SceneObject &so = sc.objects[static_cast<size_t>(object)];
    const TileArea t = tile_area(p, so);
    if (t.empty()) {
        error = "That object's cells weren't found.";
        return false;
    }
    const SceneMap *map = nullptr;
    for (int s = scene; s >= 0 && !map; --s)
        for (const SceneMap &m : scenes[static_cast<size_t>(s)].maps)
            if (m.layer == t.layer) map = &m;
    if (!map || map->w != 16 || map->h != 16 || u64{map->address} + 0x200 > p.size()) {
        error = "No scene before it puts a map in that object's layer.";
        return false;
    }
    const auto cells = [](int px) { return static_cast<int>(std::lround(px / 16.0)); };
    const int dc = std::clamp(cells(dx), -t.c0, 15 - t.c1), dr = std::clamp(cells(dy), -t.r0, 15 - t.r1);
    const u32 at = t.at + static_cast<u32>(dr * 64 + dc * 2);
    if (layer_at(at) != t.layer) {
        error = "Its script would write outside its layer there.";
        return false;
    }
    Map m;
    for (size_t i = 0; i < 256; ++i) m[i] = word_at(p, map->address + 2 * static_cast<u32>(i));
    // A run of 16 cells (a row or a column): the block from..to goes by.
    const auto shift = [](std::array<u16, 16> run, int from, int to, int by) {
        std::vector<u16> v(run.begin(), run.end());
        const std::vector<u16> block(v.begin() + from, v.begin() + to + 1);
        v.erase(v.begin() + from, v.begin() + to + 1);
        v.insert(v.begin() + from + by, block.begin(), block.end());
        std::copy(v.begin(), v.end(), run.begin());
        return run;
    };
    for (int r = t.r0; r <= t.r1 && dc; ++r) {
        std::array<u16, 16> run;
        for (int c = 0; c < 16; ++c) run[static_cast<size_t>(c)] = m[static_cast<size_t>(r * 16 + c)];
        run = shift(run, t.c0, t.c1, dc);
        for (int c = 0; c < 16; ++c) m[static_cast<size_t>(r * 16 + c)] = run[static_cast<size_t>(c)];
    }
    for (int c = t.c0 + dc; c <= t.c1 + dc && dr; ++c) {
        std::array<u16, 16> run;
        for (int r = 0; r < 16; ++r) run[static_cast<size_t>(r)] = m[static_cast<size_t>(r * 16 + c)];
        run = shift(run, t.r0, t.r1, dr);
        for (int r = 0; r < 16; ++r) m[static_cast<size_t>(r * 16 + c)] = run[static_cast<size_t>(r)];
    }
    out = {};
    ScriptWrites::Write cells_out{map->address, {}};
    for (u16 w : m) cells_out.bytes.insert(cells_out.bytes.end(), {static_cast<u8>(w >> 8), static_cast<u8>(w)});
    out.writes.push_back(std::move(cells_out));
    const auto word = [&](const RomValue &v, int value) {
        const u16 w = static_cast<u16>(value);
        out.writes.push_back({v.address, {static_cast<u8>(w >> 8), static_cast<u8>(w)}});
    };
    word(so.x, so.x.value + 16 * dc);
    word(so.y, so.y.value + 16 * dr);
    out.writes.push_back({so.record + 18, {static_cast<u8>(at >> 24), static_cast<u8>(at >> 16), static_cast<u8>(at >> 8),
                                           static_cast<u8>(at)}});
    return true;
}

// A scene's setup loads its colours into the palette's buffer (5554):
//   lea table, a0; move.b $85c28, d0; andi.l #$ff, d0; mulu.w #$600, d0
// (or from the editor's block: scene_tables())
// its first 100 words over the buffer's first, the next 200 over its words
// 200 to 3ff; the rest of the buffer is as the game's start loads it (7b6:
// lea table, a0; lea $86c5c, a1; lea $85c3e, a2). The buffer goes to the
// palette RAM in four parts of 100 words (1108: lea $86c5c, a0; then lea
// part, a1; move.w #$7f, d0; move.l (a0)+, (a1)+; dbra d0, ... each).
std::vector<int> scene_palette(std::span<const u8> p, int scene) {
    // The table: the game's, or that of the editor's block (scene_tables()).
    const std::optional<SceneTables> t = scene_tables(p);
    static constexpr std::array<int, 18> kStart = {0x41, 0xf9, -1, -1, -1, -1, 0x43, 0xf9, 0x00,
                                                   0x08, 0x6c, 0x5c, 0x45, 0xf9, 0x00, 0x08, 0x5c, 0x3e};
    static constexpr std::array<int, 12> kUpload = {0x41, 0xf9, 0x00, 0x08, 0x6c, 0x5c, 0x43, 0xf9, -1, -1, -1, -1};
    const auto start = find(p, kStart);
    if (!t || !start || scene < 0 || static_cast<size_t>(scene) >= t->colours.size()) return {};
    const u32 table = t->colours[static_cast<size_t>(scene)], first = long_at(p, *start + 2);
    std::optional<size_t> upload;
    for (auto at = find(p, kUpload); at && !upload; at = find(p, kUpload, *at + 2)) {
        bool parts = true;
        for (size_t k = 0; k < 4; ++k)
            parts &= word_at(p, *at + 6 + 16 * k) == 0x43f9 && word_at(p, *at + 12 + 16 * k) == 0x303c &&
                     word_at(p, *at + 14 + 16 * k) == 0x007f && word_at(p, *at + 16 + 16 * k) == 0x22d8;
        if (parts) upload = *at;
    }
    if (!upload || u64{table} + 0x600 > p.size() || u64{first} + 0x800 > p.size()) return {};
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
    for (size_t a = 0; u64{a} + 14 <= p.size(); a += 2) {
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
    for (int n = 0; n < 64 && u64{at} + 8 <= p.size(); ++n, at += 8) {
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
        const u32 code = sprite_code(word_at(p, at + 6), t.tiles);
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
    case 0x33:
        return {"frames to its next bullet", 0, S::Number,
                "Of an enemy that fires a bullet list (01a2c4, the list at +50): at 0 the list's next entry is fired, "
                "and its wait put here."};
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
        return {"what it stands on (in work RAM), or its bullet list", 4, S::Hex,
                "A flags byte of another thing: when its bit 2 is set (it broke), this one falls. An enemy that "
                "fires a bullet list (01a2c4) has the list here: 10 bytes an entry (type, wait, dx, dy, x speed, "
                "y speed); type 0 ends it, 80 and up goes on at the list whose long is 2 bytes on."};
    default: return {};
    }
}

// The fired and falling things' slots are laid out as the enemies' are
// (the draw routine reads them all alike); what moves them is their own.
SlotField thing_field(int table, int offset) {
    using S = SlotField::Shown;
    switch (offset) {
    case 0x00:
        if (table == 1)
            return {"type", 0, S::Hex,
                    "04 to 40, a multiple of 4: a long of the handler table at 18814 (04: an enemy's bullet, from "
                    "18880)."};
        return {"type", 0, S::Hex};
    case 0x01:
        if (table == 3) return {"flags", 0, S::Hex, "Bit 2: it's been shot to pieces (what stands on it falls)."};
        return {"flags", 0, S::Hex};
    case 0x06: case 0x07: case 0x08: case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x18: case 0x1c:
    case 0x24: case 0x28:
        return enemy_field(offset);
    // What falls, and what's thrown in an arc (08, 18a78), move alike.
    case 0x20: if (table <= 2) return {"fall speed", 4, S::Fixed, "Added to y each frame, with y speed (and +2c)."}; break;
    case 0x2c: if (table <= 2) return {"more y speed", 4, S::Fixed, "Added to y each frame, with y speed and fall speed."}; break;
    case 0x3c: if (table <= 2) return {"weight", 4, S::Fixed, "Added to its fall speed each frame."}; break;
    case 0x38: if (table == 2) return {"where it lands", 0, S::Number, "It falls until its y passes this."}; break;
    case 0x46: case 0x48: case 0x4a: if (table == 1 || table == 3) return enemy_field(offset); break;
    case 0x40:
        if (table == 1) return {"points", 4, S::Bcd, "Added to the score of the player who shoots it."};
        if (table == 2) return {"points", 4, S::Bcd, "Added to the score of the player who picks it up (15130)."};
        return {"points", 4, S::Bcd};
    case 0x44: case 0x4c: if (table == 3) return enemy_field(offset); break;
    default: break;
    }
    return {};
}

// The routine that queues a sound code (d0) for the sound board, when the
// queue has room (in some versions, only codes 12 and 1e while no game is
// on):
//   cmpi.w  #16, count     0c79 0010 xxxx xxxx
//   bcc.s   full           64xx
//   cmpi.w  #$12, d0       0c40 0012
// It is called as
//   move.w  #code, d0      303c cccc   (or moveq #code, d0: 70cc)
//   (moves of numbers into the object at a0: 117c/317c iiii dddd)
//   jsr     routine        4eb9 xxxx xxxx
SoundCalls find_sound_calls(std::span<const u8> p) {
    SoundCalls out;
    for (u32 a = 0; u64{a} + 14 <= p.size(); a += 2) {
        if (word_at(p, a) == 0x0c79 && word_at(p, a + 2) == 0x0010 && p[a + 8] == 0x64 && word_at(p, a + 10) == 0x0c40 &&
            word_at(p, a + 12) == 0x0012) {
            out.routine = a;
            break;
        }
    }
    if (!out.routine) return out;
    for (u32 a = 6; u64{a} + 6 <= p.size(); a += 2) {
        if (word_at(p, a) != 0x4eb9 || long_at(p, a + 2) != out.routine) continue;
        u32 at = a;
        while (at >= 6 && (word_at(p, at - 6) == 0x117c || word_at(p, at - 6) == 0x317c)) at -= 6;
        int code = -1;
        if (at >= 4 && word_at(p, at - 4) == 0x303c) code = word_at(p, at - 2) & 0xff;
        else if (at >= 2 && p[at - 2] == 0x70) code = p[at - 1];
        if (code >= 0) out.calls[code].push_back(a);
    }
    // move.w #n, d0; bra.b to a call shared by a few (the bosses' music, 15f82).
    for (u32 a = 0; u64{a} + 6 <= p.size(); a += 2) {
        if (word_at(p, a) != 0x303c || p[a + 4] != 0x60 || p[a + 5] == 0 || p[a + 5] == 0xff) continue;
        const u32 to = a + 6 + static_cast<u32>(static_cast<s8>(p[a + 5]));
        if (word_at(p, to) == 0x4eb9 && long_at(p, to + 2) == out.routine) out.calls[word_at(p, a + 2) & 0xff].push_back(to);
    }
    for (auto &[code, at] : out.calls) std::sort(at.begin(), at.end());
    return out;
}

}  // namespace tad::bloodbro
