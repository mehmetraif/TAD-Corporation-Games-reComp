// SPDX-License-Identifier: GPL-3.0-or-later
// The 68000 recompiler: C++ from a ROM's program code.
//
// It finds the code by following it from the exception vectors and from
// addresses known to be instructions (coverage files written by the programs'
// --cover option), and writes a function per stretch of it. Each instruction
// becomes the C++ that does what the interpreter does for it (m68k_native.h);
// the ones it leaves to the interpreter are noted as such in the code.
//
// The code is made from the user's own ROM: it is built and used locally and
// is never distributed.
#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "common/types.h"

namespace tad::recomp {

struct M68kOptions {
    std::string name;          // the set (or file) the ROM is from, for names in the code
    std::vector<u32> entries;  // addresses known to hold instructions
    bool vectors = true;       // follow the exception vectors
    int files = 0;             // .cpp files to write the functions to (0: as many as suit)
    u32 chunk = 1024;          // instructions per function, at most
};

struct M68kReport {
    u32 instructions = 0;  // found
    u32 native = 0;        // of those, as C++ (the rest call the interpreter)
    u32 chunks = 0;        // functions
    std::vector<std::filesystem::path> files;
};

// Writes the code for `rom` (the 68000's view of it from address 0) to
// `out`: <name>_m68k_NN.cpp with the functions and <name>_m68k.cpp with the
// table that registers them.
bool generate_m68k(std::span<const u8> rom, const M68kOptions &options, const std::filesystem::path &out,
                   M68kReport &report, std::string &error);

// Bytes in the instruction that starts with `opcode` (on the 68000, the
// extension words depend on the opcode alone).
int m68k_length(u16 opcode);

// Coverage files: hex addresses, one a line ('#' comments).
bool read_addresses(const std::filesystem::path &path, std::vector<u32> &out, std::string &error);
bool write_addresses(const std::filesystem::path &path, const std::vector<u32> &addresses, std::string &error);

}  // namespace tad::recomp
