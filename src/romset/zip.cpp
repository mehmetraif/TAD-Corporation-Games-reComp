// SPDX-License-Identifier: GPL-3.0-or-later
#include "romset/zip.h"

#include <fstream>
#include <span>

#include "romset/crc32.h"
#include "romset/inflate.h"

namespace tad::romset {

namespace {
u16 le16(const u8 *p) { return static_cast<u16>(p[0] | (p[1] << 8)); }
u32 le32(const u8 *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<u32>(p[3]) << 24); }
void put16(std::vector<u8> &out, u32 v) {
    out.push_back(static_cast<u8>(v));
    out.push_back(static_cast<u8>(v >> 8));
}
void put32(std::vector<u8> &out, u32 v) {
    put16(out, v & 0xffff);
    put16(out, v >> 16);
}
}  // namespace

bool ZipArchive::open(const std::filesystem::path &path, std::string &error) {
    entries_.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "cannot open " + path.string();
        return false;
    }
    // Its size asked for and its bytes read at once (a byte at a time through
    // the stream's iterators took most of a game's start).
    f.seekg(0, std::ios::end);
    const std::streamoff length = f.tellg();
    f.seekg(0, std::ios::beg);
    data_.assign(length > 0 ? static_cast<size_t>(length) : 0, 0);
    f.read(reinterpret_cast<char *>(data_.data()), static_cast<std::streamsize>(data_.size()));
    data_.resize(static_cast<size_t>(f.gcount()));
    const size_t n = data_.size();
    if (n < 22) {
        error = path.string() + " is not a zip file";
        return false;
    }
    // End of central directory: the last "PK\5\6" within the final 64 KiB + 22 bytes.
    size_t eocd = std::string::npos;
    const size_t lowest = n > 65557 ? n - 65557 : 0;
    for (size_t i = n - 22 + 1; i-- > lowest;) {
        if (le32(&data_[i]) == 0x06054b50) {
            eocd = i;
            break;
        }
    }
    if (eocd == std::string::npos) {
        error = path.string() + " is not a zip file";
        return false;
    }
    const u16 count = le16(&data_[eocd + 10]);
    const u32 dir_offset = le32(&data_[eocd + 16]);
    if (dir_offset == 0xffffffffu || count == 0xffff) {
        error = path.string() + ": ZIP64 archives are not supported";
        return false;
    }
    size_t p = dir_offset;
    for (u16 i = 0; i < count; ++i) {
        if (p + 46 > n || le32(&data_[p]) != 0x02014b50) {
            error = path.string() + ": damaged zip directory";
            return false;
        }
        Entry e;
        e.method = le16(&data_[p + 10]);
        e.crc = le32(&data_[p + 16]);
        e.compressed_size = le32(&data_[p + 20]);
        e.size = le32(&data_[p + 24]);
        const u16 name_len = le16(&data_[p + 28]);
        const u16 extra_len = le16(&data_[p + 30]);
        const u16 comment_len = le16(&data_[p + 32]);
        e.local_header_offset = le32(&data_[p + 42]);
        if (p + 46 + name_len > n) {
            error = path.string() + ": damaged zip directory";
            return false;
        }
        e.name.assign(reinterpret_cast<const char *>(&data_[p + 46]), name_len);
        p += 46u + name_len + extra_len + comment_len;
        if (!e.name.empty() && e.name.back() != '/') entries_.push_back(std::move(e));
    }
    return true;
}

std::optional<std::vector<u8>> ZipArchive::read(const Entry &e, std::string &error) const {
    const size_t p = e.local_header_offset;
    if (p + 30 > data_.size() || le32(&data_[p]) != 0x04034b50) {
        error = e.name + ": damaged zip entry";
        return std::nullopt;
    }
    const size_t start = p + 30 + le16(&data_[p + 26]) + le16(&data_[p + 28]);
    if (start + e.compressed_size > data_.size()) {
        error = e.name + ": truncated zip entry";
        return std::nullopt;
    }
    std::span<const u8> raw(data_.data() + start, e.compressed_size);
    std::vector<u8> out;
    if (e.method == 0) {
        out.assign(raw.begin(), raw.end());
    } else if (e.method == 8) {
        if (!inflate(raw, out, e.size)) {
            error = e.name + ": bad deflate data";
            return std::nullopt;
        }
    } else {
        error = e.name + ": unsupported compression method " + std::to_string(e.method);
        return std::nullopt;
    }
    if (out.size() != e.size || crc32(out) != e.crc) {
        error = e.name + ": CRC mismatch inside the zip";
        return std::nullopt;
    }
    return out;
}

bool write_zip(const std::filesystem::path &path, const std::vector<ZipFile> &files, const std::string &comment,
               std::string &error) {
    if (files.size() >= 0xffff || comment.size() > 0xffff) {
        error = "too many files or too long a comment for a zip";
        return false;
    }
    constexpr u32 kDate = (0 << 9) | (1 << 5) | 1;  // 1980-01-01, 00:00
    std::vector<u8> out, dir;
    for (const ZipFile &f : files) {
        if (f.name.empty() || f.name.size() > 0xffff || out.size() + f.data.size() + 30 + f.name.size() >= 0xffffffffu) {
            error = f.name + ": can't be put in a zip";
            return false;
        }
        const u32 crc = crc32(f.data), size = static_cast<u32>(f.data.size()), at = static_cast<u32>(out.size());
        // Local header: version 1.0, no flags, stored.
        put32(out, 0x04034b50);
        put16(out, 10);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put16(out, kDate);
        put32(out, crc);
        put32(out, size);
        put32(out, size);
        put16(out, static_cast<u32>(f.name.size()));
        put16(out, 0);
        out.insert(out.end(), f.name.begin(), f.name.end());
        out.insert(out.end(), f.data.begin(), f.data.end());
        // Its central directory entry, made by version 2.0.
        put32(dir, 0x02014b50);
        put16(dir, 20);
        put16(dir, 10);
        put16(dir, 0);
        put16(dir, 0);
        put16(dir, 0);
        put16(dir, kDate);
        put32(dir, crc);
        put32(dir, size);
        put32(dir, size);
        put16(dir, static_cast<u32>(f.name.size()));
        put16(dir, 0);  // extra
        put16(dir, 0);  // comment
        put16(dir, 0);  // disk
        put16(dir, 0);  // internal attributes
        put32(dir, 0);  // external attributes
        put32(dir, at);
        dir.insert(dir.end(), f.name.begin(), f.name.end());
    }
    const u32 dir_at = static_cast<u32>(out.size());
    out.insert(out.end(), dir.begin(), dir.end());
    put32(out, 0x06054b50);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<u32>(files.size()));
    put16(out, static_cast<u32>(files.size()));
    put32(out, static_cast<u32>(dir.size()));
    put32(out, dir_at);
    put16(out, static_cast<u32>(comment.size()));
    out.insert(out.end(), comment.begin(), comment.end());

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
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace tad::romset
