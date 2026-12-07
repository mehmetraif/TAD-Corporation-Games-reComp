// SPDX-License-Identifier: GPL-3.0-or-later
// Writing screenshots (PNG), animations (GIF) and sound captures (WAV).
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

// An animation that loops, as a GIF: each frame `width` x `height` ARGB8888
// pixels (alpha 0: transparent), shown for `delay` hundredths of a second.
// Up to 255 colours in all are kept as they are; past that, colours lose
// their low bits till they fit.
struct GifFrame {
    std::vector<u32> pixels;
    int delay = 2;
};
bool write_gif(const std::filesystem::path &path, int width, int height, const std::vector<GifFrame> &frames);

// 16-bit mono PCM.
bool write_wav(const std::filesystem::path &path, int rate, const std::vector<s16> &samples);

}  // namespace tad::frontend
