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
}  // namespace

bool ZipArchive::open(const std::filesystem::path &path, std::string &error) {
    entries_.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "cannot open " + path.string();
        return false;
    }
    data_.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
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

}  // namespace tad::romset
