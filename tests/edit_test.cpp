// SPDX-License-Identifier: GPL-3.0-or-later
// Checks the editor's model on the synthetic sets the board tests write
// (argument: the folder holding cabal/, toki/, bloodbro/ and exzisus/):
// every board's tile banks, tilemaps and sprites as the editor sees them,
// tile edits with undo, program ROM bytes, patches saved, loaded and applied
// at start (with the mod's name and version), ROM files written back out
// (inverted ones too, and in a zip), PNG pictures in and out, and pictures
// of blocks, sheets, sprites and the palette written back (the palette into
// the ROMs: a table the demo set's program copies, an instruction, PROMs).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#include "editor/catalog.h"
#include "editor/document.h"
#include "editor/picture.h"
#include "editor/texts.h"
#include "editor/sounds.h"
#include "frontend/agent.h"
#include "frontend/controls.h"
#include "frontend/png.h"
#include "romset/crc32.h"
#include "romset/patch.h"
#include "romset/zip.h"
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

    // A tile edited is decoded alone (Inspect::tile_changed()): the game's
    // picture is the one it draws with all its graphics decoded again. The
    // tile is put on a layer, the frame run from the same state each time.
    bool alone = true, undone = true;
    int shown = 0;
    const auto picture = [&](const std::vector<u8> &state) {
        doc.game().load_state(state);
        run(doc.game(), 1);
        const VideoInfo v = doc.game().video();
        return std::vector<u32>(doc.game().frame(), doc.game().frame() + static_cast<size_t>(v.width) * v.height);
    };
    for (int l = 0; l < static_cast<int>(doc.inspect().tile_layers().size()); ++l) {
        const TileLayer layer = doc.inspect().tile_layers()[static_cast<size_t>(l)];
        const GfxBank &bank = banks[static_cast<size_t>(layer.bank)];
        const u32 code = std::min<u32>(bank.count - 1, 5);
        const int col = std::min(layer.cols - 1, 6), row = std::min(layer.rows - 1, 6);
        const Cell old = doc.inspect().cell(l, col, row);
        doc.inspect().set_cell(l, col, row, {code, 0});
        std::vector<u8> state;
        if (!doc.game().save_state(state)) continue;
        const std::vector<u32> before = picture(state);
        const size_t n = static_cast<size_t>(bank.layout.width) * bank.layout.height;
        std::vector<u8> pens(n), pattern(n);
        doc.read_tile(layer.bank, code, pens.data());
        for (size_t i = 0; i < n; ++i) pattern[i] = static_cast<u8>((pens[i] + 1 + i % 3) & ((1u << bank.layout.planes) - 1));
        doc.write_tile(layer.bank, code, pattern.data());
        doc.sync();
        const std::vector<u32> edited = picture(state);
        doc.inspect().graphics_changed();
        alone &= picture(state) == edited;
        shown += edited != before;
        doc.undo();
        doc.sync();
        undone &= picture(state) == before;
        doc.game().load_state(state);
        doc.inspect().set_cell(l, col, row, old);
    }
    check(alone, "a tile edited, decoded alone: the picture of all the graphics decoded again");
    check(undone, "and undone, the picture before");
    // (A board that decodes all its graphics each time has nothing to tell apart.)
    check(shown > 0 || !doc.inspect().tile_changed(0, 0), "the edited tile was on the screen");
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
// A text as typed and back (the Texts window).
void text_typing() {
    std::printf("texts: typed\n");
    const std::vector<u8> bytes = {0x00, 'A', '{', ' ', 0x0c, 0xa1, '}'};
    const std::string typed = text_typed(bytes);
    check(typed == "{0}A{7b} {c}{a1}{7d}", "colours as {0}-{f}, braces and others by their codes");
    std::vector<u8> back;
    std::string error;
    check(text_bytes(typed, back, error) && back == bytes, "and back");
    check(text_bytes("{A}{0F}x", back, error) && back == std::vector<u8>{0x0a, 0x0f, 'x'}, "capitals too");
    check(!text_bytes("\xc5\x9f", back, error), "a letter not in ASCII: refused");
    check(!text_bytes("{ff}", back, error) && !text_bytes("{g}", back, error) && !text_bytes("{123}", back, error) &&
              !text_bytes("{1", back, error),
          "the end mark, and braces round no code: refused");
}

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

    // The board looks at its program again after such an edit
    // (Inspect::bytes_changed()): a scene table written into the program is
    // found, a byte of it changed shows, undone it is as before.
    const u32 code = at - 0x400, table = code + 0x40, routines = code + 0x80, setup = code + 0xc0;
    std::vector<u8> bytes;
    const auto words = [&](u32 where, std::initializer_list<u32> w) {
        bytes.clear();
        for (u32 v : w) {
            bytes.push_back(static_cast<u8>(v >> 8));
            bytes.push_back(static_cast<u8>(v));
        }
        doc.write_bytes("maincpu", where, bytes);
    };
    check(doc.inspect().scenes().empty(), "no scenes in the program yet");
    doc.sync();
    doc.begin_edit();
    words(code, {0x4e71, 0x41f9, table >> 16, table & 0xffff, 0x41f0, 0x0000, 0x13d8, 0x0008, 0x5c29, 0x4e71});
    words(code + 0x20, {0x41f9, routines >> 16, routines & 0xffff, 0x2070, 0x0000, 0x4e90, 0x4e75});
    words(table, {0x1108, 0x20b8, 0x9000, 0, 0x120c, 0x18c0, 0x9000, 0, 0});  // 1-1, 1-2, the end
    words(routines, {setup >> 16, setup & 0xffff, setup >> 16, setup & 0xffff});
    words(setup, {0x4e75});
    // (The routines that copy a map to a layer: the program is known by them.)
    words(code + 0x100, {0x43f9, 0x0008, 0xc000, 0x3e3c, 0x000f, 0x3c3c, 0x000f, 0x4e75});
    words(code + 0x120, {0x43f9, 0x0008, 0xd000, 0x3e3c, 0x000f, 0x3c3c, 0x000f, 0x4e75});
    doc.end_edit();
    check(doc.sync(), "an edit of the program: the board is told");
    const std::vector<SceneInfo> found = doc.inspect().scenes();
    check(found.size() == 2 && found[0].enemies == 8 && found[1].enemies == 12, "it finds the scenes written into it");
    if (found.size() == 2 && found[0].gauge) {
        const u8 gauge[1] = {0x15};
        doc.write_bytes("maincpu", found[0].gauge.address, gauge);
        check(doc.sync() && doc.inspect().scenes()[0].enemies == 0x15, "a byte of a scene changed: the scene has it");
        doc.undo();
        check(doc.sync() && doc.inspect().scenes()[0].enemies == 8, "undone: as it was");
    }
    doc.undo();
    check(doc.sync() && doc.inspect().scenes().empty(), "the table undone: no scenes");
    check(!doc.sync(), "nothing edited: nothing to tell the board");
}

// Controls by name for players 1 to 6; a state keeps players 1 and 2 as before.
void controls() {
    std::printf("controls: six players\n");
    Inputs in;
    check(frontend::press(in, "p6_b1") && frontend::press(in, "coin6") && frontend::press(in, "start4") &&
              frontend::press(in, "p1_up") && in.player[5] == (kButton1 | kCoin) && in.player[3] == kStart &&
              in.player[0] == kUp,
          "p6_b1, coin6, start4, p1_up");
    check(!frontend::press(in, "p7_b1") && !frontend::press(in, "coin7") && !frontend::press(in, "start0") &&
              !frontend::press(in, "p1_b4"),
          "no player 7, no button 4");
    std::vector<u8> bytes;
    State st(bytes);
    in.state(st);
    check(bytes.size() == 2 * 4 + 1 + 4 * 4, "a state's inputs: players 1 and 2, service, trackballs (as before)");
}

// Native mode: the program and sprite regions grown past the PCB's, an edit
// that undoes; drawn into and written past the PCB's ROMs; a patch only.
void native(const fs::path &roms, const fs::path &tmp) {
    std::printf("bloodbro: native mode\n");
    frontend::Session s;
    if (!open(roms, s)) return check(false, "set opens");
    Document doc(s);
    int bank = -1;
    for (size_t i = 0; i < doc.banks().size(); ++i)
        if (doc.banks()[i].region == "sprites") bank = static_cast<int>(i);
    if (bank < 0) return check(false, "a sprite bank");
    const size_t program = doc.region("maincpu").size(), sprites = doc.region("sprites").size();
    const u32 tiles = doc.banks()[static_cast<size_t>(bank)].count;
    check(!doc.native() && doc.native_room().size() == 2, "off when opened; room in two regions");
    std::string error;
    ScriptWrites six;
    check(doc.inspect().players() == 2 && !doc.inspect().set_players(6, {}, 0x80000, six, error) &&
              error.find("native mode") != std::string::npos && six.writes.empty() &&
              !doc.inspect().set_players(3, {}, 0x80000, six, error),
          "players: two, not six without native mode, never three");
    check(doc.set_native(true, error) && doc.native() && doc.modified(), "on: an edit");
    check(!doc.inspect().set_players(4, {}, 0x100000, six, error) && six.writes.empty(),
          "four players: refused where the program's places aren't");
    std::printf("      (%s)\n", error.c_str());
    check(doc.region("maincpu").size() == 0x200000 && doc.region("sprites").size() == 0x200000 &&
              doc.region("maincpu")[0x1fffff] == 0xff,
          "the program and the sprites grown to 2 MB, 0xff");
    const u32 more = doc.banks()[static_cast<size_t>(bank)].count;
    check(more == 0x4000 && more > tiles, "16384 sprite tiles");
    std::vector<u8> pens(256, 3), back(256);
    doc.write_tile(bank, 0x2005, pens.data());
    doc.read_tile(bank, 0x2005, back.data());
    check(back == pens, "a tile past the PCB's drawn");
    const u8 code[4] = {0x4e, 0x71, 0x4e, 0x75};
    doc.write_bytes("maincpu", 0x100000, code);
    check(doc.region("maincpu")[0x100001] == 0x71, "bytes past the PCB's program written");
    check(!doc.export_rom_files(tmp / "native-files", error), "no ROM files (no EPROMs hold it)");
    const fs::path zip = tmp / "bloodbro-native.zip";
    check(doc.save_rom_zip(zip, error), "a ROM zip");
    {
        romset::ZipArchive z;
        std::vector<std::string> names;
        if (z.open(zip, error))
            for (const auto &e : z.entries()) names.push_back(e.name);
        const auto has = [&](const char *n) { return std::find(names.begin(), names.end(), n) != names.end(); };
        check(has("maincpu.native") && has("sprites.native"), "with the room past the PCB's as .native files");
        frontend::Session from_zip;
        if (open(zip, from_zip, {}, "bloodbro")) {
            Document again(from_zip);
            std::vector<u8> read(256);
            again.read_tile(bank, 0x2005, read.data());
            check(again.native() && again.region("maincpu").size() == 0x200000 && read == pens &&
                      again.region("maincpu")[0x100003] == 0x75 && !again.modified(),
                  "the zip opens grown, with the edits, in native mode");
            check(!again.set_native(false, error) && again.native(), "and can't leave it: its own files are native");
        } else {
            check(false, "the zip opens");
        }
    }
    const romset::Patch p = doc.patch();
    size_t run_bytes = 0;
    for (const romset::RegionPatch &rp : p.regions)
        for (const romset::PatchRun &r : rp.runs) run_bytes += r.bytes.size();
    check(p.native() && p.regions.size() == 2 && run_bytes < 0x400, "the patch: grown regions, the edits only");
    const fs::path file = tmp / "native.tadpatch";
    check(doc.save_patch(file, error), "saved as a patch");
    {
        frontend::Session patched;
        if (open(roms, patched, {file})) {
            Document again(patched);
            std::vector<u8> read(256);
            again.read_tile(bank, 0x2005, read.data());
            check(again.native() && read == pens && again.region("maincpu")[0x100003] == 0x75,
                  "the patch loads the set grown, with the edits");
            check(!again.modified(), "and isn't an edit then");
        } else {
            check(false, "the set opens with the patch");
        }
    }
    check(!doc.set_native(false, error) && doc.native(), "off refused while the room holds edits");
    doc.undo();
    doc.undo();
    check(doc.set_native(false, error) && !doc.native() && doc.region("maincpu").size() == program &&
              doc.region("sprites").size() == sprites && doc.banks()[static_cast<size_t>(bank)].count == tiles,
          "off: the PCB's sizes again");
    doc.undo();
    check(doc.native() && doc.region("sprites").size() == 0x200000, "undone: on again");
    doc.redo();
    doc.undo();
    doc.undo();
    check(!doc.native() && doc.patch().empty(), "all undone: off, nothing to patch");
    doc.redo();
    doc.read_tile(bank, 0x2005, back.data());
    check(doc.native() && back == std::vector<u8>(256, 15), "redone: on, its room empty (pen 15)");
    doc.redo();
    check(!doc.native(), "and off");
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
    // In cells of 2 x 2 tiles down their columns: tile 97 is under 96, 98
    // right of it; and with an order of their own. Each tile marked first.
    doc.begin_edit();
    for (u32 i = 0; i < 8; ++i) {
        std::vector<u8> pens(16 * 16);
        doc.read_tile(3, 96 + i, pens.data());
        pens[i] = static_cast<u8>(i + 1);
        pens[255 - i] = static_cast<u8>(8 - i);
        doc.write_tile(3, 96 + i, pens.data());
    }
    doc.end_edit();
    p = sheet_picture(doc, 3, 96, 8, 2, 0, pen, {2, 2, true, {}});
    const Picture by_tile = sheet_picture(doc, 3, 96, 8, 8, 0, pen);
    const auto same_tile = [&](const Picture &a, int ax, int ay, int tile) {
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                if (a.px[static_cast<size_t>(ay + y) * a.w + ax + x] != by_tile.px[static_cast<size_t>(y) * by_tile.w + tile * 16 + x])
                    return false;
        return true;
    };
    check(!same_tile(by_tile, 16, 0, 2) && !same_tile(by_tile, 0, 0, 3), "(those tiles aren't all alike)");
    check(p.w == 64 && p.h == 32 && same_tile(p, 0, 16, 1) && same_tile(p, 16, 0, 2) && same_tile(p, 32, 0, 4),
          "a sheet in cells of 2 x 2 down columns, two a row");
    p = sheet_picture(doc, 3, 96, 8, 2, 0, pen, {2, 2, false, {3, 2, 1, 0}});
    check(same_tile(p, 0, 0, 3) && same_tile(p, 16, 16, 0) && same_tile(p, 32, 0, 7), "... and in an order of their own");
    p.px[(16 + 2) * 64 + 16 + 2] = opaque(12);  // cell 0, its bottom right: tile 96
    check(put_sheet_picture(doc, 3, 96, 8, 2, 0, p, pen, r, error, {2, 2, false, {3, 2, 1, 0}}) && r.tiles == 1,
          "back, into the tile at that place");
    doc.read_tile(3, 96, back.data());
    check(back[2 * 16 + 2] == 12, "that tile");
    doc.undo();
    doc.undo();  // the marks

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

// A GIF read as a viewer reads it: its global colours, its frames' delays
// and pixels (LZW, the code size growing as the table fills, cleared at
// 4096 codes), each pixel 0 where it's see-through.
struct GifRead {
    int w = 0, h = 0;
    bool loops = false;
    std::vector<u32> colours;
    std::vector<int> delays;
    std::vector<std::vector<u32>> frames;
};

std::vector<u8> lzw_decode(const std::vector<u8> &data, int min_code, size_t want) {
    const u32 clear = 1u << min_code, end = clear + 1;
    std::vector<std::vector<u8>> dict;
    std::vector<u8> out, prev;
    int size = min_code + 1;
    size_t bit = 0;
    auto reset = [&] {
        dict.assign(clear + 2, {});
        for (u32 i = 0; i < clear; ++i) dict[i] = {static_cast<u8>(i)};
        size = min_code + 1;
        prev.clear();
    };
    reset();
    while (bit + static_cast<size_t>(size) <= data.size() * 8) {
        u32 code = 0;
        for (int i = 0; i < size; ++i, ++bit) code |= ((data[bit / 8] >> (bit % 8)) & 1u) << i;
        if (code == clear) {
            reset();
            continue;
        }
        if (code == end) break;
        std::vector<u8> entry;
        if (code < dict.size() && code != clear && code != end) entry = dict[code];
        else if (code == dict.size() && !prev.empty()) {
            entry = prev;
            entry.push_back(prev[0]);
        } else {
            return {};  // a code the table hasn't got
        }
        out.insert(out.end(), entry.begin(), entry.end());
        if (!prev.empty() && dict.size() < 4096) {
            std::vector<u8> e = prev;
            e.push_back(entry[0]);
            dict.push_back(std::move(e));
            if (dict.size() == (1u << size) && size < 12) ++size;
        }
        prev = std::move(entry);
    }
    if (out.size() != want) return {};
    return out;
}

bool read_gif(const fs::path &path, GifRead &g) {
    std::ifstream f(path, std::ios::binary);
    const std::vector<u8> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    size_t at = 0;
    auto le16 = [&](size_t k) { return k + 2 <= b.size() ? b[k] | b[k + 1] << 8 : 0; };
    if (b.size() < 13 || std::string(b.begin(), b.begin() + 6) != "GIF89a") return false;
    g.w = le16(6), g.h = le16(8);
    if (!(b[10] & 0x80)) return false;
    const size_t table = size_t{2} << (b[10] & 7);
    at = 13;
    if (at + 3 * table > b.size()) return false;
    for (size_t i = 0; i < table; ++i, at += 3) g.colours.push_back(u32{b[at]} << 16 | u32{b[at + 1]} << 8 | b[at + 2]);
    auto blocks = [&](std::vector<u8> *into) {
        while (at < b.size() && b[at]) {
            const size_t len = b[at++];
            if (into) into->insert(into->end(), b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(std::min(at + len, b.size())));
            at += len;
        }
        ++at;
    };
    bool clear_bg = false, transparent = false;
    int delay = 0;
    while (at < b.size()) {
        const u8 kind = b[at++];
        if (kind == 0x3b) return true;
        if (kind == 0x21 && at < b.size()) {
            const u8 label = b[at++];
            if (label == 0xff && at + 12 <= b.size() && std::string(b.begin() + static_cast<std::ptrdiff_t>(at) + 1, b.begin() + static_cast<std::ptrdiff_t>(at) + 12) == "NETSCAPE2.0")
                g.loops = true;
            if (label == 0xf9 && at + 5 <= b.size()) {
                clear_bg = ((b[at + 1] >> 2) & 7) == 2;
                transparent = b[at + 1] & 1;
                delay = le16(at + 2);
            }
            blocks(nullptr);
        } else if (kind == 0x2c) {
            if (le16(at) || le16(at + 2) || le16(at + 4) != g.w || le16(at + 6) != g.h || b[at + 8]) return false;
            at += 9;
            const int min_code = at < b.size() ? b[at++] : 0;
            std::vector<u8> data;
            blocks(&data);
            const std::vector<u8> idx = lzw_decode(data, min_code, static_cast<size_t>(g.w) * static_cast<size_t>(g.h));
            if (idx.empty() || !clear_bg || !transparent) return false;
            std::vector<u32> px;
            for (u8 i : idx) px.push_back(i ? 0xff000000u | g.colours[i] : 0);
            g.frames.push_back(std::move(px));
            g.delays.push_back(delay);
        } else {
            return false;
        }
    }
    return false;
}

void gif(const fs::path &tmp) {
    std::printf("gif\n");
    // Two small frames: see-through, three colours, delays in 1/100 s.
    std::vector<frontend::GifFrame> two = {{{0, 0xffff0000, 0xff00ff00, 0xff0000ff, 0, 0xffff0000}, 5},
                                           {{0xff0000ff, 0, 0, 0, 0xff00ff00, 0x80ff0000}, 1}};
    GifRead g;
    check(frontend::write_gif(tmp / "a.gif", 3, 2, two) && read_gif(tmp / "a.gif", g), "a GIF written and read");
    check(g.w == 3 && g.h == 2 && g.loops && g.frames.size() == 2 && g.delays == std::vector<int>{5, 2},
          "its size, looping, each frame's delay (2 at least: viewers slow a shorter one)");
    if (g.frames.size() == 2)
        check(g.frames[0] == two[0].pixels &&
                  g.frames[1] == std::vector<u32>{0xff0000ff, 0, 0, 0, 0xff00ff00, 0xffff0000},
              "each frame's pixels, see-through ones 0 (any alpha but 0 opaque)");
    // A frame of more codes than the table holds (4096): cleared on the way.
    std::vector<frontend::GifFrame> big(1);
    u32 seed = 1;
    for (int i = 0; i < 160 * 120; ++i) {
        seed = seed * 1103515245u + 12345u;
        big[0].pixels.push_back((seed >> 16) % 7 ? 0xff000000u | ((seed >> 8) % 200) * 0x010203u : 0);
    }
    GifRead gb;
    check(frontend::write_gif(tmp / "b.gif", 160, 120, big) && read_gif(tmp / "b.gif", gb) && gb.frames.size() == 1 &&
              gb.frames[0] == big[0].pixels,
          "200 colours in noise: the table cleared and grown again, every pixel back");
    // More colours than a GIF has: made coarser, each close to its own.
    std::vector<frontend::GifFrame> many(1);
    for (u32 i = 0; i < 1024; ++i) many[0].pixels.push_back(0xff000000u | i * 0x3f1u);
    GifRead gm;
    bool close = frontend::write_gif(tmp / "c.gif", 32, 32, many) && read_gif(tmp / "c.gif", gm) && gm.frames.size() == 1;
    for (size_t i = 0; close && i < 1024; ++i)
        for (int sh : {0, 8, 16})
            close &= std::abs(static_cast<int>((gm.frames[0][i] >> sh) & 0xff) - static_cast<int>((many[0].pixels[i] >> sh) & 0xff)) < 64;
    check(close && gm.colours.size() <= 256, "1024 colours: 255 at most, each pixel near its own");
    check(!frontend::write_gif(tmp / "d.gif", 3, 2, {}) && !frontend::write_gif(tmp / "d.gif", 3, 2, {{{1, 2}, 2}}),
          "no frames, or a frame of the wrong size: none written");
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

// A scene's objects (scene_objects), on a board of its own that tells
// them as its program has them: one for each record, alike ones counted
// once, in the scene's colours.
class Scene : public Inspect {
public:
    std::vector<SceneInfo> scene{SceneInfo{}};
    std::vector<ObjectLook> looks;
    std::vector<u32> colours;  // the scene's palette, as its setup sets it
    std::vector<GfxBank> gfx_banks() const override { return {}; }
    std::vector<u32> palette() const override { return std::vector<u32>(16, 0x123456); }
    void graphics_changed() override {}
    std::vector<TileLayer> tile_layers() const override { return {}; }
    Cell cell(int, int, int) const override { return {}; }
    void set_cell(int, int, int, const Cell &) override {}
    std::vector<SpriteInfo> sprites() const override { return {}; }
    const std::vector<SceneInfo> &scenes() const override { return scene; }
    std::vector<ObjectLook> object_looks(int) const override { return looks; }
    std::vector<u32> scene_palette(int) const override { return colours; }

    // A sprite of one tile at (x, y).
    static SpriteInfo sprite(int x, int y, u32 code) {
        SpriteInfo s;
        s.bank = 1;
        s.x = x;
        s.y = y;
        s.tiles = {code};
        return s;
    }
    void add(int type, int hp, int layer, std::vector<std::vector<SpriteInfo>> states, u32 record) {
        SceneObject o;
        o.type = type;
        o.record = record;
        o.hp.value = hp;
        o.half_w.value = o.half_h.value = 8;
        o.tiles = layer >= 0;
        scene[0].objects.push_back(o);
        ObjectLook l;
        l.layer = layer;
        l.states = std::move(states);
        looks.push_back(std::move(l));
    }
};

void objects() {
    std::printf("objects\n");
    Scene s;
    using S = Scene;
    // A building of two cells in the foreground, as set up and broken; the
    // same in the background; two barrels alike but where they stand, a
    // third harder to break; a box with nothing of its own to show.
    s.add(4, 3, 1, {{S::sprite(32, 16, 5), S::sprite(48, 16, 6)}, {S::sprite(32, 16, 7), S::sprite(48, 16, 6)}}, 0x6292);
    s.add(4, 3, 0, {{S::sprite(32, 16, 5), S::sprite(48, 16, 6)}, {S::sprite(32, 16, 7), S::sprite(48, 16, 6)}}, 0x62a8);
    s.add(2, 1, -1, {{S::sprite(20, 168, 9)}, {S::sprite(20, 168, 10)}}, 0x67e4);
    s.add(2, 1, -1, {{S::sprite(52, 168, 9)}, {S::sprite(52, 168, 10)}}, 0x67fe);
    s.add(2, 2, -1, {{S::sprite(90, 168, 9)}, {S::sprite(90, 168, 10)}}, 0x6818);
    s.add(3, 1, -1, {}, 0x6830);

    std::vector<CatalogObject> o = scene_objects(s, 0);
    check(o.size() == 5, "one for each record but alike ones: the buildings, two kinds of barrel, the box");
    if (o.size() == 5) {
        check(o[0].object.record == 0x6292 && o[0].layer == 1 && o[0].states.size() == 2 && o[0].states[1][0].tiles[0] == 7,
              "the building: in the foreground, as set up and as its step leaves it");
        check(o[1].object.record == 0x62a8 && o[1].layer == 0 && o[0].count == 1, "the same in another layer: another");
        check(o[2].object.record == 0x67e4 && o[2].count == 2 && o[3].object.record == 0x6818 && o[3].count == 1,
              "barrels alike but where they stand: once, two of them; one as hard to break no more");
        check(o[4].states.empty() && o[4].object.type == 3, "a box with nothing to show: kept");
        check(o[0].palette.size() == 16 && o[0].palette[0] == 0x123456, "the scene sets no colours: the palette now");
    }
    s.colours.assign(2048, 0x654321);
    o = scene_objects(s, 0);
    check(!o.empty() && o[0].palette.size() == 2048 && o[0].palette[0] == 0x654321, "in the colours the scene's setup sets");
    s.looks.pop_back();
    check(scene_objects(s, 0).empty(), "a look missing: none told");
    check(scene_objects(s, 1).empty() && scene_objects(s, -1).empty(), "no such scene: none");
}

// Blood Bros.' aids for the agent, and pokes into its work RAM.
void aids(const fs::path &sets) {
    std::printf("aids\n");
    frontend::Session s;
    if (!open(sets / "bloodbro", s)) return check(false, "set opens");
    Inspect &ins = *s.game->inspect();
    check(frontend::Agent(*s.game).usable(), "Blood Bros.: the agent can play");
    const PlayAids aids = ins.play_aids();
    check(aids.lives == 0x8086c && aids.shield == 0x80821 && aids.shield_bits == 0x03 && aids.shield_time == 0x80825 &&
              aids.in_game == 0x80820 && aids.player2 == 0x6c0 &&
              aids.aim_x == 0x80898 && aids.aim_y == 0x8089c && aids.bomb == kButton3 && aids.no_kill == 99,
          "Blood Bros.: player 1's lives, the shield (both players), crosshair, dynamite, what can't be killed");
    const RamView r = ins.work_ram();
    check(ins.poke(0x8086c, 7) && ins.poke(0x8086d, 9) && r.byte(0x8086c) == 7 && r.byte(0x8086d) == 9,
          "poke: a byte of a word, either half");
    check(!ins.poke(0x7ffff, 1) && !ins.poke(0x80000 + 2 * static_cast<u32>(r.words.size()), 1), "poke: only work RAM");
}

// The Sounds window's WAV out: music for the length asked for, an effect
// until it has been quiet (the synthetic sound program's tone never is: 30
// seconds); the other boards have no sound list or test.
void sounds(const fs::path &sets) {
    std::printf("sounds\n");
    frontend::Session s;
    if (!open(sets / "bloodbro", s)) return check(false, "set opens");
    const Inspect &ins = *s.game->inspect();
    const std::vector<SoundInfo> list = ins.sounds();
    check(list.size() == 3 && unused(list[0]), "the table's sounds, none asked for by the program");
    if (list.size() != 3) return;
    int rate = 0;
    const std::vector<s16> music = sound_audio(ins, list[2], 2.0, rate);
    check(rate > 0 && music.size() == static_cast<size_t>(2.0 * rate), "music: the length asked for");
    const std::vector<s16> effect = sound_audio(ins, list[0], 2.0, rate);
    check(effect.size() >= static_cast<size_t>(30 * rate) && effect.size() <= static_cast<size_t>(30.3 * rate),
          "an effect that never goes quiet: 30 seconds");
    frontend::Session c;
    if (open(sets / "cabal", c)) {
        check(c.game->inspect()->sounds().empty() && !c.game->inspect()->sound_test(), "Cabal: no sound list yet");
        check(sound_audio(*c.game->inspect(), list[2], 2.0, rate).empty() && rate == 0, "no sound test: no audio");
    }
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
    native(sets / "bloodbro", tmp);
    controls();
    text_typing();
    exzisus(sets / "exzisus", tmp);
    png(tmp);
    gif(tmp);
    pictures(sets);
    palettes(sets, tmp);
    catalog(sets);
    objects();
    aids(sets);
    sounds(sets);
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
