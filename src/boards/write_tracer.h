// SPDX-License-Identifier: GPL-3.0-or-later
// The write tracer of a board's 68000 (Inspect::trace_writes): its bus
// tells it of each read and write, and it keeps the last few reads of the
// program ROM to say where a value written came from.
#pragma once

#include <array>

#include "boards/inspect.h"

namespace tad {

struct WriteTracer {
    u32 rom_end = 0;  // reads below this are of the program ROM
    u32 from = 0, to = 0;
    WriteTrace fn;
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
        if (size && address >= rom_end) {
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
