// SPDX-License-Identifier: GPL-3.0-or-later
// Motorola 68000 interpreter. Timings follow the MC68000 User's Manual tables.
#include "cpu/m68k/m68k.h"

#include <array>
#include <vector>
#include <utility>

#include "cpu/m68k/m68k_alu.h"
#include "cpu/m68k/m68k_native.h"

namespace tad::m68k {

namespace {

constexpr u32 kAddressMask = 0xffffff;

using alu::mask;
using alu::msb;
using alu::sext;

// Thrown by a bus access at an odd address; caught in Cpu::step().
struct AddressError {
    u32 address;
    bool read;
    bool instruction;
};

// Effective address classes, one bit per mode (mode 7 split by register).
enum : unsigned {
    EA_DN = 1u << 0,
    EA_AN = 1u << 1,
    EA_IND = 1u << 2,
    EA_POSTINC = 1u << 3,
    EA_PREDEC = 1u << 4,
    EA_D16 = 1u << 5,
    EA_IDX = 1u << 6,
    EA_ABSW = 1u << 7,
    EA_ABSL = 1u << 8,
    EA_PCD16 = 1u << 9,
    EA_PCIDX = 1u << 10,
    EA_IMM = 1u << 11,
    EA_ALL = 0xfffu,
    EA_DATA = EA_ALL & ~EA_AN,
    EA_ALTERABLE = 0x1ffu,
    EA_DATA_ALT = EA_ALTERABLE & ~EA_AN,
    EA_MEM_ALT = EA_DATA_ALT & ~EA_DN,
    EA_CONTROL = EA_IND | EA_D16 | EA_IDX | EA_ABSW | EA_ABSL | EA_PCD16 | EA_PCIDX,
    EA_CTRL_ALT = EA_IND | EA_D16 | EA_IDX | EA_ABSW | EA_ABSL,
};

constexpr unsigned ea_class(unsigned mode, unsigned reg) {
    return mode < 7 ? 1u << mode : (reg <= 4 ? 1u << (7 + reg) : 0u);
}
constexpr bool ea_ok(u16 op, unsigned allowed) { return (ea_class((op >> 3) & 7, op & 7) & allowed) != 0; }

// Position of a control mode in the per-instruction timing rows below:
// (An), d16(An), d8(An,Xn), abs.w, abs.l, d16(PC), d8(PC,Xn).
constexpr int control_index(unsigned mode, unsigned reg) {
    switch (mode) {
    case 2: return 0;
    case 5: return 1;
    case 6: return 2;
    default: return reg == 0 ? 3 : reg == 1 ? 4 : reg == 2 ? 5 : 6;
    }
}
constexpr int kLeaTime[7] = {4, 8, 12, 8, 12, 8, 12};
constexpr int kPeaTime[7] = {12, 16, 20, 16, 20, 16, 20};
constexpr int kJmpTime[7] = {8, 10, 14, 10, 12, 10, 14};
constexpr int kJsrTime[7] = {16, 18, 22, 18, 20, 18, 22};
constexpr int kMovemToMemTime[7] = {8, 12, 14, 12, 16, 0, 0};
constexpr int kMovemToRegTime[7] = {12, 16, 18, 16, 20, 16, 18};

constexpr int size_of(u16 op) {
    switch ((op >> 6) & 3) {
    case 0: return 1;
    case 1: return 2;
    default: return 4;
    }
}

struct Operand {
    enum Kind : u8 { DReg, AReg, Mem, Imm };
    Kind kind;
    u8 reg;
    u32 value;  // address (Mem) or data (Imm)
};

// Coverage: a bit per word address.
bool coverage_on = false;
std::vector<u8> coverage_bits;
void mark_covered(u32 pc) {
    pc &= kAddressMask;
    coverage_bits[pc >> 4] |= static_cast<u8>(1u << ((pc >> 1) & 7));
}

}  // namespace

struct Exec {
    Cpu &cpu;
    Registers &r;
    Bus &bus;
    int cycles = 0;
    u32 instr_pc = 0;
    u16 ir = 0;

    Exec(Cpu &c) : cpu(c), r(c.r_), bus(c.bus_) {}

    // --- bus --------------------------------------------------------------
    u8 rd8(u32 a) { return bus.read8(a & kAddressMask); }
    u16 rd16(u32 a) {
        if (a & 1) throw AddressError{a, true, false};
        return bus.read16(a & kAddressMask);
    }
    u32 rd32(u32 a) {
        if (a & 1) throw AddressError{a, true, false};
        const u32 hi = bus.read16(a & kAddressMask);
        return (hi << 16) | bus.read16((a + 2) & kAddressMask);
    }
    void wr8(u32 a, u32 v) { bus.write8(a & kAddressMask, static_cast<u8>(v)); }
    void wr16(u32 a, u32 v) {
        if (a & 1) throw AddressError{a, false, false};
        bus.write16(a & kAddressMask, static_cast<u16>(v));
    }
    void wr32(u32 a, u32 v) {
        if (a & 1) throw AddressError{a, false, false};
        bus.write16(a & kAddressMask, static_cast<u16>(v >> 16));
        bus.write16((a + 2) & kAddressMask, static_cast<u16>(v));
    }
    u32 rd(u32 a, int size) { return size == 1 ? rd8(a) : size == 2 ? rd16(a) : rd32(a); }
    void wr(u32 a, int size, u32 v) {
        if (size == 1) wr8(a, v);
        else if (size == 2) wr16(a, v);
        else wr32(a, v);
    }
    u16 fetch() {
        if (r.pc & 1) throw AddressError{r.pc, true, true};
        const u16 v = bus.fetch16(r.pc & kAddressMask);
        r.pc += 2;
        return v;
    }
    u32 fetch32() {
        const u32 hi = fetch();
        return (hi << 16) | fetch();
    }
    void push16(u32 v) {
        r.a[7] -= 2;
        wr16(r.a[7], v);
    }
    void push32(u32 v) {
        r.a[7] -= 4;
        wr32(r.a[7], v);
    }
    u16 pop16() {
        const u16 v = rd16(r.a[7]);
        r.a[7] += 2;
        return v;
    }
    u32 pop32() {
        const u32 v = rd32(r.a[7]);
        r.a[7] += 4;
        return v;
    }

    // --- effective addresses ----------------------------------------------
    u32 indexed(u32 base) {
        const u16 ext = fetch();
        const unsigned xn = ext >> 12;
        u32 idx = xn < 8 ? r.d[xn] : r.a[xn & 7];
        if (!(ext & 0x800)) idx = sext(idx, 2);
        return base + sext(ext & 0xff, 1) + idx;
    }

    // Address of a control mode; no timing (each instruction has its own row).
    u32 control_address(unsigned mode, unsigned reg) {
        switch (mode) {
        case 2: return r.a[reg];
        case 5: return r.a[reg] + sext(fetch(), 2);
        case 6: return indexed(r.a[reg]);
        default:
            switch (reg) {
            case 0: return sext(fetch(), 2);
            case 1: return fetch32();
            case 2: {
                const u32 base = r.pc;
                return base + sext(fetch(), 2);
            }
            default: return indexed(r.pc);
            }
        }
    }

    Operand ea(unsigned mode, unsigned reg, int size) {
        const bool l = size == 4;
        switch (mode) {
        case 0: return {Operand::DReg, static_cast<u8>(reg), 0};
        case 1: return {Operand::AReg, static_cast<u8>(reg), 0};
        case 2:
            cycles += l ? 8 : 4;
            return {Operand::Mem, 0, r.a[reg]};
        case 3: {
            const u32 a = r.a[reg];
            r.a[reg] += (reg == 7 && size == 1) ? 2 : size;
            cycles += l ? 8 : 4;
            return {Operand::Mem, 0, a};
        }
        case 4:
            r.a[reg] -= (reg == 7 && size == 1) ? 2 : size;
            cycles += l ? 10 : 6;
            return {Operand::Mem, 0, r.a[reg]};
        case 5:
            cycles += l ? 12 : 8;
            return {Operand::Mem, 0, r.a[reg] + sext(fetch(), 2)};
        case 6:
            cycles += l ? 14 : 10;
            return {Operand::Mem, 0, indexed(r.a[reg])};
        default:
            switch (reg) {
            case 0:
                cycles += l ? 12 : 8;
                return {Operand::Mem, 0, sext(fetch(), 2)};
            case 1:
                cycles += l ? 16 : 12;
                return {Operand::Mem, 0, fetch32()};
            case 2: {
                cycles += l ? 12 : 8;
                const u32 base = r.pc;
                return {Operand::Mem, 0, base + sext(fetch(), 2)};
            }
            case 3:
                cycles += l ? 14 : 10;
                return {Operand::Mem, 0, indexed(r.pc)};
            default:
                cycles += l ? 8 : 4;
                if (size == 4) return {Operand::Imm, 0, fetch32()};
                return {Operand::Imm, 0, static_cast<u32>(fetch() & mask(size))};
            }
        }
    }

    u32 read(const Operand &o, int size) {
        switch (o.kind) {
        case Operand::DReg: return r.d[o.reg] & mask(size);
        case Operand::AReg: return r.a[o.reg] & mask(size);
        case Operand::Mem: return rd(o.value, size);
        default: return o.value & mask(size);
        }
    }
    void write(const Operand &o, int size, u32 v) {
        switch (o.kind) {
        case Operand::DReg: r.d[o.reg] = (r.d[o.reg] & ~mask(size)) | (v & mask(size)); break;
        case Operand::AReg: r.a[o.reg] = v; break;
        case Operand::Mem: wr(o.value, size, v); break;
        default: break;
        }
    }
    void set_dreg(unsigned reg, int size, u32 v) { r.d[reg] = (r.d[reg] & ~mask(size)) | (v & mask(size)); }

    // --- exceptions --------------------------------------------------------
    void enter_supervisor() {
        r.set_sr(static_cast<u16>((r.sr() | 0x2000) & ~0x8000));
    }
    void exception(unsigned vector, u32 return_pc) {
        const u16 old = r.sr();
        enter_supervisor();
        push32(return_pc);
        push16(old);
        r.pc = rd32(vector * 4);
    }
    void interrupt(int level) {
        int vector = bus.irq_acknowledge(level);
        if (vector < 0) vector = 24 + level;
        const u16 old = r.sr();
        enter_supervisor();
        r.ipl_mask = static_cast<u8>(level);
        r.stopped = false;
        push32(r.pc);
        push16(old);
        r.pc = rd32(static_cast<u32>(vector) * 4);
        cycles += 44;
    }
    void address_error(const AddressError &ae) {
        const u16 old = r.sr();
        const bool was_s = r.s;
        enter_supervisor();
        // Status word: R/W, I/N (set for instruction fetches) and the function code.
        const u16 status = static_cast<u16>((ir & 0xffe0) | (ae.read ? 0x10 : 0) | (ae.instruction ? 0x08 : 0) |
                                            (was_s ? 4 : 0) | (ae.instruction ? 2 : 1));
        push32(ae.instruction ? ae.address - 4 : r.pc - 2);
        push16(old);
        push16(ir);
        push32(ae.address);
        push16(status);
        r.pc = rd32(3 * 4);
        cycles += 50;
    }
    void privilege_violation() {
        exception(8, instr_pc);
        cycles += 34;
    }
    // Takes an address error raised during an instruction; a second one
    // while doing so halts the CPU.
    void take(const AddressError &ae) {
        ++cpu.address_errors_;
        try {
            address_error(ae);
        } catch (const AddressError &) {
            r.halted = true;  // double fault
        }
    }
};

namespace {

using Handler = void (*)(Exec &, u16);

#define OP(name) void name(Exec &e, [[maybe_unused]] u16 op)
#define R (e.r)

constexpr unsigned MODE(u16 op) { return (op >> 3) & 7; }
constexpr unsigned REG(u16 op) { return op & 7; }
constexpr unsigned REG2(u16 op) { return (op >> 9) & 7; }
constexpr bool reg_or_imm(unsigned mode, unsigned reg) { return mode <= 1 || (mode == 7 && reg == 4); }

// --- line 0: immediates, bit operations, MOVEP ------------------------------

OP(op_illegal) {
    e.exception(4, e.instr_pc);
    e.cycles += 34;
}
OP(op_linea) {
    e.exception(10, e.instr_pc);
    e.cycles += 34;
}
OP(op_linef) {
    e.exception(11, e.instr_pc);
    e.cycles += 34;
}

OP(op_imm) {
    const int size = size_of(op);
    const u32 imm = size == 4 ? e.fetch32() : (e.fetch() & mask(size));
    const unsigned kind = (op >> 9) & 7;
    const Operand dst = e.ea(MODE(op), REG(op), size);
    const u32 d = e.read(dst, size);
    const bool reg = dst.kind == Operand::DReg;
    u32 res = 0;
    switch (kind) {
    case 0: res = d | imm; alu::logic(R, res, size); break;
    case 1: res = d & imm; alu::logic(R, res, size); break;
    case 2: res = alu::sub(R, imm, d, size, false); break;
    case 3: res = alu::add(R, imm, d, size, false); break;
    case 5: res = d ^ imm; alu::logic(R, res, size); break;
    default:  // 6: CMPI
        alu::cmp(R, imm, d, size);
        e.cycles += reg ? (size == 4 ? 14 : 8) : (size == 4 ? 12 : 8);
        return;
    }
    e.write(dst, size, res);
    if (reg) e.cycles += size == 4 ? 16 : 8;
    else e.cycles += size == 4 ? 20 : 12;
}

OP(op_imm_ccr) {
    const u16 imm = e.fetch() & 0xff;
    const u16 ccr = R.ccr();
    const unsigned kind = (op >> 9) & 7;
    R.set_ccr(kind == 0 ? (ccr | imm) : kind == 1 ? (ccr & imm) : (ccr ^ imm));
    e.cycles += 20;
}

OP(op_imm_sr) {
    if (!R.s) return e.privilege_violation();
    const u16 imm = e.fetch();
    const u16 sr = R.sr();
    const unsigned kind = (op >> 9) & 7;
    R.set_sr(kind == 0 ? (sr | imm) : kind == 1 ? (sr & imm) : (sr ^ imm));
    e.cycles += 20;
}

void bit_op(Exec &e, u16 op, u32 bitn, bool is_static) {
    const unsigned kind = (op >> 6) & 3;
    if (MODE(op) == 0) {
        bitn &= 31;
        const u32 m = 1u << bitn;
        u32 &d = R.d[REG(op)];
        R.z = (d & m) == 0;
        const int s = is_static ? 4 : 0;
        switch (kind) {
        case 0: e.cycles += 6 + s; break;
        case 1: d ^= m; e.cycles += (bitn < 16 ? 6 : 8) + s; break;
        case 2: d &= ~m; e.cycles += (bitn < 16 ? 8 : 10) + s; break;
        default: d |= m; e.cycles += (bitn < 16 ? 6 : 8) + s; break;
        }
        return;
    }
    bitn &= 7;
    const Operand o = e.ea(MODE(op), REG(op), 1);
    u32 v = e.read(o, 1);
    const u32 m = 1u << bitn;
    R.z = (v & m) == 0;
    switch (kind) {
    case 0: e.cycles += is_static ? 8 : (o.kind == Operand::Imm ? 6 : 4); return;
    case 1: v ^= m; break;
    case 2: v &= ~m; break;
    default: v |= m; break;
    }
    e.write(o, 1, v);
    e.cycles += is_static ? 12 : 8;
}

OP(op_bit_dynamic) { bit_op(e, op, R.d[REG2(op)], false); }
OP(op_bit_static) {
    const u32 bitn = e.fetch() & 0xff;
    bit_op(e, op, bitn, true);
}

OP(op_movep) {
    const unsigned dreg = REG2(op);
    const u32 addr = R.a[REG(op)] + sext(e.fetch(), 2);
    u32 &d = R.d[dreg];
    switch ((op >> 6) & 3) {
    case 0:
        d = (d & 0xffff0000u) | (static_cast<u32>(e.rd8(addr)) << 8) | e.rd8(addr + 2);
        e.cycles += 16;
        break;
    case 1:
        d = (static_cast<u32>(e.rd8(addr)) << 24) | (static_cast<u32>(e.rd8(addr + 2)) << 16) |
            (static_cast<u32>(e.rd8(addr + 4)) << 8) | e.rd8(addr + 6);
        e.cycles += 24;
        break;
    case 2:
        e.wr8(addr, d >> 8);
        e.wr8(addr + 2, d);
        e.cycles += 16;
        break;
    default:
        e.wr8(addr, d >> 24);
        e.wr8(addr + 2, d >> 16);
        e.wr8(addr + 4, d >> 8);
        e.wr8(addr + 6, d);
        e.cycles += 24;
        break;
    }
}

// --- lines 1-3: MOVE, MOVEA --------------------------------------------------

OP(op_move) {
    const unsigned line = op >> 12;
    const int size = line == 1 ? 1 : line == 3 ? 2 : 4;
    const Operand src = e.ea(MODE(op), REG(op), size);
    const u32 v = e.read(src, size);
    const unsigned dmode = (op >> 6) & 7, dreg = REG2(op);
    e.cycles += 4;
    if (dmode == 1) {
        R.a[dreg] = sext(v, size);
        return;
    }
    const Operand dst = e.ea(dmode, dreg, size);
    if (dmode == 4) e.cycles -= 2;  // -(An) costs the same as (An) as a MOVE destination
    alu::logic(R, v, size);
    e.write(dst, size, v);
}

// --- line 4: miscellaneous ---------------------------------------------------

OP(op_negx) {
    const int size = size_of(op);
    const Operand o = e.ea(MODE(op), REG(op), size);
    const u32 d = e.read(o, size);
    e.write(o, size, alu::sub(R, d, 0, size, true));
    e.cycles += MODE(op) == 0 ? (size == 4 ? 6 : 4) : (size == 4 ? 12 : 8);
}
OP(op_neg) {
    const int size = size_of(op);
    const Operand o = e.ea(MODE(op), REG(op), size);
    const u32 d = e.read(o, size);
    e.write(o, size, alu::sub(R, d, 0, size, false));
    e.cycles += MODE(op) == 0 ? (size == 4 ? 6 : 4) : (size == 4 ? 12 : 8);
}
OP(op_not) {
    const int size = size_of(op);
    const Operand o = e.ea(MODE(op), REG(op), size);
    const u32 res = ~e.read(o, size) & mask(size);
    alu::logic(R, res, size);
    e.write(o, size, res);
    e.cycles += MODE(op) == 0 ? (size == 4 ? 6 : 4) : (size == 4 ? 12 : 8);
}
OP(op_clr) {
    const int size = size_of(op);
    const Operand o = e.ea(MODE(op), REG(op), size);
    if (o.kind == Operand::Mem) (void)e.read(o, size);  // the 68000 reads before it clears
    R.n = 0;
    R.z = 1;
    R.v = 0;
    R.c = 0;
    e.write(o, size, 0);
    e.cycles += MODE(op) == 0 ? (size == 4 ? 6 : 4) : (size == 4 ? 12 : 8);
}
OP(op_move_from_sr) {
    const Operand o = e.ea(MODE(op), REG(op), 2);
    if (o.kind == Operand::Mem) (void)e.read(o, 2);
    e.write(o, 2, R.sr());
    e.cycles += MODE(op) == 0 ? 6 : 8;
}
OP(op_move_to_ccr) {
    const Operand o = e.ea(MODE(op), REG(op), 2);
    R.set_ccr(e.read(o, 2));
    e.cycles += 12;
}
OP(op_move_to_sr) {
    if (!R.s) return e.privilege_violation();
    const Operand o = e.ea(MODE(op), REG(op), 2);
    R.set_sr(static_cast<u16>(e.read(o, 2)));
    e.cycles += 12;
}
OP(op_nbcd) {
    const Operand o = e.ea(MODE(op), REG(op), 1);
    const u8 d = static_cast<u8>(e.read(o, 1));
    e.write(o, 1, alu::nbcd(R, d));
    e.cycles += MODE(op) == 0 ? 6 : 8;
}
OP(op_swap) {
    u32 &d = R.d[REG(op)];
    d = (d >> 16) | (d << 16);
    alu::logic(R, d, 4);
    e.cycles += 4;
}
OP(op_pea) {
    const u32 addr = e.control_address(MODE(op), REG(op));
    e.push32(addr);
    e.cycles += kPeaTime[control_index(MODE(op), REG(op))];
}
OP(op_ext) {
    u32 &d = R.d[REG(op)];
    if (op & 0x40) {
        d = sext(d, 2);
        alu::logic(R, d, 4);
    } else {
        d = (d & 0xffff0000u) | (sext(d, 1) & 0xffff);
        alu::logic(R, d, 2);
    }
    e.cycles += 4;
}
OP(op_movem_to_mem) {
    const int size = (op & 0x40) ? 4 : 2;
    const u16 list = e.fetch();
    const unsigned mode = MODE(op), reg = REG(op);
    int n = 0;
    if (mode == 4) {
        u32 addr = R.a[reg];
        for (int i = 0; i < 16; ++i) {
            if (!(list & (1u << i))) continue;
            const unsigned regno = 15 - i;  // bit 0 is A7 in predecrement mode
            const u32 v = regno < 8 ? R.d[regno] : R.a[regno - 8];
            addr -= size;
            e.wr(addr, size, v);
            ++n;
        }
        R.a[reg] = addr;
        e.cycles += 8 + n * (size == 4 ? 8 : 4);
        return;
    }
    u32 addr = e.control_address(mode, reg);
    for (int i = 0; i < 16; ++i) {
        if (!(list & (1u << i))) continue;
        const u32 v = i < 8 ? R.d[i] : R.a[i - 8];
        e.wr(addr, size, v);
        addr += size;
        ++n;
    }
    e.cycles += kMovemToMemTime[control_index(mode, reg)] + n * (size == 4 ? 8 : 4);
}
OP(op_movem_to_reg) {
    const int size = (op & 0x40) ? 4 : 2;
    const u16 list = e.fetch();
    const unsigned mode = MODE(op), reg = REG(op);
    u32 addr = mode == 3 ? R.a[reg] : e.control_address(mode, reg);
    int n = 0;
    for (int i = 0; i < 16; ++i) {
        if (!(list & (1u << i))) continue;
        const u32 v = sext(e.rd(addr, size), size);
        if (i < 8) R.d[i] = v;
        else R.a[i - 8] = v;
        addr += size;
        ++n;
    }
    (void)e.rd16(addr);  // the 68000 reads one word past the list
    if (mode == 3) {
        R.a[reg] = addr;
        e.cycles += 12 + n * (size == 4 ? 8 : 4);
    } else {
        e.cycles += kMovemToRegTime[control_index(mode, reg)] + n * (size == 4 ? 8 : 4);
    }
}
OP(op_tst) {
    const int size = size_of(op);
    const Operand o = e.ea(MODE(op), REG(op), size);
    alu::logic(R, e.read(o, size), size);
    e.cycles += 4;
}
OP(op_tas) {
    const Operand o = e.ea(MODE(op), REG(op), 1);
    const u32 v = e.read(o, 1);
    alu::logic(R, v, 1);
    e.write(o, 1, v | 0x80);
    e.cycles += MODE(op) == 0 ? 4 : 10;
}
OP(op_trap) {
    e.exception(32 + (op & 15), R.pc);
    e.cycles += 34;
}
OP(op_link) {
    const unsigned reg = REG(op);
    const u32 disp = sext(e.fetch(), 2);
    R.a[7] -= 4;
    e.wr32(R.a[7], R.a[reg]);
    R.a[reg] = R.a[7];
    R.a[7] += disp;
    e.cycles += 16;
}
OP(op_unlk) {
    const unsigned reg = REG(op);
    R.a[7] = R.a[reg];
    const u32 v = e.pop32();
    R.a[reg] = v;
    e.cycles += 12;
}
OP(op_move_usp) {
    if (!R.s) return e.privilege_violation();
    if (op & 8) R.a[REG(op)] = R.usp();
    else R.set_usp(R.a[REG(op)]);
    e.cycles += 4;
}
OP(op_reset) {
    if (!R.s) return e.privilege_violation();
    e.bus.reset_devices();
    e.cycles += 132;
}
OP(op_nop) { e.cycles += 4; }
OP(op_stop) {
    if (!R.s) return e.privilege_violation();
    R.set_sr(e.fetch());
    R.stopped = true;
    e.cycles += 4;
}
OP(op_rte) {
    if (!R.s) return e.privilege_violation();
    const u16 sr = e.pop16();
    const u32 pc = e.pop32();
    R.set_sr(sr);
    R.pc = pc;
    e.cycles += 20;
}
OP(op_rts) {
    R.pc = e.pop32();
    e.cycles += 16;
}
OP(op_trapv) {
    if (R.v) {
        e.exception(7, R.pc);
        e.cycles += 34;
    } else {
        e.cycles += 4;
    }
}
OP(op_rtr) {
    const u16 ccr = e.pop16();
    const u32 pc = e.pop32();
    R.set_ccr(ccr);
    R.pc = pc;
    e.cycles += 20;
}
OP(op_jsr) {
    const u32 addr = e.control_address(MODE(op), REG(op));
    if (addr & 1) throw AddressError{addr, true, true};  // faults before the return address is pushed
    e.push32(R.pc);
    R.pc = addr;
    e.cycles += kJsrTime[control_index(MODE(op), REG(op))];
}
OP(op_jmp) {
    R.pc = e.control_address(MODE(op), REG(op));
    e.cycles += kJmpTime[control_index(MODE(op), REG(op))];
}
OP(op_lea) {
    R.a[REG2(op)] = e.control_address(MODE(op), REG(op));
    e.cycles += kLeaTime[control_index(MODE(op), REG(op))];
}
OP(op_chk) {
    const Operand o = e.ea(MODE(op), REG(op), 2);
    const s16 bound = static_cast<s16>(e.read(o, 2));
    const s16 v = static_cast<s16>(R.d[REG2(op)]);
    R.z = v == 0;
    R.v = 0;
    R.c = 0;
    if (v < 0) {
        R.n = 1;
        e.exception(6, R.pc);
        e.cycles += v > bound ? 38 : 40;
    } else if (v > bound) {
        R.n = 0;
        e.exception(6, R.pc);
        e.cycles += 38;
    } else {
        e.cycles += 10;
    }
}

// --- line 5: ADDQ, SUBQ, Scc, DBcc -------------------------------------------

OP(op_addq_subq) {
    const int size = size_of(op);
    u32 data = (op >> 9) & 7;
    if (!data) data = 8;
    const bool sub = op & 0x100;
    if (MODE(op) == 1) {
        u32 &a = R.a[REG(op)];
        a = sub ? a - data : a + data;
        e.cycles += size == 4 ? 6 : 8;  // as measured by SingleStepTests
        return;
    }
    const Operand o = e.ea(MODE(op), REG(op), size);
    const u32 d = e.read(o, size);
    e.write(o, size, sub ? alu::sub(R, data, d, size, false) : alu::add(R, data, d, size, false));
    e.cycles += MODE(op) == 0 ? (size == 4 ? 8 : 4) : (size == 4 ? 12 : 8);
}
OP(op_scc) {
    const bool t = alu::cond(R, (op >> 8) & 15);
    const Operand o = e.ea(MODE(op), REG(op), 1);
    if (o.kind == Operand::Mem) (void)e.read(o, 1);
    e.write(o, 1, t ? 0xff : 0);
    e.cycles += MODE(op) == 0 ? (t ? 6 : 4) : 8;
}
OP(op_dbcc) {
    const u32 base = R.pc;
    const u32 disp = sext(e.fetch(), 2);
    if (alu::cond(R, (op >> 8) & 15)) {
        e.cycles += 12;
        return;
    }
    u32 &d = R.d[REG(op)];
    const u16 count = static_cast<u16>(d - 1);
    d = (d & 0xffff0000u) | count;
    if (count != 0xffff) {
        R.pc = base + disp;
        e.cycles += 10;
    } else {
        e.cycles += 14;
    }
}

// --- line 6: Bcc, BRA, BSR ---------------------------------------------------

OP(op_bcc) {
    const u32 base = R.pc;
    u32 disp = sext(op & 0xff, 1);
    const bool word = (op & 0xff) == 0;
    if (word) disp = sext(e.fetch(), 2);
    const unsigned cc = (op >> 8) & 15;
    if (cc == 1) {  // BSR
        e.push32(R.pc);
        R.pc = base + disp;
        e.cycles += 18;
        return;
    }
    if (cc == 0 || alu::cond(R, cc)) {
        R.pc = base + disp;
        e.cycles += 10;
    } else {
        e.cycles += word ? 12 : 8;
    }
}

// --- line 7: MOVEQ -------------------------------------------------------------

OP(op_moveq) {
    const u32 v = sext(op & 0xff, 1);
    R.d[REG2(op)] = v;
    alu::logic(R, v, 4);
    e.cycles += 4;
}

// --- lines 8, 9, B, C, D: two-operand arithmetic and logic ------------------

enum AluKind { kOr, kAnd, kSub, kAdd, kCmp, kEor };

template <AluKind K>
u32 alu2(Exec &e, u32 s, u32 d, int size) {
    switch (K) {
    case kOr: d |= s; alu::logic(e.r, d, size); return d;
    case kAnd: d &= s; alu::logic(e.r, d, size); return d;
    case kEor: d ^= s; alu::logic(e.r, d, size); return d;
    case kSub: return alu::sub(e.r, s, d, size, false);
    case kAdd: return alu::add(e.r, s, d, size, false);
    default: alu::cmp(e.r, s, d, size); return d;
    }
}

// <ea> op Dn -> Dn
template <AluKind K>
void op_ea_to_dn(Exec &e, u16 op) {
    const int size = size_of(op);
    const Operand src = e.ea(MODE(op), REG(op), size);
    const u32 s = e.read(src, size);
    const unsigned dreg = REG2(op);
    const u32 res = alu2<K>(e, s, R.d[dreg] & mask(size), size);
    if (K != kCmp) e.set_dreg(dreg, size, res);
    if (size == 4) e.cycles += (K != kCmp && reg_or_imm(MODE(op), REG(op))) ? 8 : 6;
    else e.cycles += 4;
}

// Dn op <ea> -> <ea>
template <AluKind K>
void op_dn_to_ea(Exec &e, u16 op) {
    const int size = size_of(op);
    const Operand dst = e.ea(MODE(op), REG(op), size);
    const u32 d = e.read(dst, size);
    const u32 res = alu2<K>(e, R.d[REG2(op)] & mask(size), d, size);
    e.write(dst, size, res);
    if (dst.kind == Operand::DReg) e.cycles += size == 4 ? 8 : 4;  // EOR Dn,Dn
    else e.cycles += size == 4 ? 12 : 8;
}

template <AluKind K>
void op_addr(Exec &e, u16 op) {  // ADDA, SUBA, CMPA
    const int size = (op & 0x100) ? 4 : 2;
    const Operand src = e.ea(MODE(op), REG(op), size);
    const u32 s = sext(e.read(src, size), size);
    u32 &a = R.a[REG2(op)];
    if (K == kCmp) {
        alu::cmp(R, s, a, 4);
        e.cycles += 6;
        return;
    }
    a = K == kAdd ? a + s : a - s;
    if (size == 2) e.cycles += 8;
    else e.cycles += reg_or_imm(MODE(op), REG(op)) ? 8 : 6;
}

template <bool Add>
void op_addx_subx(Exec &e, u16 op) {
    const int size = size_of(op);
    const unsigned rx = REG(op), ry = REG2(op);
    if (op & 8) {
        R.a[rx] -= (rx == 7 && size == 1) ? 2 : size;
        const u32 s = e.rd(R.a[rx], size);
        R.a[ry] -= (ry == 7 && size == 1) ? 2 : size;
        const u32 d = e.rd(R.a[ry], size);
        e.wr(R.a[ry], size, Add ? alu::add(R, s, d, size, true) : alu::sub(R, s, d, size, true));
        e.cycles += size == 4 ? 30 : 18;
    } else {
        const u32 s = R.d[rx] & mask(size), d = R.d[ry] & mask(size);
        e.set_dreg(ry, size, Add ? alu::add(R, s, d, size, true) : alu::sub(R, s, d, size, true));
        e.cycles += size == 4 ? 8 : 4;
    }
}

template <bool Add>
void op_abcd_sbcd(Exec &e, u16 op) {
    const unsigned rx = REG(op), ry = REG2(op);
    if (op & 8) {
        R.a[rx] -= rx == 7 ? 2 : 1;
        const u8 s = e.rd8(R.a[rx]);
        R.a[ry] -= ry == 7 ? 2 : 1;
        const u8 d = e.rd8(R.a[ry]);
        e.wr8(R.a[ry], Add ? alu::abcd(R, s, d) : alu::sbcd(R, s, d));
        e.cycles += 18;
    } else {
        const u8 s = static_cast<u8>(R.d[rx]), d = static_cast<u8>(R.d[ry]);
        e.set_dreg(ry, 1, Add ? alu::abcd(R, s, d) : alu::sbcd(R, s, d));
        e.cycles += 6;
    }
}

OP(op_cmpm) {
    const int size = size_of(op);
    const unsigned ry = REG(op), rx = REG2(op);
    const u32 s = e.rd(R.a[ry], size);
    R.a[ry] += (ry == 7 && size == 1) ? 2 : size;
    const u32 d = e.rd(R.a[rx], size);
    R.a[rx] += (rx == 7 && size == 1) ? 2 : size;
    alu::cmp(R, s, d, size);
    e.cycles += size == 4 ? 20 : 12;
}

OP(op_mulu) {
    const Operand src = e.ea(MODE(op), REG(op), 2);
    const u32 s = e.read(src, 2);
    u32 &d = R.d[REG2(op)];
    d = (d & 0xffff) * s;
    alu::logic(R, d, 4);
    e.cycles += 38 + 2 * alu::popcount16(s);
}
OP(op_muls) {
    const Operand src = e.ea(MODE(op), REG(op), 2);
    const u32 s = e.read(src, 2);
    u32 &d = R.d[REG2(op)];
    d = static_cast<u32>(static_cast<s32>(static_cast<s16>(d)) * static_cast<s32>(static_cast<s16>(s)));
    alu::logic(R, d, 4);
    e.cycles += 38 + 2 * alu::popcount16((s << 1) ^ s);
}
OP(op_divu) {
    const Operand src = e.ea(MODE(op), REG(op), 2);
    const u32 s = e.read(src, 2);
    u32 &d = R.d[REG2(op)];
    if (s == 0) {
        R.n = 0;
        R.z = 0;
        R.v = 0;
        R.c = 0;
        e.exception(5, R.pc);
        e.cycles += 38;
        return;
    }
    e.cycles += alu::divu_cycles(d, static_cast<u16>(s));
    const u32 q = d / s;
    if (q > 0xffff) {  // overflow: N and Z keep their values
        R.v = 1;
        R.c = 0;
        return;
    }
    const u32 rem = d % s;
    d = (rem << 16) | q;
    R.n = (q & 0x8000) != 0;
    R.z = q == 0;
    R.v = 0;
    R.c = 0;
}
OP(op_divs) {
    const Operand src = e.ea(MODE(op), REG(op), 2);
    const s32 s = static_cast<s16>(e.read(src, 2));
    u32 &d = R.d[REG2(op)];
    if (s == 0) {
        R.n = 0;
        R.z = 0;
        R.v = 0;
        R.c = 0;
        e.exception(5, R.pc);
        e.cycles += 38;
        return;
    }
    const s32 dividend = static_cast<s32>(d);
    e.cycles += alu::divs_cycles(dividend, static_cast<s16>(s));
    if (dividend == static_cast<s32>(0x80000000u) && s == -1) {  // overflow: N and Z keep their values
        R.v = 1;
        R.c = 0;
        return;
    }
    const s32 q = dividend / s;
    if (q < -32768 || q > 32767) {
        R.v = 1;
        R.c = 0;
        return;
    }
    const s32 rem = dividend % s;
    d = (static_cast<u32>(rem) << 16) | (static_cast<u32>(q) & 0xffff);
    R.n = (q & 0x8000) != 0;
    R.z = (q & 0xffff) == 0;
    R.v = 0;
    R.c = 0;
}

OP(op_exg) {
    const unsigned rx = REG2(op), ry = REG(op);
    switch ((op >> 3) & 0x1f) {
    case 0x08: std::swap(R.d[rx], R.d[ry]); break;
    case 0x09: std::swap(R.a[rx], R.a[ry]); break;
    default: std::swap(R.d[rx], R.a[ry]); break;
    }
    e.cycles += 6;
}

// --- line E: shifts and rotates -------------------------------------------------

OP(op_shift_reg) {
    const int size = size_of(op);
    const unsigned field = REG2(op);
    const unsigned count = (op & 0x20) ? (R.d[field] & 63) : (field ? field : 8);
    const unsigned reg = REG(op);
    const u32 v = alu::shift(R, (op >> 3) & 3, op & 0x100, R.d[reg], count, size);
    e.set_dreg(reg, size, v);
    e.cycles += (size == 4 ? 8 : 6) + 2 * static_cast<int>(count);
}
OP(op_shift_mem) {
    const Operand o = e.ea(MODE(op), REG(op), 2);
    const u32 v = e.read(o, 2);
    e.write(o, 2, alu::shift(R, (op >> 9) & 3, op & 0x100, v, 1, 2));
    e.cycles += 8;
}

#undef OP
#undef R

// --- decoding ---------------------------------------------------------------------

Handler decode_line4(u16 op) {
    const unsigned mode = MODE(op), reg = REG(op);
    const unsigned ss = (op >> 6) & 3;
    if (op & 0x100) {
        if (ss == 3) return ea_ok(op, EA_CONTROL) ? op_lea : op_illegal;
        if (ss == 2) return ea_ok(op, EA_DATA) ? op_chk : op_illegal;
        return op_illegal;
    }
    switch ((op >> 8) & 0xf) {
    case 0x0:
        if (ss == 3) return ea_ok(op, EA_DATA_ALT) ? op_move_from_sr : op_illegal;
        return ea_ok(op, EA_DATA_ALT) ? op_negx : op_illegal;
    case 0x2:
        if (ss == 3) return op_illegal;
        return ea_ok(op, EA_DATA_ALT) ? op_clr : op_illegal;
    case 0x4:
        if (ss == 3) return ea_ok(op, EA_DATA) ? op_move_to_ccr : op_illegal;
        return ea_ok(op, EA_DATA_ALT) ? op_neg : op_illegal;
    case 0x6:
        if (ss == 3) return ea_ok(op, EA_DATA) ? op_move_to_sr : op_illegal;
        return ea_ok(op, EA_DATA_ALT) ? op_not : op_illegal;
    case 0x8:
        if (ss == 0) return ea_ok(op, EA_DATA_ALT) ? op_nbcd : op_illegal;
        if (ss == 1) {
            if (mode == 0) return op_swap;
            return ea_ok(op, EA_CONTROL) ? op_pea : op_illegal;
        }
        if (mode == 0) return op_ext;
        return ea_ok(op, EA_CTRL_ALT | EA_PREDEC) ? op_movem_to_mem : op_illegal;
    case 0xa:
        if (op == 0x4afc) return op_illegal;
        if (ss == 3) return ea_ok(op, EA_DATA_ALT) ? op_tas : op_illegal;
        return ea_ok(op, EA_DATA_ALT) ? op_tst : op_illegal;
    case 0xc:
        if (ss >= 2) return ea_ok(op, EA_CONTROL | EA_POSTINC) ? op_movem_to_reg : op_illegal;
        return op_illegal;
    case 0xe:
        if (ss == 2) return ea_ok(op, EA_CONTROL) ? op_jsr : op_illegal;
        if (ss == 3) return ea_ok(op, EA_CONTROL) ? op_jmp : op_illegal;
        if (ss == 1) {
            switch ((op >> 3) & 7) {
            case 0:
            case 1: return op_trap;
            case 2: return op_link;
            case 3: return op_unlk;
            case 4:
            case 5: return op_move_usp;
            case 6:
                switch (reg) {
                case 0: return op_reset;
                case 1: return op_nop;
                case 2: return op_stop;
                case 3: return op_rte;
                case 5: return op_rts;
                case 6: return op_trapv;
                case 7: return op_rtr;
                default: return op_illegal;
                }
            default: return op_illegal;
            }
        }
        return op_illegal;
    default: return op_illegal;
    }
}

Handler decode(u16 op) {
    const unsigned mode = MODE(op), reg = REG(op);
    const unsigned opmode = (op >> 6) & 7;
    const unsigned ss = (op >> 6) & 3;
    const bool byte_ok_all = ea_ok(op, EA_ALL & ~EA_AN);
    switch (op >> 12) {
    case 0x0: {
        if (op & 0x100) {
            if (mode == 1) return op_movep;
            return ea_ok(op, ss == 0 ? EA_DATA : EA_DATA_ALT) ? op_bit_dynamic : op_illegal;
        }
        const unsigned kind = (op >> 9) & 7;
        if (kind == 4) return ea_ok(op, ss == 0 ? (EA_DATA & ~EA_IMM) : EA_DATA_ALT) ? op_bit_static : op_illegal;
        if (kind == 7 || ss == 3) return op_illegal;
        if ((kind == 0 || kind == 1 || kind == 5) && (op & 0x3f) == 0x3c) {
            if (ss == 0) return op_imm_ccr;
            if (ss == 1) return op_imm_sr;
            return op_illegal;
        }
        return ea_ok(op, EA_DATA_ALT) ? op_imm : op_illegal;
    }
    case 0x1:
    case 0x2:
    case 0x3: {
        const int size = (op >> 12) == 1 ? 1 : (op >> 12) == 3 ? 2 : 4;
        if (!ea_ok(op, size == 1 ? (EA_ALL & ~EA_AN) : EA_ALL)) return op_illegal;
        const unsigned dmode = (op >> 6) & 7, dreg = REG2(op);
        if (dmode == 1) return size == 1 ? op_illegal : op_move;
        return (ea_class(dmode, dreg) & EA_DATA_ALT) ? op_move : op_illegal;
    }
    case 0x4: return decode_line4(op);
    case 0x5:
        if (ss == 3) {
            if (mode == 1) return op_dbcc;
            return ea_ok(op, EA_DATA_ALT) ? op_scc : op_illegal;
        }
        return ea_ok(op, ss == 0 ? EA_DATA_ALT : EA_ALTERABLE) ? op_addq_subq : op_illegal;
    case 0x6: return op_bcc;
    case 0x7: return (op & 0x100) ? op_illegal : op_moveq;
    case 0x8:
        if (opmode == 3) return ea_ok(op, EA_DATA) ? op_divu : op_illegal;
        if (opmode == 7) return ea_ok(op, EA_DATA) ? op_divs : op_illegal;
        if (opmode == 4 && mode <= 1) return op_abcd_sbcd<false>;
        if (opmode < 3) return ea_ok(op, EA_DATA) ? op_ea_to_dn<kOr> : op_illegal;
        return ea_ok(op, EA_MEM_ALT) ? op_dn_to_ea<kOr> : op_illegal;
    case 0x9:
    case 0xd: {
        const bool add = (op >> 12) == 0xd;
        if (opmode == 3 || opmode == 7) return ea_ok(op, EA_ALL) ? (add ? op_addr<kAdd> : op_addr<kSub>) : op_illegal;
        if (opmode >= 4 && mode <= 1) return add ? op_addx_subx<true> : op_addx_subx<false>;
        if (opmode < 3) {
            if (!(ss == 0 ? byte_ok_all : ea_ok(op, EA_ALL))) return op_illegal;
            return add ? op_ea_to_dn<kAdd> : op_ea_to_dn<kSub>;
        }
        return ea_ok(op, EA_MEM_ALT) ? (add ? op_dn_to_ea<kAdd> : op_dn_to_ea<kSub>) : op_illegal;
    }
    case 0xa: return op_linea;
    case 0xb:
        if (opmode == 3 || opmode == 7) return ea_ok(op, EA_ALL) ? op_addr<kCmp> : op_illegal;
        if (opmode < 3) return (ss == 0 ? byte_ok_all : ea_ok(op, EA_ALL)) ? op_ea_to_dn<kCmp> : op_illegal;
        if (mode == 1) return op_cmpm;
        return ea_ok(op, EA_DATA_ALT) ? op_dn_to_ea<kEor> : op_illegal;
    case 0xc:
        if (opmode == 3) return ea_ok(op, EA_DATA) ? op_mulu : op_illegal;
        if (opmode == 7) return ea_ok(op, EA_DATA) ? op_muls : op_illegal;
        if (opmode == 4 && mode <= 1) return op_abcd_sbcd<true>;
        if (opmode == 5 && mode <= 1) return op_exg;
        if (opmode == 6 && mode == 1) return op_exg;
        if (opmode < 3) return ea_ok(op, EA_DATA) ? op_ea_to_dn<kAnd> : op_illegal;
        return ea_ok(op, EA_MEM_ALT) ? op_dn_to_ea<kAnd> : op_illegal;
    case 0xe:
        if (ss == 3) {
            if (op & 0x800) return op_illegal;
            return ea_ok(op, EA_MEM_ALT) ? op_shift_mem : op_illegal;
        }
        return op_shift_reg;
    default: return op_linef;
    }
    (void)reg;
}

const std::array<Handler, 65536> &table() {
    static const std::array<Handler, 65536> t = [] {
        std::array<Handler, 65536> out{};
        for (u32 op = 0; op < 65536; ++op) out[op] = decode(static_cast<u16>(op));
        return out;
    }();
    return t;
}

}  // namespace

Cpu::Cpu(Bus &bus) : bus_(bus) { (void)table(); }

void Cpu::reset() {
    r_ = Registers{};
    irq_level_ = 0;
    last_irq_level_ = 0;
    Exec e(*this);
    r_.a[7] = e.rd32(0);
    r_.pc = e.rd32(4);
}

int Cpu::step() {
    Exec e(*this);
    if (r_.halted) {
        total_cycles_ += 4;
        return 4;
    }
    try {
        const int level = irq_level_;
        const bool nmi_edge = level == 7 && last_irq_level_ != 7;
        last_irq_level_ = level;
        if (level > r_.ipl_mask || nmi_edge) {
            e.interrupt(level);
        } else if (r_.stopped) {
            e.cycles += 4;
        } else {
            const bool trace = r_.t;
            e.instr_pc = r_.pc;
            if (coverage_on) mark_covered(r_.pc);
            const u16 op = e.fetch();
            e.ir = op;
            table()[op](e, op);
            // The prefetch after a jump to an odd address faults within the instruction.
            if (r_.pc & 1) throw AddressError{r_.pc, true, true};
            if (trace) {
                e.exception(9, r_.pc);
                e.cycles += 34;
            }
        }
    } catch (const AddressError &ae) {
        e.take(ae);
    }
    total_cycles_ += static_cast<u64>(e.cycles);
    return e.cycles;
}

s64 Cpu::run(s64 cycles) {
    const u64 start = total_cycles_;
    if (cycles <= 0) return 0;
    const u64 end = start + static_cast<u64>(cycles);
    while (total_cycles_ < end) {
        // Native code, where there is some for PC and the interpreter would
        // run an instruction there (no interrupt to take, not stopped,
        // halted or tracing). It returns at the next point where the
        // interpreter would do anything else.
        if (!native_.empty() && !r_.halted && !r_.stopped && !r_.t) {
            const u32 pc = r_.pc;
            const int level = irq_level_;
            const bool irq = level > r_.ipl_mask || (level == 7 && last_irq_level_ != 7);
            if (!irq && !(pc & 1) && (pc >> 1) < native_.size()) {
                if (const NativeFn fn = native_[pc >> 1]) {
                    last_irq_level_ = level;
                    Native c{*this, r_, bus_, total_cycles_, end, irq_level_, level};
                    const u64 before = total_cycles_;
                    fn(c);
                    if (total_cycles_ != before) {
                        ++native_entries_;
                        native_cycles_ += total_cycles_ - before;
                        continue;
                    }
                }
            }
        }
        step();
    }
    return static_cast<s64>(total_cycles_ - start);
}

void Cpu::attach(const Program *program) {
    program_ = program;
    native_.clear();
    if (!program) return;
    native_.assign(program->rom_size / 2, nullptr);
    for (u32 i = 0; i < program->chunk_count; ++i) {
        const NativeChunk &chunk = program->chunks[i];
        for (u32 j = 0; j < chunk.count; ++j) {
            const u32 pc = chunk.pcs[j];
            if (!(pc & 1) && pc < program->rom_size) native_[pc >> 1] = chunk.fn;
        }
    }
}

// --- what generated code calls --------------------------------------------------

void Native::step() { cpu.step(); }

void Native::exception(u16 ir, unsigned vector, u32 return_pc, int before, int after) {
    Exec e(cpu);
    e.ir = ir;
    e.cycles = before;
    try {
        e.exception(vector, return_pc);
        e.cycles += after;
        if (r.pc & 1) throw AddressError{r.pc, true, true};
    } catch (const AddressError &ae) {
        e.take(ae);
    }
    now += static_cast<u64>(e.cycles);
}

void Native::pc_address_error(u16 ir, int before) {
    Exec e(cpu);
    e.ir = ir;
    e.cycles = before;
    e.take(AddressError{r.pc, true, true});
    now += static_cast<u64>(e.cycles);
}

// --- coverage ------------------------------------------------------------------------

void set_coverage(bool on) {
    coverage_on = on;
    if (on && coverage_bits.empty()) coverage_bits.assign((kAddressMask + 1) / 16, 0);
}

std::vector<u32> covered() {
    std::vector<u32> out;
    for (size_t i = 0; i < coverage_bits.size(); ++i) {
        if (!coverage_bits[i]) continue;
        for (unsigned b = 0; b < 8; ++b)
            if (coverage_bits[i] & (1u << b)) out.push_back(static_cast<u32>((i * 8 + b) * 2));
    }
    return out;
}

// --- the interpreter's handler for each opcode, for the recompiler -------------------

Op classify(u16 opcode) {
    static const std::array<Op, 65536> kinds = [] {
        const std::pair<Handler, Op> named[] = {
            {op_illegal, Op::Illegal}, {op_linea, Op::LineA}, {op_linef, Op::LineF},
            {op_imm, Op::Imm}, {op_imm_ccr, Op::ImmCcr}, {op_imm_sr, Op::ImmSr},
            {op_bit_dynamic, Op::BitDynamic}, {op_bit_static, Op::BitStatic}, {op_movep, Op::Movep},
            {op_move, Op::Move}, {op_negx, Op::Negx}, {op_neg, Op::Neg}, {op_not, Op::Not}, {op_clr, Op::Clr},
            {op_move_from_sr, Op::MoveFromSr}, {op_move_to_ccr, Op::MoveToCcr}, {op_move_to_sr, Op::MoveToSr},
            {op_nbcd, Op::Nbcd}, {op_swap, Op::Swap}, {op_pea, Op::Pea}, {op_ext, Op::Ext},
            {op_movem_to_mem, Op::MovemToMem}, {op_movem_to_reg, Op::MovemToReg}, {op_tst, Op::Tst},
            {op_tas, Op::Tas}, {op_trap, Op::Trap}, {op_link, Op::Link}, {op_unlk, Op::Unlk},
            {op_move_usp, Op::MoveUsp}, {op_reset, Op::Reset}, {op_nop, Op::Nop}, {op_stop, Op::Stop},
            {op_rte, Op::Rte}, {op_rts, Op::Rts}, {op_trapv, Op::Trapv}, {op_rtr, Op::Rtr}, {op_jsr, Op::Jsr},
            {op_jmp, Op::Jmp}, {op_lea, Op::Lea}, {op_chk, Op::Chk}, {op_addq_subq, Op::AddqSubq},
            {op_scc, Op::Scc}, {op_dbcc, Op::Dbcc}, {op_bcc, Op::Bcc}, {op_moveq, Op::Moveq},
            {op_ea_to_dn<kOr>, Op::OrEaDn}, {op_ea_to_dn<kAnd>, Op::AndEaDn}, {op_ea_to_dn<kSub>, Op::SubEaDn},
            {op_ea_to_dn<kAdd>, Op::AddEaDn}, {op_ea_to_dn<kCmp>, Op::CmpEaDn},
            {op_dn_to_ea<kOr>, Op::OrDnEa}, {op_dn_to_ea<kAnd>, Op::AndDnEa}, {op_dn_to_ea<kSub>, Op::SubDnEa},
            {op_dn_to_ea<kAdd>, Op::AddDnEa}, {op_dn_to_ea<kEor>, Op::EorDnEa},
            {op_addr<kAdd>, Op::Adda}, {op_addr<kSub>, Op::Suba}, {op_addr<kCmp>, Op::Cmpa},
            {op_addx_subx<true>, Op::Addx}, {op_addx_subx<false>, Op::Subx},
            {op_abcd_sbcd<true>, Op::Abcd}, {op_abcd_sbcd<false>, Op::Sbcd}, {op_cmpm, Op::Cmpm},
            {op_mulu, Op::Mulu}, {op_muls, Op::Muls}, {op_divu, Op::Divu}, {op_divs, Op::Divs},
            {op_exg, Op::Exg}, {op_shift_reg, Op::ShiftReg}, {op_shift_mem, Op::ShiftMem},
        };
        std::array<Op, 65536> out{};
        for (u32 op = 0; op < 65536; ++op) {
            const Handler h = table()[op];
            out[op] = Op::Illegal;
            for (const auto &[handler, kind] : named)
                if (handler == h) out[op] = kind;
        }
        return out;
    }();
    return kinds[opcode];
}

namespace {

// Extension words of an effective address.
int ea_words(unsigned mode, unsigned reg, int size) {
    switch (mode) {
    case 5:
    case 6: return 1;
    case 7:
        switch (reg) {
        case 0: return 1;
        case 1: return 2;
        case 2:
        case 3: return 1;
        case 4: return size == 4 ? 2 : 1;
        default: return 0;
        }
    default: return 0;
    }
}

int ext_words(u16 op, Op k) {
    const unsigned mode = (op >> 3) & 7, reg = op & 7;
    switch (k) {
    case Op::Imm: return (size_of(op) == 4 ? 2 : 1) + ea_words(mode, reg, size_of(op));
    case Op::ImmCcr:
    case Op::ImmSr:
    case Op::Movep:
    case Op::Link:
    case Op::Stop:
    case Op::Dbcc: return 1;
    case Op::BitDynamic: return ea_words(mode, reg, 1);
    case Op::BitStatic: return 1 + ea_words(mode, reg, 1);
    case Op::Move: {
        const int size = (op >> 12) == 1 ? 1 : (op >> 12) == 3 ? 2 : 4;
        return ea_words(mode, reg, size) + ea_words((op >> 6) & 7, (op >> 9) & 7, size);
    }
    case Op::Negx:
    case Op::Neg:
    case Op::Not:
    case Op::Clr:
    case Op::Tst:
    case Op::AddqSubq:
    case Op::OrEaDn:
    case Op::AndEaDn:
    case Op::SubEaDn:
    case Op::AddEaDn:
    case Op::CmpEaDn:
    case Op::OrDnEa:
    case Op::AndDnEa:
    case Op::SubDnEa:
    case Op::AddDnEa:
    case Op::EorDnEa: return ea_words(mode, reg, size_of(op));
    case Op::MoveFromSr:
    case Op::MoveToCcr:
    case Op::MoveToSr:
    case Op::Chk:
    case Op::Mulu:
    case Op::Muls:
    case Op::Divu:
    case Op::Divs:
    case Op::ShiftMem: return ea_words(mode, reg, 2);
    case Op::Nbcd:
    case Op::Tas:
    case Op::Scc: return ea_words(mode, reg, 1);
    case Op::Pea:
    case Op::Jsr:
    case Op::Jmp:
    case Op::Lea: return ea_words(mode, reg, 4);
    case Op::MovemToMem:
    case Op::MovemToReg: return 1 + ea_words(mode, reg, 4);
    case Op::Bcc: return (op & 0xff) == 0 ? 1 : 0;
    case Op::Adda:
    case Op::Suba:
    case Op::Cmpa: return ea_words(mode, reg, (op & 0x100) ? 4 : 2);
    default: return 0;
    }
}

}  // namespace

int length(u16 opcode) { return 2 + 2 * ext_words(opcode, classify(opcode)); }


}  // namespace tad::m68k
