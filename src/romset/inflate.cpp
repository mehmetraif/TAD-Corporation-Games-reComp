// SPDX-License-Identifier: GPL-3.0-or-later
#include "romset/inflate.h"

#include <algorithm>
#include <array>

namespace tad::romset {

namespace {

struct BitReader {
    std::span<const u8> in;
    size_t pos = 0;
    u32 bitbuf = 0;
    int bitcount = 0;
    bool overrun = false;
    size_t most = 0;  // the bytes the output may hold

    u32 bits(int n) {
        while (bitcount < n) {
            u32 byte = 0;
            if (pos < in.size()) byte = in[pos++];
            else overrun = true;
            bitbuf |= byte << bitcount;
            bitcount += 8;
        }
        const u32 v = bitbuf & ((n == 32) ? 0xffffffffu : ((1u << n) - 1));
        bitbuf >>= n;
        bitcount -= n;
        return v;
    }
    void align() {
        bitbuf = 0;
        bitcount = 0;
    }
};

// Canonical Huffman decoding table (counts per length, symbols by code order).
struct Huffman {
    std::array<u16, 16> count{};
    std::array<u16, 288> symbol{};

    bool build(const u8 *lengths, int n) {
        count.fill(0);
        for (int i = 0; i < n; ++i) count[lengths[i]]++;
        count[0] = 0;
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;  // over-subscribed
        }
        std::array<u16, 16> offs{};
        for (int len = 1; len < 15; ++len) offs[len + 1] = offs[len] + count[len];
        for (int i = 0; i < n; ++i)
            if (lengths[i]) symbol[offs[lengths[i]]++] = static_cast<u16>(i);
        return true;
    }

    int decode(BitReader &br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= static_cast<int>(br.bits(1));
            const int c = count[len];
            if (code - c < first) return symbol[index + (code - first)];
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }
};

constexpr u16 kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr u8 kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr u16 kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                               193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr u8 kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool codes(BitReader &br, std::vector<u8> &out, const Huffman &lit, const Huffman &dist) {
    for (;;) {
        int sym = lit.decode(br);
        if (sym < 0 || br.overrun) return false;
        if (sym < 256) {
            if (out.size() >= br.most) return false;
            out.push_back(static_cast<u8>(sym));
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            const size_t len = kLengthBase[sym] + br.bits(kLengthExtra[sym]);
            const int dsym = dist.decode(br);
            if (dsym < 0 || dsym >= 30) return false;
            const size_t d = kDistBase[dsym] + br.bits(kDistExtra[dsym]);
            if (d > out.size() || len > br.most - out.size()) return false;
            const size_t start = out.size() - d;
            for (size_t i = 0; i < len; ++i) out.push_back(out[start + i]);
        }
    }
}

bool fixed_block(BitReader &br, std::vector<u8> &out) {
    static const auto tables = [] {
        std::pair<Huffman, Huffman> t;
        u8 lengths[288];
        int i = 0;
        for (; i < 144; ++i) lengths[i] = 8;
        for (; i < 256; ++i) lengths[i] = 9;
        for (; i < 280; ++i) lengths[i] = 7;
        for (; i < 288; ++i) lengths[i] = 8;
        t.first.build(lengths, 288);
        for (i = 0; i < 30; ++i) lengths[i] = 5;
        t.second.build(lengths, 30);
        return t;
    }();
    return codes(br, out, tables.first, tables.second);
}

bool dynamic_block(BitReader &br, std::vector<u8> &out) {
    const int nlen = static_cast<int>(br.bits(5)) + 257;
    const int ndist = static_cast<int>(br.bits(5)) + 1;
    const int ncode = static_cast<int>(br.bits(4)) + 4;
    if (nlen > 286 || ndist > 30) return false;
    static constexpr u8 order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    u8 lengths[320] = {};
    for (int i = 0; i < ncode; ++i) lengths[order[i]] = static_cast<u8>(br.bits(3));
    Huffman lencode;
    if (!lencode.build(lengths, 19)) return false;
    int index = 0;
    while (index < nlen + ndist) {
        int sym = lencode.decode(br);
        if (sym < 0 || br.overrun) return false;
        if (sym < 16) {
            lengths[index++] = static_cast<u8>(sym);
            continue;
        }
        u8 len = 0;
        int repeat = 0;
        if (sym == 16) {
            if (index == 0) return false;
            len = lengths[index - 1];
            repeat = 3 + static_cast<int>(br.bits(2));
        } else if (sym == 17) {
            repeat = 3 + static_cast<int>(br.bits(3));
        } else {
            repeat = 11 + static_cast<int>(br.bits(7));
        }
        if (index + repeat > nlen + ndist) return false;
        while (repeat--) lengths[index++] = len;
    }
    Huffman lit, dist;
    if (!lit.build(lengths, nlen) || !dist.build(lengths + nlen, ndist)) return false;
    return codes(br, out, lit, dist);
}

}  // namespace

bool inflate(std::span<const u8> in, std::vector<u8> &out, size_t size) {
    out.clear();
    // Deflate packs 1032 to 1 at best: a size past that is no size to make
    // room for (the stream ends first, and the caller sees it's short).
    out.reserve(std::min(size, in.size() * 1032 + 1032));
    BitReader br{in};
    br.most = size;
    bool last = false;
    while (!last) {
        last = br.bits(1);
        const u32 type = br.bits(2);
        if (type == 0) {
            br.align();
            if (br.pos + 4 > in.size()) return false;
            const u32 len = in[br.pos] | (in[br.pos + 1] << 8);
            const u32 nlen = in[br.pos + 2] | (in[br.pos + 3] << 8);
            br.pos += 4;
            if ((len ^ 0xffff) != nlen || br.pos + len > in.size() || len > br.most - out.size()) return false;
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(br.pos),
                       in.begin() + static_cast<std::ptrdiff_t>(br.pos + len));
            br.pos += len;
        } else if (type == 1) {
            if (!fixed_block(br, out)) return false;
        } else if (type == 2) {
            if (!dynamic_block(br, out)) return false;
        } else {
            return false;
        }
        if (br.overrun) return false;
    }
    return true;
}

}  // namespace tad::romset
