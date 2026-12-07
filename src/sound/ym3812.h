// SPDX-License-Identifier: GPL-3.0-or-later
// Yamaha YM3812 (OPL2), using Aaron Giles' ymfm for the chip itself.
#pragma once

#include <functional>
#include <memory>

#include "common/state.h"
#include "common/types.h"

namespace tad::sound {

class Ym3812 {
public:
    explicit Ym3812(u32 clock);
    ~Ym3812();

    void reset();
    // offset 0: address (read: status), 1: data
    void write(unsigned offset, u8 data);
    u8 read(unsigned offset);

    // Advances the chip's timers by `clocks` input clocks. Output samples
    // come from generate(), one per 72 clocks.
    void advance(u32 clocks);
    s32 generate();

    static constexpr u32 kClocksPerSample = 72;
    u32 clock() const { return clock_; }

    // The chip's state (through ymfm's own save_restore) and its timers.
    void state(State &s);

    // Called when the IRQ output changes (timer 1/2 overflow).
    std::function<void(bool)> on_irq;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    u32 clock_;
};

}  // namespace tad::sound
