// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the SingleStepTests 68000 suite (github.com/SingleStepTests/680x0)
// against the interpreter: m68k_singlestep <file.json[.gz] or dir>...
// Compares registers, SR, PC and RAM after one instruction; cycle counts are
// reported separately.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "cpu/m68k/m68k.h"
#include "support/json.h"

using namespace tad;

namespace {

class TestBus : public m68k::Bus {
public:
    TestBus() : mem_(new u8[0x1000000]()) {}
    u8 read8(u32 a) override { return mem_[a & 0xffffff]; }
    u16 read16(u32 a) override { return static_cast<u16>((read8(a) << 8) | read8(a + 1)); }
    void write8(u32 a, u8 v) override {
        touched_.push_back(a & 0xffffff);
        mem_[a & 0xffffff] = v;
    }
    void write16(u32 a, u16 v) override {
        write8(a, static_cast<u8>(v >> 8));
        write8(a + 1, static_cast<u8>(v));
    }
    void poke(u32 a, u8 v) { write8(a, v); }
    u8 peek(u32 a) const { return mem_[a & 0xffffff]; }
    void clear() {
        for (u32 a : touched_) mem_[a] = 0;
        touched_.clear();
    }

private:
    std::unique_ptr<u8[]> mem_;
    std::vector<u32> touched_;
};

std::string read_file(const std::filesystem::path &path) {
    std::string out;
    std::string name = path.string();
    FILE *f = nullptr;
    bool piped = name.size() > 3 && name.substr(name.size() - 3) == ".gz";
#ifdef _WIN32
    if (piped) f = _popen(("gzip -dc \"" + name + "\"").c_str(), "rb");
#else
    if (piped) f = popen(("gzip -dc '" + name + "'").c_str(), "r");
#endif
    else f = std::fopen(name.c_str(), "rb");
    if (!f) return out;
    char buf[1 << 16];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
#ifdef _WIN32
    if (piped) _pclose(f);
#else
    if (piped) pclose(f);
#endif
    else std::fclose(f);
    return out;
}

void load_state(m68k::Cpu &cpu, TestBus &bus, const json::Value &s) {
    m68k::Registers &r = cpu.regs();
    r = m68k::Registers{};
    const u16 sr = static_cast<u16>(s["sr"].u32());
    for (int i = 0; i < 8; ++i) r.d[i] = s[std::string("d") + char('0' + i)].u32();
    for (int i = 0; i < 7; ++i) r.a[i] = s[std::string("a") + char('0' + i)].u32();
    r.s = (sr >> 13) & 1;
    r.a[7] = r.s ? s["ssp"].u32() : s["usp"].u32();
    r.other_sp = r.s ? s["usp"].u32() : s["ssp"].u32();
    r.set_sr(sr);
    r.pc = s["pc"].u32();
    const auto &prefetch = s["prefetch"];
    for (size_t i = 0; i < prefetch.size(); ++i) {
        const u32 w = prefetch[i].u32();
        bus.poke(r.pc + 2 * static_cast<u32>(i), static_cast<u8>(w >> 8));
        bus.poke(r.pc + 2 * static_cast<u32>(i) + 1, static_cast<u8>(w));
    }
    for (const auto &cell : s["ram"].array) bus.poke(cell[0].u32(), static_cast<u8>(cell[1].u32()));
}

std::string compare(const m68k::Cpu &cpu, const TestBus &bus, const json::Value &f) {
    const m68k::Registers &r = cpu.regs();
    std::string diff;
    char buf[128];
    auto check = [&](const char *name, u32 got, u32 want) {
        if (got != want) {
            std::snprintf(buf, sizeof buf, " %s=%08x(want %08x)", name, got, want);
            diff += buf;
        }
    };
    for (int i = 0; i < 8; ++i) {
        const std::string n = std::string("d") + char('0' + i);
        check(n.c_str(), r.d[i], f[n].u32());
    }
    for (int i = 0; i < 7; ++i) {
        const std::string n = std::string("a") + char('0' + i);
        check(n.c_str(), r.a[i], f[n].u32());
    }
    check("usp", r.usp(), f["usp"].u32());
    check("ssp", r.ssp(), f["ssp"].u32());
    check("sr", r.sr(), f["sr"].u32());
    check("pc", r.pc, f["pc"].u32());
    for (const auto &cell : f["ram"].array) {
        const u32 a = cell[0].u32();
        const u32 want = cell[1].u32();
        if (bus.peek(a) != want) {
            std::snprintf(buf, sizeof buf, " [%06x]=%02x(want %02x)", a, bus.peek(a), want);
            diff += buf;
        }
    }
    return diff;
}

struct Totals {
    long tests = 0, passed = 0, cycles_ok = 0;
    long ae_tests = 0, ae_passed = 0;  // tests that take an address error
};

bool show_cycles = false;

void run_file(const std::filesystem::path &path, Totals &grand, int show) {
    const std::string text = read_file(path);
    if (text.empty()) {
        std::printf("%s: cannot read\n", path.string().c_str());
        return;
    }
    const json::Value tests = json::parse(text);
    TestBus bus;
    m68k::Cpu cpu(bus);
    Totals t;
    int shown = 0, cycle_shown = 0;
    std::map<std::string, int> fail_kinds;
    for (const auto &test : tests.array) {
        bus.clear();
        load_state(cpu, bus, test["initial"]);
        const u64 errors_before = cpu.address_errors();
        const int cycles = cpu.step();
        const bool address_error = cpu.address_errors() != errors_before;
        ++t.tests;
        const std::string diff = compare(cpu, bus, test["final"]);
        if (address_error) {
            ++t.ae_tests;
            if (diff.empty()) ++t.ae_passed;
        }
        const long want_cycles = test["length"].i64();
        if (cycles == want_cycles) ++t.cycles_ok;
        else if (show_cycles && !address_error && cycle_shown < show) {
            ++cycle_shown;
            std::printf("  CYCLES %s: %d (want %ld)\n", test["name"].string.c_str(), cycles, want_cycles);
        }
        if (diff.empty()) {
            ++t.passed;
        } else if (shown < show) {
            ++shown;
            std::printf("  FAIL %s:%s (cycles %d/%ld)\n", test["name"].string.c_str(), diff.c_str(), cycles,
                        want_cycles);
        }
    }
    std::printf("%-24s %6ld/%-6ld  cycles %6ld/%-6ld  (address error tests %ld/%ld)\n",
                path.filename().string().c_str(), t.passed, t.tests, t.cycles_ok, t.tests, t.ae_passed, t.ae_tests);
    grand.tests += t.tests;
    grand.passed += t.passed;
    grand.cycles_ok += t.cycles_ok;
    grand.ae_tests += t.ae_tests;
    grand.ae_passed += t.ae_passed;
}

}  // namespace

int main(int argc, char **argv) {
    std::vector<std::filesystem::path> files;
    int show = 3;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--cycles") {
            show_cycles = true;
            continue;
        }
        if (arg == "--show" && i + 1 < argc) {
            show = std::atoi(argv[++i]);
            continue;
        }
        std::filesystem::path p(arg);
        if (std::filesystem::is_directory(p)) {
            for (const auto &entry : std::filesystem::directory_iterator(p)) {
                const std::string n = entry.path().string();
                if (n.find(".json") != std::string::npos) files.push_back(entry.path());
            }
        } else {
            files.push_back(p);
        }
    }
    std::sort(files.begin(), files.end());
    if (files.empty()) {
        std::fprintf(stderr, "usage: m68k_singlestep [--show N] <file.json[.gz] | dir>...\n");
        return 2;
    }
    Totals grand;
    for (const auto &f : files) run_file(f, grand, show);
    const long normal = grand.tests - grand.ae_tests, normal_passed = grand.passed - grand.ae_passed;
    std::printf("TOTAL %ld/%ld passed (%.3f%%), cycles %ld/%ld (%.3f%%)\n", grand.passed, grand.tests,
                grand.tests ? 100.0 * grand.passed / grand.tests : 0.0, grand.cycles_ok, grand.tests,
                grand.tests ? 100.0 * grand.cycles_ok / grand.tests : 0.0);
    std::printf("  without address errors: %ld/%ld (%.3f%%); address error tests: %ld/%ld\n", normal_passed, normal,
                normal ? 100.0 * normal_passed / normal : 0.0, grand.ae_passed, grand.ae_tests);
    return grand.passed == grand.tests ? 0 : 1;
}
