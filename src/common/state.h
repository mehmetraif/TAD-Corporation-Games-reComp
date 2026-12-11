// SPDX-License-Identifier: GPL-3.0-or-later
// A machine's state as bytes: save states, and the editor's timeline.
//
// Each part of a board lists what it holds in one function,
// `void state(State &s)`, that saves it or restores it, whichever `s` does.
// The bytes are in the host's order, for the same program to read back.
#pragma once

#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

#include "common/types.h"

namespace tad {

class State {
    template <class T>
    static constexpr bool kNoPadding =
        std::has_unique_object_representations_v<T> || std::is_floating_point_v<std::remove_all_extents_t<T>>;

public:
    // Saving: appends to `out`.
    explicit State(std::vector<u8> &out) : out_(&out) {}
    // Restoring from `in`.
    explicit State(std::span<const u8> in) : in_(in) {}

    bool saving() const { return out_ != nullptr; }
    bool loading() const { return out_ == nullptr; }
    // False once a restore ran out of bytes or met another part's tag.
    bool ok() const { return ok_; }
    // Bytes left to restore.
    size_t left() const { return in_.size() - at_; }
    // A part restored a value it can't hold (a damaged file): the restore
    // fails, as when the bytes run out. A part checks what it uses as an
    // index, a shift or a clock; the rest it takes as it is.
    void fail() { ok_ = false; }
    // ... `v` restored outside lo..hi.
    template <class T>
    void range(const T &v, T lo, T hi) {
        if (loading() && (v < lo || v > hi)) ok_ = false;
    }

    // Bools inside a struct restored whole: each is a byte that holds 0 or
    // 1, and any other value is damage (to read it would be undefined).
    template <class... B>
    void flags(B &...v) {
        if (saving()) return;
        for (bool *b : {&v...}) {
            u8 raw;
            std::memcpy(&raw, b, 1);
            if (raw > 1) ok_ = false, *b = false;
        }
    }

    void bytes(void *data, size_t size) {
        if (out_) {
            const u8 *p = static_cast<const u8 *>(data);
            out_->insert(out_->end(), p, p + size);
        } else if (ok_ && size <= in_.size() - at_) {
            std::memcpy(data, in_.data() + at_, size);
            at_ += size;
        } else {
            ok_ = false;
        }
    }

    // Plain values, and arrays and structs of them (no pointers). A struct
    // with padding is refused: its padding bytes are whatever the compiler
    // left there, so two runs that agree in every value could save different
    // bytes (MSVC does). Save such a struct member by member.
    template <class T>
        requires std::is_trivially_copyable_v<T>
    void operator()(T &v) {
        static_assert(kNoPadding<T>, "T has padding: save it member by member");
        bytes(&v, sizeof v);
    }
    // A bool: a byte that must hold 0 or 1.
    void operator()(bool &v) {
        u8 raw = v;
        bytes(&raw, 1);
        if (loading() && ok_) {
            if (raw > 1) ok_ = false;
            else v = raw != 0;
        }
    }
    template <size_t N>
    void operator()(bool (&v)[N]) {
        for (bool &b : v) (*this)(b);
    }
    // A vector of plain values whose size the part sets itself (RAM): the
    // size is saved, and must be the same when restoring.
    template <class T>
        requires std::is_trivially_copyable_v<T>
    void operator()(std::vector<T> &v) {
        static_assert(kNoPadding<T>, "T has padding: save it member by member");
        u64 n = v.size();
        bytes(&n, sizeof n);
        if (loading() && n != v.size()) ok_ = false;
        if (ok_) bytes(v.data(), v.size() * sizeof(T));
    }
    // Bytes of a size that varies (another library's own saved state).
    void blob(std::vector<u8> &v) {
        u64 n = v.size();
        bytes(&n, sizeof n);
        if (loading()) {
            if (!ok_ || n > left()) {
                ok_ = false;
                return;
            }
            v.resize(static_cast<size_t>(n));
        }
        bytes(v.data(), v.size());
    }
    // A tag before a part's state, so that a state from another board or
    // another version isn't read as this one's.
    void tag(u32 value) {
        u32 v = value;
        bytes(&v, sizeof v);
        if (loading() && v != value) ok_ = false;
    }

private:
    std::vector<u8> *out_ = nullptr;
    std::span<const u8> in_;
    size_t at_ = 0;
    bool ok_ = true;
};

// A four-character tag.
constexpr u32 state_tag(const char (&s)[5]) {
    return static_cast<u32>(s[0]) | static_cast<u32>(s[1]) << 8 | static_cast<u32>(s[2]) << 16 |
           static_cast<u32>(s[3]) << 24;
}

}  // namespace tad
