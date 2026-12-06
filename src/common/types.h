// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace tad {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s8 = std::int8_t;
using s16 = std::int16_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

constexpr bool bit(unsigned value, unsigned n) { return (value >> n) & 1u; }

// bitswap8(v, b7..b0): output bit i takes input bit named at position (7 - i)
// in the argument list, matching the convention used in hardware notes.
constexpr u8 bitswap8(u8 v, int b7, int b6, int b5, int b4, int b3, int b2, int b1, int b0) {
    return static_cast<u8>((bit(v, b7) << 7) | (bit(v, b6) << 6) | (bit(v, b5) << 5) | (bit(v, b4) << 4) |
                           (bit(v, b3) << 3) | (bit(v, b2) << 2) | (bit(v, b1) << 1) | (bit(v, b0) << 0));
}

}  // namespace tad
