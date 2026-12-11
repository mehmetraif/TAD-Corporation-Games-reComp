// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/games.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <unordered_set>
#include <vector>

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

namespace {

// What `roms` holds for each set, looked at once for each: finding which
// set a dump is asks about the same sets several times over.
class Held {
public:
    explicit Held(const std::filesystem::path &roms) : roms_(roms) {
        for (const romset::SetDef *s : kSets)
            for (const romset::Rom &r : s->roms)
                if (std::find(sizes_.begin(), sizes_.end(), r.size) == sizes_.end()) sizes_.push_back(r.size);
        of_.resize(std::size(kSets));
    }

    // How many of the set's files (those it needs) are there, by CRC.
    size_t found(const romset::SetDef &s, size_t &needed) {
        const Of &of = look(s);
        size_t found = 0;
        needed = 0;
        for (const romset::Rom &r : s.roms) {
            if (r.optional) continue;
            ++needed;
            found += of.crcs.count(r.crc);
        }
        return found;
    }

    // Whether every file the set needs is there, by CRC or else by name and
    // size: such a set loads, with a warning for the files of another CRC.
    bool there(const romset::SetDef &s) {
        const Of &of = look(s);
        for (const romset::Rom &r : s.roms)
            if (!r.optional && !of.crcs.count(r.crc) && !of.src.has_named(r.name, r.size)) return false;
        return true;
    }

private:
    struct Of {
        bool looked = false;
        romset::FileSource src;
        std::unordered_set<u32> crcs;
    };
    const Of &look(const romset::SetDef &s) {
        Of &of = of_[static_cast<size_t>(std::find(std::begin(kSets), std::end(kSets), &s) - std::begin(kSets))];
        if (!of.looked) {
            of.looked = true;
            of.src = romset::sources_for(s, roms_);
            const std::vector<u32> crcs = of.src.all_crcs(&sizes_);
            of.crcs.insert(crcs.begin(), crcs.end());
        }
        return of;
    }

    std::filesystem::path roms_;
    std::vector<u64> sizes_;  // the sizes of the sets' files: loose files of other sizes aren't read
    std::vector<Of> of_;      // as kSets
};

}  // namespace

const romset::SetDef *identify_set(const std::filesystem::path &roms, std::string_view set_name) {
    Held held(roms);
    const auto files_found = [&](const romset::SetDef &s, size_t &needed) { return held.found(s, needed); };
    const auto files_there = [&](const romset::SetDef &s) { return held.there(s); };

    // Of the sets of `of`'s game, the one with most of its files there
    // (`of` itself unless another has more): a dump of a clone with a file
    // bad or missing is still that clone, and its load says which file.
    const auto game = [](const romset::SetDef *s) { return std::string_view(s->parent ? s->parent : s->name); };
    // Before that, with no set whole by CRC: a set whose files are all there
    // by name. A mod saved as a ROM zip has other CRCs in the files it
    // changed, and then only the names tell a clone from its parent.
    const auto nearest = [&](const romset::SetDef *of) {
        if (files_there(*of)) return of;
        size_t needed = 0;
        const romset::SetDef *best = nullptr;
        size_t most = 0;
        for (const romset::SetDef *s : kSets) {
            if (s == of || game(s) != game(of) || !files_there(*s)) continue;
            if (const size_t found = files_found(*s, needed); !best || found > most) most = found, best = s;
        }
        if (best) return best;
        best = of;
        most = files_found(*of, needed);
        for (const romset::SetDef *s : kSets) {
            if (s == of || game(s) != game(of)) continue;
            if (const size_t found = files_found(*s, needed); found > most) most = found, best = s;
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
        if (!want || files_found(*want, needed) == needed) return want;
        for (const romset::SetDef *s : kSets)
            if (s != want && game(s) == game(want) && files_found(*s, needed) == needed) return s;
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
    if (named && files_found(*named, needed) == needed) return named;

    // Otherwise the first set whose files are all there, by CRC; failing
    // that, the named one's game's nearest, or the one with most of them
    // (its load then reports what is missing).
    const romset::SetDef *best = nullptr;
    double best_score = 0;
    for (const romset::SetDef *s : kSets) {
        const size_t found = files_found(*s, needed);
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
        if (!files_there(*s)) continue;
        if (const size_t found = files_found(*s, needed); !whole || found > most) most = found, whole = s;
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
