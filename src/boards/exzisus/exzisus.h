// SPDX-License-Identifier: GPL-3.0-or-later
// Exzisus (Taito, 1987; also sold under licence by TAD Corporation): three
// Z80s for the game (A, B, C) sharing RAM, a Z80 for sound with a YM2151
// behind a PC060HA, and two TC0010VCU object/tile chips with a PROM palette.
//
// Memory maps, video and the sets follow MAME's exzisus.cpp (BSD-3-Clause,
// Yochizo, after Raine); clocks there are unconfirmed. See NOTICE.
#pragma once

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "boards/game.h"
#include "boards/inspect.h"
#include "cpu/z80/z80.h"
#include "machine/taito/pc060ha.h"
#include "romset/romset.h"
#include "sound/ym2151.h"

namespace tad::exzisus {

extern const romset::SetDef kSetExzisus, kSetExzisusa, kSetExzisust;

// Two TC0010VCUs. Each draws a list of objects from the first 0x600 bytes of
// its 8 KiB RAM: 16x16 sprites, or 16-pixel-wide columns of the screen's
// height (a scrolling tilemap), whose 8x8 tiles come from the rest of it.
class Video {
public:
    static constexpr int kWidth = 256;
    static constexpr int kHeight = 224;
    static constexpr int kFirstLine = 16;  // visible lines are 16..239

    void decode(std::span<const u8> gfx0, std::span<const u8> gfx1, std::span<const u8> proms);
    const std::array<u32, 1024> &palette() const { return palette_; }
    // A PROM's 4 bits as the level (0-255) its resistors give.
    static u8 prom_level(u8 bits);
    // Draws both chips' objects (chip 0 first) over pen 1023.
    // hidden: the editor's hidden layers, bit 2j VCU j's tilemap columns,
    // bit 2j+1 its sprites.
    void render(const std::array<u8, 0x2000> *vcu, bool flip, u32 hidden, u32 *out) const;

    // The tile banks this video decodes, for the editors.
    std::vector<GfxBank> banks() const;

private:
    std::vector<u8> gfx_[2];
    gfx::Layout layout_[2]{};  // depends on the size of the tile ROMs
    u32 count_[2] = {};
    std::array<u32, 1024> palette_{};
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
    void graphics_changed() override;
    std::vector<TileLayer> tile_layers() const override;
    Cell cell(int layer, int col, int row) const override;
    void set_cell(int layer, int col, int row, const Cell &cell) override;
    std::vector<SpriteInfo> sprites() const override;
    std::vector<std::string> layers() const override;
    void set_hidden_layers(u32 mask) override { hidden_layers_ = mask; }

    static constexpr u32 kCpuClock = 6'000'000;    // A, B, C (unconfirmed)
    static constexpr u32 kSoundClock = 4'000'000;  // sound Z80 and YM2151 (unconfirmed)
    static constexpr int kLinesPerFrame = 256;
    static constexpr int kVblankLine = 240;


protected:
    bool has_state() const override { return true; }
    void state(State &s) override;

private:
    const romset::LoadedSet *set_;  // the ROMs, for decoding edited graphics again
    enum Which { kA, kB, kC };

    struct CpuBus final : z80::Bus {
        Board &b;
        Which which;
        CpuBus(Board &board, Which w) : b(board), which(w) {}
        u8 read(u16 a) override;
        void write(u16 a, u8 v) override;
        u8 irq_acknowledge() override;
    };
    struct SoundBus final : z80::Bus {
        Board &b;
        explicit SoundBus(Board &board) : b(board) {}
        u8 read(u16 a) override;
        void write(u16 a, u8 v) override;
        u8 irq_acknowledge() override { return 0xff; }
    };

    u8 input(u16 a) const;
    void bank_write(Which which, u8 data);
    void sync_sound();
    void run_sound_until(s64 cycle);

    std::span<const u8> rom_a_, rom_b_, rom_c_, rom_sound_;
    CpuBus bus_a_, bus_b_, bus_c_;
    SoundBus sound_bus_;
    z80::Cpu cpu_a_, cpu_b_, cpu_c_, sound_;
    taito::Pc060ha ciu_;
    sound::Ym2151 ym_;
    Video video_;

    std::array<u8, 0x2000> vcu_[2]{};      // chip 0: CPU B's c000-dfff; chip 1: CPU A's c000-dfff, C's 8000-9fff
    std::array<u8, 0x1000> shared_ac_{};   // A e000-efff, C a000-afff
    std::array<u8, 0x800> shared_ab_{};    // A and B f800-ffff
    std::array<u8, 0x1000> ram_b_{}, ram_c_{}, ram_sound_{};
    u32 bank_a_ = 0, bank_b_ = 0;
    bool flip_ = false;

    s64 cycles_[3] = {};  // A, B, C since reset
    s64 sound_cycles_ = 0;
    s64 lines_ = 0;
    u32 ym_phase_ = 0;
    bool ym_irq_ = false;
    bool nmi_line_ = false;
    bool sound_held_ = false;  // in reset, by the CIU

    u32 dips_ = 0xfffe;  // DSW A low byte, DSW B high byte
    Inputs in_{};

    u32 hidden_layers_ = 0;  // the editor's: bit n hides layer n
    std::vector<u32> frame_;
    std::vector<s16> audio_;
};

std::unique_ptr<Game> create(romset::LoadedSet &set, std::string &error);

}  // namespace tad::exzisus
