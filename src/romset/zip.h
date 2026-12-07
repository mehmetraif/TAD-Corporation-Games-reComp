// SPDX-License-Identifier: GPL-3.0-or-later
// Reads the files of a zip archive (stored or deflated entries), and writes
// one (stored).
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "common/types.h"

namespace tad::romset {

class ZipArchive {
public:
    struct Entry {
        std::string name;
        u32 crc = 0;
        u32 compressed_size = 0;
        u32 size = 0;
        u16 method = 0;
        u32 local_header_offset = 0;
    };

    // Reads the archive's directory. Returns false (with `error` set) if the
    // file is not a zip archive this reader understands.
    bool open(const std::filesystem::path &path, std::string &error);

    const std::vector<Entry> &entries() const { return entries_; }

    // Extracts an entry and checks its CRC-32.
    std::optional<std::vector<u8>> read(const Entry &entry, std::string &error) const;

private:
    std::vector<u8> data_;
    std::vector<Entry> entries_;
};

// A file to put in a zip.
struct ZipFile {
    std::string name;
    std::vector<u8> data;
};

// Writes `files`, stored (not compressed) and dated 1980-01-01 so that the
// same files make the same archive, with the archive's `comment` (up to
// 65535 bytes). The file at `path` is replaced whole or not at all.
bool write_zip(const std::filesystem::path &path, const std::vector<ZipFile> &files, const std::string &comment,
               std::string &error);

}  // namespace tad::romset
