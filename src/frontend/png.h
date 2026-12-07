// SPDX-License-Identifier: GPL-3.0-or-later
// Writing screenshots (PNG) and sound captures (WAV).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "common/types.h"

namespace tad::frontend {

// `pixels` are XRGB8888, `width` x `height`; with `alpha`, ARGB8888 written
// with its alpha channel.
bool write_png(const std::filesystem::path &path, int width, int height, const u32 *pixels, bool alpha = false);

// Reads a PNG (not interlaced; greyscale, RGB, palette, with or without
// alpha, 8 bits a channel or fewer) into ARGB8888 pixels.
bool read_png(const std::filesystem::path &path, int &width, int &height, std::vector<u32> &pixels,
              std::string &error);

// 16-bit mono PCM.
bool write_wav(const std::filesystem::path &path, int rate, const std::vector<s16> &samples);

}  // namespace tad::frontend
