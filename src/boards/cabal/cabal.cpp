// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/cabal/cabal.h"

#include <algorithm>

#include "cpu/m68k/m68k_native.h"
#include "machine/seibu/sei80bu.h"

namespace tad::cabal {

namespace {

// Sound mix, as on the board's mixer: the YM2151 (both DAC outputs) at 0.8
// and each MSM5205 at 0.4.
s16 mix(s32 ym_left, s32 ym_right, s32 adpcm1, s32 adpcm2) {
    const s32 v = (8 * (ym_left + ym_right) + 4 * (adpcm1 + adpcm2)) / 10;
    return static_cast<s16>(std::clamp(v, -32768, 32767));
}

// One trackball step for a held joystick direction, per frame.
constexpr int kTrackballKeyDelta = 8;

}  // namespace

// ---------------------------------------------------------------------------
// Main CPU (68000) memory map
//   000000-03ffff  program ROM
//   040000-04ffff  work RAM (sprite RAM at 043800-043fff)
//   060000-0607ff  text layer RAM
//   080000-0801ff  background layer RAM (080200-0803ff: RAM, unused)
//   0a0000         DIP switches
//   0a0008         joysticks (joystick boards) / uPD4701 counters (trackball)
//   0a0010         buttons
//   0c0000-0c0001  uPD4701 counter reset (trackball boards)
//   0c0081         screen flip (bit 5)
//   0e0000-0e07ff  palette RAM
//   0e8000-0e800d  Seibu sound link (low byte); 0e8008: sound IRQ trigger
// ---------------------------------------------------------------------------

u16 Board::MainBus::word(u32 a) {
    a &= 0xfffffe;
    if (a < 0x40000) return static_cast<u16>((b.main_rom_[a] << 8) | b.main_rom_[a + 1]);
    if (a >= 0x40000 && a < 0x50000) return b.ram_[(a - 0x40000) >> 1];
    if (a >= 0x60000 && a < 0x60800) return b.text_vram_[(a - 0x60000) >> 1];
    if (a >= 0x80000 && a < 0x80400) return b.bg_vram_[(a - 0x80000) >> 1];
    if (a >= 0xe0000 && a < 0xe0800) return b.palette_[(a - 0xe0000) >> 1];
    if (a >= 0xa0000 && a < 0xa0020) return b.input_word(a);
    if (a >= 0xe8000 && a < 0xe800e) {
        b.sync_sound();
        return b.link_.main_read((a - 0xe8000) >> 1);
    }
    return 0;
}

u8 Board::MainBus::read8(u32 a) {
    const u16 w = word(a);
    const u8 v = static_cast<u8>((a & 1) ? w : w >> 8);
    if (b.trace_) b.trace_->read(a & 0xffffff, v, 1);
    return v;
}

u16 Board::MainBus::read16(u32 a) {
    const u16 w = word(a);
    if (b.trace_) b.trace_->read(a & 0xfffffe, w, 2);
    return w;
}

u16 Board::MainBus::fetch16(u32 a) {
    const u16 w = word(a);
    if (b.trace_) b.trace_->read(a & 0xfffffe, w, 0);
    return w;
}

void Board::MainBus::write16(u32 a, u16 v) {
    a &= 0xfffffe;
    if (b.trace_) b.trace_->write(a, 2, v);
    if (a >= 0x40000 && a < 0x50000) {
        b.ram_[(a - 0x40000) >> 1] = v;
    } else if (a >= 0x60000 && a < 0x60800) {
        b.text_vram_[(a - 0x60000) >> 1] = v;
    } else if (a >= 0x80000 && a < 0x80400) {
        b.bg_vram_[(a - 0x80000) >> 1] = v;
    } else if (a >= 0xe0000 && a < 0xe0800) {
        b.palette_[(a - 0xe0000) >> 1] = v;
    } else if (a == 0xc0080) {
        b.flip_write(static_cast<u8>(v));
    } else if (a == 0xc0000) {
        b.trackball_reset(1, static_cast<u8>(v >> 8));
        b.trackball_reset(0, static_cast<u8>(v));
    } else if (a >= 0xe8000 && a < 0xe800e) {
        b.sound_link_write((a - 0xe8000) >> 1, static_cast<u8>(v));
    }
}

void Board::MainBus::write8(u32 a, u8 v) {
    a &= 0xffffff;
    if (b.trace_) b.trace_->write(a, 1, v);
    const bool low = a & 1;
    auto merge = [&](u16 &w) { w = low ? static_cast<u16>((w & 0xff00) | v) : static_cast<u16>((w & 0x00ff) | (v << 8)); };
    const u32 even = a & ~1u;
    if (even >= 0x40000 && even < 0x50000) {
        merge(b.ram_[(even - 0x40000) >> 1]);
    } else if (even >= 0x60000 && even < 0x60800) {
        merge(b.text_vram_[(even - 0x60000) >> 1]);
    } else if (even >= 0x80000 && even < 0x80400) {
        merge(b.bg_vram_[(even - 0x80000) >> 1]);
    } else if (even >= 0xe0000 && even < 0xe0800) {
        merge(b.palette_[(even - 0xe0000) >> 1]);
    } else if (a == 0xc0081) {
        b.flip_write(v);
    } else if (a == 0xc0000 || a == 0xc0001) {
        b.trackball_reset(low ? 0 : 1, v);
    } else if (even >= 0xe8000 && even < 0xe800e) {
        // The link sits on the low byte lane only.
        if (low) {
            b.sound_link_write((even - 0xe8000) >> 1, v);
        } else if (even == 0xe8008) {
            b.main_.add_cycles(Board::kMainClock / 20000);  // the trigger's 50 us wait, see sound_link_write()
        }
    }
}

int Board::MainBus::irq_acknowledge(int level) {
    // The vblank interrupt is held until the CPU takes it.
    if (level == 1) {
        b.irq1_ = false;
        b.main_.set_irq_level(0);
    }
    return -1;  // autovector
}

u16 Board::input_word(u32 a) {
    const u32 p1 = in_.player[0], p2 = in_.player[1];
    switch (a) {
    case 0xa0000: return static_cast<u16>(dips_);
    case 0xa0010: {
        u16 v = 0xffff;
        if (p1 & kButton1) v &= ~0x0001;
        if (p1 & kButton2) v &= ~0x0002;
        if (p2 & kButton1) v &= ~0x0004;
        if (p2 & kButton2) v &= ~0x0008;
        // The joystick boards wire the third buttons to the service and
        // spare inputs (the trackball board's JAMMA pin 24 has no trace).
        if (in_.service) v &= ~0x1000;
        if (!trackball_) {
            if (p2 & kButton3) v &= ~0x1000;
            if (p1 & kButton3) v &= ~0x2000;
        }
        if (p2 & kStart) v &= ~0x4000;
        if (p1 & kStart) v &= ~0x8000;
        return v;
    }
    default: break;
    }
    if (!trackball_) {
        if (a != 0xa0008) return 0;
        u16 v = 0xffff;
        if (p1 & kUp) v &= ~0x0100;
        if (p1 & kDown) v &= ~0x0200;
        if (p1 & kLeft) v &= ~0x0400;
        if (p1 & kRight) v &= ~0x0800;
        if (p2 & kUp) v &= ~0x1000;
        if (p2 & kDown) v &= ~0x2000;
        if (p2 & kLeft) v &= ~0x4000;
        if (p2 & kRight) v &= ~0x8000;
        return v;
    }
    // Trackball boards: a uPD4701 per player, player 1 on the low byte.
    // 0a0008: X bits 0-7, 0a000a: X bits 8-11, 0a000c/e: the same for Y.
    if (a < 0xa0008 || a > 0xa000e) return 0;
    const unsigned reg = (a - 0xa0008) >> 1;
    auto counter_byte = [&](int which) -> u8 {
        const u16 c = (reg & 2) ? counter_y_[which] : counter_x_[which];
        return static_cast<u8>((reg & 1) ? (c >> 8) & 0x0f : c & 0xff);
    };
    return static_cast<u16>((counter_byte(1) << 8) | counter_byte(0));
}

void Board::trackball_reset(int which, u8 data) {
    if (!trackball_) return;
    counter_reset_[which] = data != 0;
    if (counter_reset_[which]) counter_x_[which] = counter_y_[which] = 0;
}

void Board::sound_link_write(unsigned offset, u8 data) {
    sync_sound();
    link_.main_write(offset, data);
    if (offset == 4) {
        // The main CPU waits after raising the sound IRQ so the Z80 can take
        // the command; MAME models this as a 50 us spin ("otherwise coins
        // stick"). The 68000 loses that time; the Z80 catches up on its next sync.
        main_.add_cycles(kMainClock / 20000);
    }
}

// ---------------------------------------------------------------------------
// Sound CPU (Z80) memory map
//   0000-1fff  ROM through the SEI80BU (opcodes and data decrypted apart)
//   2000-27ff  RAM
//   4001 irq clear, 4002 RST10 ack, 4003 RST18 ack
//   4005-4006  ADPCM 1 start/end    401a ADPCM 1 control
//   4008-4009  YM2151
//   4010-4011  command from the main CPU   4012 reply pending   4013 coins
//   4018-4019  reply to the main CPU       401b coin counters
//   6005-6006  ADPCM 2 start/end    601a ADPCM 2 control
//   8000-ffff  ROM (not encrypted)
// ---------------------------------------------------------------------------

u8 Board::SoundBus::read(u16 a) {
    if (a < 0x2000) return b.sound_data_[a];
    if (a >= 0x8000) return b.sound_rom_[a];
    if (a >= 0x2000 && a < 0x2800) return b.sound_ram_[a - 0x2000];
    switch (a) {
    case 0x4008:
    case 0x4009: return b.ym_.read(a & 1);
    case 0x4010:
    case 0x4011: return b.link_.soundlatch(a & 1);
    case 0x4012: return b.link_.main_data_pending();
    case 0x4013: return b.coin_port();
    default: return 0;
    }
}

u8 Board::SoundBus::fetch_opcode(u16 a) {
    if (a < 0x2000) return b.sound_opcodes_[a];
    return read(a);
}

void Board::SoundBus::write(u16 a, u8 v) {
    if (a >= 0x2000 && a < 0x2800) {
        b.sound_ram_[a - 0x2000] = v;
        return;
    }
    switch (a) {
    case 0x4001: b.link_.irq_clear(); break;
    case 0x4002: b.link_.rst10_ack(); break;
    case 0x4003: b.link_.rst18_ack(); break;
    case 0x4005:
    case 0x4006: b.adpcm_[0].adr_write(a - 0x4005, v); break;
    case 0x4008:
    case 0x4009: b.ym_.write(a & 1, v); break;
    case 0x4018:
    case 0x4019: b.link_.main_data_write(a & 1, v); break;
    case 0x401a: b.adpcm_[0].ctl_write(v); break;
    case 0x401b: break;  // coin counters
    case 0x6005:
    case 0x6006: b.adpcm_[1].adr_write(a - 0x6005, v); break;
    case 0x601a: b.adpcm_[1].ctl_write(v); break;
    default: break;
    }
}

u8 Board::coin_port() const {
    // Coins are active high; the joystick boards read the unused bits high.
    u8 v = trackball_ ? 0x00 : 0xfc;
    if (coin_timer_[0] > 0) v |= 0x01;
    if (coin_timer_[1] > 0) v |= 0x02;
    return v;
}

// ---------------------------------------------------------------------------
// Scheduling. The 68000 runs a scanline at a time; the Z80 follows behind and
// catches up whenever the 68000 touches the sound link, and at each line's end.
// ---------------------------------------------------------------------------

// MSM5205 VCK: 12 MHz / 32 / 48 = 7812.5 Hz, counted in halves.
constexpr u64 kMsmStep = 15625;                         // 2 * 7812.5
constexpr u64 kMsmPeriod = 2ull * Board::kSoundClock;   // per Z80 clock
// 59.60 Hz x 256 lines: 10 MHz / 15257.6 Hz = 655.41 cycles a line.
constexpr s64 kLineNum = static_cast<s64>(Board::kMainClock) * 100;  // per kLineDen lines
constexpr s64 kLineDen = 5960 * Board::kLinesPerFrame;

// The sound Z80's clock at the 68000's.
static s64 sound_cycle_at(s64 main_cycles) {
    const double ratio = static_cast<double>(Board::kSoundClock) / Board::kMainClock;
    return static_cast<s64>(static_cast<double>(main_cycles) * ratio);
}

void Board::sync_sound() { run_sound_until(sound_cycle_at(main_cycles())); }

void Board::run_sound_until(s64 z80_cycle) {
    while (sound_cycles_ < z80_cycle) {
        sound_.set_irq_line(link_.irq_line());
        const int c = sound_.step();
        sound_cycles_ += c;
        ym_.advance(static_cast<u32>(c));
        msm_phase_ += static_cast<u64>(c) * kMsmStep;
        while (msm_phase_ >= kMsmPeriod) {
            msm_phase_ -= kMsmPeriod;
            adpcm_[0].clock();
            adpcm_[1].clock();
        }
        ym_phase_ += static_cast<u32>(c);
        while (ym_phase_ >= 64) {
            ym_phase_ -= 64;
            s32 l, r;
            ym_.generate(l, r);
            audio_.push_back(mix(l, r, adpcm_[0].output(), adpcm_[1].output()));
        }
    }
}

void Board::run_frame(const Inputs &in) {
    in_ = in;
    audio_.clear();

    // Coins: a 4-frame pulse on each press, read by the sound CPU.
    for (int i = 0; i < 2; ++i) {
        const u32 coin = in.player[i] & kCoin;
        if (coin_timer_[i] > 0) --coin_timer_[i];
        if (coin && !prev_coin_[i]) coin_timer_[i] = 4;
        prev_coin_[i] = coin;
    }

    if (trackball_) {
        for (int i = 0; i < 2; ++i) {
            if (counter_reset_[i]) continue;
            const u32 p = in.player[i];
            int dx = in.trackball_x[i], dy = in.trackball_y[i];
            if (p & kLeft) dx -= kTrackballKeyDelta;
            if (p & kRight) dx += kTrackballKeyDelta;
            if (p & kUp) dy -= kTrackballKeyDelta;
            if (p & kDown) dy += kTrackballKeyDelta;
            if (i == 0) dy = -dy;  // player 1's Y counter is wired reversed
            counter_x_[i] = static_cast<u16>((counter_x_[i] + dx) & 0x0fff);
            counter_y_[i] = static_cast<u16>((counter_y_[i] + dy) & 0x0fff);
        }
    }

    for (int line = 0; line < kLinesPerFrame; ++line) {
        if (line == kVblankLine) {
            if (drawing())
                video_.render({text_vram_.data(), bg_vram_.data(), ram_.data() + 0x1c00, palette_.data(), flip_, hidden_layers_},
                              frame_.data());
            irq1_ = true;
            main_.set_irq_level(1);
        }
        ++lines_;
        const s64 line_end = mul_div(lines_, kLineNum, kLineDen);
        if (main_cycles() < line_end) main_.run(line_end - main_cycles());
        sync_sound();
    }
}

// ---------------------------------------------------------------------------

Board::Board(romset::LoadedSet &set)
    : set_(&set),
      trackball_(set.def->variant == kTrackball),
      main_bus_(*this),
      sound_bus_(*this),
      main_(main_bus_),
      sound_(sound_bus_),
      ym_(kSoundClock),
      frame_(Video::kWidth * Video::kHeight, 0) {
    main_rom_ = set.region("maincpu");
    main_.attach(m68k::find_program(main_rom_));
    sound_rom_ = set.region("audiocpu");
    for (u32 a = 0; a < 0x2000; ++a) {
        sound_data_[a] = seibu::sei80bu_data(static_cast<u16>(a), sound_rom_[a]);
        sound_opcodes_[a] = seibu::sei80bu_opcode(static_cast<u16>(a), sound_rom_[a]);
    }
    seibu::Adpcm::decrypt(set.mutable_region("adpcm1"));
    seibu::Adpcm::decrypt(set.mutable_region("adpcm2"));
    adpcm_[0].set_rom(set.region("adpcm1"));
    adpcm_[1].set_rom(set.region("adpcm2"));
    video_.decode(set.region("chars"), set.region("tiles"), set.region("sprites"));
    ym_.on_irq = [this](bool state) { link_.fm_irq(state); };
    audio_.reserve(1024);
    reset();
}

Board::~Board() = default;

void Board::reset() {
    ram_.fill(0);
    text_vram_.fill(0);
    bg_vram_.fill(0);
    palette_.fill(0);
    sound_ram_.fill(0);
    flip_ = false;
    irq1_ = false;
    link_.reset();
    adpcm_[0].reset();
    adpcm_[1].reset();
    ym_.reset();
    main_.reset();
    sound_.power_on();
    main_.set_irq_level(0);
    sound_.set_irq_line(false);
    main_base_ = main_.total_cycles();
    sound_cycles_ = lines_ = 0;
    ym_phase_ = 0;
    msm_phase_ = 0;
    coin_timer_[0] = coin_timer_[1] = 0;
    prev_coin_[0] = prev_coin_[1] = 0;
    for (int i = 0; i < 2; ++i) {
        counter_x_[i] = counter_y_[i] = 0;
        counter_reset_[i] = false;
    }
    std::fill(frame_.begin(), frame_.end(), 0);
}

VideoInfo Board::video() const {
    return {Video::kWidth, Video::kHeight, kRefresh, 4.0 / 3.0};
}

const std::vector<DipSetting> &Board::dip_settings() const {
    static const std::vector<DipSetting> kDips = {
        {"Coinage", 0x000f, 0x000f,
         {{"6 Coins/1 Credit", 0xa}, {"5 Coins/1 Credit", 0xb}, {"4 Coins/1 Credit", 0xc},
          {"3 Coins/1 Credit", 0xd}, {"8 Coins/3 Credits", 0x1}, {"2 Coins/1 Credit", 0xe},
          {"5 Coins/3 Credits", 0x2}, {"3 Coins/2 Credits", 0x3}, {"1 Coin/1 Credit", 0xf},
          {"2 Coins/3 Credits", 0x4}, {"1 Coin/2 Credits", 0x9}, {"1 Coin/3 Credits", 0x8},
          {"1 Coin/4 Credits", 0x7}, {"1 Coin/5 Credits", 0x6}, {"1 Coin/6 Credits", 0x5},
          {"Free Play", 0x0}}},
        // In mode 2, SW1:1-2 set coin A (5/3/2/1 coins for 1 credit, values
        // 0-3) and SW1:3-4 coin B (1 coin for 6/5/3/2 credits, values 0,4,8,c).
        {"Coin Mode", 0x0010, 0x0010, {{"Mode 1", 0x10}, {"Mode 2", 0x00}}},
        {"Invert Buttons", 0x0020, 0x0020, {{"Off", 0x20}, {"On", 0x00}}},
        {"Flip Screen", 0x0040, 0x0040, {{"Off", 0x40}, {"On", 0x00}}},
        {"Trackball", 0x0080, 0x0080, {{"Small", 0x80}, {"Large", 0x00}}},
        {"Lives", 0x0300, 0x0300, {{"2", 0x200}, {"3", 0x300}, {"5", 0x100}, {"121 (Cheat)", 0x000}}},
        {"Bonus Life", 0x0c00, 0x0c00,
         {{"150k 650k 500k+", 0xc00}, {"200k 800k 600k+", 0x800}, {"300k 1000k 700k+", 0x400},
          {"300k Only", 0x000}}},
        {"Difficulty", 0x3000, 0x2000, {{"Easy", 0x3000}, {"Normal", 0x2000}, {"Hard", 0x1000}, {"Very Hard", 0x0000}}},
        {"Unknown (SW2:7)", 0x4000, 0x4000, {{"Off", 0x4000}, {"On", 0x0000}}},
        {"Demo Sounds", 0x8000, 0x8000, {{"Off", 0x0000}, {"On", 0x8000}}},
    };
    return kDips;
}

std::unique_ptr<Game> create(romset::LoadedSet &set, std::string &error) {
    for (const char *r : {"maincpu", "audiocpu", "chars", "tiles", "sprites", "adpcm1", "adpcm2"}) {
        if (set.region(r).empty()) {
            error = std::string("ROM region missing: ") + r;
            return nullptr;
        }
    }
    if (set.region("maincpu").size() < 0x40000 || set.region("audiocpu").size() < 0x10000) {
        error = "ROM regions are smaller than the board's address space";
        return nullptr;
    }
    return std::make_unique<Board>(set);
}

// ---------------------------------------------------------------------------
// Inspect
// ---------------------------------------------------------------------------

namespace {
enum CabalLayer { kLayerBg, kLayerText };
}

std::vector<GfxBank> Board::gfx_banks() const { return video_.banks(); }

std::vector<u32> Board::palette() const {
    std::vector<u32> rgb(palette_.size());
    for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = gfx::xbgr444(palette_[i]);
    return rgb;
}

PaletteSource Board::palette_source() const {
    PaletteSource s;
    s.kind = PaletteSource::Kind::Program;
    s.region = "maincpu";
    s.address = 0xe0000;
    return s;
}

bool Board::tile_changed(int bank, u32 code) {
    const std::vector<GfxBank> banks = video_.banks();
    return bank >= 0 && static_cast<size_t>(bank) < banks.size() &&
           video_.decode_tile(bank, code, set_->region(banks[static_cast<size_t>(bank)].region));
}

void Board::graphics_changed() {
    video_.decode(set_->region("chars"), set_->region("tiles"), set_->region("sprites"));
    bytes_changed();
}

void Board::bytes_changed() {
    // The program edited (an instruction's operand, say): code generated from
    // the dump would run the dump's, so it's interpreted until it's back.
    if (!trace_ && (!main_.program() || !m68k::program_matches(*main_.program(), main_rom_)))
        main_.attach(m68k::find_program(main_rom_));
}

void Board::trace_writes(u32 from, u32 to, WriteTrace fn) {
    if (!fn) {
        trace_.reset();
        main_.attach(m68k::find_program(main_rom_));
        return;
    }
    trace_ = std::make_unique<WriteTracer>();
    trace_->rom_end = 0x40000;
    trace_->from = from;
    trace_->to = to;
    trace_->fn = std::move(fn);
    main_.attach(nullptr);  // native code has its immediates in the code
}

std::vector<TileLayer> Board::tile_layers() const {
    return {{"Background", 1, 16, 16, 16}, {"Text", 0, 32, 32, 64}};
}

Cell Board::cell(int layer, int col, int row) const {
    if (layer == kLayerBg && col >= 0 && col < 16 && row >= 0 && row < 16) {
        const u16 v = bg_vram_[row * 16 + col];
        return {v & 0xfffu, static_cast<u32>(v >> 12)};
    }
    if (layer == kLayerText && col >= 0 && col < 32 && row >= 0 && row < 32) {
        const u16 v = text_vram_[row * 32 + col];
        return {v & 0x3ffu, static_cast<u32>(v >> 10)};
    }
    return {};
}

void Board::set_cell(int layer, int col, int row, const Cell &c) {
    if (layer == kLayerBg && col >= 0 && col < 16 && row >= 0 && row < 16)
        bg_vram_[row * 16 + col] = static_cast<u16>(((c.colour & 15) << 12) | (c.code & 0xfff));
    else if (layer == kLayerText && col >= 0 && col < 32 && row >= 0 && row < 32)
        text_vram_[row * 32 + col] = static_cast<u16>(((c.colour & 63) << 10) | (c.code & 0x3ff));
}

u32 Board::cell_address(int layer, int col, int row) const {
    if (layer == kLayerBg && col >= 0 && col < 16 && row >= 0 && row < 16) return 0x80000 + static_cast<u32>(row * 16 + col) * 2;
    if (layer == kLayerText && col >= 0 && col < 32 && row >= 0 && row < 32) return 0x60000 + static_cast<u32>(row * 32 + col) * 2;
    return 0;
}

u16 Board::map_word(int layer, const Cell &c) const {
    if (layer == kLayerText) return static_cast<u16>(((c.colour & 63) << 10) | (c.code & 0x3ff));
    return static_cast<u16>(((c.colour & 15) << 12) | (c.code & 0xfff));
}

std::vector<std::string> Board::layers() const { return {"Background", "Sprites", "Text"}; }

std::vector<SpriteInfo> Board::sprites() const {
    std::vector<SpriteInfo> out;
    const u16 *list = ram_.data() + 0x1c00;  // 0x43800
    for (int i = 0; i < 256; ++i) {
        const u16 *w = list + i * 4;
        if (!(w[0] & 0x100)) continue;
        SpriteInfo s;
        s.index = i;
        s.bank = 2;
        s.colour = (w[2] & 0x7800u) >> 11;
        s.x = w[2] & 0x1ff;
        if (s.x > 256) s.x -= 512;
        s.y = (w[0] & 0xff) - Video::kFirstLine;
        s.flip_x = w[2] & 0x0400;
        s.tiles = {w[1] & 0xfffu};
        out.push_back(std::move(s));
    }
    return out;
}

void Board::state(State &s) {
    s.tag(state_tag("CABL"));
    main_.state(s);
    sound_.state(s);
    link_.state(s);
    adpcm_[0].state(s);
    adpcm_[1].state(s);
    ym_.state(s);
    s(ram_);
    s(text_vram_);
    s(bg_vram_);
    s(palette_);
    s(sound_ram_);
    s(flip_);
    s(irq1_);
    s(main_base_);
    s(sound_cycles_);
    s(lines_);
    s(ym_phase_);
    s(msm_phase_);
    in_.state(s);
    s(prev_coin_);
    s(coin_timer_);
    s(counter_x_);
    s(counter_y_);
    s(counter_reset_);
    // The clocks in step, within two frames (the sound's: a second): else a
    // frame would run for as long as they are apart.
    if (s.loading() && s.ok()) {
        const s64 frame = kLineNum * kLinesPerFrame / kLineDen;
        const bool lines = lines_ >= 0 && lines_ < kMostLines;
        const s64 ahead = lines ? clock_past(main_cycles(), mul_div(lines_, kLineNum, kLineDen)) : 0;
        const bool main = lines && ahead >= -2 * frame && ahead <= 2 * frame;
        const s64 sound = main ? clock_past(sound_cycles_, sound_cycle_at(main_cycles())) : 0;
        if (!main || sound < -static_cast<s64>(kSoundClock) ||
            sound > static_cast<s64>(kSoundClock) || ym_phase_ >= 64 || msm_phase_ >= kMsmPeriod)
            s.fail();
    }
}

}  // namespace tad::cabal
