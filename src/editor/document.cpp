// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/document.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

#include "romset/patch.h"

namespace tad::editor {

Block Block::run(int bank, u32 first, int w, int h, bool columns, u32 colour) {
    Block b{bank, w, h, {}, colour};
    for (int r = 0; r < h; ++r)
        for (int c = 0; c < w; ++c) b.tiles.push_back(first + static_cast<u32>(columns ? c * h + r : r * w + c));
    return b;
}

Document::Document(frontend::Session &session) : session_(session), inspect_(session.game->inspect()) {
    if (!inspect_) throw std::runtime_error("this board has no editor support");
    banks_ = inspect_->gfx_banks();
    native_room_ = inspect_->native_room();
    for (const romset::Patch &p : session_.patches) {
        if (p.name.empty() && p.version.empty()) continue;
        mod_name_ = p.name;
        mod_version_ = p.version;
    }
}

void Document::set_mod(const std::string &name, const std::string &version) {
    if (name == mod_name_ && version == mod_version_) return;
    mod_name_ = name;
    mod_version_ = version;
    mod_changed_ = true;
}

namespace {

// What of `text` a file name can hold everywhere: letters, digits, '.', '-'
// and '_' (Turkish letters as their plain ones); the rest is '_'.
std::string file_name_part(const std::string &text) {
    static const std::pair<const char *, char> kLetters[] = {
        {"\xc4\xb1", 'i'}, {"\xc4\xb0", 'I'}, {"\xc5\x9f", 's'}, {"\xc5\x9e", 'S'}, {"\xc4\x9f", 'g'}, {"\xc4\x9e", 'G'},
        {"\xc3\xbc", 'u'}, {"\xc3\x9c", 'U'}, {"\xc3\xb6", 'o'}, {"\xc3\x96", 'O'}, {"\xc3\xa7", 'c'}, {"\xc3\x87", 'C'}};
    std::string out;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (std::isalnum(c) && c < 0x80) {
            out += static_cast<char>(c);
            ++i;
            continue;
        }
        if (c == '.' || c == '-' || c == '_') {
            out += static_cast<char>(c);
            ++i;
            continue;
        }
        bool letter = false;
        for (const auto &[utf8, plain] : kLetters)
            if (text.compare(i, 2, utf8) == 0) {
                out += plain;
                i += 2;
                letter = true;
                break;
            }
        if (letter) continue;
        // Any other character, as a whole (all its UTF-8 bytes).
        out += '_';
        ++i;
        while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xc0) == 0x80) ++i;
    }
    // No name that starts or ends with dots ("..", "name.").
    while (!out.empty() && out.front() == '.') out.erase(out.begin());
    while (!out.empty() && out.back() == '.') out.pop_back();
    return out;
}

}  // namespace

std::string Document::mod_file_stem(const std::string &name, const std::string &version) const {
    std::string stem = set().name;
    for (const std::string *part : {&name, &version})
        if (const std::string p = file_name_part(*part); !p.empty()) stem += "-" + p;
    return stem;
}

namespace {

// Whether tile `index` of the layout is all in `region`.
bool holds_tile(std::span<const u8> region, const gfx::Layout &layout, u32 index) {
    return (static_cast<u64>(index) + 1) * layout.increment <= static_cast<u64>(region.size()) * 8;
}

}  // namespace

void Document::read_tile(int bank, u32 code, u8 *pens) const {
    const GfxBank &b = banks_[static_cast<size_t>(bank)];
    if (code >= b.count || !holds_tile(session_.set.region(b.region), b.layout, b.first + code)) {
        std::fill(pens, pens + b.layout.width * b.layout.height, 0);
        return;
    }
    gfx::decode_tile(session_.set.region(b.region), b.layout, b.first + code, pens);
}

void Document::put_tile(int bank, u32 code, const u8 *pens) {
    const GfxBank &b = banks_[static_cast<size_t>(bank)];
    if (!holds_tile(session_.set.region(b.region), b.layout, b.first + code)) return;
    gfx::encode_tile(session_.set.mutable_region(b.region), b.layout, b.first + code, pens);
    // A few tiles (a stroke of the pen) are decoded alone; many (a sheet
    // put in), all at once.
    if (tiles_changed_.size() < 256) tiles_changed_.emplace_back(bank, code);
    else decode_ = true;
    ++revision_;
}

void Document::write_tile(int bank, u32 code, const u8 *pens) {
    const GfxBank &b = banks_[static_cast<size_t>(bank)];
    if (code >= b.count) return;
    const size_t n = static_cast<size_t>(b.layout.width) * b.layout.height;
    std::vector<u8> before(n);
    read_tile(bank, code, before.data());
    std::vector<u8> after(pens, pens + n);
    const u8 mask = static_cast<u8>((1u << b.layout.planes) - 1);
    for (u8 &p : after) p &= mask;
    if (before == after) return;

    const bool single = pending_ == nullptr;
    if (single) begin_edit();
    auto [it, fresh] = pending_index_.try_emplace({bank, code}, pending_->size());
    if (fresh) pending_->push_back({bank, code, before, after});
    else (*pending_)[it->second].after = after;
    put_tile(bank, code, after.data());
    if (single) end_edit();
}

std::vector<u8> Document::read_block(const Block &block) const {
    const int tw = tile_w(block.bank), th = tile_h(block.bank), bw = block.w * tw;
    std::vector<u8> pens(static_cast<size_t>(bw) * block.h * th);
    std::vector<u8> tile(static_cast<size_t>(tw) * th);
    for (int ty = 0; ty < block.h; ++ty) {
        for (int tx = 0; tx < block.w; ++tx) {
            read_tile(block.bank, block.tiles[static_cast<size_t>(ty * block.w + tx)], tile.data());
            for (int y = 0; y < th; ++y)
                std::copy_n(&tile[static_cast<size_t>(y) * tw], tw,
                            &pens[static_cast<size_t>(ty * th + y) * bw + tx * tw]);
        }
    }
    return pens;
}

void Document::write_block(const Block &block, const std::vector<u8> &pens) {
    const int tw = tile_w(block.bank), th = tile_h(block.bank), bw = block.w * tw;
    std::vector<u8> tile(static_cast<size_t>(tw) * th);
    const bool single = pending_ == nullptr;
    if (single) begin_edit();
    for (int ty = 0; ty < block.h; ++ty) {
        for (int tx = 0; tx < block.w; ++tx) {
            for (int y = 0; y < th; ++y)
                std::copy_n(&pens[static_cast<size_t>(ty * th + y) * bw + tx * tw], tw,
                            &tile[static_cast<size_t>(y) * tw]);
            write_tile(block.bank, block.tiles[static_cast<size_t>(ty * block.w + tx)], tile.data());
        }
    }
    if (single) end_edit();
}

void Document::write_bytes(const std::string &region, u32 offset, std::span<const u8> bytes) {
    std::span<const u8> now = session_.set.region(region);
    if (offset + bytes.size() > now.size()) return;
    std::vector<u8> before(now.begin() + offset, now.begin() + offset + bytes.size());
    std::vector<u8> after(bytes.begin(), bytes.end());
    if (before == after) return;
    auto at = std::find(regions_.begin(), regions_.end(), region);
    if (at == regions_.end()) at = regions_.insert(regions_.end(), region);
    const int bank = -1 - static_cast<int>(at - regions_.begin());

    const bool single = pending_ == nullptr;
    if (single) begin_edit();
    // The same bytes again in this step: the step keeps their first before.
    auto [it, fresh] = pending_index_.try_emplace({bank, offset}, pending_->size());
    TileEdit *e = fresh ? nullptr : &(*pending_)[it->second];
    if (e && e->after.size() == after.size()) {
        e->after = after;
    } else {
        pending_->push_back({bank, offset, before, after});
        e = &pending_->back();
    }
    put(*e, true);
    if (single) end_edit();
}

bool Document::rom_file_holds(const std::string &region, u32 offset) const {
    for (const romset::Rom &rom : set().roms) {
        if (region != rom.region || offset < rom.offset) continue;
        const u32 at = offset - rom.offset;
        if (rom.load == romset::Load::Interleave16 ? at / 2 < rom.size && at % 2 == 0 : at < rom.size) return true;
    }
    return false;
}

namespace {

std::vector<u8> size_bytes(size_t size) {
    const u32 n = static_cast<u32>(size);
    return {static_cast<u8>(n), static_cast<u8>(n >> 8), static_cast<u8>(n >> 16), static_cast<u8>(n >> 24)};
}

size_t size_of(const std::vector<u8> &v) { return v[0] | (v[1] << 8) | (v[2] << 16) | (static_cast<size_t>(v[3]) << 24); }

}  // namespace

namespace {

// A region's size on the PCB, as the set has it.
size_t pcb_size(const romset::LoadedSet &set, std::string_view region) {
    if (set.def)
        for (const romset::Region &r : set.def->regions)
            if (region == r.name) return r.size;
    return 0;
}

}  // namespace

bool Document::native() const {
    for (const NativeRoom &room : native_room_)
        if (session_.set.region(room.region).size() > pcb_size(session_.set, room.region)) return true;
    return false;
}

bool Document::set_native(bool on, std::string &error) {
    std::vector<TileEdit> step;
    for (const NativeRoom &room : native_room_) {
        const std::span<const u8> now = session_.set.region(room.region);
        const size_t pcb = pcb_size(session_.set, room.region);
        if (now.empty() || pcb == 0 || room.size <= pcb) continue;
        const size_t want = on ? room.size : pcb;
        if (now.size() == want) continue;
        if (!on && session_.dumped.region(room.region).size() > pcb) {
            error = "Native mode can't go off: the set's own files are native (" + romset::native_file(room.region) +
                    "). Open the PCB's ROMs for a mod without it.";
            return false;
        }
        if (!on && std::any_of(now.begin() + static_cast<std::ptrdiff_t>(pcb), now.end(), [](u8 b) { return b != 0xff; })) {
            error = "Native mode can't go off while " + room.what +
                    " holds edits. Undo them, or take out what uses that room.";
            return false;
        }
        auto at = std::find(regions_.begin(), regions_.end(), room.region);
        if (at == regions_.end()) at = regions_.insert(regions_.end(), room.region);
        step.push_back({kResize, static_cast<u32>(at - regions_.begin()), size_bytes(now.size()), size_bytes(want)});
    }
    if (step.empty()) return true;
    end_edit();
    begin_edit();
    for (const TileEdit &e : step) {
        pending_->push_back(e);
        put(e, true);
    }
    end_edit();
    return true;
}

void Document::put(const TileEdit &e, bool forward) {
    ++revision_;
    const std::vector<u8> &v = forward ? e.after : e.before;
    if (e.bank >= 0) {
        put_tile(e.bank, e.code, v.data());
        return;
    }
    if (e.bank == kResize) {
        session_.set.mutable_region(regions_[e.code]).resize(size_of(v), 0xff);
        // The board looks at its regions again now: what it held of them
        // may have moved, and a shrunk one's tiles are gone.
        inspect_->graphics_changed();
        banks_ = inspect_->gfx_banks();
        bytes_changed_ = true;
        decode_ = program_ = false;
        tiles_changed_.clear();
        return;
    }
    std::span<u8> r = session_.set.mutable_region(regions_[static_cast<size_t>(-1 - e.bank)]);
    if (e.code + v.size() > r.size()) return;
    std::copy(v.begin(), v.end(), r.begin() + e.code);
    bytes_changed_ = true;
    // The board looks at its ROMs again (where its scenes are...), and
    // decodes its graphics again if the bytes are a bank's.
    const std::string &region = regions_[static_cast<size_t>(-1 - e.bank)];
    const bool graphics =
        std::any_of(banks_.begin(), banks_.end(), [&](const GfxBank &b) { return b.region == region; });
    (graphics ? decode_ : program_) = true;
}

void Document::begin_edit() {
    if (pending_) return;
    pending_step_.clear();
    pending_index_.clear();
    pending_ = &pending_step_;
}

void Document::end_edit() {
    if (!pending_) return;
    pending_ = nullptr;
    pending_index_.clear();
    if (pending_step_.empty()) return;
    if (saved_ > static_cast<long>(undo_.size())) saved_ = -1;  // the saved state was undone and is now lost
    undo_.push_back(std::move(pending_step_));
    undo_ids_.push_back(++steps_);
    pending_step_.clear();
    redo_.clear();
    redo_ids_.clear();
}

void Document::apply(const Step &step, bool forward) {
    if (forward) {
        for (const TileEdit &e : step) put(e, true);
    } else {
        for (auto e = step.rbegin(); e != step.rend(); ++e) put(*e, false);
    }
}

bool Document::undo() {
    end_edit();
    if (undo_.empty()) return false;
    apply(undo_.back(), false);
    redo_.push_back(std::move(undo_.back()));
    undo_.pop_back();
    redo_ids_.push_back(undo_ids_.back());
    undo_ids_.pop_back();
    return true;
}

bool Document::redo() {
    end_edit();
    if (redo_.empty()) return false;
    apply(redo_.back(), true);
    undo_.push_back(std::move(redo_.back()));
    redo_.pop_back();
    undo_ids_.push_back(redo_ids_.back());
    redo_ids_.pop_back();
    return true;
}

bool Document::sync() {
    if (!decode_ && !program_ && tiles_changed_.empty()) return false;
    for (const auto &[bank, code] : tiles_changed_)
        if (decode_ = decode_ || !inspect_->tile_changed(bank, code); decode_) break;
    tiles_changed_.clear();
    if (decode_) {
        inspect_->graphics_changed();  // the program too
        banks_ = inspect_->gfx_banks();
    } else if (program_) {
        inspect_->bytes_changed();
    }
    decode_ = program_ = false;
    return true;
}

romset::LoadedSet Document::rom_files() const {
    romset::LoadedSet files = session_.dumped;
    std::string error;
    for (const romset::Patch &p : session_.patches) romset::apply_patch(files, p, error);
    // The regions edited as bytes, and the graphics regions as edited, as
    // their files hold them.
    for (const std::string &r : regions_) files.regions[r].assign(session_.set.region(r).begin(), session_.set.region(r).end());
    for (const GfxBank &b : banks_) {
        std::vector<u8> region(session_.set.region(b.region).begin(), session_.set.region(b.region).end());
        if (b.inverted)
            for (u8 &byte : region) byte = static_cast<u8>(~byte);
        files.regions[b.region] = std::move(region);
    }
    return files;
}

romset::Patch Document::patch() const {
    romset::Patch p = romset::make_patch(session_.dumped, rom_files());
    p.name = mod_name_;
    p.version = mod_version_;
    return p;
}

bool Document::save_patch(const std::filesystem::path &path, std::string &error) {
    end_edit();
    if (!romset::save_patch(patch(), path, error)) return false;
    saved_ = static_cast<long>(undo_.size());
    mod_changed_ = false;
    return true;
}

namespace {

constexpr const char *kNativeFiles =
    "Native mode is on: the ROMs are bigger than the PCB's, so no EPROMs hold this mod. Save it as a ROM zip "
    "(File, Save as ROM: it plays in TAD reComp) or as a patch, or turn native mode off (File, Native mode).";

}  // namespace

bool Document::export_rom_files(const std::filesystem::path &dir, std::string &error) const {
    if (native()) {
        error = kNativeFiles;
        return false;
    }
    return romset::write_rom_files(rom_files(), dir, error);
}

bool Document::save_rom_zip(const std::filesystem::path &path, std::string &error) const {
    std::string comment = mod_name_.empty() ? std::string("Edits") : mod_name_;
    if (!mod_version_.empty()) comment += " " + mod_version_;
    comment += " for " + std::string(set().name) + " (" + set().title +
               "), written by tadedit. The files hold the edits, so their CRCs aren't the dump's.";
    if (native())
        comment += " Native mode: the .native files hold the room past the PCB's ROMs, so it plays in TAD reComp "
                   "(its programs, tadedit and its libretro core), not on a PCB or in another emulator.";
    return romset::write_rom_zip(rom_files(), path, comment, error);
}

}  // namespace tad::editor
