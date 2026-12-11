// SPDX-License-Identifier: GPL-3.0-or-later
// OKI MSM6295: four ADPCM voices playing samples from an 18-bit ROM space.
// Command protocol and volume table as in MAME's okim6295.cpp (BSD-3-Clause,
// Mirko Buffoni and Aaron Giles); see NOTICE.
#pragma once

#include <span>

#include "common/state.h"
#include "common/types.h"

namespace tad::sound {

class OkiM6295 {
public:
    // pin7_high: the sample rate is clock / 132 (else clock / 165).
    OkiM6295(u32 clock, bool pin7_high) : clock_(clock), divisor_(pin7_high ? 132 : 165) {}

    void set_rom(std::span<const u8> rom) { rom_ = rom; }
    void reset();

    u8 read() const;          // bits 0-3: voice playing; 4-7 read high
    void write(u8 command);

    // One output sample at clock / divisor, 16-bit range (four voices summed).
    s32 generate();

    u32 clock() const { return clock_; }
    u32 divisor() const { return divisor_; }

    void state(State &s) {
        s.tag(state_tag("6295"));
        s(command_);
        for (Voice &v : voices_) {
            s(v.playing), s(v.base), s(v.sample), s(v.count);
            s(v.volume), s(v.signal), s(v.step);
            s.range(v.step, 0, 48);
        }
    }

private:
    struct Voice {
        bool playing = false;
        u32 base = 0;
        u32 sample = 0;
        u32 count = 0;
        int volume = 0;  // out of 32
        int signal = 0;
        int step = 0;
    };

    u8 rom_byte(u32 address) const { return address < rom_.size() ? rom_[address] : 0; }

    std::span<const u8> rom_;
    u32 clock_;
    u32 divisor_;
    int command_ = -1;
    Voice voices_[4];
};

}  // namespace tad::sound
