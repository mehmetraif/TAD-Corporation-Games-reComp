// SPDX-License-Identifier: GPL-3.0-or-later
// Checks CRC-32, inflate, the zip reader and writer, and set loading (with
// made-up data).
#include <chrono>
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
#include "video/gfx.h"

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

    // Loose files' CRCs are kept between looks, for files written a while
    // ago. A file changed since (another time of writing) is read again;
    // bytes of another CRC under a kept one (the same size and time) are
    // never given as the dump's; and nothing is kept of a file just written.
    {
        const fs::path kept = dir / "kept";
        fs::create_directories(kept);
        const auto now = fs::file_time_type::clock::now();
        const auto write = [&](const char *name, const std::vector<u8> &bytes, fs::file_time_type time) {
            std::ofstream(kept / name, std::ios::binary)
                .write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            fs::last_write_time(kept / name, time);
        };
        const std::vector<u8> dump = pattern(5000);
        std::vector<u8> other = dump;
        other[10] ^= 0xff;
        const auto holds = [&](u32 crc) {
            romset::FileSource src;
            src.add(kept);
            const std::vector<u32> crcs = src.all_crcs();
            return std::find(crcs.begin(), crcs.end(), crc) != crcs.end();
        };
        const auto loads = [&](bool as_dumped, u8 byte) {
            report = romset::load(set, romset::sources_for(set, kept), loaded);
            return report.ok && report.wrong_crc.empty() == as_dumped && loaded.region("other")[10] == byte;
        };
        write("small.bin", pattern(300), now - std::chrono::hours(2));
        write("big.bin", dump, now - std::chrono::minutes(60));
        CHECK(holds(kPatternCrc5000) && loads(true, dump[10]));
        write("big.bin", other, now - std::chrono::minutes(30));
        CHECK(!holds(kPatternCrc5000) && loads(false, other[10]));
        write("big.bin", dump, now - std::chrono::minutes(20));
        CHECK(holds(kPatternCrc5000) && loads(true, dump[10]));
        write("big.bin", other, now - std::chrono::minutes(20));  // as the kept one: the bytes say
        CHECK(loads(false, other[10]));
        write("big.bin", dump, now + std::chrono::hours(1));  // not written a while ago: not kept
        CHECK(holds(kPatternCrc5000) && loads(true, dump[10]));
        write("big.bin", other, now + std::chrono::hours(1));
        CHECK(!holds(kPatternCrc5000) && loads(false, other[10]));
    }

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

    // Tiles decoded all at once are the tiles decoded one by one: with
    // planes side by side in bytes and tiles on bytes (the boards'), with
    // tiles that don't start on a byte, and with data that ends in a tile.
    {
        gfx::Layout wide = {16, 16, 4, {0, 4, 8, 12}, {}, {}, 16 * 16 * 4 * 2};
        gfx::Layout odd = {8, 8, 3, {0, 1, 2}, {}, {}, 8 * 8 * 3 + 5};
        for (u32 i = 0; i < 16; ++i) wide.x[i] = (i < 8 ? 3 - (i & 3) + 16 * (i / 4) : 1024 + 3 - (i & 3) + 16 * ((i - 8) / 4)), wide.y[i] = i * 32;
        for (u32 i = 0; i < 8; ++i) odd.x[i] = i * 3, odd.y[i] = i * 24;
        std::vector<u8> data(8 * 256 * 7 + 100);
        u32 seed = 12345;
        for (u8 &b : data) b = static_cast<u8>((seed = seed * 1664525 + 1013904223) >> 24);
        for (const gfx::Layout *l : {&wide, &odd}) {
            for (const size_t size : {data.size(), data.size() - 77, size_t{300}}) {
                const std::span<const u8> src(data.data(), size);
                u32 count = static_cast<u32>(size * 8 / l->increment) + 2;  // the last ones past the data
                const std::vector<u8> all = gfx::decode(src, *l, count);
                const size_t area = static_cast<size_t>(l->width * l->height);
                std::vector<u8> one(area);
                bool same = all.size() == count * area;
                for (u32 t = 0; same && t < count; ++t) {
                    gfx::decode_tile(src, *l, t, one.data());
                    same = std::equal(one.begin(), one.end(), all.begin() + static_cast<std::ptrdiff_t>(t * area));
                }
                CHECK(same);
            }
        }
    }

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
