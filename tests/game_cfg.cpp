// SPDX-License-Identifier: GPL-3.0-or-later
// games/<id>/game.cfg from the set table: what OSD/OS's Arcade reads of a
// release to know which sets it plays (OSD/OS's scripts/make-recomp-sets.py,
// at the release's tag). A file for each parent set's program: the set, its
// files with their CRC-32 (optional ones left out: a dump without them
// plays), the players, the buttons, the board and its picture, and its
// clones as other_set lines (their program files, and their graphics where
// they aren't the parent's), which that program plays too (it takes the set
// whose files are there: identify_set()). A clone whose sound program or
// samples aren't the parent's (by CRC-32) has a file of its own, as OSD/OS
// checks those for a game's every set. A file is "name:crc", a space in its
// name an underscore (tokip's "8 3-m": 8_3-m), as the lists split at spaces;
// OSD/OS finds an archive's files by their CRC-32.
//
//   game_cfg --write <games folder>   writes them (and nothing else there)
//   game_cfg --check <games folder>   fails where they aren't what it writes
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "boards/games.h"

using namespace tad;
namespace fs = std::filesystem;

namespace {

// Which of OSD/OS's lists a region's files go in: the 68000's and the
// other main processors' programs, the sound processor's, the sound chips'
// samples, and the rest (tiles, sprites, colour PROMs) graphics.
std::string_view list_of(std::string_view region) {
    if (region == "maincpu" || region == "cpua" || region == "cpub" || region == "cpuc") return "program";
    if (region == "audiocpu") return "sound_program";
    if (region == "oki" || region == "adpcm1" || region == "adpcm2") return "samples";
    return "graphics";
}

// The game's buttons, as each board reads buttons 1 to 3 (the third only
// where the game uses one).
const char *buttons_of(std::string_view board) {
    if (board == "bloodbro") return "Fire | Roll | Dynamite";
    if (board == "cabal") return "Fire | Grenade";
    if (board == "toki") return "Fire | Jump";
    return "Button 1 | Button 2";
}

// A list's files, "name:crc ..." (optional ones left out).
std::string files_of(const romset::SetDef &def, std::string_view list) {
    std::string files;
    for (const romset::Rom &rom : def.roms) {
        if (rom.optional || list_of(rom.region) != list) continue;
        char crc[9];
        std::snprintf(crc, sizeof crc, "%08x", rom.crc);
        std::string name = rom.name;
        std::replace(name.begin(), name.end(), ' ', '_');
        files += (files.empty() ? "" : " ") + name + ":" + crc;
    }
    return files;
}

// A list's CRC-32s, in order.
std::vector<u32> crcs_of(const romset::SetDef &def, std::string_view list) {
    std::vector<u32> crcs;
    for (const romset::Rom &rom : def.roms)
        if (!rom.optional && list_of(rom.region) == list) crcs.push_back(rom.crc);
    return crcs;
}

// Whether OSD/OS can check the clone as one of the parent's sets: the same
// sound program and samples.
bool folds_into(const romset::SetDef &clone, const romset::SetDef &parent) {
    return crcs_of(clone, "sound_program") == crcs_of(parent, "sound_program") &&
           crcs_of(clone, "samples") == crcs_of(parent, "samples");
}

std::string game_cfg(const romset::SetDef &def, std::string &error) {
    // The picture as the board gives it, from a board made on zeros.
    romset::LoadedSet zeros;
    zeros.def = &def;
    for (const romset::Region &r : def.regions) zeros.regions[r.name] = std::vector<u8>(r.size, 0);
    const std::unique_ptr<Game> game = create_game(zeros, error);
    if (!game) return {};
    const VideoInfo video = game->video();
    std::string name = def.title;
    if (const size_t paren = name.find(" ("); paren != std::string::npos) name.resize(paren);

    std::ostringstream out;
    out << "# " << def.name << ": made by tests/game_cfg.cpp from the set table; not to be edited by hand.\n";
    out << "id = " << def.name << "\n";
    out << "name = " << name << "\n";
    out << "rom_set = " << def.name << "\n";
    if (def.parent) out << "rom_parent = " << def.parent << "\n";
    out << "rom_name = " << def.title << "\n";
    out << "hardware = " << def.board << "\n";
    out << "players = 2\n";
    out << "buttons = " << buttons_of(def.board) << "\n";
    char refresh[32];
    std::snprintf(refresh, sizeof refresh, "%.6f", video.refresh_hz);
    out << "screen_width = " << video.width << "\n";
    out << "screen_height = " << video.height << "\n";
    out << "refresh = " << refresh << "\n";
    for (const char *list : {"program", "sound_program", "graphics", "samples"}) {
        const std::string files = files_of(def, list);
        if (!files.empty()) out << list << " = " << files << "\n";
    }
    // Its clones it plays: set | name | program | key (none) [| graphics].
    if (!def.parent) {
        for (const romset::SetDef *clone : all_sets()) {
            if (!clone->parent || std::string_view(clone->parent) != def.name || !folds_into(*clone, def)) continue;
            out << "other_set = " << clone->name << " | " << clone->title << " | " << files_of(*clone, "program")
                << " |";
            if (crcs_of(*clone, "graphics") != crcs_of(def, "graphics")) out << " | " << files_of(*clone, "graphics");
            out << "\n";
        }
    }
    return out.str();
}

std::string read_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

}  // namespace

int main(int argc, char **argv) {
    const std::string_view mode = argc == 3 ? argv[1] : "";
    if (mode != "--write" && mode != "--check") {
        std::fprintf(stderr, "usage: %s --write|--check <games folder>\n", argv[0]);
        return 2;
    }
    const fs::path folder = argv[2];
    int failures = 0;
    std::set<std::string> names;
    for (const romset::SetDef *def : all_sets()) {
        if (def->parent) {
            const romset::SetDef *parent = find_set(def->parent);
            if (parent && folds_into(*def, *parent)) continue;  // an other_set of its parent's
        }
        std::string error;
        const std::string text = game_cfg(*def, error);
        if (text.empty()) {
            std::fprintf(stderr, "FAIL: %s: %s\n", def->name, error.c_str());
            ++failures;
            continue;
        }
        names.insert(def->name);
        const fs::path path = folder / def->name / "game.cfg";
        if (mode == "--write") {
            fs::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary) << text;
        } else if (read_file(path) != text) {
            std::fprintf(stderr, "FAIL: %s is not what game_cfg --write makes\n", path.string().c_str());
            ++failures;
        }
    }
    // No folder of a set the table no longer has.
    std::error_code ec;
    for (const fs::directory_entry &e : fs::directory_iterator(folder, ec)) {
        if (!e.is_directory() || names.count(e.path().filename().string())) continue;
        if (mode == "--write") {
            fs::remove_all(e.path());
        } else {
            std::fprintf(stderr, "FAIL: %s is no set's\n", e.path().string().c_str());
            ++failures;
        }
    }
    if (mode == "--check" && ec) {
        std::fprintf(stderr, "FAIL: %s: %s\n", folder.string().c_str(), ec.message().c_str());
        ++failures;
    }
    std::printf("%s: %zu games%s\n", folder.string().c_str(), names.size(), failures ? ", FAILED" : "");
    return failures ? 1 : 0;
}
