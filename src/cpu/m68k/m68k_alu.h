// SPDX-License-Identifier: GPL-3.0-or-later
// 68000 arithmetic and flag semantics, shared by the interpreter and by code
// the recompiler generates: one definition of what each operation does.
#pragma once

#include "cpu/m68k/m68k.h"

namespace tad::m68k::alu {

constexpr u32 mask(int size) { return size == 1 ? 0xffu : size == 2 ? 0xffffu : 0xffffffffu; }
constexpr u32 msb(int size) { return size == 1 ? 0x80u : size == 2 ? 0x8000u : 0x80000000u; }
constexpr u32 sext(u32 v, int size) {
    return size == 1 ? static_cast<u32>(static_cast<s32>(static_cast<s8>(v)))
         : size == 2 ? static_cast<u32>(static_cast<s32>(static_cast<s16>(v)))
                     : v;
}

inline void set_nz(Registers &r, u32 v, int size) {
    v &= mask(size);
    r.n = (v & msb(size)) != 0;
    r.z = v == 0;
}

// N and Z from the result, V and C cleared (MOVE, AND, OR, EOR, NOT, TST...).
inline void logic(Registers &r, u32 v, int size) {
    set_nz(r, v, size);
    r.v = 0;
    r.c = 0;
}

// d + s (+ X for ADDX). ADDX only clears Z, never sets it.
inline u32 add(Registers &r, u32 s, u32 d, int size, bool extend) {
    const u32 m = mask(size), sb = msb(size);
    s &= m;
    d &= m;
    const u64 full = static_cast<u64>(d) + s + (extend ? r.x : 0);
    const u32 res = static_cast<u32>(full) & m;
    r.c = r.x = (full > m);
    r.v = ((s ^ res) & (d ^ res) & sb) != 0;
    r.n = (res & sb) != 0;
    if (extend) {
        if (res) r.z = 0;
    } else {
        r.z = res == 0;
    }
    return res;
}

// d - s (- X for SUBX/NEGX). SUBX/NEGX only clear Z, never set it.
inline u32 sub(Registers &r, u32 s, u32 d, int size, bool extend) {
    const u32 m = mask(size), sb = msb(size);
    s &= m;
    d &= m;
    const u64 subtrahend = static_cast<u64>(s) + (extend ? r.x : 0);
    const u32 res = static_cast<u32>(static_cast<u64>(d) - subtrahend) & m;
    r.c = r.x = subtrahend > d;
    r.v = ((s ^ d) & (res ^ d) & sb) != 0;
    r.n = (res & sb) != 0;
    if (extend) {
        if (res) r.z = 0;
    } else {
        r.z = res == 0;
    }
    return res;
}

// Flags of d - s; X is unaffected.
inline void cmp(Registers &r, u32 s, u32 d, int size) {
    const u8 x = r.x;
    sub(r, s, d, size, false);
    r.x = x;
}

inline bool cond(const Registers &r, unsigned cc) {
    switch (cc & 15) {
    case 0: return true;                                // T
    case 1: return false;                               // F
    case 2: return !r.c && !r.z;                        // HI
    case 3: return r.c || r.z;                          // LS
    case 4: return !r.c;                                // CC
    case 5: return r.c;                                 // CS
    case 6: return !r.z;                                // NE
    case 7: return r.z;                                 // EQ
    case 8: return !r.v;                                // VC
    case 9: return r.v;                                 // VS
    case 10: return !r.n;                               // PL
    case 11: return r.n;                                // MI
    case 12: return r.n == r.v;                         // GE
    case 13: return r.n != r.v;                         // LT
    case 14: return !r.z && r.n == r.v;                 // GT
    default: return r.z || r.n != r.v;                  // LE
    }
}

// Decimal arithmetic with the 68000's undocumented N and V results, after
// Flamewing's analysis of the real chip (matches every SingleStepTests case).
inline u8 abcd(Registers &r, u8 s, u8 d) {
    const unsigned ss = s + d + r.x;
    const unsigned bc = ((s & d) | (~ss & d) | (s & ~ss)) & 0x88;
    const unsigned dc = (((ss + 0x66) ^ ss) & 0x110) >> 1;
    const unsigned corf = (bc | dc) - ((bc | dc) >> 2);
    const unsigned rr = ss + corf;
    r.c = r.x = ((bc | (ss & ~rr)) >> 7) & 1;
    r.v = ((~ss & rr) >> 7) & 1;
    r.n = (rr >> 7) & 1;
    if (rr & 0xff) r.z = 0;
    return static_cast<u8>(rr);
}

inline u8 sbcd(Registers &r, u8 s, u8 d) {
    const unsigned dd = d - s - r.x;
    const unsigned bc = ((~d & s) | (dd & ~d) | (dd & s)) & 0x88;
    const unsigned corf = bc - (bc >> 2);
    const unsigned rr = dd - corf;
    r.c = r.x = ((bc | (~dd & rr)) >> 7) & 1;
    r.v = ((dd & ~rr) >> 7) & 1;
    r.n = (rr >> 7) & 1;
    if (rr & 0xff) r.z = 0;
    return static_cast<u8>(rr);
}

inline u8 nbcd(Registers &r, u8 d) { return sbcd(r, d, 0); }

// Shifts and rotates. type: 0 AS, 1 LS, 2 ROX, 3 RO.
inline u32 shift(Registers &r, unsigned type, bool left, u32 v, unsigned count, int size) {
    const u32 m = mask(size), sb = msb(size);
    v &= m;
    r.v = 0;
    switch (type) {
    case 0:  // AS
        r.c = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (left) {
                const u32 out = v & sb;
                const u32 nv = (v << 1) & m;
                if ((nv ^ v) & sb) r.v = 1;
                v = nv;
                r.c = r.x = out != 0;
            } else {
                const u32 out = v & 1;
                v = (v >> 1) | (v & sb);
                r.c = r.x = out != 0;
            }
        }
        if (!left && count > static_cast<unsigned>(size * 8)) r.c = r.x = 0;
        break;
    case 1:  // LS
        r.c = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (left) {
                const u32 out = v & sb;
                v = (v << 1) & m;
                r.c = r.x = out != 0;
            } else {
                const u32 out = v & 1;
                v >>= 1;
                r.c = r.x = out != 0;
            }
        }
        break;
    case 2:  // ROX
        for (unsigned i = 0; i < count; ++i) {
            if (left) {
                const u32 out = v & sb;
                v = ((v << 1) | r.x) & m;
                r.x = out != 0;
            } else {
                const u32 out = v & 1;
                v = (v >> 1) | (r.x ? sb : 0);
                r.x = out != 0;
            }
        }
        r.c = r.x;
        break;
    default:  // RO
        r.c = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (left) {
                const u32 out = v & sb;
                v = ((v << 1) | (out ? 1 : 0)) & m;
                r.c = out != 0;
            } else {
                const u32 out = v & 1;
                v = (v >> 1) | (out ? sb : 0);
                r.c = out != 0;
            }
        }
        break;
    }
    set_nz(r, v, size);
    return v;
}

// Execution time of DIVU/DIVS without the effective address, after Jorge
// Cwik's analysis of the 68000 division microcode.
inline int divu_cycles(u32 dividend, u16 divisor) {
    if ((dividend >> 16) >= divisor) return 10;
    int mcycles = 38;
    const u32 hdivisor = static_cast<u32>(divisor) << 16;
    for (int i = 0; i < 15; ++i) {
        const u32 temp = dividend;
        dividend <<= 1;
        if (temp & 0x80000000u) {
            dividend -= hdivisor;
        } else {
            mcycles += 2;
            if (dividend >= hdivisor) {
                dividend -= hdivisor;
                mcycles--;
            }
        }
    }
    return mcycles * 2;
}

inline int divs_cycles(s32 dividend, s16 divisor) {
    int mcycles = 6;
    if (dividend < 0) mcycles++;
    const u32 adividend = dividend < 0 ? 0u - static_cast<u32>(dividend) : static_cast<u32>(dividend);
    const u16 adivisor = static_cast<u16>(divisor < 0 ? -divisor : divisor);
    if ((adividend >> 16) >= adivisor) return (mcycles + 2) * 2;
    u32 aquot = adividend / adivisor;
    if (aquot > 0x7fff) return (mcycles + 2) * 2;  // signed overflow is caught as early
    mcycles += 55;
    if (divisor >= 0) {
        if (dividend >= 0) mcycles--;
        else mcycles++;
    }
    for (int i = 0; i < 15; ++i) {
        if (!(aquot & 0x8000)) mcycles++;
        aquot <<= 1;
    }
    return mcycles * 2;
}

inline int popcount16(u32 v) {
    int n = 0;
    for (v &= 0xffff; v; v &= v - 1) ++n;
    return n;
}

}  // namespace tad::m68k::alu
