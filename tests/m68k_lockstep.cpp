// SPDX-License-Identifier: GPL-3.0-or-later
// The recompiler's lockstep test. Two CPUs run the same ROM of random code
// (m68k_fuzz_rom): one with the code tadrecomp-gen generated from it, one
// interpreting. After every slice of run() they must agree on everything:
// the registers, the cycles, the address errors, and every bus access, with
// the cycle it was made at.
//
//   m68k_lockstep ROM [--rounds N] [--seed N] [--round R] [--step] [-v]
//
// Each round starts one snippet of the ROM from random registers, on memory
// of its own (the same in both), and runs it in random slices, changing the
// IPL pins between them. --round runs one round alone (as it ran in the full
// test); --step makes every slice one instruction.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "cpu/m68k/m68k.h"
#include "cpu/m68k/m68k_native.h"

using namespace tad;

namespace {

// The memory map: ROM (read only), an IRQ latch (a byte written sets the IPL
// pins), a region with wait states, and RAM everywhere else.
constexpr u32 kIrqLatch = 0xc00000;
constexpr u32 kWaitStates = 0xe00000;
constexpr u32 kRegion = 0x10000;

struct Access {
    char kind;  // r/R read byte/word, w/W write, a interrupt acknowledge, x RESET
    u32 address;
    u32 value;
    u64 cycle;
    bool operator==(const Access &) const = default;
};

class LogBus final : public m68k::Bus {
public:
    explicit LogBus(const std::vector<u8> &rom) : rom_(rom) {}

    m68k::Cpu *cpu = nullptr;
    bool ack_clears = true;  // acknowledging an interrupt takes the level away
    std::vector<Access> log;

    // RAM as it is at the start of every round: a pattern of the address.
    void clear(u32 seed) {
        ram_.clear();
        seed_ = seed;
    }
    u8 peek(u32 a) const {
        a &= 0xffffff;
        if (a < rom_.size()) return rom_[a];
        if (const auto it = ram_.find(a); it != ram_.end()) return it->second;
        u32 h = (a ^ seed_) * 0x9e3779b1u;
        h ^= h >> 15;
        return static_cast<u8>(h * 0x85ebca6bu >> 24);
    }

    u8 read8(u32 a) override {
        const u8 v = peek(a);
        access('r', a, v);
        return v;
    }
    u16 read16(u32 a) override {
        const u16 v = word(a);
        access('R', a, v);
        return v;
    }
    void write8(u32 a, u8 v) override {
        access('w', a, v);
        store(a, v);
    }
    void write16(u32 a, u16 v) override {
        access('W', a, v);
        store(a, static_cast<u8>(v >> 8));
        store(a + 1, static_cast<u8>(v));
    }
    u16 fetch16(u32 a) override { return word(a); }
    int irq_acknowledge(int level) override {
        access('a', static_cast<u32>(level), 0);
        if (ack_clears) cpu->set_irq_level(0);
        return -1;
    }
    void reset_devices() override { access('x', 0, 0); }

private:
    u16 word(u32 a) const { return static_cast<u16>((peek(a) << 8) | peek(a + 1)); }
    void access(char kind, u32 a, u32 v) {
        log.push_back({kind, a, v, cpu->total_cycles()});
        if ((a & 0xffffff) - kWaitStates < kRegion) cpu->add_cycles(2 + (a & 6));
    }
    void store(u32 a, u8 v) {
        a &= 0xffffff;
        if (a < rom_.size()) return;
        if (a - kIrqLatch < kRegion) cpu->set_irq_level(v & 7);
        ram_[a] = v;
    }

    const std::vector<u8> &rom_;
    std::unordered_map<u32, u8> ram_;
    u32 seed_ = 0;
};

u32 rom_long(const std::vector<u8> &rom, u32 a) {
    return static_cast<u32>(rom[a] << 24 | rom[a + 1] << 16 | rom[a + 2] << 8 | rom[a + 3]);
}

// A register value: data mostly random; addresses mostly even, in RAM, now
// and then in ROM, at the latch or wait states, or odd.
u32 data_value(std::mt19937 &rng) {
    switch (rng() % 8) {
    case 0: return 0;
    case 1: return 0xffffffff;
    case 2: return 0x80000000u >> (rng() % 32);
    case 3: return rng() % 64;
    default: return rng();
    }
}
u32 address_value(std::mt19937 &rng) {
    const u32 offset = (rng() % kRegion) & ~1u;
    u32 a;
    switch (rng() % 16) {
    case 0: a = offset; break;  // ROM
    case 1: a = kIrqLatch + offset; break;
    case 2: a = kWaitStates + offset; break;
    case 3: a = rng() | 1; break;
    case 4: a = rng(); break;
    default: a = 0x100000 + ((rng() % 0xa00000) & ~1u); break;
    }
    return a;
}

std::string describe(const m68k::Cpu &cpu) {
    const m68k::Registers &r = cpu.regs();
    std::string s;
    char buf[96];
    for (int i = 0; i < 8; ++i) {
        std::snprintf(buf, sizeof buf, "d%d=%08x a%d=%08x\n", i, r.d[i], i, r.a[i]);
        s += buf;
    }
    std::snprintf(buf, sizeof buf, "pc=%06x sr=%04x other_sp=%08x%s%s cycles=%llu errors=%llu irq=%d\n", r.pc,
                  r.sr(), r.other_sp, r.stopped ? " stopped" : "", r.halted ? " halted" : "",
                  static_cast<unsigned long long>(cpu.total_cycles()),
                  static_cast<unsigned long long>(cpu.address_errors()), cpu.irq_level());
    return s + buf;
}

bool same(const m68k::Cpu &a, const m68k::Cpu &b) {
    const m68k::Registers &x = a.regs(), &y = b.regs();
    for (int i = 0; i < 8; ++i)
        if (x.d[i] != y.d[i] || x.a[i] != y.a[i]) return false;
    return x.other_sp == y.other_sp && x.pc == y.pc && x.sr() == y.sr() && x.stopped == y.stopped &&
           x.halted == y.halted && a.total_cycles() == b.total_cycles() &&
           a.address_errors() == b.address_errors() && a.irq_level() == b.irq_level();
}

void print_access(const char *who, const Access &e) {
    std::printf("  %s: %c %06x = %x at cycle %llu\n", who, e.kind, e.address, e.value,
                static_cast<unsigned long long>(e.cycle));
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: m68k_lockstep ROM [--rounds N] [--seed N] [--round R] [--step] [-v]\n");
        return 2;
    }
    u32 rounds = 4000, seed = 1;
    long only = -1;
    bool step = false, verbose = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        const char *value = i + 1 < argc ? argv[i + 1] : "0";
        if (a == "--rounds") rounds = static_cast<u32>(std::strtoul(value, nullptr, 0)), ++i;
        else if (a == "--seed") seed = static_cast<u32>(std::strtoul(value, nullptr, 0)), ++i;
        else if (a == "--round") only = std::strtol(value, nullptr, 0), ++i;
        else if (a == "--step") step = true;
        else if (a == "-v") verbose = true;
    }
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<u8> rom{std::istreambuf_iterator<char>(in), {}};
    if (rom.size() < 0x1000) {
        std::fprintf(stderr, "can't read %s\n", argv[1]);
        return 1;
    }
    const m68k::Program *program = m68k::find_program(rom);
    if (!program) {
        std::fprintf(stderr, "no generated code for %s\n", argv[1]);
        return 1;
    }
    const u32 snippets = rom_long(rom, 0x400);

    LogBus native_bus(rom), interp_bus(rom);
    m68k::Cpu native(native_bus), interp(interp_bus);
    native_bus.cpu = &native;
    interp_bus.cpu = &interp;
    native.attach(program);
    u64 slices = 0, halted = 0, stopped = 0;

    for (u32 round = 0; round < rounds; ++round) {
        if (only >= 0 && round != static_cast<u32>(only)) continue;
        std::mt19937 rng(seed * 0x9e3779b9u + round);
        const u32 snippet = rng() % snippets;
        m68k::Registers r;
        for (u32 &d : r.d) d = data_value(rng);
        for (u32 &a : r.a) a = address_value(rng);
        r.a[7] = 0x100000 + ((rng() % 0xa00000) & ~1u);
        r.other_sp = 0x100000 + ((rng() % 0xa00000) & ~1u);
        r.s = rng() % 8 != 0;
        r.set_sr(static_cast<u16>((rng() % 32 == 0 ? 0x8000 : 0) | (r.s ? 0x2000 : 0) | (rng() % 8) << 8 | rng() % 32));
        r.pc = rom_long(rom, 0x404 + snippet * 4);
        const int irq = rng() % 3 ? 0 : static_cast<int>(rng() % 8);
        const bool ack_clears = rng() % 4 != 0;
        const u32 memory = rng();
        for (m68k::Cpu *cpu : {&native, &interp}) {
            cpu->regs() = r;
            cpu->set_irq_level(irq);
        }
        for (LogBus *bus : {&native_bus, &interp_bus}) {
            bus->clear(memory);
            bus->ack_clears = ack_clears;
            bus->log.clear();
        }
        if (verbose) std::printf("round %u: snippet %u at %06x, irq %d\n", round, snippet, r.pc, irq);

        const int count = 10 + static_cast<int>(rng() % 30);
        for (int s = 0; s < count; ++s) {
            if (rng() % 8 == 0) {
                const int level = static_cast<int>(rng() % 8);
                native.set_irq_level(level);
                interp.set_irq_level(level);
            }
            const u32 kind = rng(), size = rng();
            const s64 cycles = step ? 1 : kind % 4 == 0 ? 1 + size % 16 : 1 + size % 400;
            const u32 pc = native.regs().pc;
            native.run(cycles);
            interp.run(cycles);
            ++slices;
            if (verbose)
                std::printf("  slice %d: %06x, %lld cycles -> %06x\n", s, pc, static_cast<long long>(cycles),
                            interp.regs().pc);
            const bool log_same = native_bus.log == interp_bus.log;
            if (!log_same || !same(native, interp)) {
                std::printf("MISMATCH in round %u (seed %u), slice %d from %06x (%lld cycles)\n", round, seed, s, pc,
                            static_cast<long long>(cycles));
                if (!log_same) {
                    size_t i = 0;
                    while (i < native_bus.log.size() && i < interp_bus.log.size() &&
                           native_bus.log[i] == interp_bus.log[i])
                        ++i;
                    std::printf("bus access %zu of %zu (native) / %zu (interpreter):\n", i, native_bus.log.size(),
                                interp_bus.log.size());
                    if (i < native_bus.log.size()) print_access("native", native_bus.log[i]);
                    if (i < interp_bus.log.size()) print_access("interpreter", interp_bus.log[i]);
                }
                std::printf("native:\n%sinterpreter:\n%s", describe(native).c_str(), describe(interp).c_str());
                return 1;
            }
            native_bus.log.clear();
            interp_bus.log.clear();
        }
        halted += interp.regs().halted;
        stopped += interp.regs().stopped;
    }
    std::printf("%llu slices in %u rounds agree (%llu ended halted, %llu stopped); native code entered %llu "
                "times, %llu of %llu cycles\n",
                static_cast<unsigned long long>(slices), only >= 0 ? 1 : rounds,
                static_cast<unsigned long long>(halted), static_cast<unsigned long long>(stopped),
                static_cast<unsigned long long>(native.native_entries()),
                static_cast<unsigned long long>(native.native_cycles()),
                static_cast<unsigned long long>(native.total_cycles()));
    if (native.native_entries() == 0) {
        std::printf("native code never ran\n");
        return 1;
    }
    return 0;
}
