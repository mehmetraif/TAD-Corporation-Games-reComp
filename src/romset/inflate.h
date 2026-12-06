// SPDX-License-Identifier: GPL-3.0-or-later
// DEFLATE (RFC 1951) decoder, for ROM sets kept in zip files.
#pragma once

#include <span>
#include <vector>

#include "common/types.h"

namespace tad::romset {

// Decodes a raw deflate stream. `expected_size` is a capacity hint.
// Returns false on malformed data.
bool inflate(std::span<const u8> in, std::vector<u8> &out, size_t expected_size = 0);

}  // namespace tad::romset
