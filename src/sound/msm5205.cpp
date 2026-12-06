// SPDX-License-Identifier: GPL-3.0-or-later
#include "sound/msm5205.h"

namespace tad::sound {

namespace {
// The OKI/Dialogic ADPCM step sizes and index adjustments.
constexpr int kSteps[49] = {16,  17,  19,  21,  23,  25,  28,  31,  34,  37,  41,  45,   50,   55,   60,   66,   73,
                            80,  88,  97,  107, 118, 130, 143, 157, 173, 190, 209, 230,  253,  279,  307,  337,  371,
                            408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552};
constexpr int kIndexShift[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
}  // namespace

void Msm5205::clock() {
    if (reset_line_) {
        signal_ = 0;
        step_ = 0;
        return;
    }
    const int ss = kSteps[step_];
    int diff = ss >> 3;
    if (data_ & 1) diff += ss >> 2;
    if (data_ & 2) diff += ss >> 1;
    if (data_ & 4) diff += ss;
    if (data_ & 8) diff = -diff;
    signal_ += diff;
    if (signal_ > 2047) signal_ = 2047;
    if (signal_ < -2048) signal_ = -2048;
    step_ += kIndexShift[data_ & 7];
    if (step_ > 48) step_ = 48;
    if (step_ < 0) step_ = 0;
}

}  // namespace tad::sound
