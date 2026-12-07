// SPDX-License-Identifier: GPL-3.0-or-later
// frontend::Agent on a board of the test's own: a work RAM with an enemy
// table, player 1's lives and crosshair, and a game flag. No frames run;
// the test sets the RAM as the game would.
#include <array>
#include <cstdio>

#include "frontend/agent.h"
#include "synthetic.h"

using namespace tad;
using synthetic::check;

namespace {

constexpr u32 kBase = 0x1000, kSlots = 0x1100, kStride = 0x20;
constexpr u32 kFlag = 0x1000, kLives = 0x1002, kAimX = 0x1004, kAimY = 0x1006, kShield = 0x1008, kShieldTime = 0x1009;
constexpr int kX = 2, kY = 4, kHits = 6, kHalfW = 8, kHalfH = 10, kBoxUp = 12;

class Board : public Game, public Inspect {
public:
    std::array<u16, 0x400> ram{};
    std::array<u32, 256 * 224> picture{};
    std::vector<s16> sound;
    std::vector<DipSetting> no_dips;

    void reset() override {}
    void run_frame(const Inputs &) override {}
    const u32 *frame() const override { return picture.data(); }
    VideoInfo video() const override { return {256, 224, 60.0}; }
    const std::vector<s16> &audio() const override { return sound; }
    int audio_rate() const override { return 48000; }
    const std::vector<DipSetting> &dip_settings() const override { return no_dips; }
    u32 dips() const override { return 0; }
    void set_dips(u32) override {}
    Inspect *inspect() override { return this; }

    std::vector<GfxBank> gfx_banks() const override { return {}; }
    std::vector<u32> palette() const override { return {}; }
    void graphics_changed() override {}
    std::vector<TileLayer> tile_layers() const override { return {}; }
    Cell cell(int, int, int) const override { return {}; }
    void set_cell(int, int, int, const Cell &) override {}
    std::vector<SpriteInfo> sprites() const override { return {}; }

    RamView work_ram() const override { return {kBase, ram}; }
    bool poke(u32 address, u8 value) override {
        u16 &w = ram[(address - kBase) >> 1];
        w = address & 1 ? static_cast<u16>((w & 0xff00) | value) : static_cast<u16>((w & 0x00ff) | value << 8);
        return true;
    }
    GameState game_state() const override {
        GameState g;
        g.playing = work_ram().byte(kFlag) != 0;
        g.section = g.playing ? "1-1" : "title";
        return g;
    }
    std::vector<CatalogTable> catalog_tables() const override {
        CatalogTable t;
        t.base = kSlots;
        t.stride = kStride;
        t.count = 4;
        t.x = kX;
        t.y = kY;
        t.hits = kHits;
        t.half_w = kHalfW;
        t.half_h = kHalfH;
        t.box_up = kBoxUp;
        return {t};
    }
    PlayAids play_aids() const override {
        PlayAids a;
        a.lives = kLives;
        a.shield = kShield;
        a.shield_bits = 0x02;
        a.shield_time = kShieldTime;
        a.shield_min = 0x40;
        a.aim_x = kAimX;
        a.aim_y = kAimY;
        a.aim_dy = -16;
        a.bomb = kButton3;
        a.no_kill = 99;
        return a;
    }

    void put(u32 address, int value, int size = 2) {
        for (int i = 0; i < size; ++i) poke(address + static_cast<u32>(i), static_cast<u8>(value >> (8 * (size - 1 - i))));
    }
    int byte(u32 address) const { return work_ram().byte(address); }
    u32 slot(int i) const { return kSlots + static_cast<u32>(i) * kStride; }
    void enemy(int i, int type, int x, int y, int hits, int box_up = 0) {
        put(slot(i), type << 8);
        put(slot(i) + kX, x);
        put(slot(i) + kY, y);
        put(slot(i) + kHits, hits, 1);
        put(slot(i) + kHalfW, 8);
        put(slot(i) + kHalfH, 8);
        put(slot(i) + kBoxUp, box_up);
    }
};

}  // namespace

int main() {
    Board b;
    frontend::Agent a(b);
    check(a.usable(), "a board with aids and an enemy table: the agent plays");

    check(a.inputs().player[0] == kCoin, "no game on: a coin");
    for (int i = 1; i < 60; ++i) a.inputs();
    check(a.inputs().player[0] == kStart, "then start");

    b.put(kFlag, 0x100);
    b.put(kLives, 3 << 8);
    b.put(kAimX, 50);
    b.put(kAimY, 50);
    // An enemy of 5 hits; one that can't be killed; one whose field keeps a
    // count of its own (it reads 0 as it comes); one off the screen.
    b.enemy(0, 0x11, 100, 110, 5, 10);
    b.enemy(1, 0x12, 52, 52, 99);
    b.enemy(2, 0x13, 54, 54, 0);
    b.enemy(3, 0x14, 300, 50, 3);
    a.after_frame();
    check(b.byte(b.slot(0) + kHits) == 5, "a thing's first frame: left as it is (its fields can be the last thing's)");
    a.after_frame();
    check(b.byte(b.slot(0) + kHits) == 1 && b.byte(b.slot(3) + kHits) == 1, "then one hit left");
    check(b.byte(b.slot(1) + kHits) == 99, "99, what can't be killed: left");
    b.put(b.slot(2) + kHits, 7, 1);
    a.after_frame();
    check(b.byte(b.slot(2) + kHits) == 7, "a field that read 0 as it came: not hits, left");
    b.put(kLives, 1 << 8);
    a.after_frame();
    check(b.byte(kLives) == 3, "lives kept");
    check(b.byte(kShield) == 0 && b.byte(kShieldTime) == 0, "player 1 not about: no shield");
    b.put(kShield, 0x0105);
    a.after_frame();
    check(b.byte(kShield) == 0x03 && b.byte(kShieldTime) == 0x40, "player 1 about: shielded");
    b.put(kShield, 0x0120);
    a.after_frame();
    check(b.byte(kShield) == 0x03 && b.byte(kShieldTime) == 0x40, "and kept so");
    b.put(kShield, 0x0160);
    a.after_frame();
    check(b.byte(kShieldTime) == 0x60, "a longer time: left");

    const u32 in = a.inputs().player[0];
    check(in == (kButton1 | kRight | kDown), "fires, steering to the nearest it can kill, at its box");
    b.put(kAimX, 100);
    b.put(kAimY, 101);
    check(a.inputs().player[0] == kButton1, "on its box: only fires");
    b.enemy(0, 0x11, 100, 110, 1, 10);
    for (int i = 0; i < 400; ++i) {
        a.inputs();
        a.after_frame();
    }
    // Nothing else it can kill is on the screen: to the middle.
    check(a.inputs().player[0] == (kButton1 | kRight | kDown), "aimed at for long to no end: left");
    // It's hit for good, and the slot's next thing, of the same type, comes
    // with no frame between.
    b.put(b.slot(0) + kHits, 0, 1);
    a.after_frame();
    b.put(b.slot(0) + kHits, 3, 1);
    a.after_frame();
    check(b.byte(b.slot(0) + kHits) == 1, "the slot's next thing of the same type: one hit left");
    check(a.inputs().player[0] == kButton1, "and aimed at again");

    b.enemy(0, 0x15, 60, 60, 4);
    b.enemy(3, 0x16, 70, 60, 4);
    a.after_frame();
    a.after_frame([&](u32 slot) { return slot == b.slot(3); });
    check(b.byte(b.slot(0) + kHits) == 1 && b.byte(b.slot(3) + kHits) == 4, "a slot the caller leaves: left");

    b.put(kFlag, 0);
    b.enemy(0, 0x17, 60, 60, 4);
    a.after_frame();
    a.after_frame();
    check(b.byte(b.slot(0) + kHits) == 4, "no game on: no aids");

    std::printf("%s\n", synthetic::failures ? "FAILED" : "all passed");
    return synthetic::failures ? 1 : 0;
}
