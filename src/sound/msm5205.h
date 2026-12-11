// SPDX-License-Identifier: GPL-3.0-or-later
// OKI MSM5205 ADPCM decoder (4-bit samples, 12-bit output).
#pragma once

#include "common/state.h"
#include "common/types.h"

namespace tad::sound {

class Msm5205 {
public:
    void reset() {
        signal_ = 0;
        step_ = 0;
        reset_line_ = true;
        data_ = 0;
    }
    void set_reset(bool asserted) { reset_line_ = asserted; }
    void write_data(u8 nibble) { data_ = nibble & 15; }

    // One VCK period: decodes the latched nibble (or holds silence in reset).
    void clock();

    // Current output, 12-bit signed range scaled to 16 bits.
    s32 output() const { return signal_ * 16; }

    void state(State &s) {
        s(signal_);
        s(step_);
        s.range(step_, 0, 48);
        s(reset_line_);
        s(data_);
    }

private:
    int signal_ = 0;
    int step_ = 0;
    bool reset_line_ = true;
    u8 data_ = 0;
};

}  // namespace tad::sound
