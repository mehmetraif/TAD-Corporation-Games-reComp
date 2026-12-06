// SPDX-License-Identifier: GPL-3.0-or-later
#include "boards/games.h"

#include <algorithm>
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

const romset::SetDef *identify_set(const std::filesystem::path &roms, std::string_view set_name) {
    if (!set_name.empty()) return find_set(set_name);

    // cabalus.zip or a folder named cabalus/
    std::filesystem::path p = roms;
    if (!p.has_filename()) p = p.parent_path();
    if (const romset::SetDef *s = find_set(p.stem().string())) return s;

    // A folder holding <set>.zip or <set>/: the first such set.
    std::error_code ec;
    if (std::filesystem::is_directory(roms, ec)) {
        for (const romset::SetDef *s : kSets) {
            if (std::filesystem::exists(roms / (std::string(s->name) + ".zip"), ec) ||
                std::filesystem::is_directory(roms / s->name, ec))
                return s;
        }
    }

    // Otherwise the first set whose files are all there, by CRC; failing
    // that, the one with most of them (its load then reports what is missing).
    std::vector<u64> sizes;
    for (const romset::SetDef *s : kSets)
        for (const romset::Rom &r : s->roms)
            if (std::find(sizes.begin(), sizes.end(), r.size) == sizes.end()) sizes.push_back(r.size);
    const romset::SetDef *best = nullptr;
    double best_score = 0;
    for (const romset::SetDef *s : kSets) {
        const romset::FileSource src = romset::sources_for(*s, roms);
        const std::vector<u32> crcs = src.all_crcs(&sizes);
        const std::unordered_set<u32> have(crcs.begin(), crcs.end());
        size_t found = 0;
        for (const romset::Rom &r : s->roms) found += have.count(r.crc);
        if (found == s->roms.size()) return s;
        const double score = s->roms.empty() ? 0 : static_cast<double>(found) / s->roms.size();
        if (score > best_score) {
            best_score = score;
            best = s;
        }
    }
    return best;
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
