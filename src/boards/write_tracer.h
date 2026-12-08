// SPDX-License-Identifier: GPL-3.0-or-later
// The write tracer of a board's 68000 (Inspect::trace_writes): its bus
// tells it of each read and write, and it keeps the last few reads of the
// program ROM to say where a value written came from.
#pragma once

#include <array>
#include <functional>
#include <span>

#include "boards/inspect.h"

namespace tad {

// `a` if the program `p` has a call just before it (a jsr or bsr that
// returns there), else 0: so that a long off the stack is taken for a
// return address only when it is one.
inline u32 after_call(std::span<const u8> p, u32 a) {
    const auto w = [&](u32 at) { return at + 2 <= p.size() ? p[at] << 8 | p[at + 1] : -1; };
    if ((a & 1) || a > p.size()) return 0;
    if (a >= 6 && w(a - 6) == 0x4eb9) return a;  // jsr abs.l
    if (a >= 4) {
        // jsr abs.w, d16(pc), d8(pc,xn), d16(an), d8(an,xn); bsr.w
        const int x = w(a - 4);
        if (x == 0x4eb8 || x == 0x4eba || x == 0x4ebb || (x >= 0x4ea8 && x <= 0x4eb7) || x == 0x6100) return a;
    }
    if (a >= 2) {
        const int x = w(a - 2);  // jsr (an); bsr.s
        if ((x & 0xfff8) == 0x4e90 || ((x & 0xff00) == 0x6100 && (x & 0xff))) return a;
    }
    return 0;
}

struct WriteTracer {
    u32 rom_end = 0;  // reads below this are of the program ROM
    u32 native_from = ~0u;  // and from this on (native mode's room for more)
    u32 from = 0, to = 0;
    WriteTrace fn;
    // The long on top of the 68000's stack (TracedWrite::returns_to), if
    // the board can tell.
    std::function<u32()> top;
    struct Read {
        u32 address = 0;
        u16 value = 0;
        u8 size = 0;  // 0: an instruction word
        u64 at = 0;   // bus access count
    };
    std::array<Read, 8> reads{};
    unsigned next = 0;
    u64 count = 0;

    // A data read of `size` bytes (1 or 2), or an instruction word (0).
    void read(u32 address, u16 value, u8 size) {
        if (size && address >= rom_end && address < native_from) {
            ++count;
            return;
        }
        reads[next++ & 7] = {address, value, size, count++};
    }

    // A value written is taken to come from the newest ROM read of the same
    // value among the last few bus accesses: a byte or word the instruction
    // read, or its immediate operand (a byte's is the low half of its word).
    void write(u32 address, int size, u32 value) {
        if (address >= from && address < to) {
            TracedWrite t;
            t.address = address;
            t.size = size;
            t.value = value;
            if (top) t.returns_to = top();
            for (unsigned i = 1; i <= reads.size() && i <= next; ++i) {
                const Read &r = reads[(next - i) & 7];
                if (r.at + 6 < count) break;
                if (r.size == size && r.value == value) {
                    t.rom = r.address;
                    t.found = true;
                    break;
                }
                if (r.size == 0 && size == 2 && r.value == value) {
                    t.rom = r.address;
                    t.found = t.immediate = true;
                    break;
                }
                if (r.size == 0 && size == 1 && r.value == value) {  // high byte 0
                    t.rom = r.address + 1;
                    t.found = t.immediate = true;
                    break;
                }
            }
            fn(t);
        }
        ++count;
    }
};

}  // namespace tad
