// SPDX-License-Identifier: GPL-3.0-or-later
// Patches: the user's edits to a set's ROM regions (graphics, for now), kept
// apart from their dumps and applied when the set is loaded.
//
// A patch records, for each region it changes, the region's size and CRC32
// as dumped, then the changed byte runs. It applies only to a region with
// that size and CRC, so a patch made on one set applies to any clone sharing
// those ROMs, and never to a different dump.
//
// A native mod (one only these programs run) grows regions past the
// PCB's: the region's size after the patch, the growth 0xff till its runs.
//
// File (.tadpatch), little endian:
//   "TADPATCH" u32 version (2, or 3 when a region grows)  u16 length + set name
//   u16 length + the mod's name  u16 length + its version   (not in version 1)
//   u32 regions, each: u16 length + name  u32 size  u32 crc32
//                      u32 size after (version 3; 0: as it was)  u32 runs,
//                      each run: u32 offset  u32 length  bytes
//   u32 CRC32 of everything before it
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "romset/romset.h"

namespace tad::romset {

struct PatchRun {
    u32 offset = 0;
    std::vector<u8> bytes;
};

struct RegionPatch {
    std::string region;
    u32 size = 0;
    u32 crc = 0;  // of the region before the patch
    u32 grown = 0;  // its size after the patch, if bigger (native mode); 0: as it was
    std::vector<PatchRun> runs;
};

struct Patch {
    std::string set;  // the set it was made on (for information)
    // The mod's name and version, as its maker gave them (may be empty).
    std::string name, version;
    std::vector<RegionPatch> regions;
    bool empty() const { return regions.empty(); }
    bool native() const {
        for (const RegionPatch &r : regions)
            if (r.grown) return true;
        return false;
    }
};

// The differences between `original` and `edited`, region by region. Runs
// closer than `merge_gap` bytes are joined.
Patch make_patch(const LoadedSet &original, const LoadedSet &edited, u32 merge_gap = 8);

bool save_patch(const Patch &patch, const std::filesystem::path &path, std::string &error);
bool load_patch(const std::filesystem::path &path, Patch &patch, std::string &error);

// Applies every region of the patch, or none: each must be in `set` with the
// recorded size and CRC.
bool apply_patch(LoadedSet &set, const Patch &patch, std::string &error);

// A ROM file of the set, as the board's chip would hold it.
std::vector<u8> rom_file(const LoadedSet &set, const Rom &rom);

// Writes the set's ROM files, as the board's chips would hold them, into
// `dir`: for burning EPROMs with the edits, or loading the files elsewhere.
// A region grown past the PCB's (native mode) adds its native_file(): these
// programs play it; a PCB or another emulator only has the PCB's part.
bool write_rom_files(const LoadedSet &set, const std::filesystem::path &dir, std::string &error);
// The same, into a zip (with `comment` as the archive's): every file of the
// set, its parent's too, so the zip plays on its own (an optional file the
// dump didn't have is left out).
bool write_rom_zip(const LoadedSet &set, const std::filesystem::path &path, const std::string &comment,
                   std::string &error);

}  // namespace tad::romset
