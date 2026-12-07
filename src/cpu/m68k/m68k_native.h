// SPDX-License-Identifier: GPL-3.0-or-later
// What code the recompiler (tadrecomp-gen) generates from a ROM runs with:
// the CPU's state, the bus, and the interpreter for anything it leaves to it.
//
// Generated code does what the interpreter does, instruction for instruction:
// the same registers, flags, bus accesses in the same order, and cycles. It
// leaves an instruction to the interpreter whenever it would differ (address
// errors, exceptions, SR changes), and returns to Cpu::run() at every point
// where the interpreter would take an interrupt.
#pragma once

#include <span>
#include <vector>

#include "cpu/m68k/m68k.h"
#include "cpu/m68k/m68k_alu.h"

namespace tad::m68k {

using NativeFn = void (*)(Native &);

// A function of generated code and the instruction addresses it can start at.
struct NativeChunk {
    NativeFn fn;
    const u32 *pcs;
    u32 count;
};

// The code generated from one ROM: the 68000's view of it from address 0.
struct Program {
    const char *name;  // the set it was made from
    u32 rom_size;
    u32 rom_crc;
    const NativeChunk *chunks;
    u32 chunk_count;
    u32 instructions;  // how many it holds (native and interpreted)
};

// Generated code registers itself at startup.
bool register_program(const Program *program);
// The program generated from `rom` (by size and CRC-32), or nullptr: none
// matches, or native code is off.
const Program *find_program(std::span<const u8> rom);
// Whether `program` was generated from `rom` as it is now.
bool program_matches(const Program &program, std::span<const u8> rom);
// Native code on (the default) or off (everything interpreted).
void set_native_enabled(bool on);
bool native_enabled();

struct Native {
    Cpu &cpu;
    Registers &r;
    Bus &bus;
    u64 &now;        // the CPU's cycle count (bus handlers can add to it)
    u64 end;         // return once it reaches this
    const int &irq;  // the IPL pins
    int last_irq;    // their level when Cpu::run() entered the code

    // The interpreter runs the instruction at r.pc.
    void step();
    // Exception processing for `vector`, as the interpreter does it inside
    // the instruction `ir` after `before` of its cycles: then `after` more,
    // unless it faults. Counts the instruction's cycles.
    void exception(u16 ir, unsigned vector, u32 return_pc, int before, int after);
    // The address error the interpreter takes when the instruction `ir`,
    // which took `before` cycles, leaves PC odd. Counts those cycles.
    void pc_address_error(u16 ir, int before);
};

namespace native {

constexpr u32 kAddressMask = 0xffffff;

inline u8 rd8(Native &c, u32 a) { return c.bus.read8(a & kAddressMask); }
inline u16 rd16(Native &c, u32 a) { return c.bus.read16(a & kAddressMask); }
inline u32 rd32(Native &c, u32 a) {
    const u32 hi = c.bus.read16(a & kAddressMask);
    return (hi << 16) | c.bus.read16((a + 2) & kAddressMask);
}
inline void wr8(Native &c, u32 a, u32 v) { c.bus.write8(a & kAddressMask, static_cast<u8>(v)); }
inline void wr16(Native &c, u32 a, u32 v) { c.bus.write16(a & kAddressMask, static_cast<u16>(v)); }
inline void wr32(Native &c, u32 a, u32 v) {
    c.bus.write16(a & kAddressMask, static_cast<u16>(v >> 16));
    c.bus.write16((a + 2) & kAddressMask, static_cast<u16>(v));
}

// Whether to return to Cpu::run() before the next instruction: the cycles
// are spent, or the interpreter would take an interrupt (or must look at the
// IPL pins again).
inline bool spent(const Native &c) { return c.now >= c.end; }
inline bool due(const Native &c) { return c.now >= c.end || c.irq != c.last_irq || c.irq > c.r.ipl_mask; }
// The same after an interpreted instruction, which can also have stopped,
// halted or started tracing the CPU.
inline bool leave(const Native &c) { return c.r.t || c.r.stopped || c.r.halted || due(c); }

inline u32 sx8(u32 v) { return alu::sext(v, 1); }
inline u32 sx16(u32 v) { return alu::sext(v, 2); }

}  // namespace native

}  // namespace tad::m68k
