// SPDX-License-Identifier: GPL-3.0-or-later
// Checks the editor's model on the synthetic sets the board tests write
// (argument: the folder holding cabal/, toki/, bloodbro/ and exzisus/):
// every board's tile banks, tilemaps and sprites as the editor sees them,
// tile edits with undo, program ROM bytes, patches saved, loaded and applied
// at start (with the mod's name and version), ROM files written back out
// (inverted ones too, and in a zip), PNG pictures in and out, and pictures
// of blocks, sheets, sprites and the palette written back (the palette into
// the ROMs: a table the demo set's program copies, an instruction, PROMs).
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#include "editor/catalog.h"
#include "editor/document.h"
#include "editor/picture.h"
#include "frontend/agent.h"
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

// Pens as greys (pen n: 16n), pens 1 and 2 alike.
u32 grey(const GfxBank &, u32, int pen) {
    const u32 v = static_cast<u32>(pen == 2 ? 1 : pen) * 16;
    return v << 16 | v << 8 | v;
}
u32 opaque(int pen) { return 0xff000000u | grey({}, 0, pen); }

void pictures(const fs::path &sets) {
    std::printf("pictures: blocks, sheets, sprites put together\n");
    frontend::Session s;
    if (!open(sets / "bloodbro", s)) return check(false, "set opens");
    Document doc(s);
    // Sprite tiles 100 and 101: 100 has its top right quarter transparent
    // and pens 1 and 2 (alike) about.
    std::vector<u8> t100(256), t101(256), back(256);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            t100[static_cast<size_t>(y * 16 + x)] = x >= 8 && y < 8 ? 15 : static_cast<u8>((x + y) % 14);
            t101[static_cast<size_t>(y * 16 + x)] = static_cast<u8>((x * 3 + y) % 14);
        }
    doc.write_tile(3, 100, t100.data());
    doc.write_tile(3, 101, t101.data());
    const PenColour pen = grey;
    std::string error;
    PutResult r;

    const Block block{3, 2, 1, {100, 101}, 0};
    Picture p = block_picture(doc, block, pen);
    check(p.w == 32 && p.h == 16 && p.px[0] == opaque(0) && p.px[9] == 0 && p.px[16] == opaque(t101[0]),
          "a block's picture: its tiles side by side, the transparent pen as alpha 0");
    check(put_block_picture(doc, block, p, pen, r, error) && r.pixels == 0 && r.tiles == 0,
          "written back as it was, nothing changes (pen 2 stays, though pen 1 is the same colour)");
    p.px[4 * 32 + 3] = opaque(11);
    p.px[1 * 32 + 1] = 0;
    check(put_block_picture(doc, block, p, pen, r, error) && r.pixels == 2 && r.tiles == 1, "two pixels changed: one tile");
    doc.read_tile(3, 100, back.data());
    check(back[4 * 16 + 3] == 11 && back[1 * 16 + 1] == 15, "to the pen of the colour, and alpha 0 to the transparent pen");
    doc.undo();
    doc.read_tile(3, 100, back.data());
    check(back == t100, "undone as one step");
    p.w = 31;
    check(!put_block_picture(doc, block, p, pen, r, error), "a picture of another size: refused");

    p = sheet_picture(doc, 3, 96, 10, 4, 0, pen);
    check(p.w == 64 && p.h == 48 && p.px[(2 * 16) * 64 + 2 * 16] == 0,
          "a sheet: 10 tiles 4 a row, the cells past the end transparent");
    p.px[(1 * 16 + 5) * 64 + 1 * 16 + 6] = opaque(12);  // tile 101: cell 5
    p.px[(2 * 16 + 3) * 64 + 3 * 16 + 3] = opaque(9);  // cell 11: past the end
    check(put_sheet_picture(doc, 3, 96, 10, 4, 0, p, pen, r, error) && r.pixels == 1 && r.tiles == 1 && r.outside == 1,
          "a pixel changed in one cell: that tile only; one past the end left out");
    doc.read_tile(3, 101, back.data());
    check(back[5 * 16 + 6] == 12, "the sheet's cell is its tile");
    doc.undo();

    // Sprite 0 on top; sprite 1 flipped, half under it; sprite 2 tile 100 again.
    std::vector<SpriteInfo> sprites(3);
    sprites[0] = {0, 3, 0, 0, 0, 1, 1, false, false, {100}};
    sprites[1] = {1, 3, 0, 8, 0, 1, 1, true, false, {101}};
    sprites[2] = {2, 3, 0, 0, 20, 1, 1, false, false, {100}};
    SpritesPicture sp = sprites_picture(doc, sprites, pen);
    p = sp.picture;
    check(sp.x == 0 && sp.y == 0 && p.w == 24 && p.h == 36, "sprites put together: their tiles' box");
    check(p.px[3 * 24 + 10] == opaque(t101[3 * 16 + 13]) && p.px[12 * 24 + 10] == opaque(t100[12 * 16 + 10]) &&
              p.px[30 * 24 + 20] == 0,
          "the first on top where it isn't transparent, the one under it (flipped) where it is");
    p.px[3 * 24 + 10] = opaque(9);    // shows sprite 1's tile at (13, 3)
    p.px[1 * 24 + 1] = opaque(5);     // sprite 0's tile 100 at (1, 1); sprite 2 shows it unchanged
    p.px[30 * 24 + 20] = opaque(5);   // on no sprite
    check(put_sprites_picture(doc, sprites, p, pen, r, error) && r.pixels == 2 && r.tiles == 2 && r.outside == 1 &&
              !r.clashes,
          "each pixel to the sprite that shows it; a tile shown twice takes the change; off the sprites left out");
    doc.read_tile(3, 101, back.data());
    const bool flipped = back[3 * 16 + 13] == 9;
    doc.read_tile(3, 100, back.data());
    check(flipped && back[1 * 16 + 1] == 5 && back[3 * 16 + 10] == 15, "the flip undone; the top sprite's clear pixel stays clear");
    p.px[1 * 24 + 1] = opaque(3);   // tile 100 at (1, 1) through sprite 0, and
    p.px[21 * 24 + 1] = opaque(6);  // through sprite 2: two other pens
    check(put_sprites_picture(doc, sprites, p, pen, r, error) && r.clashes == 1, "two changes to one pixel: a clash");
}

void palettes(const fs::path &sets, const fs::path &tmp) {
    std::printf("palettes: files, and into the ROMs\n");
    std::string error;
    {
        std::vector<u32> pal(40), back;
        for (size_t i = 0; i < pal.size(); ++i) pal[i] = static_cast<u32>(i * 0x050307);
        check(palette_from_picture(palette_picture(pal, 8), pal.size(), back, error) && back == pal,
              "a palette's picture reads back the same");
        Picture small = palette_picture(pal, 1);
        check(palette_from_picture(small, pal.size(), back, error) && back == pal, "with squares of any size");
        check(!palette_from_picture(small, 64, back, error), "a picture of too few rows: refused");
        check(palette_from_gpl(palette_gpl(pal, "test"), back, error) && back == pal, "a GIMP palette reads back the same");
        check(!palette_from_gpl("JASC-PAL\n", back, error), "not a GIMP palette: refused");
    }
    {
        // The synthetic program sets background pen 1040 with move.w #$00ff, $8f020.
        frontend::Session s;
        if (!open(sets / "bloodbro", s)) return check(false, "bloodbro opens");
        Document doc(s);
        run(doc.game(), 16);
        std::vector<u32> colours = doc.inspect().palette();
        check((colours[1040] & 0xffffff) == 0xffff00, "background pen 1040 yellow");
        colours[1040] = 0x00ff00;
        colours[5] = 0x808080;  // black, set by nothing
        PaletteResult r;
        check(put_palette(doc, colours, r, error) && r.pens == 2 && r.written == 1 && r.places == 1 &&
                  r.missed == std::vector<int>{5},
              "a pen set by an instruction is found there; one set by nothing is missed");
        doc.game().reset();
        run(doc.game(), 16);
        check((doc.inspect().palette()[1040] & 0xffffff) == 0x00ff00, "the game sets it green now");
    }
    if (fs::exists(sets / "demo")) {
        // The demo program copies its palette from a table.
        frontend::Session s;
        if (!open(sets / "demo", s)) return check(false, "the demo set opens");
        Document doc(s);
        run(doc.game(), 10);
        std::vector<u32> colours = doc.inspect().palette();
        const u32 was = colours[3] & 0xffffff;
        colours[3] = 0x11ee77;  // rounds to 0x11ee77 in 4 bits a channel
        PaletteResult r;
        check(put_palette(doc, colours, r, error) && r.pens == 1 && r.written == 1 && r.places >= 1 && r.missed.empty(),
              "a pen of a row the program copies from a table: the table changes");
        doc.game().reset();
        run(doc.game(), 10);
        check(was != 0x11ee77 && (doc.inspect().palette()[3] & 0xffffff) == 0x11ee77, "the game copies the new colour");
        const fs::path file = tmp / "palette.gpl";
        std::ofstream(file) << palette_gpl(doc.inspect().palette(), "demo");
        doc.undo();
        doc.game().reset();
        run(doc.game(), 10);
        check((doc.inspect().palette()[3] & 0xffffff) == was, "undone as one step");
    }
    {
        frontend::Session s;
        if (!open(sets / "exzisus", s)) return check(false, "exzisus opens");
        Document doc(s);
        std::vector<u32> colours = doc.inspect().palette();
        const u8 lv[16] = {0x00, 0x0e, 0x1f, 0x2d, 0x43, 0x51, 0x62, 0x70, 0x8f, 0x9d, 0xae, 0xbc, 0xd2, 0xe0, 0xf1, 0xff};
        colours[10] = 0xffffffu & (static_cast<u32>(lv[15]) << 16 | static_cast<u32>(lv[2]) << 8 | lv[9]);
        PaletteResult r;
        const bool ok = put_palette(doc, colours, r, error);
        doc.sync();
        check(ok && r.pens == 1 && r.written == 1 && (s.set.region("proms")[10] & 15) == 15 &&
                  (s.set.region("proms")[0x40a] & 15) == 2 && (s.set.region("proms")[0x80a] & 15) == 9,
              "a PROM palette: each colour's 4 bits in its PROM");
        check((doc.inspect().palette()[10] & 0xffffff) == (colours[10] & 0xffffff), "and the board shows it at once");
    }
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

// The database: how what's seen sorts into kinds, the levels scenes group
// into, Blood Bros.' tables, and a scan of sets it can't play.
void catalog(const fs::path &sets) {
    std::printf("catalog\n");
    using K = editor::CatalogEntry::Kind;
    using H = CatalogTable::Holds;
    auto kind = [](H holds, int hits, int points, int half_w, int half_h) {
        CatalogTable t;
        t.holds = holds;
        editor::CatalogEntry e;
        e.hits = hits;
        e.points = points;
        e.half_w = half_w;
        e.half_h = half_h;
        return editor::kind_of(t, e);
    };
    check(kind(H::Enemies, 1, 100, 10, 24) == K::Enemy, "hits and points: an enemy");
    check(kind(H::Enemies, 99, 100, 24, 24) == K::Npc && kind(H::Enemies, 0, 0, 12, 22) == K::Npc &&
              kind(H::Enemies, 16, 0, 16, 16) == K::Npc,
          "99 hits and more, none, or no points: a person or an animal");
    check(kind(H::Enemies, 0, 0, 0, 0) == K::Effect, "no box: an effect");
    check(kind(H::Shots, -1, 0, 0, 0) == K::Weapon && kind(H::Thrown, -1, 200, 0, 0) == K::Weapon,
          "shots, and what is fired and thrown: weapons");
    check(kind(H::Falling, -1, 0, 0, 0) == K::Item, "what falls: an item");
    check(editor::stage_of("2-3") == "2" && editor::stage_of("ending") == "ending", "scenes group by their stage");

    frontend::Session s;
    if (!open(sets / "bloodbro", s)) return check(false, "set opens");
    const std::vector<CatalogTable> tables = s.game->inspect()->catalog_tables();
    bool apart = tables.size() == 5 && tables[0].holds == H::Enemies;
    for (size_t a = 0; a < tables.size(); ++a)
        for (size_t b = a + 1; b < tables.size(); ++b) {
            const u32 a_end = tables[a].base + tables[a].stride * static_cast<u32>(tables[a].count);
            const u32 b_end = tables[b].base + tables[b].stride * static_cast<u32>(tables[b].count);
            apart = apart && (a_end <= tables[b].base || b_end <= tables[a].base);
        }
    check(apart, "Blood Bros.: five tables, the enemies first, none over another");

    auto scan_error = [](const romset::LoadedSet &set) {
        editor::CatalogScan scan(set);
        while (!scan.finished()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return scan.error();
    };
    check(scan_error(s.set) == "no scenes found in the program", "a Blood Bros. program with no scenes: none to play");
    frontend::Session c;
    if (!open(sets / "cabal", c)) return check(false, "set opens");
    check(scan_error(c.set) == "the database knows only Blood Bros. for now", "Cabal: no tables to watch");
}

// A scene's objects whole (scene_objects), on a board of its own: 16-pixel
// tiles, code 1 opaque and code 0 not; an opaque background and a
// foreground over it.
class Scene : public Inspect {
public:
    std::vector<SceneInfo> scene{SceneInfo{}};
    std::vector<ObjectLook> looks;
    std::vector<GfxBank> gfx_banks() const override {
        GfxBank b;
        b.layout.width = b.layout.height = 16;
        b.layout.planes = 4;
        b.count = 2;
        GfxBank bg = b;
        bg.transparent = -1;
        return {bg, b, b};  // background, foreground, sprites
    }
    std::vector<u32> palette() const override { return std::vector<u32>(16, 0x123456); }
    void graphics_changed() override {}
    std::vector<TileLayer> tile_layers() const override {
        return {{"Background", 0, 32, 16, 16, 0, 16}, {"Foreground", 1, 32, 16, 16, 0, 16}};
    }
    Cell cell(int, int, int) const override { return {1, 2}; }
    void set_cell(int, int, int, const Cell &) override {}
    std::vector<SpriteInfo> sprites() const override { return {}; }
    const std::vector<SceneInfo> &scenes() const override { return scene; }
    std::vector<ObjectLook> object_looks(int) const override { return looks; }

    // A sprite of w x h opaque tiles at (x, y).
    static SpriteInfo sprite(int index, int x, int y, int w, int h) {
        SpriteInfo s;
        s.index = index;
        s.bank = 2;
        s.x = x;
        s.y = y;
        s.w = w;
        s.h = h;
        s.tiles.assign(static_cast<size_t>(w * h), 1);
        return s;
    }
    void add(int type, ObjectLook l) {
        SceneObject o;
        o.type = type;
        o.half_w.value = l.half_w;
        o.half_h.value = l.half_h;
        scene[0].objects.push_back(o);
        l.here = true;
        looks.push_back(std::move(l));
    }
};

void objects() {
    std::printf("objects\n");
    Scene s;
    auto cells = [](int layer, int c0, int r0, int c1, int r1) {
        ObjectLook l;
        l.layer = layer;
        for (int r = r0; r <= r1; ++r)
            for (int c = c0; c <= c1; ++c) l.cells.push_back({c, r});
        return l;
    };
    // A building in the foreground: 4 x 4 cells from (2, 2), on the
    // picture at (32, 16) (the map's row 1 is its line 0).
    ObjectLook building = cells(1, 2, 2, 5, 5);
    building.half_w = building.half_h = 32;
    s.add(4, building);
    s.add(3, cells(0, 3, 3, 4, 3));  // behind its windows
    ObjectLook railing;
    railing.sprites = {Scene::sprite(5, 40, 24, 2, 1)};
    s.add(1, railing);
    // A barrel half in front of it (and another one elsewhere), and a
    // windmill in it: frames with boxes of their own.
    auto framed = [](int index, int x, int y, int w, int h) {
        ObjectLook l;
        l.sprites = {Scene::sprite(index, x, y, w, h)};
        l.half_w = 8;
        l.half_h = 8;
        return l;
    };
    s.add(2, framed(3, 40, 64, 1, 2));
    s.add(2, framed(9, 200, 100, 1, 2));
    s.add(6, framed(1, 64, 32, 1, 1));
    ObjectLook gone;
    s.add(7, gone);
    s.looks.back().here = false;
    ObjectLook zone;
    zone.x = 150;
    zone.y = 150;
    zone.half_w = zone.half_h = 4;
    s.add(8, zone);  // nothing to show

    const std::vector<CatalogObject> o = scene_objects(s, 0, [](int, u32 code, u8 *pens) {
        std::fill(pens, pens + 256, static_cast<u8>(code ? 1 : 15));
    });
    check(o.size() == 4, "the building, the barrels, the windmill, the box (an object gone: none)");
    if (o.size() != 4) return;
    check(o[0].parts.size() == 3 && o[0].parts[0].type == 4 && o[0].parts[1].type == 3 && o[0].parts[2].type == 1,
          "the building, with what's in it: behind its windows, its railing");
    check(o[0].sprites.size() == 19 && o[0].sprites[0].bank == 2 && o[0].sprites[1].bank == 1 && o[0].sprites[18].bank == 0,
          "drawn whole, the first on top: the railing, the foreground's cells, the background's");
    check(o[0].sprites[1].x == 80 && o[0].sprites[1].y == 64 && o[0].sprites[16].x == 32 && o[0].sprites[16].y == 16 &&
              o[0].sprites[1].colour == 2,
          "a cell where the picture has it, in its colour");
    check(o[0].palette.size() == 16, "in the colours of the time");
    check(o[1].parts.size() == 1 && o[1].parts[0].type == 2 && o[1].count == 2, "a barrel in front: on its own, two alike");
    check(o[2].parts.size() == 1 && o[2].parts[0].type == 6, "a frame with a box of its own in it: on its own");
    check(o[3].parts.size() == 1 && o[3].parts[0].type == 8 && o[3].sprites.empty(), "a box showing nothing");
}

// Blood Bros.' aids for the agent, and pokes into its work RAM.
void aids(const fs::path &sets) {
    std::printf("aids\n");
    frontend::Session s;
    if (!open(sets / "bloodbro", s)) return check(false, "set opens");
    Inspect &ins = *s.game->inspect();
    check(frontend::Agent(*s.game).usable(), "Blood Bros.: the agent can play");
    const PlayAids aids = ins.play_aids();
    check(aids.lives == 0x8086c && aids.shield == 0x80821 && aids.shield_bits == 0x02 && aids.shield_time == 0x80825 &&
              aids.aim_x == 0x80898 && aids.aim_y == 0x8089c && aids.bomb == kButton3 && aids.no_kill == 99,
          "Blood Bros.: player 1's lives, shield and crosshair, dynamite, what can't be killed");
    const RamView r = ins.work_ram();
    check(ins.poke(0x8086c, 7) && ins.poke(0x8086d, 9) && r.byte(0x8086c) == 7 && r.byte(0x8086d) == 9,
          "poke: a byte of a word, either half");
    check(!ins.poke(0x7ffff, 1) && !ins.poke(0x80000 + 2 * static_cast<u32>(r.words.size()), 1), "poke: only work RAM");
}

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
    pictures(sets);
    palettes(sets, tmp);
    catalog(sets);
    objects();
    aids(sets);
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
