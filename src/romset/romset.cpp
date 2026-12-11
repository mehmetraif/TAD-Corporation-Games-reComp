// SPDX-License-Identifier: GPL-3.0-or-later
#include "romset/romset.h"

#include <algorithm>
#include <cctype>
#include <fstream>

#include "romset/crc32.h"
#include "romset/zip.h"

namespace tad::romset {

namespace fs = std::filesystem;

namespace {

bool iequals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// Name inside an archive without any folder part.
std::string_view base_name(std::string_view name) {
    const size_t slash = name.find_last_of("/\\");
    return slash == std::string_view::npos ? name : name.substr(slash + 1);
}

bool is_zip(const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec) && iequals(p.extension().string(), ".zip");
}

std::optional<std::vector<u8>> read_file(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return std::vector<u8>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// Whether the zip holds every file the set needs, by name and size (as
// tadedit's Save as ROM writes them, edited, so their CRCs differ).
bool holds_all(const fs::path &zip_path, const SetDef &set) {
    ZipArchive zip;
    std::string error;
    if (!zip.open(zip_path, error)) return false;
    return std::all_of(set.roms.begin(), set.roms.end(), [&](const Rom &rom) {
        return rom.optional || std::any_of(zip.entries().begin(), zip.entries().end(), [&](const ZipArchive::Entry &e) {
                   return iequals(base_name(e.name), rom.name) && e.size == rom.size;
               });
    });
}

}  // namespace

void FileSource::add(const fs::path &zip_or_dir) {
    std::error_code ec;
    if (!fs::exists(zip_or_dir, ec)) return;
    if (std::find(paths_.begin(), paths_.end(), zip_or_dir) == paths_.end()) paths_.push_back(zip_or_dir);
}

std::optional<std::vector<u8>> FileSource::find(const Rom &rom, bool &crc_ok, std::string &error) const {
    std::optional<std::vector<u8>> by_name;
    for (const auto &path : paths_) {
        if (is_zip(path)) {
            ZipArchive zip;
            if (!zip.open(path, error)) continue;
            for (const auto &e : zip.entries()) {
                if (e.size == rom.size && e.crc == rom.crc) {
                    if (auto data = zip.read(e, error)) {
                        crc_ok = true;
                        return data;
                    }
                }
            }
            if (!by_name) {
                for (const auto &e : zip.entries()) {
                    if (iequals(base_name(e.name), rom.name) && e.size == rom.size) {
                        by_name = zip.read(e, error);
                        break;
                    }
                }
            }
        } else {
            std::error_code ec;
            for (const auto &entry : fs::directory_iterator(path, ec)) {
                if (!entry.is_regular_file(ec) || entry.file_size(ec) != rom.size) continue;
                auto data = read_file(entry.path());
                if (!data) continue;
                if (crc32(*data) == rom.crc) {
                    crc_ok = true;
                    return data;
                }
                if (!by_name && iequals(entry.path().filename().string(), rom.name)) by_name = std::move(data);
            }
        }
    }
    crc_ok = false;
    return by_name;
}

std::optional<std::vector<u8>> FileSource::find_named(std::string_view name, std::string &error, u64 most) const {
    for (const auto &path : paths_) {
        if (is_zip(path)) {
            ZipArchive zip;
            if (!zip.open(path, error)) continue;
            for (const auto &e : zip.entries())
                if (iequals(base_name(e.name), name)) return e.size <= most ? zip.read(e, error) : std::nullopt;
        } else {
            std::error_code ec;
            for (const auto &entry : fs::directory_iterator(path, ec))
                if (entry.is_regular_file(ec) && iequals(entry.path().filename().string(), name))
                    return entry.file_size(ec) <= most && !ec ? read_file(entry.path()) : std::nullopt;
        }
    }
    return std::nullopt;
}

bool FileSource::has_named(std::string_view name, u64 size) const {
    std::string error;
    for (const auto &path : paths_) {
        if (is_zip(path)) {
            ZipArchive zip;
            if (!zip.open(path, error)) continue;
            for (const auto &e : zip.entries())
                if (e.size == size && iequals(base_name(e.name), name)) return true;
        } else {
            std::error_code ec;
            for (const auto &entry : fs::directory_iterator(path, ec))
                if (entry.is_regular_file(ec) && entry.file_size(ec) == size && iequals(entry.path().filename().string(), name))
                    return true;
        }
    }
    return false;
}

std::string native_file(std::string_view region) { return std::string(region) + ".native"; }

std::vector<u32> FileSource::all_crcs(const std::vector<u64> *sizes) const {
    std::vector<u32> out;
    std::string error;
    for (const auto &path : paths_) {
        if (is_zip(path)) {
            ZipArchive zip;
            if (!zip.open(path, error)) continue;
            for (const auto &e : zip.entries()) out.push_back(e.crc);
        } else {
            std::error_code ec;
            for (const auto &entry : fs::directory_iterator(path, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                const u64 size = entry.file_size(ec);
                if (size > (8u << 20)) continue;
                if (sizes && std::find(sizes->begin(), sizes->end(), size) == sizes->end()) continue;
                if (auto data = read_file(entry.path())) out.push_back(crc32(*data));
            }
        }
    }
    return out;
}

FileSource sources_for(const SetDef &set, const fs::path &roms) {
    FileSource src;
    std::error_code ec;
    auto add_set = [&](const fs::path &dir, const char *name) {
        src.add(dir / (std::string(name) + ".zip"));
        src.add(dir / name);
    };
    if (is_zip(roms)) {
        src.add(roms);
        // Not when it holds the set whole: the parent's dumps would take
        // the place of the files it holds edited.
        if (set.parent && !holds_all(roms, set)) add_set(roms.parent_path(), set.parent);
    } else if (fs::is_directory(roms, ec)) {
        add_set(roms, set.name);
        if (iequals(roms.filename().string(), set.name)) {
            src.add(roms);
            if (set.parent) add_set(roms.parent_path(), set.parent);
        }
        if (set.parent) add_set(roms, set.parent);
        src.add(roms);  // loose files
    }
    return src;
}

LoadReport load(const SetDef &set, const FileSource &files, LoadedSet &out) {
    LoadReport report;
    out.def = &set;
    out.regions.clear();
    for (const auto &r : set.regions) out.regions.emplace(r.name, std::vector<u8>(r.size, 0));
    for (const auto &rom : set.roms) {
        bool crc_ok = false;
        std::string error;
        auto data = files.find(rom, crc_ok, error);
        if (!data) {
            (rom.optional ? report.optional_missing : report.missing).push_back(rom.name);
            continue;
        }
        if (!crc_ok) report.wrong_crc.push_back(rom.name);
        auto it = out.regions.find(rom.region);
        if (it == out.regions.end()) {
            report.error = std::string("set definition error: no region ") + rom.region;
            return report;
        }
        std::vector<u8> &region = it->second;
        const size_t step = rom.load == Load::Interleave16 ? 2 : 1;
        for (size_t i = 0; i < data->size(); ++i) {
            const size_t at = rom.offset + i * step;
            if (at >= region.size()) {
                report.error = std::string("set definition error: ") + rom.name + " overflows " + rom.region;
                return report;
            }
            region[at] = (*data)[i];
        }
    }
    // A native mod's room, past the PCB's (at most 16 MB a region: a larger
    // file isn't read).
    for (const auto &r : set.regions) {
        std::string error;
        std::optional<std::vector<u8>> more = files.find_named(native_file(r.name), error, kMostNative);
        if (!more || more->empty() || more->size() > kMostNative) continue;
        std::vector<u8> &region = out.regions.find(r.name)->second;
        region.insert(region.end(), more->begin(), more->end());
        report.grown.push_back(r.name);
    }
    report.ok = report.missing.empty();
    return report;
}

std::string LoadReport::summary() const {
    std::string s;
    if (!error.empty()) s += error + "\n";
    if (!missing.empty()) {
        s += "missing files:";
        for (const auto &m : missing) s += " " + m;
        s += "\n";
    }
    if (!grown.empty()) {
        s += "a native mod: grown past the PCB's by";
        for (const auto &g : grown) s += " " + native_file(g);
        s += "\n";
    }
    if (!wrong_crc.empty()) {
        s += grown.empty() ? "files with an unexpected CRC (a different or bad dump):"
                           : "files the mod changed (their CRC isn't the dump's):";
        for (const auto &m : wrong_crc) s += " " + m;
        s += "\n";
    }
    return s;
}

}  // namespace tad::romset
