// SPDX-License-Identifier: GPL-3.0-or-later
#include "romset/romset.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <mutex>
#include <unordered_map>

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

// A file's bytes, its size asked for and read at once.
std::optional<std::vector<u8>> read_file(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    f.seekg(0, std::ios::end);
    const std::streamoff length = f.tellg();
    f.seekg(0, std::ios::beg);
    std::vector<u8> data(length > 0 ? static_cast<size_t>(length) : 0);
    f.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(data.size()));
    if (f.bad()) return std::nullopt;
    data.resize(static_cast<size_t>(f.gcount()));
    return data;
}

// The CRCs of loose files, kept for the life of the program: finding which
// set a folder holds asks for every file's CRC once for each set tried, and
// the load asks again for each file of the set. A CRC is kept under the
// file's path, size and time of writing, and only for a file written more
// than a few seconds ago: a file written twice within the file system's
// step of time (two seconds on FAT) with the same size would otherwise keep
// its first CRC.
class KeptCrcs {
public:
    struct Stamp {
        std::string key;
        std::uintmax_t size = 0;
        fs::file_time_type time{};
        bool settled = false;  // written long enough ago to be kept
    };
    static Stamp stamp(const fs::path &p) {
        Stamp s;
        std::error_code ec;
        s.key = fs::absolute(p, ec).string();
        if (ec) return s;
        s.size = fs::file_size(p, ec);
        if (ec) return s;
        s.time = fs::last_write_time(p, ec);
        if (ec) return s;
        s.settled = fs::file_time_type::clock::now() - s.time > std::chrono::seconds(5);
        return s;
    }
    std::optional<u32> get(const Stamp &s) {
        if (!s.settled) return std::nullopt;
        const std::lock_guard lock(mutex_);
        const auto it = kept_.find(s.key);
        if (it == kept_.end() || it->second.size != s.size || it->second.time != s.time) return std::nullopt;
        return it->second.crc;
    }
    void put(const Stamp &s, u32 crc) {
        if (!s.settled) return;
        const std::lock_guard lock(mutex_);
        kept_[s.key] = {s.size, s.time, crc};
    }

private:
    struct Kept {
        std::uintmax_t size = 0;
        fs::file_time_type time{};
        u32 crc = 0;
    };
    std::mutex mutex_;
    std::unordered_map<std::string, Kept> kept_;
};

KeptCrcs &kept_crcs() {
    static KeptCrcs kept;
    return kept;
}

// A loose file's CRC.
std::optional<u32> file_crc(const fs::path &p) {
    const KeptCrcs::Stamp stamp = KeptCrcs::stamp(p);
    if (const std::optional<u32> kept = kept_crcs().get(stamp)) return kept;
    const std::optional<std::vector<u8>> data = read_file(p);
    if (!data) return std::nullopt;
    const u32 crc = crc32(*data);
    kept_crcs().put(stamp, crc);
    return crc;
}

// A loose file's bytes if their CRC is `crc`. A file kept under another CRC
// isn't read; the bytes returned are always checked themselves.
std::optional<std::vector<u8>> read_if_crc(const fs::path &p, u32 crc) {
    const KeptCrcs::Stamp stamp = KeptCrcs::stamp(p);
    if (const std::optional<u32> kept = kept_crcs().get(stamp); kept && *kept != crc) return std::nullopt;
    std::optional<std::vector<u8>> data = read_file(p);
    if (!data) return std::nullopt;
    const u32 got = crc32(*data);
    kept_crcs().put(stamp, got);
    if (got != crc) return std::nullopt;
    return data;
}

}  // namespace

void FileSource::add(const fs::path &zip_or_dir) {
    std::error_code ec;
    if (!fs::exists(zip_or_dir, ec)) return;
    for (const Place &p : places_)
        if (p.path == zip_or_dir) return;
    Place p;
    p.path = zip_or_dir;
    p.is_zip = is_zip(zip_or_dir);
    places_.push_back(std::move(p));
}

const FileSource::Place &FileSource::place(size_t i) const {
    Place &p = places_[i];
    if (p.read) return p;
    p.read = true;
    if (p.is_zip) {
        auto zip = std::make_shared<ZipArchive>();
        std::string error;
        if (zip->open(p.path, error)) p.zip = std::move(zip);
    } else {
        std::error_code ec;
        for (const auto &entry : fs::directory_iterator(p.path, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const u64 size = entry.file_size(ec);
            if (!ec) p.files.push_back({entry.path(), size});
        }
    }
    return p;
}

std::optional<std::vector<u8>> FileSource::find(const Rom &rom, bool &crc_ok, std::string &error) const {
    std::optional<std::vector<u8>> by_name;
    for (size_t i = 0; i < places_.size(); ++i) {
        const Place &p = place(i);
        if (p.zip) {
            const ZipArchive &zip = *p.zip;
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
            for (const Place::File &f : p.files) {
                if (f.size != rom.size) continue;
                if (auto data = read_if_crc(f.path, rom.crc)) {
                    crc_ok = true;
                    return data;
                }
                if (!by_name && iequals(f.path.filename().string(), rom.name)) by_name = read_file(f.path);
            }
        }
    }
    crc_ok = false;
    return by_name;
}

std::optional<std::vector<u8>> FileSource::find_named(std::string_view name, std::string &error, u64 most) const {
    for (size_t i = 0; i < places_.size(); ++i) {
        const Place &p = place(i);
        if (p.zip) {
            for (const auto &e : p.zip->entries())
                if (iequals(base_name(e.name), name)) return e.size <= most ? p.zip->read(e, error) : std::nullopt;
        } else {
            for (const Place::File &f : p.files)
                if (iequals(f.path.filename().string(), name)) return f.size <= most ? read_file(f.path) : std::nullopt;
        }
    }
    return std::nullopt;
}

bool FileSource::has_named(std::string_view name, u64 size) const {
    for (size_t i = 0; i < places_.size(); ++i) {
        const Place &p = place(i);
        if (p.zip) {
            for (const auto &e : p.zip->entries())
                if (e.size == size && iequals(base_name(e.name), name)) return true;
        } else {
            for (const Place::File &f : p.files)
                if (f.size == size && iequals(f.path.filename().string(), name)) return true;
        }
    }
    return false;
}

std::string native_file(std::string_view region) { return std::string(region) + ".native"; }

std::vector<u32> FileSource::all_crcs(const std::vector<u64> *sizes) const {
    std::vector<u32> out;
    for (size_t i = 0; i < places_.size(); ++i) {
        const Place &p = place(i);
        if (p.zip) {
            for (const auto &e : p.zip->entries()) out.push_back(e.crc);
        } else {
            for (const Place::File &f : p.files) {
                if (f.size > (8u << 20)) continue;
                if (sizes && std::find(sizes->begin(), sizes->end(), f.size) == sizes->end()) continue;
                if (const std::optional<u32> crc = file_crc(f.path)) out.push_back(*crc);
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
        // Not when it holds the set whole, by name and size (as tadedit's
        // Save as ROM writes the files, edited, so their CRCs differ): the
        // parent's dumps would take the place of the files it holds edited.
        const bool whole = std::all_of(set.roms.begin(), set.roms.end(), [&](const Rom &rom) {
            return rom.optional || src.has_named(rom.name, rom.size);
        });
        if (set.parent && !whole) add_set(roms.parent_path(), set.parent);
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
