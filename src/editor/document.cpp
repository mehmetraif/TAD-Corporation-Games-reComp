// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/document.h"

#include <algorithm>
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
}

void Document::read_tile(int bank, u32 code, u8 *pens) const {
    const GfxBank &b = banks_[static_cast<size_t>(bank)];
    if (code >= b.count) {
        std::fill(pens, pens + b.layout.width * b.layout.height, 0);
        return;
    }
    gfx::decode_tile(session_.set.region(b.region), b.layout, b.first + code, pens);
}

void Document::put_tile(int bank, u32 code, const u8 *pens) {
    const GfxBank &b = banks_[static_cast<size_t>(bank)];
    gfx::encode_tile(session_.set.mutable_region(b.region), b.layout, b.first + code, pens);
    decode_ = true;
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

void Document::put(const TileEdit &e, bool forward) {
    const std::vector<u8> &v = forward ? e.after : e.before;
    if (e.bank >= 0) {
        put_tile(e.bank, e.code, v.data());
        return;
    }
    std::span<u8> r = session_.set.mutable_region(regions_[static_cast<size_t>(-1 - e.bank)]);
    std::copy(v.begin(), v.end(), r.begin() + e.code);
    bytes_changed_ = true;
    decode_ = true;  // the board looks at its ROMs again (where its scenes are...)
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
    pending_step_.clear();
    redo_.clear();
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
    return true;
}

bool Document::redo() {
    end_edit();
    if (redo_.empty()) return false;
    apply(redo_.back(), true);
    undo_.push_back(std::move(redo_.back()));
    redo_.pop_back();
    return true;
}

void Document::sync() {
    if (!decode_) return;
    decode_ = false;
    inspect_->graphics_changed();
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

romset::Patch Document::patch() const { return romset::make_patch(session_.dumped, rom_files()); }

bool Document::save_patch(const std::filesystem::path &path, std::string &error) {
    end_edit();
    if (!romset::save_patch(patch(), path, error)) return false;
    saved_ = static_cast<long>(undo_.size());
    return true;
}

bool Document::export_rom_files(const std::filesystem::path &dir, std::string &error) const {
    return romset::write_rom_files(rom_files(), dir, error);
}

}  // namespace tad::editor
