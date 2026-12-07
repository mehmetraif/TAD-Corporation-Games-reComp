// SPDX-License-Identifier: GPL-3.0-or-later
#include "machine/seibu/seibu_driver.h"

#include <algorithm>

#include "sound/okim6295.h"

namespace tad::seibu {

std::span<const u8> first_bank(std::span<const u8> z80_region) {
    if (z80_region.size() >= 0x18000) return z80_region.subspan(0x10000, 0x8000);
    if (z80_region.size() >= 0x10000) return z80_region.subspan(0x8000, 0x8000);
    return {};
}

std::vector<DriverSound> driver_sounds(std::span<const u8> bank) {
    if (bank.size() < 0x8000) return {};
    const auto word = [&](u32 z80) { return static_cast<u32>(bank[z80 - 0x8000] | bank[z80 - 0x8000 + 1] << 8); };
    constexpr u32 kEntry = 20;
    const u32 table = word(0x8008);
    if (table < 0x8010 || table + kEntry > 0x10000) return {};
    // The table ends where the first channel's data begins.
    u32 end = 0x10000;
    for (u32 at = table; at + kEntry <= end; at += kEntry) {
        const int type = bank[at - 0x8000] & 7, channels = bank[at - 0x8000 + 2];
        if (!type || !channels) continue;
        if (channels > 8) return {};
        for (int c = 0; c < channels; ++c) {
            const u32 data = word(at + 4 + 2 * static_cast<u32>(c));
            if (data < 0x8000) return {};
            if (data > table) end = std::min(end, data);
        }
    }
    std::vector<DriverSound> out;
    for (u32 at = table; at + kEntry <= end; at += kEntry) {
        const u8 *e = &bank[at - 0x8000];
        const int type = e[0] & 7;
        if (!type || !e[2]) continue;
        if (type != 1 && type != 2 && type != 5 && type != 6) return {};
        out.push_back({static_cast<int>((at - table) / kEntry), type, e[1], e[2]});
    }
    return out;
}

std::vector<OkiPhrase> oki_phrases(std::span<const u8> rom) {
    std::vector<OkiPhrase> out;
    const auto addr = [&](u32 at) { return static_cast<u32>(rom[at] << 16 | rom[at + 1] << 8 | rom[at + 2]) & 0x3ffff; };
    for (int n = 1; n < 128 && static_cast<size_t>(n) * 8 + 6 <= rom.size(); ++n) {
        const u32 start = addr(static_cast<u32>(n) * 8), end = addr(static_cast<u32>(n) * 8 + 3);
        if (start >= 0x400 && start < end && end < rom.size()) out.push_back({n, start, end});
    }
    return out;
}

std::vector<s16> oki_phrase_audio(std::span<const u8> rom, int number, u32 clock, bool pin7_high, int &rate) {
    sound::OkiM6295 oki(clock, pin7_high);
    oki.set_rom(rom);
    oki.reset();
    rate = static_cast<int>(clock / oki.divisor());
    oki.write(static_cast<u8>(0x80 | (number & 0x7f)));
    oki.write(0x10);  // voice 1, full volume
    std::vector<s16> out;
    for (int n = 0; (oki.read() & 1) && n < rate * 60; ++n)
        out.push_back(static_cast<s16>(std::clamp(oki.generate(), -32768, 32767)));
    return out;
}

}  // namespace tad::seibu
