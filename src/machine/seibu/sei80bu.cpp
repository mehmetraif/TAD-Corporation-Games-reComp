// SPDX-License-Identifier: GPL-3.0-or-later
#include "machine/seibu/sei80bu.h"

namespace tad::seibu {

u8 sei80bu_data(u16 a, u8 src) {
    if (bit(a, 9) && bit(a, 8)) src ^= 0x80;
    if (bit(a, 11) && bit(a, 4) && bit(a, 1)) src ^= 0x40;
    if (bit(a, 11) && !bit(a, 8) && bit(a, 1)) src ^= 0x04;
    if (bit(a, 13) && !bit(a, 6) && bit(a, 4)) src ^= 0x02;
    if (!bit(a, 11) && bit(a, 9) && bit(a, 2)) src ^= 0x01;
    if (bit(a, 13) && bit(a, 4)) src = bitswap8(src, 7, 6, 5, 4, 3, 2, 0, 1);
    if (bit(a, 8) && bit(a, 4)) src = bitswap8(src, 7, 6, 5, 4, 2, 3, 1, 0);
    return src;
}

u8 sei80bu_opcode(u16 a, u8 src) {
    if (bit(a, 9) && bit(a, 8)) src ^= 0x80;
    if (bit(a, 11) && bit(a, 4) && bit(a, 1)) src ^= 0x40;
    if (!bit(a, 13) && bit(a, 12)) src ^= 0x20;
    if (!bit(a, 6) && bit(a, 1)) src ^= 0x10;
    if (!bit(a, 12) && bit(a, 2)) src ^= 0x08;
    if (bit(a, 11) && !bit(a, 8) && bit(a, 1)) src ^= 0x04;
    if (bit(a, 13) && !bit(a, 6) && bit(a, 4)) src ^= 0x02;
    if (!bit(a, 11) && bit(a, 9) && bit(a, 2)) src ^= 0x01;
    if (bit(a, 13) && bit(a, 4)) src = bitswap8(src, 7, 6, 5, 4, 3, 2, 0, 1);
    if (bit(a, 8) && bit(a, 4)) src = bitswap8(src, 7, 6, 5, 4, 2, 3, 1, 0);
    if (bit(a, 12) && bit(a, 9)) src = bitswap8(src, 7, 6, 4, 5, 3, 2, 1, 0);
    if (bit(a, 11) && !bit(a, 6)) src = bitswap8(src, 6, 7, 5, 4, 3, 2, 1, 0);
    return src;
}

}  // namespace tad::seibu
