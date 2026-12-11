// SPDX-License-Identifier: GPL-3.0-or-later
// The editor's model: the running game, its tile graphics as the user edits
// them (with undo), and the edits written out as a patch or as ROM files.
// No UI here.
#pragma once

#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "boards/inspect.h"
#include "frontend/options.h"

namespace tad::editor {

// Tiles of one bank edited as one picture: a sprite of several tiles, a
// single tile, a strip of a tilemap.
struct Block {
    int bank = 0;
    int w = 1, h = 1;         // in tiles
    std::vector<u32> tiles;   // w * h codes, row by row
    u32 colour = 0;

    // w x h tiles from `first` on, row by row or (`columns`) down each column.
    static Block run(int bank, u32 first, int w, int h, bool columns, u32 colour);
};

class Document {
public:
    // `session` must have been opened with its dump kept (open_session's keep_dump).
    explicit Document(frontend::Session &session);

    Game &game() { return *session_.game; }
    Inspect &inspect() { return *inspect_; }
    const Inspect &inspect() const { return *inspect_; }
    const std::vector<GfxBank> &banks() const { return banks_; }
    const romset::SetDef &set() const { return *session_.set.def; }
    // The ROMs as they are now, with the edits.
    const romset::LoadedSet &loaded_set() const { return session_.set; }
    // Counts every change to the ROMs (edits, undo, redo).
    u64 revision() const { return revision_; }
    // The tile size of a bank.
    int tile_w(int bank) const { return banks_[bank].layout.width; }
    int tile_h(int bank) const { return banks_[bank].layout.height; }

    // A tile's pens, width x height of its bank's layout. Codes past the
    // bank read as pen 0 and aren't written.
    void read_tile(int bank, u32 code, u8 *pens) const;
    void write_tile(int bank, u32 code, const u8 *pens);

    // A block as one picture of (w * tile width) x (h * tile height) pens.
    std::vector<u8> read_block(const Block &block) const;
    void write_block(const Block &block, const std::vector<u8> &pens);

    // Bytes of a ROM region other than the graphics (the program's: a
    // scene's map, say), edited with undo like the tiles.
    std::span<const u8> region(const std::string &name) const { return session_.set.region(name); }
    // The same, as dumped (before the patches and the edits): empty if the
    // dump wasn't kept.
    std::span<const u8> dumped_region(const std::string &name) const { return session_.dumped.region(name); }
    void write_bytes(const std::string &region, u32 offset, std::span<const u8> bytes);
    // Whether a ROM file of the set holds byte `offset` of the region (an
    // edit there reaches the files and the PCB).
    bool rom_file_holds(const std::string &region, u32 offset) const;
    // Whether such bytes changed (written, undone, redone) since the last call.
    bool take_bytes_changed() {
        const bool changed = bytes_changed_;
        bytes_changed_ = false;
        return changed;
    }

    // Edits between begin_edit() and end_edit() undo as one step; an edit
    // outside them is a step of its own.
    void begin_edit();
    void end_edit();
    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }
    bool undo();
    bool redo();
    // The step undo() would take back and the one redo() would make again,
    // each by a number of its own (0: none), for what goes with a step and
    // isn't in the ROMs (the editor's start scene after a scene is added).
    u64 undo_step() const { return undo_ids_.empty() ? 0 : undo_ids_.back(); }
    u64 redo_step() const { return redo_ids_.empty() ? 0 : redo_ids_.back(); }

    // Hands edited graphics to the game (decodes them again); once a frame.
    // Whether there were any.
    bool sync();
    // Edited since loading or the last save.
    bool modified() const {
        return saved_ != static_cast<long>(undo_.size()) || pending_ != nullptr || mod_changed_;
    }

    // The mod's name and version, saved in the patch: from the patches
    // loaded with the game (the last that has them) until set.
    const std::string &mod_name() const { return mod_name_; }
    const std::string &mod_version() const { return mod_version_; }
    void set_mod(const std::string &name, const std::string &version);
    // "<set>-<name>-<version>": a file name for the mod's files, with what
    // a file name can't hold made '_' (just the set's without a name).
    std::string mod_file_stem() const { return mod_file_stem(mod_name_, mod_version_); }
    std::string mod_file_stem(const std::string &name, const std::string &version) const;

    // The ROMs as their files hold them, with the edits (and the patches
    // loaded with the game).
    romset::LoadedSet rom_files() const;
    // The edits and the loaded patches, as one patch against the dump.
    romset::Patch patch() const;
    bool save_patch(const std::filesystem::path &path, std::string &error);
    bool export_rom_files(const std::filesystem::path &dir, std::string &error) const;
    // The ROM files with the edits, in a zip that plays on its own.
    bool save_rom_zip(const std::filesystem::path &path, std::string &error) const;

    // Native mode: ROM regions bigger than the PCB's (Inspect::native_room),
    // for more room than its ROMs have. Such a mod plays only in these
    // programs: it saves as a patch, or as a ROM zip with the room past the
    // PCB's in .native files (romset::native_file), not as EPROM files.
    // Turning it on or off is an edit (it undoes); off only while the room
    // is empty (0xff), and not when the set's own files are native.
    bool native() const;
    const std::vector<NativeRoom> &native_room() const { return native_room_; }
    bool set_native(bool on, std::string &error);

private:
    // A tile's pens, or (bank < 0) bytes of the region regions_[-1 - bank]
    // from offset `code`, or (bank kResize) region regions_[code] resized
    // (0xff filled) from the u32 in `before` to the one in `after`.
    static constexpr int kResize = -0x40000000;
    struct TileEdit {
        int bank;
        u32 code;
        std::vector<u8> before, after;
    };
    using Step = std::vector<TileEdit>;

    void put_tile(int bank, u32 code, const u8 *pens);
    void put(const TileEdit &e, bool forward);
    void apply(const Step &step, bool forward);

    frontend::Session &session_;
    Inspect *inspect_;
    std::vector<GfxBank> banks_;
    std::vector<NativeRoom> native_room_;
    std::vector<Step> undo_, redo_;
    std::vector<u64> undo_ids_, redo_ids_;  // the steps' numbers, beside them
    u64 steps_ = 0;
    Step *pending_ = nullptr;
    Step pending_step_;
    std::map<std::pair<int, u32>, size_t> pending_index_;
    long saved_ = 0;  // undo_.size() when saved; -1 when that state can't come back
    bool decode_ = false;  // the board decodes its graphics again (sync())
    bool program_ = false; // or looks again at a region that holds none (the program)
    std::vector<std::pair<int, u32>> tiles_changed_;  // or only these tiles: (bank, tile)
    std::vector<std::string> regions_;  // regions edited as bytes
    bool bytes_changed_ = false;
    std::string mod_name_, mod_version_;
    bool mod_changed_ = false;  // since the last save
    u64 revision_ = 0;
};

}  // namespace tad::editor
