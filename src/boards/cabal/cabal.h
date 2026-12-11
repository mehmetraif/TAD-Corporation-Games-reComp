// SPDX-License-Identifier: GPL-3.0-or-later
// Cabal (TAD Corporation, 1988): 68000 main CPU, Z80 sound CPU behind a
// SEI80BU decryptor, Seibu Sound System link, YM2151 and two MSM5205s.
//
// The memory maps, video layout and timings follow MAME's cabal.cpp
// (BSD-3-Clause, Carlos A. Lozano) and the PCB notes in it; see NOTICE.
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
#include "cpu/z80/z80.h"
#include "machine/seibu/seibu_sound.h"
#include "romset/romset.h"
#include "sound/ym2151.h"

namespace tad::cabal {

// SetDef::variant
enum Variant : unsigned {
    kJoystick = 0,
    kTrackball = 1,  // two uPD4701 counters on the main CPU's input ports
};

extern const romset::SetDef kSetCabal, kSetCabala, kSetCabalukj, kSetCabaluk, kSetCabalus, kSetCabalus2;

// The tile graphics decoded to one byte per pixel, and the frame compositor:
// background (16x16 tiles), sprites, then the text layer (8x8 tiles).
class Video {
public:
    static constexpr int kWidth = 256;
    static constexpr int kHeight = 224;
    static constexpr int kFirstLine = 16;  // visible lines are 16..239

    void decode(std::span<const u8> chars, std::span<const u8> tiles, std::span<const u8> sprites);

    struct State {
        const u16 *text_vram;  // 32x32 tiles: cccccctt tttttttt
        const u16 *bg_vram;    // 16x16 tiles: cccctttt tttttttt
        const u16 *spriteram;  // 256 entries of 4 words
        const u16 *palette;    // 1024 entries, xBGR 4:4:4
        bool flip;
        u32 hidden = 0;        // the editor's hidden layers: bit 0 background, 1 sprites, 2 text
    };
    // Draws the visible picture: kWidth x kHeight XRGB8888 pixels.
    void render(const State &state, u32 *out) const;

    // The tile banks this video decodes, for the editors.
    std::vector<GfxBank> banks() const;
    // One tile of a bank (banks()) decoded again from its region, edited.
    bool decode_tile(int bank, u32 code, std::span<const u8> region);

private:
    std::vector<u8> chars_, tiles_, sprites_;
    u32 char_count_ = 0, tile_count_ = 0, sprite_count_ = 0;
};

class Board final : public Game, public Inspect {
public:
    explicit Board(romset::LoadedSet &set);
    ~Board() override;

    void reset() override;
    void run_frame(const Inputs &in) override;
    const u32 *frame() const override { return frame_.data(); }
    VideoInfo video() const override;
    const std::vector<s16> &audio() const override { return audio_; }
    int audio_rate() const override { return static_cast<int>(kSoundClock / 64); }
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
    bool uses_trackball() const override { return trackball_; }

    static constexpr u32 kMainClock = 10'000'000;   // 20 MHz / 2
    static constexpr u32 kSoundClock = 3'579'545;   // 14.31818 MHz / 4: Z80, YM2151
    static constexpr double kRefresh = 59.60;
    static constexpr int kLinesPerFrame = 256;
    static constexpr int kVblankLine = 240;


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
    struct SoundBus final : z80::Bus {
        Board &b;
        explicit SoundBus(Board &board) : b(board) {}
        u8 read(u16 a) override;
        u8 fetch_opcode(u16 a) override;
        void write(u16 a, u8 v) override;
        u8 irq_acknowledge() override { return b.link_.irq_acknowledge(); }
    };

    u16 input_word(u32 address);
    void flip_write(u8 data) { flip_ = (data & 0x20) != 0; }
    void trackball_reset(int which, u8 data);
    void sound_link_write(unsigned offset, u8 data);
    void sync_sound();
    void run_sound_until(s64 z80_cycle);
    u8 coin_port() const;

    std::span<const u8> main_rom_, sound_rom_;
    bool trackball_;

    MainBus main_bus_;
    SoundBus sound_bus_;
    m68k::Cpu main_;
    z80::Cpu sound_;
    seibu::SoundLink link_;
    seibu::Adpcm adpcm_[2];
    sound::Ym2151 ym_;
    Video video_;

    // SEI80BU-decrypted copies of the sound ROM's first 8 KiB.
    std::array<u8, 0x2000> sound_data_{}, sound_opcodes_{};

    std::array<u16, 0x8000> ram_{};       // 0x40000-0x4ffff (sprites at 0x43800)
    std::array<u16, 0x400> text_vram_{};  // 0x60000-0x607ff
    std::array<u16, 0x200> bg_vram_{};    // 0x80000-0x803ff
    std::array<u16, 0x400> palette_{};    // 0xe0000-0xe07ff
    std::array<u8, 0x800> sound_ram_{};   // Z80 0x2000-0x27ff
    bool flip_ = false;
    bool irq1_ = false;

    // Time: CPU cycles since reset, and scanlines started since reset.
    u64 main_base_ = 0;  // the 68000's cycle count at reset
    // The 68000's cycles since reset; during an instruction, those before it.
    s64 main_cycles() const { return static_cast<s64>(main_.total_cycles() - main_base_); }
    s64 sound_cycles_ = 0;
    s64 lines_ = 0;
    u32 ym_phase_ = 0;   // Z80 clocks towards the next YM2151 sample (64)
    u64 msm_phase_ = 0;  // towards the next MSM5205 VCK (375 kHz / 48)

    // Controls.
    u32 dips_ = 0xefff;
    Inputs in_{};
    u32 prev_coin_[2] = {};
    int coin_timer_[2] = {};
    u16 counter_x_[2] = {}, counter_y_[2] = {};
    bool counter_reset_[2] = {};

    u32 hidden_layers_ = 0;  // the editor's: bit n hides layer n
    std::unique_ptr<WriteTracer> trace_;  // while tracing writes
    std::vector<u32> frame_;
    std::vector<s16> audio_;
};

std::unique_ptr<Game> create(romset::LoadedSet &set, std::string &error);

}  // namespace tad::cabal
