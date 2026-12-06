// SPDX-License-Identifier: GPL-3.0-or-later
#include "machine/seibu/seibu_sound.h"

namespace tad::seibu {

void SoundLink::reset() {
    main2sub_[0] = main2sub_[1] = 0;
    sub2main_[0] = sub2main_[1] = 0;
    main2sub_pending_ = sub2main_pending_ = false;
    rst10_irq_ = rst18_irq_ = false;
    rst10_service_ = rst18_service_ = false;
}

u8 SoundLink::main_read(unsigned offset) const {
    switch (offset) {
    case 2:
    case 3: return sub2main_[offset - 2];
    case 5: return main2sub_pending_ ? 1 : 0;
    default: return 0xff;
    }
}

void SoundLink::main_write(unsigned offset, u8 data) {
    switch (offset) {
    case 0:
    case 1: main2sub_[offset] = data; break;
    case 4: rst18_irq_ = true; break;
    case 2:
    case 6:
        sub2main_pending_ = false;
        main2sub_pending_ = true;
        break;
    default: break;
    }
}

u8 SoundLink::irq_acknowledge() {
    if (rst18_irq_ && !rst18_service_) {
        rst18_service_ = true;
        rst18_irq_ = false;
        return 0xdf;  // RST 18h: a command from the main CPU
    }
    if (rst10_irq_ && !rst10_service_) {
        rst10_service_ = true;
        return 0xd7;  // RST 10h: the YM2151 timer
    }
    return 0x00;
}

void Adpcm::decrypt(std::vector<u8> &rom) {
    for (u8 &b : rom) b = bitswap8(b, 7, 5, 3, 1, 6, 4, 2, 0);
}

void Adpcm::reset() {
    playing_ = false;
    current_ = end_ = 0;
    nibble_ = 4;
    msm_.reset();
}

void Adpcm::adr_write(unsigned offset, u8 data) {
    if (offset) {
        end_ = static_cast<u32>(data) << 8;
    } else {
        current_ = static_cast<u32>(data) << 8;
        nibble_ = 4;
    }
}

void Adpcm::ctl_write(u8 data) {
    // The sound program writes 0, 2, 1 for each sample.
    switch (data) {
    case 0:
        msm_.set_reset(true);
        playing_ = false;
        break;
    case 1:
        msm_.set_reset(false);
        playing_ = true;
        break;
    default: break;
    }
}

void Adpcm::clock() {
    if (playing_ && !rom_.empty()) {
        msm_.write_data(static_cast<u8>((rom_[current_ % rom_.size()] >> nibble_) & 15));
        nibble_ ^= 4;
        if (nibble_ == 4) {
            ++current_;
            if (current_ >= end_) {
                msm_.set_reset(true);
                playing_ = false;
            }
        }
    }
    msm_.clock();
}

}  // namespace tad::seibu
