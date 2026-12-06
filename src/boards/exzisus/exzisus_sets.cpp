// SPDX-License-Identifier: GPL-3.0-or-later
// Exzisus ROM sets: the file names, sizes and CRC32s of the original boards'
// dumps, as catalogued by MAME (see NOTICE). Only the checksums are here; the
// data comes from the user's own dumps.
#include "boards/exzisus/exzisus.h"

namespace tad::exzisus {
namespace {

using romset::Region;
using romset::Rom;
using romset::SetDef;

// The tile regions are inverted when the board is created (the gaps too).
constexpr Region kRegions[] = {
    {"cpua", 0x40000}, {"cpub", 0x40000}, {"cpuc", 0x10000}, {"audiocpu", 0x10000},
    {"bg0", 0x80000},  {"bg1", 0x80000},  {"proms", 0xc00},
};

#define EXZISUS_BG0_ROMS                       \
    {"b12-16.17d", 0x10000, 0x6fec6acb, "bg0", 0x00000}, \
    {"b12-18.19d", 0x10000, 0x64e358aa, "bg0", 0x10000}, \
    {"b12-20.20d", 0x10000, 0x87f52e89, "bg0", 0x20000}, \
    {"b12-15.17c", 0x10000, 0xd81107c8, "bg0", 0x40000}, \
    {"b12-17.19c", 0x10000, 0xdb1d5a6c, "bg0", 0x50000}, \
    {"b12-19.20c", 0x10000, 0x772b2641, "bg0", 0x60000}

// The conversion kit's later revision: graphics and PROMs shared by
// exzisusa and exzisust. MAME marks b23-03 a bad dump (D0 stuck).
#define EXZISUS_B23_COMMON_ROMS                                 \
    {"b12-12.8f", 0x10000, 0xa662be67, "cpub", 0x10000},        \
    {"b12-13.10f", 0x10000, 0x04a29633, "cpub", 0x20000},       \
    {"b23-13.12c", 0x08000, 0x51110aa1, "cpuc", 0x00000},       \
    {"b23-14.19f", 0x08000, 0xf7ca7df2, "audiocpu", 0x00000},   \
    EXZISUS_BG0_ROMS,                                           \
    {"b23-06.1c", 0x10000, 0x44f8f661, "bg1", 0x00000},         \
    {"b23-08.3c", 0x10000, 0x1ce498c1, "bg1", 0x10000},         \
    {"b23-07.1d", 0x10000, 0xd7f6ec89, "bg1", 0x40000},         \
    {"b23-09.3d", 0x10000, 0x6651617f, "bg1", 0x50000},         \
    {"b23-04.15l", 0x00400, 0x5042cffa, "proms", 0x000},        \
    {"b23-03.14l", 0x00400, 0x9458fd45, "proms", 0x400},        \
    {"b23-05.16l", 0x00400, 0x87f0f69a, "proms", 0x800}

constexpr Rom kExzisus[] = {
    {"b12-09.7d", 0x10000, 0xe80f49a9, "cpua", 0x00000},
    {"b12-11.9d", 0x10000, 0x11fcda2c, "cpua", 0x10000},
    {"b12-10.7f", 0x10000, 0xa60227f1, "cpub", 0x00000},
    {"b12-12.8f", 0x10000, 0xa662be67, "cpub", 0x10000},
    {"b12-13.10f", 0x10000, 0x04a29633, "cpub", 0x20000},
    {"b12-14.12c", 0x08000, 0xb5ce5e75, "cpuc", 0x00000},
    {"b12-21.19f", 0x08000, 0xb7e0f00e, "audiocpu", 0x00000},
    EXZISUS_BG0_ROMS,
    {"b12-05.1c", 0x10000, 0xbe5c5cc1, "bg1", 0x00000},
    {"b12-07.3c", 0x10000, 0x9353e39f, "bg1", 0x10000},
    {"b12-06.1d", 0x10000, 0x8571e6ed, "bg1", 0x40000},
    {"b12-08.3d", 0x10000, 0x55ea5cca, "bg1", 0x50000},
    {"b12-27.13l", 0x00100, 0x524c9a01, "proms", 0x000},
    {"b12-24.6m", 0x00100, 0x1aa5bde9, "proms", 0x100},
    {"b12-26.12l", 0x00100, 0x65f42c61, "proms", 0x400},
    {"b12-23.4m", 0x00100, 0xfad4db5f, "proms", 0x500},
    {"b12-25.11l", 0x00100, 0x3e30f45b, "proms", 0x800},
    {"b12-22.2m", 0x00100, 0x936855d2, "proms", 0x900},
};

constexpr Rom kExzisusa[] = {
    {"b23-10.7d", 0x10000, 0xc80216fc, "cpua", 0x00000},
    {"b23-12.9d", 0x10000, 0x13637f54, "cpua", 0x10000},
    {"b23-11.7f", 0x10000, 0xd6a79cef, "cpub", 0x00000},
    EXZISUS_B23_COMMON_ROMS,
};

constexpr Rom kExzisust[] = {
    {"b23-10.7d", 0x10000, 0xc80216fc, "cpua", 0x00000},
    {"b23-12.9d", 0x10000, 0x13637f54, "cpua", 0x10000},
    {"b23-15.7f", 0x10000, 0x2f8b3752, "cpub", 0x00000},
    EXZISUS_B23_COMMON_ROMS,
};

}  // namespace

const SetDef kSetExzisus = {"exzisus", nullptr, "Exzisus (Japan, dedicated)", "1987", "Taito", "exzisus", 0,
                            kRegions, kExzisus};
const SetDef kSetExzisusa = {"exzisusa", "exzisus", "Exzisus (Japan, conversion)", "1987", "Taito", "exzisus", 0,
                             kRegions, kExzisusa};
const SetDef kSetExzisust = {"exzisust", "exzisus", "Exzisus (TAD license)", "1987", "Taito (TAD license)", "exzisus",
                             0, kRegions, kExzisust};

}  // namespace tad::exzisus
