// SPDX-License-Identifier: GPL-3.0-or-later
// Checks CRC-32, inflate, the zip reader and writer, and set loading (with
// made-up data).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "boards/games.h"
#include "romset/crc32.h"
#include "romset/inflate.h"
#include "romset/patch.h"
#include "romset/romset.h"
#include "romset/zip.h"
#include "romset_vectors.h"

using namespace tad;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                \
        }                                                              \
    } while (0)

static std::vector<u8> pattern(size_t n) {
    std::vector<u8> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = (i % 97) ? static_cast<u8>(((i * 7) ^ (i >> 3)) & 0xff) : 0x41;
    return v;
}

int main() {
    const char *check = "123456789";
    CHECK(romset::crc32(std::span(reinterpret_cast<const u8 *>(check), 9)) == 0xcbf43926u);

    std::vector<u8> out;
    CHECK(romset::inflate(kDynamic, out, 5000));
    CHECK(out == pattern(5000));
    CHECK(romset::crc32(out) == kPatternCrc5000);
    const std::string hello = "hello hello hello hello fixed huffman";
    CHECK(romset::inflate(kFixed, out, hello.size()));
    CHECK(std::string(out.begin(), out.end()) == hello);
    std::vector<u8> broken(std::begin(kDynamic), std::begin(kDynamic) + 100);
    CHECK(!romset::inflate(broken, out, 5000));
    // A stream that holds more than the size given stops there.
    CHECK(!romset::inflate(kDynamic, out, 4999));
    CHECK(!romset::inflate(kFixed, out, hello.size() - 1));
    // A size no stream of that length could reach makes no room for itself.
    CHECK(romset::inflate(kFixed, out, hello.size() + (size_t{1} << 40)) && out.size() == hello.size());

    const fs::path dir = fs::temp_directory_path() / "tadrecomp_romset_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path zip_path = dir / "testset.zip";
    {
        std::ofstream f(zip_path, std::ios::binary);
        f.write(reinterpret_cast<const char *>(kZip), sizeof kZip);
    }
    romset::ZipArchive zip;
    std::string error;
    CHECK(zip.open(zip_path, error));
    CHECK(zip.entries().size() == 2);
    for (const auto &e : zip.entries()) {
        auto data = zip.read(e, error);
        CHECK(data.has_value());
        if (data) CHECK(romset::crc32(*data) == e.crc);
    }

    // A made-up set: one plain ROM, one interleaved pair built from the same file.
    static const romset::Region regions[] = {{"main", 600}, {"other", 5000}};
    static const romset::Rom roms[] = {
        {"even.bin", 300, kPatternCrc300, "main", 0, romset::Load::Interleave16},
        {"odd.bin", 300, kPatternCrc300, "main", 1, romset::Load::Interleave16},
        {"big.bin", 5000, kPatternCrc5000, "other", 0},
    };
    static const romset::SetDef set = {"testset", nullptr, "Test", "2026", "nobody", "none", 0, regions, roms};
    romset::LoadedSet loaded;
    auto report = romset::load(set, romset::sources_for(set, zip_path), loaded);
    CHECK(report.ok);
    const auto main = loaded.region("main");
    const auto p300 = pattern(300);
    CHECK(main.size() == 600 && main[0] == p300[0] && main[1] == p300[0] && main[598] == p300[299]);
    CHECK(loaded.region("other").size() == 5000 && loaded.region("other")[4999] == pattern(5000)[4999]);

    // Same set from a folder of loose files with other names: found by CRC.
    const fs::path loose = dir / "loose";
    fs::create_directories(loose);
    {
        auto big = pattern(5000);
        std::ofstream(loose / "renamed1", std::ios::binary).write(reinterpret_cast<char *>(big.data()), 5000);
        auto small = pattern(300);
        std::ofstream(loose / "renamed2", std::ios::binary).write(reinterpret_cast<char *>(small.data()), 300);
    }
    report = romset::load(set, romset::sources_for(set, loose), loaded);
    CHECK(report.ok);

    // Missing file is reported.
    fs::remove(loose / "renamed1");
    report = romset::load(set, romset::sources_for(set, loose), loaded);
    CHECK(!report.ok && report.missing.size() == 1 && report.missing[0] == "big.bin");

    // A zip written, then read: its files and its comment.
    const fs::path written = dir / "written.zip";
    CHECK(romset::write_zip(written, {{"a.bin", pattern(300)}, {"b.bin", {}}}, "a comment", error));
    {
        romset::ZipArchive w;
        CHECK(w.open(written, error) && w.entries().size() == 2);
        if (w.entries().size() == 2) {
            CHECK(w.entries()[0].name == "a.bin" && w.read(w.entries()[0], error) == pattern(300));
            CHECK(w.entries()[1].name == "b.bin" && w.read(w.entries()[1], error)->empty());
        }
        std::ifstream f(written, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(bytes.size() > 9 && bytes.substr(bytes.size() - 9) == "a comment");
    }
    // The same files make the same archive.
    {
        const fs::path again = dir / "again.zip";
        CHECK(romset::write_zip(again, {{"a.bin", pattern(300)}, {"b.bin", {}}}, "a comment", error));
        std::ifstream f1(written, std::ios::binary), f2(again, std::ios::binary);
        CHECK(std::string((std::istreambuf_iterator<char>(f1)), std::istreambuf_iterator<char>()) ==
              std::string((std::istreambuf_iterator<char>(f2)), std::istreambuf_iterator<char>()));
    }

    // A clone's ROMs, edited, in a zip of their own beside its parent's
    // dump (testset.zip): its files are taken, not the parent's.
    static const romset::SetDef clone = {"testclone", "testset", "Test", "2026", "nobody", "none", 0, regions, roms};
    report = romset::load(set, romset::sources_for(set, zip_path), loaded);
    loaded.def = &clone;
    loaded.mutable_region("other")[10] ^= 0xff;
    const fs::path mod = dir / "testclone-mod-1.0.zip";
    CHECK(romset::write_rom_zip(loaded, mod, "", error));
    romset::LoadedSet edited;
    report = romset::load(clone, romset::sources_for(clone, mod), edited);
    CHECK(report.ok && report.wrong_crc.size() == 1 && report.wrong_crc[0] == "big.bin");
    CHECK(edited.region("other").size() == 5000 && edited.region("other")[10] == (pattern(5000)[10] ^ 0xff));
    CHECK(edited.region("main").size() == 600 && edited.region("main")[598] == p300[299]);

    // Which set a dump is, with no file of it as dumped (a mod that changed
    // every file, saved under a name of its own): the set whose files are
    // all there by name and size, under its parent's name too; with one of
    // them gone, still that set, which is the one its load reports.
    {
        const romset::SetDef *japan = find_set("bloodbroja"), *world = find_set("bloodbro");
        CHECK(japan && world);
        std::vector<romset::ZipFile> files;
        for (const romset::Rom &r : japan->roms)
            if (!r.optional) files.push_back({r.name, std::vector<u8>(r.size, static_cast<u8>(files.size() + 1))});
        const fs::path own = dir / "mymod.zip";
        CHECK(romset::write_zip(own, files, "", error));
        CHECK(identify_set(own, "") == japan && identify_set(own, "bloodbro") == japan && identify_set(own, "bloodbroja") == japan);
        files.pop_back();
        CHECK(romset::write_zip(own, files, "", error));
        CHECK(identify_set(own, "bloodbroja") == japan);
    }

    fs::remove_all(dir);
    std::printf(failures ? "romset_test: %d failure(s)\n" : "romset_test: all passed\n", failures);
    return failures ? 1 : 0;
}
