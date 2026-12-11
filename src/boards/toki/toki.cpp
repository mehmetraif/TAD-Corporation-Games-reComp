// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/toki/toki.h"

#include <algorithm>

#include "cpu/m68k/m68k_native.h"
#include "video/gfx.h"

namespace tad::toki {

// ---------------------------------------------------------------------------
// Main CPU (68000) memory map
//   000000-05ffff  program ROM
//   060000-06d7ff  work RAM
//   06d800-06dfff  sprite RAM (copied to the sprite buffer at vblank)
//   06e000-06e7ff  palette RAM
//   06e800-06efff  background layer RAM
//   06f000-06f7ff  foreground layer RAM
//   06f800-06ffff  text layer RAM
//   080000-08000d  Seibu sound link (low byte)
//   0a0000-0a005f  scroll / layer control (write only)
//   0c0000 DIP switches, 0c0002 joysticks, 0c0004 start / service
// ---------------------------------------------------------------------------

u16 *Board::ram_word(u32 a) {
    if (a >= 0x60000 && a < 0x6d800) return &ram_[(a - 0x60000) >> 1];
    if (a >= 0x6d800 && a < 0x6e000) return &spriteram_[(a - 0x6d800) >> 1];
    if (a >= 0x6e000 && a < 0x6e800) return &palette_[(a - 0x6e000) >> 1];
    if (a >= 0x6e800 && a < 0x6f000) return &bg_vram_[(a - 0x6e800) >> 1];
    if (a >= 0x6f000 && a < 0x6f800) return &fg_vram_[(a - 0x6f000) >> 1];
    if (a >= 0x6f800 && a < 0x70000) return &text_vram_[(a - 0x6f800) >> 1];
    return nullptr;
}

u16 Board::MainBus::word(u32 a) {
    a &= 0xfffffe;
    if (a < 0x60000) return static_cast<u16>((b.main_rom_[a] << 8) | b.main_rom_[a + 1]);
    if (u16 *w = b.ram_word(a)) return *w;
    if (a >= 0x80000 && a < 0x8000e) {
        b.sync_sound();
        return b.sound_.main_read((a - 0x80000) >> 1);
    }
    if (a >= 0xc0000 && a < 0xc0006) return b.input_word(a);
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
    if (u16 *w = b.ram_word(a)) {
        *w = v;
    } else if (a >= 0x80000 && a < 0x8000e) {
        b.sync_sound();
        b.sound_.main_write((a - 0x80000) >> 1, static_cast<u8>(v));
    } else if (a >= 0xa0000 && a < 0xa0060) {
        b.scroll_[(a - 0xa0000) >> 1] = v;
    }
}

void Board::MainBus::write8(u32 a, u8 v) {
    a &= 0xffffff;
    if (b.trace_) b.trace_->write(a, 1, v);
    const bool low = a & 1;
    const u32 even = a & ~1u;
    auto merge = [&](u16 &w) { w = low ? static_cast<u16>((w & 0xff00) | v) : static_cast<u16>((w & 0x00ff) | (v << 8)); };
    if (u16 *w = b.ram_word(even)) {
        merge(*w);
    } else if (even >= 0x80000 && even < 0x8000e) {
        if (low) {  // the link sits on the low byte lane only
            b.sync_sound();
            b.sound_.main_write((even - 0x80000) >> 1, v);
        }
    } else if (even >= 0xa0000 && even < 0xa0060) {
        merge(b.scroll_[(even - 0xa0000) >> 1]);
    }
}

int Board::MainBus::irq_acknowledge(int level) {
    // The vblank interrupt is held until the CPU takes it.
    if (level == 1) b.main_.set_irq_level(0);
    return -1;  // autovector
}

u16 Board::input_word(u32 a) const {
    const u32 p1 = in_.player[0], p2 = in_.player[1];
    switch (a) {
    case 0xc0000: return static_cast<u16>(dips_);
    case 0xc0002: {
        u16 v = 0xffff;
        auto joy = [&](u32 p, int shift) {
            if (p & kUp) v &= static_cast<u16>(~(0x01 << shift));
            if (p & kDown) v &= static_cast<u16>(~(0x02 << shift));
            if (p & kLeft) v &= static_cast<u16>(~(0x04 << shift));
            if (p & kRight) v &= static_cast<u16>(~(0x08 << shift));
            if (p & kButton1) v &= static_cast<u16>(~(0x10 << shift));
            if (p & kButton2) v &= static_cast<u16>(~(0x20 << shift));
        };
        joy(p1, 0);
        joy(p2, 8);
        return v;
    }
    case 0xc0004: {
        u16 v = 0xffff;
        if (in_.service) v &= ~0x04;
        if (p1 & kStart) v &= ~0x08;
        if (p2 & kStart) v &= ~0x10;
        return v;
    }
    default: return 0xffff;
    }
}

// ---------------------------------------------------------------------------
// Scheduling: the 68000 runs a scanline at a time and each visible line is
// drawn when it ends, so scroll writes during the frame split the picture as
// on the board. The sound Z80 follows behind (see seibu::OplSound).
// ---------------------------------------------------------------------------

void Board::run_frame(const Inputs &in) {
    in_ = in;
    sound_.clear_audio();
    sound_.set_coins(((in.player[0] & kCoin) ? 1u : 0u) | ((in.player[1] & kCoin) ? 2u : 0u));

    const Video::State state = {text_vram_.data(), bg_vram_.data(), fg_vram_.data(), sprite_buffer_.data(),
                                scroll_.data(), hidden_layers_};
    for (int line = 0; line < kLinesPerFrame; ++line) {
        if (line == kVblankLine) {
            sprite_buffer_ = spriteram_;
            if (drawing()) {
                std::array<u32, 1024> rgb;
                for (int i = 0; i < 1024; ++i) rgb[i] = gfx::xbgr444(palette_[i]);
                for (size_t i = 0; i < pens_.size(); ++i)
                    frame_[i] = pens_[i] == Video::kBlack ? 0xff000000u : rgb[pens_[i] & 1023];
            }
            main_.set_irq_level(1);
        }
        ++lines_;
        const s64 line_end = lines_ * kCyclesPerLine;
        if (main_cycles() < line_end) main_.run(line_end - main_cycles());
        sync_sound();
        if (drawing() && line >= Video::kFirstLine && line < Video::kFirstLine + Video::kHeight)
            video_.draw_line(state, line, &pens_[static_cast<size_t>(line - Video::kFirstLine) * Video::kWidth]);
    }
}

// ---------------------------------------------------------------------------

namespace {

constexpr seibu::OplSound::Config kSoundConfig = {Board::kSoundClock, Board::kOkiClock, true, true};

}  // namespace

Board::Board(romset::LoadedSet &set)
    : set_(&set),
      main_bus_(*this),
      main_(main_bus_),
      sound_(kSoundConfig, set.region("audiocpu"), set.region("oki")),
      pens_(static_cast<size_t>(Video::kWidth) * Video::kHeight, 0),
      frame_(static_cast<size_t>(Video::kWidth) * Video::kHeight, 0) {
    main_rom_ = set.region("maincpu");
    main_.attach(m68k::find_program(main_rom_));
    video_.decode(set.region("chars"), set.region("sprites"), set.region("bgtiles"), set.region("fgtiles"));
    reset();
}

Board::~Board() = default;

void Board::reset() {
    ram_.fill(0);
    spriteram_.fill(0);
    sprite_buffer_.fill(0);
    palette_.fill(0);
    bg_vram_.fill(0);
    fg_vram_.fill(0);
    text_vram_.fill(0);
    scroll_.fill(0);
    sound_.reset();
    main_.reset();
    main_.set_irq_level(0);
    main_base_ = main_.total_cycles();
    lines_ = 0;
    std::fill(pens_.begin(), pens_.end(), 0);
    std::fill(frame_.begin(), frame_.end(), 0);
}

VideoInfo Board::video() const {
    // 6 MHz / (390 x 258)
    return {Video::kWidth, Video::kHeight, 6'000'000.0 / (390.0 * 258.0), 4.0 / 3.0};
}

const std::vector<DipSetting> &Board::dip_settings() const {
    static const std::vector<DipSetting> kDips = {
        {"Coinage", 0x001f, 0x001f,
         {{"6 Coins/1 Credit", 0x15}, {"5 Coins/1 Credit", 0x17}, {"4 Coins/1 Credit", 0x19},
          {"3 Coins/1 Credit", 0x1b}, {"8 Coins/3 Credits", 0x03}, {"2 Coins/1 Credit", 0x1d},
          {"5 Coins/3 Credits", 0x05}, {"3 Coins/2 Credits", 0x07}, {"1 Coin/1 Credit", 0x1f},
          {"2 Coins/3 Credits", 0x09}, {"1 Coin/2 Credits", 0x13}, {"1 Coin/3 Credits", 0x11},
          {"1 Coin/4 Credits", 0x0f}, {"1 Coin/5 Credits", 0x0d}, {"1 Coin/6 Credits", 0x0b},
          {"A 1/1 B 1/2", 0x1e}, {"A 2/1 B 1/3", 0x14}, {"A 3/1 B 1/5", 0x0a}, {"A 5/1 B 1/6", 0x00},
          {"Free Play", 0x01}}},
        {"Joysticks", 0x0020, 0x0000, {{"1", 0x20}, {"2", 0x00}}},
        {"Cabinet", 0x0040, 0x0040, {{"Upright", 0x40}, {"Cocktail", 0x00}}},
        {"Flip Screen", 0x0080, 0x0080, {{"Off", 0x80}, {"On", 0x00}}},
        {"Lives", 0x0300, 0x0300, {{"2", 0x200}, {"3", 0x300}, {"5", 0x100}, {"Infinite (Cheat)", 0x000}}},
        {"Bonus Life", 0x0c00, 0x0c00,
         {{"50000 150000", 0x800}, {"70000 140000 210000", 0x000}, {"70000", 0xc00}, {"100000 200000", 0x400}}},
        {"Difficulty", 0x3000, 0x3000, {{"Easy", 0x2000}, {"Medium", 0x3000}, {"Hard", 0x1000}, {"Hardest", 0x0000}}},
        {"Allow Continue", 0x4000, 0x4000, {{"No", 0x0000}, {"Yes", 0x4000}}},
        {"Demo Sounds", 0x8000, 0x8000, {{"Off", 0x0000}, {"On", 0x8000}}},
    };
    return kDips;
}

namespace {

// The sample ROM's address lines 13 and 15 are swapped on the board.
void descramble_oki(std::vector<u8> &rom) {
    const std::vector<u8> src = rom;
    const size_t n = std::min<size_t>(rom.size(), 0x20000);
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i & ~size_t{0xe000}) | ((i >> 2) & 0x2000) | (i & 0x4000) | ((i << 2) & 0x8000);
        rom[i] = src[j];
    }
}

}  // namespace

std::unique_ptr<Game> create(romset::LoadedSet &set, std::string &error) {
    for (const char *r : {"maincpu", "audiocpu", "chars", "sprites", "bgtiles", "fgtiles", "oki"}) {
        if (set.region(r).empty()) {
            error = std::string("ROM region missing: ") + r;
            return nullptr;
        }
    }
    if (set.region("maincpu").size() < 0x60000 || set.region("audiocpu").size() < 0x10000) {
        error = "ROM regions are smaller than the board's address space";
        return nullptr;
    }
    descramble_oki(set.mutable_region("oki"));
    return std::make_unique<Board>(set);
}

// ---------------------------------------------------------------------------
// Inspect
// ---------------------------------------------------------------------------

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
    s.address = 0x6e000;
    return s;
}

bool Board::tile_changed(int bank, u32 code) {
    const std::vector<GfxBank> banks = video_.banks();
    return bank >= 0 && static_cast<size_t>(bank) < banks.size() &&
           video_.decode_tile(bank, code, set_->region(banks[static_cast<size_t>(bank)].region));
}

void Board::graphics_changed() {
    video_.decode(set_->region("chars"), set_->region("sprites"), set_->region("bgtiles"), set_->region("fgtiles"));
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
    trace_->rom_end = 0x60000;
    trace_->from = from;
    trace_->to = to;
    trace_->fn = std::move(fn);
    main_.attach(nullptr);  // native code has its immediates in the code
}

std::vector<TileLayer> Board::tile_layers() const {
    return {{"Background", 2, 32, 32, 16}, {"Foreground", 3, 32, 32, 16}, {"Text", 1, 32, 32, 16}};
}

namespace {
// A cell's word in its layer's video RAM (32 x 32 words), or -1.
int cell_index(int layer, int col, int row) {
    if (layer < 0 || layer > 2 || col < 0 || col >= 32 || row < 0 || row >= 32) return -1;
    return row * 32 + col;
}
}  // namespace

Cell Board::cell(int layer, int col, int row) const {
    const int at = cell_index(layer, col, row);
    if (at < 0) return {};
    const auto &vram = layer == 0 ? bg_vram_ : layer == 1 ? fg_vram_ : text_vram_;
    const u16 v = vram[static_cast<size_t>(at)];
    return {v & 0xfffu, static_cast<u32>(v >> 12)};
}

void Board::set_cell(int layer, int col, int row, const Cell &c) {
    const int at = cell_index(layer, col, row);
    if (at < 0) return;
    auto &vram = layer == 0 ? bg_vram_ : layer == 1 ? fg_vram_ : text_vram_;
    vram[static_cast<size_t>(at)] = map_word(layer, c);
}

u32 Board::cell_address(int layer, int col, int row) const {
    const int at = cell_index(layer, col, row);
    if (at < 0) return 0;
    const u32 base = layer == 0 ? 0x6e800 : layer == 1 ? 0x6f000 : 0x6f800;
    return base + static_cast<u32>(at) * 2;
}

u16 Board::map_word(int, const Cell &c) const { return static_cast<u16>(((c.colour & 15) << 12) | (c.code & 0xfff)); }

std::vector<std::string> Board::layers() const { return {"Background", "Foreground", "Sprites", "Text"}; }

std::vector<SpriteInfo> Board::sprites() const {
    std::vector<SpriteInfo> out;
    for (int i = 0; i < 256; ++i) {
        const u16 *w = &sprite_buffer_[static_cast<size_t>(i) * 4];
        if (w[2] == 0xf000 || w[0] == 0xffff) continue;
        SpriteInfo s;
        s.index = i;
        s.bank = 0;
        s.colour = w[1] >> 12;
        s.x = (w[2] + (w[0] & 0xf0)) & 0x1ff;
        if (s.x > 256) s.x -= 512;
        int top = (w[3] + ((w[0] & 0xf) << 4)) & 0x1ff;
        if (top > 256) top -= 512;
        s.y = top - Video::kFirstLine;
        s.flip_x = w[0] & 0x100;
        s.tiles = {(w[1] & 0xfffu) + ((w[2] & 0x8000u) >> 3)};
        out.push_back(std::move(s));
    }
    return out;
}

void Board::state(State &s) {
    s.tag(state_tag("TOKI"));
    main_.state(s);
    sound_.state(s);
    s(ram_);
    s(spriteram_);
    s(sprite_buffer_);
    s(palette_);
    s(bg_vram_);
    s(fg_vram_);
    s(text_vram_);
    s(scroll_);
    s(main_base_);
    s(lines_);
    in_.state(s);
    // The clocks in step, within two frames: else a frame would run for as
    // long as they are apart.
    if (s.loading() && s.ok()) {
        const s64 frame = static_cast<s64>(kCyclesPerLine) * kLinesPerFrame;
        const bool lines = lines_ >= 0 && lines_ < kMostLines;
        const s64 ahead = lines ? clock_past(main_cycles(), lines_ * static_cast<s64>(kCyclesPerLine)) : 0;
        if (!lines || ahead < -2 * frame || ahead > 2 * frame || !sound_.in_step(main_cycles(), kMainClock)) s.fail();
    }
}

}  // namespace tad::toki
