// SPDX-License-Identifier: GPL-3.0-or-later
// Checks the editor's model on the synthetic sets the board tests write
// (argument: the folder holding cabal/, toki/, bloodbro/ and exzisus/):
// every board's tile banks, tilemaps and sprites as the editor sees them,
// tile edits with undo, program ROM bytes, patches saved, loaded and applied
// at start (with the mod's name and version), ROM files written back out
// (inverted ones too, and in a zip), and PNG pictures in and out.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "editor/document.h"
#include "frontend/png.h"
#include "romset/crc32.h"
#include "romset/patch.h"
#include "synthetic.h"

using namespace tad;
using namespace tad::editor;
using namespace synthetic;
namespace fs = std::filesystem;

namespace {

bool open(const fs::path &roms, frontend::Session &s, const std::vector<fs::path> &patches = {},
          const std::string &game = "", std::string *error_out = nullptr) {
    frontend::Options o;
    o.roms = roms;
    o.game = game;
    o.patches = patches;
    std::string error;
    const bool ok = frontend::open_session(o, s, error, true);
    if (error_out) *error_out = error;
    else if (!ok) std::printf("      %s\n", error.c_str());
    return ok;
}

void run(Game &game, int frames) {
    for (int f = 0; f < frames; ++f) game.run_frame({});
}

u32 pixel(Game &game, int x, int y) { return game.frame()[y * game.video().width + x] & 0xffffff; }

// What every board must give the editor.
void generic(const char *name, const fs::path &roms) {
    std::printf("%s\n", name);
    frontend::Session s;
    if (!open(roms, s)) return check(false, "set opens");
    Document doc(s);
    run(doc.game(), 5);

    const std::vector<GfxBank> &banks = doc.banks();
    check(!banks.empty(), "has tile banks");
    bool regions = true, counts = true, palette = true, roundtrip = true, undo = true;
    const size_t pens_in_palette = doc.inspect().palette().size();
    for (size_t b = 0; b < banks.size(); ++b) {
        const GfxBank &bank = banks[b];
        regions &= !s.set.region(bank.region).empty();
        counts &= bank.count > 0 && bank.layout.width <= 16 && bank.layout.height <= 16;
        palette &= bank.palette_base + bank.colours * (1u << bank.layout.planes) <= pens_in_palette;
        const int bi = static_cast<int>(b);
        const u32 code = bank.count / 2;
        const size_t n = static_cast<size_t>(bank.layout.width) * bank.layout.height;
        std::vector<u8> before(n), pattern(n), after(n);
        doc.read_tile(bi, code, before.data());
        for (size_t i = 0; i < n; ++i) pattern[i] = static_cast<u8>((i * 7 + i / bank.layout.width) & ((1u << bank.layout.planes) - 1));
        if (pattern == before) pattern[0] ^= 1;
        doc.write_tile(bi, code, pattern.data());
        doc.read_tile(bi, code, after.data());
        roundtrip &= after == pattern;
        doc.undo();
        doc.read_tile(bi, code, after.data());
        undo &= after == before;
        doc.redo();
        doc.read_tile(bi, code, after.data());
        undo &= after == pattern;
        doc.undo();
    }
    check(regions && counts, "each bank's region is loaded and holds tiles");
    check(palette, "each bank's colours are in the palette");
    check(roundtrip, "a tile written in each bank reads back the same (layout encode = decode)");
    check(undo, "undo and redo restore it");
    check(doc.patch().empty(), "all undone: the patch is empty");
    doc.sync();
    run(doc.game(), 1);

    bool cells = true;
    for (int l = 0; l < static_cast<int>(doc.inspect().tile_layers().size()); ++l) {
        const TileLayer layer = doc.inspect().tile_layers()[static_cast<size_t>(l)];
        cells &= layer.bank >= 0 && layer.bank < static_cast<int>(banks.size()) && layer.cols > 0 && layer.rows > 0;
        const Cell old = doc.inspect().cell(l, layer.cols - 1, layer.rows - 1);
        doc.inspect().set_cell(l, layer.cols - 1, layer.rows - 1, {3, 1});
        const Cell now = doc.inspect().cell(l, layer.cols - 1, layer.rows - 1);
        cells &= now.code == 3 && now.colour == 1;
        doc.inspect().set_cell(l, layer.cols - 1, layer.rows - 1, old);
    }
    check(cells, "tilemap cells read back what is written");
    bool sprites = true;
    for (const SpriteInfo &sp : doc.inspect().sprites())
        sprites &= sp.bank >= 0 && sp.bank < static_cast<int>(banks.size()) &&
                   sp.tiles.size() == static_cast<size_t>(sp.w * sp.h);
    check(sprites, "sprites name a bank and w x h tiles");
}

void bloodbro(const fs::path &roms, const fs::path &tmp) {
    std::printf("bloodbro: edits, patches, ROM files\n");
    frontend::Session s;
    if (!open(roms, s)) return check(false, "set opens");
    Document doc(s);
    run(doc.game(), 16);
    check(pixel(doc.game(), 35, 18) == 0x0000ff, "text char 1 shows blue at (35,18)");

    bool found = false;
    for (const SpriteInfo &sp : doc.inspect().sprites()) {
        if (sp.index != 0) continue;
        found = sp.w == 2 && sp.h == 2 && sp.x == 50 && sp.y == 84 && sp.colour == 2 &&
                sp.tiles == std::vector<u32>{1, 3, 2, 4};
    }
    check(found, "sprite 0: 2x2 tiles at (50,84), numbered down the columns");
    check(doc.inspect().cell(0, 2, 2).colour == 1, "background cell (2,2) has colour 1");

    // Char 1 to the transparent pen: the text disappears.
    std::vector<u8> clear(64, 15);
    check(!doc.modified(), "not modified when opened");
    doc.write_tile(0, 1, clear.data());
    check(doc.modified(), "modified after an edit");
    doc.sync();
    run(doc.game(), 1);
    check(pixel(doc.game(), 35, 18) != 0x0000ff, "the edit shows in the game at once");

    const fs::path file = tmp / "bloodbro.tadpatch";
    std::string error;
    check(doc.save_patch(file, error), "patch saved");
    check(!doc.modified(), "not modified once saved");
    doc.undo();
    check(doc.modified(), "modified after undoing past the save");
    doc.redo();
    check(!doc.modified(), "not modified when redone back to it");

    romset::Patch p;
    check(romset::load_patch(file, p, error) && p.regions.size() == 1 && p.regions[0].region == "txtiles" &&
              p.regions[0].crc == romset::crc32(s.dumped.region("txtiles")),
          "the patch changes txtiles only, recording its dumped CRC");

    {
        frontend::Session patched;
        check(open(roms, patched, {file}), "the set opens with the patch");
        run(*patched.game, 16);
        check(pixel(*patched.game, 35, 18) != 0x0000ff, "the patch applies at start: no text at (35,18)");
    }
    {
        frontend::Session other;
        check(!open(roms.parent_path() / "toki", other, {file}, "", &error), "a patch for other ROMs is refused");
        std::printf("      (%s)\n", error.c_str());
    }
    {
        romset::LoadedSet copy = s.dumped;
        copy.mutable_region("txtiles")[5] ^= 1;
        check(!romset::apply_patch(copy, p, error), "a different dump of the region is refused");
    }
    {
        std::ifstream in(file, std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        bytes[bytes.size() / 2] ^= 0x10;
        const fs::path bad = tmp / "damaged.tadpatch";
        std::ofstream(bad, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        romset::Patch q;
        check(!romset::load_patch(bad, q, error), "a damaged patch file is refused");
    }

    const fs::path dir = tmp / "bloodbro-edited";
    check(doc.export_rom_files(dir, error), "ROM files written");
    frontend::Session files;
    if (open(dir, files, {}, "bloodbro")) {
        check(files.dumped.region("txtiles").size() == doc.rom_files().region("txtiles").size() &&
                  std::equal(files.dumped.region("txtiles").begin(), files.dumped.region("txtiles").end(),
                             doc.rom_files().region("txtiles").begin()),
              "the written files load back as the edited ROMs");
        run(*files.game, 16);
        check(pixel(*files.game, 35, 18) != 0x0000ff, "and play with the edit");
    } else {
        check(false, "the written files load");
    }

    // The mod's name and version: in the patch, the file names and the zip.
    check(doc.mod_file_stem() == "bloodbro", "no name: the set's file names");
    doc.set_mod("Test Mod", "1.0");
    check(doc.modified(), "naming the mod is an edit to save");
    check(doc.mod_file_stem() == "bloodbro-Test_Mod-1.0", "the file names end with the name and version");
    check(doc.mod_file_stem("Kanl\xc4\xb1 Karde\xc5\x9fler", "2/\xc3\xa9") == "bloodbro-Kanli_Kardesler-2__",
          "letters a file name can't hold everywhere are made plain or '_'");
    check(doc.save_patch(file, error) && !doc.modified(), "saved with the patch");
    romset::Patch named;
    check(romset::load_patch(file, named, error) && named.name == "Test Mod" && named.version == "1.0",
          "the patch keeps the name and version");
    {
        frontend::Session again;
        if (open(roms, again, {file})) {
            Document reopened(again);
            check(reopened.mod_name() == "Test Mod" && reopened.mod_version() == "1.0" && !reopened.modified(),
                  "and gives them back when loaded with the game");
        }
    }
    {
        // A patch of the first version (no name) still loads.
        std::vector<u8> v1 = {'T', 'A', 'D', 'P', 'A', 'T', 'C', 'H', 1, 0, 0, 0, 8, 0};
        for (char c : std::string("bloodbro")) v1.push_back(static_cast<u8>(c));
        v1.insert(v1.end(), {0, 0, 0, 0});
        const u32 crc = romset::crc32(v1);
        for (int i = 0; i < 4; ++i) v1.push_back(static_cast<u8>(crc >> (8 * i)));
        const fs::path old = tmp / "v1.tadpatch";
        std::ofstream(old, std::ios::binary).write(reinterpret_cast<const char *>(v1.data()), static_cast<std::streamsize>(v1.size()));
        romset::Patch q;
        check(romset::load_patch(old, q, error) && q.set == "bloodbro" && q.name.empty() && q.regions.empty(),
              "a patch of version 1 loads, without a name");
    }
    const fs::path zip = tmp / (doc.mod_file_stem() + ".zip");
    check(doc.save_rom_zip(zip, error), "Save as ROM writes the zip");
    {
        // Found by the set name it starts with, and played with the edit.
        frontend::Session zipped;
        if (open(zip, zipped)) {
            check(std::string(zipped.set.def->name) == "bloodbro", "the zip is taken for the set it's named after");
            check(std::equal(zipped.dumped.region("txtiles").begin(), zipped.dumped.region("txtiles").end(),
                             doc.rom_files().region("txtiles").begin()),
                  "its files are the edited ROMs");
            run(*zipped.game, 16);
            check(pixel(*zipped.game, 35, 18) != 0x0000ff, "and play with the edit");
        } else {
            check(false, "the zip loads");
        }
    }
}

// Program ROM bytes, as scene maps are written: one undo step a stroke,
// in the patch and the ROM files.
void program_bytes(const fs::path &roms) {
    std::printf("bloodbro: program ROM bytes\n");
    frontend::Session s;
    if (!open(roms, s)) return check(false, "set opens");
    Document doc(s);
    const std::span<const u8> prog = doc.region("maincpu");
    if (prog.size() < 0x100) return check(false, "the program ROM is there");
    const u32 at = static_cast<u32>(prog.size()) - 0x40;
    const std::vector<u8> before(prog.begin() + at, prog.begin() + at + 4);
    const u8 a[2] = {static_cast<u8>(~before[0]), 0x12}, b[2] = {0x34, 0x56};
    doc.begin_edit();
    doc.write_bytes("maincpu", at, a);
    doc.write_bytes("maincpu", at, b);  // the same cells again in the stroke
    doc.write_bytes("maincpu", at + 2, a);
    doc.end_edit();
    check(prog[at] == 0x34 && prog[at + 1] == 0x56 && prog[at + 2] == a[0] && prog[at + 3] == 0x12,
          "written into the program the game runs");
    check(doc.take_bytes_changed() && !doc.take_bytes_changed(), "the change is told once");
    const romset::Patch p = doc.patch();
    check(p.regions.size() == 1 && p.regions[0].region == "maincpu", "the patch has the program ROM's bytes");
    check(doc.rom_files().region("maincpu")[at] == 0x34, "so have the ROM files");
    doc.undo();
    check(std::equal(before.begin(), before.end(), prog.begin() + at) && doc.take_bytes_changed(),
          "one undo takes the stroke back");
    check(doc.patch().empty(), "all undone: the patch is empty");
    doc.redo();
    check(prog[at] == 0x34 && prog[at + 2] == a[0], "redo puts it again");
}

void exzisus(const fs::path &roms, const fs::path &tmp) {
    std::printf("exzisus: inverted tile ROMs\n");
    frontend::Session s;
    if (!open(roms, s)) return check(false, "set opens");
    Document doc(s);
    run(doc.game(), 11);
    check(pixel(doc.game(), 105, 90) == 0xff0000, "VCU 0 sprite of tile 1 red");
    check(doc.banks()[0].inverted, "the tile banks are inverted in the ROMs");
    std::vector<u8> pens(64, 3);
    doc.write_tile(0, 1, pens.data());
    const romset::LoadedSet files = doc.rom_files();
    bool inverted = true;
    for (size_t i = 0; i < s.set.region("bg0").size(); ++i)
        inverted &= files.region("bg0")[i] == static_cast<u8>(~s.set.region("bg0")[i]);
    check(inverted, "the ROM files hold the edited tiles inverted again");
    const fs::path file = tmp / "exzisus.tadpatch";
    std::string error;
    check(doc.save_patch(file, error), "patch saved");
    frontend::Session patched;
    if (!open(roms, patched, {file})) return check(false, "opens with the patch");
    Document doc2(patched);
    std::vector<u8> back(64);
    doc2.read_tile(0, 1, back.data());
    check(back == pens, "the patched set decodes the edited tile");
    run(*patched.game, 11);
    check(pixel(*patched.game, 105, 90) == 0x000000, "and draws it (pen 3: black)");
}

void png(const fs::path &tmp) {
    std::printf("png\n");
    const u32 px[6] = {0xffff0000, 0x00000000, 0x8000ff00, 0xff0000ff, 0xffffffff, 0x00123456};
    std::string error;
    int w = 0, h = 0;
    std::vector<u32> back;
    check(frontend::write_png(tmp / "a.png", 3, 2, px, true), "RGBA PNG written");
    check(frontend::read_png(tmp / "a.png", w, h, back, error) && w == 3 && h == 2 &&
              std::equal(back.begin(), back.end(), px),
          "and read back the same, alpha included");
    check(frontend::write_png(tmp / "b.png", 3, 2, px), "RGB PNG written");
    check(frontend::read_png(tmp / "b.png", w, h, back, error) && back[1] == 0xff000000u && back[5] == 0xff123456u,
          "read back opaque");
    std::ofstream(tmp / "c.png") << "not a png";
    check(!frontend::read_png(tmp / "c.png", w, h, back, error), "not a PNG: refused");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::printf("usage: %s <folder of synthetic sets>\n", argv[0]);
        return 2;
    }
    const fs::path sets = argv[1];
    const fs::path tmp = sets / "edit-test";
    fs::create_directories(tmp);
    for (const char *b : {"cabal", "toki", "bloodbro", "exzisus"}) generic(b, sets / b);
    bloodbro(sets / "bloodbro", tmp);
    program_bytes(sets / "bloodbro");
    exzisus(sets / "exzisus", tmp);
    png(tmp);
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
