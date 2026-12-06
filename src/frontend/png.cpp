// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/png.h"

#include <algorithm>
#include <cstdio>
#include <string>

#include "romset/crc32.h"

namespace tad::frontend {

namespace {

void put32(std::vector<u8> &v, u32 x) {
    v.push_back(static_cast<u8>(x >> 24));
    v.push_back(static_cast<u8>(x >> 16));
    v.push_back(static_cast<u8>(x >> 8));
    v.push_back(static_cast<u8>(x));
}

void chunk(std::vector<u8> &out, const char *type, const std::vector<u8> &data) {
    put32(out, static_cast<u32>(data.size()));
    std::vector<u8> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    put32(out, romset::crc32(body));
}

bool write_file(const std::filesystem::path &path, const std::vector<u8> &data) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::FILE *f = std::fopen(path.string().c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    return std::fclose(f) == 0 && ok;
}

}  // namespace

bool write_png(const std::filesystem::path &path, int width, int height, const u32 *pixels) {
    // Raw scanlines (filter 0, RGB), stored in uncompressed deflate blocks.
    std::vector<u8> raw;
    raw.reserve(static_cast<size_t>(height) * (1 + width * 3));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        for (int x = 0; x < width; ++x) {
            const u32 p = pixels[y * width + x];
            raw.push_back(static_cast<u8>(p >> 16));
            raw.push_back(static_cast<u8>(p >> 8));
            raw.push_back(static_cast<u8>(p));
        }
    }
    std::vector<u8> z = {0x78, 0x01};
    size_t pos = 0;
    do {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + n == raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(static_cast<u8>(n));
        z.push_back(static_cast<u8>(n >> 8));
        z.push_back(static_cast<u8>(~n));
        z.push_back(static_cast<u8>(~n >> 8));
        z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    } while (pos < raw.size());
    u32 a = 1, b = 0;
    for (u8 c : raw) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    put32(z, (b << 16) | a);

    std::vector<u8> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    std::vector<u8> ihdr;
    put32(ihdr, static_cast<u32>(width));
    put32(ihdr, static_cast<u32>(height));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});  // 8-bit RGB
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return write_file(path, out);
}

bool write_wav(const std::filesystem::path &path, int rate, const std::vector<s16> &samples) {
    std::vector<u8> out;
    auto le32 = [&](u32 x) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<u8>(x >> (8 * i)));
    };
    auto le16 = [&](u16 x) {
        out.push_back(static_cast<u8>(x));
        out.push_back(static_cast<u8>(x >> 8));
    };
    const u32 bytes = static_cast<u32>(samples.size() * 2);
    out.insert(out.end(), {'R', 'I', 'F', 'F'});
    le32(36 + bytes);
    out.insert(out.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    le32(16);
    le16(1);  // PCM
    le16(1);  // mono
    le32(static_cast<u32>(rate));
    le32(static_cast<u32>(rate) * 2);
    le16(2);
    le16(16);
    out.insert(out.end(), {'d', 'a', 't', 'a'});
    le32(bytes);
    for (s16 s : samples) le16(static_cast<u16>(s));
    return write_file(path, out);
}

}  // namespace tad::frontend
