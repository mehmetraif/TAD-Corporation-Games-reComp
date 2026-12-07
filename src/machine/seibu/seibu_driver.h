// SPDX-License-Identifier: GPL-3.0-or-later
// What Seibu's own sound program (the "START UP PROGRAM" of the Seibu Sound
// System's Z80) can play, read from its ROM: its table of sounds, and the
// samples of the OKI's ROM. Nothing here comes from a game's ROMs.
//
// The table is in the first data bank (the Z80's 8000-ffff as it starts): a
// header at 8000 whose word at +8 (little-endian) is the table's address,
// then 20 bytes a sound, in the order of their codes: its type (the low 3
// bits: 1 music, 2 an effect of the FM chip, 5 and 6 one of the OKI's), its
// priority, how many channels it takes, a 0, and each channel's data
// address. The main CPU asks for sound n with command 80 n.
#pragma once

#include <span>
#include <vector>

#include "common/types.h"

namespace tad::seibu {

// The Z80's 8000-ffff as the board selects it at reset (OplSound's rule:
// the region's first 32 KiB page from 0x10000, else its own 8000-ffff).
std::span<const u8> first_bank(std::span<const u8> z80_region);

struct DriverSound {
    int code = 0;
    int type = 0;  // the low 3 bits of the table's first byte
    int priority = 0;
    int channels = 0;
};

// The table's sounds (those with a type and a channel), by code. Empty if
// the bank doesn't hold such a table.
std::vector<DriverSound> driver_sounds(std::span<const u8> bank);

// A sample of the OKI MSM6295's ROM: its phrase number and its bytes
// [start, end], from the table at 0 (8 bytes a phrase, 1 to 127).
struct OkiPhrase {
    int number = 0;
    u32 start = 0, end = 0;
};
std::vector<OkiPhrase> oki_phrases(std::span<const u8> rom);

// Phrase `number` played once at full volume by an MSM6295 of that clock;
// `rate` gets its sample rate.
std::vector<s16> oki_phrase_audio(std::span<const u8> rom, int number, u32 clock, bool pin7_high, int &rate);

}  // namespace tad::seibu
