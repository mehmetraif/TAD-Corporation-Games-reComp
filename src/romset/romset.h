// SPDX-License-Identifier: GPL-3.0-or-later
// ROM sets: what each game's dump holds, and loading it from the user's
// zip files or folders. No ROM data ships with this project.
#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.h"

namespace tad::romset {

enum class Load : u8 {
    Plain,         // the file's bytes in order from `offset`
    Interleave16,  // every other byte from `offset` (one ROM of an even/odd pair)
};

struct Region {
    const char *name;
    u32 size;
};

struct Rom {
    const char *name;
    u32 size;
    u32 crc;
    const char *region;
    u32 offset;
    Load load = Load::Plain;
    bool optional = false;  // not used by the runtime: a dump without it still plays
};

struct SetDef {
    const char *name;          // "cabal"
    const char *parent;        // the set a clone shares files with, or nullptr
    const char *title;         // "Cabal (World, Joystick)"
    const char *year;
    const char *manufacturer;
    const char *board;         // which runtime plays it ("cabal")
    unsigned variant;          // board-specific flags (controls, sound...)
    std::span<const Region> regions;
    std::span<const Rom> roms;
};

struct LoadedSet {
    const SetDef *def = nullptr;
    std::map<std::string, std::vector<u8>, std::less<>> regions;

    std::span<const u8> region(std::string_view name) const {
        auto it = regions.find(name);
        return it == regions.end() ? std::span<const u8>{} : std::span<const u8>(it->second);
    }
    std::vector<u8> &mutable_region(std::string_view name) { return regions.find(name)->second; }
};

class ZipArchive;

// The files available to a set: zip archives and folders, searched in order.
// A zip's directory and a folder's list of files are read when first asked
// for and kept with the source (a set's load asks for each of its files in
// turn), so a source is for one load or one look, not for keeping.
class FileSource {
public:
    void add(const std::filesystem::path &zip_or_dir);
    // The file with this CRC (any name), or else one with this name and size.
    // `crc_ok` tells which of the two it was.
    std::optional<std::vector<u8>> find(const Rom &rom, bool &crc_ok, std::string &error) const;
    // The first file named `name` (any folder in a zip) of `most` bytes at
    // most; a larger one isn't read.
    std::optional<std::vector<u8>> find_named(std::string_view name, std::string &error, u64 most) const;
    // Every CRC32 the sources hold (for identifying a set). Loose files are
    // read only if their size is in `sizes` (when given), so that a big
    // folder isn't read whole.
    std::vector<u32> all_crcs(const std::vector<u64> *sizes = nullptr) const;
    // Whether a file named `name` of `size` bytes is there (not read).
    bool has_named(std::string_view name, u64 size) const;
    bool empty() const { return places_.empty(); }

private:
    struct Place {
        struct File {
            std::filesystem::path path;
            u64 size = 0;
        };
        std::filesystem::path path;
        bool is_zip = false;
        bool read = false;
        std::shared_ptr<const ZipArchive> zip;  // a zip that opened
        std::vector<File> files;                // a folder's files
    };
    const Place &place(size_t i) const;

    mutable std::vector<Place> places_;
};

// A native mod's room (tadedit's native mode: a region grown past the
// PCB's, which only these programs run), as a file beside the set's ROMs:
// "maincpu.native" holds the region's bytes from its PCB size on. load()
// grows the region with it; a PCB or another emulator never reads it.
std::string native_file(std::string_view region);
// The most a region grows by (a native file's size, a patch's grown region).
constexpr u32 kMostNative = 16u << 20;

struct LoadReport {
    bool ok = false;
    std::vector<std::string> missing;    // files not found
    std::vector<std::string> wrong_crc;  // found by name, but a different dump
    std::vector<std::string> optional_missing;  // optional files not found (the set still loads)
    std::vector<std::string> grown;  // regions grown past the PCB's by a native file (native_file())
    std::string error;
    std::string summary() const;
};

// Where to look for a set: `roms` is a zip, a folder with the set's files, or a
// folder holding <set>.zip or <set>/. Clones also look in their parent's.
FileSource sources_for(const SetDef &set, const std::filesystem::path &roms);

// Loads every ROM of the set into its regions, checking CRCs. A file found by
// name with a different CRC still loads (reported in wrong_crc); missing files
// fail the load, except optional ones (left zero, reported in optional_missing).
LoadReport load(const SetDef &set, const FileSource &files, LoadedSet &out);

}  // namespace tad::romset
