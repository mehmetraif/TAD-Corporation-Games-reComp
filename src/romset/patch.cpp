// SPDX-License-Identifier: GPL-3.0-or-later
#include "romset/patch.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

#include "romset/crc32.h"
#include "romset/zip.h"

namespace tad::romset {

namespace {

constexpr char kMagic[8] = {'T', 'A', 'D', 'P', 'A', 'T', 'C', 'H'};
constexpr u32 kVersion = 3;  // reads 1 and 2 too; writes 2 unless a region grows
constexpr u32 kMaxName = 255;

void put32(std::vector<u8> &out, u32 v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<u8>(v >> (8 * i)));
}
void put_string(std::vector<u8> &out, const std::string &s) {
    out.push_back(static_cast<u8>(s.size()));
    out.push_back(static_cast<u8>(s.size() >> 8));
    out.insert(out.end(), s.begin(), s.end());
}

struct Reader {
    const std::vector<u8> &data;
    size_t pos = 0;
    bool ok = true;
    bool need(size_t n) {
        if (!ok || data.size() - pos < n) ok = false;
        return ok;
    }
    u32 u32le() {
        if (!need(4)) return 0;
        u32 v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<u32>(data[pos++]) << (8 * i);
        return v;
    }
    std::string string() {
        if (!need(2)) return {};
        const size_t n = data[pos] | (data[pos + 1] << 8);
        pos += 2;
        if (n > kMaxName || !need(n)) {
            ok = false;
            return {};
        }
        std::string s(data.begin() + static_cast<std::ptrdiff_t>(pos), data.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return s;
    }
};

}  // namespace

Patch make_patch(const LoadedSet &original, const LoadedSet &edited, u32 merge_gap) {
    Patch patch;
    if (edited.def) patch.set = edited.def->name;
    for (const auto &[name, before] : original.regions) {
        const std::span<const u8> after = edited.region(name);
        if (after.size() < before.size()) continue;
        RegionPatch rp{name, static_cast<u32>(before.size()), crc32(before), 0, {}};
        if (after.size() > before.size()) rp.grown = static_cast<u32>(after.size());
        // What it grew by reads as 0xff before the patch.
        const auto was = [&](size_t i) { return i < before.size() ? before[i] : u8{0xff}; };
        size_t i = 0;
        while (i < after.size()) {
            if (was(i) == after[i]) {
                ++i;
                continue;
            }
            // A run from here to the last difference no more than merge_gap
            // bytes from the one before it.
            size_t end = i + 1, last = i;
            while (end < after.size() && end - last <= merge_gap) {
                if (was(end) != after[end]) last = end;
                ++end;
            }
            rp.runs.push_back({static_cast<u32>(i), std::vector<u8>(after.begin() + static_cast<std::ptrdiff_t>(i),
                                                                     after.begin() + static_cast<std::ptrdiff_t>(last + 1))});
            i = last + 1;
        }
        if (!rp.runs.empty() || rp.grown) patch.regions.push_back(std::move(rp));
    }
    return patch;
}

bool save_patch(const Patch &patch, const std::filesystem::path &path, std::string &error) {
    std::vector<u8> out(std::begin(kMagic), std::end(kMagic));
    const u32 version = patch.native() ? 3 : 2;
    put32(out, version);
    put_string(out, patch.set);
    put_string(out, patch.name);
    put_string(out, patch.version);
    put32(out, static_cast<u32>(patch.regions.size()));
    for (const RegionPatch &rp : patch.regions) {
        put_string(out, rp.region);
        put32(out, rp.size);
        put32(out, rp.crc);
        if (version >= 3) put32(out, rp.grown);
        put32(out, static_cast<u32>(rp.runs.size()));
        for (const PatchRun &run : rp.runs) {
            put32(out, run.offset);
            put32(out, static_cast<u32>(run.bytes.size()));
            out.insert(out.end(), run.bytes.begin(), run.bytes.end());
        }
    }
    put32(out, crc32(out));

    // Written beside it first, so a failed write leaves the old file whole.
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char *>(out.data()), static_cast<std::streamsize>(out.size()));
        if (!f) {
            error = "couldn't write " + tmp.string();
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        error = "couldn't write " + path.string() + ": " + ec.message();
        return false;
    }
    return true;
}

bool load_patch(const std::filesystem::path &path, Patch &patch, std::string &error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "couldn't open " + path.string();
        return false;
    }
    const std::vector<u8> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (data.size() < sizeof kMagic + 8 || std::memcmp(data.data(), kMagic, sizeof kMagic) != 0) {
        error = path.string() + " is not a TAD reComp patch";
        return false;
    }
    const size_t body = data.size() - 4;
    const u32 stored = data[body] | (data[body + 1] << 8) | (data[body + 2] << 16) | (static_cast<u32>(data[body + 3]) << 24);
    if (crc32({data.data(), body}) != stored) {
        error = path.string() + " is damaged (checksum)";
        return false;
    }
    const std::vector<u8> content(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(body));
    Reader r{content, sizeof kMagic};
    const u32 version = r.u32le();
    if (version < 1 || version > kVersion) {
        error = path.string() + " is from a newer version of TAD reComp";
        return false;
    }
    Patch p;
    p.set = r.string();
    if (version >= 2) {
        p.name = r.string();
        p.version = r.string();
    }
    const u32 regions = r.u32le();
    for (u32 i = 0; r.ok && i < regions; ++i) {
        RegionPatch rp;
        rp.region = r.string();
        rp.size = r.u32le();
        rp.crc = r.u32le();
        if (version >= 3) rp.grown = r.u32le();
        // Grown: past the region as dumped, by 16 MB at most (as a .native
        // file's most, romset.h's kMostNative).
        if (rp.grown && (rp.grown <= rp.size || rp.grown - rp.size > kMostNative)) r.ok = false;
        const u32 size = std::max(rp.size, rp.grown);
        const u32 runs = r.u32le();
        for (u32 j = 0; r.ok && j < runs; ++j) {
            PatchRun run;
            run.offset = r.u32le();
            const u32 n = r.u32le();
            if (!r.need(n) || run.offset > size || n > size - run.offset) {
                r.ok = false;
                break;
            }
            run.bytes.assign(content.begin() + static_cast<std::ptrdiff_t>(r.pos),
                             content.begin() + static_cast<std::ptrdiff_t>(r.pos + n));
            r.pos += n;
            rp.runs.push_back(std::move(run));
        }
        p.regions.push_back(std::move(rp));
    }
    if (!r.ok || r.pos != content.size()) {
        error = path.string() + " is damaged";
        return false;
    }
    patch = std::move(p);
    return true;
}

bool apply_patch(LoadedSet &set, const Patch &patch, std::string &error) {
    for (const RegionPatch &rp : patch.regions) {
        const std::span<const u8> region = set.region(rp.region);
        if (region.empty()) {
            error = "the patch changes ROM region '" + rp.region + "', which this set doesn't have";
            return false;
        }
        if (region.size() != rp.size || crc32(region) != rp.crc) {
            error = "the patch was made on other ROMs than these (region '" + rp.region + "' differs)";
            return false;
        }
    }
    for (const RegionPatch &rp : patch.regions) {
        std::vector<u8> &region = set.mutable_region(rp.region);
        if (rp.grown > region.size()) region.resize(rp.grown, 0xff);
        for (const PatchRun &run : rp.runs)
            std::copy(run.bytes.begin(), run.bytes.end(), region.begin() + run.offset);
    }
    return true;
}

std::vector<u8> rom_file(const LoadedSet &set, const Rom &rom) {
    const std::span<const u8> region = set.region(rom.region);
    const u32 step = rom.load == Load::Interleave16 ? 2 : 1;
    std::vector<u8> data(rom.size, 0xff);
    for (u32 i = 0; i < rom.size; ++i) {
        const u64 at = rom.offset + static_cast<u64>(i) * step;
        if (at < region.size()) data[i] = region[at];
    }
    return data;
}

bool write_rom_files(const LoadedSet &set, const std::filesystem::path &dir, std::string &error) {
    if (!set.def) {
        error = "no set loaded";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const Rom &rom : set.def->roms) {
        const std::vector<u8> data = rom_file(set, rom);
        const std::filesystem::path p = dir / rom.name;
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!f) {
            error = "couldn't write " + p.string();
            return false;
        }
    }
    for (const Region &r : set.def->regions) {
        const std::span<const u8> region = set.region(r.name);
        if (region.size() <= r.size) continue;
        const std::filesystem::path p = dir / native_file(r.name);
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char *>(region.data() + r.size), static_cast<std::streamsize>(region.size() - r.size));
        if (!f) {
            error = "couldn't write " + p.string();
            return false;
        }
    }
    return true;
}

bool write_rom_zip(const LoadedSet &set, const std::filesystem::path &path, const std::string &comment,
                   std::string &error) {
    if (!set.def) {
        error = "no set loaded";
        return false;
    }
    std::vector<ZipFile> files;
    for (const Rom &rom : set.def->roms) {
        std::vector<u8> data = rom_file(set, rom);
        // An optional file the dump didn't have reads as zeros: left out.
        if (rom.optional && std::all_of(data.begin(), data.end(), [](u8 b) { return b == 0; })) continue;
        files.push_back({rom.name, std::move(data)});
    }
    // A native mod's room: what's past the PCB's size, a file a region.
    for (const Region &r : set.def->regions) {
        const std::span<const u8> region = set.region(r.name);
        if (region.size() > r.size) files.push_back({native_file(r.name), std::vector<u8>(region.begin() + r.size, region.end())});
    }
    return write_zip(path, files, comment, error);
}

}  // namespace tad::romset
