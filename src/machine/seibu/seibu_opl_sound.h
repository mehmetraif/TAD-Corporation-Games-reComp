// SPDX-License-Identifier: GPL-3.0-or-later
// The Seibu Sound System as fitted to Toki and Blood Bros.: a Z80 with 8 KiB
// of program ROM (behind a SEI80BU on Toki), a banked 32 KiB window at
// 8000-ffff, the YM3931 link to the main CPU, a YM3812 and an OKI MSM6295.
// The Z80 map is seibu_sound_map from MAME's seibusound.cpp (BSD-3-Clause,
// Bryan McPhail and R. Belmont); see NOTICE.
#pragma once

#include <array>
#include <span>
#include <vector>

#include "common/types.h"
#include "cpu/z80/z80.h"
#include "machine/seibu/seibu_sound.h"
#include "sound/okim6295.h"
#include "sound/ym3812.h"

namespace tad::seibu {

class OplSound {
public:
    struct Config {
        u32 z80_clock;   // also the YM3812's clock on both boards
        u32 oki_clock;
        bool oki_pin7_high;
        bool encrypted;  // SEI80BU on the Z80's 0000-1fff
    };

    // `rom`: the Z80's region (code at 0, the banked data from 0x10000 in
    // 32 KiB pages; with no data past 64 KiB, 8000-ffff is the region's own).
    OplSound(const Config &config, std::span<const u8> rom, std::span<const u8> oki_rom);

    void reset();

    // Main CPU side of the link (byte offsets 0..6). Call sync first.
    u8 main_read(unsigned offset) const { return link_.main_read(offset); }
    void main_write(unsigned offset, u8 data) { link_.main_write(offset, data); }

    // Runs the Z80 (and the chips) up to `z80_cycle` Z80 clocks since reset.
    void run_until(s64 z80_cycle);
    // Runs the Z80 to the time of `main_cycles` of a CPU clocked at `main_clock`.
    void sync(s64 main_cycles, u32 main_clock) { run_until(z80_cycle_at(main_cycles, main_clock)); }
    // Whether its clock is within a second of that time: a restored state's
    // that isn't would have it run that long in one frame.
    bool in_step(s64 main_cycles, u32 main_clock) const {
        const s64 d = clock_past(cycles_, z80_cycle_at(main_cycles, main_clock));
        return d >= -static_cast<s64>(config_.z80_clock) && d <= static_cast<s64>(config_.z80_clock);
    }

    // Once a frame: the coin inputs (bit 0: coin 1, bit 1: coin 2), each
    // press seen by the Z80 as a 4-frame pulse.
    void set_coins(unsigned coins);

    // Samples produced since the last clear, at sample_rate().
    void clear_audio() { audio_.clear(); }
    const std::vector<s16> &audio() const { return audio_; }
    int sample_rate() const { return static_cast<int>(config_.z80_clock / sound::Ym3812::kClocksPerSample); }

    // Its state: the Z80, the link, the chips, RAM, the ROM bank, timing.
    void state(State &s);

private:
    struct Bus final : z80::Bus {
        OplSound &s;
        explicit Bus(OplSound &sound) : s(sound) {}
        u8 read(u16 a) override;
        u8 fetch_opcode(u16 a) override;
        void write(u16 a, u8 v) override;
        u8 irq_acknowledge() override { return s.link_.irq_acknowledge(); }
    };

    u8 coin_port() const;

    Config config_;
    std::span<const u8> rom_;
    Bus bus_;
    z80::Cpu cpu_;
    SoundLink link_;
    sound::Ym3812 ym_;
    sound::OkiM6295 oki_;

    std::array<u8, 0x2000> data_{}, opcodes_{};  // 0000-1fff as read and as fetched
    std::array<u8, 0x800> ram_{};
    std::vector<std::span<const u8>> banks_;      // 32 KiB pages for 8000-ffff
    std::span<const u8> bank_;

    s64 z80_cycle_at(s64 main_cycles, u32 main_clock) const {
        return static_cast<s64>(static_cast<double>(main_cycles) * config_.z80_clock / main_clock);
    }
    s64 cycles_ = 0;
    u32 ym_phase_ = 0;   // Z80 clocks towards the next YM3812 sample (72)
    u64 oki_phase_ = 0;  // towards the next OKI sample
    s32 oki_out_ = 0;

    unsigned prev_coins_ = 0;
    int coin_timer_[2] = {};

    std::vector<s16> audio_;
};

}  // namespace tad::seibu
