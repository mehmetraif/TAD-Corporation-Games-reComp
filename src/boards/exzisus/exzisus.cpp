// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/exzisus/exzisus.h"

#include <algorithm>

namespace tad::exzisus {

namespace {

// The YM2151's two outputs, each at half level into the mono amplifier.
s16 mix(s32 left, s32 right) { return static_cast<s16>(std::clamp((left + right) / 2, -32768, 32767)); }

}  // namespace

// ---------------------------------------------------------------------------
// CPU A                         CPU B                       CPU C
//   0000-7fff ROM                 0000-7fff ROM               0000-7fff ROM
//   8000-bfff ROM bank            8000-bfff ROM bank          8000-9fff VCU 1
//   c000-dfff VCU 1               c000-dfff VCU 0             a000-afff RAM shared with A
//   e000-efff RAM shared with C   e000-efff RAM               b000-bfff RAM
//   f400 w bank, flip             f000/f001 CIU (master)
//   f404 w reset CPU C            f400 r P1, w bank, flip
//   f800-ffff RAM shared with B   f401 r P2, f402 r system, w coin counters
//                                 f404/f405 r DIP switches A/B
//                                 f800-ffff RAM shared with A
// ---------------------------------------------------------------------------

u8 Board::CpuBus::read(u16 a) {
    if (which == kC) {
        if (a < 0x8000) return b.rom_c_[a];
        if (a < 0xa000) return b.vcu_[1][a - 0x8000];
        if (a < 0xb000) return b.shared_ac_[a - 0xa000];
        if (a < 0xc000) return b.ram_c_[a - 0xb000];
        return 0;
    }
    const std::span<const u8> rom = which == kA ? b.rom_a_ : b.rom_b_;
    if (a < 0x8000) return rom[a];
    if (a < 0xc000) {
        const size_t at = static_cast<size_t>(which == kA ? b.bank_a_ : b.bank_b_) * 0x4000 + (a - 0x8000);
        return at < rom.size() ? rom[at] : 0xff;
    }
    if (a < 0xe000) return b.vcu_[which == kA ? 1 : 0][a - 0xc000];
    if (a >= 0xf800) return b.shared_ab_[a - 0xf800];
    if (a < 0xf000) return which == kA ? b.shared_ac_[a - 0xe000] : b.ram_b_[a - 0xe000];
    if (which == kB) {
        if (a == 0xf001) {
            b.sync_sound();
            return b.ciu_.master_comm_read();
        }
        return b.input(a);
    }
    return 0;
}

void Board::CpuBus::write(u16 a, u8 v) {
    if (which == kC) {
        if (a >= 0x8000 && a < 0xa000) b.vcu_[1][a - 0x8000] = v;
        else if (a >= 0xa000 && a < 0xb000) b.shared_ac_[a - 0xa000] = v;
        else if (a >= 0xb000 && a < 0xc000) b.ram_c_[a - 0xb000] = v;
        return;
    }
    if (a < 0xc000) return;
    if (a < 0xe000) {
        b.vcu_[which == kA ? 1 : 0][a - 0xc000] = v;
    } else if (a < 0xf000) {
        (which == kA ? b.shared_ac_[a - 0xe000] : b.ram_b_[a - 0xe000]) = v;
    } else if (a >= 0xf800) {
        b.shared_ab_[a - 0xf800] = v;
    } else if (a == 0xf400) {
        b.bank_write(which, v);
    } else if (which == kA && a == 0xf404) {
        b.cpu_c_.reset();  // MAME's guess, which the RAM test needs
    } else if (which == kB && a == 0xf000) {
        b.sync_sound();
        b.ciu_.master_port_write(v);
    } else if (which == kB && a == 0xf001) {
        b.sync_sound();
        b.ciu_.master_comm_write(v);
    }
    // f402 (B): coin lockout and counters.
}

u8 Board::CpuBus::irq_acknowledge() {
    // The vblank interrupt is held until each CPU takes it; RST 38h.
    (which == kA ? b.cpu_a_ : which == kB ? b.cpu_b_ : b.cpu_c_).set_irq_line(false);
    return 0xff;
}

void Board::bank_write(Which which, u8 data) {
    (which == kA ? bank_a_ : bank_b_) = data & 0x0f;
    flip_ = data & 0x40;
}

u8 Board::input(u16 a) const {
    auto joy = [](u32 p) {
        u8 v = 0xff;
        if (p & kUp) v &= ~0x01;
        if (p & kDown) v &= ~0x02;
        if (p & kRight) v &= ~0x04;
        if (p & kLeft) v &= ~0x08;
        if (p & kButton1) v &= ~0x10;
        if (p & kButton2) v &= ~0x20;
        return v;
    };
    switch (a) {
    case 0xf400: return joy(in_.player[0]);
    case 0xf401: return joy(in_.player[1]);
    case 0xf402: {
        u8 v = 0xcf;  // coins are active high
        if (in_.service) v &= ~0x01;
        if (in_.player[0] & kStart) v &= ~0x04;
        if (in_.player[1] & kStart) v &= ~0x08;
        if (in_.player[0] & kCoin) v |= 0x10;
        if (in_.player[1] & kCoin) v |= 0x20;
        return v;
    }
    case 0xf404: return static_cast<u8>(dips_);
    case 0xf405: return static_cast<u8>(dips_ >> 8);
    default: return 0;
    }
}

// ---------------------------------------------------------------------------
// Sound CPU
//   0000-7fff ROM, 8000-8fff RAM, 9000-9001 YM2151, a000/a001 CIU (slave)
// ---------------------------------------------------------------------------

u8 Board::SoundBus::read(u16 a) {
    if (a < 0x8000) return b.rom_sound_[a];
    if (a < 0x9000) return b.ram_sound_[a - 0x8000];
    if (a == 0x9000 || a == 0x9001) return b.ym_.read(a & 1);
    if (a == 0xa001) return b.ciu_.slave_comm_read();
    return 0;
}

void Board::SoundBus::write(u16 a, u8 v) {
    if (a >= 0x8000 && a < 0x9000) {
        b.ram_sound_[a - 0x8000] = v;
    } else if (a == 0x9000 || a == 0x9001) {
        b.ym_.write(a & 1, v);
    } else if (a == 0xa000) {
        b.ciu_.slave_port_write(v);
    } else if (a == 0xa001) {
        b.ciu_.slave_comm_write(v);
    }
}

// ---------------------------------------------------------------------------
// Scheduling: a scanline at a time, CPU A, then B, then C, so the shared RAM
// is never more than a line (65 us) behind; MAME interleaves at 600 Hz. The
// sound CPU follows CPU B and catches up when B touches the CIU.
// ---------------------------------------------------------------------------

void Board::sync_sound() { run_sound_until(mul_div(cycles_[kB], kSoundClock, kCpuClock)); }

void Board::run_sound_until(s64 cycle) {
    while (sound_cycles_ < cycle) {
        if (ciu_.slave_reset()) {
            if (!sound_held_) sound_.reset();
            sound_held_ = true;
        } else {
            sound_held_ = false;
        }
        const bool nmi = ciu_.nmi_line();
        if (nmi && !nmi_line_) sound_.pulse_nmi();
        nmi_line_ = nmi;

        int c;
        if (sound_held_) {
            c = static_cast<int>(std::min<s64>(cycle - sound_cycles_, 64));
        } else {
            sound_.set_irq_line(ym_irq_);
            c = sound_.step();
        }
        sound_cycles_ += c;
        ym_.advance(static_cast<u32>(c));
        ym_phase_ += static_cast<u32>(c);
        while (ym_phase_ >= 64) {
            ym_phase_ -= 64;
            s32 l, r;
            ym_.generate(l, r);
            audio_.push_back(mix(l, r));
        }
    }
}

void Board::run_frame(const Inputs &in) {
    in_ = in;
    audio_.clear();
    z80::Cpu *cpus[3] = {&cpu_a_, &cpu_b_, &cpu_c_};
    for (int line = 0; line < kLinesPerFrame; ++line) {
        if (line == kVblankLine) {
            if (drawing()) video_.render(vcu_, flip_, hidden_layers_, frame_.data());
            for (z80::Cpu *c : cpus) c->set_irq_line(true);
        }
        ++lines_;
        // 6 MHz / (60 Hz x 256 lines) = 390.6 cycles a line.
        const s64 line_end = mul_div(lines_, kCpuClock, 60 * kLinesPerFrame);
        for (int i = 0; i < 3; ++i)
            while (cycles_[i] < line_end) cycles_[i] += cpus[i]->step();
        sync_sound();
    }
}

// ---------------------------------------------------------------------------

Board::Board(romset::LoadedSet &set)
    : set_(&set),
      bus_a_(*this, kA),
      bus_b_(*this, kB),
      bus_c_(*this, kC),
      sound_bus_(*this),
      cpu_a_(bus_a_),
      cpu_b_(bus_b_),
      cpu_c_(bus_c_),
      sound_(sound_bus_),
      ym_(kSoundClock),
      frame_(static_cast<size_t>(Video::kWidth) * Video::kHeight, 0) {
    rom_a_ = set.region("cpua");
    rom_b_ = set.region("cpub");
    rom_c_ = set.region("cpuc");
    rom_sound_ = set.region("audiocpu");
    video_.decode(set.region("bg0"), set.region("bg1"), set.region("proms"));
    ym_.on_irq = [this](bool state) { ym_irq_ = state; };
    audio_.reserve(1200);
    reset();
}

Board::~Board() = default;

void Board::reset() {
    for (auto &v : vcu_) v.fill(0);
    shared_ac_.fill(0);
    shared_ab_.fill(0);
    ram_b_.fill(0);
    ram_c_.fill(0);
    ram_sound_.fill(0);
    bank_a_ = bank_b_ = 0;
    flip_ = false;
    ciu_.reset();
    ym_.reset();
    for (z80::Cpu *c : {&cpu_a_, &cpu_b_, &cpu_c_, &sound_}) {
        c->power_on();
        c->set_irq_line(false);
    }
    cycles_[0] = cycles_[1] = cycles_[2] = 0;
    sound_cycles_ = lines_ = 0;
    ym_phase_ = 0;
    ym_irq_ = false;
    nmi_line_ = false;
    sound_held_ = false;
    std::fill(frame_.begin(), frame_.end(), 0);
}

VideoInfo Board::video() const { return {Video::kWidth, Video::kHeight, 60.0, 4.0 / 3.0}; }

const std::vector<DipSetting> &Board::dip_settings() const {
    static const std::vector<DipSetting> kDips = {
        {"Cabinet", 0x0001, 0x0000, {{"Upright", 0x00}, {"Cocktail", 0x01}}},
        {"Flip Screen", 0x0002, 0x0002, {{"Off", 0x02}, {"On", 0x00}}},
        {"Service Mode", 0x0004, 0x0004, {{"Off", 0x04}, {"On", 0x00}}},
        {"Demo Sounds", 0x0008, 0x0008, {{"Off", 0x00}, {"On", 0x08}}},
        {"Coin A", 0x0030, 0x0030,
         {{"2 Coins/1 Credit", 0x10}, {"1 Coin/1 Credit", 0x30}, {"2 Coins/3 Credits", 0x00}, {"1 Coin/2 Credits", 0x20}}},
        {"Coin B", 0x00c0, 0x00c0,
         {{"2 Coins/1 Credit", 0x40}, {"1 Coin/1 Credit", 0xc0}, {"2 Coins/3 Credits", 0x00}, {"1 Coin/2 Credits", 0x80}}},
        {"Difficulty", 0x0300, 0x0300, {{"Easy", 0x200}, {"Medium", 0x300}, {"Hard", 0x100}, {"Hardest", 0x000}}},
        {"Bonus Life", 0x0c00, 0x0c00,
         {{"100k and every 150k", 0x800}, {"150k and every 200k", 0xc00}, {"150k", 0x400}, {"200k", 0x000}}},
        {"Lives", 0x3000, 0x3000, {{"2", 0x0000}, {"3", 0x3000}, {"4", 0x2000}, {"5", 0x1000}}},
        {"Unused (DSW B:7)", 0x4000, 0x4000, {{"Off", 0x4000}, {"On", 0x0000}}},
        // Works only with every other switch of DSW B on.
        {"Service Mode (buggy)", 0x8000, 0x8000, {{"Off", 0x8000}, {"On", 0x0000}}},
    };
    return kDips;
}

std::unique_ptr<Game> create(romset::LoadedSet &set, std::string &error) {
    for (const char *r : {"cpua", "cpub", "cpuc", "audiocpu", "bg0", "bg1", "proms"}) {
        if (set.region(r).empty()) {
            error = std::string("ROM region missing: ") + r;
            return nullptr;
        }
    }
    if (set.region("cpua").size() < 0x10000 || set.region("cpub").size() < 0x10000 ||
        set.region("cpuc").size() < 0x8000 || set.region("audiocpu").size() < 0x8000) {
        error = "ROM regions are smaller than the board's address space";
        return nullptr;
    }
    // The tile ROMs hold inverted data, gaps included.
    for (const char *r : {"bg0", "bg1"})
        for (u8 &byte : set.mutable_region(r)) byte = static_cast<u8>(~byte);
    return std::make_unique<Board>(set);
}

// ---------------------------------------------------------------------------
// Inspect
// ---------------------------------------------------------------------------

namespace {
// The tilemap columns' tiles in each VCU's RAM: from 0xa00 on, 128 bytes a
// 16-pixel column (two columns of 32 tiles), as far as the RAM goes.
constexpr u32 kColumnTiles = 0xa00;
constexpr int kStrips = (0x2000 - kColumnTiles) / 0x80;  // 44

int column_tile_offset(int col, int row) {
    if (col < 0 || col >= kStrips * 2 || row < 0 || row >= 32) return -1;
    return static_cast<int>(kColumnTiles) + (col / 2) * 0x80 + (col % 2) * 0x40 + row * 2;
}
}  // namespace

std::vector<GfxBank> Board::gfx_banks() const { return video_.banks(); }

std::vector<u32> Board::palette() const {
    return {video_.palette().begin(), video_.palette().end()};
}

PaletteSource Board::palette_source() const {
    PaletteSource s;
    s.kind = PaletteSource::Kind::Proms;
    s.region = "proms";
    s.green = 0x400;
    s.blue = 0x800;
    for (int i = 0; i < 16; ++i) s.levels[i] = Video::prom_level(static_cast<u8>(i));
    return s;
}

void Board::graphics_changed() { video_.decode(set_->region("bg0"), set_->region("bg1"), set_->region("proms")); }

std::vector<TileLayer> Board::tile_layers() const {
    // Colour bits 0-1 only: the object drawing a column ORs in the rest.
    return {{"VCU 0 tilemap columns", 0, kStrips * 2, 32, 4}, {"VCU 1 tilemap columns", 1, kStrips * 2, 32, 4}};
}

Cell Board::cell(int layer, int col, int row) const {
    const int at = column_tile_offset(col, row);
    if (layer < 0 || layer > 1 || at < 0) return {};
    const auto &ram = vcu_[layer];
    const u32 v = ram[static_cast<size_t>(at)] | (ram[static_cast<size_t>(at) + 1] << 8);
    return {v & 0x3fffu, v >> 14};
}

void Board::set_cell(int layer, int col, int row, const Cell &c) {
    const int at = column_tile_offset(col, row);
    if (layer < 0 || layer > 1 || at < 0) return;
    const u32 v = ((c.colour & 3) << 14) | (c.code & 0x3fff);
    vcu_[layer][static_cast<size_t>(at)] = static_cast<u8>(v);
    vcu_[layer][static_cast<size_t>(at) + 1] = static_cast<u8>(v >> 8);
}

std::vector<std::string> Board::layers() const { return {"VCU 0 tilemap", "VCU 0 sprites", "VCU 1 tilemap", "VCU 1 sprites"}; }

std::vector<SpriteInfo> Board::sprites() const {
    std::vector<SpriteInfo> out;
    for (int j = 0; j < 2; ++j) {
        const u8 *ram = vcu_[j].data();
        auto vram = [&](u32 offs) { return ram[(0x600 + offs) & 0x1fff]; };
        for (int i = 0; i < 0x600 / 4; ++i) {
            const u8 *obj = ram + i * 4;
            if (!(obj[0] | obj[1] | obj[2] | obj[3]) || (obj[1] & 0x80)) continue;  // empty, or a column
            SpriteInfo s;
            s.index = j * 0x180 + i;
            s.bank = j;
            s.w = s.h = 2;
            const u32 gfx_offs = (obj[1] & 0x7fu) << 3;
            s.x = (obj[2] | ((obj[3] & 0x40) << 2)) & 0xff;
            s.y = ((256 - 16 - obj[0]) & 0xff) - Video::kFirstLine;
            s.colour = (obj[3] & 0x0f) | (vram(gfx_offs + 1) >> 6);
            for (int r = 0; r < 2; ++r)
                for (int c = 0; c < 2; ++c) {
                    const u32 at = gfx_offs + static_cast<u32>(c * 4 + r * 2);
                    s.tiles.push_back(((vram(at + 1) << 8) | vram(at)) & 0x3fffu);
                }
            s.flip_x = s.flip_y = flip_;
            out.push_back(std::move(s));
        }
    }
    return out;
}

void Board::state(State &s) {
    s.tag(state_tag("EXZI"));
    cpu_a_.state(s);
    cpu_b_.state(s);
    cpu_c_.state(s);
    sound_.state(s);
    ciu_.state(s);
    ym_.state(s);
    s(vcu_);
    s(shared_ac_);
    s(shared_ab_);
    s(ram_b_);
    s(ram_c_);
    s(ram_sound_);
    s(bank_a_);
    s(bank_b_);
    s(flip_);
    s(cycles_);
    s(sound_cycles_);
    s(lines_);
    s(ym_phase_);
    s(ym_irq_);
    s(nmi_line_);
    s(sound_held_);
    in_.state(s);
    // The clocks in step, within two frames: else a frame would run for as
    // long as they are apart.
    if (s.loading() && s.ok()) {
        const s64 frame = kCpuClock / 60;
        bool in_step = lines_ >= 0 && lines_ < kMostLines && ym_phase_ < 64;
        const s64 line_end = in_step ? mul_div(lines_, kCpuClock, 60 * kLinesPerFrame) : 0;
        for (const s64 c : cycles_) in_step = in_step && c >= line_end - 2 * frame && c <= line_end + 2 * frame;
        if (in_step) {
            const s64 sound = clock_past(sound_cycles_, mul_div(cycles_[kB], kSoundClock, kCpuClock));
            in_step = sound >= -2 * frame && sound <= 2 * frame;
        }
        if (!in_step) s.fail();
    }
}

}  // namespace tad::exzisus
