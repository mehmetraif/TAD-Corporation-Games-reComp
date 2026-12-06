// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <span>

#include "common/types.h"

namespace tad::romset {

u32 crc32(std::span<const u8> data, u32 crc = 0);

}  // namespace tad::romset
