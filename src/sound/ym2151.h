// SPDX-License-Identifier: GPL-3.0-or-later
// Yamaha YM2151 (OPM), using Aaron Giles' ymfm for the chip itself.
#pragma once

#include <functional>
#include <memory>

#include "common/state.h"
#include "common/types.h"

namespace tad::sound {

class Ym2151 {
public:
    explicit Ym2151(u32 clock);
    ~Ym2151();

    void reset();
    // offset 0: address, 1: data
    void write(unsigned offset, u8 data);
    u8 read(unsigned offset);

    // Advances the chip by `clocks` input clocks: runs its timers. Output
    // samples are produced by generate(), one per 64 clocks.
    void advance(u32 clocks);
    // One output sample (left, right) at clock / 64.
    void generate(s32 &left, s32 &right);

    u32 sample_rate() const { return clock_ / 64; }
    u32 clock() const { return clock_; }

    // The chip's state (through ymfm's own save_restore) and its timers.
    void state(State &s);

    // Called when the IRQ output changes (timer A/B overflow).
    std::function<void(bool)> on_irq;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    u32 clock_;
};

}  // namespace tad::sound
