// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/games.h"

#include <algorithm>
#include <string>
#include <unordered_set>

#include "boards/bloodbro/bloodbro.h"
#include "boards/cabal/cabal.h"
#include "boards/exzisus/exzisus.h"
#include "boards/toki/toki.h"

namespace tad {

namespace {

// Parents first: when several sets are complete (a merged zip), the parent wins.
const romset::SetDef *const kSets[] = {
    &cabal::kSetCabal,   &cabal::kSetCabala,  &cabal::kSetCabalukj,
    &cabal::kSetCabaluk, &cabal::kSetCabalus, &cabal::kSetCabalus2,
    &toki::kSetToki,     &toki::kSetTokiu,    &toki::kSetTokip,
    &toki::kSetTokia,    &toki::kSetTokiua,   &toki::kSetJuju,
    &bloodbro::kSetBloodbro, &bloodbro::kSetBloodbroj, &bloodbro::kSetBloodbroja,
    &bloodbro::kSetBloodbrou, &bloodbro::kSetBloodbrok,
    &exzisus::kSetExzisus, &exzisus::kSetExzisusa, &exzisus::kSetExzisust,
};

}  // namespace

std::span<const romset::SetDef *const> all_sets() { return kSets; }

const romset::SetDef *find_set(std::string_view name) {
    for (const romset::SetDef *s : kSets)
        if (name == s->name) return s;
    return nullptr;
}

// How many of the set's files (those it needs) `roms` holds, by CRC.
static size_t files_found(const romset::SetDef &s, const std::filesystem::path &roms, const std::vector<u64> &sizes,
                          size_t &needed) {
    const romset::FileSource src = romset::sources_for(s, roms);
    const std::vector<u32> crcs = src.all_crcs(&sizes);
    const std::unordered_set<u32> have(crcs.begin(), crcs.end());
    size_t found = 0;
    needed = 0;
    for (const romset::Rom &r : s.roms) {
        if (r.optional) continue;
        ++needed;
        found += have.count(r.crc);
    }
    return found;
}

// Whether every file the set needs is there, by CRC or else by name and
// size: such a set loads, with a warning for the files of another CRC.
static bool files_there(const romset::SetDef &s, const std::filesystem::path &roms, const std::vector<u64> &sizes) {
    const romset::FileSource src = romset::sources_for(s, roms);
    const std::vector<u32> crcs = src.all_crcs(&sizes);
    const std::unordered_set<u32> have(crcs.begin(), crcs.end());
    for (const romset::Rom &r : s.roms)
        if (!r.optional && !have.count(r.crc) && !src.has_named(r.name, r.size)) return false;
    return true;
}

const romset::SetDef *identify_set(const std::filesystem::path &roms, std::string_view set_name) {
    std::vector<u64> sizes;
    for (const romset::SetDef *s : kSets)
        for (const romset::Rom &r : s->roms)
            if (std::find(sizes.begin(), sizes.end(), r.size) == sizes.end()) sizes.push_back(r.size);

    // Of the sets of `of`'s game, the one with most of its files there
    // (`of` itself unless another has more): a dump of a clone with a file
    // bad or missing is still that clone, and its load says which file.
    const auto game = [](const romset::SetDef *s) { return std::string_view(s->parent ? s->parent : s->name); };
    // Before that, with no set whole by CRC: a set whose files are all there
    // by name. A mod saved as a ROM zip has other CRCs in the files it
    // changed, and then only the names tell a clone from its parent.
    const auto nearest = [&](const romset::SetDef *of) {
        if (files_there(*of, roms, sizes)) return of;
        size_t needed = 0;
        const romset::SetDef *best = nullptr;
        size_t most = 0;
        for (const romset::SetDef *s : kSets) {
            if (s == of || game(s) != game(of) || !files_there(*s, roms, sizes)) continue;
            if (const size_t found = files_found(*s, roms, sizes, needed); !best || found > most) most = found, best = s;
        }
        if (best) return best;
        best = of;
        most = files_found(*of, roms, sizes, needed);
        for (const romset::SetDef *s : kSets) {
            if (s == of || game(s) != game(of)) continue;
            if (const size_t found = files_found(*s, roms, sizes, needed); found > most) most = found, best = s;
        }
        return best;
    };

    // A set by name (--game, or a per-game program's name: bloodbro.exe):
    // when its files aren't all there but another set of the same game's
    // are (bloodbro.exe with the Japanese ROMs), that one; with none whole,
    // the nearest of them.
    if (!set_name.empty()) {
        const romset::SetDef *want = find_set(set_name);
        size_t needed = 0;
        if (!want || files_found(*want, roms, sizes, needed) == needed) return want;
        for (const romset::SetDef *s : kSets)
            if (s != want && game(s) == game(want) && files_found(*s, roms, sizes, needed) == needed) return s;
        return nearest(want);
    }

    // cabalus.zip or a folder named cabalus/, or a folder holding <set>.zip
    // or <set>/: that set, if its files are there. A zip named after a set
    // can hold a clone's files (bloodbro.zip with the Japanese ROMs): then
    // the set the files are from, found by CRC below.
    const romset::SetDef *named = nullptr;
    std::filesystem::path p = roms;
    if (!p.has_filename()) p = p.parent_path();
    const std::string stem = p.stem().string();
    named = find_set(stem);
    // tadedit's Save as ROM names a zip <set>-<mod>-<version>.zip.
    if (!named && stem.find('-') != std::string::npos) named = find_set(stem.substr(0, stem.find('-')));
    std::error_code ec;
    if (!named && std::filesystem::is_directory(roms, ec)) {
        for (const romset::SetDef *s : kSets) {
            if (std::filesystem::exists(roms / (std::string(s->name) + ".zip"), ec) ||
                std::filesystem::is_directory(roms / s->name, ec)) {
                named = s;
                break;
            }
        }
    }
    size_t needed = 0;
    if (named && files_found(*named, roms, sizes, needed) == needed) return named;

    // Otherwise the first set whose files are all there, by CRC; failing
    // that, the named one's game's nearest, or the one with most of them
    // (its load then reports what is missing).
    const romset::SetDef *best = nullptr;
    double best_score = 0;
    for (const romset::SetDef *s : kSets) {
        const size_t found = files_found(*s, roms, sizes, needed);
        if (found == needed) return s;
        const double score = needed ? static_cast<double>(found) / static_cast<double>(needed) : 0;
        if (score > best_score) {
            best_score = score;
            best = s;
        }
    }
    if (named) return nearest(named);
    // A zip under a name of its own: the set whose files are all there by
    // name, of several the one with most by CRC.
    const romset::SetDef *whole = nullptr;
    size_t most = 0;
    for (const romset::SetDef *s : kSets) {
        if (!files_there(*s, roms, sizes)) continue;
        if (const size_t found = files_found(*s, roms, sizes, needed); !whole || found > most) most = found, whole = s;
    }
    return whole ? whole : best;
}

std::unique_ptr<Game> create_game(romset::LoadedSet &set, std::string &error) {
    if (!set.def) {
        error = "no ROM set loaded";
        return nullptr;
    }
    const std::string_view board = set.def->board;
    if (board == "cabal") return cabal::create(set, error);
    if (board == "toki") return toki::create(set, error);
    if (board == "bloodbro") return bloodbro::create(set, error);
    if (board == "exzisus") return exzisus::create(set, error);
    error = "no runtime for board '" + std::string(board) + "'";
    return nullptr;
}

}  // namespace tad
