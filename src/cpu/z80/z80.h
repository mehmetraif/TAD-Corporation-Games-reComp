// SPDX-License-Identifier: GPL-3.0-or-later
// Zilog Z80 interpreter.
#pragma once

#include "common/state.h"
#include "common/types.h"

namespace tad::z80 {

// What the CPU sees of the board. Opcode fetches (M1 cycles: the opcode byte,
// and the bytes after CB/DD/ED/FD prefixes that are themselves fetched with M1)
// go through fetch_opcode(); every other memory read goes through read().
// Boards with an encrypted ROM (Seibu's SEI80BU) decrypt the two differently.
class Bus {
public:
    virtual ~Bus() = default;
    virtual u8 read(u16 address) = 0;
    virtual u8 fetch_opcode(u16 address) { return read(address); }
    virtual void write(u16 address, u8 value) = 0;
    virtual u8 in(u16 port) { (void)port; return 0xff; }
    virtual void out(u16 port, u8 value) { (void)port; (void)value; }
    // The byte the interrupting device puts on the data bus when a maskable
    // interrupt is acknowledged (an RST opcode in IM 0, the vector's low byte
    // in IM 2). Called once per accepted interrupt.
    virtual u8 irq_acknowledge() { return 0xff; }
};

struct Registers {
    u8 a = 0xff, f = 0xff;
    u8 b = 0, c = 0, d = 0, e = 0, h = 0, l = 0;
    u16 af2 = 0xffff, bc2 = 0, de2 = 0, hl2 = 0;
    u16 ix = 0xffff, iy = 0xffff, sp = 0xffff, pc = 0;
    u8 i = 0, r = 0;
    u16 wz = 0;       // MEMPTR, visible through BIT n,(HL) flags
    u8 q = 0;         // flags written by the last instruction (SCF/CCF X/Y quirk)
    bool iff1 = false, iff2 = false;
    u8 im = 0;
    bool halted = false;
    bool ei_delay = false;  // the instruction just executed was EI: no interrupt before the next one
};

class Cpu {
public:
    explicit Cpu(Bus &bus) : bus_(bus) {}

    // The RESET line: PC, I, R, the interrupt state, A, F and SP; the other
    // registers stay, as the chip's do.
    void reset();
    // As new: every register as at power-on. A board's own reset is this, so
    // that a game played again from reset (the editor's timeline, a
    // recording) is the same machine each time.
    void power_on();

    // Executes one instruction (or accepts one pending interrupt) and returns
    // the T-states it took.
    int step();

    // Runs until at least `cycles` T-states have passed; returns how many ran.
    int run(int cycles);

    // Level-triggered maskable interrupt line.
    void set_irq_line(bool asserted) { irq_line_ = asserted; }
    bool irq_line() const { return irq_line_; }
    // Edge-triggered non-maskable interrupt.
    void pulse_nmi() { nmi_pending_ = true; }

    Registers &regs() { return r_; }
    const Registers &regs() const { return r_; }

    // Its state (common/state.h).
    void state(State &s) {
        s.tag(state_tag("Z80 "));
        s(r_);
        s.flags(r_.iff1, r_.iff2, r_.halted, r_.ei_delay);
        s(irq_line_);
        s(nmi_pending_);
        s(ld_a_ir_);
    }

private:
    Bus &bus_;
    Registers r_;
    bool irq_line_ = false;
    bool nmi_pending_ = false;
    // The instruction just executed was LD A,I or LD A,R: an interrupt accepted
    // now clears P/V (NMOS quirk; the "p" field of the SingleStepTests suite).
    bool ld_a_ir_ = false;

    // Implementation details live in z80.cpp.
    friend struct Exec;
};

}  // namespace tad::z80
