// SPDX-License-Identifier: GPL-3.0-or-later
// Zilog Z80 interpreter (NMOS part).
//
// Covers every documented and undocumented opcode, the undocumented X/Y flags
// (bits 3 and 5), MEMPTR (WZ), the Q register used by SCF/CCF, the block
// instruction flag behaviour when an instruction repeats, and IM 0/1/2 + NMI.
//
// T-state bookkeeping: fetch_m1() adds the 4 T-states of every M1 cycle
// (opcode and prefix fetches); each instruction then adds the remainder of its
// documented length.
#include "cpu/z80/z80.h"

namespace tad::z80 {

namespace {

constexpr u8 CF = 0x01, NF = 0x02, PF = 0x04, XF = 0x08, HF = 0x10, YF = 0x20, ZF = 0x40, SF = 0x80;

struct FlagTables {
    u8 sz53[256]{};   // S, Z, Y and X as they follow from a result byte
    u8 sz53p[256]{};  // the same plus P/V set for even parity
    constexpr FlagTables() {
        for (int i = 0; i < 256; ++i) {
            u8 f = static_cast<u8>(i & (SF | YF | XF));
            if (i == 0) f |= ZF;
            int bits = 0;
            for (int b = 0; b < 8; ++b) bits += (i >> b) & 1;
            sz53[i] = f;
            sz53p[i] = static_cast<u8>(f | ((bits & 1) ? 0 : PF));
        }
    }
};
constexpr FlagTables kFlags;

constexpr u8 parity(unsigned v) { return kFlags.sz53p[v & 0xff] & PF; }

}  // namespace

struct Exec {
    Cpu &cpu;
    Registers &r;
    Bus &bus;
    int t = 0;
    int idx = 0;  // active index prefix: 0 = HL, 1 = IX (DD), 2 = IY (FD)

    explicit Exec(Cpu &c) : cpu(c), r(c.r_), bus(c.bus_) {}

    // ---- register access --------------------------------------------------
    static u16 pair(u8 hi, u8 lo) { return static_cast<u16>((hi << 8) | lo); }
    u16 af() const { return pair(r.a, r.f); }
    u16 bc() const { return pair(r.b, r.c); }
    u16 de() const { return pair(r.d, r.e); }
    u16 hl() const { return pair(r.h, r.l); }
    void set_af(u16 v) { r.a = static_cast<u8>(v >> 8); r.f = static_cast<u8>(v); }
    void set_bc(u16 v) { r.b = static_cast<u8>(v >> 8); r.c = static_cast<u8>(v); }
    void set_de(u16 v) { r.d = static_cast<u8>(v >> 8); r.e = static_cast<u8>(v); }
    void set_hl(u16 v) { r.h = static_cast<u8>(v >> 8); r.l = static_cast<u8>(v); }

    // HL, or IX/IY under a DD/FD prefix.
    u16 hlx() const { return idx == 0 ? hl() : idx == 1 ? r.ix : r.iy; }
    void set_hlx(u16 v) {
        if (idx == 0) set_hl(v);
        else if (idx == 1) r.ix = v;
        else r.iy = v;
    }

    // rp table: BC, DE, HL/IX/IY, SP
    u16 rp(int p) const {
        switch (p) {
        case 0: return bc();
        case 1: return de();
        case 2: return hlx();
        default: return r.sp;
        }
    }
    void set_rp(int p, u16 v) {
        switch (p) {
        case 0: set_bc(v); break;
        case 1: set_de(v); break;
        case 2: set_hlx(v); break;
        default: r.sp = v; break;
        }
    }
    // rp2 table: BC, DE, HL/IX/IY, AF
    u16 rp2(int p) const { return p == 3 ? af() : rp(p); }
    void set_rp2(int p, u16 v) {
        if (p == 3) set_af(v);
        else set_rp(p, v);
    }

    // 8-bit registers by encoding (B C D E H L - A), H/L without IXH/IXL substitution.
    u8 get8_plain(int i) const {
        switch (i) {
        case 0: return r.b;
        case 1: return r.c;
        case 2: return r.d;
        case 3: return r.e;
        case 4: return r.h;
        case 5: return r.l;
        default: return r.a;
        }
    }
    void set8_plain(int i, u8 v) {
        switch (i) {
        case 0: r.b = v; break;
        case 1: r.c = v; break;
        case 2: r.d = v; break;
        case 3: r.e = v; break;
        case 4: r.h = v; break;
        case 5: r.l = v; break;
        default: r.a = v; break;
        }
    }
    // Same, but H/L become IXH/IXL (IYH/IYL) under a prefix.
    u8 get8(int i) const {
        if (idx != 0 && (i == 4 || i == 5)) {
            u16 x = idx == 1 ? r.ix : r.iy;
            return static_cast<u8>(i == 4 ? x >> 8 : x);
        }
        return get8_plain(i);
    }
    void set8(int i, u8 v) {
        if (idx != 0 && (i == 4 || i == 5)) {
            u16 &x = idx == 1 ? r.ix : r.iy;
            x = i == 4 ? static_cast<u16>((x & 0x00ff) | (v << 8)) : static_cast<u16>((x & 0xff00) | v);
            return;
        }
        set8_plain(i, v);
    }

    // Flags written by an ALU-type operation; also records them in Q.
    void setf(u8 f) {
        r.f = f;
        r.q = f;
    }

    // ---- bus --------------------------------------------------------------
    void inc_r() { r.r = static_cast<u8>((r.r & 0x80) | ((r.r + 1) & 0x7f)); }
    u8 fetch_m1() {
        inc_r();
        t += 4;
        return bus.fetch_opcode(r.pc++);
    }
    u8 rd(u16 a) { return bus.read(a); }
    void wr(u16 a, u8 v) { bus.write(a, v); }
    u8 imm8() { return bus.read(r.pc++); }
    u16 imm16() {
        u8 lo = imm8();
        u8 hi = imm8();
        return pair(hi, lo);
    }
    u16 rd16(u16 a) {
        u8 lo = rd(a);
        u8 hi = rd(static_cast<u16>(a + 1));
        return pair(hi, lo);
    }
    void wr16(u16 a, u16 v) {
        wr(a, static_cast<u8>(v));
        wr(static_cast<u16>(a + 1), static_cast<u8>(v >> 8));
    }
    void push(u16 v) {
        wr(--r.sp, static_cast<u8>(v >> 8));
        wr(--r.sp, static_cast<u8>(v));
    }
    u16 pop() {
        u8 lo = rd(r.sp++);
        u8 hi = rd(r.sp++);
        return pair(hi, lo);
    }

    // Address of the (HL) operand, or (IX+d)/(IY+d) under a prefix (reads d,
    // sets WZ, and accounts for the 8 T-states of the address calculation).
    u16 ea() {
        if (idx == 0) return hl();
        auto d = static_cast<s8>(imm8());
        auto a = static_cast<u16>(hlx() + d);
        r.wz = a;
        t += 8;
        return a;
    }

    bool cond(int c) const {
        switch (c) {
        case 0: return !(r.f & ZF);
        case 1: return r.f & ZF;
        case 2: return !(r.f & CF);
        case 3: return r.f & CF;
        case 4: return !(r.f & PF);
        case 5: return r.f & PF;
        case 6: return !(r.f & SF);
        default: return r.f & SF;
        }
    }

    // ---- ALU --------------------------------------------------------------
    void add8(u8 v, int carry) {
        auto res = static_cast<unsigned>(r.a + v + carry);
        u8 f = kFlags.sz53[res & 0xff];
        f |= (r.a ^ v ^ res) & HF;
        if ((r.a ^ ~v) & (r.a ^ res) & 0x80) f |= PF;
        if (res > 0xff) f |= CF;
        r.a = static_cast<u8>(res);
        setf(f);
    }
    u8 sub8_flags(u8 v, int carry, u8 &f) const {
        unsigned res = static_cast<unsigned>(r.a - v - carry);
        f = static_cast<u8>(kFlags.sz53[res & 0xff] | NF);
        f |= (r.a ^ v ^ res) & HF;
        if ((r.a ^ v) & (r.a ^ res) & 0x80) f |= PF;
        if (res & 0x100) f |= CF;
        return static_cast<u8>(res);
    }
    void alu(int op, u8 v) {
        switch (op) {
        case 0: add8(v, 0); break;
        case 1: add8(v, r.f & CF); break;
        case 2: {
            u8 f;
            r.a = sub8_flags(v, 0, f);
            setf(f);
            break;
        }
        case 3: {
            u8 f;
            r.a = sub8_flags(v, r.f & CF, f);
            setf(f);
            break;
        }
        case 4:
            r.a &= v;
            setf(kFlags.sz53p[r.a] | HF);
            break;
        case 5:
            r.a ^= v;
            setf(kFlags.sz53p[r.a]);
            break;
        case 6:
            r.a |= v;
            setf(kFlags.sz53p[r.a]);
            break;
        default: {
            u8 f;
            sub8_flags(v, 0, f);
            // CP takes X/Y from the operand, not the result.
            setf(static_cast<u8>((f & ~(XF | YF)) | (v & (XF | YF))));
            break;
        }
        }
    }
    u8 inc8(u8 v) {
        auto res = static_cast<u8>(v + 1);
        u8 f = static_cast<u8>((r.f & CF) | kFlags.sz53[res]);
        if ((res & 0x0f) == 0) f |= HF;
        if (res == 0x80) f |= PF;
        setf(f);
        return res;
    }
    u8 dec8(u8 v) {
        auto res = static_cast<u8>(v - 1);
        u8 f = static_cast<u8>((r.f & CF) | kFlags.sz53[res] | NF);
        if ((v & 0x0f) == 0) f |= HF;
        if (res == 0x7f) f |= PF;
        setf(f);
        return res;
    }
    void add16(u16 v) {
        u16 a = hlx();
        unsigned res = a + v;
        u8 f = r.f & (SF | ZF | PF);
        f |= (res >> 8) & (XF | YF);
        f |= ((a ^ v ^ res) >> 8) & HF;
        if (res > 0xffff) f |= CF;
        r.wz = static_cast<u16>(a + 1);
        set_hlx(static_cast<u16>(res));
        setf(f);
    }
    void adc16(u16 v) {
        u16 a = hl();
        unsigned res = a + v + (r.f & CF);
        u8 f = (res >> 8) & (SF | XF | YF);
        if ((res & 0xffff) == 0) f |= ZF;
        f |= ((a ^ v ^ res) >> 8) & HF;
        if ((a ^ ~v) & (a ^ res) & 0x8000) f |= PF;
        if (res > 0xffff) f |= CF;
        r.wz = static_cast<u16>(a + 1);
        set_hl(static_cast<u16>(res));
        setf(f);
    }
    void sbc16(u16 v) {
        u16 a = hl();
        auto res = static_cast<unsigned>(a - v - (r.f & CF));
        u8 f = static_cast<u8>(((res >> 8) & (SF | XF | YF)) | NF);
        if ((res & 0xffff) == 0) f |= ZF;
        f |= ((a ^ v ^ res) >> 8) & HF;
        if ((a ^ v) & (a ^ res) & 0x8000) f |= PF;
        if (res & 0x10000) f |= CF;
        r.wz = static_cast<u16>(a + 1);
        set_hl(static_cast<u16>(res));
        setf(f);
    }
    // CB-page rotate/shift group (RLC RRC RL RR SLA SRA SLL SRL).
    u8 rot(int op, u8 v) {
        u8 c;
        u8 res;
        switch (op) {
        case 0: c = v >> 7; res = static_cast<u8>((v << 1) | c); break;
        case 1: c = v & 1; res = static_cast<u8>((v >> 1) | (c << 7)); break;
        case 2: c = v >> 7; res = static_cast<u8>((v << 1) | (r.f & CF)); break;
        case 3: c = v & 1; res = static_cast<u8>((v >> 1) | ((r.f & CF) << 7)); break;
        case 4: c = v >> 7; res = static_cast<u8>(v << 1); break;
        case 5: c = v & 1; res = static_cast<u8>((v >> 1) | (v & 0x80)); break;
        case 6: c = v >> 7; res = static_cast<u8>((v << 1) | 1); break;
        default: c = v & 1; res = static_cast<u8>(v >> 1); break;
        }
        setf(kFlags.sz53p[res] | c);
        return res;
    }
    // BIT n: X/Y come from `xy` (the register, or WZ's high byte for memory operands).
    void bit(int n, u8 v, u8 xy) {
        u8 b = v & (1u << n);
        u8 f = static_cast<u8>((r.f & CF) | HF | (xy & (XF | YF)));
        if (!b) f |= ZF | PF;
        if (b & 0x80) f |= SF;
        setf(f);
    }
    void daa() {
        u8 a = r.a;
        u8 corr = 0;
        u8 f = r.f & NF;
        if ((r.f & HF) || (a & 0x0f) > 9) corr |= 0x06;
        if ((r.f & CF) || a > 0x99) {
            corr |= 0x60;
            f |= CF;
        }
        u8 res;
        if (r.f & NF) {
            res = static_cast<u8>(a - corr);
            if ((r.f & HF) && (a & 0x0f) < 6) f |= HF;
        } else {
            res = static_cast<u8>(a + corr);
            if ((a & 0x0f) > 9) f |= HF;
        }
        r.a = res;
        setf(f | kFlags.sz53p[res]);
    }
    // SCF/CCF: X/Y = A | (F when the previous instruction did not write flags).
    u8 scf_ccf_xy(u8 prev_q) const { return static_cast<u8>(((prev_q ^ r.f) | r.a) & (XF | YF)); }

    // ---- control flow -----------------------------------------------------
    void jr(bool taken) {
        auto d = static_cast<s8>(imm8());
        t += 3;
        if (taken) {
            r.pc = static_cast<u16>(r.pc + d);
            r.wz = r.pc;
            t += 5;
        }
    }
    void call(bool taken) {
        u16 nn = imm16();
        r.wz = nn;
        t += 6;
        if (taken) {
            t += 7;
            push(r.pc);
            r.pc = nn;
        }
    }
    void ret() {
        r.pc = pop();
        r.wz = r.pc;
    }

    // Flags after a repeating block instruction rewinds PC: X/Y from PC's high byte.
    void block_repeat_xy() { r.f = static_cast<u8>((r.f & ~(XF | YF)) | ((r.pc >> 8) & (XF | YF))); }

    // ---- instructions -----------------------------------------------------
    void exec_main(u8 op, u8 prev_q);
    void exec_cb();
    void exec_index_cb();
    void exec_ed();
    void block_ld(int dir, bool repeat);
    void block_cp(int dir, bool repeat);
    void block_in(int dir, bool repeat);
    void block_out(int dir, bool repeat);
    void block_io_flags(u8 value, unsigned k, bool repeat);

    int interrupt();
    int nmi();
    int step();
};

void Exec::exec_main(u8 op, u8 prev_q) {
    while (op == 0xdd || op == 0xfd) {
        idx = op == 0xdd ? 1 : 2;
        prev_q = 0;  // a prefix counts as an instruction that wrote no flags
        op = fetch_m1();
    }
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;

    switch (x) {
    case 0:
        switch (z) {
        case 0:
            switch (y) {
            case 0: break;  // NOP
            case 1: {       // EX AF,AF'
                u16 tmp = af();
                set_af(r.af2);
                r.af2 = tmp;
                break;
            }
            case 2: {  // DJNZ d
                t += 1;
                --r.b;
                jr(r.b != 0);
                break;
            }
            case 3: jr(true); break;
            default: jr(cond(y - 4)); break;
            }
            break;
        case 1:
            if (q == 0) {  // LD rp,nn
                set_rp(p, imm16());
                t += 6;
            } else {  // ADD HL,rp
                add16(rp(p));
                t += 7;
            }
            break;
        case 2:
            switch (y) {
            case 0:
            case 2: {  // LD (BC),A / LD (DE),A
                u16 a = y == 0 ? bc() : de();
                wr(a, r.a);
                r.wz = pair(r.a, static_cast<u8>(a + 1));
                t += 3;
                break;
            }
            case 1:
            case 3: {  // LD A,(BC) / LD A,(DE)
                u16 a = y == 1 ? bc() : de();
                r.a = rd(a);
                r.wz = static_cast<u16>(a + 1);
                t += 3;
                break;
            }
            case 4: {  // LD (nn),HL
                u16 a = imm16();
                wr16(a, hlx());
                r.wz = static_cast<u16>(a + 1);
                t += 12;
                break;
            }
            case 5: {  // LD HL,(nn)
                u16 a = imm16();
                set_hlx(rd16(a));
                r.wz = static_cast<u16>(a + 1);
                t += 12;
                break;
            }
            case 6: {  // LD (nn),A
                u16 a = imm16();
                wr(a, r.a);
                r.wz = pair(r.a, static_cast<u8>(a + 1));
                t += 9;
                break;
            }
            default: {  // LD A,(nn)
                u16 a = imm16();
                r.a = rd(a);
                r.wz = static_cast<u16>(a + 1);
                t += 9;
                break;
            }
            }
            break;
        case 3:  // INC rp / DEC rp
            set_rp(p, static_cast<u16>(rp(p) + (q ? -1 : 1)));
            t += 2;
            break;
        case 4:
        case 5:
            if (y == 6) {
                u16 a = ea();
                u8 v = rd(a);
                wr(a, z == 4 ? inc8(v) : dec8(v));
                t += 7;
            } else {
                set8(y, z == 4 ? inc8(get8(y)) : dec8(get8(y)));
            }
            break;
        case 6:
            if (y == 6) {  // LD (HL),n / LD (IX+d),n
                u16 a = hl();
                if (idx != 0) {
                    auto d = static_cast<s8>(imm8());
                    a = static_cast<u16>(hlx() + d);
                    r.wz = a;
                    t += 5;
                }
                wr(a, imm8());
                t += 6;
            } else {
                set8(y, imm8());
                t += 3;
            }
            break;
        default:
            switch (y) {
            case 0: {  // RLCA
                u8 c = r.a >> 7;
                r.a = static_cast<u8>((r.a << 1) | c);
                setf(static_cast<u8>((r.f & (SF | ZF | PF)) | (r.a & (XF | YF)) | c));
                break;
            }
            case 1: {  // RRCA
                u8 c = r.a & 1;
                r.a = static_cast<u8>((r.a >> 1) | (c << 7));
                setf(static_cast<u8>((r.f & (SF | ZF | PF)) | (r.a & (XF | YF)) | c));
                break;
            }
            case 2: {  // RLA
                u8 c = r.a >> 7;
                r.a = static_cast<u8>((r.a << 1) | (r.f & CF));
                setf(static_cast<u8>((r.f & (SF | ZF | PF)) | (r.a & (XF | YF)) | c));
                break;
            }
            case 3: {  // RRA
                u8 c = r.a & 1;
                r.a = static_cast<u8>((r.a >> 1) | ((r.f & CF) << 7));
                setf(static_cast<u8>((r.f & (SF | ZF | PF)) | (r.a & (XF | YF)) | c));
                break;
            }
            case 4: daa(); break;
            case 5:  // CPL
                r.a = static_cast<u8>(~r.a);
                setf(static_cast<u8>((r.f & (SF | ZF | PF | CF)) | HF | NF | (r.a & (XF | YF))));
                break;
            case 6:  // SCF
                setf(static_cast<u8>((r.f & (SF | ZF | PF)) | CF | scf_ccf_xy(prev_q)));
                break;
            default: {  // CCF
                u8 f = static_cast<u8>((r.f & (SF | ZF | PF)) | scf_ccf_xy(prev_q));
                if (r.f & CF) f |= HF;
                else f |= CF;
                setf(f);
                break;
            }
            }
            break;
        }
        break;

    case 1:
        if (op == 0x76) {  // HALT: PC stays past the opcode; NOPs run until an interrupt
            r.halted = true;
        } else if (z == 6) {  // LD r,(HL)
            u16 a = ea();
            set8_plain(y, rd(a));
            t += 3;
        } else if (y == 6) {  // LD (HL),r
            u16 a = ea();
            wr(a, get8_plain(z));
            t += 3;
        } else {
            set8(y, get8(z));
        }
        break;

    case 2:
        if (z == 6) {
            u16 a = ea();
            alu(y, rd(a));
            t += 3;
        } else {
            alu(y, get8(z));
        }
        break;

    default:
        switch (z) {
        case 0:  // RET cc
            t += 1;
            if (cond(y)) {
                ret();
                t += 6;
            }
            break;
        case 1:
            if (q == 0) {  // POP rp2
                set_rp2(p, pop());
                t += 6;
            } else {
                switch (p) {
                case 0:  // RET
                    ret();
                    t += 6;
                    break;
                case 1: {  // EXX
                    u16 tmp = bc();
                    set_bc(r.bc2);
                    r.bc2 = tmp;
                    tmp = de();
                    set_de(r.de2);
                    r.de2 = tmp;
                    tmp = hl();
                    set_hl(r.hl2);
                    r.hl2 = tmp;
                    break;
                }
                case 2: r.pc = hlx(); break;  // JP (HL)
                default:                      // LD SP,HL
                    r.sp = hlx();
                    t += 2;
                    break;
                }
            }
            break;
        case 2: {  // JP cc,nn
            u16 nn = imm16();
            r.wz = nn;
            if (cond(y)) r.pc = nn;
            t += 6;
            break;
        }
        case 3:
            switch (y) {
            case 0: {  // JP nn
                u16 nn = imm16();
                r.wz = nn;
                r.pc = nn;
                t += 6;
                break;
            }
            case 1:
                if (idx != 0) exec_index_cb();
                else exec_cb();
                break;
            case 2: {  // OUT (n),A
                u8 n = imm8();
                bus.out(pair(r.a, n), r.a);
                r.wz = pair(r.a, static_cast<u8>(n + 1));
                t += 7;
                break;
            }
            case 3: {  // IN A,(n)
                u16 port = pair(r.a, imm8());
                r.a = bus.in(port);
                r.wz = static_cast<u16>(port + 1);
                t += 7;
                break;
            }
            case 4: {  // EX (SP),HL
                u16 v = rd16(r.sp);
                u16 h = hlx();
                wr(static_cast<u16>(r.sp + 1), static_cast<u8>(h >> 8));
                wr(r.sp, static_cast<u8>(h));
                set_hlx(v);
                r.wz = v;
                t += 15;
                break;
            }
            case 5: {  // EX DE,HL (never affected by DD/FD)
                u16 tmp = de();
                set_de(hl());
                set_hl(tmp);
                break;
            }
            case 6:  // DI
                r.iff1 = r.iff2 = false;
                break;
            default:  // EI
                r.iff1 = r.iff2 = true;
                r.ei_delay = true;
                break;
            }
            break;
        case 4:  // CALL cc,nn
            call(cond(y));
            break;
        case 5:
            if (q == 0) {  // PUSH rp2
                t += 1;
                push(rp2(p));
                t += 6;
            } else if (p == 0) {  // CALL nn
                call(true);
            } else {  // ED (DD/FD were consumed above)
                idx = 0;
                exec_ed();
            }
            break;
        case 6:  // ALU A,n
            alu(y, imm8());
            t += 3;
            break;
        default:  // RST
            t += 1;
            push(r.pc);
            r.pc = static_cast<u16>(y * 8);
            r.wz = r.pc;
            t += 6;
            break;
        }
        break;
    }
}

void Exec::exec_cb() {
    u8 op = fetch_m1();
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7;
    if (z == 6) {
        u16 a = hl();
        u8 v = rd(a);
        if (x == 1) {  // BIT n,(HL): X/Y from MEMPTR
            bit(y, v, static_cast<u8>(r.wz >> 8));
            t += 4;
            return;
        }
        u8 res = x == 0 ? rot(y, v) : x == 2 ? static_cast<u8>(v & ~(1u << y)) : static_cast<u8>(v | (1u << y));
        wr(a, res);
        t += 7;
        return;
    }
    u8 v = get8_plain(z);
    switch (x) {
    case 0: set8_plain(z, rot(y, v)); break;
    case 1: bit(y, v, v); break;
    case 2: set8_plain(z, static_cast<u8>(v & ~(1u << y))); break;
    default: set8_plain(z, static_cast<u8>(v | (1u << y))); break;
    }
}

// DD CB d op / FD CB d op. Neither d nor the final opcode is an M1 fetch.
void Exec::exec_index_cb() {
    auto d = static_cast<s8>(imm8());
    u8 op = imm8();
    auto a = static_cast<u16>(hlx() + d);
    r.wz = a;
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7;
    u8 v = rd(a);
    if (x == 1) {  // BIT n,(IX+d), all eight encodings
        bit(y, v, static_cast<u8>(a >> 8));
        t += 12;
        return;
    }
    u8 res = x == 0 ? rot(y, v) : x == 2 ? static_cast<u8>(v & ~(1u << y)) : static_cast<u8>(v | (1u << y));
    wr(a, res);
    // Undocumented: the result is also copied to a register (plain B..L, A).
    if (z != 6) set8_plain(z, res);
    t += 15;
}

void Exec::block_ld(int dir, bool repeat) {
    u8 v = rd(hl());
    wr(de(), v);
    set_hl(static_cast<u16>(hl() + dir));
    set_de(static_cast<u16>(de() + dir));
    set_bc(static_cast<u16>(bc() - 1));
    u8 n = static_cast<u8>(v + r.a);
    u8 f = static_cast<u8>((r.f & (SF | ZF | CF)) | (n & XF) | ((n << 4) & YF));
    if (bc() != 0) f |= PF;
    setf(f);
    t += 8;
    if (repeat && bc() != 0) {
        r.pc = static_cast<u16>(r.pc - 2);
        r.wz = static_cast<u16>(r.pc + 1);
        block_repeat_xy();
        r.q = r.f;
        t += 5;
    }
}

void Exec::block_cp(int dir, bool repeat) {
    u8 v = rd(hl());
    auto res = static_cast<u8>(r.a - v);
    u8 h = (r.a ^ v ^ res) & HF;
    set_hl(static_cast<u16>(hl() + dir));
    set_bc(static_cast<u16>(bc() - 1));
    r.wz = static_cast<u16>(r.wz + dir);
    u8 n = static_cast<u8>(res - (h ? 1 : 0));
    u8 f = static_cast<u8>((r.f & CF) | NF | h | (res & SF) | (n & XF) | ((n << 4) & YF));
    if (res == 0) f |= ZF;
    if (bc() != 0) f |= PF;
    setf(f);
    t += 8;
    if (repeat && bc() != 0 && res != 0) {
        r.pc = static_cast<u16>(r.pc - 2);
        r.wz = static_cast<u16>(r.pc + 1);
        block_repeat_xy();
        r.q = r.f;
        t += 5;
    }
}

// Flags shared by INI/IND/OUTI/OUTD and their repeating forms. `k` is the
// value plus the adjusted C (INx) or the updated L (OUTx); B is already decremented.
void Exec::block_io_flags(u8 value, unsigned k, bool repeat) {
    u8 f = kFlags.sz53[r.b];
    if (value & 0x80) f |= NF;
    if (k > 0xff) f |= HF | CF;
    f |= parity((k & 7) ^ r.b);
    if (repeat && r.b != 0) {
        r.pc = static_cast<u16>(r.pc - 2);
        r.wz = static_cast<u16>(r.pc + 1);
        f = static_cast<u8>((f & ~(XF | YF)) | ((r.pc >> 8) & (XF | YF)));
        // While repeating, the CPU performs a further B +/- 1 inside the ALU,
        // which leaves its traces in H and P/V.
        if (f & CF) {
            f &= ~HF;
            u8 b2;
            if (value & 0x80) {
                b2 = static_cast<u8>(r.b - 1);
                if ((r.b & 0x0f) == 0x00) f |= HF;
            } else {
                b2 = static_cast<u8>(r.b + 1);
                if ((r.b & 0x0f) == 0x0f) f |= HF;
            }
            f ^= parity(b2 & 7) ^ PF;
        } else {
            f ^= parity(r.b & 7) ^ PF;
        }
        t += 5;
    }
    setf(f);
}

void Exec::block_in(int dir, bool repeat) {
    u8 v = bus.in(bc());
    r.wz = static_cast<u16>(bc() + dir);
    wr(hl(), v);
    --r.b;
    set_hl(static_cast<u16>(hl() + dir));
    t += 8;
    block_io_flags(v, v + static_cast<u8>(r.c + dir), repeat);
}

void Exec::block_out(int dir, bool repeat) {
    u8 v = rd(hl());
    --r.b;
    bus.out(bc(), v);
    set_hl(static_cast<u16>(hl() + dir));
    r.wz = static_cast<u16>(bc() + dir);
    t += 8;
    block_io_flags(v, v + r.l, repeat);
}

void Exec::exec_ed() {
    u8 op = fetch_m1();
    const int x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;

    if (x == 1) {
        switch (z) {
        case 0: {  // IN r,(C) / IN (C)
            u16 port = bc();
            u8 v = bus.in(port);
            r.wz = static_cast<u16>(port + 1);
            if (y != 6) set8_plain(y, v);
            setf(static_cast<u8>((r.f & CF) | kFlags.sz53p[v]));
            t += 4;
            break;
        }
        case 1: {  // OUT (C),r / OUT (C),0
            u16 port = bc();
            bus.out(port, y == 6 ? 0 : get8_plain(y));
            r.wz = static_cast<u16>(port + 1);
            t += 4;
            break;
        }
        case 2:  // SBC HL,rp / ADC HL,rp
            if (q == 0) sbc16(rp(p));
            else adc16(rp(p));
            t += 7;
            break;
        case 3: {  // LD (nn),rp / LD rp,(nn)
            u16 a = imm16();
            if (q == 0) wr16(a, rp(p));
            else set_rp(p, rd16(a));
            r.wz = static_cast<u16>(a + 1);
            t += 12;
            break;
        }
        case 4: {  // NEG
            u8 v = r.a;
            r.a = 0;
            u8 f;
            r.a = sub8_flags(v, 0, f);
            setf(f);
            break;
        }
        case 5:  // RETN / RETI
            r.iff1 = r.iff2;
            ret();
            t += 6;
            break;
        case 6: {  // IM 0/1/2 (with the undocumented mirrors)
            static constexpr u8 modes[8] = {0, 0, 1, 2, 0, 0, 1, 2};
            r.im = modes[y];
            break;
        }
        default:
            switch (y) {
            case 0: r.i = r.a; t += 1; break;  // LD I,A
            case 1: r.r = r.a; t += 1; break;  // LD R,A
            case 2:                            // LD A,I
            case 3: {                          // LD A,R
                r.a = y == 2 ? r.i : r.r;
                setf(static_cast<u8>((r.f & CF) | kFlags.sz53[r.a] | (r.iff2 ? PF : 0)));
                cpu.ld_a_ir_ = true;
                t += 1;
                break;
            }
            case 4: {  // RRD
                u16 a = hl();
                u8 v = rd(a);
                wr(a, static_cast<u8>((r.a << 4) | (v >> 4)));
                r.a = static_cast<u8>((r.a & 0xf0) | (v & 0x0f));
                setf(static_cast<u8>((r.f & CF) | kFlags.sz53p[r.a]));
                r.wz = static_cast<u16>(a + 1);
                t += 10;
                break;
            }
            case 5: {  // RLD
                u16 a = hl();
                u8 v = rd(a);
                wr(a, static_cast<u8>((v << 4) | (r.a & 0x0f)));
                r.a = static_cast<u8>((r.a & 0xf0) | (v >> 4));
                setf(static_cast<u8>((r.f & CF) | kFlags.sz53p[r.a]));
                r.wz = static_cast<u16>(a + 1);
                t += 10;
                break;
            }
            default: break;  // ED 77 / ED 7F: NOP
            }
            break;
        }
        return;
    }

    if (x == 2 && y >= 4 && z <= 3) {
        const int dir = (y & 1) ? -1 : 1;
        const bool repeat = y >= 6;
        switch (z) {
        case 0: block_ld(dir, repeat); break;
        case 1: block_cp(dir, repeat); break;
        case 2: block_in(dir, repeat); break;
        default: block_out(dir, repeat); break;
        }
        return;
    }
    // Every other ED opcode is an 8 T-state NOP.
}

int Exec::interrupt() {
    if (r.halted) r.halted = false;
    r.iff1 = r.iff2 = false;
    // NMOS quirk: accepting an interrupt right after LD A,I / LD A,R clears P/V.
    if (cpu.ld_a_ir_) r.f &= ~PF;
    cpu.ld_a_ir_ = false;
    r.ei_delay = false;
    r.q = 0;
    u8 data = bus.irq_acknowledge();
    switch (r.im) {
    case 0: {
        // The acknowledge cycle is an M1 cycle with two extra wait states; the
        // byte on the bus (normally an RST) executes as the opcode.
        inc_r();
        t = 6;
        u8 prev_q = r.q;
        exec_main(data, prev_q);
        return t;
    }
    case 1:
        inc_r();
        push(r.pc);
        r.pc = 0x0038;
        r.wz = r.pc;
        return 13;
    default: {
        inc_r();
        push(r.pc);
        u16 vec = pair(r.i, data);
        r.pc = rd16(vec);
        r.wz = r.pc;
        return 19;
    }
    }
}

int Exec::nmi() {
    cpu.nmi_pending_ = false;
    r.halted = false;
    r.iff1 = false;
    r.ei_delay = false;
    cpu.ld_a_ir_ = false;
    r.q = 0;
    inc_r();
    push(r.pc);
    r.pc = 0x0066;
    r.wz = r.pc;
    return 11;
}

int Exec::step() {
    if (cpu.nmi_pending_) return nmi();
    if (cpu.irq_line_ && r.iff1 && !r.ei_delay) return interrupt();

    r.ei_delay = false;
    cpu.ld_a_ir_ = false;
    const u8 prev_q = r.q;
    r.q = 0;
    if (r.halted) {
        inc_r();
        return 4;
    }
    exec_main(fetch_m1(), prev_q);
    return t;
}

void Cpu::power_on() {
    r_ = Registers{};
    reset();
}

void Cpu::reset() {
    r_.pc = 0;
    r_.i = 0;
    r_.r = 0;
    r_.iff1 = r_.iff2 = false;
    r_.im = 0;
    r_.halted = false;
    r_.ei_delay = false;
    r_.q = 0;
    r_.wz = 0;
    r_.a = r_.f = 0xff;
    r_.sp = 0xffff;
    ld_a_ir_ = false;
    nmi_pending_ = false;
}

int Cpu::step() {
    Exec x(*this);
    return x.step();
}

int Cpu::run(int cycles) {
    int done = 0;
    while (done < cycles) done += step();
    return done;
}

}  // namespace tad::z80
