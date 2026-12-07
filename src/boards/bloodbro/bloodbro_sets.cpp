// SPDX-License-Identifier: GPL-3.0-or-later
// Blood Bros. ROM sets: the file names, sizes and CRC32s of the original
// boards' dumps, as catalogued by MAME (see NOTICE). Only the checksums are
// here; the data comes from the user's own dumps.
#include "boards/bloodbro/bloodbro.h"

namespace tad::bloodbro {
namespace {

using romset::Load;
using romset::Region;
using romset::Rom;
using romset::SetDef;

// "audiocpu" holds the sound EPROM as it is; the board lays it out in the
// Z80's banks when the set is loaded.
constexpr Region kRegions[] = {
    {"maincpu", 0x80000}, {"audiocpu", 0x10000}, {"txtiles", 0x20000}, {"bgtiles", 0x100000},
    {"sprites", 0x100000}, {"oki", 0x40000},     {"proms", 0x100},
};

#define BLOODBRO_COMMON_ROMS                                                          \
    {"4.u023.7l", 0x20000, 0xfd951c2c, "maincpu", 0x40001, Load::Interleave16},       \
    {"3.u024.8l", 0x20000, 0x18d3c460, "maincpu", 0x40000, Load::Interleave16},       \
    {"bb_05.u061.6f", 0x10000, 0x04ba6d19, "txtiles", 0x00000},                       \
    {"bb_06.u063.6d", 0x10000, 0x7092e35b, "txtiles", 0x10000},                       \
    {"blood_bros_bk__=c=1990_tad_corp.u064.4d", 0x100000, 0x1aa87ee6, "bgtiles", 0},  \
    {"blood_bros_obj__=c=1990_tad_corp.u078.2n", 0x100000, 0xd27c3952, "sprites", 0}, \
    {"bb_08.u095.5a", 0x20000, 0xdeb1b975, "oki", 0},                                 \
    {"cb006.u083.6c", 0x100, 0xb2b89a74, "proms", 0, Load::Plain, true}

constexpr Rom kBloodbro[] = {
    {"2.u021.7n", 0x20000, 0x204dca6e, "maincpu", 0x00001, Load::Interleave16},
    {"1.u022.8n", 0x20000, 0xac6719e7, "maincpu", 0x00000, Load::Interleave16},
    {"bb_07.u1016.6a", 0x10000, 0x411b94e8, "audiocpu", 0},
    BLOODBRO_COMMON_ROMS,
};

constexpr Rom kBloodbroj[] = {
    {"2j_a.u021.7n", 0x20000, 0xe8ca21b8, "maincpu", 0x00001, Load::Interleave16},
    {"1j_a.u022.8n", 0x20000, 0x6b28cfc7, "maincpu", 0x00000, Load::Interleave16},
    {"bb_07.u1016.6a", 0x10000, 0x411b94e8, "audiocpu", 0},
    BLOODBRO_COMMON_ROMS,
};

constexpr Rom kBloodbroja[] = {
    {"2j.u021.7n", 0x20000, 0xc0fdc3e4, "maincpu", 0x00001, Load::Interleave16},
    {"1j.u022.8n", 0x20000, 0x2d7e0fdf, "maincpu", 0x00000, Load::Interleave16},
    {"bb_07.u1016.6a", 0x10000, 0x411b94e8, "audiocpu", 0},
    BLOODBRO_COMMON_ROMS,
};

constexpr Rom kBloodbrou[] = {
    {"2u.u021.7n", 0x20000, 0x45186bd3, "maincpu", 0x00001, Load::Interleave16},
    {"1u.u022.8n", 0x20000, 0xf2cb95c1, "maincpu", 0x00000, Load::Interleave16},
    {"bb_07.u1016.6a", 0x10000, 0x411b94e8, "audiocpu", 0},
    BLOODBRO_COMMON_ROMS,
};

constexpr Rom kBloodbrok[] = {
    {"2k.u021.7n", 0x20000, 0xd65f5e1f, "maincpu", 0x00001, Load::Interleave16},
    {"1k.u022.8n", 0x20000, 0x3d4b48fd, "maincpu", 0x00000, Load::Interleave16},
    {"u1016.6a", 0x10000, 0x4f462b4f, "audiocpu", 0},
    BLOODBRO_COMMON_ROMS,
};

}  // namespace

const SetDef kSetBloodbro = {"bloodbro", nullptr, "Blood Bros. (World?)", "1990", "TAD Corporation", "bloodbro", 0,
                             kRegions, kBloodbro};
const SetDef kSetBloodbroj = {"bloodbroj", "bloodbro", "Blood Bros. (Japan, rev A)", "1990", "TAD Corporation",
                              "bloodbro", 0, kRegions, kBloodbroj};
const SetDef kSetBloodbroja = {"bloodbroja", "bloodbro", "Blood Bros. (Japan)", "1990", "TAD Corporation",
                               "bloodbro", 0, kRegions, kBloodbroja};
const SetDef kSetBloodbrou = {"bloodbrou", "bloodbro", "Blood Bros. (US)", "1990", "TAD Corporation (Fabtek license)",
                              "bloodbro", 0, kRegions, kBloodbrou};
const SetDef kSetBloodbrok = {"bloodbrok", "bloodbro", "Blood Bros. (Korea)", "1990", "TAD Corporation", "bloodbro",
                              0, kRegions, kBloodbrok};

}  // namespace tad::bloodbro
