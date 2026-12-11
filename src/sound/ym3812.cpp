// SPDX-License-Identifier: GPL-3.0-or-later
#include "sound/ym3812.h"

#include <algorithm>

#include "ymfm_opl.h"

namespace tad::sound {

struct Ym3812::Impl : public ymfm::ymfm_interface {
    Ym3812 &owner;
    ymfm::ym3812 chip;
    s64 timer_left[2] = {-1, -1};  // clocks until each timer fires, -1 when stopped
    s64 busy_left = 0;
    std::vector<u8> fresh;  // the chip's state as made: its reset keeps its counters

    explicit Impl(Ym3812 &o) : owner(o), chip(*this) {}

    void ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks) override {
        if (tnum < 2) timer_left[tnum] = duration_in_clocks;
    }
    void ymfm_set_busy_end(uint32_t clocks) override { busy_left = clocks; }
    bool ymfm_is_busy() override { return busy_left > 0; }
    void ymfm_update_irq(bool asserted) override {
        if (owner.on_irq) owner.on_irq(asserted);
    }

    void advance(u32 clocks) {
        if (busy_left > 0) busy_left -= clocks;
        for (u32 t = 0; t < 2; ++t) {
            if (timer_left[t] < 0) continue;
            timer_left[t] -= clocks;
            if (timer_left[t] <= 0) {
                const s64 overshoot = -timer_left[t];
                timer_left[t] = -1;
                m_engine->engine_timer_expired(t);  // may restart the timer
                if (timer_left[t] > 0) timer_left[t] = std::max<s64>(1, timer_left[t] - overshoot);
            }
        }
    }
};

Ym3812::Ym3812(u32 clock) : impl_(std::make_unique<Impl>(*this)), clock_(clock) {
    impl_->chip.reset();
    ymfm::ymfm_saved_state saved(impl_->fresh, true);
    impl_->chip.save_restore(saved);
}
Ym3812::~Ym3812() = default;

void Ym3812::reset() {
    impl_->timer_left[0] = impl_->timer_left[1] = -1;
    impl_->busy_left = 0;
    impl_->chip.reset();
    // ... and its counters, so that a game played again from reset sounds
    // the same each time.
    ymfm::ymfm_saved_state saved(impl_->fresh, false);
    impl_->chip.save_restore(saved);
}

void Ym3812::write(unsigned offset, u8 data) { impl_->chip.write(offset & 1, data); }
u8 Ym3812::read(unsigned offset) { return impl_->chip.read(offset & 1); }
void Ym3812::advance(u32 clocks) { impl_->advance(clocks); }

s32 Ym3812::generate() {
    ymfm::ym3812::output_data out;
    impl_->chip.generate(&out);
    return out.data[0];
}

void Ym3812::state(State &s) {
    s.tag(state_tag("3812"));
    std::vector<u8> chip;
    if (s.saving()) {
        ymfm::ymfm_saved_state saved(chip, true);
        impl_->chip.save_restore(saved);
    }
    s.blob(chip);
    if (s.loading() && s.ok()) {
        ymfm::ymfm_saved_state saved(chip, false);
        impl_->chip.save_restore(saved);
    }
    s(impl_->timer_left);
    s(impl_->busy_left);
}

}  // namespace tad::sound
