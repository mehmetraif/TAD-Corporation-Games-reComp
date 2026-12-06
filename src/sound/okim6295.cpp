// SPDX-License-Identifier: GPL-3.0-or-later
#include "sound/okim6295.h"

namespace tad::sound {

namespace {

constexpr int kSteps[49] = {16,  17,  19,  21,  23,  25,  28,  31,  34,  37,  41,  45,   50,   55,   60,   66,   73,
                            80,  88,  97,  107, 118, 130, 143, 157, 173, 190, 209, 230,  253,  279,  307,  337,  371,
                            408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552};
constexpr int kIndexShift[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

// Attenuation per command nibble, in 32nds: 0, -3.2, -6, ... -24 dB, then off.
constexpr int kVolume[16] = {0x20, 0x16, 0x10, 0x0b, 0x08, 0x06, 0x04, 0x03, 0x02, 0, 0, 0, 0, 0, 0, 0};

}  // namespace

void OkiM6295::reset() {
    command_ = -1;
    for (Voice &v : voices_) v.playing = false;
}

u8 OkiM6295::read() const {
    u8 result = 0xf0;
    for (int i = 0; i < 4; ++i)
        if (voices_[i].playing) result |= static_cast<u8>(1 << i);
    return result;
}

void OkiM6295::write(u8 command) {
    if (command_ != -1) {
        // Second byte of a play command: which voices, and their volume.
        unsigned mask = command >> 4;
        for (int i = 0; i < 4; ++i, mask >>= 1) {
            if (!(mask & 1)) continue;
            Voice &v = voices_[i];
            if (v.playing) continue;  // a playing voice ignores the request
            const u32 table = static_cast<u32>(command_) * 8;
            const u32 start = ((rom_byte(table) << 16) | (rom_byte(table + 1) << 8) | rom_byte(table + 2)) & 0x3ffff;
            const u32 stop = ((rom_byte(table + 3) << 16) | (rom_byte(table + 4) << 8) | rom_byte(table + 5)) & 0x3ffff;
            if (start < stop) {
                v.playing = true;
                v.base = start;
                v.sample = 0;
                v.count = 2 * (stop - start + 1);
                v.signal = 0;
                v.step = 0;
                v.volume = kVolume[command & 15];
            }
        }
        command_ = -1;
    } else if (command & 0x80) {
        command_ = command & 0x7f;  // sample number; the voice byte follows
    } else {
        unsigned mask = command >> 3;  // stop voices
        for (int i = 0; i < 4; ++i, mask >>= 1)
            if (mask & 1) voices_[i].playing = false;
    }
}

s32 OkiM6295::generate() {
    s32 out = 0;
    for (Voice &v : voices_) {
        if (!v.playing) continue;
        const u8 byte = rom_byte((v.base + v.sample / 2) & 0x3ffff);
        const u8 nibble = static_cast<u8>((v.sample & 1) ? byte & 15 : byte >> 4);
        const int ss = kSteps[v.step];
        int diff = ss >> 3;
        if (nibble & 1) diff += ss >> 2;
        if (nibble & 2) diff += ss >> 1;
        if (nibble & 4) diff += ss;
        if (nibble & 8) diff = -diff;
        v.signal += diff;
        if (v.signal > 2047) v.signal = 2047;
        if (v.signal < -2048) v.signal = -2048;
        v.step += kIndexShift[nibble & 7];
        if (v.step > 48) v.step = 48;
        if (v.step < 0) v.step = 0;
        // 12-bit signal times volume/32, scaled to 16 bits.
        out += v.signal * v.volume / 2;
        if (++v.sample >= v.count) v.playing = false;
    }
    return out;
}

}  // namespace tad::sound
