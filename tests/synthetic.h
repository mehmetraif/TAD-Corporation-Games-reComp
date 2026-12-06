// SPDX-License-Identifier: GPL-3.0-or-later
// Helpers for the boards' synthetic tests: hand-assembled programs in place of
// game ROMs, written as a set's files for the programs to load.
#pragma once

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <vector>

#include "machine/seibu/sei80bu.h"
#include "romset/romset.h"

namespace synthetic {

using tad::s16;
using tad::u16;
using tad::u32;
using tad::u8;

inline int failures = 0;

inline void check(bool ok, const char *what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

// Big-endian words (68000 code and data).
inline void put16(std::vector<u8> &rom, u32 at, std::initializer_list<u16> words) {
    for (u16 w : words) {
        rom[at++] = static_cast<u8>(w >> 8);
        rom[at++] = static_cast<u8>(w);
    }
}

inline void put8(std::vector<u8> &rom, u32 at, std::initializer_list<u8> bytes) {
    for (u8 b : bytes) rom[at++] = b;
}

// The byte the SEI80BU turns into `plain` at `address`, for M1 fetches or data reads.
inline u8 sei80bu_encrypt(u16 address, u8 plain, bool opcode) {
    for (int e = 0; e < 256; ++e) {
        const u8 d = opcode ? tad::seibu::sei80bu_opcode(address, static_cast<u8>(e))
                            : tad::seibu::sei80bu_data(address, static_cast<u8>(e));
        if (d == plain) return static_cast<u8>(e);
    }
    std::printf("FAIL: no encryption of %02x at %04x\n", plain, address);
    ++failures;
    return 0;
}

// JP nn in the SEI80BU-encrypted part of a sound ROM.
inline void encrypted_jp(std::vector<u8> &rom, u16 at, u16 target) {
    rom[at] = sei80bu_encrypt(at, 0xc3, true);
    rom[at + 1] = sei80bu_encrypt(static_cast<u16>(at + 1), static_cast<u8>(target), false);
    rom[at + 2] = sei80bu_encrypt(static_cast<u16>(at + 2), static_cast<u8>(target >> 8), false);
}

inline double rms(const std::vector<s16> &v) {
    double sum = 0;
    for (s16 s : v) sum += static_cast<double>(s) * s;
    return v.empty() ? 0 : std::sqrt(sum / static_cast<double>(v.size()));
}

// Writes a loaded set back out as its files (with other CRCs than the real
// dumps), for running the programs on it.
inline bool write_set(const tad::romset::LoadedSet &set, const std::filesystem::path &dir) {
    std::filesystem::create_directories(dir);
    for (const tad::romset::Rom &rom : set.def->roms) {
        const std::span<const u8> region = set.region(rom.region);
        std::vector<u8> data(rom.size);
        for (u32 i = 0; i < rom.size; ++i)
            data[i] = region[rom.load == tad::romset::Load::Interleave16 ? rom.offset + 2 * i : rom.offset + i];
        std::ofstream f(dir / rom.name, std::ios::binary);
        f.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!f) return false;
    }
    return true;
}

}  // namespace synthetic
