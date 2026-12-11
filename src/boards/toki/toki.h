// SPDX-License-Identifier: GPL-3.0-or-later
// Toki / JuJu Densetsu (TAD Corporation, 1989): 68000 main CPU, Seibu Sound
// System (Z80 behind a SEI80BU, YM3812, OKI MSM6295), three tile layers and
// buffered sprites.
//
// Memory maps, video layout and timings follow MAME's toki.cpp (BSD-3-Clause,
// Jarek Parchanski) and the PCB notes in it; see NOTICE.
#pragma once

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "boards/game.h"
#include "boards/inspect.h"
#include "boards/write_tracer.h"
#include "cpu/m68k/m68k.h"
#include "machine/seibu/seibu_opl_sound.h"
#include "romset/romset.h"

namespace tad::toki {

extern const romset::SetDef kSetToki, kSetTokiu, kSetTokip, kSetTokia, kSetTokiua, kSetJuju;

// The three tile layers and the sprites, drawn a scanline at a time so that
// scroll changes mid-frame land where the hardware shows them.
class Video {
public:
    static constexpr int kWidth = 256;
    static constexpr int kHeight = 224;
    static constexpr int kFirstLine = 16;  // visible lines are 16..239

    void decode(std::span<const u8> chars, std::span<const u8> sprites, std::span<const u8> bg,
                std::span<const u8> fg);

    struct State {
        const u16 *text_vram;  // 32x32 8x8 tiles: cccctttt tttttttt
        const u16 *bg_vram;    // 32x32 16x16 tiles (background layer)
        const u16 *fg_vram;    // 32x32 16x16 tiles (foreground layer)
        const u16 *sprites;    // the buffered sprite list: 256 entries of 4 words
        const u16 *scroll;     // the 0x30 scroll/control words
        u32 hidden = 0;        // the editor's hidden layers: bit 0 background, 1 foreground, 2 sprites, 3 text
    };
    static constexpr u16 kBlack = 0xffff;  // a pen drawn black (where hidden layers leave nothing)
    // Draws screen line `y` (16..239) as palette indexes into `line` (kWidth).
    void draw_line(const State &state, int y, u16 *line) const;

    // The tile banks this video decodes, for the editors.
    std::vector<GfxBank> banks() const;
    // One tile of a bank (banks()) decoded again from its region, edited.
    bool decode_tile(int bank, u32 code, std::span<const u8> region);

private:
    gfx::Layout char_layout_{};  // depends on the size of the character ROMs
    std::vector<u8> chars_, sprites_, bg_, fg_;
    u32 char_count_ = 0, sprite_count_ = 0, bg_count_ = 0, fg_count_ = 0;
};

class Board final : public Game, public Inspect {
public:
    explicit Board(romset::LoadedSet &set);
    ~Board() override;

    void reset() override;
    void run_frame(const Inputs &in) override;
    const u32 *frame() const override { return frame_.data(); }
    VideoInfo video() const override;
    const std::vector<s16> &audio() const override { return sound_.audio(); }
    int audio_rate() const override { return sound_.sample_rate(); }
    const std::vector<DipSetting> &dip_settings() const override;
    u32 dips() const override { return dips_; }
    void set_dips(u32 value) override { dips_ = value & 0xffff; }

    // Inspect: the editors' view of the board.
    Inspect *inspect() override { return this; }
    std::vector<GfxBank> gfx_banks() const override;
    std::vector<u32> palette() const override;
    PaletteSource palette_source() const override;
    std::vector<u16> palette_words() const override { return {palette_.begin(), palette_.end()}; }
    void graphics_changed() override;
    void bytes_changed() override;
    bool tile_changed(int bank, u32 code) override;
    std::vector<TileLayer> tile_layers() const override;
    Cell cell(int layer, int col, int row) const override;
    void set_cell(int layer, int col, int row, const Cell &cell) override;
    u32 cell_address(int layer, int col, int row) const override;
    u16 map_word(int layer, const Cell &cell) const override;
    void trace_writes(u32 from, u32 to, WriteTrace fn) override;
    std::vector<SpriteInfo> sprites() const override;
    std::vector<std::string> layers() const override;
    void set_hidden_layers(u32 mask) override { hidden_layers_ = mask; }

    static constexpr u32 kMainClock = 10'000'000;   // 20 MHz / 2
    static constexpr u32 kSoundClock = 3'579'545;   // 14.31818 MHz / 4: Z80, YM3812
    static constexpr u32 kOkiClock = 1'000'000;     // 12 MHz / 12
    // 6 MHz pixel clock, 390 x 258 total: 59.63 Hz, 650 CPU cycles a line.
    static constexpr int kLinesPerFrame = 258;
    static constexpr int kVblankLine = 240;
    static constexpr u32 kCyclesPerLine = 650;


protected:
    bool has_state() const override { return true; }
    void state(State &s) override;

private:
    const romset::LoadedSet *set_;  // the ROMs, for decoding edited graphics again
    struct MainBus final : m68k::Bus {
        Board &b;
        explicit MainBus(Board &board) : b(board) {}
        u8 read8(u32 a) override;
        u16 read16(u32 a) override;
        u16 fetch16(u32 a) override;
        void write8(u32 a, u8 v) override;
        void write16(u32 a, u16 v) override;
        int irq_acknowledge(int level) override;
        u16 word(u32 a);
    };

    u16 *ram_word(u32 a);  // the RAM-backed word at `a`, or nullptr
    u16 input_word(u32 a) const;
    void sync_sound() { sound_.sync(main_cycles(), kMainClock); }

    std::span<const u8> main_rom_;
    MainBus main_bus_;
    m68k::Cpu main_;
    seibu::OplSound sound_;
    Video video_;

    std::array<u16, 0x6c00> ram_{};         // 060000-06d7ff
    std::array<u16, 0x400> spriteram_{};    // 06d800-06dfff
    std::array<u16, 0x400> sprite_buffer_{};
    std::array<u16, 0x400> palette_{};      // 06e000-06e7ff
    std::array<u16, 0x400> bg_vram_{};      // 06e800-06efff
    std::array<u16, 0x400> fg_vram_{};      // 06f000-06f7ff
    std::array<u16, 0x400> text_vram_{};    // 06f800-06ffff
    std::array<u16, 0x30> scroll_{};        // 0a0000-0a005f

    u64 main_base_ = 0;  // the 68000's cycle count at reset
    // The 68000's cycles since reset; during an instruction, those before it.
    s64 main_cycles() const { return static_cast<s64>(main_.total_cycles() - main_base_); }
    s64 lines_ = 0;

    u32 dips_ = 0xffdf;
    Inputs in_{};

    std::vector<u16> pens_;  // the frame being drawn, as palette indexes
    u32 hidden_layers_ = 0;  // the editor's: bit n hides layer n
    std::unique_ptr<WriteTracer> trace_;  // while tracing writes
    std::vector<u32> frame_;
};

std::unique_ptr<Game> create(romset::LoadedSet &set, std::string &error);

}  // namespace tad::toki
