// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/png.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "romset/crc32.h"
#include "romset/inflate.h"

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
    // By the path itself, not its narrow string: on Windows that is in the
    // ANSI code page, and a folder with other letters in its name (ı, ş)
    // would not open.
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    f.close();
    return !f.fail();
}

}  // namespace

bool write_png(const std::filesystem::path &path, int width, int height, const u32 *pixels, bool alpha) {
    // Raw scanlines (filter 0, RGB or RGBA), stored in uncompressed deflate blocks.
    std::vector<u8> raw;
    raw.reserve(static_cast<size_t>(height) * (1 + width * (alpha ? 4 : 3)));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        for (int x = 0; x < width; ++x) {
            const u32 p = pixels[y * width + x];
            raw.push_back(static_cast<u8>(p >> 16));
            raw.push_back(static_cast<u8>(p >> 8));
            raw.push_back(static_cast<u8>(p));
            if (alpha) raw.push_back(static_cast<u8>(p >> 24));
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
    ihdr.insert(ihdr.end(), {8, static_cast<u8>(alpha ? 6 : 2), 0, 0, 0});  // 8-bit RGB(A)
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return write_file(path, out);
}

namespace {

u32 be32(const u8 *p) { return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3]; }

u8 paeth(int a, int b, int c) {
    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return static_cast<u8>(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

}  // namespace

bool read_png(const std::filesystem::path &path, int &width, int &height, std::vector<u32> &pixels,
              std::string &error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "couldn't open " + path.string();
        return false;
    }
    const std::vector<u8> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    static const u8 kSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (data.size() < 8 || !std::equal(kSig, kSig + 8, data.begin())) {
        error = path.string() + " is not a PNG";
        return false;
    }
    u32 w = 0, h = 0;
    int depth = 0, type = -1, interlace = 0;
    std::vector<u8> idat;
    std::vector<u32> plte;
    std::vector<u8> trns;
    for (size_t pos = 8; pos + 12 <= data.size();) {
        const u32 len = be32(&data[pos]);
        if (len > data.size() - pos - 12) break;
        const std::string t(reinterpret_cast<const char *>(&data[pos + 4]), 4);
        const u8 *c = &data[pos + 8];
        if (t == "IHDR" && len >= 13) {
            w = be32(c);
            h = be32(c + 4);
            depth = c[8];
            type = c[9];
            interlace = c[12];
        } else if (t == "PLTE") {
            for (u32 i = 0; i + 2 < len; i += 3) plte.push_back((u32(c[i]) << 16) | (u32(c[i + 1]) << 8) | c[i + 2]);
        } else if (t == "tRNS") {
            trns.assign(c, c + len);
        } else if (t == "IDAT") {
            idat.insert(idat.end(), c, c + len);
        } else if (t == "IEND") {
            break;
        }
        pos += 12 + len;
    }
    const int channels = type == 0 ? 1 : type == 2 ? 3 : type == 3 ? 1 : type == 4 ? 2 : type == 6 ? 4 : 0;
    if (!channels || w == 0 || h == 0 || w > 16384 || h > 16384 || interlace ||
        !(depth == 8 || ((type == 0 || type == 3) && (depth == 1 || depth == 2 || depth == 4)))) {
        error = path.string() + ": this kind of PNG isn't supported (use 8-bit RGB, RGBA or indexed, not interlaced)";
        return false;
    }
    const size_t stride = (static_cast<size_t>(w) * channels * depth + 7) / 8;
    std::vector<u8> raw;
    if (idat.size() < 6 || !romset::inflate({idat.data() + 2, idat.size() - 6}, raw, (stride + 1) * h) ||
        raw.size() < (stride + 1) * h) {
        error = path.string() + " is damaged";
        return false;
    }
    const size_t bpp = std::max<size_t>(1, static_cast<size_t>(channels) * depth / 8);
    std::vector<u8> prev(stride, 0), line(stride);
    pixels.assign(static_cast<size_t>(w) * h, 0);
    for (u32 y = 0; y < h; ++y) {
        const u8 *in = &raw[y * (stride + 1)];
        const u8 filter = in[0];
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= bpp ? line[i - bpp] : 0, b = prev[i], cc = i >= bpp ? prev[i - bpp] : 0;
            const u8 x = in[1 + i];
            switch (filter) {
            case 0: line[i] = x; break;
            case 1: line[i] = static_cast<u8>(x + a); break;
            case 2: line[i] = static_cast<u8>(x + b); break;
            case 3: line[i] = static_cast<u8>(x + ((a + b) >> 1)); break;
            case 4: line[i] = static_cast<u8>(x + paeth(a, b, cc)); break;
            default: error = path.string() + " is damaged"; return false;
            }
        }
        for (u32 x = 0; x < w; ++x) {
            u32 argb = 0;
            if (depth < 8) {
                const size_t bit = static_cast<size_t>(x) * depth;
                const u32 v = (line[bit >> 3] >> (8 - depth - (bit & 7))) & ((1u << depth) - 1);
                if (type == 3) {
                    argb = (v < plte.size() ? plte[v] : 0) | (v < trns.size() ? u32(trns[v]) << 24 : 0xff000000u);
                } else {
                    const u32 g = v * 255 / ((1u << depth) - 1);
                    argb = 0xff000000u | (g << 16) | (g << 8) | g;
                }
            } else {
                const u8 *p = &line[static_cast<size_t>(x) * channels];
                switch (type) {
                case 0: argb = 0xff000000u | (u32(p[0]) << 16) | (u32(p[0]) << 8) | p[0]; break;
                case 2: argb = 0xff000000u | (u32(p[0]) << 16) | (u32(p[1]) << 8) | p[2]; break;
                case 3:
                    argb = (p[0] < plte.size() ? plte[p[0]] : 0) |
                           (p[0] < trns.size() ? u32(trns[p[0]]) << 24 : 0xff000000u);
                    break;
                case 4: argb = (u32(p[1]) << 24) | (u32(p[0]) << 16) | (u32(p[0]) << 8) | p[0]; break;
                default: argb = (u32(p[3]) << 24) | (u32(p[0]) << 16) | (u32(p[1]) << 8) | p[2]; break;
                }
            }
            pixels[static_cast<size_t>(y) * w + x] = argb;
        }
        std::swap(prev, line);
    }
    width = static_cast<int>(w);
    height = static_cast<int>(h);
    return true;
}

bool write_gif(const std::filesystem::path &path, int width, int height, const std::vector<GifFrame> &frames) {
    if (width <= 0 || height <= 0 || width > 0xffff || height > 0xffff || frames.empty()) return false;
    const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (const GifFrame &f : frames)
        if (f.pixels.size() != n) return false;
    // One palette for all: index 0 transparent, then the colours, made
    // coarser till they fit.
    std::vector<u32> colours;
    u32 mask = 0xffffff;
    for (u32 drop : {0xffffffu, 0xfefefeu, 0xfcfcfcu, 0xf8f8f8u, 0xf0f0f0u, 0xe0e0e0u, 0xc0c0c0u}) {
        mask = drop;
        colours.clear();
        for (const GifFrame &f : frames) {
            for (u32 px : f.pixels)
                if (px >> 24) colours.push_back(px & mask);
            std::sort(colours.begin(), colours.end());
            colours.erase(std::unique(colours.begin(), colours.end()), colours.end());
            if (colours.size() > 255) break;
        }
        if (colours.size() <= 255) break;
    }
    if (colours.size() > 255) colours.resize(255);
    int bits = 1;
    while ((1u << bits) < colours.size() + 1) ++bits;
    std::vector<u8> out;
    auto le16 = [&](int x) {
        out.push_back(static_cast<u8>(x));
        out.push_back(static_cast<u8>(x >> 8));
    };
    out.insert(out.end(), {'G', 'I', 'F', '8', '9', 'a'});
    le16(width);
    le16(height);
    out.push_back(static_cast<u8>(0xf0 | (bits - 1)));  // a global table of 2^bits colours
    out.push_back(0);
    out.push_back(0);
    for (u32 i = 0; i < (1u << bits); ++i) {
        const u32 c = i && i <= colours.size() ? colours[i - 1] : 0;
        out.insert(out.end(), {static_cast<u8>(c >> 16), static_cast<u8>(c >> 8), static_cast<u8>(c)});
    }
    // Loop for ever.
    out.insert(out.end(), {0x21, 0xff, 0x0b, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 0x03, 0x01, 0x00, 0x00, 0x00});
    const int min_code = std::max(bits, 2);
    const u32 clear = 1u << min_code;
    std::vector<u16> tree(4096 * 256);
    std::vector<u8> index(n);
    for (const GifFrame &f : frames) {
        for (size_t i = 0; i < n; ++i) {
            const u32 px = f.pixels[i];
            if (!(px >> 24)) {
                index[i] = 0;
                continue;
            }
            const auto it = std::lower_bound(colours.begin(), colours.end(), px & mask);
            index[i] = static_cast<u8>(it == colours.end() || *it != (px & mask) ? 0 : 1 + (it - colours.begin()));
        }
        // Each frame whole, its place cleared after it (disposal 2).
        out.insert(out.end(), {0x21, 0xf9, 0x04, static_cast<u8>((2 << 2) | 1)});
        le16(std::clamp(f.delay, 2, 0xffff));
        out.insert(out.end(), {0x00, 0x00, 0x2c});
        le16(0);
        le16(0);
        le16(width);
        le16(height);
        out.push_back(0);
        out.push_back(static_cast<u8>(min_code));
        // LZW, its codes packed from the low bit, in blocks of up to 255.
        std::vector<u8> data;
        u32 acc = 0;
        int have = 0, size = min_code + 1;
        auto put = [&](u32 code, int width_bits) {
            acc |= code << have;
            have += width_bits;
            while (have >= 8) {
                data.push_back(static_cast<u8>(acc));
                acc >>= 8;
                have -= 8;
            }
        };
        std::fill(tree.begin(), tree.end(), 0);
        u32 max_code = clear + 1;
        put(clear, size);
        int cur = -1;
        for (size_t i = 0; i < n; ++i) {
            const u8 px = index[i];
            if (cur < 0) {
                cur = px;
                continue;
            }
            if (const u16 next = tree[static_cast<size_t>(cur) * 256 + px]) {
                cur = next;
                continue;
            }
            put(static_cast<u32>(cur), size);
            tree[static_cast<size_t>(cur) * 256 + px] = static_cast<u16>(++max_code);
            if (max_code >= (1u << size)) ++size;
            if (max_code == 4095) {
                put(clear, size);
                std::fill(tree.begin(), tree.end(), 0);
                size = min_code + 1;
                max_code = clear + 1;
            }
            cur = px;
        }
        put(static_cast<u32>(cur), size);
        put(clear, size);
        put(clear + 1, min_code + 1);
        if (have > 0) data.push_back(static_cast<u8>(acc));
        for (size_t at = 0; at < data.size(); at += 255) {
            const size_t len = std::min<size_t>(255, data.size() - at);
            out.push_back(static_cast<u8>(len));
            out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(at), data.begin() + static_cast<std::ptrdiff_t>(at + len));
        }
        out.push_back(0);
    }
    out.push_back(0x3b);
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
