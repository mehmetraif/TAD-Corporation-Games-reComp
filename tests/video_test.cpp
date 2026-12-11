// SPDX-License-Identifier: GPL-3.0-or-later
// The boards' pictures from made-up graphics and video RAM, against the
// hashes the renderers gave when they drew a pixel at a time (they draw a
// tile at a time now, and must draw the same): layers scrolled, flipped and
// hidden, sprites of every size at the screen's edges, scroll words that
// change between lines. No ROM data: every byte here is from the generator
// below.
//
// video_test           checks the hashes
// video_test --print   prints them (after a change that is meant to change the picture)
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

#include "boards/bloodbro/bloodbro.h"
#include "boards/cabal/cabal.h"
#include "boards/toki/toki.h"
#include "romset/crc32.h"

using namespace tad;

namespace {

constexpr u32 kBloodbro = 0xff7b87b7, kToki = 0x67531641, kCabal = 0x477f74a4;
constexpr int kStates = 240;

u64 rng_state;
u32 rnd() {
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 7, rng_state ^= rng_state << 17;
    return static_cast<u32>(rng_state >> 16);
}

std::vector<u8> bytes(size_t n) {
    std::vector<u8> v(n);
    for (u8 &b : v) b = static_cast<u8>(rnd());
    return v;
}

// Words of one of several kinds: all random, mostly zero, mostly one value,
// small values, and mostly with the top bit (a sprite list mostly empty).
void fill(std::vector<u16> &v, int kind) {
    const u16 one = static_cast<u16>(rnd());
    for (u16 &w : v) {
        const u32 r = rnd();
        switch (kind % 5) {
        case 0: w = static_cast<u16>(r); break;
        case 1: w = (r >> 16) % 10 ? 0 : static_cast<u16>(r); break;
        case 2: w = (r >> 16) % 4 ? one : static_cast<u16>(r); break;
        case 3: w = static_cast<u16>(r & 0x01ff); break;
        default: w = (r >> 16) % 3 ? static_cast<u16>(r | 0x8000) : static_cast<u16>(r & 0x7fff); break;
        }
    }
}

template <typename T> u32 add(u32 crc, const std::vector<T> &out) {
    return romset::crc32({reinterpret_cast<const u8 *>(out.data()), out.size() * sizeof(T)}, crc);
}

u32 bloodbro_pictures() {
    rng_state = 0x9e3779b97f4a7c15ull;
    bloodbro::Video v;
    // Counts that aren't powers of two: codes past them wrap. (Each made
    // in a statement of its own, the last bank first: as arguments, the
    // order they are made in is the compiler's choice, and the hashes above
    // were taken with that one.)
    const std::vector<u8> sprites = bytes(3000 * 128);
    const std::vector<u8> tiles = bytes(5000 * 128);
    const std::vector<u8> chars = bytes(0x4000);
    v.decode(chars, tiles, sprites);
    std::vector<u16> bg(4096), fg(4096), text(4096), spr(4096), pal(4096), scr(256);
    std::vector<u32> out(static_cast<size_t>(v.kWidth) * v.kHeight);
    u32 crc = 0;
    for (int n = 0; n < kStates; ++n) {
        fill(bg, n), fill(fg, n / 5), fill(text, n / 25), fill(spr, n / 3), fill(pal, 0), fill(scr, n / 7);
        const u16 disable = n % 4 == 0 ? static_cast<u16>(rnd()) : 0;
        v.render({bg.data(), fg.data(), text.data(), spr.data(), pal.data(), disable, scr.data()}, out.data());
        crc = add(crc, out);
    }
    return crc;
}

u32 toki_pictures() {
    rng_state = 0x9e3779b97f4a7c15ull;
    toki::Video v;
    const std::vector<u8> fg_tiles = bytes(1000 * 128);
    const std::vector<u8> bg_tiles = bytes(1500 * 128);
    const std::vector<u8> sprites = bytes(3000 * 128);
    const std::vector<u8> chars = bytes(0x4000);
    v.decode(chars, sprites, bg_tiles, fg_tiles);
    std::vector<u16> text(4096), bg(4096), fg(4096), spr(4096), scr(256);
    std::vector<u16> out(static_cast<size_t>(v.kWidth) * v.kHeight);
    u32 crc = 0;
    for (int n = 0; n < kStates; ++n) {
        fill(text, n), fill(bg, n / 5), fill(fg, n / 25), fill(spr, n / 3), fill(scr, n / 7);
        if (n & 1) scr[0x28] = static_cast<u16>(rnd());  // the flip and layer order word
        const toki::Video::State state = {text.data(), bg.data(), fg.data(), spr.data(), scr.data(),
                                          n % 6 == 0 ? rnd() & 15 : 0};
        for (int y = v.kFirstLine; y < v.kFirstLine + v.kHeight; ++y) {
            if (n % 9 == 0 && y % 16 == 0) fill(scr, n + y);  // the scroll words change between lines
            v.draw_line(state, y, &out[static_cast<size_t>(y - v.kFirstLine) * v.kWidth]);
        }
        crc = add(crc, out);
    }
    return crc;
}

u32 cabal_pictures() {
    rng_state = 0x9e3779b97f4a7c15ull;
    cabal::Video v;
    const std::vector<u8> sprites = bytes(2500 * 128);
    const std::vector<u8> tiles = bytes(1500 * 128);
    const std::vector<u8> chars = bytes(1000 * 16);
    v.decode(chars, tiles, sprites);
    std::vector<u16> text(4096), bg(4096), spr(4096), pal(4096);
    std::vector<u32> out(static_cast<size_t>(v.kWidth) * v.kHeight);
    u32 crc = 0;
    for (int n = 0; n < kStates; ++n) {
        fill(text, n), fill(bg, n / 5), fill(spr, n / 3), fill(pal, 0);
        v.render({text.data(), bg.data(), spr.data(), pal.data(), (n & 8) != 0, n % 6 == 0 ? rnd() & 7 : 0}, out.data());
        crc = add(crc, out);
    }
    return crc;
}

}  // namespace

int main(int argc, char **argv) {
    const u32 bloodbro = bloodbro_pictures(), toki = toki_pictures(), cabal = cabal_pictures();
    if (argc > 1 && !std::strcmp(argv[1], "--print")) {
        std::printf("constexpr u32 kBloodbro = 0x%08x, kToki = 0x%08x, kCabal = 0x%08x;\n", bloodbro, toki, cabal);
        return 0;
    }
    int failures = 0;
    const auto check = [&](const char *board, u32 got, u32 want) {
        if (got == want) return;
        std::printf("FAIL: %s's pictures hash %08x, not %08x\n", board, got, want);
        ++failures;
    };
    check("Blood Bros.", bloodbro, kBloodbro);
    check("Toki", toki, kToki);
    check("Cabal", cabal, kCabal);
    std::printf(failures ? "video_test: %d failure(s)\n" : "video_test: all passed\n", failures);
    return failures ? 1 : 0;
}
