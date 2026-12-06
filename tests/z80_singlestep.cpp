// SPDX-License-Identifier: GPL-3.0-or-later
// Runner for the SingleStepTests Z80 suite (https://github.com/SingleStepTests/z80).
//
// Usage: z80_singlestep <file-or-dir>...
// Each JSON file holds tests of one opcode: an initial CPU/RAM state, the final
// state after one instruction, the bus cycles (whose count is the instruction
// length in T-states) and, for I/O instructions, the port transactions.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "cpu/z80/z80.h"
#include "support/json.h"

namespace {

using namespace tad;
namespace fs = std::filesystem;

constexpr int kMaxReportedFailures = 5;

struct PortAccess {
    u16 port;
    u8 value;
    char dir;  // 'r' or 'w'
};

// Flat 64 KiB RAM; port I/O replays the test's "ports" list in order.
class TestBus : public z80::Bus {
public:
    TestBus() : ram_(0x10000, 0) {}

    void load(const json::Value &state, const json::Value *ports) {
        for (u16 a : touched_) ram_[a] = 0;
        touched_.clear();
        for (const auto &cell : state["ram"].array) {
            auto a = static_cast<u16>(cell[0].u32());
            ram_[a] = static_cast<u8>(cell[1].u32());
            touched_.push_back(a);
        }
        written_.clear();
        ports_.clear();
        port_pos_ = 0;
        errors_.clear();
        if (ports) {
            for (const auto &p : ports->array)
                ports_.push_back({static_cast<u16>(p[0].u32()), static_cast<u8>(p[1].u32()),
                                  p[2].string.empty() ? '?' : p[2].string[0]});
        }
    }

    u8 read(u16 a) override { return ram_[a]; }
    void write(u16 a, u8 v) override {
        ram_[a] = v;
        touched_.push_back(a);
        written_.push_back(a);
    }
    u8 in(u16 port) override {
        if (port_pos_ >= ports_.size() || ports_[port_pos_].dir != 'r') {
            errors_.push_back(fmt("unexpected IN from port 0x%04x", port));
            return 0xff;
        }
        const PortAccess &p = ports_[port_pos_++];
        if (p.port != port) errors_.push_back(fmt("IN port: expected 0x%04x got 0x%04x", p.port, port));
        return p.value;
    }
    void out(u16 port, u8 value) override {
        if (port_pos_ >= ports_.size() || ports_[port_pos_].dir != 'w') {
            errors_.push_back(fmt("unexpected OUT 0x%02x to port 0x%04x", value, port));
            return;
        }
        const PortAccess &p = ports_[port_pos_++];
        if (p.port != port || p.value != value)
            errors_.push_back(fmt("OUT: expected 0x%02x to port 0x%04x, got 0x%02x to 0x%04x", p.value, p.port, value, port));
    }

    // Appends memory and I/O mismatches against the expected final state.
    void compare(const json::Value &state, std::vector<std::string> &diffs) const {
        std::vector<u16> listed;
        for (const auto &cell : state["ram"].array) {
            auto a = static_cast<u16>(cell[0].u32());
            auto want = static_cast<u8>(cell[1].u32());
            listed.push_back(a);
            if (ram_[a] != want) diffs.push_back(fmt("ram[0x%04x]: expected 0x%02x got 0x%02x", a, want, ram_[a]));
        }
        for (u16 a : written_)
            if (std::find(listed.begin(), listed.end(), a) == listed.end())
                diffs.push_back(fmt("unexpected write 0x%02x to 0x%04x", ram_[a], a));
        diffs.insert(diffs.end(), errors_.begin(), errors_.end());
        if (port_pos_ < ports_.size())
            diffs.push_back(fmt("%zu expected port access(es) missing", ports_.size() - port_pos_));
    }

    template <typename... Args>
    static std::string fmt(const char *f, Args... args) {
        char buf[160];
        std::snprintf(buf, sizeof buf, f, args...);
        return buf;
    }

private:
    std::vector<u8> ram_;
    std::vector<u16> touched_, written_;
    std::vector<PortAccess> ports_;
    size_t port_pos_ = 0;
    std::vector<std::string> errors_;
};

// Register fields of a test state, as the suite names them.
struct Field {
    const char *name;
    unsigned (*get)(const z80::Registers &);
    void (*set)(z80::Registers &, unsigned);
    int width;  // hex digits
};

#define REG8(n, m) {n, [](const z80::Registers &r) -> unsigned { return r.m; }, [](z80::Registers &r, unsigned v) { r.m = static_cast<u8>(v); }, 2}
#define REG16(n, m) {n, [](const z80::Registers &r) -> unsigned { return r.m; }, [](z80::Registers &r, unsigned v) { r.m = static_cast<u16>(v); }, 4}
#define FLAG(n, m) {n, [](const z80::Registers &r) -> unsigned { return r.m ? 1u : 0u; }, [](z80::Registers &r, unsigned v) { r.m = v != 0; }, 1}

const Field kFields[] = {
    REG8("a", a),      REG8("f", f),      REG8("b", b),      REG8("c", c),        REG8("d", d),
    REG8("e", e),      REG8("h", h),      REG8("l", l),      REG8("i", i),        REG8("r", r),
    REG16("af_", af2), REG16("bc_", bc2), REG16("de_", de2), REG16("hl_", hl2),   REG16("ix", ix),
    REG16("iy", iy),   REG16("pc", pc),   REG16("sp", sp),   REG16("wz", wz),     REG8("q", q),
    FLAG("iff1", iff1), FLAG("iff2", iff2), REG8("im", im),  FLAG("ei", ei_delay),
};
// The suite's "p" field (last instruction was LD A,I / LD A,R) is internal to
// the core and only matters for interrupt acceptance, so it is not compared.

#undef REG8
#undef REG16
#undef FLAG

std::string flag_string(unsigned f) {
    std::string s = "SZYHXPNC";
    for (int i = 0; i < 8; ++i)
        if (!(f & (0x80u >> i))) s[i] = '.';
    return s;
}

struct FileResult {
    int passed = 0;
    int total = 0;
};

FileResult run_file(const fs::path &path, z80::Cpu &cpu, TestBus &bus) {
    FileResult res;
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path.string());
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    json::Value tests = json::parse(text);

    int reported = 0;
    for (const auto &test : tests.array) {
        const json::Value &init = test["initial"];
        const json::Value &fin = test["final"];
        ++res.total;

        bus.load(init, test.find("ports"));
        z80::Registers regs;
        for (const Field &f : kFields)
            if (const json::Value *v = init.find(f.name)) f.set(regs, v->u32());
        cpu.regs() = regs;
        cpu.set_irq_line(false);

        const int cycles = cpu.step();

        std::vector<std::string> diffs;
        for (const Field &f : kFields) {
            const json::Value *v = fin.find(f.name);
            if (!v) continue;
            unsigned want = v->u32(), got = f.get(cpu.regs());
            if (want == got) continue;
            std::string d = TestBus::fmt("%s: expected 0x%0*x got 0x%0*x", f.name, f.width, want, f.width, got);
            if (f.name[0] == 'f' && f.name[1] == '\0')
                d += " (" + flag_string(want) + " vs " + flag_string(got) + ")";
            diffs.push_back(d);
        }
        bus.compare(fin, diffs);
        if (const json::Value *c = test.find("cycles"); c && static_cast<int>(c->size()) != cycles)
            diffs.push_back(TestBus::fmt("cycles: expected %d got %d", static_cast<int>(c->size()), cycles));

        if (diffs.empty()) {
            ++res.passed;
        } else if (reported++ < kMaxReportedFailures) {
            std::printf("  FAIL %s\n", test["name"].string.c_str());
            for (const auto &d : diffs) std::printf("    %s\n", d.c_str());
        }
    }
    return res;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <file-or-dir>...\n", argv[0]);
        return 2;
    }

    std::vector<fs::path> files;
    for (int i = 1; i < argc; ++i) {
        fs::path p(argv[i]);
        if (fs::is_directory(p)) {
            std::vector<fs::path> dir;
            for (const auto &e : fs::directory_iterator(p))
                if (e.is_regular_file() && e.path().extension() == ".json") dir.push_back(e.path());
            std::sort(dir.begin(), dir.end());
            files.insert(files.end(), dir.begin(), dir.end());
        } else {
            files.push_back(p);
        }
    }

    TestBus bus;
    z80::Cpu cpu(bus);
    long passed = 0, total = 0;
    int failed_files = 0;
    bool error = false;
    for (const auto &f : files) {
        try {
            FileResult r = run_file(f, cpu, bus);
            std::printf("%s: %d/%d\n", f.filename().string().c_str(), r.passed, r.total);
            passed += r.passed;
            total += r.total;
            if (r.passed != r.total) ++failed_files;
        } catch (const std::exception &e) {
            std::printf("%s: error: %s\n", f.filename().string().c_str(), e.what());
            error = true;
        }
        std::fflush(stdout);
    }
    std::printf("total: %ld/%ld passed (%.3f%%), %d file(s) with failures%s\n", passed, total,
                total ? 100.0 * static_cast<double>(passed) / static_cast<double>(total) : 0.0, failed_files,
                error ? ", some files could not be read" : "");
    return (passed == total && !error) ? 0 : 1;
}
