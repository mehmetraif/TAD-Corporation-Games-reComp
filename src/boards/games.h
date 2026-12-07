// SPDX-License-Identifier: GPL-3.0-or-later
// Every ROM set this project knows, and the board that plays each.
#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "boards/game.h"
#include "romset/romset.h"

namespace tad {

std::span<const romset::SetDef *const> all_sets();
const romset::SetDef *find_set(std::string_view name);

// Picks the set the user means: by name (`set_name`, or the zip's/folder's
// name), else by the CRCs of the files found at `roms`. A set named whose
// files aren't all there gives way to another set of the same game whose
// files are (bloodbro with the Japanese ROMs: bloodbroja).
const romset::SetDef *identify_set(const std::filesystem::path &roms, std::string_view set_name);

// Builds the runtime for a loaded set; nullptr (with `error`) if none can.
std::unique_ptr<Game> create_game(romset::LoadedSet &set, std::string &error);

}  // namespace tad
