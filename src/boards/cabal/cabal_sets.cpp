// SPDX-License-Identifier: GPL-3.0-or-later
// Cabal ROM sets: the file names, sizes and CRC32s of the original boards'
// dumps, as catalogued by MAME (see NOTICE). Only the checksums are here; the
// data comes from the user's own dumps.
#include "boards/cabal/cabal.h"

namespace tad::cabal {
namespace {

using romset::Load;
using romset::Region;
using romset::Rom;
using romset::SetDef;

constexpr Region kRegions[] = {
    {"maincpu", 0x50000}, {"audiocpu", 0x10000}, {"chars", 0x4000},  {"tiles", 0x80000},
    {"sprites", 0x80000}, {"adpcm1", 0x10000},   {"adpcm2", 0x10000}, {"proms", 0x200},
};
constexpr Region kRegionsBigChars[] = {
    {"maincpu", 0x50000}, {"audiocpu", 0x10000}, {"chars", 0x8000},  {"tiles", 0x80000},
    {"sprites", 0x80000}, {"adpcm1", 0x10000},   {"adpcm2", 0x10000}, {"proms", 0x200},
};

#define CABAL_SOUND_ROMS                                          \
    {"4-3n", 0x2000, 0x4038eff2, "audiocpu", 0x0000},             \
    {"3-3p", 0x8000, 0xd9defcbf, "audiocpu", 0x8000},             \
    {"2-1s", 0x10000, 0x850406b4, "adpcm1", 0},                   \
    {"1-1u", 0x10000, 0x8b3e0789, "adpcm2", 0}
#define CABAL_PROMS                                               \
    {"prom05.8e", 0x100, 0xa94b18c2, "proms", 0x000, Load::Plain, true}, \
    {"prom10.4j", 0x100, 0x261c93bc, "proms", 0x100, Load::Plain, true}
// The joystick boards carry the graphics on a sub-board of 64 KiB EPROMs;
// interleaved they hold the same data as the trackball boards' mask ROMs.
#define CABAL_SUBBOARD_GFX                                                     \
    {"bg_rom1.bin", 0x10000, 0x1023319b, "tiles", 0x00000, Load::Interleave16},   \
    {"bg_rom2.bin", 0x10000, 0x3b6d2b09, "tiles", 0x00001, Load::Interleave16},   \
    {"bg_rom3.bin", 0x10000, 0x420b0801, "tiles", 0x20000, Load::Interleave16},   \
    {"bg_rom4.bin", 0x10000, 0x77bc7a60, "tiles", 0x20001, Load::Interleave16},   \
    {"bg_rom5.bin", 0x10000, 0x543fcb37, "tiles", 0x40000, Load::Interleave16},   \
    {"bg_rom6.bin", 0x10000, 0x0bc50075, "tiles", 0x40001, Load::Interleave16},   \
    {"bg_rom7.bin", 0x10000, 0xd28d921e, "tiles", 0x60000, Load::Interleave16},   \
    {"bg_rom8.bin", 0x10000, 0x67e4fe47, "tiles", 0x60001, Load::Interleave16},   \
    {"sp_rom1.bin", 0x10000, 0x34d3cac8, "sprites", 0x00000, Load::Interleave16}, \
    {"sp_rom2.bin", 0x10000, 0x4e49c28e, "sprites", 0x00001, Load::Interleave16}, \
    {"sp_rom3.bin", 0x10000, 0x7065e840, "sprites", 0x20000, Load::Interleave16}, \
    {"sp_rom4.bin", 0x10000, 0x6a0e739d, "sprites", 0x20001, Load::Interleave16}, \
    {"sp_rom5.bin", 0x10000, 0x0e1ec30e, "sprites", 0x40000, Load::Interleave16}, \
    {"sp_rom6.bin", 0x10000, 0x581a50c1, "sprites", 0x40001, Load::Interleave16}, \
    {"sp_rom7.bin", 0x10000, 0x55c44764, "sprites", 0x60000, Load::Interleave16}, \
    {"sp_rom8.bin", 0x10000, 0x702735c9, "sprites", 0x60001, Load::Interleave16}
#define CABAL_MASK_GFX                                    \
    {"tad-2.7s", 0x80000, 0x13ca7ae1, "tiles", 0},         \
    {"tad-1.5e", 0x80000, 0x8324a7fe, "sprites", 0}

constexpr Rom kCabal[] = {
    {"13.7h", 0x10000, 0x00abbe0c, "maincpu", 0x00000, Load::Interleave16},
    {"11.6h", 0x10000, 0x44736281, "maincpu", 0x00001, Load::Interleave16},
    {"12.7j", 0x10000, 0xd763a47c, "maincpu", 0x20000, Load::Interleave16},
    {"10.6j", 0x10000, 0x96d5e8af, "maincpu", 0x20001, Load::Interleave16},
    CABAL_SOUND_ROMS,
    {"5-6s", 0x4000, 0x6a76955a, "chars", 0},
    CABAL_SUBBOARD_GFX,
    CABAL_PROMS,
};

constexpr Rom kCabala[] = {
    {"epr-a-9.7h", 0x10000, 0x00abbe0c, "maincpu", 0x00000, Load::Interleave16},
    {"epr-a-7.6h", 0x10000, 0xc89608db, "maincpu", 0x00001, Load::Interleave16},
    {"epr-a-8.7k", 0x08000, 0xfe84788a, "maincpu", 0x20000, Load::Interleave16},
    {"epr-a-8.7k", 0x08000, 0xfe84788a, "maincpu", 0x30000, Load::Interleave16},
    {"epr-a-6.6k", 0x08000, 0x81eb1355, "maincpu", 0x20001, Load::Interleave16},
    {"epr-a-6.6k", 0x08000, 0x81eb1355, "maincpu", 0x30001, Load::Interleave16},
    {"epr-a-4.3n", 0x2000, 0x4038eff2, "audiocpu", 0x0000},
    {"epr-a-3.3p", 0x4000, 0xc0097c55, "audiocpu", 0x8000},
    {"epr-a-5.6s", 0x8000, 0x189033fd, "chars", 0},
    CABAL_MASK_GFX,
    {"epr-a-2.1s", 0x10000, 0x850406b4, "adpcm1", 0},
    {"epr-a-1.1u", 0x10000, 0x8b3e0789, "adpcm2", 0},
    CABAL_PROMS,
};

constexpr Rom kCabalukj[] = {
    {"13.7h", 0x10000, 0x00abbe0c, "maincpu", 0x00000, Load::Interleave16},
    {"14.6h", 0x10000, 0x5b04b101, "maincpu", 0x00001, Load::Interleave16},
    {"12.7j", 0x10000, 0xd763a47c, "maincpu", 0x20000, Load::Interleave16},
    {"10.6j", 0x10000, 0x96d5e8af, "maincpu", 0x20001, Load::Interleave16},
    CABAL_SOUND_ROMS,
    {"5-6s", 0x4000, 0x6a76955a, "chars", 0},
    CABAL_SUBBOARD_GFX,
    CABAL_PROMS,
};

constexpr Rom kCabaluk[] = {
    {"9-7h.bin", 0x10000, 0xf66378e5, "maincpu", 0x00000, Load::Interleave16},
    {"7-6h.bin", 0x10000, 0x960991ac, "maincpu", 0x00001, Load::Interleave16},
    {"8-7k.bin", 0x10000, 0x82160ab0, "maincpu", 0x20000, Load::Interleave16},
    {"6-6k.bin", 0x10000, 0x7ef2ecc7, "maincpu", 0x20001, Load::Interleave16},
    CABAL_SOUND_ROMS,
    {"5-6s", 0x4000, 0x6a76955a, "chars", 0},
    CABAL_MASK_GFX,
    CABAL_PROMS,
};

constexpr Rom kCabalus[] = {
    {"h7_512.bin", 0x10000, 0x8fe16fb4, "maincpu", 0x00000, Load::Interleave16},
    {"h6_512.bin", 0x10000, 0x6968101c, "maincpu", 0x00001, Load::Interleave16},
    {"k7_512.bin", 0x10000, 0x562031a2, "maincpu", 0x20000, Load::Interleave16},
    {"k6_512.bin", 0x10000, 0x4fda2856, "maincpu", 0x20001, Load::Interleave16},
    CABAL_SOUND_ROMS,
    {"t6_128.bin", 0x4000, 0x1ccee214, "chars", 0},
    CABAL_MASK_GFX,
    CABAL_PROMS,
};

constexpr Rom kCabalus2[] = {
    {"9-7h", 0x10000, 0xebbb9484, "maincpu", 0x00000, Load::Interleave16},
    {"7-6h", 0x10000, 0x51aeb49e, "maincpu", 0x00001, Load::Interleave16},
    {"8-7k", 0x10000, 0x4c24ed9a, "maincpu", 0x20000, Load::Interleave16},
    {"6-6k", 0x10000, 0x681620e8, "maincpu", 0x20001, Load::Interleave16},
    CABAL_SOUND_ROMS,
    {"5-6s", 0x4000, 0x6a76955a, "chars", 0},
    CABAL_MASK_GFX,
    CABAL_PROMS,
};

}  // namespace

const SetDef kSetCabal = {"cabal", nullptr, "Cabal (World, Joystick)", "1988", "TAD Corporation",
                          "cabal", kJoystick, kRegions, kCabal};
const SetDef kSetCabala = {"cabala", "cabal", "Cabal (Korea?, Joystick)", "1989",
                           "TAD Corporation (Alpha Trading license)", "cabal", kJoystick, kRegionsBigChars,
                           kCabala};
const SetDef kSetCabalukj = {"cabalukj", "cabal", "Cabal (UK, Joystick)", "1989",
                             "TAD Corporation (Electrocoin license)", "cabal", kJoystick, kRegions, kCabalukj};
const SetDef kSetCabaluk = {"cabaluk", "cabal", "Cabal (UK, Trackball)", "1989",
                            "TAD Corporation (Electrocoin license)", "cabal", kTrackball, kRegions, kCabaluk};
const SetDef kSetCabalus = {"cabalus", "cabal", "Cabal (US set 1, Trackball)", "1988",
                            "TAD Corporation (Fabtek license)", "cabal", kTrackball, kRegions, kCabalus};
const SetDef kSetCabalus2 = {"cabalus2", "cabal", "Cabal (US set 2, Trackball)", "1988",
                             "TAD Corporation (Fabtek license)", "cabal", kTrackball, kRegions, kCabalus2};

}  // namespace tad::cabal
