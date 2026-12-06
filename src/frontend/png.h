// SPDX-License-Identifier: GPL-3.0-or-later
// Writing screenshots (PNG) and sound captures (WAV).
#pragma once

#include <filesystem>
#include <vector>

#include "common/types.h"

namespace tad::frontend {

// `pixels` are XRGB8888, `width` x `height`.
bool write_png(const std::filesystem::path &path, int width, int height, const u32 *pixels);

// 16-bit mono PCM.
bool write_wav(const std::filesystem::path &path, int rate, const std::vector<s16> &samples);

}  // namespace tad::frontend
