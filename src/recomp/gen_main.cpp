// SPDX-License-Identifier: GPL-3.0-or-later
// tadrecomp-gen: C++ from the 68000 program in your dump of a game, for the
// programs to run in place of the interpreter. See docs/recompiler.md.
//
//   tadrecomp-gen --roms <zip or folder> [--game SET] --out DIR [--cover FILE]...
//   tadrecomp-gen --raw FILE --name NAME --out DIR [--entry ADDR]... [--cover FILE]...
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "boards/games.h"
#include "recomp/m68k_gen.h"
#include "romset/romset.h"

using namespace tad;

namespace {

const char kUsage[] =
    "usage: tadrecomp-gen --roms <zip or folder> [--game SET] --out DIR [options]\n"
    "       tadrecomp-gen --raw FILE --name NAME --out DIR [options]\n"
    "Writes C++ for the 68000 program in your dump, for the build to compile into\n"
    "the programs (cmake -DTADRECOMP_RECOMP_DIR=DIR). Keep it to yourself: it is\n"
    "made from your ROM.\n"
    "  --roms PATH     your dump: a zip, or a folder of files or of zips\n"
    "  --game SET      which set it is (by default, found from the files)\n"
    "  --raw FILE      a binary file the 68000 sees from address 0, instead\n"
    "  --name NAME     the name of the --raw program\n"
    "  --out DIR       where to write the C++\n"
    "  --cover FILE    instruction addresses the program ran (written by the\n"
    "                  programs' --cover option); more code found. Repeatable.\n"
    "  --entry ADDR    an address that holds an instruction (hex). Repeatable.\n"
    "  --no-vectors    don't follow the exception vectors\n"
    "  --files N       write the functions to N files (default: as suits)\n"
    "  --chunk N       at most N instructions a function (default 1024)\n";

bool board_has_68000(const char *board) {
    return !std::strcmp(board, "cabal") || !std::strcmp(board, "toki") || !std::strcmp(board, "bloodbro");
}

}  // namespace

int main(int argc, char **argv) {
    std::filesystem::path roms, raw, out;
    std::string game, error;
    recomp::M68kOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> const char * {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s needs a value\n%s", a.c_str(), kUsage);
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--roms" || a == "--rom") roms = value();
        else if (a == "--game" || a == "--set") game = value();
        else if (a == "--raw") raw = value();
        else if (a == "--name") options.name = value();
        else if (a == "--out") out = value();
        else if (a == "--cover") {
            if (!recomp::read_addresses(value(), options.entries, error)) {
                std::fprintf(stderr, "%s\n", error.c_str());
                return 1;
            }
        } else if (a == "--entry") options.entries.push_back(static_cast<u32>(std::stoul(value(), nullptr, 16)));
        else if (a == "--no-vectors") options.vectors = false;
        else if (a == "--files") options.files = std::atoi(value());
        else if (a == "--chunk") options.chunk = static_cast<u32>(std::max(1, std::atoi(value())));
        else if (a == "--help" || a == "-h") {
            std::printf("%s", kUsage);
            return 0;
        } else {
            std::fprintf(stderr, "unknown option %s\n%s", a.c_str(), kUsage);
            return 2;
        }
    }
    if (out.empty() || (roms.empty() == raw.empty())) {
        std::fprintf(stderr, "%s", kUsage);
        return 2;
    }

    std::vector<u8> program;
    romset::LoadedSet set;
    if (!raw.empty()) {
        std::ifstream in(raw, std::ios::binary);
        program.assign(std::istreambuf_iterator<char>(in), {});
        if (program.empty()) {
            std::fprintf(stderr, "can't read %s\n", raw.string().c_str());
            return 1;
        }
        if (options.name.empty()) options.name = raw.stem().string();
    } else {
        const romset::SetDef *def = identify_set(roms, game);
        if (!def) {
            std::fprintf(stderr, "none of the sets is in %s\n", roms.string().c_str());
            return 1;
        }
        if (!board_has_68000(def->board)) {
            std::fprintf(stderr, "%s has no 68000 program\n", def->name);
            return 1;
        }
        const romset::LoadReport report = romset::load(*def, romset::sources_for(*def, roms), set);
        if (!report.ok) {
            std::fprintf(stderr, "the set %s couldn't be loaded: %s\n", def->name, report.summary().c_str());
            return 1;
        }
        const std::span<const u8> main = set.region("maincpu");
        program.assign(main.begin(), main.end());
        options.name = def->name;
    }

    recomp::M68kReport report;
    if (!recomp::generate_m68k(program, options, out, report, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    std::printf("%s: %u instructions found, %u as C++, %u interpreted; %u functions in %zu files in %s\n",
                options.name.c_str(), report.instructions, report.native, report.instructions - report.native,
                report.chunks, report.files.size(), out.string().c_str());
    return 0;
}
