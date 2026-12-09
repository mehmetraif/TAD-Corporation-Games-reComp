// SPDX-License-Identifier: GPL-3.0-or-later
// Motorola 68000 interpreter, and the dispatcher into code the recompiler
// generated for a ROM (m68k_native.h).
#pragma once

#include <vector>

#include "common/state.h"
#include "common/types.h"

namespace tad::m68k {

struct Native;
struct Program;

// What the CPU sees of the board: a 24-bit address bus with byte and word
// accesses. Word accesses are always at even addresses (the CPU raises an
// address error itself before calling the bus for an odd one).
class Bus {
public:
    virtual ~Bus() = default;
    virtual u8 read8(u32 address) = 0;
    virtual u16 read16(u32 address) = 0;
    virtual void write8(u32 address, u8 value) = 0;
    virtual void write16(u32 address, u16 value) = 0;
    // Instruction stream reads (opcodes and extension words).
    virtual u16 fetch16(u32 address) { return read16(address); }
    // Interrupt acknowledge for `level`: the vector number the device puts on
    // the bus, or -1 for an autovector (24 + level).
    virtual int irq_acknowledge(int level) { (void)level; return -1; }
    // The RESET instruction pulses the reset line of the other devices.
    virtual void reset_devices() {}
};

struct Registers {
    u32 d[8] = {};
    u32 a[8] = {};       // a[7] is the active stack pointer
    u32 other_sp = 0;    // the inactive stack pointer: USP while in supervisor mode, SSP in user mode
    u32 pc = 0;          // address of the next word to fetch
    bool t = false;      // trace
    bool s = true;       // supervisor
    u8 ipl_mask = 7;     // interrupt mask
    u8 x = 0, n = 0, z = 0, v = 0, c = 0;
    bool stopped = false;  // STOP: waiting for an interrupt
    bool halted = false;   // double bus fault

    // Member by member, without the padding at the end.
    void state(State &st) {
        st(d), st(a), st(other_sp), st(pc);
        st(t), st(s), st(ipl_mask);
        st(x), st(n), st(z), st(v), st(c);
        st(stopped), st(halted);
    }

    u16 sr() const {
        return static_cast<u16>((t << 15) | (s << 13) | (ipl_mask << 8) | (x << 4) | (n << 3) | (z << 2) |
                                (v << 1) | c);
    }
    u8 ccr() const { return static_cast<u8>(sr() & 0x1f); }
    void set_ccr(u16 value) {
        x = (value >> 4) & 1;
        n = (value >> 3) & 1;
        z = (value >> 2) & 1;
        v = (value >> 1) & 1;
        c = value & 1;
    }
    // Sets the whole status register, swapping stack pointers when S changes.
    void set_sr(u16 value) {
        set_ccr(value);
        t = (value >> 15) & 1;
        ipl_mask = (value >> 8) & 7;
        bool new_s = (value >> 13) & 1;
        if (new_s != s) {
            u32 tmp = a[7];
            a[7] = other_sp;
            other_sp = tmp;
            s = new_s;
        }
    }
    u32 usp() const { return s ? other_sp : a[7]; }
    u32 ssp() const { return s ? a[7] : other_sp; }
    void set_usp(u32 value) { (s ? other_sp : a[7]) = value; }
    void set_ssp(u32 value) { (s ? a[7] : other_sp) = value; }
};

class Cpu {
public:
    explicit Cpu(Bus &bus);

    // Reset: supervisor mode, mask 7, SSP and PC from vectors 0 and 1.
    void reset();

    // Executes one instruction, or takes one pending interrupt, and returns
    // the clock cycles it took.
    int step();

    // Runs until at least `cycles` clock cycles have passed (counting those
    // add_cycles() adds meanwhile); returns how many passed. Runs the attached
    // program's native code where it can, else the interpreter: both give the
    // same results, cycle for cycle.
    s64 run(s64 cycles);

    // Cycles the bus takes beyond the instruction's own (wait states), from
    // a bus handler; run() counts them.
    void add_cycles(s64 cycles) { total_cycles_ += static_cast<u64>(cycles); }

    // Its state (common/state.h): registers, IPL pins, cycles.
    void state(State &s) {
        s.tag(state_tag("M68K"));
        r_.state(s);
        s(irq_level_);
        s(last_irq_level_);
        s(total_cycles_);
        s(address_errors_);
    }

    // Code generated from the ROM this CPU runs (nullptr: interpret all).
    void attach(const Program *program);
    const Program *program() const { return program_; }

    // The interrupt priority level on the IPL pins (0 = none). Levels are
    // held until the board changes them, as on the real bus.
    void set_irq_level(int level) { irq_level_ = level & 7; }
    int irq_level() const { return irq_level_; }

    Registers &regs() { return r_; }
    const Registers &regs() const { return r_; }
    Bus &bus() { return bus_; }

    // Cycles since construction. During an instruction (in a bus handler),
    // those before it.
    u64 total_cycles() const { return total_cycles_; }
    // Address errors taken since construction (a sign of a runtime bug when
    // running real game code).
    u64 address_errors() const { return address_errors_; }
    // Times run() entered native code, and the cycles spent in it.
    u64 native_entries() const { return native_entries_; }
    u64 native_cycles() const { return native_cycles_; }

private:
    Bus &bus_;
    Registers r_;
    int irq_level_ = 0;
    int last_irq_level_ = 0;  // for the edge-triggered level 7
    u64 total_cycles_ = 0;
    u64 address_errors_ = 0;
    u64 native_entries_ = 0;
    u64 native_cycles_ = 0;
    const Program *program_ = nullptr;
    std::vector<void (*)(Native &)> native_;  // by pc / 2: the code holding the instruction at pc

    friend struct Exec;
    friend struct Native;
};

// What the interpreter does with an opcode: its handler. The recompiler
// generates code for the opcodes the interpreter decodes alike.
enum class Op : u8 {
    Illegal, LineA, LineF,
    Imm, ImmCcr, ImmSr, BitDynamic, BitStatic, Movep,
    Move,
    Negx, Neg, Not, Clr, MoveFromSr, MoveToCcr, MoveToSr, Nbcd, Swap, Pea, Ext, MovemToMem, MovemToReg,
    Tst, Tas, Trap, Link, Unlk, MoveUsp, Reset, Nop, Stop, Rte, Rts, Trapv, Rtr, Jsr, Jmp, Lea, Chk,
    AddqSubq, Scc, Dbcc, Bcc, Moveq,
    OrEaDn, AndEaDn, SubEaDn, AddEaDn, CmpEaDn,
    OrDnEa, AndDnEa, SubDnEa, AddDnEa, EorDnEa,
    Adda, Suba, Cmpa, Addx, Subx, Abcd, Sbcd, Cmpm,
    Mulu, Muls, Divu, Divs, Exg, ShiftReg, ShiftMem,
};
Op classify(u16 opcode);
// The bytes of the instruction that starts with `opcode` (on the 68000, the
// extension words follow from the opcode alone).
int length(u16 opcode);

// Coverage, for the recompiler: while on, every instruction the interpreter
// runs marks its address (in any Cpu).
void set_coverage(bool on);
// The marked addresses, ascending.
std::vector<u32> covered();

}  // namespace tad::m68k
