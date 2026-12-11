// SPDX-License-Identifier: GPL-3.0-or-later
// Native mode's four or six players: two or three pairs, each the
// program's own two players, a cowboy and an Indian (players 1, 3 and 5
// are player 1 to the program, 2, 4 and 6 player 2). The board keeps a pair's RAM in a bank of
// its own (Board::kPairPort); the code here, put in the program's native
// room, runs the program's routines for players once for each pair, and has
// its tests of who hit what look at all of them. Every place is found in the
// dump by its code, as the program has it; nothing is taken from the ROMs.
#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <set>

#include "boards/bloodbro/bloodbro_game.h"
#include "cpu/m68k/m68k.h"

namespace tad::bloodbro {

namespace {

// The board's native ports (bloodbro.h).
constexpr u32 kPairPort = 0xe0010;    // the pair the RAM holds
constexpr u32 kPairsLive = 0xe0012;   // a byte: bit n, pair n has something going; bit 7, pair 1 or 2 has
constexpr u32 kPairWindow = 0xb0000;  // pair n's 080000-081fff at +n x 2000
constexpr u32 kPairWindowSize = 0x2000;
constexpr u32 kWindowOffset = kPairWindow - 0x80000;

// A player's RAM: the two players with their shots, 0x6c0 bytes each.
constexpr u32 kPlayer1 = 0x80820, kPlayer2 = 0x80ee0, kPlayersEnd = 0x815a0;
constexpr u32 kHitBy = 0x85c1c;  // the player the points go to (14f5e)
constexpr u32 kHudTop = 0x8d880;  // the text layer's top line (1UP, TOP, 2UP)
// Each player's number on the HUD in its colour (kTints), of the text
// layer's palettes: 1 blue (1UP's), 5 red, 4 green, 2 yellow (2UP's), 3
// magenta, 6 cyan (the ball and the stick in their side's, 1 or 2, and
// 1UP's and 2UP's own letters not used: they have pens the others don't).
// Players 1 and 2 are blue and red.
constexpr std::array<u32, 6> kTextColour = {0x1000, 0x5000, 0x4000, 0x2000, 0x3000, 0x6000};
// A grey one (white to 999): a player's in a grey colour of its own.
constexpr u32 kGreyText = 0x7000;
// Each tint's channels: bit 0 red, 1 green, 2 blue.
constexpr std::array<int, 6> kTintChannels = {4, 1, 2, 3, 5, 6};
// RAM of the board's that nothing else uses: palette RAM past the pens any
// layer reads (bank 3's, 768-1023, at 08ee00; the sprites' banks go to
// 767). The palettes as last seen are at 08ee00-08ee5f (the sprites, below);
// here, a byte set while the HUD draws for the attract screens, and each
// player's score as the last game ended (a long each); at a scene's end,
// the pairs whose players are out (bit n, pair n) and the frames since the
// first of them was (the scene ends once each one walking is out).
constexpr u32 kAttract = 0x8ee60, kKept = 0x8ee64, kOut = 0x8ee7c, kOutWait = 0x8ee7d;
// At most this many frames from the first pair out to the scene's end.
constexpr u32 kOutMost = 120;

// The block: kSixMagic, the players' count and the patches' (a byte each;
// a count of 0 is six, from before there were four) and the block's size
// (a long), then each patch (where, how long, then the bytes it had), then
// the code. The code begins with players 3 to 6's looks: kLooksMagic, then
// each one's character and tint, a byte each (a block from before they had
// them has none: they look as six_look() says); then, if one has a colour
// of its own (kCustom), kOwnMagic and each one's colour, 0xRGB, a word
// each.
constexpr std::array<u8, 6> kSixMagic = {'T', 'A', 'D', 'S', 'I', 'X'};
constexpr u32 kSixHead = 12, kSixPatch = 24, kSixMost = 16;
constexpr std::array<u8, 4> kLooksMagic = {'L', 'O', 'O', 'K'};
constexpr u32 kLooksSize = 12;
constexpr std::array<u8, 4> kOwnMagic = {'O', 'W', 'N', 'C'};
constexpr u32 kOwnSize = 12;

u16 word_at(std::span<const u8> p, u32 a) { return u64{a} + 1 < p.size() ? static_cast<u16>(p[a] << 8 | p[a + 1]) : 0; }
u32 long_at(std::span<const u8> p, u32 a) { return static_cast<u32>(word_at(p, a)) << 16 | word_at(p, a + 2); }

// Whether `p` has `pattern` at `a` (-1: any byte).
bool at(std::span<const u8> p, u32 a, std::initializer_list<int> pattern) {
    if (a + pattern.size() > p.size()) return false;
    u32 i = a;
    for (const int b : pattern)
        if (b >= 0 && p[i++] != b) return false;
        else if (b < 0) ++i;
    return true;
}

// The even places of the PCB's program with `pattern`.
std::vector<u32> find_all(std::span<const u8> p, std::initializer_list<int> pattern) {
    std::vector<u32> out;
    const u32 end = static_cast<u32>(std::min<size_t>(p.size(), kPcbProgramEnd));
    for (u32 a = 0; a + pattern.size() <= end; a += 2)
        if (at(p, a, pattern)) out.push_back(a);
    return out;
}

u32 branch_word(std::span<const u8> p, u32 a) { return a + 2 + static_cast<u32>(static_cast<s32>(static_cast<s16>(word_at(p, a + 2)))); }

// 68000 code at `origin`: the instructions the hooks need, with labels for
// word branches.
class Asm {
public:
    explicit Asm(u32 origin) : origin_(origin) {}
    u32 here() const { return origin_ + static_cast<u32>(code.size()); }
    void w(u32 v) {
        code.push_back(static_cast<u8>(v >> 8));
        code.push_back(static_cast<u8>(v));
    }
    void l(u32 v) {
        w(v >> 16);
        w(v & 0xffff);
    }
    void bytes(std::span<const u8> b) { code.insert(code.end(), b.begin(), b.end()); }
    int label() {
        at_.push_back(0);
        return static_cast<int>(at_.size()) - 1;
    }
    void bind(int label) { at_[static_cast<size_t>(label)] = here(); }
    // bra.w, bsr.w, Bcc.w (op 6x00) and dbra (51c8 + the register): the
    // displacement from the word after the opcode.
    void branch(u32 op, int label) {
        w(op);
        fixes_.push_back({code.size(), label});
        w(0);
    }
    void resolve() {
        for (const auto &[i, label] : fixes_) {
            const u32 from = origin_ + static_cast<u32>(i);
            const u32 d = at_[static_cast<size_t>(label)] - from;
            code[i] = static_cast<u8>(d >> 8);
            code[i + 1] = static_cast<u8>(d);
        }
    }

    // The instructions, as they're used here.
    void jsr(u32 a) { w(0x4eb9), l(a); }
    void jmp(u32 a) { w(0x4ef9), l(a); }
    void rts() { w(0x4e75); }
    void nop() { w(0x4e71); }
    void pick(int pair) { w(0x33fc), w(static_cast<u32>(pair)), l(kPairPort); }  // move.w #pair, port
    void push_pair() { w(0x3f39), l(kPairPort); }                                // move.w port, -(a7)
    void pop_pair() { w(0x33df), l(kPairPort); }                                 // move.w (a7)+, port
    void push_all() { w(0x48e7), w(0xfffe); }                                    // movem.l d0-d7/a0-a6, -(a7)
    void peek_all() { w(0x4cd7), w(0x7fff); }                                    // movem.l (a7), d0-d7/a0-a6
    void drop_all() { w(0x4fef), w(0x003c); }                                    // lea 60(a7), a7
    void flags(u32 ccr) { w(0x44fc), w(ccr); }                                   // move.w #ccr, ccr
    // tst.b abs.l; bpl.w label: what follows only if pair 1 or 2 is live
    void if_others(int skip) { w(0x4a39), l(kPairsLive), branch(0x6a00, skip); }
    // btst #bit, abs.l; beq.w label: what follows only if that pair is live
    void if_live(int pair, int skip) { w(0x0839), w(static_cast<u32>(pair)), l(kPairsLive), branch(0x6700, skip); }
    // A long at `a` (or a3 for a = 0) that points at the players' RAM, made
    // the pair's window instead.
    void to_window(int pair, u32 a) {
        const int past = label();
        const u32 off = kWindowOffset + static_cast<u32>(pair) * kPairWindowSize;
        if (a) {
            w(0x0cb9), l(kPlayer1), l(a), branch(0x6500, past);     // cmpi.l #80820, a; bcs.w past
            w(0x0cb9), l(kPlayersEnd), l(a), branch(0x6400, past);  // cmpi.l #815a0, a; bcc.w past
            w(0x06b9), l(off), l(a);                                // addi.l #off, a
        } else {
            w(0xb7fc), l(kPlayer1), branch(0x6500, past);     // cmpa.l #80820, a3
            w(0xb7fc), l(kPlayersEnd), branch(0x6400, past);  // cmpa.l #815a0, a3
            w(0xd7fc), l(off);                                // adda.l #off, a3
        }
        bind(past);
    }

    std::vector<u8> code;

private:
    u32 origin_;
    std::vector<u32> at_;
    std::vector<std::pair<size_t, int>> fixes_;
};

struct Patch {
    u32 at = 0;
    std::vector<u8> was, now;
};

struct Block {
    u32 block = 0, end = 0;
    int players = 6;
    std::vector<Patch> patches;
    std::vector<PlayerLook> looks;  // players 3 on
};

std::optional<Block> six_block(std::span<const u8> p) {
    const auto m = std::search(p.begin(), p.end(), kSixMagic.begin(), kSixMagic.end());
    if (m == p.end()) return std::nullopt;
    Block b;
    b.block = static_cast<u32>(m - p.begin());
    if (b.block & 1 || u64{b.block} + kSixHead > p.size()) return std::nullopt;
    const u16 n = p[b.block + 7];
    if (p[b.block + 6]) b.players = p[b.block + 6];
    b.end = b.block + long_at(p, b.block + 8);
    if (b.end > p.size() || b.block + kSixHead + kSixPatch * n > b.end) return std::nullopt;
    for (u16 i = 0; i < n; ++i) {
        const u32 e = b.block + kSixHead + kSixPatch * i;
        Patch h;
        h.at = long_at(p, e);
        const u16 len = word_at(p, e + 4);
        if (len > kSixMost || h.at + len > p.size()) return std::nullopt;
        h.was.assign(p.begin() + e + 8, p.begin() + e + 8 + len);
        b.patches.push_back(std::move(h));
    }
    const u32 code = b.block + kSixHead + kSixPatch * n;
    const bool looks = code + kLooksSize <= b.end && std::equal(kLooksMagic.begin(), kLooksMagic.end(), p.begin() + code);
    const u32 own = code + kLooksSize;
    const bool owns = looks && own + kOwnSize <= b.end && std::equal(kOwnMagic.begin(), kOwnMagic.end(), p.begin() + own);
    for (int i = 3; i <= b.players; ++i) {
        PlayerLook l = six_look(i);
        if (looks) {
            const u32 at = code + 4 + 2 * static_cast<u32>(i - 3);
            l.character = p[at] & 1;
            l.colour = p[at + 1] < kTints.size() || (owns && p[at + 1] == kCustom) ? p[at + 1] : l.colour;
            if (l.colour == kCustom) l.rgb = word_at(p, own + 4 + 2 * static_cast<u32>(i - 3)) & 0xfffu;
        }
        b.looks.push_back(l);
    }
    return b;
}

// The text palette of player n's (from 0) number.
u32 text_colour(int n, const std::vector<PlayerLook> &looks) {
    if (n < 2 || static_cast<size_t>(n - 2) >= looks.size()) return kTextColour[static_cast<size_t>(n)];
    const PlayerLook &l = looks[static_cast<size_t>(n - 2)];
    const int t = l.colour == kCustom ? nearest_tint(l.rgb) : l.colour;
    return t < 0 ? kGreyText : kTextColour[static_cast<size_t>(t)];
}

// The program without six players' patches and block.
std::vector<u8> without_six(std::span<const u8> p) {
    std::vector<u8> rom(p.begin(), p.end());
    if (const std::optional<Block> b = six_block(p)) {
        for (const Patch &h : b->patches) std::copy(h.was.begin(), h.was.end(), rom.begin() + h.at);
        std::fill(rom.begin() + b->block, rom.begin() + b->end, u8{0xff});
    }
    return rom;
}

// The players' code: the program's players' routine (15e20), their state
// tables before it and the code of their states after it, up to the
// routine it calls for player 1's crosshair (17e20): each pair past the
// first runs a copy of it, with its players' characters.
struct PlayersCode {
    u32 from = 0, to = 0, routine = 0;
    std::vector<u32> tables;
};

std::optional<PlayersCode> players_code(std::span<const u8> p, u32 routine) {
    PlayersCode c;
    c.routine = c.from = routine;
    for (u32 a = routine; a < routine + 0x100 && u64{a} + 10 <= p.size(); a += 2) {
        // lea table(pc), a3; movea.l (a3,d0.w), a3; jsr (a3)
        if (at(p, a, {0x47, 0xfa, -1, -1, 0x26, 0x73, 0x00, 0x00, 0x4e, 0x93})) {
            const u32 t = branch_word(p, a);
            c.tables.push_back(t);
            c.from = std::min(c.from, t);
        }
        // lea $80880, a0; bsr.w crosshair
        if (!c.to && at(p, a, {0x41, 0xf9, 0x00, 0x08, 0x08, 0x80, 0x61, 0x00})) c.to = branch_word(p, a + 6);
    }
    if (c.tables.size() != 2 || c.to <= routine || c.from + 0x100 < routine || c.to > routine + 0x4000) return std::nullopt;
    return c;
}

// A copy of the players' code at `base`, for a pair whose player 1 plays
// character characters[0] (0 the cowboy, player 1's; 1 the Indian) and
// whose player 2 characters[1]: what it calls and jumps to of its own, its
// tables and the addresses in them moved with it; its branches out made
// to go through a jmp each after it; each player's animation lists and
// colour (the operand of its setup) its character's, as dumped. Empty,
// with `error`, if it has what this can't move.
std::vector<u8> copy_players(std::span<const u8> p, std::span<const u8> dump, const PlayersCode &c, const PlayerPlaces &pp,
                             const std::vector<u32> &entries, const std::array<int, 2> &characters, u32 base,
                             std::string &error) {
    using m68k::Op;
    const auto in = [&](u32 v) { return v >= c.from && v < c.to; };
    const u32 delta = base - c.from;
    std::map<u32, int> code;  // its instructions: where, how long
    std::set<u32> moved;      // longs that are addresses of it
    std::set<u32> data;       // the tables its leas load
    std::map<u32, u32> outs;  // the displacement word of a branch out, and where it goes
    std::vector<u32> todo = entries;
    for (const u32 t : c.tables)
        for (u32 a = t; a + 4 <= c.to && in(long_at(p, a)); a += 4) todo.push_back(long_at(p, a));
    const auto fail = [&](const char *what, u32 a) {
        char at[16];
        std::snprintf(at, sizeof at, "%06x", a);
        error = std::string("The players' code has ") + what + " (" + at + "), which a pair's copy of it can't have.";
        return std::vector<u8>{};
    };
    while (!todo.empty()) {
        u32 a = todo.back();
        todo.pop_back();
        while (in(a) && !code.count(a)) {
            if (a & 1) return fail("a jump to an odd address", a);
            const u16 op = word_at(p, a);
            const Op k = m68k::classify(op);
            const int len = m68k::length(op);
            if (k == Op::Illegal || k == Op::LineA || k == Op::LineF || a + static_cast<u32>(len) > c.to)
                return fail("something that isn't code where its code goes", a);
            code[a] = len;
            bool end = op == 0x4e75 || op == 0x4e73 || op == 0x4e77;
            const unsigned mode = (op >> 3) & 7, reg = op & 7;
            std::set<u32> own;  // longs of this instruction that are handled
            if (k == Op::Bcc || k == Op::Dbcc) {
                const u32 d8 = op & 0xff;
                const bool word = k == Op::Dbcc || d8 == 0;
                const u32 t = word ? branch_word(p, a) : a + 2 + static_cast<u32>(static_cast<s32>(static_cast<s8>(d8)));
                if (in(t)) todo.push_back(t);
                else if (!word) return fail("a short branch out of it", a);
                else outs[a + 2] = t;
                end = k == Op::Bcc && (op & 0xff00) == 0x6000;
            } else if ((k == Op::Jsr || k == Op::Jmp || k == Op::Lea || k == Op::Pea) && mode == 7 && reg <= 3) {
                const bool go = k == Op::Jsr || k == Op::Jmp;
                u32 t = 0;
                if (reg == 1) {
                    t = long_at(p, a + 2);
                    if (in(t)) moved.insert(a + 2);
                    own.insert(a + 2);
                } else if (reg == 2) {
                    t = branch_word(p, a);
                    if (!in(t)) return fail("an address out of it relative to the code", a);
                } else if (reg == 3) {
                    return fail("a table relative to the code with an index", a);
                }
                if (in(t)) {
                    if (go) todo.push_back(t);
                    else data.insert(t);
                }
                end = end || k == Op::Jmp;
            } else if (mode == 7 && (reg == 2 || reg == 3) && k != Op::Moveq && k != Op::Trap && k != Op::Link &&
                       k != Op::Unlk && k != Op::Swap && k != Op::Ext && k != Op::Stop && k != Op::ShiftReg &&
                       k != Op::Exg && k != Op::Addx && k != Op::Subx && k != Op::Abcd && k != Op::Sbcd && k != Op::Cmpm &&
                       k != Op::Movep && k != Op::ImmCcr && k != Op::ImmSr && k != Op::MoveUsp) {
                // Anything else that reads relative to the code reads in it.
                const u32 ext = a + (k == Op::BitStatic || k == Op::MovemToReg ? 4u : 2u);
                const u32 t = reg == 2 ? ext + static_cast<u32>(static_cast<s32>(static_cast<s16>(word_at(p, ext))))
                                       : ext + static_cast<u32>(static_cast<s32>(static_cast<s8>(p[ext + 1])));
                if (!in(t)) return fail("an address out of it relative to the code", a);
            }
            if (k == Op::Jmp && !(mode == 7 && reg == 1)) end = true;
            // A long in it that is an address of the code it can't tell.
            for (u32 i = 2; i + 4 <= static_cast<u32>(len); i += 2)
                if (!own.count(a + i) && in(long_at(p, a + i))) return fail("an address of its own it can't move", a);
            if (end) break;
            a += static_cast<u32>(len);
        }
    }
    // The tables: their longs that are addresses of it (or 0).
    std::set<u32> tables(c.tables.begin(), c.tables.end());
    tables.insert(data.begin(), data.end());
    for (const u32 t : tables) {
        if (code.count(t)) continue;
        for (u32 a = t; a + 4 <= c.to && !code.count(a); a += 4) {
            const u32 v = long_at(p, a);
            if (v == 0) continue;
            if (!in(v) || (v & 1)) break;
            moved.insert(a);
        }
    }
    std::vector<u8> out(p.begin() + c.from, p.begin() + c.to);
    const auto put = [&](u32 a, u32 v, int bytes) {
        for (int i = 0; i < bytes; ++i) out[a - c.from + static_cast<u32>(i)] = static_cast<u8>(v >> (8 * (bytes - 1 - i)));
    };
    for (const u32 a : moved) put(a, long_at(p, a) + delta, 4);
    // Each player's lists and colour.
    for (int j = 0; j < 2; ++j) {
        const int ch = characters[static_cast<size_t>(j)];
        for (const u32 site : pp.sites[j]) {
            if (!in(site) || site + 4 > c.to) continue;
            const u32 was = long_at(dump, site);
            const auto o = pp.other[j].find(was);
            if (ch != j && o == pp.other[j].end()) return fail("a list of a player's it doesn't know", site);
            put(site, ch == j ? was : o->second, 4);
        }
        const u32 col = pp.colour[j];
        if (!in(col)) return fail("a player's colour out of it", col);
        put(col, (word_at(p, col) & ~15u) | (word_at(dump, pp.colour[ch]) & 15u), 2);
    }
    // The branches out: each to a jmp after the copy.
    std::map<u32, u32> stubs;
    for (const auto &[disp, t] : outs) {
        auto [it, added] = stubs.insert({t, base + static_cast<u32>(out.size())});
        if (added) {
            out.insert(out.end(), {0x4e, 0xf9, static_cast<u8>(t >> 24), static_cast<u8>(t >> 16), static_cast<u8>(t >> 8),
                                   static_cast<u8>(t)});
        }
        const s32 d = static_cast<s32>(it->second - (base + (disp - c.from)));
        if (d < -0x8000 || d > 0x7fff) return fail("a branch out too far from its end", disp - 2);
        put(disp, static_cast<u32>(d) & 0xffff, 2);
    }
    return out;
}

// How a test that runs for each pair tells that one hit, so the rest
// don't: it came back with Z set (15a4c, 24f4a: no hit is move.w #$fb, ccr),
// what it tests is down (+31 bit 7: 5f16, 1a65a, 1a88e, whose Z also comes
// from an empty slot), or what it tests is taken (+0 cleared: 150b2).
enum class Stop { None, Z, Down, Taken };

// Where the program does what six players change.
struct Places {
    u32 loop = 0;           // the play loop (its calls, then the test that it goes on)
    u32 join = 0, join_end = 0;  // the join's test for each player (after its HUD), to its rts
    u32 starts = 0;         // the Starts' reader (the interrupt's, 7da)
    u32 draw = 0, draw_one = 0;  // in the sprite list's builder, after the slots from 800a0; one slot's
    u32 scene = 0, scene_end = 0;  // a scene's setup: the players
    u32 target = 0;         // the enemies' aim: which player
    u32 points = 0, points_end = 0;  // the last boss: a million to each player in
    u32 hit_player = 0;     // something of the enemies' hits a player at its x
    std::array<u32, 2> waiting{};  // each player's call of its CONTINUE? text (in its continue)
    std::array<u32, 3> hud_texts{};  // the HUD's TOP and hi score, 1UP and its score, 2UP and its score
    u32 keep_top = 0, put_top = 0;   // the top line kept as a game ends (054d8), put back for the attract screens (054ee)
    u32 bird = 0;                    // the red bird's timer run out: a bird for each player in (01e7d0)
    u32 sighted = 0;                 // type 18's test of the players' moves 8 and c (01c676)
    u32 dynamite = 0;                // the script's f7 step: the players' dynamite added up (01843c)
    u32 ending = 0, ending_end = 0;  // the ending: its players out (01323c), to the end of its maps' choice (0132e4)
    // The name entry (014b56) and the routines only it calls, to 014f0e;
    // in it, for each player: its blanks and its name's place (014b7a,
    // 014c4e), its prompt's call (014bec, 014cc0) and the prompt cleared
    // (014c0c, 014ce0); the clock's place, a line over the name (014d98,
    // 014ece).
    u32 names = 0, names_end = 0;
    std::array<u32, 2> name_blanks{}, name_prompt{}, name_cleared{}, name_clock{};
    // The title's Starts (010772, each frame of the attract screens): what
    // it clears as a game begins (019fb0: every object) and what puts each
    // player in (016052, 0160ce). None: players 3 to 6 come in once the
    // game plays.
    u32 title = 0, clear = 0;
    std::array<u32, 2> come_in{};
    // The tests of what the players' shots hit, and what they pick up, with
    // what each leaves when one does (callers of the others don't read Z).
    struct Hit {
        u32 at = 0;
        Stop stop = Stop::Z;
    };
    std::vector<Hit> hits;
};

std::optional<Places> find_places(std::span<const u8> p, std::string &error) {
    Places s;
    // The play loop goes on while either player is in, or is entering a name:
    //   move.b $80820, d0; or.b $80ee0, d0; bne.w loop;
    //   move.b $80821, d0; or.b $80ee1, d0; btst #5, d0; bne.w loop
    const auto end = find_all(p, {0x10, 0x39, 0x00, 0x08, 0x08, 0x20, 0x80, 0x39, 0x00, 0x08, 0x0e, 0xe0, 0x66, 0x00, -1,
                                  -1,   0x10, 0x39, 0x00, 0x08, 0x08, 0x21, 0x80, 0x39, 0x00, 0x08, 0x0e, 0xe1, 0x08, 0x00,
                                  0x00, 0x05, 0x66, 0x00});
    if (end.size() == 1) {
        s.loop = branch_word(p, end[0] + 12);
        // jsr wait; jsr join; jsr sticks; bsr.w rank; jsr players; jsr shots;
        // jsr ...; jsr names; jsr ...; jsr draw; ...; btst #6, $80058; bne.b
        bool ok = s.loop + 92 == end[0] && at(p, s.loop + 18, {0x61, 0x00}) &&
                  at(p, s.loop + 82, {0x08, 0x39, 0x00, 0x06, 0x00, 0x08, 0x00, 0x58, 0x66});
        for (const u32 c : {0u, 6u, 12u, 22u, 28u, 34u, 40u, 46u, 52u, 58u, 64u, 70u, 76u}) ok = ok && word_at(p, s.loop + c) == 0x4eb9;
        if (!ok) s.loop = 0;
    }
    if (!s.loop) {
        error = "This program's play loop isn't the one six players knows.";
        return std::nullopt;
    }
    // The join: tst.b $80820; bne.w; btst #5, $80821; bne.w ... to
    // move.l #0, $85bf6; rts (player 2's score, as it comes in)
    const auto join = find_all(p, {0x4a, 0x39, 0x00, 0x08, 0x08, 0x20, 0x66, 0x00, -1, -1, 0x08, 0x39, 0x00, 0x05, 0x00, 0x08,
                                   0x08, 0x21, 0x66, 0x00});
    if (join.size() == 1)
        for (u32 a = join[0]; a < join[0] + 0x200 && !s.join_end; a += 2)
            if (at(p, a, {0x23, 0xfc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x5b, 0xf6, 0x4e, 0x75})) s.join_end = a + 12;
    if (s.join_end) s.join = join[0];
    // moveq #0, d0; move.w $e0004, d1; btst #0, d1
    const auto starts = find_all(p, {0x70, 0x00, 0x32, 0x39, 0x00, 0x0e, 0x00, 0x04, 0x08, 0x01, 0x00, 0x00});
    if (starts.size() == 1) s.starts = starts[0];
    // The draw: tst.b 0(a0); beq.b; bsr.w one; lea $60(a0), a0; dbra d7; lea $818a0, a2
    const auto draw = find_all(p, {0x4a, 0x28, 0x00, 0x00, 0x67, 0x04, 0x61, 0x00, -1, -1, 0x41, 0xe8, 0x00, 0x60, 0x51,
                                   0xcf, -1, -1, 0x45, 0xf9, 0x00, 0x08, 0x18, 0xa0});
    if (draw.size() == 1) {
        s.draw = draw[0] + 18;
        s.draw_one = branch_word(p, draw[0] + 6);
    }
    // A scene's setup: btst #5, $80821; bne.w; move.b #0, $80821 ... and
    // player 2's: btst #5, $80ee1; bne.w end
    const auto scene = find_all(p, {0x08, 0x39, 0x00, 0x05, 0x00, 0x08, 0x08, 0x21, 0x66, 0x00, -1, -1, 0x13, 0xfc, 0x00,
                                    0x00, 0x00, 0x08, 0x08, 0x21});
    if (scene.size() == 1)
        for (u32 a = scene[0] + 12; a < scene[0] + 0x100 && !s.scene_end; a += 2)
            if (at(p, a, {0x08, 0x39, 0x00, 0x05, 0x00, 0x08, 0x0e, 0xe1, 0x66, 0x00})) s.scene_end = branch_word(p, a + 8);
    if (s.scene_end > scene[0] && s.scene_end < scene[0] + 0x200) s.scene = scene[0];
    // The aim: btst #3, $80058; bne.w; bsr.w; bne.w; btst #1, $80ee0
    const auto target = find_all(p, {0x08, 0x39, 0x00, 0x03, 0x00, 0x08, 0x00, 0x58, 0x66, 0x00, -1, -1, 0x61, 0x00, -1,
                                     -1, 0x66, 0x00, -1, -1, 0x08, 0x39, 0x00, 0x01, 0x00, 0x08, 0x0e, 0xe0});
    if (target.size() == 1) s.target = target[0];
    // The last boss's million: btst #0, $80820; beq.b; move.l #$80820, $85c1c;
    // move.l #$01000000, $85c18 ... btst #1, $80ee0; beq.b end
    const auto points = find_all(p, {0x08, 0x39, 0x00, 0x00, 0x00, 0x08, 0x08, 0x20, 0x67, -1, 0x23, 0xfc, 0x00, 0x08, 0x08,
                                     0x20, 0x00, 0x08, 0x5c, 0x1c, 0x23, 0xfc});
    if (points.size() == 1) {
        const u32 a = points[0] + 10 + p[points[0] + 9];
        if (at(p, a, {0x08, 0x39, 0x00, 0x01, 0x00, 0x08, 0x0e, 0xe0, 0x67})) {
            s.points = points[0];
            s.points_end = a + 10 + p[a + 9];
        }
    }
    // btst #0, $80058; beq.b; lea $80820, a1; bsr.b; btst #1, $80058; beq.b;
    // lea $80ee0, a1; bsr.b; rts
    const auto hit_player = find_all(p, {0x08, 0x39, 0x00, 0x00, 0x00, 0x08, 0x00, 0x58, 0x67, 0x08, 0x43, 0xf9, 0x00, 0x08,
                                         0x08, 0x20, 0x61, -1,   0x08, 0x39, 0x00, 0x01, 0x00, 0x08, 0x00, 0x58, 0x67, 0x08,
                                         0x43, 0xf9, 0x00, 0x08, 0x0e, 0xe0, 0x61, -1,   0x4e, 0x75});
    if (hit_player.size() == 1) s.hit_player = hit_player[0];
    // The continue: btst #3 (or 4), $80000 (its Start); bne.b; jsr text
    for (int i = 0; i < 2; ++i) {
        const auto w = find_all(p, {0x08, 0x39, 0x00, 3 + i, 0x00, 0x08, 0x00, 0x00, 0x66, -1, 0x4e, 0xb9});
        if (w.size() == 1) s.waiting[static_cast<size_t>(i)] = w[0] + 10;
    }
    // The shots' tests: one player a frame, the other the next:
    //   btst #0, $8004f; bne.w; btst #0, $80058; beq.w
    // or both: btst #0, $80058; beq.w; lea $808e0, a3; moveq #$f, d6
    std::vector<u32> hits = find_all(p, {0x08, 0x39, 0x00, 0x00, 0x00, 0x08, 0x00, 0x4f, 0x66, 0x00, -1, -1, 0x08, 0x39, 0x00,
                                         0x00, 0x00, 0x08, 0x00, 0x58, 0x67, 0x00});
    for (const u32 a : find_all(p, {0x08, 0x39, 0x00, 0x00, 0x00, 0x08, 0x00, 0x58, 0x67, 0x00, -1, -1, 0x47, 0xf9, 0x00, 0x08,
                                    0x08, 0xe0, 0x7c, 0x0f}))
        if (std::find(hits.begin(), hits.end(), a - 12) == hits.end()) hits.push_back(a);
    std::sort(hits.begin(), hits.end());
    for (const u32 a : hits) {
        // Z: a loop over the shots ends in dbra d6; move.w #$fb, ccr.
        // Taken: the player is the one at hand (lea $80820, a1).
        Places::Hit h{a, Stop::Down};
        for (u32 i = a; i + 8 <= std::min<u32>(a + 0xc0, static_cast<u32>(p.size())); i += 2)
            if (at(p, i, {0x51, 0xce, -1, -1, 0x44, 0xfc, 0x00, 0xfb})) h.stop = Stop::Z;
        for (u32 i = a; i + 6 <= std::min<u32>(a + 0x20, static_cast<u32>(p.size())); i += 2)
            if (at(p, i, {0x43, 0xf9, 0x00, 0x08, 0x08, 0x20})) h.stop = Stop::Taken;
        s.hits.push_back(h);
    }
    // The HUD (the play loop's last call): jsr top; btst #0, $80820; beq.b;
    // jsr 1up; jsr lives; jsr dynamite; btst #1, $80ee0; beq.b; jsr 2up; ...
    // Each of the three texts: lea at, a1; move.w #letter, (a1)+ (twice).
    {
        const u32 hud = long_at(p, s.loop + 78);
        struct Text {
            u32 call;
            int colour, letter;  // the first letter's word
        };
        constexpr std::array<Text, 3> kTexts = {Text{0, 0x00, 6}, Text{0x10, 0x10, 2}, Text{0x2c, 0x20, 4}};
        if (at(p, hud + 6, {0x08, 0x39, 0x00, 0x00, 0x00, 0x08, 0x08, 0x20, 0x67}) &&
            at(p, hud + 0x22, {0x08, 0x39, 0x00, 0x01, 0x00, 0x08, 0x0e, 0xe0, 0x67}))
            for (size_t i = 0; i < kTexts.size(); ++i) {
                const Text &t = kTexts[i];
                const u32 to = long_at(p, hud + t.call + 2);
                if (word_at(p, hud + t.call) == 0x4eb9 &&
                    at(p, to, {0x43, 0xf9, 0x00, 0x08, -1, -1, 0x32, 0xfc, t.colour, t.letter, 0x32, 0xfc, t.colour, t.letter + 1}))
                    s.hud_texts[i] = to;
            }
    }
    // The top line kept and put back: lea $8d880, a1; lea keep, a0; moveq
    // #31, d7; move.w (a1)+, (a0)+; dbra; rts, and the other way round (each
    // after its first lea; with the HUD's parts moved, that's a jmp to their
    // own copies, bloodbro_hud.cpp).
    {
        const std::vector<u32> keep = find_all(p, {0x41, 0xf9, 0x00, 0x08, -1, -1, 0x7e, 0x1f, 0x30, 0xd9, 0x51, 0xcf, 0xff, 0xfc, 0x4e, 0x75});
        const std::vector<u32> put = find_all(p, {0x43, 0xf9, 0x00, 0x08, 0xd8, 0x80, 0x7e, 0x1f, 0x32, 0xd8, 0x51, 0xcf, 0xff, 0xfc, 0x4e, 0x75});
        const auto first = [&](u32 a, std::initializer_list<int> lea) { return at(p, a, lea) || word_at(p, a) == 0x4ef9; };
        if (keep.size() == 1 && put.size() == 1 && keep[0] >= 6 && put[0] >= 6 &&
            first(keep[0] - 6, {0x43, 0xf9, 0x00, 0x08, 0xd8, 0x80}) && first(put[0] - 6, {0x41, 0xf9, 0x00, 0x08})) {
            s.keep_top = keep[0] - 6;
            s.put_top = put[0] - 6;
        }
    }
    // The red bird: btst #0, $80820; beq.b; jsr slot; bne.b end; move.b #$41, 0(a1)
    // ... move.l #$80820, $50(a1) ..., and the same for player 2 (btst #1, $80ee0).
    {
        const auto bird = find_all(p, {0x08, 0x39, 0x00, 0x00, 0x00, 0x08, 0x08, 0x20, 0x67, -1, 0x4e, 0xb9, -1, -1, -1, -1, 0x66,
                                       -1, 0x13, 0x7c});
        if (bird.size() == 1) {
            const u32 two = bird[0] + 10 + p[bird[0] + 9];
            bool ok = at(p, two, {0x08, 0x39, 0x00, 0x01, 0x00, 0x08, 0x0e, 0xe0, 0x67, -1, 0x4e, 0xb9}) &&
                      long_at(p, two + 2 + 10) == long_at(p, bird[0] + 12) && two > bird[0] + 18 && two < bird[0] + 0x60;
            bool aimed = false;  // move.l #$80820, $50(a1)
            for (u32 a = bird[0] + 18; ok && a + 8 <= two; a += 2) aimed = aimed || at(p, a, {0x23, 0x7c, 0x00, 0x08, 0x08, 0x20, 0x00, 0x50});
            if (ok && aimed) s.bird = bird[0];
        }
    }
    // cmpi.b #8, $80850; beq.b yes; cmpi.b #$c, $80850; beq.b yes; the same
    // for $80f10; bne.b no
    {
        const auto sighted = find_all(p, {0x0c, 0x39, 0x00, -1, 0x00, 0x08, 0x08, 0x50, 0x67, -1, 0x0c, 0x39, 0x00, -1, 0x00,
                                          0x08, 0x08, 0x50, 0x67, -1, 0x0c, 0x39, 0x00, -1, 0x00, 0x08, 0x0f, 0x10, 0x67, -1,
                                          0x0c, 0x39, 0x00, -1, 0x00, 0x08, 0x0f, 0x10, 0x66, -1});
        if (sighted.size() == 1) {
            const u32 x = sighted[0];
            const bool ok = p[x + 3] == p[x + 23] && p[x + 13] == p[x + 33] && x + 10 + p[x + 9] == x + 40 &&
                            x + 20 + p[x + 19] == x + 40 && x + 30 + p[x + 29] == x + 40;
            if (ok) s.sighted = x;
        }
    }
    // move.b $8086d, d1; add.b $80f2d, d1; cmp.b d1, d0
    {
        const auto dynamite = find_all(p, {0x12, 0x39, 0x00, 0x08, 0x08, 0x6d, 0xd2, 0x39, 0x00, 0x08, 0x0f, 0x2d, 0xb0, 0x01});
        if (dynamite.size() == 1) s.dynamite = dynamite[0];
    }
    // The ending's players: btst #0, $80058; beq.b two; lea $80820, a0;
    // move.b #0, 0(a0) ...; two: the same for player 2 (btst #1, lea
    // $80ee0); then the map: btst #2, $80058; beq.b; move.b #0, map; bra.b
    // end; btst #0, $80058; beq.b; move.b #1, map; bra.b end; move.b #2, map
    {
        const auto ending = find_all(p, {0x08, 0x39, 0x00, 0x00, 0x00, 0x08, 0x00, 0x58, 0x67, -1, 0x41, 0xf9, 0x00, 0x08, 0x08,
                                         0x20, 0x11, 0x7c, 0x00, 0x00, 0x00, 0x00});
        if (ending.size() == 1) {
            const u32 two = ending[0] + 10 + p[ending[0] + 9];
            const u32 map = two + 10 + p[two + 9];
            const u32 alone = map + 10 + p[map + 9];
            if (two < ending[0] + 0x60 && at(p, two, {0x08, 0x39, 0x00, 0x01, 0x00, 0x08, 0x00, 0x58, 0x67, -1, 0x41, 0xf9, 0x00, 0x08, 0x0e, 0xe0}) &&
                map < two + 0x60 && at(p, map, {0x08, 0x39, 0x00, 0x02, 0x00, 0x08, 0x00, 0x58, 0x67, -1, 0x13, 0xfc, 0x00, 0x00}) &&
                alone == map + 20 &&
                at(p, alone, {0x08, 0x39, 0x00, 0x00, 0x00, 0x08, 0x00, 0x58, 0x67, 0x0a, 0x13, 0xfc, 0x00, 0x01, -1, -1, -1, -1, 0x60,
                              -1, 0x13, 0xfc, 0x00, 0x02}) &&
                long_at(p, map + 14) == long_at(p, alone + 14) && long_at(p, alone + 14) == long_at(p, alone + 24)) {
                s.ending = ending[0];
                s.ending_end = alone + 28;
            }
        }
    }
    // The name entry: the play loop's names, to its last routine's end:
    // cmpi.b #$1a, d0; ...; add.b #$41, d0; rts
    {
        s.names = long_at(p, s.loop + 54);
        for (const u32 a : find_all(p, {0x0c, 0x00, 0x00, 0x1a, 0x65, -1, 0x67, -1, 0x0c, 0x00, 0x00, 0x1c, 0x65, -1, 0x10, 0x3c,
                                        0x00, 0x20, 0x4e, 0x75, 0x10, 0x3c, 0x00, 0x2e, 0x4e, 0x75, 0x10, 0x3c, 0x00, 0x21, 0x4e,
                                        0x75, 0xd0, 0x3c, 0x00, 0x41, 0x4e, 0x75}))
            if (a > s.names && a < s.names + 0x600 && !s.names_end) s.names_end = a + 38;
        const auto in = [&](std::initializer_list<int> pattern) {
            std::vector<u32> out;
            for (const u32 a : find_all(p, pattern))
                if (a >= s.names && a < s.names_end) out.push_back(a);
            return out;
        };
        // move.l #0, text (three times); move.l #name, 8(a6)
        const auto blanks = in({0x23, 0xfc, 0, 0, 0, 0, -1, -1, -1, -1, 0x23, 0xfc, 0, 0, 0, 0, -1, -1, -1, -1, 0x23, 0xfc, 0, 0, 0, 0,
                                -1, -1, -1, -1, 0x2d, 0x7c, -1, -1, -1, -1, 0x00, 0x08});
        // jsr prompt; moveq #n, d6; move.b keys, d7
        const auto prompt = in({0x4e, 0xb9, -1, -1, -1, -1, 0x7c, -1, 0x1e, 0x39});
        // lea prompt, a1; move.l #0, (a1)+ (three times); move.l #0, (a1)
        const auto cleared = in({0x43, 0xf9, -1, -1, -1, -1, 0x22, 0xfc, 0, 0, 0, 0, 0x22, 0xfc, 0, 0, 0, 0, 0x22, 0xfc, 0, 0, 0, 0,
                                 0x22, 0xbc, 0, 0, 0, 0});
        const auto clock = in({0x43, 0xe9, 0xff, 0xc0});  // lea -$40(a1), a1
        // The prompt: lea at, a1; moveq #7, d7; ... bsr.w blank; rts
        bool ok = blanks.size() == 2 && prompt.size() == 2 && cleared.size() == 2 && clock.size() == 2;
        for (size_t j = 0; ok && j < 2; ++j) {
            const u32 to = long_at(p, prompt[j] + 2);
            ok = at(p, to, {0x43, 0xf9, -1, -1, -1, -1, 0x7e, 0x07}) && word_at(p, to + 0x22) == 0x6100 && word_at(p, to + 0x26) == 0x4e75;
        }
        if (ok)
            for (size_t j = 0; j < 2; ++j) {
                s.name_blanks[j] = blanks[j];
                s.name_prompt[j] = prompt[j];
                s.name_cleared[j] = cleared[j];
                s.name_clock[j] = clock[j];
            }
        else
            s.names_end = 0;
    }
    // The title's Starts: move.b $8002d, d0; moveq #0, d1; btst #4, $80000;
    // beq.b; btst #7, $8002a; bne.b; cmpi.b #2, d0; bcs.b; addq.w #1,
    // $8003e; moveq #2, d1; move.b #0, $80058; bset #7, #2, #1, #0 $80058;
    // jsr clear; jsr player 1 in; jsr player 2 in
    const auto title = find_all(p, {0x10, 0x39, 0x00, 0x08, 0x00, 0x2d, 0x72, 0x00, 0x08, 0x39, 0x00, 0x04, 0x00, 0x08,
                                    0x00, 0x00, 0x67, -1,   0x08, 0x39, 0x00, 0x07, 0x00, 0x08, 0x00, 0x2a, 0x66, -1,
                                    0x0c, 0x00, 0x00, 0x02, 0x65, -1,   0x52, 0x79, 0x00, 0x08, 0x00, 0x3e, 0x72, 0x02,
                                    0x13, 0xfc, 0x00, 0x00, 0x00, 0x08, 0x00, 0x58});
    if (title.size() == 1 && word_at(p, title[0] + 0x52) == 0x4eb9 && word_at(p, title[0] + 0x58) == 0x4eb9 &&
        word_at(p, title[0] + 0x5e) == 0x4eb9) {
        s.title = title[0];
        s.clear = long_at(p, title[0] + 0x54);
        s.come_in = {long_at(p, title[0] + 0x5a), long_at(p, title[0] + 0x60)};
    }
    if (!s.join || !s.starts || !s.draw || !s.scene || !s.target || !s.points || !s.hit_player || s.hits.empty() ||
        !s.waiting[0] || !s.waiting[1] || !s.hud_texts[0] || !s.hud_texts[1] || !s.hud_texts[2] || !s.keep_top || !s.bird ||
        !s.sighted || !s.dynamite || !s.ending || !s.names_end) {
        error = "Some of what six players changes isn't in this program as it knows it.";
        return std::nullopt;
    }
    return s;
}

// Builds the hooks at `origin`, and the patches that go to them, with
// players 3 on as `looks` say (the places of the players' looks found in
// `dump`). Empty, with `error`, if it can't.
std::vector<u8> build(std::span<const u8> p, std::span<const u8> dump, const Places &s, int pairs,
                      const std::vector<PlayerLook> &looks, u32 origin, std::vector<Patch> &patches, std::string &error) {
    Asm a(origin);
    patches.clear();
    // Bytes of the code here, at `at`.
    const auto put_code = [&](u32 at, u32 v, int bytes) {
        for (int i = 0; i < bytes; ++i) a.code[at - origin + static_cast<u32>(i)] = static_cast<u8>(v >> (8 * (bytes - 1 - i)));
    };
    const auto patch = [&](u32 at, std::vector<u8> now) {
        Patch h;
        h.at = at;
        h.was.assign(p.begin() + at, p.begin() + at + now.size());
        h.now = std::move(now);
        patches.push_back(std::move(h));
    };
    const auto be = [](std::initializer_list<u32> words) {
        std::vector<u8> v;
        for (const u32 w : words) v.push_back(static_cast<u8>(w >> 8)), v.push_back(static_cast<u8>(w));
        return v;
    };
    // A jsr's routine made `to`.
    const auto call = [&](u32 jsr, u32 to) { patch(jsr + 2, be({to >> 16, to & 0xffff})); };
    // At `at`, `jmp to; nop` over an 8-byte instruction.
    const auto jump = [&](u32 at, u32 to) { patch(at, be({0x4ef9, to >> 16, to & 0xffff, 0x4e71})); };
    // At `at`, `jsr to; jmp on`.
    const auto call_on = [&](u32 at, u32 to, u32 on) { patch(at, be({0x4eb9, to >> 16, to & 0xffff, 0x4ef9, on >> 16, on & 0xffff})); };
    // The bytes of the program from `from` to `to`, as a routine (all of
    // their branches are inside, or to `to`, which becomes its rts).
    const auto routine = [&](u32 from, u32 to) {
        const u32 start = a.here();
        a.bytes(p.subspan(from, to - from));
        a.rts();
        return start;
    };

    // The routine `body` once for each pair that's live (pair 0 always), as
    // the registers were for each. With a `stop`, it stops at one that hit
    // (Stop), and comes back as that one did with Z set, the player the
    // points go to (85c1c) and the shot (a3, not for Taken) in its pair's
    // window.
    const auto each_pair = [&](u32 body, Stop stop) {
        const bool until_hit = stop != Stop::None;
        const u32 start = a.here();
        std::array<int, 3> hit{a.label(), a.label(), a.label()};
        // Pair 0 alone (as two players play): the body, as it was.
        const int alone = a.label();
        a.if_others(alone);
        a.push_pair();
        a.push_all();
        for (int k = 0; k < pairs; ++k) {
            const int next = a.label();
            if (k) {
                a.if_live(k, next);
                a.peek_all();
            }
            a.pick(k);
            a.jsr(body);
            const int hit_k = hit[static_cast<size_t>(k)];
            if (stop == Stop::Z) a.branch(0x6700, hit_k);
            if (stop == Stop::Down) a.w(0x0828), a.w(7), a.w(0x31), a.branch(0x6600, hit_k);  // btst #7, $31(a0); bne.w
            if (stop == Stop::Taken) a.w(0x4a28), a.w(0), a.branch(0x6700, hit_k);           // tst.b 0(a0); beq.w
            if (k) a.to_window(k, kHitBy);
            a.bind(next);
        }
        a.drop_all();
        a.pop_pair();
        if (until_hit) a.flags(0);
        a.rts();
        if (until_hit) {
            for (int k = 0; k < pairs; ++k) {
                a.bind(hit[static_cast<size_t>(k)]);
                if (k) {
                    a.to_window(k, kHitBy);
                    if (stop != Stop::Taken) a.to_window(k, 0);
                }
                a.drop_all();
                a.pop_pair();
                a.flags(4);
                a.rts();
            }
        }
        a.bind(alone);
        a.jmp(body);
        return start;
    };
    // An 8-byte instruction at `at` and the rest of its routine, as a routine.
    const auto from_here = [&](u32 at) {
        const u32 start = a.here();
        a.bytes(p.subspan(at, 8));
        a.jmp(at + 8);
        return start;
    };

    // Where pairs 1 and 2 stand: their player 1 0x18 in from pair 0's (pair
    // 2's out), player 2 the other way: with two in, 28 40 58 ... a8 c0 d8.
    const auto spread = [&](int pair, int player) {
        const int dx = (pair == 1) == (player == 0) ? 0x18 : -0x18;
        const u32 base = player ? kPlayer2 : kPlayer1;
        for (const u32 x : {base + 0x18, base + 0x60 + 0x18}) a.w(0x0679), a.w(static_cast<u32>(dx) & 0xffff), a.l(x);  // addi.w
    };

    // The play loop's calls.
    const u32 sticks = long_at(p, s.loop + 14), players = long_at(p, s.loop + 24),
              shots = long_at(p, s.loop + 30);

    // Players 3 on: their looks first (six_block() reads them), then for
    // each pair past the first a copy of the players' code with its
    // players' characters. The join and the scene's setup call it (each
    // pair's player coming in, 16052 and 160ce): the pair's copies of them
    // call its copy.
    a.bytes(kLooksMagic);
    for (int n = 3; n <= 6; ++n) {
        const PlayerLook l = static_cast<size_t>(n - 3) < looks.size() ? looks[static_cast<size_t>(n - 3)] : six_look(n);
        a.code.push_back(static_cast<u8>(l.character));
        a.code.push_back(static_cast<u8>(l.colour));
    }
    if (std::any_of(looks.begin(), looks.end(), [](const PlayerLook &l) { return l.colour == kCustom; })) {
        a.bytes(kOwnMagic);
        for (int n = 3; n <= 6; ++n) {
            const size_t i = static_cast<size_t>(n - 3);
            a.w(i < looks.size() && looks[i].colour == kCustom ? looks[i].rgb & 0xfffu : 0u);
        }
    }
    const std::optional<PlayersCode> pc = players_code(p, players);
    const PlayerPlaces pp = player_places(dump);
    if (!pc || !pp.found) {
        error = "The players' code isn't as six players knows it.";
        return {};
    }
    const auto in_code = [&](u32 v) { return v >= pc->from && v < pc->to; };
    std::vector<u32> entries = {players};
    for (const auto &[from, to] : {std::pair{s.join, s.join_end}, std::pair{s.scene, s.scene_end}})
        for (u32 x = from; x + 6 <= to; x += 2)
            if (word_at(p, x) == 0x4eb9 && in_code(long_at(p, x + 2))) entries.push_back(long_at(p, x + 2));
    for (int j = 0; j < 2; ++j)
        for (const u32 site : pp.sites[j])
            if (!(in_code(site) && site + 4 <= pc->to) && !(site >= s.scene && site + 4 <= s.scene_end)) {
                error = "A player's animation lists are named where the pairs share the code.";
                return {};
            }
    // Each pair's players' characters, and pair k's copy of the code at the code + moved[k].
    const auto character = [&](int k, int j) { return k ? looks[static_cast<size_t>(2 * k + j - 2)].character : j; };
    std::array<u32, 3> moved{}, copy_at{};
    for (int k = 1; k < pairs; ++k) {
        const u32 base = a.here();
        const std::vector<u8> bytes = copy_players(p, dump, *pc, pp, entries, {character(k, 0), character(k, 1)}, base, error);
        if (bytes.empty()) return {};
        copy_at[static_cast<size_t>(k)] = base;
        moved[static_cast<size_t>(k)] = base - pc->from;
        a.bytes(bytes);
    }
    // The walk off at a scene's end: each pair's players beside pair 0's, 5
    // 3 1 2 4 6, so none walks over another. Its cheer (move $34) loads a
    // player's paths (lea paths, a1; bsr.w walk), a long a scene; a path is
    // steps of 16 bytes (frames, facing, x, y, then the speeds and the
    // animation), until frames past 7f. The copies' paths have each step's
    // x moved out from its player's, as far as players 1 and 2 are apart
    // there, or the walk's depth has them (32 pixels in front, 12 at the
    // back: y 224 and 136), 32 at most, and as far as the screen has room.
    if (pairs > 1 && pc->tables.size() == 2) {
        std::array<u32, 2> walks{};
        for (size_t j = 0; j < 2; ++j) {
            const u32 cheer = long_at(p, pc->tables[j] + 0x34);
            for (u32 x = cheer; in_code(cheer) && x < cheer + 0x80 && x + 8 <= pc->to; x += 2)
                if (word_at(p, x) == 0x43f9 && word_at(p, x + 6) == 0x6100) {
                    walks[j] = long_at(p, x + 2);
                    break;
                }
        }
        const u32 scenes = walks[1] > walks[0] ? (walks[1] - walks[0]) / 4 : 0;
        std::set<u32> done;
        for (u32 i = 0; i < scenes && scenes <= 64 && in_code(walks[0]) && in_code(walks[1]); ++i) {
            const u32 path1 = long_at(p, walks[0] + 4 * i), path2 = long_at(p, walks[1] + 4 * i);
            if (!in_code(path1) || !in_code(path2) || path1 == path2 || !done.insert(path1).second || !done.insert(path2).second)
                continue;
            for (u32 r = 0; path1 + r + 16 <= pc->to && path2 + r + 16 <= pc->to && p[path1 + r] < 0x80 && p[path2 + r] < 0x80;
                 r += 16) {
                const int x1 = p[path1 + r + 2], x2 = p[path2 + r + 2], y = p[path1 + r + 3];
                const int apart = std::clamp(std::max(std::abs(x2 - x1), 12 + (y - 136) * 20 / 88), 8, 32);
                const int out1 = x2 >= x1 ? -1 : 1, out2 = -out1;  // away from the other player
                const int room1 = out1 < 0 ? x1 : 255 - x1, room2 = out2 < 0 ? x2 : 255 - x2;
                const int far = pairs - 1;
                const int step1 = std::min(apart, room1 / far), step2 = std::min(apart, room2 / far);
                for (int k = 1; k < pairs; ++k) {
                    const u32 copy = copy_at[static_cast<size_t>(k)] - origin;
                    a.code[copy + (path1 + r + 2 - pc->from)] = static_cast<u8>(x1 + out1 * step1 * k);
                    a.code[copy + (path2 + r + 2 - pc->from)] = static_cast<u8>(x2 + out2 * step2 * k);
                }
            }
        }
    }
    // A long of pair k's copy of something that calls the players' code, or
    // names a player's lists, at `at` in the program, at `to` in the copy.
    const auto for_pair = [&](int k, u32 at, u32 to) {
        const u32 v = long_at(p, at);
        if (k && word_at(p, at - 2) == 0x4eb9 && in_code(v)) put_code(to, v + moved[static_cast<size_t>(k)], 4);
        for (int j = 0; j < 2; ++j) {
            if (std::find(pp.sites[j].begin(), pp.sites[j].end(), at) == pp.sites[j].end()) continue;
            const u32 was = long_at(dump, at);
            const auto o = pp.other[j].find(was);
            if (k && o != pp.other[j].end()) put_code(to, character(k, j) == j ? was : o->second, 4);
        }
    };

    // Joining: for each pair its Starts read (pair 0's is the interrupt's)
    // and the join's tests, without the texts and the HUD (the six players'
    // HUD has what the texts tell: who can come in, the credits).
    {
        std::array<u32, 3> copy{};
        for (int k = 0; k < pairs; ++k) {
            copy[static_cast<size_t>(k)] = a.here();
            const size_t base = a.code.size();
            a.bytes(p.subspan(s.join, s.join_end - s.join));
            // No calls but the player's coming in (after addq.w #1, count).
            for (u32 i = 0; i + 6 <= s.join_end - s.join; i += 2) {
                const u32 at = s.join + i;
                if (word_at(p, at) != 0x4eb9) continue;
                if (i >= 6 && word_at(p, at - 6) == 0x5279) {
                    for_pair(k, at + 2, copy[static_cast<size_t>(k)] + i + 2);
                    continue;
                }
                for (size_t n = 0; n < 6; n += 2) a.code[base + i + n] = 0x4e, a.code[base + i + n + 1] = 0x71;
            }
        }
        const u32 hook = a.here();
        const int out = a.label();
        a.w(0x0839), a.w(6), a.l(0x85c26), a.branch(0x6600, out);  // btst #6, $85c26: not while the gauge empties
        a.jsr(copy[0]);
        a.push_pair();
        for (int k = 1; k < pairs; ++k) {
            a.pick(k);
            a.jsr(s.starts);
            a.w(0x1639), a.l(ram::kGameFlags);  // move.b $80058, d3
            a.w(0x3f03);                        // move.w d3, -(a7) (the join doesn't keep it)
            a.jsr(copy[static_cast<size_t>(k)]);
            a.w(0x361f);                        // move.w (a7)+, d3
            a.w(0x1839), a.l(ram::kGameFlags);  // move.b $80058, d4
            for (int j = 0; j < 2; ++j) {  // one who came in: to its place
                const int was_in = a.label();
                a.w(0x0803), a.w(static_cast<u32>(j)), a.branch(0x6600, was_in);
                a.w(0x0804), a.w(static_cast<u32>(j)), a.branch(0x6700, was_in);
                spread(k, j);
                a.bind(was_in);
            }
        }
        a.pop_pair();
        a.bind(out);
        a.rts();
        call(s.loop + 6, hook);
    }
    // At the title, players 3 to 6's Starts too (the title reads pair 0's:
    // 1 brings player 1 in, 2 both): with a credit (two if the coinage
    // asks, 08002a bit 6; none with free play, bit 7), a Start of a pair
    // past the first takes it and puts its player in, as the title's Start
    // 1 does player 1 (its RAM cleared, its pair's copy of 016052 or 0160ce,
    // a score of 0); and if the game isn't on its way yet (085aea bit 7), it
    // begins as with Start 1, with pair 0's players out.
    if (s.title && in_code(s.come_in[0]) && in_code(s.come_in[1]) && pairs > 1) {
        constexpr u32 kCredits = 0x8002d, kCoinage = 0x8002a, kLeave = 0x85aea, kButtons = 0x80000;
        constexpr std::array<u32, 2> kStarted = {0x8003c, 0x8003e}, kScore = {0x85be4, 0x85bf6};
        const u32 hook = a.here();
        a.push_pair();
        a.push_all();
        for (int k = 1; k < pairs; ++k) {
            a.pick(k);
            a.jsr(s.starts);
            for (int j = 0; j < 2; ++j) {
                const int none = a.label(), pay = a.label(), on = a.label(), clear = a.label();
                const u32 player = j ? kPlayer2 : kPlayer1;
                a.w(0x0839), a.w(static_cast<u32>(3 + j)), a.l(kButtons), a.branch(0x6700, none);  // btst #3+j, $80000: its Start
                a.w(0x4a39), a.l(player), a.branch(0x6600, none);                                  // tst.b player: in already
                a.w(0x7200);                                                                       // moveq #0, d1
                a.w(0x0839), a.w(7), a.l(kCoinage), a.branch(0x6600, pay);                         // btst #7: free play
                a.w(0x7201);                                                                       // moveq #1, d1
                a.w(0x0839), a.w(6), a.l(kCoinage), a.w(0x6702), a.w(0x7202);                      // btst #6; beq.s; moveq #2, d1
                a.w(0x1039), a.l(kCredits);                                                        // move.b credits, d0
                a.w(0xb200), a.branch(0x6200, none);                                               // cmp.b d0, d1; bhi.w none
                a.w(0x5279), a.l(kStarted[static_cast<size_t>(j)]);                                // addq.w #1, its count
                a.bind(pay);
                a.w(0x1039), a.l(kCredits);  // move.b credits, d0
                a.flags(4);
                a.w(0x8101);                 // sbcd d1, d0
                a.w(0x13c0), a.l(kCredits);  // move.b d0, credits
                a.w(0x0839), a.w(7), a.l(kLeave), a.branch(0x6600, on);  // btst #7, $85aea: the game on its way
                a.pick(0);
                a.w(0x13fc), a.w(0), a.l(ram::kGameFlags);  // move.b #0, $80058 (pair 0's players out)
                a.w(0x08f9), a.w(7), a.l(ram::kGameFlags);  // bset #7, $80058
                a.jsr(s.clear);
                a.w(0x08f9), a.w(7), a.l(kLeave);           // bset #7, $85aea: the game begins
                a.pick(k);
                a.bind(on);
                a.w(0x41f9), a.l(player);                              // lea player, a0
                a.w(0x303c), a.w((kPlayer2 - kPlayer1) / 4 - 1);       // move.w #longs-1, d0
                a.bind(clear);
                a.w(0x4298);                                           // clr.l (a0)+
                a.branch(0x51c8, clear);                               // dbra d0
                a.w(0x08f9), a.w(static_cast<u32>(j)), a.l(ram::kGameFlags);  // bset #j, $80058 (the pair's)
                a.w(0x08f9), a.w(7), a.l(ram::kGameFlags);                    // bset #7, $80058
                a.jsr(s.come_in[static_cast<size_t>(j)] + moved[static_cast<size_t>(k)]);
                a.w(0x23fc), a.l(0), a.l(kScore[static_cast<size_t>(j)]);    // move.l #0, score
                a.bind(none);
            }
        }
        a.peek_all();
        a.drop_all();
        a.pop_pair();
        a.w(0x1039), a.l(kCredits);  // move.b credits, d0 (as the title's Starts begin)
        a.rts();
        patch(s.title, be({0x4eb9, hook >> 16, hook & 0xffff}));
    }
    call(s.loop + 12, each_pair(sticks, Stop::None));
    // The players: each pair's; then bit 3 of 80058 (all of them walking off)
    // for every pair, and bit 5 (all of them down, waiting on a continue: a
    // boss starts over) for every pair with a player in; and as the gauge
    // empties, what the program does to pair 0's players to the others too.
    // The players' code uses any register: what this keeps in d3-d7 goes on
    // the stack around it. The scene's end (bit 6 of 80058, set by a player
    // at its walk's end or its pose's) waits, while the gauge is empty, for
    // each pair with a player cheering or posing (kOut), kOutMost at most.
    {
        const u32 hook = a.here();
        const auto call_players = [&](u32 at) {
            a.w(0x48e7), a.w(0x1f00);  // movem.l d3-d7, -(a7)
            a.jsr(at);
            a.w(0x4cdf), a.w(0x00f8);  // movem.l (a7)+, d3-d7
        };
        const auto out = [&](int k) {  // bit 6 from the pair: kept as its own
            const int no = a.label();
            a.w(0x08b9), a.w(6), a.l(ram::kGameFlags), a.branch(0x6700, no);  // bclr #6, $80058
            a.w(0x08f9), a.w(static_cast<u32>(k)), a.l(kOut);                 // bset #k, out
            a.bind(no);
        };
        {
            const int emptied = a.label();
            a.w(0x0839), a.w(6), a.l(0x85c26), a.branch(0x6600, emptied);  // btst #6, $85c26
            a.w(0x4279), a.l(kOut);                                        // clr.w out (and its wait)
            a.bind(emptied);
        }
        // After each pair's: d6 &= the flags if a player of the pair is in (d7 = 1).
        const auto down = [&] {
            const int none = a.label();
            a.w(0x1039), a.l(ram::kGameFlags);  // move.b $80058, d0
            a.w(0x1200), a.w(0x0201), a.w(3);   // move.b d0, d1; andi.b #3, d1
            a.branch(0x6700, none);
            a.w(0x7e01), a.w(0xcc00);  // moveq #1, d7; and.b d0, d6
            a.bind(none);
        };
        a.push_pair();
        a.pick(0);
        a.w(0x7c20), a.w(0x7e00);   // moveq #$20, d6; moveq #0, d7
        a.w(0x1639), a.l(0x85c26);  // move.b $85c26, d3
        call_players(players);
        out(0);
        a.w(0x1839), a.l(ram::kGameFlags);  // move.b $80058, d4
        a.w(0x1a39), a.l(kPlayer1 + 0x30);  // move.b $80850, d5: player 1's move
        down();
        for (int k = 1; k < pairs; ++k) {
            const int skip = a.label(), as_was = a.label(), moves = a.label(), keep3 = a.label();
            a.if_live(k, skip);
            a.pick(k);
            a.w(0x0803), a.w(6), a.branch(0x6600, as_was);  // btst #6, d3: emptied before
            a.w(0x0839), a.w(6), a.l(0x85c26), a.branch(0x6700, as_was);
            a.w(0x08f9), a.w(7), a.l(kPlayer1 + 0x31);  // bset #7, $80851
            a.w(0x08f9), a.w(7), a.l(kPlayer2 + 0x31);
            a.w(0x0c05), a.w(0x34), a.branch(0x6700, moves);  // cmpi.b #$34, d5 (cheering)
            a.w(0x0c05), a.w(0x38), a.branch(0x6600, as_was);
            a.bind(moves);
            a.w(0x13c5), a.l(kPlayer1 + 0x30);  // move.b d5, $80850
            a.w(0x13c5), a.l(kPlayer2 + 0x30);
            a.bind(as_was);
            call_players(players + moved[static_cast<size_t>(k)]);
            out(k);
            a.w(0x1039), a.l(ram::kGameFlags);  // move.b $80058, d0
            a.w(0x0800), a.w(3), a.branch(0x6600, keep3);
            a.w(0x0884), a.w(3);  // bclr #3, d4
            a.bind(keep3);
            down();
            a.bind(skip);
        }
        a.pop_pair();
        const int some = a.label();
        a.w(0x4a07), a.branch(0x6600, some);  // tst.b d7
        a.w(0x7c00);                          // moveq #0, d6
        a.bind(some);
        a.w(0x1039), a.l(ram::kGameFlags);  // move.b $80058, d0
        a.w(0x0200), a.w(0xd7);             // andi.b #$d7, d0
        a.w(0x0204), a.w(0x08);             // andi.b #$08, d4
        a.w(0x8004);                        // or.b d4, d0
        a.w(0x0206), a.w(0x20);             // andi.b #$20, d6
        a.w(0x8006);                        // or.b d6, d0
        a.w(0x13c0), a.l(ram::kGameFlags);  // move.b d0, $80058
        {
            const int done = a.label(), end = a.label();
            a.w(0x4a39), a.l(kOut), a.branch(0x6700, done);                // tst.b out
            a.w(0x0839), a.w(6), a.l(0x85c26), a.branch(0x6700, end);      // the gauge not empty: at once
            a.w(0x7200);                                                   // moveq #0, d1: who's to go
            for (int k = 0; k < pairs; ++k)
                for (int j = 0; j < 2; ++j) {
                    const u32 obj = (j ? kPlayer2 : kPlayer1) + kWindowOffset + static_cast<u32>(k) * kPairWindowSize;
                    const int next = a.label(), going = a.label();
                    a.w(0x0839), a.w(static_cast<u32>(j)), a.l(obj), a.branch(0x6700, next);  // btst #j, player: in
                    a.w(0x1039), a.l(obj + 0x30);                                           // move.b its move, d0
                    a.w(0x0c00), a.w(0x34), a.branch(0x6700, going);                        // cheering, walking off
                    a.w(0x0c00), a.w(0x38), a.branch(0x6600, next);                         // posing
                    a.bind(going);
                    a.w(0x08c1), a.w(static_cast<u32>(k));  // bset #k, d1
                    a.bind(next);
                }
            a.w(0x1039), a.l(kOut), a.w(0x4600), a.w(0xc200);  // move.b out, d0; not.b d0; and.b d0, d1
            a.branch(0x6700, end);                             // each one going is out
            a.w(0x5239), a.l(kOutWait);                        // addq.b #1, wait
            a.w(0x0c39), a.w(kOutMost), a.l(kOutWait);         // cmpi.b #most, wait
            a.branch(0x6500, done);
            a.bind(end);
            a.w(0x08f9), a.w(6), a.l(ram::kGameFlags);  // bset #6, $80058
            a.bind(done);
        }
        a.rts();
        call(s.loop + 22, hook);
    }
    call(s.loop + 28, each_pair(shots, Stop::None));
    // Entering names: pair 0's players where the program has them (the
    // bottom line's left and right); each other pair's, in a copy of the
    // name entry run with the pair picked (its players' score and name at
    // 085be4 and 085bf6 are the pair's, as are their keys), in their HUD
    // blocks: the name 3 letters in, the clock 8 in, the blinking prompt in
    // the player's lives and dynamite place under it. The HUD (below) leaves
    // a block whose player enters a name as it is; the copies read where
    // the blocks are from the HUD's code (blocks the editor moved: there).
    const auto window = [](int k) { return k ? kWindowOffset + static_cast<u32>(k) * kPairWindowSize : 0u; };
    std::vector<std::pair<u32, int>> block_wanted, stock_wanted;  // where the code wants player n's block's (or stock's) place
    std::array<u32, 6> block_place{}, stock_place{};
    {
        std::array<u32, 3> copy{};
        for (int k = 1; k < pairs; ++k) {
            // The prompt, for each of the pair's players: as the program's,
            // at the player's stock place.
            std::array<u32, 2> prompt{};
            for (int j = 0; j < 2; ++j) {
                const u32 was = long_at(p, s.name_prompt[static_cast<size_t>(j)] + 2);
                prompt[static_cast<size_t>(j)] = a.here();
                a.w(0x2279);  // movea.l place, a1
                stock_wanted.push_back({a.here(), 2 * k + j});
                a.l(0);
                a.bytes(p.subspan(was + 6, 0x22 - 6));
                a.jsr(branch_word(p, was + 0x22));
                a.rts();
            }
            copy[static_cast<size_t>(k)] = a.here();
            const u32 base = a.here();
            a.bytes(p.subspan(s.names, s.names_end - s.names));
            const auto here = [&](u32 at) { return base + (at - s.names); };
            const auto put_words = [&](u32 at, std::initializer_list<u32> words) {
                for (const u32 w : words) put_code(at, w, 2), at += 2;
            };
            for (int j = 0; j < 2; ++j) {
                const size_t i = static_cast<size_t>(j);
                // The blanks and the name's place: movea.l place, a1; clr.l
                // 4(a1), 12(a1) and 16(a1); lea 6(a1), a1; move.l a1, 8(a6)
                const u32 blanks = here(s.name_blanks[i]);
                put_words(blanks, {0x2279, 0, 0, 0x42a9, 4, 0x42a9, 12, 0x42a9, 16, 0x43e9, 6, 0x2d49, 8,
                                   0x4e71, 0x4e71, 0x4e71, 0x4e71, 0x4e71, 0x4e71});
                block_wanted.push_back({blanks + 2, 2 * k + j});
                put_code(here(s.name_prompt[i]) + 2, prompt[i], 4);
                put_code(here(s.name_cleared[i]), 0x2279, 2);  // movea.l place, a1
                stock_wanted.push_back({here(s.name_cleared[i]) + 2, 2 * k + j});
                put_code(here(s.name_clock[i]) + 2, 10, 2);  // lea 10(a1), a1: the clock 5 letters on from the name
            }
        }
        const u32 hook = a.here();
        a.push_pair();
        a.pick(0);
        a.jsr(s.names);
        for (int k = 1; k < pairs; ++k) {
            const int skip = a.label();
            a.w(0x1039), a.l(kPlayer1 + 1 + window(k));  // move.b, or.b: a name to enter
            a.w(0x8039), a.l(kPlayer2 + 1 + window(k));
            a.w(0x0800), a.w(5), a.branch(0x6700, skip);
            a.pick(k);
            a.jsr(copy[static_cast<size_t>(k)]);
            a.bind(skip);
        }
        a.pop_pair();
        a.rts();
        // The play loop's call and the ending's.
        const u32 end = static_cast<u32>(std::min<size_t>(p.size(), kPcbProgramEnd));
        for (u32 x = 0; x + 6 <= end; x += 2)
            if (word_at(p, x) == 0x4eb9 && long_at(p, x + 2) == s.names) call(x, hook);
    }
    // The loop goes on while anyone's in, or entering a name, in any pair;
    // so does the ending's last picture (while anyone's entering a name).
    for (const u32 offset : {0u, 1u}) {
        const u32 hook = a.here();
        for (int k = 0; k < pairs; ++k)
            for (const u32 player : {kPlayer1, kPlayer2}) {
                a.w(k || player != kPlayer1 ? 0x8039 : 0x1039);  // move.b / or.b ..., d0
                a.l(player + offset + kWindowOffset + static_cast<u32>(k) * kPairWindowSize);
            }
        a.rts();
        const auto wait = be({0x4eb9, hook >> 16, hook & 0xffff, 0x4e71, 0x4e71, 0x4e71});
        patch(s.loop + 92 + offset * 16, wait);
        if (offset == 1) {
            const u32 end = static_cast<u32>(std::min<size_t>(p.size(), kPcbProgramEnd));
            for (u32 x = 0; x + 16 <= end; x += 2)
                if (x != s.loop + 108 && at(p, x, {0x10, 0x39, 0x00, 0x08, 0x08, 0x21, 0x80, 0x39, 0x00, 0x08, 0x0e, 0xe1, 0x08, 0x00, 0x00, 0x05}))
                    patch(x, wait);
        }
    }
    // The red bird: a bird for each player in, of every pair (its target,
    // at 50 in it, the player in the pair's window), as for players 1 and 2.
    {
        const u32 x = s.bird, slot = long_at(p, x + 12), two = x + 10 + p[x + 9];
        const u32 hook = a.here();
        const int end = a.label();
        for (int k = 0; k < pairs; ++k)
            for (int j = 0; j < 2; ++j) {
                const u32 obj = (j ? kPlayer2 : kPlayer1) + window(k);
                const int next = a.label();
                a.w(0x0839), a.w(static_cast<u32>(j)), a.l(obj), a.branch(0x6700, next);  // btst #j, in
                a.jsr(slot);
                a.branch(0x6600, end);  // none free
                const size_t body = a.code.size();
                a.bytes(p.subspan(x + 18, two - (x + 18)));
                for (size_t i = body; i + 8 <= a.code.size(); i += 2)
                    if (at(a.code, static_cast<u32>(i), {0x23, 0x7c, 0x00, 0x08, 0x08, 0x20, 0x00, 0x50})) put_code(origin + static_cast<u32>(i) + 2, obj, 4);
                a.bind(next);
            }
        a.bind(end);
        a.rts();
        jump(x, hook);
    }
    // Type 18's test of the players' moves 8 and c: every player's.
    {
        const u32 x = s.sighted, yes = x + 40, no = x + 40 + static_cast<u32>(static_cast<s32>(static_cast<s8>(p[x + 39])));
        const u32 hook = a.here();
        const int seen = a.label();
        for (int k = 0; k < pairs; ++k)
            for (const u32 move : {long_at(p, x + 4), long_at(p, x + 24)})
                for (const u32 v : {u32{p[x + 3]}, u32{p[x + 13]}}) a.w(0x0c39), a.w(v), a.l(move + window(k)), a.branch(0x6700, seen);
        a.flags(0);
        a.rts();
        a.bind(seen);
        a.flags(4);
        a.rts();
        patch(x, be({0x4eb9, hook >> 16, hook & 0xffff, 0x6700 | ((yes - (x + 8)) & 0xff), 0x6000 | ((no - (x + 10)) & 0xff)}));
    }
    // The script's f7 step (more dynamite than n): pair 0's players' added
    // up, and each other pair's with a player in, then shared out among
    // those pairs (so n is for two players, as it was).
    {
        const u32 x = s.dynamite;
        const u32 hook = a.here();
        a.w(0x48e7), a.w(0x3000);  // movem.l d2-d3, -(a7)
        a.w(0x7200), a.w(0x7400);  // moveq #0, d1; moveq #0, d2
        for (int k = 0; k < pairs; ++k) {
            const int skip = a.label();
            if (k) {
                a.w(0x1639), a.l(kPairsLive + 1);  // move.b $e0013, d3: who's in
                a.w(0x0203), a.w(3u << (2 * k));   // andi.b #pair's, d3
                a.branch(0x6700, skip);
            }
            for (const u32 dynamite : {long_at(p, x + 2), long_at(p, x + 8)}) {
                a.w(0x7600);                                        // moveq #0, d3
                a.w(0x1639), a.l(dynamite + window(k)), a.w(0xd243);  // move.b dynamite, d3; add.w d3, d1
            }
            a.w(0x5242);  // addq.w #1, d2
            a.bind(skip);
        }
        a.w(0x82c2);               // divu.w d2, d1
        a.w(0x4cdf), a.w(0x000c);  // movem.l (a7)+, d2-d3
        a.rts();
        patch(x, be({0x4eb9, hook >> 16, hook & 0xffff, 0x4e71, 0x4e71, 0x4e71}));
    }
    // The ending: each pair's players out (to their names), as pair 0's;
    // the maps: both (0) if no one dropped out, as it was, or if a cowboy
    // and an Indian are still in; else the one character in (1 the
    // cowboy, 2 the Indian). Then the other pairs' games are over.
    {
        const u32 map = s.ending_end - 48, alone = map + 20, choice = long_at(p, map + 14);
        const u32 out = routine(s.ending, map);
        u32 cowboys = 0, indians = 0;
        for (int k = 0; k < pairs; ++k)
            for (int j = 0; j < 2; ++j) (character(k, j) ? indians : cowboys) |= 1u << (2 * k + j);
        const u32 hook = a.here();
        const int both = a.label(), cowboy = a.label(), indian = a.label(), done = a.label();
        a.push_pair();
        for (int k = 0; k < pairs; ++k) a.pick(k), a.jsr(out);
        a.pop_pair();
        a.w(0x0839), a.w(2), a.l(ram::kGameFlags), a.branch(0x6600, both);  // btst #2, $80058: no one dropped out
        a.w(0x1039), a.l(kPairsLive + 1);                                    // move.b $e0013, d0: who's in
        a.w(0x1200);                                                         // move.b d0, d1
        a.w(0x0200), a.w(cowboys), a.w(0x0201), a.w(indians);                // andi.b
        a.w(0x4a00), a.branch(0x6700, indian);                               // tst.b d0
        a.w(0x4a01), a.branch(0x6700, cowboy);                               // tst.b d1
        a.bind(both);
        a.w(0x13fc), a.w(p[map + 13]), a.l(choice);
        a.branch(0x6000, done);
        a.bind(cowboy);
        a.w(0x13fc), a.w(p[alone + 13]), a.l(choice);
        a.branch(0x6000, done);
        a.bind(indian);
        a.w(0x13fc), a.w(p[alone + 23]), a.l(choice);
        a.bind(done);
        a.push_pair();
        for (int k = 1; k < pairs; ++k) {
            a.pick(k);
            a.w(0x0239), a.w(0xfc), a.l(ram::kGameFlags);  // andi.b #$fc, $80058
        }
        a.pop_pair();
        a.rts();
        call_on(s.ending, hook, s.ending_end);
    }
    // The sprites: the other pairs' players and shots, after pair 0's, each
    // player in colours of its own. A pair's player 1's sprites in palette 0
    // and its character's (1 the cowboy's, 2 the Indian's: its setup's
    // colour as dumped) take them from the pair's palette bank
    // (sprite_bank(): the tile word's top bits) as 0 and 1, its player 2's
    // as 11 and 2. The banks, made from the program's palettes as they are
    // (so they fade with them) whenever palettes 0-2 aren't as they were (a
    // copy of them at kSeen, in bank 3's pens, which nothing shows): 0 and
    // 11 with each one's crosshair's pens (its side's crosshair: player 1's
    // 0-2, player 2's 5-7, crosshair_pens(), whatever its character), 1 and
    // 2 with its clothes' (the cowboy's 10-14, the Indian's 0-5), each pen's
    // red, green and blue taken from the pen's own as the player's tint has
    // it (kTints).
    {
        // Which of a pen's red, green, blue (0-2) each of the new one's is
        // (tint_channels()).
        using Map = std::array<int, 3>;
        const auto tint = [](int ch, int t) -> Map { return tint_channels(ch, t); };
        const std::array<std::pair<int, int>, 2> kClothes = {tinted_pens(0), tinted_pens(1)};
        std::array<u32, 2> clothes{};  // each character's palette
        for (int ch = 0; ch < 2; ++ch) {
            clothes[static_cast<size_t>(ch)] = word_at(dump, pp.colour[ch]) & 15u;
            if (clothes[static_cast<size_t>(ch)] < 1 || clothes[static_cast<size_t>(ch)] > 2) {
                error = "The players' colours aren't the program's own.";
                return {};
            }
        }
        constexpr u32 kPalette = 0x8e800, kBank = 0x200, kColours = 32;  // a bank's 256 pens; 16 to a palette
        constexpr u32 kSeen = kPalette + 3 * kBank;
        const auto pen = [&](u32 from, u32 to, const Map &m) {
            a.w(0x3039), a.l(from);  // move.w from, d0
            a.w(0x7200);             // moveq #0, d1
            for (int o = 0; o < 3; ++o) {
                a.w(0x3400);  // move.w d0, d2
                if (m[static_cast<size_t>(o)]) a.w(0xe04a | (static_cast<u32>(4 * m[static_cast<size_t>(o)]) & 7) << 9);  // lsr.w #n, d2
                a.w(0x0242), a.w(0xf);                                                                                // andi.w #$f, d2
                if (o) a.w(0xe14a | (static_cast<u32>(4 * o) & 7) << 9);                                              // lsl.w #n, d2
                a.w(0x8242);  // or.w d2, d1
            }
            a.w(0x33c1), a.l(to);  // move.w d1, to
        };
        // A pen in a colour of its own (kCustom): each channel the pen's
        // dimmest plus the colour's share of how much its brightest is
        // over it (custom_channel(), custom_channels() of character `ch`).
        const auto own_pen = [&](u32 from, u32 to, int ch, u32 rgb) {
            const auto [high, low] = custom_channels(ch);
            a.w(0x48e7), a.w(0x1800);  // movem.l d3-d4, -(sp)
            a.w(0x3039), a.l(from);    // move.w from, d0
            a.w(0x7200);               // moveq #0, d1
            a.w(0x3600);               // move.w d0, d3
            if (high) a.w(0xe04b | (static_cast<u32>(4 * high) & 7) << 9);  // lsr.w #n, d3
            a.w(0x0243), a.w(0xf);     // andi.w #$f, d3
            a.w(0x3800);               // move.w d0, d4
            if (low) a.w(0xe04c | (static_cast<u32>(4 * low) & 7) << 9);    // lsr.w #n, d4
            a.w(0x0244), a.w(0xf);     // andi.w #$f, d4
            a.w(0x9644);               // sub.w d4, d3
            a.w(0x6402), a.w(0x7600);  // bcc.s +2; moveq #0, d3 (dimmer than the dimmest: none over it)
            for (int o = 0; o < 3; ++o) {
                const u32 share = rgb >> (8 - 4 * o) & 15;  // red, green, blue
                if (!share) {
                    a.w(0x3404);  // move.w d4, d2
                } else {
                    a.w(0x3403);  // move.w d3, d2
                    if (share < 15) {
                        a.w(0xc4fc), a.w(share);  // mulu.w #share, d2
                        a.w(0x5e42);              // addq.w #7, d2
                        a.w(0x84fc), a.w(15);     // divu.w #15, d2
                    }
                    a.w(0xd444);  // add.w d4, d2
                }
                if (o) a.w(0xe14a | (static_cast<u32>(4 * o) & 7) << 9);  // lsl.w #n, d2
                a.w(0x8242);  // or.w d2, d1
            }
            a.w(0x33c1), a.l(to);      // move.w d1, to
            a.w(0x4cdf), a.w(0x0018);  // movem.l (sp)+, d3-d4
        };
        const auto copy = [&](u32 from, u32 to, int longs) {
            const int loop = a.label();
            a.w(0x41f9), a.l(from), a.w(0x43f9), a.l(to);              // lea from, a0; lea to, a1
            a.w(0x7000 | static_cast<u32>(longs - 1));                 // moveq #longs-1, d0
            a.bind(loop);
            a.w(0x22d8);              // move.l (a0)+, (a1)+
            a.branch(0x51c8, loop);   // dbra d0
        };
        // Tags the sprites from a2 to a6 that have no bank: palette 0 as
        // `cross` and palette `own` as `wear`, of bank `bank`.
        const auto tag = [&](u32 bank, u32 own, u32 cross, u32 wear) {
            const int loop = a.label(), done = a.label(), next = a.label(), other = a.label(), set = a.label();
            a.bind(loop);
            a.w(0xb5ce), a.branch(0x6400, done);  // cmpa.l a6, a2; bcc done
            a.w(0x322a), a.w(2), a.w(0x0241), a.w(0xc000), a.branch(0x6600, next);  // move.w 2(a2), d1; andi.w #$c000, d1; bne next
            a.w(0x3012), a.w(0x0240), a.w(0xf);   // move.w (a2), d0; andi.w #$f, d0
            a.branch(0x6600, other);              // bne other
            if (cross) a.w(0x0052), a.w(cross);   // ori.w #cross, (a2)
            a.branch(0x6000, set);
            a.bind(other);
            a.w(0x0c40), a.w(own), a.branch(0x6600, next);  // cmpi.w #own, d0; bne next
            if (wear != own) a.w(0x0252), a.w(0xfff0), a.w(0x0052), a.w(wear);  // andi.w #$fff0, (a2); ori.w #wear, (a2)
            a.bind(set);
            a.w(0x006a), a.w(bank << 14), a.w(2);  // ori.w #bank, 2(a2)
            a.bind(next);
            a.w(0x508a);  // addq.l #8, a2
            a.branch(0x6000, loop);
            a.bind(done);
        };
        const u32 hook = a.here();
        const int alone = a.label();
        a.if_others(alone);
        a.push_pair();
        {
            const int same = a.label(), cmp = a.label();
            a.w(0x41f9), a.l(kPalette), a.w(0x43f9), a.l(kSeen);  // lea palettes, a0; lea seen, a1
            a.w(0x7000 | (3 * kColours / 4 - 1));                 // moveq #23, d0
            a.bind(cmp);
            a.w(0xb388);              // cmpm.l (a0)+, (a1)+
            a.branch(0x56c8, cmp);    // dbne d0
            a.branch(0x6700, same);   // beq: as they were
            copy(kPalette, kSeen, 3 * kColours / 4);
            for (int k = 1; k < pairs; ++k) {
                const u32 bank = kPalette + static_cast<u32>(k) * kBank;
                for (int j = 0; j < 2; ++j) {
                    const int ch = character(k, j);
                    const PlayerLook &look = looks[static_cast<size_t>(2 * k + j - 2)];
                    const int colour = look.colour;
                    const Map m = tint(ch, colour);
                    // Pen `n` of `from` into `to`, as character `of`'s.
                    const auto make = [&](u32 from, u32 to, u32 n, int of) {
                        if (colour == kCustom) own_pen(from + 2 * n, to + 2 * n, of, look.rgb);
                        else pen(from + 2 * n, to + 2 * n, of == ch ? m : tint(of, colour));
                    };
                    const u32 own = kPalette + clothes[static_cast<size_t>(ch)] * kColours;
                    const u32 cross = bank + (j ? 11 : 0) * kColours, wear = bank + (j ? 2 : 1) * kColours;
                    copy(kPalette, cross, kColours / 4);
                    copy(own, wear, kColours / 4);
                    // The crosshair is the side's (j), whatever the character.
                    const auto [cross_first, cross_last] = crosshair_pens(j);
                    for (int n = cross_first; n <= cross_last; ++n) make(kPalette, cross, static_cast<u32>(n), j);
                    for (u32 n = static_cast<u32>(kClothes[static_cast<size_t>(ch)].first);
                         n <= static_cast<u32>(kClothes[static_cast<size_t>(ch)].second); ++n)
                        make(own, wear, n, ch);
                }
            }
            a.bind(same);
        }
        for (int k = 1; k < pairs; ++k) {
            const int skip = a.label();
            a.if_live(k, skip);
            a.pick(k);
            for (int j = 0; j < 2; ++j) {
                const int loop = a.label(), empty = a.label();
                a.w(0x244e);  // movea.l a6, a2: its first sprite
                a.w(0x41f9), a.l(j ? kPlayer2 : kPlayer1);              // lea player, a0
                a.w(0x7e00 | ((kPlayer2 - kPlayer1) / 0x60 - 1));      // moveq #17, d7
                a.bind(loop);
                a.w(0x4a10), a.branch(0x6700, empty);  // tst.b (a0)
                a.jsr(s.draw_one);
                a.bind(empty);
                a.w(0x41e8), a.w(0x60);  // lea $60(a0), a0
                a.branch(0x51cf, loop);  // dbra d7
                tag(static_cast<u32>(k), clothes[static_cast<size_t>(character(k, j))], j ? 11 : 0, j ? 2 : 1);
            }
            a.bind(skip);
        }
        a.pop_pair();
        a.bind(alone);
        a.w(0x45f9), a.l(0x818a0);  // lea $818a0, a2 (as it was)
        a.rts();
        patch(s.draw, be({0x4eb9, hook >> 16, hook & 0xffff}));
    }
    // A scene's setup and the last boss's million for each pair's players.
    {
        std::array<u32, 3> copy{};
        for (int k = 0; k < pairs; ++k) {
            copy[static_cast<size_t>(k)] = routine(s.scene, s.scene_end);
            for (u32 at = s.scene; at + 4 <= s.scene_end; at += 2) for_pair(k, at, copy[static_cast<size_t>(k)] + (at - s.scene));
        }
        const u32 hook = a.here();
        a.push_pair();
        a.pick(0);
        a.jsr(copy[0]);
        for (int k = 1; k < pairs; ++k) {
            const int skip = a.label();
            a.if_live(k, skip);
            a.pick(k);
            a.jsr(copy[static_cast<size_t>(k)]);
            spread(k, 0);
            spread(k, 1);
            a.bind(skip);
        }
        a.pop_pair();
        a.rts();
        call_on(s.scene, hook, s.scene_end);
    }
    call_on(s.points, each_pair(routine(s.points, s.points_end), Stop::None), s.points_end);
    // What hits a player, and what the players' shots hit, for each pair.
    jump(s.hit_player, each_pair(from_here(s.hit_player), Stop::None));
    for (const Places::Hit &h : s.hits) jump(h.at, each_pair(from_here(h.at), h.stop));
    // The aim: a pair with a player in, from one that goes round by the
    // enemy's slot and the frame; a2 in its window. With none, as it was.
    {
        const u32 body = from_here(s.target);
        const u32 hook = a.here();
        const int none = a.label();
        a.push_pair();
        a.w(0x48e7), a.w(0x6200);    // movem.l d1-d2/d6, -(a7)
        a.w(0x2408);                 // move.l a0, d2
        a.w(0xea8a);                 // lsr.l #5, d2
        a.w(0xd479), a.l(0x8004e);   // add.w $8004e, d2 (the frames)
        a.w(0x0282), a.l(0xffff);    // andi.l #$ffff, d2
        a.w(0x84fc), a.w(3);         // divu #3, d2
        a.w(0x4842);                 // swap d2
        for (int i = 0; i < 3; ++i) {
            const int next = a.label(), in = a.label(), hit = a.label();
            a.w(0x33c2), a.l(kPairPort);  // move.w d2, port
            a.w(0x0839), a.w(0), a.l(kPlayer1), a.branch(0x6600, in);
            a.w(0x0839), a.w(1), a.l(kPlayer2), a.branch(0x6700, next);
            a.bind(in);
            a.w(0x3f02);  // move.w d2, -(a7)
            a.jsr(body);
            a.branch(0x6700, hit);
            a.w(0x341f);  // move.w (a7)+, d2
            a.branch(0x6000, next);
            a.bind(hit);
            a.w(0x341f);                                // move.w (a7)+, d2
            a.w(0x7200), a.w(0x3202);                   // moveq #0, d1; move.w d2, d1
            a.w(0x7c0d), a.w(0xeda9);                   // moveq #13, d6; lsl.l d6, d1
            a.w(0x0681), a.l(kWindowOffset);            // addi.l #$30000, d1
            a.w(0xb5fc), a.l(kPlayer1);                 // cmpa.l #80820, a2
            const int keep = a.label();
            a.branch(0x6500, keep);
            a.w(0xb5fc), a.l(kPlayersEnd);
            a.branch(0x6400, keep);
            a.w(0xd5c1);  // adda.l d1, a2
            a.bind(keep);
            a.w(0x4cdf), a.w(0x0046);  // movem.l (a7)+, d1-d2/d6
            a.pop_pair();
            a.flags(4);
            a.rts();
            a.bind(next);
            a.w(0x5242), a.w(0x0c42), a.w(3);  // addq.w #1, d2; cmpi.w #3, d2
            const int wrap = a.label();
            a.branch(0x6500, wrap);
            a.w(0x7400);  // moveq #0, d2
            a.bind(wrap);
        }
        a.bind(none);
        a.w(0x4cdf), a.w(0x0046);  // movem.l (a7)+, d1-d2/d6
        a.pop_pair();              // the pair it was, as it was
        a.jmp(body);
        jump(s.target, hook);
    }
    // A continue's CONTINUE? text: none (the HUD has each one's count).
    {
        const u32 hook = a.here();
        a.rts();
        for (const u32 w : s.waiting) call(w, hook);
    }
    // The HUD: a block the size of 1UP's (two letters and eight digits) for
    // each player, all on top, 1P to 6P. With six, 1P, 2P and 3P on the
    // text layer's top line (2P where the hi score was, 3P where 2UP was),
    // 4P, 5P and 6P on the line under it; with four, 1P and 2P where 1UP
    // and 2UP were, 3P and 4P under them. The program's own TOP, 1UP and 2UP don't
    // draw (each returns at once): the blocks have every player's letters
    // and score, in the player's colour.
    // In a continue, CONT and its count; waiting, START (a credit or free
    // play) or COIN, and the credits, by turns. Players 3 to 6 have their
    // lives and dynamite as well, on the line under the blocks, each as its
    // number, the ball, the lives after this one, the stick (the bottom
    // left of the dynamite's four) and its count, in the game's own HUD
    // letters (players 1 and 2 keep theirs in the corners): with six, 3 to
    // 6 eight letters apart; with four, 3 and 4 under their blocks.
    // The attract screens have the top line the last game left (054d8
    // keeps it as the game ends, 054ee puts it back): here, each player's
    // score is kept, and the blocks drawn with it, lives and dynamite left out.
    for (const u32 t : s.hud_texts) patch(t, be({0x4e75}));
    {
        const int digits = a.label(), blocks = a.label();
        const u32 hook = a.here();
        a.jsr(long_at(p, s.loop + 78) + 6);  // past its first call, TOP's
        a.bind(blocks);
        const auto text = [&](const char *t) {
            for (; *t; ++t) a.w(0x32fc), a.w(*t == ' ' ? 0u : static_cast<u32>(*t));  // move.w #c, (a1)+
        };
        constexpr u32 kStocks = kHudTop + 2 * 0x40;
        const int across = pairs == 3 ? 3 : 2;           // blocks on a line
        const u32 apart = pairs == 3 ? 22 : 44;           // 11 or 22 letters
        const u32 stocks_apart = pairs == 3 ? 16 : 44;    // 8 or 22 letters
        for (int n = 0; n < 2 * pairs; ++n) {
            const int k = n / 2, j = n % 2;
            const u32 obj = (j ? kPlayer2 : kPlayer1) + kWindowOffset + static_cast<u32>(k) * kPairWindowSize;
            const u32 colour = text_colour(n, looks), side = j ? 0x2000 : 0x1000;
            const u32 at = kHudTop + static_cast<u32>(n / across) * 0x40 + static_cast<u32>(n % across) * apart;
            const int out = a.label(), play = a.label(), start = a.label(), credits = a.label(), blank = a.label(),
                      next = a.label(), live = a.label(), end = a.label();
            block_place[static_cast<size_t>(n)] = a.here() + 2;
            a.w(0x43f9), a.l(at);  // lea block, a1
            a.w(0x32fc), a.w(colour | static_cast<u32>('1' + n));  // 1P to 6P
            a.w(0x32fc), a.w(colour | 'P');
            a.w(0x4a39), a.l(kAttract), a.branch(0x6700, live);  // tst.b attract
            a.w(0x41f9), a.l(kKept + 4 * static_cast<u32>(n)), a.w(0x7403);  // lea kept, a0; moveq #3, d2
            a.branch(0x6100, digits);
            a.branch(0x6000, end);
            a.bind(live);
            if (n >= 2) a.w(0x0839), a.w(5), a.l(obj + 1), a.branch(0x6600, end);  // btst #5: entering its name
            a.w(0x4a39), a.l(obj), a.branch(0x6700, out);                     // tst.b in
            a.w(0x0c39), a.w(0x28), a.l(obj + 0x30), a.branch(0x6600, play);  // cmpi.b #$28, move
            text(" CONT ");
            a.w(0x7000), a.w(0x1039), a.l(obj + 3), a.w(0x32c0);  // the count, a digit
            text(" ");
            a.branch(0x6000, next);
            a.bind(play);
            a.w(0x41f9), a.l(obj + 0x40), a.w(0x7403);  // lea score, a0; moveq #3, d2
            a.branch(0x6100, digits);
            a.branch(0x6000, next);
            a.bind(out);
            a.w(0x0839), a.w(5), a.l(0x8004f), a.branch(0x6700, credits);  // by turns
            a.w(0x0839), a.w(7), a.l(0x8002a), a.branch(0x6600, start);    // free play
            a.w(0x4a39), a.l(0x8002d), a.branch(0x6600, start);            // credits
            text(" COIN   ");
            a.branch(0x6000, next);
            a.bind(start);
            text(" START  ");
            a.branch(0x6000, next);
            a.bind(credits);
            a.w(0x0839), a.w(7), a.l(0x8002a), a.branch(0x6600, blank);
            text(" ");
            for (u32 t = 0x36c; t <= 0x370; ++t) a.w(0x32fc), a.w(t);  // the game's CREDIT
            a.w(0x41f9), a.l(0x8002d), a.w(0x7400);                    // lea credits, a0; moveq #0, d2
            a.branch(0x6100, digits);
            a.branch(0x6000, next);
            a.bind(blank);
            text("        ");
            a.bind(next);
            if (n >= 2) {  // its lives and dynamite
                const int none = a.label(), done = a.label();
                stock_place[static_cast<size_t>(n)] = a.here() + 2;
                a.w(0x43f9), a.l(kStocks + static_cast<u32>(n - 2) * stocks_apart);  // lea stock, a1
                a.w(0x4a39), a.l(obj), a.branch(0x6700, none);                     // tst.b in
                a.w(0x0c39), a.w(0x28), a.l(obj + 0x30), a.branch(0x6700, none);  // cmpi.b #$28, move
                a.w(0x32fc), a.w(colour | static_cast<u32>('1' + n));            // its number
                a.w(0x32fc), a.w(side | 0x364);                                   // the ball
                a.w(0x7000), a.w(0x1039), a.l(obj + 0x4c);  // moveq #0, d0; move.b lives, d0
                a.w(0x5300), a.w(0x6a02), a.w(0x7000);      // subq.b #1, d0; bpl.s; moveq #0, d0
                a.w(0x0c00), a.w(9), a.w(0x6302), a.w(0x7009);  // cmpi.b #9, d0; bls.s; moveq #9, d0
                a.w(0x0640), a.w(0x30), a.w(0x32c0);            // addi.w #'0', d0; move.w d0, (a1)+
                text(" ");
                a.w(0x32fc), a.w(side | 0x361);                // the stick
                a.w(0x7000), a.w(0x1039), a.l(obj + 0x4d);     // moveq #0, d0; move.b dynamite, d0
                a.w(0x0c40), a.w(99), a.w(0x6302), a.w(0x7063);  // cmpi.w #99, d0; bls.s; moveq #99, d0
                a.w(0x80fc), a.w(10);                            // divu.w #10, d0
                a.w(0x3200), a.w(0x0641), a.w(0x30), a.w(0x32c1);  // the tens
                a.w(0x4840), a.w(0x0640), a.w(0x30), a.w(0x32c0);  // swap d0: the ones
                a.branch(0x6000, done);
                a.bind(none);
                text("       ");
                a.bind(done);
            }
            a.bind(end);
        }
        a.rts();
        // 054ee: the blocks for the attract screens, with the kept scores.
        const u32 put = a.here();
        a.w(0x50f9), a.l(kAttract);  // st.b attract
        a.branch(0x6100, blocks);
        a.w(0x51f9), a.l(kAttract);  // sf.b attract
        a.rts();
        // 054d8: as a game ends, each player's score kept.
        const u32 keep = a.here();
        for (int n = 0; n < 2 * pairs; ++n) {
            const u32 obj = (n % 2 ? kPlayer2 : kPlayer1) + kWindowOffset + static_cast<u32>(n / 2) * kPairWindowSize;
            a.w(0x23f9), a.l(obj + 0x40), a.l(kKept + 4 * static_cast<u32>(n));  // move.l score, kept
        }
        a.rts();
        patch(s.keep_top, be({0x4ef9, keep >> 16, keep & 0xffff}));
        patch(s.put_top, be({0x4ef9, put >> 16, put & 0xffff}));
        // digits: d2+1 BCD bytes from a0 as digits at a1.
        a.bind(digits);
        a.w(0x7000), a.w(0x1018);               // moveq #0, d0; move.b (a0)+, d0
        a.w(0x3200), a.w(0xe849);               // move.w d0, d1; lsr.w #4, d1
        a.w(0x0641), a.w(0x30), a.w(0x32c1);    // addi.w #'0', d1; move.w d1, (a1)+
        a.w(0x0240), a.w(0xf);                  // andi.w #$f, d0
        a.w(0x0640), a.w(0x30), a.w(0x32c0);    // addi.w #'0', d0; move.w d0, (a1)+
        a.branch(0x51ca, digits);               // dbra d2
        a.rts();
        call(s.loop + 76, hook);
        for (const auto &[at, n] : block_wanted) put_code(at, block_place[static_cast<size_t>(n)], 4);
        for (const auto &[at, n] : stock_wanted) put_code(at, stock_place[static_cast<size_t>(n)], 4);
    }
    // The copies of the players' code have what the patches change in it.
    for (const Patch &h : patches)
        if (in_code(h.at) && h.at + h.now.size() <= pc->to)
            for (int k = 1; k < pairs; ++k)
                std::copy(h.now.begin(), h.now.end(), a.code.begin() + (copy_at[static_cast<size_t>(k)] - origin + (h.at - pc->from)));
    a.resolve();
    return std::move(a.code);
}

}  // namespace

int players(std::span<const u8> program) {
    const std::optional<Block> b = six_block(program);
    return b ? b->players : 2;
}

std::vector<PlayersHud> players_hud(std::span<const u8> program) {
    std::vector<PlayersHud> out;
    const std::optional<Block> b = six_block(program);
    if (!b) return out;
    const auto hi = [](u32 v) { return static_cast<int>(v >> 8); };
    const auto lo = [](u32 v) { return static_cast<int>(v & 0xff); };
    // The first of `pattern` in the block, past its lea's opcode.
    const auto find = [&](std::initializer_list<int> pattern) -> u32 {
        for (u32 a = b->block; a + pattern.size() <= b->end; a += 2)
            if (at(program, a, pattern)) return a + 2;
        return 0;
    };
    for (int n = 0; n < b->players; ++n) {
        const u32 colour = text_colour(n, b->looks), side = n % 2 ? 0x2000 : 0x1000;
        const u32 number = colour | static_cast<u32>('1' + n), p = colour | 'P';
        // lea block, a1; move.w #nP's number, (a1)+; move.w #P, (a1)+
        const u32 block = find({0x43, 0xf9, -1, -1, -1, -1, 0x32, 0xfc, hi(number), lo(number), 0x32, 0xfc, hi(p), lo(p)});
        if (!block) return {};
        out.push_back({n + 1, false, block});
        if (n < 2) continue;
        // lea stock, a1; tst.b in; beq.w; cmpi.b #$28, move; beq.w; its number; the ball
        const u32 ball = side | 0x364;
        const u32 stock = find({0x43, 0xf9, -1, -1, -1, -1, 0x4a, 0x39, -1, -1, -1, -1, 0x67, 0x00, -1, -1, 0x0c, 0x39, 0x00,
                                0x28, -1, -1, -1, -1, 0x67, 0x00, -1, -1, 0x32, 0xfc, hi(number), lo(number), 0x32,
                                0xfc, hi(ball), lo(ball)});
        if (!stock) return {};
        out.push_back({n + 1, true, stock});
    }
    return out;
}

std::array<int, 3> tint_channels(int character, int tint) {
    if (tint == character || tint < 0 || static_cast<size_t>(tint) >= kTintChannels.size()) return {0, 1, 2};
    const int high = character ? 0 : 2, low = character ? 2 : 0, c = kTintChannels[static_cast<size_t>(tint)];
    return {c & 1 ? high : low, c & 2 ? high : low, c & 4 ? high : low};
}

std::pair<int, int> tinted_pens(int character) { return character ? std::pair{0, 5} : std::pair{10, 14}; }

std::pair<int, int> custom_channels(int character) { return character ? std::pair{0, 2} : std::pair{2, 0}; }

int nearest_tint(u32 rgb) {
    const int c[3] = {static_cast<int>(rgb >> 8 & 15), static_cast<int>(rgb >> 4 & 15), static_cast<int>(rgb & 15)};
    const int most = std::max({c[0], c[1], c[2]}), least = std::min({c[0], c[1], c[2]});
    if (3 * (most - least) <= most) return -1;  // grey (black and white too)
    int best = 0, best_far = 1 << 30;
    for (int t = 0; t < static_cast<int>(kTintChannels.size()); ++t) {
        int far = 0;
        for (int o = 0; o < 3; ++o) {
            const int d = 15 * c[o] - (kTintChannels[static_cast<size_t>(t)] >> o & 1 ? 15 * most : 0);
            far += d * d;
        }
        if (far < best_far) best = t, best_far = far;
    }
    return best;
}

std::pair<int, int> crosshair_pens(int side) { return side ? std::pair{5, 7} : std::pair{0, 2}; }

PlayerLook six_look(int player) { return {(player - 1) % 2, player - 1}; }

std::vector<PlayerLook> six_looks(std::span<const u8> program) {
    const std::optional<Block> b = six_block(program);
    return b ? b->looks : std::vector<PlayerLook>{};
}

bool set_players(std::span<const u8> p, std::span<const u8> dump, int count, u32 free_from, ScriptWrites &out,
                 std::string &error) {
    std::vector<PlayerLook> looks = six_looks(p);
    looks.resize(static_cast<size_t>(std::max(count - 2, 0)));
    for (size_t i = six_looks(p).size(); i < looks.size(); ++i) looks[i] = six_look(static_cast<int>(i) + 3);
    return set_players(p, dump, count, looks, free_from, out, error);
}

bool set_players(std::span<const u8> p, std::span<const u8> dump, int count, const std::vector<PlayerLook> &looks,
                 u32 free_from, ScriptWrites &out, std::string &error) {
    out = {};
    if (count != 2 && count != 4 && count != 6) {
        error = "Players: 2, 4 or 6.";
        return false;
    }
    if (count > 2 && looks.size() != static_cast<size_t>(count - 2)) {
        error = "Players 3 on: a look each.";
        return false;
    }
    for (const PlayerLook &l : looks)
        if (l.character < 0 || l.character > 1 || l.colour < 0 || l.colour > kCustom || l.rgb > 0xfff) {
            error = "A player's character is 1 or 2, its colour one of six or its own (0xRGB).";
            return false;
        }
    // Where the HUD has the players' blocks, kept if the count is the same.
    std::vector<std::pair<PlayersHud, u32>> hud;
    if (players(p) == count)
        for (const PlayersHud &h : players_hud(p)) hud.push_back({h, long_at(p, h.place)});
    // The debug tools hook some of the calls these hook: off while the
    // players' patches are made, then on again over them.
    std::vector<bool> tools;
    const std::vector<u8> plain = without_debug_tools(p, tools);
    std::vector<u8> rom = without_six(plain);
    if (count > 2) {
        if (p.size() <= kNativeProgram) {
            error = "Four or six players need native mode (File > Native mode).";
            return false;
        }
        const std::optional<Places> s = find_places(rom, error);
        if (!s) return false;
        const std::span<const u8> d = as_dumped(rom, dump);
        std::vector<Patch> patches;
        const int pairs = count / 2;
        const size_t code = build(rom, d, *s, pairs, looks, 0, patches, error).size();
        if (!code) return false;
        if (patches.size() > 0xff) {
            error = "Too many places to change.";
            return false;
        }
        const u32 size = kSixHead + kSixPatch * static_cast<u32>(patches.size()) + static_cast<u32>(code);
        const std::optional<u32> block = free_from ? free_place(rom, std::max(free_from, kNativeProgram), size) : std::nullopt;
        if (!block) {
            error = "The program ROM has no room left for it.";
            return false;
        }
        const u32 origin = *block + kSixHead + kSixPatch * static_cast<u32>(patches.size());
        const std::vector<u8> hooks = build(rom, d, *s, pairs, looks, origin, patches, error);
        if (hooks.size() != code) return false;
        const auto put = [&](u32 at, u32 v, int bytes) {
            for (int i = 0; i < bytes; ++i) rom[at + static_cast<u32>(i)] = static_cast<u8>(v >> (8 * (bytes - 1 - i)));
        };
        std::copy(kSixMagic.begin(), kSixMagic.end(), rom.begin() + *block);
        put(*block + 6, static_cast<u32>(count), 1);
        put(*block + 7, static_cast<u32>(patches.size()), 1);
        put(*block + 8, size, 4);
        for (size_t i = 0; i < patches.size(); ++i) {
            const Patch &h = patches[i];
            const u32 e = *block + kSixHead + kSixPatch * static_cast<u32>(i);
            put(e, h.at, 4);
            put(e + 4, static_cast<u32>(h.was.size()), 2);
            put(e + 6, 0, 2);
            std::copy(h.was.begin(), h.was.end(), rom.begin() + e + 8);
            std::copy(h.now.begin(), h.now.end(), rom.begin() + h.at);
        }
        std::copy(hooks.begin(), hooks.end(), rom.begin() + origin);
        for (const PlayersHud &h : players_hud(rom))
            for (const auto &[was, place] : hud)
                if (was.player == h.player && was.stock == h.stock) put(h.place, place, 4);
    }
    if (std::find(tools.begin(), tools.end(), true) != tools.end()) {
        ScriptWrites again;
        if (!set_debug_tools(rom, tools, free_from, again, error)) {
            error = "The debug tools on don't go with " + std::to_string(count) + " players: " + error;
            return false;
        }
        for (const ScriptWrites::Write &w : again.writes)
            std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
    }
    changes(p, rom, out);
    return true;
}

std::vector<u8> without_players(std::span<const u8> program) { return without_six(program); }

}  // namespace tad::bloodbro
