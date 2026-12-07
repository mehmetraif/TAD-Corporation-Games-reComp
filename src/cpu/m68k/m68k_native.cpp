// SPDX-License-Identifier: GPL-3.0-or-later
// The programs generated code registers, found by the ROM they were made from.
#include "cpu/m68k/m68k_native.h"

#include <cstdio>

#include "romset/crc32.h"

namespace tad::m68k {

namespace {

std::vector<const Program *> &registry() {
    static std::vector<const Program *> programs;
    return programs;
}

bool enabled = true;

}  // namespace

bool register_program(const Program *program) {
    registry().push_back(program);
    return true;
}

void set_native_enabled(bool on) { enabled = on; }
bool native_enabled() { return enabled; }

bool program_matches(const Program &program, std::span<const u8> rom) {
    return program.rom_size == rom.size() && program.rom_crc == romset::crc32(rom);
}

const Program *find_program(std::span<const u8> rom) {
    if (!enabled || registry().empty()) return nullptr;
    const u32 crc = romset::crc32(rom);
    for (const Program *p : registry()) {
        if (p->rom_size == rom.size() && p->rom_crc == crc) {
            std::fprintf(stderr, "68000: native code generated from %s (%u instructions)\n", p->name,
                         p->instructions);
            return p;
        }
    }
    return nullptr;
}

}  // namespace tad::m68k
