// SPDX-License-Identifier: GPL-3.0-or-later
// The 68000 recompiler. Each instruction's C++ follows the interpreter's
// handler for it (cpu/m68k/m68k.cpp) step by step: effective addresses,
// register updates, bus accesses in the same order, flags and cycles.
//
// Where an instruction could raise an address error, the code first checks
// the addresses it is about to use, before it changes anything; if one is
// odd, it lets the interpreter run the instruction instead, which raises the
// error exactly as it does. Instructions it doesn't translate (exceptions,
// SR changes, rarely used ones) call the interpreter too.
#include "recomp/m68k_gen.h"

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "cpu/m68k/m68k.h"
#include "cpu/m68k/m68k_alu.h"
#include "romset/crc32.h"

namespace tad::recomp {

namespace {

using m68k::Op;

std::string fmt(const char *f, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

std::string hex(u32 v) { return fmt("0x%xu", v); }

constexpr u32 sext8(u32 v) { return static_cast<u32>(static_cast<s32>(static_cast<s8>(v))); }
constexpr u32 sext16(u32 v) { return static_cast<u32>(static_cast<s32>(static_cast<s16>(v))); }

constexpr int size_of(u16 op) {
    switch ((op >> 6) & 3) {
    case 0: return 1;
    case 1: return 2;
    default: return 4;
    }
}

const char *mask_of(int size) { return size == 1 ? "0xffu" : size == 2 ? "0xffffu" : "0xffffffffu"; }
const char *rd_of(int size) { return size == 1 ? "rd8" : size == 2 ? "rd16" : "rd32"; }
const char *wr_of(int size) { return size == 1 ? "wr8" : size == 2 ? "wr16" : "wr32"; }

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

// The cycles the interpreter's Exec::ea() adds.
int ea_time(unsigned mode, unsigned reg, int size) {
    const bool l = size == 4;
    switch (mode) {
    case 0:
    case 1: return 0;
    case 2:
    case 3: return l ? 8 : 4;
    case 4: return l ? 10 : 6;
    case 5: return l ? 12 : 8;
    case 6: return l ? 14 : 10;
    default:
        switch (reg) {
        case 0: return l ? 12 : 8;
        case 1: return l ? 16 : 12;
        case 2: return l ? 12 : 8;
        case 3: return l ? 14 : 10;
        default: return l ? 8 : 4;
        }
    }
}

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

constexpr bool reg_or_imm(unsigned mode, unsigned reg) { return mode <= 1 || (mode == 7 && reg == 4); }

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

const char *op_name(Op k) {
    static const char *const names[] = {
        "illegal", "line A", "line F", "immediate", "to CCR", "to SR", "bit op", "bit op #", "movep", "move",
        "negx", "neg", "not", "clr", "move from SR", "move to CCR", "move to SR", "nbcd", "swap", "pea", "ext",
        "movem to memory", "movem to registers", "tst", "tas", "trap", "link", "unlk", "move usp", "reset", "nop",
        "stop", "rte", "rts", "trapv", "rtr", "jsr", "jmp", "lea", "chk", "addq/subq", "scc", "dbcc", "bcc",
        "moveq", "or", "and", "sub", "add", "cmp", "or", "and", "sub", "add", "eor", "adda", "suba", "cmpa",
        "addx", "subx", "abcd", "sbcd", "cmpm", "mulu", "muls", "divu", "divs", "exg", "shift", "shift",
    };
    return names[static_cast<int>(k)];
}

struct Insn {
    u32 pc;
    u16 op;
    Op kind;
    u32 next;
};

class Rom {
public:
    explicit Rom(std::span<const u8> data) : d_(data) {}
    u32 size() const { return static_cast<u32>(d_.size()); }
    bool has(u32 a, u32 n) const { return a < d_.size() && n <= d_.size() - a; }
    u16 w(u32 a) const { return static_cast<u16>((d_[a] << 8) | d_[a + 1]); }
    u32 l(u32 a) const { return (static_cast<u32>(w(a)) << 16) | w(a + 2); }

private:
    std::span<const u8> d_;
};

// --- finding the code -------------------------------------------------------------------

std::map<u32, Insn> find_code(const Rom &rom, std::vector<u32> work) {
    std::map<u32, Insn> code;
    while (!work.empty()) {
        const u32 pc = work.back();
        work.pop_back();
        if ((pc & 1) || !rom.has(pc, 2) || code.count(pc)) continue;
        const u16 op = rom.w(pc);
        const Op kind = m68k::classify(op);
        const u32 next = pc + static_cast<u32>(m68k_length(op));
        if (!rom.has(pc, next - pc)) continue;
        code[pc] = {pc, op, kind, next};
        const unsigned mode = (op >> 3) & 7, reg = op & 7;
        switch (kind) {
        case Op::Bcc: {
            const u32 disp = (op & 0xff) == 0 ? sext16(rom.w(pc + 2)) : sext8(op & 0xff);
            work.push_back(pc + 2 + disp);
            if (((op >> 8) & 15) != 0) work.push_back(next);  // not BRA
            break;
        }
        case Op::Dbcc:
            work.push_back(pc + 2 + sext16(rom.w(pc + 2)));
            work.push_back(next);
            break;
        case Op::Jmp:
        case Op::Jsr:
            if (mode == 7 && reg == 0) work.push_back(sext16(rom.w(pc + 2)));
            if (mode == 7 && reg == 1) work.push_back(rom.l(pc + 2));
            if (mode == 7 && reg == 2) work.push_back(pc + 2 + sext16(rom.w(pc + 2)));
            if (kind == Op::Jsr) work.push_back(next);
            break;
        case Op::Rts:
        case Op::Rte:
        case Op::Rtr:
        case Op::Illegal:
        case Op::LineA:
        case Op::LineF: break;
        default: work.push_back(next); break;
        }
    }
    return code;
}

// --- effective addresses ------------------------------------------------------------------

struct Ea {
    unsigned mode = 0, reg = 0;
    int size = 0;
    u32 disp = 0;   // modes 5, 6, 7.2, 7.3
    u16 brief = 0;  // modes 6, 7.3: the index word
    u32 value = 0;  // 7.0, 7.1: the address; 7.2: the address; 7.3: the base (PC); 7.4: the data

    bool is_dreg() const { return mode == 0; }
    bool is_areg() const { return mode == 1; }
    bool is_imm() const { return mode == 7 && reg == 4; }
    bool is_mem() const { return mode >= 2 && !is_imm(); }
    bool is_static() const { return mode == 7 && reg <= 2; }  // the address is known
    unsigned inc() const { return (reg == 7 && size == 1) ? 2u : static_cast<unsigned>(size); }
    // Address registers the address is made from (a bit each).
    unsigned uses_a() const {
        unsigned m = 0;
        if (mode >= 2 && mode <= 6) m |= 1u << reg;
        if ((mode == 6 || (mode == 7 && reg == 3)) && (brief & 0x8000)) m |= 1u << ((brief >> 12) & 7);
        return m;
    }
};

Ea decode_ea(const Rom &rom, unsigned mode, unsigned reg, int size, u32 &at) {
    Ea e;
    e.mode = mode;
    e.reg = reg;
    e.size = size;
    switch (mode) {
    case 5:
        e.disp = sext16(rom.w(at));
        at += 2;
        break;
    case 6:
        e.brief = rom.w(at);
        e.disp = sext8(e.brief & 0xff);
        at += 2;
        break;
    case 7:
        switch (reg) {
        case 0:
            e.value = sext16(rom.w(at));
            at += 2;
            break;
        case 1:
            e.value = rom.l(at);
            at += 4;
            break;
        case 2:
            e.value = at + sext16(rom.w(at));
            at += 2;
            break;
        case 3:
            e.brief = rom.w(at);
            e.disp = sext8(e.brief & 0xff);
            e.value = at;
            at += 2;
            break;
        case 4:
            if (size == 4) {
                e.value = rom.l(at);
                at += 4;
            } else {
                e.value = rom.w(at) & m68k::alu::mask(size);
                at += 2;
            }
            break;
        default: break;
        }
        break;
    default: break;
    }
    return e;
}

std::string index_of(u16 brief) {
    const unsigned x = (brief >> 12) & 7;
    const std::string reg = (brief & 0x8000) ? fmt("r.a[%u]", x) : fmt("r.d[%u]", x);
    return (brief & 0x800) ? reg : "sx16(" + reg + ")";
}

// The address of a memory operand, from the registers as they are now.
std::string address(const Ea &e) {
    switch (e.mode) {
    case 2:
    case 3: return fmt("r.a[%u]", e.reg);
    case 4: return fmt("(r.a[%u] - %uu)", e.reg, e.inc());
    case 5: return fmt("(r.a[%u] + %s)", e.reg, hex(e.disp).c_str());
    case 6: return fmt("(r.a[%u] + %s + %s)", e.reg, hex(e.disp).c_str(), index_of(e.brief).c_str());
    default:
        if (e.reg == 3) return fmt("(%s + %s)", hex(e.value + e.disp).c_str(), index_of(e.brief).c_str());
        return hex(e.value);
    }
}

// --- the code of one function ---------------------------------------------------------------

class Emitter {
public:
    Emitter(const Rom &rom, const std::set<u32> &here) : rom_(rom), here_(here) {}

    std::string code;
    u32 native = 0;

    void instruction(const Insn &d, bool has_following, u32 following) {
        d_ = d;
        following_ = has_following ? following : ~0u;
        std::string words;
        for (u32 a = d.pc; a < d.next; a += 2) words += fmt(" %04x", rom_.w(a));
        code += fmt("L%06x: //%s  %s\n", d.pc, words.c_str(), op_name(d.kind));
        body_.clear();
        checks_.clear();
        if (translate()) {
            ++native;
        } else {
            body_ = "    // interpreted\n";
            checks_.clear();
            line(fmt("r.pc = %s;", hex(d.pc).c_str()));
            line("c.step();");
            line("if (leave(c)) return;");
            line(fmt("if (r.pc != %s) goto top;", hex(d.next).c_str()));
            go(d.next);
        }
        code += body_;
    }

private:
    const Rom &rom_;
    const std::set<u32> &here_;
    Insn d_{};
    u32 following_ = ~0u;
    std::string body_;
    std::vector<std::string> checks_;  // addresses to check for evenness

    void line(const std::string &s) { body_ += "    " + s + "\n"; }

    // Code that goes on at `target` (from inside a block).
    std::string jump(u32 target) const {
        if (here_.count(target)) return fmt("goto L%06x;", target);
        return fmt("{ r.pc = %s; return; }", hex(target).c_str());
    }
    // Goes on at `target` after the instruction (falls through when it's next).
    void go(u32 target) {
        if (target == following_) return;
        if (here_.count(target)) {
            line(fmt("goto L%06x;", target));
        } else {
            line(fmt("r.pc = %s;", hex(target).c_str()));
            line("return;");
        }
    }
    // The end of an instruction that goes on at d.next.
    void finish(int cycles, const std::string &extra, bool bus) {
        add_cycles(cycles, extra);
        tail(bus);
    }
    // Returns if the interpreter would do something else next, else goes on at d.next.
    void tail(bool bus) {
        line(fmt("if (%s(c)) { r.pc = %s; return; }", bus ? "due" : "spent", hex(d_.next).c_str()));
        go(d_.next);
    }
    void add_cycles(int cycles, const std::string &extra) {
        if (extra.empty()) line(fmt("c.now += %d;", cycles));
        else line(fmt("c.now += %d + %s;", cycles, extra.c_str()));
    }
    // Taken branch to a known target: `cycles`, then go on there.
    void branch(u32 target, int cycles, bool bus, const char *indent = "    ") {
        line(fmt("%sc.now += %d;", indent, cycles));
        line(fmt("%sif (%s(c)) { r.pc = %s; return; }", indent, bus ? "due" : "spent", hex(target).c_str()));
        line(fmt("%s%s", indent, jump(target).c_str()));
    }
    // After a jump to an address known only at run time (r.pc holds it).
    void dispatch(int cycles, bool bus) {
        line(fmt("c.now += %d;", cycles));
        line(fmt("if (%s(c)) return;", bus ? "due" : "spent"));
        line("goto top;");
    }
    // The interpreter runs this instruction instead (nothing has changed yet).
    std::string fallback() const {
        return fmt("{ r.pc = %s; c.step(); if (leave(c)) return; if (r.pc != %s) goto top; %s }", hex(d_.pc).c_str(),
                   hex(d_.next).c_str(), jump(d_.next).c_str());
    }
    void check_even(const std::string &expr) { checks_.push_back(expr); }
    void emit_checks() {
        if (checks_.empty()) return;
        std::string cond;
        for (const std::string &c : checks_) cond += (cond.empty() ? "" : " | ") + c;
        line(fmt("if ((%s) & 1) %s", cond.c_str(), fallback().c_str()));
        checks_.clear();
    }

    // Operands: their address in a local, then the update of the register.
    struct Operand {
        Ea ea;
        std::string addr;  // local holding the address (memory operands)
    };
    // Declares the operand's address; false if it can't be done here (an
    // address known to be odd, for a word or long access).
    bool prepare(Operand &o, const char *name) {
        if (!o.ea.is_mem()) return true;
        if (o.ea.is_static()) {
            if (o.ea.size >= 2 && (o.ea.value & 1)) return false;
            o.addr = hex(o.ea.value);
            return true;
        }
        o.addr = name;
        line(fmt("const u32 %s = %s;", name, address(o.ea).c_str()));
        if (o.ea.size >= 2) check_even(name);
        return true;
    }
    void update(const Operand &o) {
        if (o.ea.mode == 3) line(fmt("r.a[%u] += %uu;", o.ea.reg, o.ea.inc()));
        if (o.ea.mode == 4) line(fmt("r.a[%u] -= %uu;", o.ea.reg, o.ea.inc()));
    }
    std::string read(const Operand &o) const {
        const int size = o.ea.size;
        if (o.ea.is_dreg()) return size == 4 ? fmt("r.d[%u]", o.ea.reg) : fmt("(r.d[%u] & %s)", o.ea.reg, mask_of(size));
        if (o.ea.is_areg()) return size == 4 ? fmt("r.a[%u]", o.ea.reg) : fmt("(r.a[%u] & %s)", o.ea.reg, mask_of(size));
        if (o.ea.is_imm()) return hex(o.ea.value);
        return fmt("%s(c, %s)", rd_of(size), o.addr.c_str());
    }
    void write(const Operand &o, const std::string &v) {
        const int size = o.ea.size;
        if (o.ea.is_dreg()) {
            set_dreg(o.ea.reg, size, v);
        } else if (o.ea.is_areg()) {
            line(fmt("r.a[%u] = %s;", o.ea.reg, v.c_str()));
        } else {
            line(fmt("%s(c, %s, %s);", wr_of(size), o.addr.c_str(), v.c_str()));
        }
    }
    void set_dreg(unsigned n, int size, const std::string &v) {
        if (size == 4) line(fmt("r.d[%u] = %s;", n, v.c_str()));
        else if (size == 2) line(fmt("r.d[%u] = (r.d[%u] & 0xffff0000u) | (%s & 0xffffu);", n, n, v.c_str()));
        else line(fmt("r.d[%u] = (r.d[%u] & 0xffffff00u) | (%s & 0xffu);", n, n, v.c_str()));
    }
    Operand operand(unsigned mode, unsigned reg, int size, u32 &at) const { return {decode_ea(rom_, mode, reg, size, at), {}}; }

    bool translate();
    bool t_move();
    bool t_imm();
    bool t_bit(bool is_static);
    bool t_unary();
    bool t_addq_subq();
    bool t_scc();
    bool t_dbcc();
    bool t_bcc();
    bool t_ea_to_dn();
    bool t_dn_to_ea();
    bool t_addr();
    bool t_mul_div();
    bool t_control();
    bool t_movem();
    bool t_shift();
};

bool Emitter::translate() {
    const u16 op = d_.op;
    const unsigned n = op & 7, n2 = (op >> 9) & 7;
    body_ += "    {\n";
    bool ok = true;
    switch (d_.kind) {
    case Op::Move: ok = t_move(); break;
    case Op::Moveq: {
        const u32 v = sext8(op & 0xff);
        line(fmt("r.d[%u] = %s;", n2, hex(v).c_str()));
        line(fmt("r.n = %d; r.z = %d; r.v = 0; r.c = 0;", (v >> 31) & 1, v == 0));
        body_ += "    }\n";
        finish(4, "", false);
        return true;
    }
    case Op::Imm: ok = t_imm(); break;
    case Op::BitDynamic: ok = t_bit(false); break;
    case Op::BitStatic: ok = t_bit(true); break;
    case Op::Negx:
    case Op::Neg:
    case Op::Not:
    case Op::Clr:
    case Op::Tst: ok = t_unary(); break;
    case Op::AddqSubq: ok = t_addq_subq(); break;
    case Op::Scc: ok = t_scc(); break;
    case Op::Dbcc: ok = t_dbcc(); break;
    case Op::Bcc: ok = t_bcc(); break;
    case Op::OrEaDn:
    case Op::AndEaDn:
    case Op::SubEaDn:
    case Op::AddEaDn:
    case Op::CmpEaDn: ok = t_ea_to_dn(); break;
    case Op::OrDnEa:
    case Op::AndDnEa:
    case Op::SubDnEa:
    case Op::AddDnEa:
    case Op::EorDnEa: ok = t_dn_to_ea(); break;
    case Op::Adda:
    case Op::Suba:
    case Op::Cmpa: ok = t_addr(); break;
    case Op::Mulu:
    case Op::Muls:
    case Op::Divu:
    case Op::Divs: ok = t_mul_div(); break;
    case Op::Lea:
    case Op::Pea:
    case Op::Jmp:
    case Op::Jsr:
    case Op::Rts:
    case Op::Link:
    case Op::Unlk: ok = t_control(); break;
    case Op::MovemToMem:
    case Op::MovemToReg: ok = t_movem(); break;
    case Op::ShiftReg:
    case Op::ShiftMem: ok = t_shift(); break;
    case Op::Swap:
        line(fmt("r.d[%u] = (r.d[%u] >> 16) | (r.d[%u] << 16);", n, n, n));
        line(fmt("alu::logic(r, r.d[%u], 4);", n));
        body_ += "    }\n";
        finish(4, "", false);
        return true;
    case Op::Ext:
        if (op & 0x40) {
            line(fmt("r.d[%u] = sx16(r.d[%u]);", n, n));
            line(fmt("alu::logic(r, r.d[%u], 4);", n));
        } else {
            line(fmt("r.d[%u] = (r.d[%u] & 0xffff0000u) | (sx8(r.d[%u]) & 0xffffu);", n, n, n));
            line(fmt("alu::logic(r, r.d[%u], 2);", n));
        }
        body_ += "    }\n";
        finish(4, "", false);
        return true;
    case Op::Exg: {
        std::string x, y;
        switch ((op >> 3) & 0x1f) {
        case 0x08: x = fmt("r.d[%u]", n2), y = fmt("r.d[%u]", n); break;
        case 0x09: x = fmt("r.a[%u]", n2), y = fmt("r.a[%u]", n); break;
        default: x = fmt("r.d[%u]", n2), y = fmt("r.a[%u]", n); break;
        }
        line(fmt("const u32 t = %s; %s = %s; %s = t;", x.c_str(), x.c_str(), y.c_str(), y.c_str()));
        body_ += "    }\n";
        finish(6, "", false);
        return true;
    }
    case Op::Addx:
    case Op::Subx: {
        if (op & 8) return false;  // -(Ay),-(Ax): the interpreter's
        const int size = size_of(op);
        line(fmt("const u32 res = alu::%s(r, r.d[%u] & %s, r.d[%u] & %s, %d, true);", d_.kind == Op::Addx ? "add" : "sub",
                 n, mask_of(size), n2, mask_of(size), size));
        set_dreg(n2, size, "res");
        body_ += "    }\n";
        finish(size == 4 ? 8 : 4, "", false);
        return true;
    }
    case Op::Cmpm: {
        const int size = size_of(op);
        const unsigned inc_y = (n == 7 && size == 1) ? 2 : size, inc_x = (n2 == 7 && size == 1) ? 2 : size;
        if (size >= 2) line(fmt("if ((r.a[%u] | r.a[%u]) & 1) %s", n, n2, fallback().c_str()));
        line(fmt("const u32 s = %s(c, r.a[%u]);", rd_of(size), n));
        line(fmt("r.a[%u] += %uu;", n, inc_y));
        line(fmt("const u32 d = %s(c, r.a[%u]);", rd_of(size), n2));
        line(fmt("r.a[%u] += %uu;", n2, inc_x));
        line(fmt("alu::cmp(r, s, d, %d);", size));
        body_ += "    }\n";
        finish(size == 4 ? 20 : 12, "", true);
        return true;
    }
    case Op::Nop:
        body_ += "    }\n";
        finish(4, "", false);
        return true;
    default: return false;
    }
    return ok;
}

// MOVE, MOVEA.
bool Emitter::t_move() {
    const u16 op = d_.op;
    const unsigned line_ = op >> 12;
    const int size = line_ == 1 ? 1 : line_ == 3 ? 2 : 4;
    u32 at = d_.pc + 2;
    Operand src = operand((op >> 3) & 7, op & 7, size, at);
    const unsigned dmode = (op >> 6) & 7, dreg = (op >> 9) & 7;
    if (!prepare(src, "sa")) return false;
    if (dmode == 1) {
        emit_checks();
        update(src);
        line(fmt("const u32 v = %s;", read(src).c_str()));
        line(fmt("r.a[%u] = %s;", dreg, size == 2 ? "sx16(v)" : "v"));
        body_ += "    }\n";
        finish(4 + ea_time(src.ea.mode, src.ea.reg, size), "", src.ea.is_mem());
        return true;
    }
    Operand dst = operand(dmode, dreg, size, at);
    // The destination's address comes after the source's register update:
    // when it uses that register, leave it to the interpreter.
    if ((src.ea.mode == 3 || src.ea.mode == 4) && (dst.ea.uses_a() & (1u << src.ea.reg))) return false;
    if (!prepare(dst, "da")) return false;
    emit_checks();
    update(src);
    line(fmt("const u32 v = %s;", read(src).c_str()));
    update(dst);
    line(fmt("alu::logic(r, v, %d);", size));
    write(dst, "v");
    body_ += "    }\n";
    finish(4 + ea_time(src.ea.mode, src.ea.reg, size) + ea_time(dmode, dreg, size) - (dmode == 4 ? 2 : 0), "",
           src.ea.is_mem() || dst.ea.is_mem());
    return true;
}

// ORI, ANDI, SUBI, ADDI, EORI, CMPI to an effective address.
bool Emitter::t_imm() {
    const u16 op = d_.op;
    const int size = size_of(op);
    const unsigned kind = (op >> 9) & 7;
    const u32 imm = size == 4 ? rom_.l(d_.pc + 2) : (rom_.w(d_.pc + 2) & m68k::alu::mask(size));
    u32 at = d_.pc + 2 + (size == 4 ? 4 : 2);
    Operand dst = operand((op >> 3) & 7, op & 7, size, at);
    if (!prepare(dst, "da")) return false;
    emit_checks();
    update(dst);
    line(fmt("const u32 d = %s;", read(dst).c_str()));
    const std::string i = hex(imm);
    switch (kind) {
    case 0: line(fmt("const u32 res = d | %s; alu::logic(r, res, %d);", i.c_str(), size)); break;
    case 1: line(fmt("const u32 res = d & %s; alu::logic(r, res, %d);", i.c_str(), size)); break;
    case 2: line(fmt("const u32 res = alu::sub(r, %s, d, %d, false);", i.c_str(), size)); break;
    case 3: line(fmt("const u32 res = alu::add(r, %s, d, %d, false);", i.c_str(), size)); break;
    case 5: line(fmt("const u32 res = d ^ %s; alu::logic(r, res, %d);", i.c_str(), size)); break;
    default: line(fmt("alu::cmp(r, %s, d, %d);", i.c_str(), size)); break;
    }
    const bool reg = dst.ea.is_dreg(), l = size == 4;
    int cycles = ea_time(dst.ea.mode, dst.ea.reg, size);
    if (kind == 6) {
        cycles += reg ? (l ? 14 : 8) : (l ? 12 : 8);
    } else {
        write(dst, "res");
        cycles += reg ? (l ? 16 : 8) : (l ? 20 : 12);
    }
    body_ += "    }\n";
    finish(cycles, "", dst.ea.is_mem());
    return true;
}

// BTST, BCHG, BCLR, BSET: bit number in a register or immediate.
bool Emitter::t_bit(bool is_static) {
    const u16 op = d_.op;
    const unsigned kind = (op >> 6) & 3;
    const unsigned mode = (op >> 3) & 7, reg = op & 7;
    u32 at = d_.pc + 2;
    const u32 bitn = is_static ? (rom_.w(d_.pc + 2) & 0xff) : 0;
    if (is_static) at += 2;
    const int s = is_static ? 4 : 0;
    if (mode == 0) {
        if (is_static) line(fmt("const u32 m = %s;", hex(1u << (bitn & 31)).c_str()));
        else line(fmt("const u32 b = r.d[%u] & 31; const u32 m = 1u << b;", (op >> 9) & 7));
        line(fmt("r.z = (r.d[%u] & m) == 0;", reg));
        if (kind == 1) line(fmt("r.d[%u] ^= m;", reg));
        if (kind == 2) line(fmt("r.d[%u] &= ~m;", reg));
        if (kind == 3) line(fmt("r.d[%u] |= m;", reg));
        if (kind == 0) {
            body_ += "    }\n";
            finish(6 + s, "", false);
            return true;
        }
        const int lo = kind == 2 ? 8 : 6;
        if (is_static) {
            add_cycles(((bitn & 31) < 16 ? lo : lo + 2) + s, "");
        } else {
            line(fmt("c.now += b < 16 ? %d : %d;", lo, lo + 2));
        }
        body_ += "    }\n";
        line(fmt("if (spent(c)) { r.pc = %s; return; }", hex(d_.next).c_str()));
        go(d_.next);
        return true;
    }
    Operand o = operand(mode, reg, 1, at);
    if (is_static) line(fmt("const u32 m = %s;", hex(1u << (bitn & 7)).c_str()));
    else line(fmt("const u32 m = 1u << (r.d[%u] & 7);", (op >> 9) & 7));
    if (!prepare(o, "ea")) return false;
    update(o);
    line(fmt("u32 v = %s;", read(o).c_str()));
    line("r.z = (v & m) == 0;");
    const int time = ea_time(mode, reg, 1);
    if (kind == 0) {
        body_ += "    }\n";
        finish(time + (is_static ? 8 : (o.ea.is_imm() ? 6 : 4)), "", o.ea.is_mem());
        return true;
    }
    line(kind == 1 ? "v ^= m;" : kind == 2 ? "v &= ~m;" : "v |= m;");
    write(o, "v");
    body_ += "    }\n";
    finish(time + (is_static ? 12 : 8), "", true);
    return true;
}

// NEGX, NEG, NOT, CLR, TST.
bool Emitter::t_unary() {
    const u16 op = d_.op;
    const int size = size_of(op);
    const unsigned mode = (op >> 3) & 7;
    u32 at = d_.pc + 2;
    Operand o = operand(mode, op & 7, size, at);
    if (!prepare(o, "ea")) return false;
    emit_checks();
    update(o);
    const bool l = size == 4;
    const int rmw = mode == 0 ? (l ? 6 : 4) : (l ? 12 : 8);
    const int time = ea_time(mode, op & 7, size);
    switch (d_.kind) {
    case Op::Tst:
        line(fmt("alu::logic(r, %s, %d);", read(o).c_str(), size));
        body_ += "    }\n";
        finish(time + 4, "", o.ea.is_mem());
        return true;
    case Op::Clr:
        if (o.ea.is_mem()) line(fmt("(void)%s;", read(o).c_str()));
        line("r.n = 0; r.z = 1; r.v = 0; r.c = 0;");
        write(o, "0u");
        break;
    case Op::Not:
        line(fmt("const u32 res = ~%s & %s;", read(o).c_str(), mask_of(size)));
        line(fmt("alu::logic(r, res, %d);", size));
        write(o, "res");
        break;
    default:
        line(fmt("const u32 d = %s;", read(o).c_str()));
        line(fmt("const u32 res = alu::sub(r, d, 0, %d, %s);", size, d_.kind == Op::Negx ? "true" : "false"));
        write(o, "res");
        break;
    }
    body_ += "    }\n";
    finish(time + rmw, "", o.ea.is_mem());
    return true;
}

bool Emitter::t_addq_subq() {
    const u16 op = d_.op;
    const int size = size_of(op);
    u32 data = (op >> 9) & 7;
    if (!data) data = 8;
    const bool sub = op & 0x100;
    const unsigned mode = (op >> 3) & 7, reg = op & 7;
    if (mode == 1) {
        line(fmt("r.a[%u] %s= %uu;", reg, sub ? "-" : "+", data));
        body_ += "    }\n";
        finish(size == 4 ? 6 : 8, "", false);
        return true;
    }
    u32 at = d_.pc + 2;
    Operand o = operand(mode, reg, size, at);
    if (!prepare(o, "ea")) return false;
    emit_checks();
    update(o);
    line(fmt("const u32 d = %s;", read(o).c_str()));
    line(fmt("const u32 res = alu::%s(r, %uu, d, %d, false);", sub ? "sub" : "add", data, size));
    write(o, "res");
    body_ += "    }\n";
    const bool l = size == 4;
    finish(ea_time(mode, reg, size) + (mode == 0 ? (l ? 8 : 4) : (l ? 12 : 8)), "", o.ea.is_mem());
    return true;
}

bool Emitter::t_scc() {
    const u16 op = d_.op;
    const unsigned mode = (op >> 3) & 7, reg = op & 7;
    line(fmt("const bool t = alu::cond(r, %u);", (op >> 8) & 15));
    if (mode == 0) {
        line(fmt("r.d[%u] = (r.d[%u] & 0xffffff00u) | (t ? 0xffu : 0u);", reg, reg));
        line("c.now += t ? 6 : 4;");
        body_ += "    }\n";
        line(fmt("if (spent(c)) { r.pc = %s; return; }", hex(d_.next).c_str()));
        go(d_.next);
        return true;
    }
    u32 at = d_.pc + 2;
    Operand o = operand(mode, reg, 1, at);
    if (!prepare(o, "ea")) return false;
    update(o);
    line(fmt("(void)%s;", read(o).c_str()));
    write(o, "(t ? 0xffu : 0u)");
    body_ += "    }\n";
    finish(ea_time(mode, reg, 1) + 8, "", true);
    return true;
}

bool Emitter::t_dbcc() {
    const u16 op = d_.op;
    const unsigned cc = (op >> 8) & 15, n = op & 7;
    const u32 target = d_.pc + 2 + sext16(rom_.w(d_.pc + 2));
    if (target & 1) return false;
    if (cc == 0) {  // DBT: never loops
        body_ += "    }\n";
        finish(12, "", false);
        return true;
    }
    if (cc != 1) line(fmt("if (!alu::cond(r, %u)) {", cc));
    const char *in = cc != 1 ? "    " : "";
    line(fmt("%sconst u16 count = static_cast<u16>(r.d[%u] - 1);", in, n));
    line(fmt("%sr.d[%u] = (r.d[%u] & 0xffff0000u) | count;", in, n, n));
    line(fmt("%sif (count != 0xffff) {", in));
    branch(target, 10, false, cc != 1 ? "        " : "    ");
    line(fmt("%s}", in));
    line(fmt("%sc.now += 14;", in));
    if (cc != 1) {
        line("} else {");
        line("    c.now += 12;");
        line("}");
    }
    body_ += "    }\n";
    line(fmt("if (spent(c)) { r.pc = %s; return; }", hex(d_.next).c_str()));
    go(d_.next);
    return true;
}

bool Emitter::t_bcc() {
    const u16 op = d_.op;
    const bool word = (op & 0xff) == 0;
    const u32 disp = word ? sext16(rom_.w(d_.pc + 2)) : sext8(op & 0xff);
    const u32 target = d_.pc + 2 + disp;
    const unsigned cc = (op >> 8) & 15;
    if (target & 1) return false;
    if (cc == 1) {  // BSR
        line(fmt("if (r.a[7] & 1) %s", fallback().c_str()));
        line("r.a[7] -= 4;");
        line(fmt("wr32(c, r.a[7], %s);", hex(d_.next).c_str()));
        body_ += "    }\n";
        branch(target, 18, true);
        return true;
    }
    body_ += "    }\n";
    if (cc == 0) {
        branch(target, 10, false);
        return true;
    }
    line(fmt("if (alu::cond(r, %u)) {", cc));
    branch(target, 10, false, "        ");
    line("}");
    finish(word ? 12 : 8, "", false);
    return true;
}

// OR, AND, SUB, ADD, CMP <ea>,Dn.
bool Emitter::t_ea_to_dn() {
    const u16 op = d_.op;
    const int size = size_of(op);
    const unsigned mode = (op >> 3) & 7, reg = op & 7, dn = (op >> 9) & 7;
    u32 at = d_.pc + 2;
    Operand src = operand(mode, reg, size, at);
    if (!prepare(src, "sa")) return false;
    emit_checks();
    update(src);
    line(fmt("const u32 s = %s;", read(src).c_str()));
    line(fmt("const u32 d = r.d[%u] & %s;", dn, mask_of(size)));
    bool store = true;
    switch (d_.kind) {
    case Op::OrEaDn: line(fmt("const u32 res = d | s; alu::logic(r, res, %d);", size)); break;
    case Op::AndEaDn: line(fmt("const u32 res = d & s; alu::logic(r, res, %d);", size)); break;
    case Op::SubEaDn: line(fmt("const u32 res = alu::sub(r, s, d, %d, false);", size)); break;
    case Op::AddEaDn: line(fmt("const u32 res = alu::add(r, s, d, %d, false);", size)); break;
    default:
        line(fmt("alu::cmp(r, s, d, %d);", size));
        store = false;
        break;
    }
    if (store) set_dreg(dn, size, "res");
    body_ += "    }\n";
    int cycles = ea_time(mode, reg, size);
    if (size == 4) cycles += (store && reg_or_imm(mode, reg)) ? 8 : 6;
    else cycles += 4;
    finish(cycles, "", src.ea.is_mem());
    return true;
}

// OR, AND, SUB, ADD, EOR Dn,<ea>.
bool Emitter::t_dn_to_ea() {
    const u16 op = d_.op;
    const int size = size_of(op);
    const unsigned mode = (op >> 3) & 7, reg = op & 7, dn = (op >> 9) & 7;
    u32 at = d_.pc + 2;
    Operand dst = operand(mode, reg, size, at);
    if (!prepare(dst, "da")) return false;
    emit_checks();
    update(dst);
    line(fmt("const u32 d = %s;", read(dst).c_str()));
    line(fmt("const u32 s = r.d[%u] & %s;", dn, mask_of(size)));
    switch (d_.kind) {
    case Op::OrDnEa: line(fmt("const u32 res = d | s; alu::logic(r, res, %d);", size)); break;
    case Op::AndDnEa: line(fmt("const u32 res = d & s; alu::logic(r, res, %d);", size)); break;
    case Op::EorDnEa: line(fmt("const u32 res = d ^ s; alu::logic(r, res, %d);", size)); break;
    case Op::SubDnEa: line(fmt("const u32 res = alu::sub(r, s, d, %d, false);", size)); break;
    default: line(fmt("const u32 res = alu::add(r, s, d, %d, false);", size)); break;
    }
    write(dst, "res");
    body_ += "    }\n";
    const bool l = size == 4;
    finish(ea_time(mode, reg, size) + (dst.ea.is_dreg() ? (l ? 8 : 4) : (l ? 12 : 8)), "", dst.ea.is_mem());
    return true;
}

// ADDA, SUBA, CMPA.
bool Emitter::t_addr() {
    const u16 op = d_.op;
    const int size = (op & 0x100) ? 4 : 2;
    const unsigned mode = (op >> 3) & 7, reg = op & 7, an = (op >> 9) & 7;
    u32 at = d_.pc + 2;
    Operand src = operand(mode, reg, size, at);
    if (!prepare(src, "sa")) return false;
    emit_checks();
    update(src);
    line(fmt("const u32 s = %s;", size == 2 ? ("sx16(" + read(src) + ")").c_str() : read(src).c_str()));
    int cycles = ea_time(mode, reg, size);
    if (d_.kind == Op::Cmpa) {
        line(fmt("alu::cmp(r, s, r.a[%u], 4);", an));
        cycles += 6;
    } else {
        line(fmt("r.a[%u] = r.a[%u] %s s;", an, an, d_.kind == Op::Adda ? "+" : "-"));
        cycles += size == 2 ? 8 : (reg_or_imm(mode, reg) ? 8 : 6);
    }
    body_ += "    }\n";
    finish(cycles, "", src.ea.is_mem());
    return true;
}

// MULU, MULS, DIVU, DIVS.
bool Emitter::t_mul_div() {
    const u16 op = d_.op;
    const unsigned mode = (op >> 3) & 7, reg = op & 7, dn = (op >> 9) & 7;
    u32 at = d_.pc + 2;
    Operand src = operand(mode, reg, 2, at);
    if (!prepare(src, "sa")) return false;
    emit_checks();
    update(src);
    line(fmt("const u32 s = %s;", read(src).c_str()));
    const int time = ea_time(mode, reg, 2);
    switch (d_.kind) {
    case Op::Mulu:
        line(fmt("r.d[%u] = (r.d[%u] & 0xffffu) * s;", dn, dn));
        line(fmt("alu::logic(r, r.d[%u], 4);", dn));
        add_cycles(38 + time, "2 * alu::popcount16(s)");
        body_ += "    }\n";
        tail(src.ea.is_mem());
        return true;
    case Op::Muls:
        line(fmt("r.d[%u] = static_cast<u32>(static_cast<s32>(static_cast<s16>(r.d[%u])) * "
                 "static_cast<s32>(static_cast<s16>(s)));",
                 dn, dn));
        line(fmt("alu::logic(r, r.d[%u], 4);", dn));
        add_cycles(38 + time, "2 * alu::popcount16((s << 1) ^ s)");
        body_ += "    }\n";
        tail(src.ea.is_mem());
        return true;
    default: break;
    }
    // Division by zero: the exception, as the interpreter takes it.
    line(fmt("if (%s == 0) {", d_.kind == Op::Divu ? "s" : "static_cast<s16>(s)"));
    line("    r.n = 0; r.z = 0; r.v = 0; r.c = 0;");
    line(fmt("    r.pc = %s;", hex(d_.next).c_str()));
    line(fmt("    c.exception(%s, 5, %s, %d, 38);", hex(op).c_str(), hex(d_.next).c_str(), time));
    line("    if (leave(c)) return;");
    line("    goto top;");
    line("}");
    if (d_.kind == Op::Divu) {
        line(fmt("const u32 dv = r.d[%u];", dn));
        line(fmt("c.now += %d + alu::divu_cycles(dv, static_cast<u16>(s));", time));
        line("const u32 q = dv / s;");
        line("if (q > 0xffff) {");
        line("    r.v = 1; r.c = 0;");
        line("} else {");
        line(fmt("    r.d[%u] = ((dv %% s) << 16) | q;", dn));
        line("    r.n = (q & 0x8000) != 0; r.z = q == 0; r.v = 0; r.c = 0;");
        line("}");
    } else {
        line("const s32 sv = static_cast<s16>(s);");
        line(fmt("const s32 dv = static_cast<s32>(r.d[%u]);", dn));
        line(fmt("c.now += %d + alu::divs_cycles(dv, static_cast<s16>(sv));", time));
        line("if (dv == static_cast<s32>(0x80000000u) && sv == -1) {");
        line("    r.v = 1; r.c = 0;");
        line("} else {");
        line("    const s32 q = dv / sv;");
        line("    if (q < -32768 || q > 32767) {");
        line("        r.v = 1; r.c = 0;");
        line("    } else {");
        line(fmt("        r.d[%u] = (static_cast<u32>(dv %% sv) << 16) | (static_cast<u32>(q) & 0xffff);", dn));
        line("        r.n = (q & 0x8000) != 0; r.z = (q & 0xffff) == 0; r.v = 0; r.c = 0;");
        line("    }");
        line("}");
    }
    body_ += "    }\n";
    line(fmt("if (%s(c)) { r.pc = %s; return; }", src.ea.is_mem() ? "due" : "spent", hex(d_.next).c_str()));
    go(d_.next);
    return true;
}

// LEA, PEA, JMP, JSR, RTS, LINK, UNLK.
bool Emitter::t_control() {
    const u16 op = d_.op;
    const unsigned mode = (op >> 3) & 7, reg = op & 7;
    u32 at = d_.pc + 2;
    switch (d_.kind) {
    case Op::Rts:
        line(fmt("if (r.a[7] & 1) %s", fallback().c_str()));
        line("r.pc = rd32(c, r.a[7]);");
        line("r.a[7] += 4;");
        line("if (r.pc & 1) {");
        line(fmt("    c.pc_address_error(%s, 16);", hex(op).c_str()));
        line("    if (leave(c)) return;");
        line("    goto top;");
        line("}");
        body_ += "    }\n";
        dispatch(16, true);
        return true;
    case Op::Link: {
        const u32 disp = sext16(rom_.w(d_.pc + 2));
        line(fmt("if (r.a[7] & 1) %s", fallback().c_str()));
        line("r.a[7] -= 4;");
        line(fmt("wr32(c, r.a[7], r.a[%u]);", reg));
        line(fmt("r.a[%u] = r.a[7];", reg));
        line(fmt("r.a[7] += %s;", hex(disp).c_str()));
        body_ += "    }\n";
        finish(16, "", true);
        return true;
    }
    case Op::Unlk:
        line(fmt("if (r.a[%u] & 1) %s", reg, fallback().c_str()));
        line(fmt("r.a[7] = r.a[%u];", reg));
        line("const u32 v = rd32(c, r.a[7]);");
        line("r.a[7] += 4;");
        line(fmt("r.a[%u] = v;", reg));
        body_ += "    }\n";
        finish(12, "", true);
        return true;
    default: break;
    }
    const Ea e = decode_ea(rom_, mode, reg, 4, at);
    const int ci = control_index(mode, reg);
    const std::string addr = address(e);
    switch (d_.kind) {
    case Op::Lea:
        line(fmt("r.a[%u] = %s;", (op >> 9) & 7, addr.c_str()));
        body_ += "    }\n";
        finish(kLeaTime[ci], "", false);
        return true;
    case Op::Pea:
        line(fmt("const u32 v = %s;", addr.c_str()));
        line(fmt("if (r.a[7] & 1) %s", fallback().c_str()));
        line("r.a[7] -= 4;");
        line("wr32(c, r.a[7], v);");
        body_ += "    }\n";
        finish(kPeaTime[ci], "", true);
        return true;
    case Op::Jmp:
        if (e.is_static()) {
            if (e.value & 1) return false;
            body_ += "    }\n";
            branch(e.value, kJmpTime[ci], false);
            return true;
        }
        line(fmt("const u32 t = %s;", addr.c_str()));
        line(fmt("if (t & 1) %s", fallback().c_str()));
        line("r.pc = t;");
        body_ += "    }\n";
        dispatch(kJmpTime[ci], false);
        return true;
    default:  // JSR
        if (e.is_static()) {
            if (e.value & 1) return false;
            line(fmt("if (r.a[7] & 1) %s", fallback().c_str()));
        } else {
            line(fmt("const u32 t = %s;", addr.c_str()));
            line(fmt("if ((t | r.a[7]) & 1) %s", fallback().c_str()));
        }
        line("r.a[7] -= 4;");
        line(fmt("wr32(c, r.a[7], %s);", hex(d_.next).c_str()));
        if (e.is_static()) {
            body_ += "    }\n";
            branch(e.value, kJsrTime[ci], true);
        } else {
            line("r.pc = t;");
            body_ += "    }\n";
            dispatch(kJsrTime[ci], true);
        }
        return true;
    }
}

bool Emitter::t_movem() {
    const u16 op = d_.op;
    const int size = (op & 0x40) ? 4 : 2;
    const u16 list = rom_.w(d_.pc + 2);
    const unsigned mode = (op >> 3) & 7, reg = op & 7;
    u32 at = d_.pc + 4;
    int n = 0;
    for (int i = 0; i < 16; ++i) n += (list >> i) & 1;
    const int per = size == 4 ? 8 : 4;
    auto name = [](unsigned i) { return i < 8 ? fmt("r.d[%u]", i) : fmt("r.a[%u]", i - 8); };
    if (d_.kind == Op::MovemToMem) {
        if (mode == 4) {
            line(fmt("u32 a = r.a[%u];", reg));
            if (list) line(fmt("if (a & 1) %s", fallback().c_str()));
            for (int i = 0; i < 16; ++i) {
                if (!(list & (1u << i))) continue;
                line(fmt("a -= %d; %s(c, a, %s);", size, wr_of(size), name(15 - i).c_str()));
            }
            line(fmt("r.a[%u] = a;", reg));
            body_ += "    }\n";
            finish(8 + n * per, "", n > 0);
            return true;
        }
        const Ea e = decode_ea(rom_, mode, reg, size, at);
        line(fmt("u32 a = %s;", address(e).c_str()));
        if (list) line(fmt("if (a & 1) %s", fallback().c_str()));
        for (int i = 0; i < 16; ++i) {
            if (!(list & (1u << i))) continue;
            line(fmt("%s(c, a, %s); a += %d;", wr_of(size), name(i).c_str(), size));
        }
        body_ += "    }\n";
        finish(kMovemToMemTime[control_index(mode, reg)] + n * per, "", n > 0);
        return true;
    }
    if (mode == 3) {
        line(fmt("u32 a = r.a[%u];", reg));
    } else {
        const Ea e = decode_ea(rom_, mode, reg, size, at);
        line(fmt("u32 a = %s;", address(e).c_str()));
    }
    line(fmt("if (a & 1) %s", fallback().c_str()));
    for (int i = 0; i < 16; ++i) {
        if (!(list & (1u << i))) continue;
        line(fmt("%s = %s; a += %d;", name(i).c_str(),
                 size == 2 ? fmt("sx16(rd16(c, a))").c_str() : fmt("rd32(c, a)").c_str(), size));
    }
    line("(void)rd16(c, a);");
    if (mode == 3) line(fmt("r.a[%u] = a;", reg));
    body_ += "    }\n";
    finish((mode == 3 ? 12 : kMovemToRegTime[control_index(mode, reg)]) + n * per, "", true);
    return true;
}

bool Emitter::t_shift() {
    const u16 op = d_.op;
    const bool left = op & 0x100;
    if (d_.kind == Op::ShiftReg) {
        const int size = size_of(op);
        const unsigned field = (op >> 9) & 7, reg = op & 7, type = (op >> 3) & 3;
        if (op & 0x20) {
            line(fmt("const unsigned n = r.d[%u] & 63;", field));
        } else {
            line(fmt("const unsigned n = %u;", field ? field : 8));
        }
        line(fmt("const u32 v = alu::shift(r, %u, %s, r.d[%u], n, %d);", type, left ? "true" : "false", reg, size));
        set_dreg(reg, size, "v");
        line(fmt("c.now += %d + 2 * static_cast<int>(n);", size == 4 ? 8 : 6));
        body_ += "    }\n";
        line(fmt("if (spent(c)) { r.pc = %s; return; }", hex(d_.next).c_str()));
        go(d_.next);
        return true;
    }
    const unsigned mode = (op >> 3) & 7, reg = op & 7;
    u32 at = d_.pc + 2;
    Operand o = operand(mode, reg, 2, at);
    if (!prepare(o, "ea")) return false;
    emit_checks();
    update(o);
    line(fmt("const u32 v = %s;", read(o).c_str()));
    write(o, fmt("alu::shift(r, %u, %s, v, 1, 2)", (op >> 9) & 3, left ? "true" : "false"));
    body_ += "    }\n";
    finish(8 + ea_time(mode, reg, 2), "", true);
    return true;
}

std::string identifier(const std::string &s) {
    std::string out;
    for (char ch : s) out += (std::isalnum(static_cast<unsigned char>(ch)) ? static_cast<char>(std::tolower(ch)) : '_');
    return out.empty() ? "rom" : out;
}

bool write_file(const std::filesystem::path &path, const std::string &text, std::string &error) {
    // Unchanged files keep their time, so a build doesn't compile them again.
    {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            std::ostringstream old;
            old << in.rdbuf();
            if (old.str() == text) return true;
        }
    }
    std::ofstream out(path, std::ios::binary);
    out << text;
    if (!out) {
        error = "can't write " + path.string();
        return false;
    }
    return true;
}

const char *kHeader =
    "// Generated by tadrecomp-gen from a user's own ROM: build it and use it\n"
    "// locally, never distribute it. Each instruction does what the 68000\n"
    "// interpreter does (cpu/m68k/m68k_native.h).\n";

}  // namespace

int m68k_length(u16 opcode) { return 2 + 2 * ext_words(opcode, m68k::classify(opcode)); }

bool generate_m68k(std::span<const u8> data, const M68kOptions &options, const std::filesystem::path &out,
                   M68kReport &report, std::string &error) {
    const Rom rom(data);
    std::vector<u32> work = options.entries;
    if (options.vectors && rom.has(0, 0x100)) {
        for (u32 v = 1; v < 64; ++v) work.push_back(rom.l(v * 4));
    }
    const std::map<u32, Insn> code = find_code(rom, work);
    std::vector<Insn> all;
    for (const auto &[pc, insn] : code) all.push_back(insn);
    if (all.empty()) {
        error = "no code found";
        return false;
    }

    const std::string id = identifier(options.name);
    const u32 crc = romset::crc32(data);
    const std::string ns = fmt("tadgen_%s_%08x", id.c_str(), crc);
    std::error_code ec;
    std::filesystem::create_directories(out, ec);

    // Functions of up to `chunk` instructions, in address order.
    std::vector<std::pair<size_t, size_t>> chunks;
    for (size_t i = 0; i < all.size(); i += options.chunk)
        chunks.emplace_back(i, std::min(all.size(), i + static_cast<size_t>(options.chunk)));
    const size_t files = options.files > 0 ? static_cast<size_t>(options.files) : (chunks.size() + 7) / 8;
    std::vector<std::string> texts(files);
    for (std::string &t : texts)
        t = std::string(kHeader) + "#include \"cpu/m68k/m68k_native.h\"\n\nusing namespace tad;\nusing namespace tad::m68k;\n"
            "using namespace tad::m68k::native;\n\nnamespace " + ns + " {\n";
    report = {};
    report.instructions = static_cast<u32>(all.size());
    for (size_t k = 0; k < chunks.size(); ++k) {
        const auto [first, last] = chunks[k];
        std::set<u32> here;
        for (size_t i = first; i < last; ++i) here.insert(all[i].pc);
        Emitter em(rom, here);
        for (size_t i = first; i < last; ++i) {
            const bool more = i + 1 < last;
            em.instruction(all[i], more, more ? all[i + 1].pc : 0);
        }
        std::string fn = fmt("\nvoid chunk_%zu(Native &c) {\n    Registers &r = c.r;\ntop:\n    switch (r.pc) {\n", k);
        for (size_t i = first; i < last; ++i) fn += fmt("    case 0x%xu: goto L%06x;\n", all[i].pc, all[i].pc);
        fn += "    default: return;\n    }\n" + em.code + "}\n";
        texts[k * files / chunks.size()] += fn;
        report.native += em.native;
    }
    report.chunks = static_cast<u32>(chunks.size());
    for (size_t f = 0; f < files; ++f) {
        texts[f] += "\n}  // namespace " + ns + "\n";
        const std::filesystem::path p = out / fmt("%s_m68k_%02zu.cpp", id.c_str(), f);
        if (!write_file(p, texts[f], error)) return false;
        report.files.push_back(p);
    }

    // The table: each function and where it starts.
    std::string t = std::string(kHeader) + "#include \"cpu/m68k/m68k_native.h\"\n\nnamespace " + ns + " {\n\n";
    for (size_t k = 0; k < chunks.size(); ++k) t += fmt("void chunk_%zu(tad::m68k::Native &c);\n", k);
    for (size_t k = 0; k < chunks.size(); ++k) {
        t += fmt("\nconst tad::u32 kPcs%zu[] = {", k);
        for (size_t i = chunks[k].first; i < chunks[k].second; ++i)
            t += fmt("%s0x%x,", (i - chunks[k].first) % 12 == 0 ? "\n    " : " ", all[i].pc);
        t += "\n};\n";
    }
    t += "\nconst tad::m68k::NativeChunk kChunks[] = {\n";
    for (size_t k = 0; k < chunks.size(); ++k)
        t += fmt("    {chunk_%zu, kPcs%zu, %zu},\n", k, k, chunks[k].second - chunks[k].first);
    t += "};\n\n";
    t += fmt("const tad::m68k::Program kProgram = {\"%s\", 0x%xu, 0x%08xu, kChunks, %zu, %u};\n", options.name.c_str(),
             rom.size(), crc, chunks.size(), report.instructions);
    t += "[[maybe_unused]] const bool kRegistered = tad::m68k::register_program(&kProgram);\n";
    t += "\n}  // namespace " + ns + "\n";
    const std::filesystem::path p = out / fmt("%s_m68k.cpp", id.c_str());
    if (!write_file(p, t, error)) return false;
    report.files.push_back(p);
    return true;
}

bool read_addresses(const std::filesystem::path &path, std::vector<u32> &out, std::string &error) {
    std::ifstream in(path);
    if (!in) {
        error = "can't read " + path.string();
        return false;
    }
    std::string s;
    while (std::getline(in, s)) {
        const size_t hash = s.find('#');
        if (hash != std::string::npos) s.resize(hash);
        const size_t b = s.find_first_not_of(" \t\r");
        if (b == std::string::npos) continue;
        out.push_back(static_cast<u32>(std::stoul(s.substr(b), nullptr, 16)));
    }
    return true;
}

bool write_addresses(const std::filesystem::path &path, const std::vector<u32> &addresses, std::string &error) {
    std::string text = "# 68000 instruction addresses (tadrecomp --cover), for tadrecomp-gen\n";
    for (u32 a : addresses) text += fmt("%06x\n", a);
    std::ofstream out(path, std::ios::binary);
    out << text;
    if (!out) {
        error = "can't write " + path.string();
        return false;
    }
    return true;
}

}  // namespace tad::recomp
