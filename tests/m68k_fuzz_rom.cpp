// SPDX-License-Identifier: GPL-3.0-or-later
// Writes a ROM of random 68000 code for the recompiler's lockstep test: short
// loops ("snippets") of random instructions, any the interpreter decodes,
// with branches aimed inside them. Also writes every instruction address, as
// a coverage file for tadrecomp-gen.
//
//   m68k_fuzz_rom ROM COVER [SEED]
//
// The ROM: vectors at 0 (each to one of the snippets, so code goes on after
// an exception or interrupt), the snippet count and addresses at $400, the
// snippets from $1000.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <vector>

#include "cpu/m68k/m68k.h"
#include "recomp/m68k_gen.h"

using namespace tad;
using m68k::Op;

namespace {

constexpr u32 kRomSize = 0x20000;
constexpr u32 kSnippets = 240;

void put16(std::vector<u8> &rom, u32 at, u32 v) {
    rom[at] = static_cast<u8>(v >> 8);
    rom[at + 1] = static_cast<u8>(v);
}
void put32(std::vector<u8> &rom, u32 at, u32 v) {
    put16(rom, at, v >> 16);
    put16(rom, at + 2, v);
}

// Kinds the recompiler translates come up most; the rest, less often.
bool wanted(Op k, std::mt19937 &rng) {
    const unsigned roll = rng() % 100;
    switch (k) {
    case Op::Illegal:
    case Op::LineA:
    case Op::LineF: return roll < 1;
    case Op::Trap:
    case Op::Trapv:
    case Op::Chk:
    case Op::Stop:
    case Op::Reset:
    case Op::Rte:
    case Op::Rtr:
    case Op::MoveToSr:
    case Op::ImmSr:
    case Op::MoveUsp: return roll < 4;
    case Op::Rts:
    case Op::Jmp:
    case Op::Jsr:
    case Op::Bcc:
    case Op::Dbcc: return roll < 50;
    default: return true;
    }
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: m68k_fuzz_rom ROM COVER [SEED]\n");
        return 2;
    }
    std::mt19937 rng(argc > 3 ? static_cast<u32>(std::strtoul(argv[3], nullptr, 0)) : 0x68000u);
    std::vector<u8> rom(kRomSize, 0);
    put32(rom, 0, 0x00ff0000);

    std::vector<u32> cover, starts;
    u32 at = 0x1000;
    for (u32 s = 0; s < kSnippets; ++s) {
        const u32 start = at;
        starts.push_back(start);
        const int count = 6 + static_cast<int>(rng() % 20);
        std::vector<u32> pcs;
        for (int i = 0; i < count; ++i) {
            u16 op;
            do op = static_cast<u16>(rng());
            while (!wanted(m68k::classify(op), rng));
            const int len = recomp::m68k_length(op);
            put16(rom, at, op);
            for (int w = 2; w < len; w += 2) {
                // Extension words: small displacements and data mostly.
                u32 v = rng();
                if (rng() % 4) v &= 0x00fe;
                put16(rom, at + static_cast<u32>(w), v);
            }
            pcs.push_back(at);
            at += static_cast<u32>(len);
        }
        // Aim the branches at instructions of the snippet.
        for (u32 pc : pcs) {
            const u16 op = static_cast<u16>((rom[pc] << 8) | rom[pc + 1]);
            const Op k = m68k::classify(op);
            const u32 target = pcs[rng() % pcs.size()];
            if (k == Op::Dbcc || (k == Op::Bcc && (op & 0xff) == 0)) {
                put16(rom, pc + 2, target - (pc + 2));
            } else if (k == Op::Bcc) {
                const s32 d = static_cast<s32>(target - (pc + 2));
                if (d >= -128 && d <= 127 && d != 0 && d != -1) put16(rom, pc, (op & 0xff00) | (d & 0xff));
            } else if ((k == Op::Jmp || k == Op::Jsr) && ((op >> 3) & 7) == 7) {
                if ((op & 7) == 1) put32(rom, pc + 2, target);
                if ((op & 7) == 2) put16(rom, pc + 2, target - (pc + 2));
            }
        }
        // Back to the start.
        put16(rom, at, 0x6000);
        put16(rom, at + 2, start - (at + 2));
        pcs.push_back(at);
        at += 4;
        cover.insert(cover.end(), pcs.begin(), pcs.end());
        if (at > kRomSize - 0x200) break;
    }
    for (u32 v = 1; v < 256; ++v) put32(rom, v * 4, starts[(v * 37) % starts.size()]);
    put32(rom, 0x400, static_cast<u32>(starts.size()));
    for (size_t s = 0; s < starts.size(); ++s) put32(rom, 0x404 + static_cast<u32>(s) * 4, starts[s]);

    std::ofstream out(argv[1], std::ios::binary);
    out.write(reinterpret_cast<const char *>(rom.data()), static_cast<std::streamsize>(rom.size()));
    std::string error;
    if (!out || !recomp::write_addresses(argv[2], cover, error)) {
        std::fprintf(stderr, "can't write %s\n", out ? argv[2] : argv[1]);
        return 1;
    }
    std::printf("%zu instructions in %zu snippets, %u bytes\n", cover.size(), starts.size(), at - 0x1000);
    return 0;
}
