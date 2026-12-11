// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/bloodbro/bloodbro.h"

#include "boards/bloodbro/bloodbro_game.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "cpu/m68k/m68k_native.h"
#include "machine/seibu/seibu_driver.h"

namespace tad::bloodbro {

// ---------------------------------------------------------------------------
// Main CPU (68000) memory map
//   000000-07ffff  program ROM
//   100000-1fffff  in native mode only (native_room()): the program past the PCB's ROM
//   080000-08ffff  RAM, holding:
//     08b000-08bfff  sprite list
//     08c000-08c3ff  background layer    08d000-08d3ff  foreground layer
//     08d800-08dfff  text layer          08e800-08f7ff  palette
//   0a0000-0a000d  Seibu sound link (low byte)
//   0c0000-0c004f  Seibu CRTC: 0c001c layer disable, 0c0020-0c0026 scroll
//   0e0000 DIP switches, 0e0002 joysticks and buttons, 0e0004 start / service
//   0e0010  in native mode only: the pair of players the RAM holds (select_pair()),
//   0e0012  which pairs' players are in, 0b0000-0b5fff each pair's RAM (pair_word())
// ---------------------------------------------------------------------------

namespace {

constexpr u32 kSpriteRam = (0x8b000 - 0x80000) / 2;
constexpr u32 kBgVram = (0x8c000 - 0x80000) / 2;
constexpr u32 kFgVram = (0x8d000 - 0x80000) / 2;
constexpr u32 kTextVram = (0x8d800 - 0x80000) / 2;
constexpr u32 kPalette = (0x8e800 - 0x80000) / 2;
constexpr u32 kCrtcLayerDisable = 0x1c / 2;
constexpr u32 kCrtcScroll = 0x20 / 2;

// What the program keeps for its two players, in a pair's bank: the Starts
// (new, held: 7da), the sticks and buttons (held, new: a80), the players
// with their shots (080820 and 080ee0, 0x6c0 bytes each), the scores their
// game ended with and their names as they're entered (085be4, 085bf6), and
// bits 0-1 of 080058 (player 1 in, player 2 in).
struct PairRange {
    u32 from, to;
};
constexpr PairRange kPairRam[] = {{0x80000, 0x80002}, {0x80016, 0x8001a}, {0x80820, 0x815a0}, {0x85be4, 0x85c08}};
constexpr u32 kPairFlags = 0x80058;  // its high byte
constexpr size_t pair_words() {
    size_t n = 1;  // the flags
    for (const PairRange &r : kPairRam) n += (r.to - r.from) >> 1;
    return n;
}
static_assert(pair_words() == Board::kPairWords);

}  // namespace

u16 Board::MainBus::read16(u32 a) {
    const u16 w = word(a);
    if (b.trace_) b.trace_->read(a & 0xfffffe, w, 2);
    return w;
}

u16 Board::MainBus::fetch16(u32 a) {
    // The code native mode adds takes no time: from its first instruction
    // fetched (the cycles before it counted) to the first after it.
    if (const bool added = (a & 0xffffff) >= kNativeProgram; added != b.in_added_ && b.free_code_) {
        b.in_added_ = added;
        b.set_free(added || b.pair_ != 0);
    }
    const u16 w = word(a);
    if (b.trace_) b.trace_->read(a & 0xfffffe, w, 0);
    return w;
}

u16 Board::MainBus::word(u32 a) {
    a &= 0xfffffe;
    if (a < 0x80000) return static_cast<u16>((b.main_rom_[a] << 8) | b.main_rom_[a + 1]);
    if (a < 0x90000) return b.ram_[(a - 0x80000) >> 1];
    if (a >= 0xa0000 && a < 0xa000e) {
        b.sync_sound();
        return b.sound_.main_read((a - 0xa0000) >> 1);
    }
    if (a >= 0xc0000 && a < 0xc0050) return b.crtc_[(a - 0xc0000) >> 1];
    if (a >= 0xe0000 && a < 0xe0006) return b.input_word(a);
    if (a == kPairPort && b.native()) return static_cast<u16>(b.pair_);
    if (a == kPairsInPort && b.native()) return b.pairs_in();
    if (a >= kPairWindow && a < kPairWindow + kPairs * kPairWindowSize && b.native()) return b.pair_word(a);
    if (a >= kNativeProgram && a + 1 < b.main_rom_.size()) return static_cast<u16>((b.main_rom_[a] << 8) | b.main_rom_[a + 1]);
    return 0;
}

u8 Board::MainBus::read8(u32 a) {
    const u16 w = word(a);
    const u8 v = static_cast<u8>((a & 1) ? w : w >> 8);
    if (b.trace_) b.trace_->read(a & 0xffffff, v, 1);
    return v;
}

void Board::trace_writes(u32 from, u32 to, WriteTrace fn) {
    if (!fn) {
        trace_.reset();
        main_.attach(m68k::find_program(main_rom_));
        program_changed();
        return;
    }
    trace_ = std::make_unique<WriteTracer>();
    trace_->rom_end = kPcbProgramEnd;
    trace_->native_from = kNativeProgram;
    trace_->from = from;
    trace_->to = to;
    trace_->fn = std::move(fn);
    trace_->top = [this] {
        const u32 sp = main_.regs().a[7] & 0xfffffe;
        if (sp < 0x80000 || sp + 4 > 0x90000) return 0u;
        return after_call(rom(), static_cast<u32>(ram_[(sp - 0x80000) >> 1]) << 16 | ram_[(sp + 2 - 0x80000) >> 1]);
    };
    main_.attach(nullptr);
    program_changed();
}

void Board::MainBus::write16(u32 a, u16 v) {
    a &= 0xfffffe;
    if (b.trace_) b.trace_->write(a, 2, v);
    if (a >= 0x80000 && a < 0x90000) {
        b.ram_[(a - 0x80000) >> 1] = v;
    } else if (a >= 0xa0000 && a < 0xa000e) {
        b.sync_sound();
        b.sound_.main_write((a - 0xa0000) >> 1, static_cast<u8>(v));
    } else if (a >= 0xc0000 && a < 0xc0050) {
        b.crtc_[(a - 0xc0000) >> 1] = v;
    } else if (a == kPairPort && b.native()) {
        b.select_pair(v);
    } else if (a >= kPairWindow && a < kPairWindow + kPairs * kPairWindowSize && b.native()) {
        b.pair_word(a) = v;
    }
}

void Board::MainBus::write8(u32 a, u8 v) {
    a &= 0xffffff;
    if (b.trace_) b.trace_->write(a, 1, v);
    const bool low = a & 1;
    const u32 even = a & ~1u;
    auto merge = [&](u16 &w) { w = low ? static_cast<u16>((w & 0xff00) | v) : static_cast<u16>((w & 0x00ff) | (v << 8)); };
    if (even >= 0x80000 && even < 0x90000) {
        merge(b.ram_[(even - 0x80000) >> 1]);
    } else if (even >= 0xa0000 && even < 0xa000e) {
        if (low) {  // the link sits on the low byte lane only
            b.sync_sound();
            b.sound_.main_write((even - 0xa0000) >> 1, v);
        }
    } else if (even >= 0xc0000 && even < 0xc0050) {
        merge(b.crtc_[(even - 0xc0000) >> 1]);
    } else if (even == kPairPort && low && b.native()) {
        b.select_pair(v);
    } else if (even >= kPairWindow && even < kPairWindow + kPairs * kPairWindowSize && b.native()) {
        merge(b.pair_word(even));
    }
}

u16 &Board::pair_word(u32 window) {
    const int pair = static_cast<int>((window - kPairWindow) / kPairWindowSize);
    const u32 a = 0x80000 + (window - kPairWindow) % kPairWindowSize;
    if (pair != pair_) {
        size_t at = 0;
        for (const PairRange &r : kPairRam) {
            if (a >= r.from && a < r.to) return pair_ram_[static_cast<size_t>(pair)][at + ((a - r.from) >> 1)];
            at += (r.to - r.from) >> 1;
        }
    }
    return ram_[(a - 0x80000) >> 1];  // (080058's bits 0-1 are the picked pair's)
}

void Board::swap_pair(std::array<u16, kPairWords> &aside, bool out) {
    size_t at = 0;
    for (const PairRange &r : kPairRam) {
        u16 *ram = &ram_[(r.from - 0x80000) >> 1];
        const size_t n = (r.to - r.from) >> 1;
        if (out)
            std::copy(ram, ram + n, aside.begin() + static_cast<std::ptrdiff_t>(at));
        else
            std::copy(aside.begin() + static_cast<std::ptrdiff_t>(at), aside.begin() + static_cast<std::ptrdiff_t>(at + n), ram);
        at += n;
    }
    u16 &flags = ram_[(kPairFlags - 0x80000) >> 1];
    if (out)
        aside[at] = flags & 0x0300;
    else
        flags = static_cast<u16>((flags & ~0x0300) | (aside[at] & 0x0300));
}

u16 Board::pairs_in() const {
    u16 in = 0;
    constexpr size_t kPlayers = 3;  // in a bank: the players after 080000 and 080016's words
    constexpr size_t kSlots = (0x815a0 - 0x80820) / 0x60, kSlotWords = 0x30;
    for (int k = 0; k < kPairs; ++k) {
        const bool now = k == pair_;
        const auto &aside = pair_ram_[static_cast<size_t>(k)];
        const u16 flags = now ? ram_[(kPairFlags - 0x80000) >> 1] : aside[kPairWords - 1];
        const u16 *players = now ? &ram_[(0x80820 - 0x80000) >> 1] : &aside[kPlayers];
        bool live = flags & 0x0300 || (players[0] | players[kSlots / 2 * kSlotWords]) & 0x0020;  // a name to enter
        for (size_t i = 0; i < kSlots && !live; ++i) live = players[i * kSlotWords] & 0xff00;
        in |= static_cast<u16>(((flags >> 8) & 3) << (2 * k) | (live ? 0x100 << k : 0));
    }
    if (in & 0x0600) in |= 0x8000;
    return in;
}

void Board::select_pair(int pair) {
    if (pair < 0 || pair >= kPairs || pair == pair_) return;
    // Pairs 1 and 2's time is free: from pair 0 the time stands still, and
    // back to it, the cycles run since then are left out of it.
    set_free(pair != 0 || in_added_);
    swap_pair(pair_ram_[static_cast<size_t>(pair_)], true);
    swap_pair(pair_ram_[static_cast<size_t>(pair)], false);
    pair_ = pair;
}

int Board::MainBus::irq_acknowledge(int level) {
    // The vblank interrupt is held until the CPU takes it.
    if (level == 4) b.main_.set_irq_level(0);
    return -1;  // autovector
}

u16 Board::input_word(u32 a) const {
    const u32 p1 = in_.player[pair_ * 2], p2 = in_.player[pair_ * 2 + 1];
    switch (a) {
    case 0xe0000: return static_cast<u16>(dips_);
    case 0xe0002: {
        u16 v = 0xffff;
        auto joy = [&](u32 p, int shift) {
            if (p & kUp) v &= static_cast<u16>(~(0x01 << shift));
            if (p & kDown) v &= static_cast<u16>(~(0x02 << shift));
            if (p & kLeft) v &= static_cast<u16>(~(0x04 << shift));
            if (p & kRight) v &= static_cast<u16>(~(0x08 << shift));
            if (p & kButton1) v &= static_cast<u16>(~(0x10 << shift));  // fire
            if (p & kButton2) v &= static_cast<u16>(~(0x20 << shift));  // roll
            if (p & kButton3) v &= static_cast<u16>(~(0x40 << shift));  // dynamite
        };
        joy(p1, 0);
        joy(p2, 8);
        return v;
    }
    case 0xe0004: {
        u16 v = 0xffff;
        if (p1 & kStart) v &= ~0x0001;
        if (p2 & kStart) v &= ~0x0010;
        if (in_.service) v &= ~0x1000;
        return v;
    }
    default: return 0xffff;
    }
}

// ---------------------------------------------------------------------------
// Scheduling: the 68000 runs a scanline at a time and the sound Z80 follows
// (see seibu::OplSound). The frame is drawn at the start of vblank, line 240,
// when the level 4 interrupt is raised.
// ---------------------------------------------------------------------------

// 59.39 Hz x 256 lines: 10 MHz / 15203.8 Hz = 657.7 cycles a line.
constexpr s64 kLineNum = static_cast<s64>(Board::kMainClock) * 100;
constexpr s64 kLineDen = 5939 * Board::kLinesPerFrame;

void Board::run_frame(const Inputs &in) {
    in_ = in;
    // The editor's start scene: the attract mode sets where a new game
    // begins (ff: the first scene); begin at the one asked for instead.
    if (start_scene_ > 0 && start_scene_ < static_cast<int>(scenes_.size())) {
        u16 &w = ram_[(ram::kFirstScene - 0x80000) >> 1];
        if ((w >> 8) == 0xff) w = static_cast<u16>(((start_scene_ - 1) << 8) | (w & 0xff));
    }
    sound_.clear_audio();
    // Players 3 and 5 put coins in the first slot, 4 and 6 in the second.
    u32 coins = 0;
    for (int p = 0; p < (native() ? kMostPlayers : 2); ++p)
        if (in.player[p] & kCoin) coins |= 1u << (p & 1);
    sound_.set_coins(coins);

    // What takes no time (free_) runs within the line it begins in, so the
    // lines and pair 0's time keep in step; a frame's cycles of it at most
    // (more: on into the lines after, where it takes time like the rest).
    s64 spare = kLineNum * kLinesPerFrame / kLineDen;
    for (int line = 0; line < kLinesPerFrame; ++line) {
        if (line == kVblankLine && drawing()) {
            // The editor's hidden layers on top of the CRTC's own.
            const u16 hidden = static_cast<u16>(((hidden_layers_ & 1) ? 0x01 : 0) | ((hidden_layers_ & 2) ? 0x02 : 0) |
                                                ((hidden_layers_ & 4) ? 0x10 : 0) | ((hidden_layers_ & 8) ? 0x08 : 0));
            // And the enemies' sprites it hides, or all but theirs.
            const std::vector<u16> sprites = sprite_only_ || !sprite_slots_.empty() ? enemy_sprites() : std::vector<u16>{};
            const Video::State state = {&ram_[kBgVram],
                                        &ram_[kFgVram],
                                        &ram_[kTextVram],
                                        sprites.empty() ? &ram_[kSpriteRam] : sprites.data(),
                                        &ram_[kPalette],
                                        static_cast<u16>(crtc_[kCrtcLayerDisable] | hidden),
                                        &crtc_[kCrtcScroll]};
            video_.render(state, frame_.data());
        }
        if (line == kVblankLine) {
            rank_scores();
            main_.set_irq_level(4);
        }
        ++lines_;
        const s64 line_end = mul_div(lines_, kLineNum, kLineDen);
        for (;;) {
            if (const s64 ran = main_cycles(); ran < line_end) skip_wait(line_end - ran);
            const s64 ran = main_cycles();
            if (ran >= line_end) break;
            const s64 did = main_.run(line_end - ran);
            if (did <= 0) break;
            // All of it free: of the frame's spare, or past that, time the
            // line has like any other (else each line after would run all
            // the lines it is behind by again).
            if (main_cycles() == ran && (spare -= did) <= 0) {
                main_base_ -= static_cast<u64>(did);
                break;
            }
        }
        sync_sound();
    }
    if (keep_scores_ && !scores_in_ram_) keep_scores();
}

// A player's score goes into the ranking by its record (P1's 085be4, P2's
// 085bf6): the name entry (bloodbroja: 014b56) asks for a name if the record
// is past the table's last score (014d00). The program puts the score in the
// record in the continue screen's first frame (016aac, 016bc4), but past its
// test of the Allow Continue switch (016a6c, 016b84: bit 6 of 080002): with
// the switch at No it goes straight to the player's end (016d92, 016dbe)
// with the record still 0, and only a game played to its end (013266,
// 0132a2) is ranked. So with the switch at No the record follows the score
// here, by the program's own rule (the higher of the two), between two
// frames of a game: the 68000 in the frame's wait, the RAM whole. Only for
// a program with that code (unranked_, program_changed()).
void Board::rank_scores() {
    const u32 pc = main_.regs().pc;
    if (!unranked_ || !wait_loop_ || (pc != wait_loop_ && pc != wait_loop_ + 8)) return;
    const u16 flags = ram_[(kPairFlags - 0x80000) >> 1];
    // A game (bit 7; the attract mode's demo has it clear), no continues.
    if (!(flags & 0x8000) || !(ram_[(0x80002 - 0x80000) >> 1] & 0x4000)) return;
    constexpr size_t kPlayers = 3, kRecords = kPlayers + ((0x815a0 - 0x80820) >> 1);  // in a pair put aside
    constexpr size_t kScore = 0x40 >> 1, kPlayer2 = (0x80ee0 - 0x80820) >> 1, kRecord2 = (0x85bf6 - 0x85be4) >> 1;
    for (int k = 0; k < (native() ? kPairs : 1); ++k) {
        const bool now = k == pair_;
        auto &aside = pair_ram_[static_cast<size_t>(k)];
        u16 *players = now ? &ram_[(0x80820 - 0x80000) >> 1] : &aside[kPlayers];
        u16 *records = now ? &ram_[(0x85be4 - 0x80000) >> 1] : &aside[kRecords];
        const u16 in = now ? flags : aside[kPairWords - 1];
        for (size_t p = 0; p < 2; ++p) {
            if (!(in & (0x0100 << p))) continue;
            const u16 *score = players + p * kPlayer2 + kScore;
            u16 *record = records + p * kRecord2;
            if (std::pair{score[0], score[1]} >= std::pair{record[0], record[1]}) std::copy(score, score + 2, record);
        }
    }
}

// The table kept, put in RAM once the power-on routine has copied the
// program's: its table, its best as the HI, and the top line's text all
// there as the program has them (the routine is done).
void Board::keep_scores() {
    const std::optional<ScoreSources> from = score_sources(main_rom_);
    if (!from) return;
    for (u32 i = 0; i < ram::kHighScoreBytes; ++i)
        if (ram_byte(ram::kHighScores + i) != main_rom_[from->table + i]) return;
    for (u32 i = 0; i < 4; ++i)
        if (ram_byte(ram::kTopScore + i) != main_rom_[from->table + i]) return;
    const u32 digits = ram::kTopLine + 2 * 13;  // as the text's (kHiDigits)
    if (from->hi_digits)
        for (u32 d = 0; d < 8; ++d)
            if (ram_byte(digits + 2 * d + 1) != main_rom_[from->hi_digits + 2 * d + 1]) return;
    scores_in_ram_ = true;
    if (scores_.empty()) return;
    for (u32 i = 0; i < ram::kHighScoreBytes; ++i) set_ram_byte(ram::kHighScores + i, scores_[i]);
    for (u32 i = 0; i < 4; ++i) set_ram_byte(ram::kTopScore + i, scores_[i]);
    if (from->hi_digits)
        for (u32 d = 0; d < 8; ++d) {
            const u8 bcd = scores_[d / 2];
            set_ram_byte(digits + 2 * d + 1, static_cast<u8>('0' + (d & 1 ? bcd & 15 : bcd >> 4)));
        }
}

std::vector<u8> Board::save_nvram() const {
    if (!keep_scores_ || !scores_in_ram_) return scores_;
    std::vector<u8> table(ram::kHighScoreBytes);
    for (u32 i = 0; i < ram::kHighScoreBytes; ++i) table[i] = ram_byte(ram::kHighScores + i);
    return score_table_valid(table) ? table : scores_;
}

void Board::load_nvram(std::span<const u8> table) {
    keep_scores_ = true;
    scores_in_ram_ = false;
    scores_.clear();
    if (score_table_valid(table)) scores_.assign(table.begin(), table.end());
}

// ---------------------------------------------------------------------------

namespace {

constexpr seibu::OplSound::Config kSoundConfig = {Board::kSoundClock, Board::kOkiClock, true, false};

}  // namespace

Board::Board(romset::LoadedSet &set)
    : set_(&set),
      main_bus_(*this),
      main_(main_bus_),
      sound_(kSoundConfig, set.region("audiocpu"), set.region("oki")),
      frame_(static_cast<size_t>(Video::kWidth) * Video::kHeight, 0) {
    main_rom_ = set.region("maincpu");
    scenes_ = find_scenes(main_rom_);
    const FrameTables ft = find_frame_tables(main_rom_);
    frames_ = ft.main;
    frames_alt_ = ft.alt;
    main_.attach(m68k::find_program(main_rom_));
    video_.decode(set.region("txtiles"), set.region("bgtiles"), set.region("sprites"));
    reset();
    program_changed();
}

void Board::program_changed() {
    // Generated code runs without fetches: the added code isn't seen.
    free_code_ = native() && !main_.program();
    if (!free_code_ && in_added_) {
        in_added_ = false;
        set_free(pair_ != 0);
    }
    // btst #7,$8004c; beq.w back to it
    static constexpr std::array<u8, 12> kWait = {0x08, 0x39, 0x00, 0x07, 0x00, 0x08, 0x00, 0x4c, 0x67, 0x00, 0xff, 0xf6};
    wait_loop_ = 0;
    wait_turn_ = 0;
    for (size_t at = 0; at + kWait.size() <= std::min<size_t>(main_rom_.size(), kPcbProgramEnd) && !wait_loop_; at += 2)
        if (std::equal(kWait.begin(), kWait.end(), main_rom_.begin() + static_cast<std::ptrdiff_t>(at))) wait_loop_ = static_cast<u32>(at);
    // The continue screens' test of Allow Continue (btst #6,$80002; bne.w),
    // each with the score's copy to the record past it (move.l $40(a0),d0;
    // cmp.l record,d0; bcs.s; move.l d0,record): what rank_scores() is for.
    static constexpr std::array<u8, 9> kNoContinue = {0x08, 0x39, 0x00, 0x06, 0x00, 0x08, 0x00, 0x02, 0x66};
    static constexpr std::array<u8, 18> kRecord1 = {0x20, 0x28, 0x00, 0x40, 0xb0, 0xb9, 0x00, 0x08, 0x5b, 0xe4,
                                                    0x65, 0x06, 0x23, 0xc0, 0x00, 0x08, 0x5b, 0xe4};
    static constexpr std::array<u8, 18> kRecord2 = {0x20, 0x28, 0x00, 0x40, 0xb0, 0xb9, 0x00, 0x08, 0x5b, 0xf6,
                                                    0x65, 0x06, 0x23, 0xc0, 0x00, 0x08, 0x5b, 0xf6};
    const auto bytes = [](std::span<const u8> b) { return std::string_view(reinterpret_cast<const char *>(b.data()), b.size()); };
    const std::string_view code = bytes(main_rom_.first(std::min<size_t>(main_rom_.size(), kPcbProgramEnd)));
    bool skips[2] = {};
    for (size_t at = 0; (at = code.find(bytes(kNoContinue), at)) != code.npos; ++at) {
        if (at & 1) continue;
        const std::string_view after = code.substr(at, 0x80);
        if (after.find(bytes(kRecord1)) != after.npos) skips[0] = true;
        if (after.find(bytes(kRecord2)) != after.npos) skips[1] = true;
    }
    unranked_ = skips[0] && skips[1];
}

void Board::skip_wait(s64 cycles) {
    m68k::Registers &r = main_.regs();
    if (!wait_loop_ || r.pc != wait_loop_ || main_.irq_level() != 0 || r.t || (ram_[(0x8004c - 0x80000) >> 1] & 0x8000))
        return;
    if (!wait_turn_) {  // one turn run, for its length (where a run would run it too)
        if (cycles < 64) return;
        const u64 from = main_.total_cycles();
        main_.step();
        main_.step();
        if (r.pc != wait_loop_) return;
        wait_turn_ = static_cast<s64>(main_.total_cycles() - from);
        cycles -= wait_turn_;
    }
    if (cycles >= wait_turn_) main_.add_cycles(cycles / wait_turn_ * wait_turn_);
}

// From here on the cycles run take no time (free), or do again.
void Board::set_free(bool free) {
    if (free == free_) return;
    const u64 now = main_.total_cycles();
    if (free) free_since_ = now;
    else main_base_ += now - free_since_;
    free_ = free;
}

Board::~Board() = default;

void Board::reset() {
    // The table kept goes back in after the power-on routine again.
    if (keep_scores_) {
        scores_ = save_nvram();
        scores_in_ram_ = false;
    }
    ram_.fill(0);
    for (auto &aside : pair_ram_) aside.fill(0);
    pair_ = 0;
    crtc_.fill(0);
    sound_.reset();
    main_.reset();
    main_.set_irq_level(0);
    main_base_ = main_.total_cycles();
    free_ = false;
    in_added_ = false;
    lines_ = 0;
    std::fill(frame_.begin(), frame_.end(), 0);
}

VideoInfo Board::video() const { return {Video::kWidth, Video::kHeight, kRefresh, 4.0 / 3.0}; }

const std::vector<DipSetting> &Board::dip_settings() const {
    static const std::vector<DipSetting> kDips = {
        // Checked against the program's own tables (the same in the World,
        // Japan and Japan rev A programs, and in the West Story bootleg) and
        // the Fabtek owner's manual. In mode 2, SW1:2-3 set coin A (5/3/2/1
        // coins for 1 credit, values 0, 2, 4, 6; the manual says 6 coins for
        // 0) and SW1:4-5 coin B (1 coin for 6/5/3/2 credits, values 0, 8, 10,
        // 18). The manual lists other extends for the US release (100K then
        // every 200K, 200K then every 300K); the labels here are the
        // program's.
        {"Coin Mode", 0x0001, 0x0001, {{"Mode 1", 0x01}, {"Mode 2", 0x00}}},
        {"Coinage", 0x001e, 0x001e,
         {{"6 Coins/1 Credit", 0x14}, {"5 Coins/1 Credit", 0x16}, {"4 Coins/1 Credit", 0x18},
          {"3 Coins/1 Credit", 0x1a}, {"8 Coins/3 Credits", 0x02}, {"2 Coins/1 Credit", 0x1c},
          {"5 Coins/3 Credits", 0x04}, {"3 Coins/2 Credits", 0x06}, {"1 Coin/1 Credit", 0x1e},
          {"2 Coins/3 Credits", 0x08}, {"1 Coin/2 Credits", 0x12}, {"1 Coin/3 Credits", 0x10},
          {"1 Coin/4 Credits", 0x0e}, {"1 Coin/5 Credits", 0x0c}, {"1 Coin/6 Credits", 0x0a},
          {"Free Play", 0x00}}},
        {"Starting Coin", 0x0020, 0x0020, {{"Normal", 0x20}, {"x2", 0x00}}},
        // The manual's "ROM change option": tickets a ticket dispenser pays
        // out (not emulated). The Japanese test mode calls them not in use.
        {"Ticket Payout (SW1:7)", 0x0040, 0x0040, {{"Off", 0x40}, {"On", 0x00}}},
        {"Ticket Payout (SW1:8)", 0x0080, 0x0080, {{"Off", 0x80}, {"On", 0x00}}},
        {"Lives", 0x0300, 0x0300, {{"1", 0x000}, {"2", 0x200}, {"3", 0x300}, {"5", 0x100}}},
        {"Bonus Life", 0x0c00, 0x0c00, {{"300K 500K+", 0xc00}, {"500K+", 0x800}, {"500K", 0x400}, {"None", 0x000}}},
        {"Difficulty", 0x3000, 0x3000, {{"Easy", 0x2000}, {"Normal", 0x3000}, {"Hard", 0x1000}, {"Very Hard", 0x0000}}},
        {"Allow Continue", 0x4000, 0x4000, {{"No", 0x0000}, {"Yes", 0x4000}}},
        {"Demo Sounds", 0x8000, 0x8000, {{"Off", 0x0000}, {"On", 0x8000}}},
    };
    return kDips;
}

std::unique_ptr<Game> create(romset::LoadedSet &set, std::string &error) {
    for (const char *r : {"maincpu", "audiocpu", "txtiles", "bgtiles", "sprites", "oki"}) {
        if (set.region(r).empty()) {
            error = std::string("ROM region missing: ") + r;
            return nullptr;
        }
    }
    if (set.region("maincpu").size() < 0x80000 || set.region("audiocpu").size() < 0x10000) {
        error = "ROM regions are smaller than the board's address space";
        return nullptr;
    }
    // The sound EPROM holds the Z80's 0000-7fff in its first half and bank 0
    // of 8000-ffff in its second; bank 1 is the first half again.
    std::vector<u8> &sound = set.mutable_region("audiocpu");
    if (sound.size() == 0x10000) {
        std::vector<u8> banked(0x20000, 0xff);
        std::copy(sound.begin(), sound.begin() + 0x8000, banked.begin());
        std::copy(sound.begin() + 0x8000, sound.end(), banked.begin() + 0x10000);
        std::copy(sound.begin(), sound.begin() + 0x8000, banked.begin() + 0x18000);
        sound = std::move(banked);
    }
    return std::make_unique<Board>(set);
}

// ---------------------------------------------------------------------------
// Inspect
// ---------------------------------------------------------------------------

std::vector<GfxBank> Board::gfx_banks() const { return video_.banks(); }

std::vector<NativeRoom> Board::native_room() const {
    return {{"maincpu", kNativeProgramEnd, "the program from 100000 to 1fffff (1 MB more): the editor's free space goes on there"},
            {"sprites", kNativeSpriteBytes, "sprite tiles 2000 to 3fff (8192 more), for frames to use"}};
}

std::vector<u32> Board::palette() const {
    std::vector<u32> rgb(2048);
    for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = gfx::xbgr444(ram_[kPalette + i]);
    return rgb;
}

PaletteSource Board::palette_source() const {
    PaletteSource s;
    s.kind = PaletteSource::Kind::Program;
    s.region = "maincpu";
    s.address = 0x80000 + kPalette * 2;
    return s;
}

std::vector<u16> Board::palette_words() const { return {ram_.begin() + kPalette, ram_.begin() + kPalette + 2048}; }

bool Board::tile_changed(int bank, u32 code) {
    const std::vector<GfxBank> banks = video_.banks();
    return bank >= 0 && static_cast<size_t>(bank) < banks.size() &&
           video_.decode_tile(bank, code, set_->region(banks[static_cast<size_t>(bank)].region));
}

void Board::graphics_changed() {
    video_.decode(set_->region("txtiles"), set_->region("bgtiles"), set_->region("sprites"));
    bytes_changed();
}

void Board::bytes_changed() {
    use_program();
    scenes_ = find_scenes(main_rom_);
    const FrameTables ft = find_frame_tables(main_rom_);
    frames_ = ft.main;
    frames_alt_ = ft.alt;
}

void Board::use_program() {
    const std::span<const u8> rom = set_->region("maincpu");
    main_rom_ = rom;
    if (record_scene_ >= 0) {
        const auto patches = record_patches(rom, record_scene_, record_difficulty_, ram::kDemoBuffer);
        if (patches.empty()) {
            record_scene_ = -1;
        } else {
            record_rom_.assign(rom.begin(), rom.end());
            for (const auto &[at, bytes] : patches) std::copy(bytes.begin(), bytes.end(), record_rom_.begin() + at);
            main_rom_ = record_rom_;
        }
    }
    if (record_scene_ < 0) record_rom_ = {};
    // The program edited (an instruction's operand, say): code generated from
    // the dump would run the dump's, so it's interpreted until it's back.
    if (!trace_ && (!main_.program() || !m68k::program_matches(*main_.program(), main_rom_)))
        main_.attach(m68k::find_program(main_rom_));
    program_changed();
}

bool Board::record_demo(int scene, int difficulty) {
    record_scene_ = scene < 0 ? -1 : scene;
    record_difficulty_ = difficulty;
    use_program();
    return scene < 0 || record_scene_ >= 0;
}

// The recorder (12d80) keeps the input it has had and for how many frames,
// and writes them out when the input changes: the data, as the demo's
// playback reads it, is what it wrote, those two, and the end.
std::vector<u8> Board::recorded_demo(bool *full) const {
    if (full) *full = false;
    const RamView ram = work_ram();
    if (record_scene_ < 0) return {};
    const u32 at = static_cast<u32>(ram.word(ram::kDemoData) << 16 | ram.word(ram::kDemoData + 2));
    if (at < ram::kDemoBuffer || at > ram::kDemoBufferEnd || (at & 1)) return {};
    std::vector<u8> out;
    for (u32 a = ram::kDemoBuffer; a < at; ++a) out.push_back(ram.byte(a));
    for (const u32 a : {ram::kDemoInput, ram::kDemoFrames}) {
        out.push_back(ram.byte(a));
        out.push_back(ram.byte(a + 1));
    }
    out.insert(out.end(), 4, u8{0xff});
    if (full) *full = at + 8 > ram::kDemoBufferEnd;
    return out;
}

GameState Board::game_state() const { return bloodbro::game_state(work_ram(), scenes_); }

bool Board::edit_script(int scene, const ScriptEdit &edit, u32 free_from, ScriptWrites &out,
                        std::string &error) const {
    return bloodbro::edit_script(rom(), scene, edit, free_from, out, error);
}

bool Board::move_tile_object(int scene, int object, int dx, int dy, std::span<const u8> program, ScriptWrites &out,
                             std::string &error) const {
    return bloodbro::move_tile_object(program.empty() ? rom() : program, scene, object, dx, dy,
                                      out, error);
}

std::vector<RamName> Board::ram_names() const { return bloodbro::ram_names(); }

std::vector<LivePicture> Board::enemy_pictures() const {
    return bloodbro::enemy_pictures(work_ram(), main_rom_, {frames_, frames_alt_, video_.sprite_tiles()});
}

std::vector<LiveObject> Board::live_objects() const {
    return bloodbro::live_objects(work_ram(), scenes_, game_state().scene);
}

std::vector<ObjectLook> Board::object_looks(int scene) const {
    const std::vector<TileLayer> layers = tile_layers();
    return bloodbro::object_looks(scenes_, scene, main_rom_, {frames_, frames_alt_, video_.sprite_tiles()},
                                  {layers[0].bank, layers[1].bank});
}

std::vector<u32> Board::scene_palette(int scene) const {
    const std::vector<int> words = bloodbro::scene_palette(main_rom_, scene);
    if (words.empty()) return {};
    std::vector<u32> rgb = palette();
    for (size_t i = 0; i < rgb.size() && i < words.size(); ++i)
        if (words[i] >= 0) rgb[i] = gfx::xbgr444(static_cast<u16>(words[i]));
    return rgb;
}

// The picture's line 0 is the CRTC's line 16 (Video::kFirstLine); the text
// doesn't scroll.
std::vector<TileLayer> Board::tile_layers() const {
    auto scroll = [&](int i) { return static_cast<int>(crtc_[kCrtcScroll + i]); };
    const int top = Video::kFirstLine;
    return {{"Background", 1, 32, 16, 16, scroll(0), scroll(1) + top},
            {"Foreground", 2, 32, 16, 16, scroll(2), scroll(3) + top},
            {"Text", 0, 32, 32, 16, 0, top}};
}

namespace {
// The word of a layer's cell in the board's RAM, or none.
int layer_word(int layer, int col, int row) {
    const int rows = layer == 2 ? 32 : 16;
    if (layer < 0 || layer > 2 || col < 0 || col >= 32 || row < 0 || row >= rows) return -1;
    const u32 base = layer == 0 ? kBgVram : layer == 1 ? kFgVram : kTextVram;
    return static_cast<int>(base) + row * 32 + col;
}
}  // namespace

Cell Board::cell(int layer, int col, int row) const {
    const int at = layer_word(layer, col, row);
    if (at < 0) return {};
    const u16 v = ram_[static_cast<size_t>(at)];
    return {v & 0xfffu, static_cast<u32>(v >> 12)};
}

void Board::set_cell(int layer, int col, int row, const Cell &c) {
    const int at = layer_word(layer, col, row);
    if (at >= 0) ram_[static_cast<size_t>(at)] = map_word(layer, c);
}

u32 Board::cell_address(int layer, int col, int row) const {
    const int at = layer_word(layer, col, row);
    return at < 0 ? 0 : 0x80000 + static_cast<u32>(at) * 2;
}

RamView Board::work_ram() const { return {0x80000, std::span<const u16>(ram_.data(), kSpriteRam)}; }

bool Board::poke(u32 address, u8 value) {
    const u32 i = (address - 0x80000) >> 1;
    if (address < 0x80000 || i >= kSpriteRam) return false;
    u16 &w = ram_[i];
    w = address & 1 ? static_cast<u16>((w & 0xff00) | value) : static_cast<u16>((w & 0x00ff) | value << 8);
    return true;
}

std::vector<std::string> Board::layers() const { return {"Background", "Foreground", "Sprites", "Text"}; }

std::vector<SpriteInfo> Board::sprites() const {
    std::vector<SpriteInfo> out;
    for (int i = 0; i < 512; ++i) {
        const u16 *w = &ram_[kSpriteRam + static_cast<size_t>(i) * 4];
        if (w[0] & 0x8000) continue;
        SpriteInfo s;
        s.index = i;
        s.bank = 3;
        s.colour = w[0] & 15;
        s.flip_y = w[0] & 0x4000;
        s.flip_x = w[0] & 0x2000;
        s.behind = w[0] & 0x0800;
        s.w = ((w[0] >> 7) & 7) + 1;
        s.h = ((w[0] >> 4) & 7) + 1;
        s.x = w[2] & 0x1ff;
        s.y = w[3] & 0x1ff;
        if (s.x >= 0x180) s.x -= 0x200;
        if (s.y >= 0x180) s.y -= 0x200;
        s.y -= Video::kFirstLine;
        const u32 code = sprite_tile(w[1], video_.sprite_tiles());
        // Tiles run down each column, then across.
        for (int r = 0; r < s.h; ++r)
            for (int c = 0; c < s.w; ++c) s.tiles.push_back(code + static_cast<u32>(c * s.h + r));
        out.push_back(std::move(s));
    }
    return out;
}

// The sprite list with the editor's enemies' sprites hidden, or all but
// theirs (set_enemy_sprites()): an enemy's are those of its frame, each the
// entry nearest where it should be with its tiles (as App::screen_sprites_of).
std::vector<u16> Board::enemy_sprites() const {
    std::vector<u16> w(ram_.begin() + kSpriteRam, ram_.begin() + kSpriteRam + 512 * 4);
    std::array<bool, 512> theirs{};
    const std::vector<SpriteInfo> list = sprites();
    for (const LivePicture &e : enemy_pictures()) {
        if (std::find(sprite_slots_.begin(), sprite_slots_.end(), e.slot) == sprite_slots_.end()) continue;
        for (const SpriteInfo &part : e.parts) {
            const SpriteInfo *best = nullptr;
            int best_d = 33;
            for (const SpriteInfo &s : list) {
                if (s.tiles != part.tiles || theirs[static_cast<size_t>(s.index)]) continue;
                const int d = std::abs(s.x - part.x) + std::abs(s.y - part.y);
                if (d < best_d) {
                    best = &s;
                    best_d = d;
                }
            }
            if (best) theirs[static_cast<size_t>(best->index)] = true;
        }
    }
    for (size_t i = 0; i < theirs.size(); ++i)
        if (theirs[i] != sprite_only_) w[i * 4] |= 0x8000;
    return w;
}

std::vector<SlotTable> Board::slot_tables() const {
    const auto table = [](const char *name, u32 base, int count) {
        SlotTable t;
        t.name = name;
        t.base = base;
        t.stride = ram::kSlotSize;
        t.count = count;
        return t;
    };
    // +30: the move, the first read from its moves.
    // An enemy's type is 01-4f (the loop at 184ee).
    SlotTable enemies = table("Enemies", ram::kEnemySlots, ram::kEnemyCount);
    enemies.origin = 0x30;
    enemies.types = 0x50;
    // Shot down (1a786-1a88c): the kill count 85c22 goes up (0 to 2, round)
    // and the move becomes 16 (from 12-16), 1b (a shot) or 1c (dynamite);
    // then 14f5e gives its points. A hit (1a758) takes the shot's +4c off
    // its +4c and sets +05, the flashes left, to 3.
    enemies.kills = 0x85c22;
    enemies.move = 0x30;
    enemies.dying = {0x16, 0x1b, 0x1c};
    enemies.hits = 0x4c;
    enemies.flash = 0x05;
    // Its frame, attribute (+07 its colour) and place, as the database's.
    enemies.frame = 0x08;
    enemies.attr = 0x06;
    enemies.x = 0x18;
    enemies.y = 0x1c;
    // What enemies fire and throw, and what's left as they go (a blast):
    // types 04-40, run by the handler table at 18814 (a long each).
    SlotTable fired = table("Fired and thrown", 0x800a0, 20);
    fired.types = 0x44;
    fired.type_step = 4;
    // What drops and falls (run at 15022, whatever its type).
    SlotTable falling = table("Falling", 0x815a0, 8);
    // What a scene's setup puts on screen to be shot to pieces (broken:
    // +1 bit 2; the type stays): 92 slots up to 84540, the first 40 drawn
    // as sprites (the loop at d86), those after them tile objects.
    SlotTable objects = table("Scene objects", 0x822c0, 92);
    return {enemies, fired, falling, objects};
}

// The points: the score routine (14f5e) adds the long at 85c18 to the
// player's (at 85c1c) +40, in BCD; its callers copy it from what gave them,
// its +40 (an enemy shot down: 1a7ca, 1a87a; a falling thing picked up:
// 15130; the bosses: 25080, 25118, 27a04, 27a28).

// The tables of things that move, all of 0x60-byte slots laid out alike
// (the draw routine reads them all the same way). Enemies: 818a0. What
// enemies fire or throw: 800a0, run by the handler table at 18814 (an
// enemy's shot comes in at 18880, as type 4); a type 4 that reaches the
// players' line hits them (17204). The players' shots: 808e0 and 80fa0,
// whose +4c the hit routines (5f2e, 5fbe) take off what they hit. What
// falls (815a0, run at 15022): it drops until its y passes +38.
std::vector<CatalogTable> Board::catalog_tables() const {
    using H = CatalogTable::Holds;
    auto table = [](const char *name, H holds, u32 base, int count) {
        CatalogTable t;
        t.name = name;
        t.holds = holds;
        t.base = base;
        t.stride = ram::kSlotSize;
        t.count = count;
        t.frame = 0x08;
        t.attr = 0x06;
        t.x = 0x18;
        t.y = 0x1c;
        return t;
    };
    CatalogTable enemies = table("Enemies", H::Enemies, ram::kEnemySlots, ram::kEnemyCount);
    enemies.hits = 0x4c;
    enemies.points = 0x40;
    enemies.half_w = 0x48;
    enemies.half_h = 0x4a;
    enemies.box_up = 0x46;
    enemies.origin = 0x34;
    CatalogTable thrown = table("Fired and thrown", H::Thrown, 0x800a0, 20);
    thrown.points = 0x40;
    CatalogTable p1 = table("Player 1's shots", H::Shots, 0x808e0, 16), p2 = table("Player 2's shots", H::Shots, 0x80fa0, 16);
    p1.damage = p2.damage = 0x4c;
    p2.player = 1;
    return {enemies, thrown, p1, p2, table("Falling", H::Falling, 0x815a0, 8)};
}

// Player 1 (at 80820): its lives at +4c, its crosshair at +78 and +7c, as
// the enemies' positions are (the picture's y is 16 less). +1 bit 0 is it
// blinking; with bit 1 set, nothing hits it (the enemies' aim at 1a97e
// passes it by, the grab at 17204 too) till the timer at +5 runs out: as it
// comes back, blinking (16148 sets the timer to $60). Both bits: bit 1
// alone goes as an animation ends (16662), in the frame, before the grab
// looks at it. Dynamite is the third button. What can't be
// killed has 99 hits (the hit code at 5f36 takes a shot's damage off, and
// at 0 or less the thing is hit for good).
PlayAids Board::play_aids() const {
    PlayAids a;
    a.lives = 0x8086c;
    a.shield = 0x80821;
    a.shield_bits = 0x03;
    a.shield_time = 0x80825;
    a.shield_min = 0x40;
    a.in_game = 0x80820;  // the player's number while it plays (the flags can be 0 then)
    a.player2 = 0x6c0;    // player 2's 80ee0 on from player 1's 80820
    a.aim_x = 0x80898;
    a.aim_y = 0x8089c;
    a.aim_dy = kScreenDy;
    a.bomb = kButton3;
    a.no_kill = 99;
    return a;
}

SlotField Board::slot_field(int table, int offset) const { return table == 0 ? enemy_field(offset) : thing_field(table, offset); }

std::vector<SpriteInfo> Board::frame_sprites(u32 frame, u32 attr) const {
    return bloodbro::frame_sprites(main_rom_, {frames_, frames_alt_, video_.sprite_tiles()}, frame, attr);
}

std::vector<SoundInfo> Board::sounds() const {
    const SoundCalls calls = find_sound_calls(main_rom_);
    std::vector<SoundInfo> out;
    for (const seibu::DriverSound &d : seibu::driver_sounds(seibu::first_bank(set_->region("audiocpu")))) {
        SoundInfo s;
        s.code = d.code;
        s.kind = d.type == 1 ? SoundInfo::Kind::Music : d.type == 2 ? SoundInfo::Kind::Fm : SoundInfo::Kind::Samples;
        s.channels = d.channels;
        s.priority = d.priority;
        if (const auto it = calls.calls.find(d.code); it != calls.calls.end()) s.calls = it->second;
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<SampleInfo> Board::samples() const {
    std::vector<SampleInfo> out;
    for (const seibu::OkiPhrase &p : seibu::oki_phrases(set_->region("oki"))) out.push_back({p.number, p.start, p.end});
    return out;
}

std::vector<s16> Board::sample_audio(int number, int &rate) const {
    return seibu::oki_phrase_audio(set_->region("oki"), number, kOkiClock, kSoundConfig.oki_pin7_high, rate);
}

namespace {

// The sound board as the game drives it: once a frame (854) the code to
// play, or 0, in the link's byte 0, 80 in byte 1, then ff to bytes 6 and 4
// (the Z80's interrupt).
class SoundBoard final : public SoundTest {
public:
    SoundBoard(std::span<const u8> z80, std::span<const u8> oki) : sound_(kSoundConfig, z80, oki) {
        run(2.0);  // its start-up, unheard
        audio_.clear();
    }
    void play(int code) override { code_ = code & 0xff; }
    void run(double seconds) override {
        const double end = time_ + seconds;
        while (time_ + 1e-9 < end) {
            sound_.main_write(0, static_cast<u8>(code_));
            sound_.main_write(1, 0x80);
            sound_.main_write(6, 0xff);
            sound_.main_write(4, 0xff);
            code_ = 0;
            time_ += 1.0 / Board::kRefresh;
            sound_.run_until(static_cast<s64>(time_ * Board::kSoundClock));
        }
        const std::vector<s16> &a = sound_.audio();
        audio_.insert(audio_.end(), a.begin(), a.end());
        sound_.clear_audio();
    }
    std::vector<s16> &audio() override { return audio_; }
    int rate() const override { return sound_.sample_rate(); }

private:
    seibu::OplSound sound_;
    int code_ = 0;
    double time_ = 0;
    std::vector<s16> audio_;
};

}  // namespace

std::unique_ptr<SoundTest> Board::sound_test() const {
    return std::make_unique<SoundBoard>(set_->region("audiocpu"), set_->region("oki"));
}

void Board::state(State &s) {
    s.tag(state_tag("BBRO"));
    main_.state(s);
    sound_.state(s);
    s(ram_);
    s(crtc_);
    s(main_base_);
    s(lines_);
    in_.state(s);
    if (native()) {
        s(pair_);
        s.range(pair_, 0, kPairs - 1);  // an index into pair_ram_ and the inputs
        s(pair_ram_);
        s(free_);
        s(free_since_);
        s(in_added_);
    }
    // The clocks in step, within two frames: else a frame would run for as
    // long as they are apart.
    if (s.loading() && s.ok()) {
        const s64 frame = kLineNum * kLinesPerFrame / kLineDen;
        const bool lines = lines_ >= 0 && lines_ < kMostLines;
        const s64 ahead = lines ? clock_past(main_cycles(), mul_div(lines_, kLineNum, kLineDen)) : 0;
        if (!lines || ahead < -2 * frame || ahead > 2 * frame || !sound_.in_step(main_cycles(), kMainClock)) s.fail();
    }
}

}  // namespace tad::bloodbro
