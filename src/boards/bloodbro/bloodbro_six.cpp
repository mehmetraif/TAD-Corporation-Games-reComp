// SPDX-License-Identifier: GPL-3.0-or-later
// Native mode's four or six players: two or three pairs, each the
// program's own two players, a cowboy and an Indian (players 1, 3 and 5
// are player 1 to the program, 2, 4 and 6 player 2). The board keeps a pair's RAM in a bank of
// its own (Board::kPairPort); the code here, put in the program's native
// room, runs the program's routines for players once for each pair, and has
// its tests of who hit what look at all of them. Every place is found in the
// dump by its code, as the program has it; nothing is taken from the ROMs.
#include <algorithm>
#include <initializer_list>

#include "boards/bloodbro/bloodbro_game.h"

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
// Each player's number on the HUD in its colour, of the text layer's
// palettes: 1 blue (1UP's), 5 red, 4 green, 2 yellow (2UP's), 3 magenta, 6
// cyan (the ball and the stick in their side's, 1 or 2, and 1UP's and 2UP's
// own letters not used: they have pens the others don't).
constexpr std::array<u32, 6> kTextColour = {0x1000, 0x5000, 0x4000, 0x2000, 0x3000, 0x6000};
// RAM of the board's that nothing else uses: palette RAM past the pens any
// layer reads (bank 3's, 768-1023, at 08ee00; the sprites' banks go to
// 767). The palettes as last seen are at 08ee00-08ee5f (the sprites, below);
// here, a byte set while the HUD draws for the attract screens, and each
// player's score as the last game ended (a long each).
constexpr u32 kAttract = 0x8ee60, kKept = 0x8ee64;

// The block: kSixMagic, the players' count and the patches' (a byte each;
// a count of 0 is six, from before there were four) and the block's size
// (a long), then each patch (where, how long, then the bytes it had), then
// the code.
constexpr std::array<u8, 6> kSixMagic = {'T', 'A', 'D', 'S', 'I', 'X'};
constexpr u32 kSixHead = 12, kSixPatch = 24, kSixMost = 16;

u16 word_at(std::span<const u8> p, u32 a) { return a + 1 < p.size() ? static_cast<u16>(p[a] << 8 | p[a + 1]) : 0; }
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
};

std::optional<Block> six_block(std::span<const u8> p) {
    const auto m = std::search(p.begin(), p.end(), kSixMagic.begin(), kSixMagic.end());
    if (m == p.end()) return std::nullopt;
    Block b;
    b.block = static_cast<u32>(m - p.begin());
    if (b.block & 1 || b.block + kSixHead > p.size()) return std::nullopt;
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
    return b;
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
    if (!s.join || !s.starts || !s.draw || !s.scene || !s.target || !s.points || !s.hit_player || s.hits.empty() ||
        !s.waiting[0] || !s.waiting[1] || !s.hud_texts[0] || !s.hud_texts[1] || !s.hud_texts[2] || !s.keep_top) {
        error = "Some of what six players changes isn't in this program as it knows it.";
        return std::nullopt;
    }
    return s;
}

// Builds the hooks at `origin`, and the patches that go to them.
std::vector<u8> build(std::span<const u8> p, const Places &s, int pairs, u32 origin, std::vector<Patch> &patches) {
    Asm a(origin);
    patches.clear();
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
              shots = long_at(p, s.loop + 30), names = long_at(p, s.loop + 54);

    // Joining: for each pair its Starts read (pair 0's is the interrupt's)
    // and the join's tests, without the texts and the HUD (the six players'
    // HUD has what the texts tell: who can come in, the credits).
    {
        const u32 copy = a.here();
        const size_t base = a.code.size();
        a.bytes(p.subspan(s.join, s.join_end - s.join));
        // No calls but the player's coming in (after addq.w #1, count).
        for (u32 i = 0; i + 6 <= s.join_end - s.join; i += 2) {
            const u32 at = s.join + i;
            if (word_at(p, at) != 0x4eb9 || (i >= 6 && word_at(p, at - 6) == 0x5279)) continue;
            for (size_t n = 0; n < 6; n += 2) a.code[base + i + n] = 0x4e, a.code[base + i + n + 1] = 0x71;
        }
        const u32 hook = a.here();
        const int out = a.label();
        a.w(0x0839), a.w(6), a.l(0x85c26), a.branch(0x6600, out);  // btst #6, $85c26: not while the gauge empties
        a.jsr(copy);
        a.push_pair();
        for (int k = 1; k < pairs; ++k) {
            a.pick(k);
            a.jsr(s.starts);
            a.w(0x1639), a.l(ram::kGameFlags);  // move.b $80058, d3
            a.w(0x3f03);                        // move.w d3, -(a7) (the join doesn't keep it)
            a.jsr(copy);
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
    call(s.loop + 12, each_pair(sticks, Stop::None));
    // The players: each pair's; then bit 3 of 80058 (all of them walking off)
    // for every pair, and bit 5 (all of them down, waiting on a continue: a
    // boss starts over) for every pair with a player in; and as the gauge
    // empties, what the program does to pair 0's players to the others too.
    {
        const u32 hook = a.here();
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
        a.jsr(players);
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
            a.jsr(players);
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
        a.rts();
        call(s.loop + 22, hook);
    }
    call(s.loop + 28, each_pair(shots, Stop::None));
    // Entering names: pair 0's; the others' players go without.
    {
        const u32 hook = a.here();
        a.jsr(names);
        a.push_pair();
        for (int k = 1; k < pairs; ++k) {
            const int skip = a.label();
            a.if_live(k, skip);
            a.pick(k);
            for (const u32 flags : {kPlayer1 + 1, kPlayer2 + 1})
                for (const u32 bit : {5u, 7u}) a.w(0x08b9), a.w(bit), a.l(flags);  // bclr
            a.bind(skip);
        }
        a.pop_pair();
        a.rts();
        call(s.loop + 52, hook);
    }
    // The loop goes on while anyone's in, or entering a name, in any pair.
    for (const u32 offset : {0u, 1u}) {
        const u32 hook = a.here();
        for (int k = 0; k < pairs; ++k)
            for (const u32 player : {kPlayer1, kPlayer2}) {
                a.w(k || player != kPlayer1 ? 0x8039 : 0x1039);  // move.b / or.b ..., d0
                a.l(player + offset + kWindowOffset + static_cast<u32>(k) * kPairWindowSize);
            }
        a.rts();
        patch(s.loop + 92 + offset * 16, be({0x4eb9, hook >> 16, hook & 0xffff, 0x4e71, 0x4e71, 0x4e71}));
    }
    // The sprites: the other pairs' players and shots, after pair 0's, each
    // player in colours of its own. A pair's cowboy's sprites in palettes 0
    // and 1 and its Indian's in 0 and 2 take them from the pair's palette
    // bank (sprite_bank(): the tile word's top bits), the Indian's 0 as 11
    // there. The banks, made from the program's palettes as they are (so
    // they fade with them) whenever palettes 0-2 aren't as they were (a copy
    // of them at kSeen, in bank 3's pens, which nothing shows): 0 with the
    // cowboy's crosshair's pens (0-2), 1 with his clothes' (10-14), 2 with
    // the Indian's clothes' (0-5), 11 as 0 with the Indian's crosshair's
    // (5-7), each pen's red, green and blue taken from the pen's own as the
    // player's colour has it.
    {
        // Which of a pen's red, green, blue (0-2) each of the new one's is.
        using Map = std::array<int, 3>;
        constexpr std::array<Map, 3> kCowboy = {Map{0, 1, 2}, Map{0, 2, 0}, Map{2, 0, 2}};  // blue, green, magenta
        constexpr std::array<Map, 3> kIndian = {Map{0, 1, 2}, Map{0, 0, 2}, Map{2, 0, 0}};  // red, yellow, cyan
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
        const auto copy = [&](u32 from, u32 to, int longs) {
            const int loop = a.label();
            a.w(0x41f9), a.l(from), a.w(0x43f9), a.l(to);              // lea from, a0; lea to, a1
            a.w(0x7000 | static_cast<u32>(longs - 1));                 // moveq #longs-1, d0
            a.bind(loop);
            a.w(0x22d8);              // move.l (a0)+, (a1)+
            a.branch(0x51c8, loop);   // dbra d0
        };
        // Tags the sprites from a2 to a6: palettes `which` (a bit each) to
        // bank `bank`, palette 0 to 11 if `zero_to_11`.
        const auto tag = [&](u32 bank, u32 which, bool zero_to_11) {
            const int loop = a.label(), done = a.label(), next = a.label(), set = a.label();
            a.bind(loop);
            a.w(0xb5ce), a.branch(0x6400, done);                 // cmpa.l a6, a2; bcc done
            a.w(0x3012), a.w(0x0240), a.w(0xf);                  // move.w (a2), d0; andi.w #$f, d0
            a.w(0x0c40), a.w(3), a.branch(0x6400, next);         // cmpi.w #3, d0; bcc next (palettes 0-2 only)
            a.w(0x7200 | which), a.w(0x0101), a.branch(0x6700, next);  // moveq #which, d1; btst d0, d1; beq next
            a.w(0x322a), a.w(2), a.w(0x0241), a.w(0xc000), a.branch(0x6600, next);  // move.w 2(a2), d1; andi.w #$c000, d1; bne next
            if (zero_to_11) {
                a.w(0x4a40), a.branch(0x6600, set);  // tst.w d0; bne set
                a.w(0x0052), a.w(11);                // ori.w #11, (a2)
                a.bind(set);
            }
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
                const Map &cowboy = kCowboy[static_cast<size_t>(k)], &indian = kIndian[static_cast<size_t>(k)];
                copy(kPalette, bank, 3 * kColours / 4);              // palettes 0-2
                copy(kPalette, bank + 11 * kColours, kColours / 4);  // 0 as 11
                for (const u32 n : {0u, 1u, 2u}) pen(kPalette + 2 * n, bank + 2 * n, cowboy);
                for (u32 n = 10; n <= 14; ++n) pen(kPalette + kColours + 2 * n, bank + kColours + 2 * n, cowboy);
                for (u32 n = 0; n <= 5; ++n) pen(kPalette + 2 * kColours + 2 * n, bank + 2 * kColours + 2 * n, indian);
                for (const u32 n : {5u, 6u, 7u}) pen(kPalette + 2 * n, bank + 11 * kColours + 2 * n, indian);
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
                tag(static_cast<u32>(k), j ? 0b101u : 0b011u, j == 1);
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
        const u32 copy = routine(s.scene, s.scene_end);
        const u32 hook = a.here();
        a.push_pair();
        a.pick(0);
        a.jsr(copy);
        for (int k = 1; k < pairs; ++k) {
            const int skip = a.label();
            a.if_live(k, skip);
            a.pick(k);
            a.jsr(copy);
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
            const u32 colour = kTextColour[static_cast<size_t>(n)], side = j ? 0x2000 : 0x1000;
            const u32 at = kHudTop + static_cast<u32>(n / across) * 0x40 + static_cast<u32>(n % across) * apart;
            const int out = a.label(), play = a.label(), start = a.label(), credits = a.label(), blank = a.label(),
                      next = a.label(), live = a.label(), end = a.label();
            a.w(0x43f9), a.l(at);  // lea block, a1
            a.w(0x32fc), a.w(colour | static_cast<u32>('1' + n));  // 1P to 6P
            a.w(0x32fc), a.w(colour | 'P');
            a.w(0x4a39), a.l(kAttract), a.branch(0x6700, live);  // tst.b attract
            a.w(0x41f9), a.l(kKept + 4 * static_cast<u32>(n)), a.w(0x7403);  // lea kept, a0; moveq #3, d2
            a.branch(0x6100, digits);
            a.branch(0x6000, end);
            a.bind(live);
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
    }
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
        const u32 colour = kTextColour[static_cast<size_t>(n)], side = n % 2 ? 0x2000 : 0x1000;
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

bool set_players(std::span<const u8> p, int count, u32 free_from, ScriptWrites &out, std::string &error) {
    out = {};
    if (count != 2 && count != 4 && count != 6) {
        error = "Players: 2, 4 or 6.";
        return false;
    }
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
        std::vector<Patch> patches;
        const int pairs = count / 2;
        const size_t code = build(rom, *s, pairs, 0, patches).size();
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
        const std::vector<u8> hooks = build(rom, *s, pairs, origin, patches);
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
