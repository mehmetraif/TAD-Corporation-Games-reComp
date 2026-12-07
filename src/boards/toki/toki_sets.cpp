// SPDX-License-Identifier: GPL-3.0-or-later
// Toki ROM sets: the file names, sizes and CRC32s of the original boards'
// dumps, as catalogued by MAME (see NOTICE). Only the checksums are here; the
// data comes from the user's own dumps.
#include "boards/toki/toki.h"

namespace tad::toki {
namespace {

using romset::Load;
using romset::Region;
using romset::Rom;
using romset::SetDef;

constexpr Region kRegions[] = {
    {"maincpu", 0x60000}, {"audiocpu", 0x20000}, {"chars", 0x20000}, {"sprites", 0x100000},
    {"bgtiles", 0x80000}, {"fgtiles", 0x80000},  {"oki", 0x40000},   {"proms", 0x200},
};

// Shared by every production set: the second program ROM pair, sound, the
// mask ROM graphics and the PROMs.
#define TOKI_COMMON_ROMS                                                       \
    {"5.m12", 0x10000, 0xd6a82808, "maincpu", 0x40000, Load::Interleave16},    \
    {"3.k12", 0x10000, 0xa01a5b10, "maincpu", 0x40001, Load::Interleave16},    \
    {"8.m3", 0x2000, 0x6c87c4c5, "audiocpu", 0x00000},                         \
    {"7.m7", 0x10000, 0xa67969c4, "audiocpu", 0x10000},                        \
    {"2.c3", 0x10000, 0x86e87e48, "chars", 0x10000},                           \
    {"toki_obj1.c20", 0x80000, 0xa27a80ba, "sprites", 0x00000},                \
    {"toki_obj2.c22", 0x80000, 0xfa687718, "sprites", 0x80000},                \
    {"toki_bk1.cd8", 0x80000, 0xfdaa5f4b, "bgtiles", 0},                       \
    {"toki_bk2.ef8", 0x80000, 0xd86ac664, "fgtiles", 0},                       \
    {"9.m1", 0x20000, 0xae7a6b8b, "oki", 0},                                   \
    {"prom26.b6", 0x100, 0xea6312c6, "proms", 0x000, Load::Plain, true},                          \
    {"prom27.j3", 0x100, 0xe616ae85, "proms", 0x100, Load::Plain, true}

constexpr Rom kToki[] = {
    {"6e.m10", 0x20000, 0x94015d91, "maincpu", 0x00000, Load::Interleave16},
    {"4e.k10", 0x20000, 0x531bd3ef, "maincpu", 0x00001, Load::Interleave16},
    {"1.c5", 0x10000, 0x8aa964a2, "chars", 0x00000},
    TOKI_COMMON_ROMS,
};

constexpr Rom kTokiu[] = {
    {"6b.10m", 0x20000, 0x3674d9fe, "maincpu", 0x00000, Load::Interleave16},
    {"14.10k", 0x20000, 0xbfdd48af, "maincpu", 0x00001, Load::Interleave16},
    {"1.c5", 0x10000, 0x8aa964a2, "chars", 0x00000},
    TOKI_COMMON_ROMS,
};

constexpr Rom kTokia[] = {
    {"6.m10", 0x20000, 0x03d726b1, "maincpu", 0x00000, Load::Interleave16},
    {"4c.k10", 0x20000, 0xb2c345c5, "maincpu", 0x00001, Load::Interleave16},
    {"1.c5", 0x10000, 0x8aa964a2, "chars", 0x00000},
    TOKI_COMMON_ROMS,
};

constexpr Rom kTokiua[] = {
    {"6.m10", 0x20000, 0x03d726b1, "maincpu", 0x00000, Load::Interleave16},
    {"4u.k10", 0x20000, 0xca2f50d9, "maincpu", 0x00001, Load::Interleave16},
    {"1.c5", 0x10000, 0x8aa964a2, "chars", 0x00000},
    TOKI_COMMON_ROMS,
};

constexpr Rom kJuju[] = {
    {"6.m10", 0x20000, 0x03d726b1, "maincpu", 0x00000, Load::Interleave16},
    {"4.k10", 0x20000, 0x54a45e12, "maincpu", 0x00001, Load::Interleave16},
    {"1.c5", 0x10000, 0x8aa964a2, "chars", 0x00000},
    TOKI_COMMON_ROMS,
};

// The prototype: different program and first character ROM, and the
// graphics on 128 KiB EPROMs (even/odd pairs) instead of mask ROMs.
constexpr Rom kTokip[] = {
    {"6 10-m", 0x20000, 0x91b554a3, "maincpu", 0x00000, Load::Interleave16},
    {"4 10-k", 0x20000, 0x404220f7, "maincpu", 0x00001, Load::Interleave16},
    {"5 12-m", 0x10000, 0xd6a82808, "maincpu", 0x40000, Load::Interleave16},
    {"3 12-k", 0x10000, 0xa01a5b10, "maincpu", 0x40001, Load::Interleave16},
    {"8 3-m", 0x2000, 0x6c87c4c5, "audiocpu", 0x00000},
    {"7 7-m", 0x10000, 0xa67969c4, "audiocpu", 0x10000},
    {"1 5-c", 0x10000, 0xfd0ff303, "chars", 0x00000},
    {"2 3-c", 0x10000, 0x86e87e48, "chars", 0x10000},
    {"obj 1-0.rom10", 0x20000, 0xa027bd8e, "sprites", 0x00000, Load::Interleave16},
    {"obj 1-1.rom9", 0x20000, 0x43a767ea, "sprites", 0x00001, Load::Interleave16},
    {"obj 1-2.rom12", 0x20000, 0x1aecc9d8, "sprites", 0x40000, Load::Interleave16},
    {"obj 1-3.rom11", 0x20000, 0xd65c0c6d, "sprites", 0x40001, Load::Interleave16},
    {"obj 2-0.rom14", 0x20000, 0xcedaccaf, "sprites", 0x80000, Load::Interleave16},
    {"obj 2-1.rom13", 0x20000, 0x013f539b, "sprites", 0x80001, Load::Interleave16},
    {"obj 2-2.rom16", 0x20000, 0x6a8e6e22, "sprites", 0xc0000, Load::Interleave16},
    {"obj 2-3.rom15", 0x20000, 0x25d9a16c, "sprites", 0xc0001, Load::Interleave16},
    {"back 1-0.rom5", 0x20000, 0xfac7e32f, "bgtiles", 0x00000, Load::Interleave16},
    {"back 1-1.rom6", 0x20000, 0xee1135d6, "bgtiles", 0x00001, Load::Interleave16},
    {"back 1-2.rom7", 0x20000, 0x78db8d57, "bgtiles", 0x40000, Load::Interleave16},
    {"back 1-3.rom8", 0x20000, 0xd719de71, "bgtiles", 0x40001, Load::Interleave16},
    {"back 2-0.rom1", 0x20000, 0x949d8025, "fgtiles", 0x00000, Load::Interleave16},
    {"back 2-1.rom2", 0x20000, 0x4b28b4b4, "fgtiles", 0x00001, Load::Interleave16},
    {"back 2-2.rom3", 0x20000, 0x1aa9a5cf, "fgtiles", 0x40000, Load::Interleave16},
    {"back 2-3.rom4", 0x20000, 0x6759571f, "fgtiles", 0x40001, Load::Interleave16},
    {"9 1-m", 0x20000, 0xae7a6b8b, "oki", 0},
    {"prom26.b6", 0x100, 0xea6312c6, "proms", 0x000, Load::Plain, true},
    {"prom27.j3", 0x100, 0xe616ae85, "proms", 0x100, Load::Plain, true},
};

}  // namespace

const SetDef kSetToki = {"toki", nullptr, "Toki (World, set 1)", "1989", "TAD Corporation", "toki", 0, kRegions,
                         kToki};
const SetDef kSetTokiu = {"tokiu", "toki", "Toki (US, set 1)", "1989", "TAD Corporation (Fabtek license)", "toki", 0,
                          kRegions, kTokiu};
const SetDef kSetTokip = {"tokip", "toki", "Toki (US, prototype?)", "1989", "TAD Corporation (Fabtek license)",
                          "toki", 0, kRegions, kTokip};
const SetDef kSetTokia = {"tokia", "toki", "Toki (World, set 2)", "1989", "TAD Corporation", "toki", 0, kRegions,
                          kTokia};
const SetDef kSetTokiua = {"tokiua", "toki", "Toki (US, set 2)", "1989", "TAD Corporation (Fabtek license)", "toki",
                           0, kRegions, kTokiua};
const SetDef kSetJuju = {"juju", "toki", "JuJu Densetsu (Japan)", "1989", "TAD Corporation", "toki", 0, kRegions,
                         kJuju};

}  // namespace tad::toki
