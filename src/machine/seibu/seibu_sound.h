// SPDX-License-Identifier: GPL-3.0-or-later
// Seibu Sound System: the YM3931 ("SEI0100BU") that links the main CPU to the
// sound Z80 (command latches, the RST 10h/18h interrupt vectors) and its ADPCM
// sample player feeding an MSM5205. Behaviour follows MAME's seibusound.cpp
// (BSD-3-Clause, Bryan McPhail and R. Belmont); see NOTICE.
#pragma once

#include <span>
#include <vector>

#include "common/state.h"
#include "common/types.h"
#include "sound/msm5205.h"

namespace tad::seibu {

class SoundLink {
public:
    void reset();

    // Main CPU side: byte offsets 0..6 of the link's window.
    u8 main_read(unsigned offset) const;
    void main_write(unsigned offset, u8 data);

    // Sound CPU side.
    u8 soundlatch(unsigned i) const { return main2sub_[i & 1]; }
    u8 main_data_pending() const { return sub2main_pending_ ? 1 : 0; }
    void main_data_write(unsigned i, u8 data) { sub2main_[i & 1] = data; }
    void pending_write() {
        main2sub_pending_ = false;
        sub2main_pending_ = true;
    }
    void irq_clear() { rst18_service_ = false; }
    void rst10_ack() { rst10_service_ = false; }
    void rst18_ack() { rst18_service_ = false; }
    void fm_irq(bool state) { rst10_irq_ = state; }

    // The Z80's INT line, and the RST opcode put on the bus when it is taken.
    bool irq_line() const { return (rst10_irq_ && !rst10_service_) || (rst18_irq_ && !rst18_service_); }
    u8 irq_acknowledge();

    void state(State &s) {
        s.tag(state_tag("SLNK"));
        s(main2sub_);
        s(sub2main_);
        s(main2sub_pending_);
        s(sub2main_pending_);
        s(rst10_irq_);
        s(rst18_irq_);
        s(rst10_service_);
        s(rst18_service_);
    }

private:
    u8 main2sub_[2] = {};
    u8 sub2main_[2] = {};
    bool main2sub_pending_ = false;
    bool sub2main_pending_ = false;
    bool rst10_irq_ = false, rst18_irq_ = false;
    bool rst10_service_ = false, rst18_service_ = false;
};

// ADPCM sample player: the Z80 gives a start and end address (in 256-byte
// pages) and starts it; each MSM5205 clock takes the next nibble.
class Adpcm {
public:
    // Undoes the line swap on the sample ROM data.
    static void decrypt(std::vector<u8> &rom);

    void set_rom(std::span<const u8> rom) { rom_ = rom; }
    void reset();
    void adr_write(unsigned offset, u8 data);
    void ctl_write(u8 data);
    // One MSM5205 VCK period.
    void clock();
    s32 output() const { return msm_.output(); }

    void state(State &s) {
        s.tag(state_tag("ADPC"));
        msm_.state(s);
        s(current_);
        s(end_);
        s(nibble_);
        if (nibble_ != 0 && nibble_ != 4) s.fail();
        s(playing_);
    }

private:
    std::span<const u8> rom_;
    sound::Msm5205 msm_;
    u32 current_ = 0, end_ = 0;
    unsigned nibble_ = 4;
    bool playing_ = false;
};

}  // namespace tad::seibu
