// SPDX-License-Identifier: GPL-3.0-or-later
// Checks what the editor reads of Blood Bros.' program, on a program put
// together here (no game data): the scenes found by the code that loads
// them, each with its maps (or none, keeping the scene before's), its
// objects and its enemy script, and the game's state and what is on screen
// read from its RAM.
#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <vector>

#include "boards/bloodbro/bloodbro_game.h"
#include "cpu/m68k/m68k.h"
#include "synthetic.h"

using namespace tad;
using namespace synthetic;

namespace {

struct Program {
    std::vector<u8> bytes = std::vector<u8>(0x4000, 0);
    void words(u32 at, std::initializer_list<u16> ws) {
        for (u16 w : ws) {
            bytes[at++] = static_cast<u8>(w >> 8);
            bytes[at++] = static_cast<u8>(w);
        }
    }
    void put_long(u32 at, u32 v) { words(at, {static_cast<u16>(v >> 16), static_cast<u16>(v)}); }
};

constexpr u32 kTable = 0x800, kRoutines = 0x900, kBgCopy = 0x200, kFgCopy = 0x240;
constexpr u32 kObjectA = 0x300, kObjectB = 0x340, kHandlers = 0x400, kRecords = 0x700, kScript = 0xc00, kMoves = 0xd00;
constexpr u32 kTiles = 0x1700, kFrames = 0x1800, kFrameScript = 0x1880, kPalettes = 0x2000, kFirstPalette = 0x3000;
constexpr u32 kPerFrame = 0x1a40, kFallSprite = 0x1c00, kFallPut = 0x1c20, kFallTiles = 0x1c50, kClearCells = 0x1c80;
constexpr u32 kRunStep = 0x1cc0, kSink = 0x1d00, kSinkTiles = 0x1d40, kPutTiles = 0x1d80, kSinkLayer = 0x1dc0;

Program program() {
    Program p;
    // Some code before, then the scene loader and the setup call after it.
    p.words(0x100, {0x4e71, 0x41f9, 0, kTable, 0x41f0, 0x0000, 0x13d8, 0x0008, 0x5c29, 0x4e71});
    p.words(0x140, {0x41f9, 0, kRoutines, 0x2070, 0x0000, 0x4e90, 0x4e75});
    // The map copiers.
    p.words(kBgCopy, {0x43f9, 0x0008, 0xc000, 0x3e3c, 0x000f, 0x3c3c, 0x000f, 0x4e75});
    p.words(kFgCopy, {0x43f9, 0x0008, 0xd000, 0x3e3c, 0x000f, 0x3c3c, 0x000f, 0x4e75});
    // Three scenes: id, gauge, left, right, y...
    p.words(kTable, {0x1108, 0x20b8, 0x9000, 0, 0x120c, 0x18c0, 0x9000, 0, 0x2110, 0x20b8, 0x9000, 0});
    // The routines that put objects' records into their slots, and the
    // loop over the enemies that calls each one's routine by its type.
    p.words(kObjectA, {0x1358, 0x0000, 0x1358, 0x0003, 0x1369, 0x0003, 0x004c, 0x3358, 0x0018, 0x4e75});
    p.words(kObjectB, {0x1358, 0x0000, 0x41e8, 0x0001, 0x3358, 0x0006, 0x3358, 0x0008, 0x4e75});
    p.words(0x380, {0x41f9, 0x0008, 0x18a0, 0x4e71, 0x4e71, 0x4e71, 0x4e71, 0x4e71, 0x47fa,
                    static_cast<u16>(kHandlers - 0x392), 0x2673, 0x0000, 0x4e93, 0x4e75});
    for (u32 t : {0x11u, 0x12u}) p.put_long(kHandlers + 4 * t, 0x600);
    // The routine of the enemies 11 and 12 runs their moves' commands by a
    // table of handlers, whose 08 goes on elsewhere.
    p.words(0x600, {0x2c68, 0x0034, 0x7000, 0x1028, 0x0030, 0xe588, 0x47fa, 0x660 - 0x60e, 0x2673, 0x0000, 0x4e93, 0x4e75});
    p.put_long(0x660 + 8 * 4, 0x6a0);
    // After a scene: 5-4 (id 54) ends the game, any other goes on.
    p.words(0x1f00, {0x0c39, 0x0054, 0x0008, 0x5c29, 0x6600, 0x0002, 0x4e75});
    p.words(0x6a0, {0x4dee, 0x0001, 0x2c56, 0x4e75});
    p.put_long(kHandlers + 4 * 0x15, 0x640);
    p.put_long(kRoutines, 0xe00);
    p.put_long(kRoutines + 4, 0xa40);
    p.put_long(kRoutines + 8, 0xa80);
    // 1-1 sets both maps up; 1-2 only the background; 2-1 none of them,
    // and a map past its rts doesn't count.
    // 1-1 also puts two objects of one kind into slots 831c0 on (a loop of
    // two) and one of the other into 822c0, and sets its enemy script.
    p.words(0xe00, {0x41f9, 0, 0x1000, 0x4eb9, 0, kBgCopy, 0x41f9, 0, 0x1200, 0x4eb9, 0, kFgCopy,
                    0x41fa, static_cast<u16>(kRecords - 0xe1a), 0x43f9, 0x0008, 0x31c0, 0x7e01, 0x4eb9, 0, kObjectA,
                    0x43e9, 0x0060, 0x51cf, 0xfff4, 0x43f9, 0x0008, 0x22c0, 0x4eb9, 0, kObjectB, 0x4eb9, 0, 0xb00,
                    0x4e75});
    p.words(0xb00, {0x23fc, 0, kScript, 0x0008, 0x59e4, 0x4e75});
    // type, hp, x, y, half width, half height, three longs; then type 2,
    // -, two words, x, y, a word, hp, -, half width, half height, two longs.
    p.words(kRecords, {0x0410, 0x0028, 0x0050, 0x0028, 0x0018, 0, 0, 0, 0, 0, 0});
    p.words(kRecords + 22, {0x040c, 0x00d8, 0x0050, 0x0028, 0x0018, 0, 0, 0, 0, 0, 0});
    // The first one's tile script, and its place in the foreground (column
    // 2 of row 1): two tiles, 60 bytes on, a tile; debris, a new box, the
    // step's end; a routine, three tiles from the start again, the end.
    p.put_long(kRecords + 14, kTiles);
    p.put_long(kRecords + 18, 0x8d044);
    p.words(kTiles, {0x4408, 0x440a, 0xfffb, 0x003c, 0x0001, 0xfffa, 1, 2, 3, 4, 0xfffd, 5, 6, 0xfffc, 0xfff9, 2,
                     0x4409, 0x440b, 0x440d, 0xfffe, 0x4400});
    // In 1-1's foreground map, under where the script writes: a tile.
    p.words(0x1200 + 2 * (1 * 16 + 2), {0x5001});
    // The sprite object: frame 1, at 128, 72; its script: a box, frame 2,
    // debris, frame 2 again (no new look), a routine, the end.
    p.words(kRecords + 44, {0x0200, 0, 0x0001, 0x0080, 0x0048, 0, 0x0800, 0x0038, 0x0008, 0, 0, 0, kFrameScript});
    p.words(kFrameScript, {0xfffd, 1, 2, 0x0002, 0xfffa, 1, 2, 3, 4, 0x0002, 0xfff9, 3, 0xfffe, 0x0005});
    // The frames (main table): each one sprite of a tile, the last.
    p.put_long(kFrames + 4, kFrames + 0x40);
    p.put_long(kFrames + 8, kFrames + 0x50);
    p.words(kFrames + 0x40, {0xfff8, 0xfff0, 0x1003, 0x0100});
    p.words(kFrames + 0x50, {0x0000, 0x0000, 0x1000, 0x0200});
    // The palette: a scene's setup loads its colours (from kPalettes, 600
    // bytes a scene) over the buffer the game's start fills (from
    // kFirstPalette); the buffer goes to the palette RAM in four parts.
    p.words(0x1900, {0x41f9, 0, kPalettes, 0x1039, 0x0008, 0x5c28, 0x0280, 0x0000, 0x00ff, 0xc0fc, 0x0600, 0x4e75});
    p.words(0x1920, {0x41f9, 0, kFirstPalette, 0x43f9, 0x0008, 0x6c5c, 0x45f9, 0x0008, 0x5c3e, 0x4e75});
    p.words(0x1940, {0x41f9, 0x0008, 0x6c5c});
    const u32 parts[] = {0x8e800, 0x8f600, 0x8f000, 0x8f200};
    for (u32 k = 0; k < 4; ++k) {
        p.words(0x1946 + 16 * k, {0x43f9, 0, 0, 0x303c, 0x007f, 0x22d8, 0x51c8, 0xfffc});
        p.put_long(0x1948 + 16 * k, parts[k]);
    }
    p.words(0x1986, {0x4e75});
    p.words(kPalettes + 0x600, {0x0123});          // 1-2's first colour
    p.words(kPalettes + 0x600 + 0x200, {0x0456});  // its 101st
    p.words(kFirstPalette + 0x200, {0x0789});      // the start's 101st
    // The script: an enemy 11 (20 frames to the next step); if object
    // 831c0 is broken go on at c20; wait 60; an enemy 15; go back to the
    // start. At c20: while more than 5 are left go back; then stop.
    p.words(kScript, {0x1114, 0, kMoves, 0xf200, 0x0008, 0x31c1, 0, kScript + 0x20, 0xf13c, 0x1540, 0, kMoves + 0x20,
                      0x8000, 0, kScript});
    p.words(kScript + 0x20, {0xf605, 0, kScript, 0x0000});
    // The enemy 11's moves put it at 264, 65; the 15's begin otherwise.
    p.words(kMoves, {0x0105, 0x0400, 0x0108, 0x0000, 0x0041, 0x0000, 0x2300});
    p.words(kMoves + 0x20, {0x0200, 0x0000});
    p.words(0xa40, {0x7000, 0x41f9, 0, 0x1400, 0x4eb9, 0, kBgCopy, 0x4e75});
    p.words(0xa80, {0x4e75, 0x41f9, 0, 0x1600, 0x4eb9, 0, kBgCopy});

    // What falls: each scene's routine of each frame, by the scene, as the
    // setups are called (1-1's at 1b00; the others none); the routines that
    // start a fall (a sprite; a layer, putting tiles or not), clear a
    // script's cells, run its next step.
    p.words(0x1a00, {0x1039, 0x0008, 0x5c28, 0x0240, 0x00ff, 0xe548, 0x41f9, 0, kPerFrame, 0x2070, 0x0000, 0x4e90,
                     0x4e75});
    p.put_long(kPerFrame, 0x1b00);
    p.put_long(kPerFrame + 4, 0x1ae0);
    p.put_long(kPerFrame + 8, 0x1ae0);
    p.words(0x1ae0, {0x4e75});
    p.words(kFallSprite, {0x234a, 0x0050, 0x08e9, 0x0002, 0x0001, 0x3358, 0x0008, 0x3358, 0x001c, 0x4e75});
    p.words(kFallPut, {0x234a, 0x0050, 0x08e9, 0x0002, 0x0001, 0x237c, 0, 0, 0x0018, 0x237c, 0, 0, 0x001c, 0x2869,
                       0x0034, 0x4e75});
    p.words(kFallTiles, {0x234a, 0x0050, 0x08e9, 0x0002, 0x0001, 0x237c, 0, 0, 0x0018, 0x237c, 0, 0, 0x001c, 0x3358,
                         0x0024, 0x4e75});
    p.words(kClearCells, {0x117c, 0, 0, 0x7000, 0x2268, 0x0014, 0x2468, 0x0034, 0x3219, 0x6b04, 0x34c0, 0x4e75});
    p.words(kRunStep, {0x4a28, 0, 0x6704, 0x0828, 0x0001, 0x0001, 0x6602, 0x2268, 0x0014, 0x2468, 0x0034, 0x3019,
                       0x6b04, 0x34c0, 0x4e75});
    // 1-1's: once object 831c0 breaks (or the scene's enemies are all
    // beaten), sprite 822c0 sinks, 831c0 puts its tiles and the foreground
    // sinks, 83220 goes...
    p.words(0x1b00, {0x0839, 0x0002, 0x0008, 0x31c1, 0x6600, 0x0042, 0x0839, 0x0006, 0x0008, 0x5c26, 0x6600, 0x000e,
                     0x0839, 0x0001, 0x0008, 0x31c1, 0x6700, 0x002a,
                     0x41fa, static_cast<u16>(kSink - 0x1b26), 0x43f9, 0x0008, 0x22c0, 0x4eb9, 0, kFallSprite,
                     0x41fa, static_cast<u16>(kSinkTiles - 0x1b36), 0x43f9, 0x0008, 0x31c0, 0x4eb9, 0, kFallPut,
                     0x13fc, 0x0000, 0x0008, 0x3220});
    // ... and once 83220 breaks (lea, then btst #1, 1(a0)): the foreground
    // sinks, 831c0 runs two steps and its script's first step's cells go
    // to 0, 822c0 goes (a loop of one).
    p.words(0x1b4c, {0x0839, 0x0002, 0x0008, 0x3221, 0x6600, 0x0064, 0x41f9, 0x0008, 0x3220, 0x0828, 0x0001, 0x0001,
                     0x6700, 0x0054,
                     0x41fa, static_cast<u16>(kSinkLayer - 0x1b6a), 0x43f9, 0x0008, 0x3220, 0x4eb9, 0, kFallTiles,
                     0x41f9, 0x0008, 0x31c0, 0x4eb9, 0, kRunStep, 0x41f9, 0x0008, 0x31c0, 0x4eb9, 0, kRunStep,
                     0x41f9, 0x0008, 0x31c0, 0x217c, 0, kTiles, 0x0014, 0x4eb9, 0, kClearCells,
                     0x43f9, 0x0008, 0x22c0, 0x7e00, 0x7000, 0x1340, 0x0000, 0x43e9, 0x0060, 0x51cf, 0xfff6, 0x4e75});
    // The sprite: frame 2 at y 72, depth 5, down to 80 shaking by 1, half a
    // line a frame; then frame 1 at 96, depth 7, down to 98; 16 to the
    // right, down to 99; gone.
    p.words(kSink, {0x0002, 0x0048, 0x0005, 0x0050, 0x0001, 0x8000, 0x0001, 0x0060, 0x0007, 0x0062, 0x8000, 0x0010,
                    0x0063, 0xffff});
    // The tile object: its tiles (two, 60 bytes on, one), then the
    // foreground down to -8 shaking by 2, half a line a frame; a cell
    // cleared, down to -16; two cleared, the end.
    p.words(kSinkTiles, {0, kPutTiles, 0x0002, 0x8000, 0xfff8, 0x0008, 0xd084, 0x0000, 0xfff0, 0x0008, 0xd044, 0x0001,
                         0x0000});
    p.words(kPutTiles, {0x6001, 0x6002, 0xfffb, 0x003c, 0x6003, 0xffff});
    // The layer alone: down to -4, still; a cell cleared, the end.
    p.words(kSinkLayer, {0x0000, 0x8000, 0xfffc, 0x0008, 0xd048, 0x0000, 0x0000});
    return p;
}

// 64 KB of memory for the 68000, big-endian.
struct Memory final : m68k::Bus {
    std::vector<u8> m = std::vector<u8>(0x10000, 0);
    u8 read8(u32 a) override { return m[a & 0xffff]; }
    u16 read16(u32 a) override { return static_cast<u16>(m[a & 0xffff] << 8 | m[(a + 1) & 0xffff]); }
    void write8(u32 a, u8 v) override { m[a & 0xffff] = v; }
    void write16(u32 a, u16 v) override {
        m[a & 0xffff] = static_cast<u8>(v >> 8);
        m[(a + 1) & 0xffff] = static_cast<u8>(v);
    }
    void words(u32 a, std::initializer_list<u16> ws) {
        for (u16 w : ws) write16(a, w), a += 2;
    }
};

struct Ram {
    std::vector<u16> words = std::vector<u16>(0x6000 / 2, 0);
    void byte(u32 address, u8 v) {
        u16 &w = words[(address - 0x80000) >> 1];
        w = address & 1 ? static_cast<u16>((w & 0xff00) | v) : static_cast<u16>((w & 0x00ff) | (v << 8));
    }
    RamView view() const { return {0x80000, words}; }
};

}  // namespace

int main() {
    namespace ram = bloodbro::ram;
    std::printf("bloodbro: scenes\n");
    const Program p = program();
    const std::vector<SceneInfo> scenes = bloodbro::find_scenes(p.bytes);
    check(scenes.size() == 3, "three scenes, up to the table's end");
    if (scenes.size() == 3) {
        check(scenes[0].name == "1-1" && scenes[1].name == "1-2" && scenes[2].name == "2-1", "named by their ids");
        check(scenes[1].enemies == 12 && scenes[1].left == 0x18 && scenes[1].right == 0xc0, "gauge and walk limits");
        check(scenes[0].entry == kTable + 0 && scenes[2].entry == kTable + 16 && scenes[1].setup == 0xa40,
              "their table entries and setup routines");
        check(scenes[0].maps.size() == 2 && scenes[0].maps[0].layer == 0 && scenes[0].maps[0].address == 0x1000 &&
                  scenes[0].maps[1].layer == 1 && scenes[0].maps[1].address == 0x1200,
              "1-1: a background and a foreground map");
        check(scenes[1].maps.size() == 1 && scenes[1].maps[0].layer == 0 && scenes[1].maps[0].address == 0x1400,
              "1-2: the background only");
        check(scenes[2].maps.empty(), "2-1: none (a map after the rts is not its)");

        const std::vector<SceneObject> &o = scenes[0].objects;
        check(o.size() == 3, "1-1: three objects");
        if (o.size() == 3) {
            check(o[0].record == kRecords && o[0].slot == 0x831c0 && o[0].type == 4 && o[0].hp.value == 0x10 &&
                      o[0].hp.address == kRecords + 1 && o[0].x.value == 40 && o[0].y.value == 80 &&
                      o[0].half_w.value == 40 && o[0].half_h.value == 24 && o[0].screen_dy == -16 && o[0].tiles,
                  "the first: its record, slot, hits, box and where they are in the ROM; drawn in tiles");
            check(o[1].record == kRecords + 22 && o[1].slot == 0x83220 && o[1].x.value == 216 && o[1].hp.value == 12,
                  "the loop's second: the next record, the next slot");
            check(o[2].record == kRecords + 44 && o[2].slot == 0x822c0 && o[2].x.value == 128 &&
                      o[2].x.address == kRecords + 50 && o[2].hp.value == 8 && o[2].half_w.value == 56 && !o[2].tiles,
                  "then one of the other kind, its record going on from there, drawn as sprites");
            check(o[0].points.address == kRecords + 10 && o[0].points.size == 4 && o[0].script == kTiles &&
                      o[0].drops.size() == 1 && o[0].drops[0].which.value == 2 && o[0].drops[0].which.address == kTiles + 30 &&
                      o[0].drops[0].hit == 32,
                  "the tile object's points (a long of its record), its hit script and the drop in its second stage");
            check(o[2].points.address == kRecords + 62 && o[2].script == kFrameScript && o[2].drops.size() == 1 &&
                      o[2].drops[0].which.value == 3 && o[2].drops[0].which.address == kFrameScript + 22 &&
                      o[2].drops[0].hit == 24,
                  "the sprite object's: a picture a stage, so its drop in the third");
        }
        check(scenes[1].objects.empty() && !scenes[1].script, "1-2: no objects, no script");

        check(scenes[0].script == kScript, "1-1's enemy script, from the routine its setup calls");
        const std::vector<SpawnStep> &st = scenes[0].steps;
        check(st.size() == 7, "seven steps it can get to");
        if (st.size() == 7) {
            using K = SpawnStep::Kind;
            check(st[0].kind == K::Spawn && st[0].at == kScript && st[0].type.value == 0x11 && st[0].wait.value == 20 &&
                      st[0].moves == kMoves && st[0].x.value == 264 && st[0].x.address == kMoves + 4 &&
                      st[0].y.value == 65 && st[0].y.address == kMoves + 8 && st[0].screen_dy == -16,
                  "an enemy 11, 20 frames on, coming in at 264, 65");
            check(st[0].alike == std::vector<int>{0x11, 0x12} && st[0].shared == 1, "it can be an 11 or a 12");
            check(st[0].own_moves && !st[3].own_moves, "the 11's routine runs the shared moves' commands; the 15's its own");
            check(st[1].kind == K::If && st[1].target == kScript + 0x20 && st[1].object == 0x831c0,
                  "if object 831c0 broke, go to c20");
            check(st[2].kind == K::Wait && st[2].wait.value == 60, "wait 60 frames");
            check(st[3].kind == K::Spawn && st[3].type.value == 0x15 && !st[3].x && st[3].alike == std::vector<int>{0x15},
                  "an enemy 15, whose moves don't begin by putting it somewhere");
            check(st[4].kind == K::Goto && st[4].target == kScript, "go back to the start");
            check(st[5].kind == K::If && st[5].target == kScript && st[5].text.find("more than 5") != std::string::npos,
                  "at c20: while more than 5 enemies are left, go back");
            check(st[6].kind == K::End, "then stop");
        }

        // What falls, from each scene's routine of each frame.
        check(scenes[0].routine == 0x1b00 && scenes[1].routine == 0x1ae0 && scenes[1].falls.empty(),
              "each scene's routine of each frame, by the table its call reads; 1-2's makes nothing fall");
        using F = SceneFall::Kind;
        auto starts = [](const SceneFall &f, u32 slot, u32 record, F kind) {
            for (const SceneFall::Start &s : f.starts)
                if (s.slot == slot && s.record == record && s.kind == kind) return true;
            return false;
        };
        const std::vector<SceneFall> &fa = scenes[0].falls;
        check(fa.size() == 2, "1-1: two blocks");
        if (fa.size() == 2) {
            check(fa[0].at == 0x1b00 && fa[0].trigger == 0x831c0 && fa[0].starts.size() == 2 &&
                      starts(fa[0], 0x822c0, kSink, F::Sprite) && starts(fa[0], 0x831c0, kSinkTiles, F::PutTiles),
                  "the first: once 831c0 breaks, sprite 822c0 sinks, 831c0 puts its tiles and the foreground sinks");
            check(fa[0].removed == std::vector<u32>{0x83220} && fa[0].cleared.empty() && fa[0].steps.empty(),
                  "... and 83220 goes");
            check(fa[1].at == 0x1b4c && fa[1].trigger == 0x83220 && fa[1].starts.size() == 1 &&
                      starts(fa[1], 0x83220, kSinkLayer, F::Tiles),
                  "the second: its trigger by lea, then btst #1, 1(a0); the foreground sinks with no tiles put");
            check(fa[1].steps.size() == 1 && fa[1].steps[0] == std::pair<u32, int>{0x831c0, 2} &&
                      fa[1].cleared.size() == 1 && fa[1].cleared[0] == std::pair<u32, u32>{0x831c0, kTiles} &&
                      fa[1].removed == std::vector<u32>{0x822c0},
                  "831c0 runs two steps, its script's first step's cells go to 0, 822c0 goes (a loop of one)");
        }
    }
    {
        Program other = program();
        other.words(0x1a00, {0x1038});  // not the call by the scene
        const std::vector<SceneInfo> s = bloodbro::find_scenes(other.bytes);
        check(s.size() == 3 && !s[0].routine && s[0].falls.empty(), "no routine of each frame found: nothing falls");
    }
    {
        Program other = program();
        other.words(0x110, {0x5c2a});  // it loads another byte: not the loader
        check(bloodbro::find_scenes(other.bytes).empty(), "another program: no scenes");
    }
    {
        // A program being edited has addresses that lead nowhere: past its
        // end, or so near the end of 32 bits that a size added wraps. The
        // scenes before are found; nothing is read out of the program and
        // the search ends.
        Program other = program();
        other.put_long(kRoutines + 4, 0xffffffff);  // 1-2's setup
        check(bloodbro::find_scenes(other.bytes).size() == 1, "a setup at ffffffff: the scenes before it");
        other = program();
        other.put_long(kRoutines + 4, 0xfffffffe);
        check(bloodbro::find_scenes(other.bytes).size() == 1, "at fffffffe");
        other = program();
        other.put_long(0x102 + 2, 0xfffffff8);  // the scene table
        check(bloodbro::find_scenes(other.bytes).empty(), "the scene table at fffffff8: no scenes");
        other = program();
        other.put_long(0x102 + 2, static_cast<u32>(other.bytes.size()) + 0x100000);
        check(bloodbro::find_scenes(other.bytes).empty(), "past the program's end: no scenes");
        other = program();
        other.put_long(kScript + 2, 0xfffffffe);  // the first enemy's moves
        other.put_long(kScript + 0x0c, 0xfffffffe);  // where the if goes
        const std::vector<SceneInfo> s = bloodbro::find_scenes(other.bytes);
        check(s.size() == 3 && !s[0].steps.empty() && !s[0].steps[0].x, "a script's addresses at fffffffe: the steps, no place");
    }

    std::printf("bloodbro: game state\n");
    Ram r;
    r.byte(ram::kAttractScreen, 4);
    check(bloodbro::game_state(r.view(), scenes).section == "TAD logo", "the TAD logo");
    r.byte(ram::kAttractScreen, 2);
    check(bloodbro::game_state(r.view(), scenes).section == "title", "the title");
    r.byte(ram::kAttractScreen, 0);
    check(bloodbro::game_state(r.view(), scenes).section == "high scores", "the high scores");

    r.byte(ram::kGameFlags, 0x01);
    r.byte(ram::kAttractScreen, 1);
    r.byte(ram::kScene, 0);
    r.byte(ram::kSceneId, 0x11);
    GameState g = bloodbro::game_state(r.view(), scenes);
    check(g.section == "demo 1-1" && g.scene == 0, "the demo, in 1-1");

    r.byte(ram::kGameFlags, 0x80);
    r.byte(ram::kScene, 1);
    r.byte(ram::kSceneId, 0x12);
    r.byte(ram::kEnemies, 12);
    r.byte(ram::kEnemiesLeft, 5);
    g = bloodbro::game_state(r.view(), scenes);
    check(g.section == "1-2" && g.scene == 1 && g.enemies == 12 && g.enemies_left == 5,
          "a game in 1-2, 5 of 12 enemies left");

    r.byte(ram::kSceneId, 0x21);  // the index and the id disagree: between scenes
    g = bloodbro::game_state(r.view(), scenes);
    check(g.section == "game" && g.scene == -1 && g.enemies == -1, "between scenes: a game, no scene");

    // On screen: 1-1's objects (one broken) and the enemies (a type of 50 or
    // more is no enemy).
    r.byte(ram::kScene, 0);
    r.byte(ram::kSceneId, 0x11);
    r.byte(0x859e4 + 2, 0x0c);
    r.byte(0x859e4 + 3, 0x06);
    check(bloodbro::game_state(r.view(), scenes).script == kScript + 6, "the step the script is at");
    const auto word = [&](u32 a, int v) {
        r.byte(a, static_cast<u8>(v >> 8));
        r.byte(a + 1, static_cast<u8>(v));
    };
    // The rank's timers as the scene's start (14a32) leaves them: its intro;
    // once its main loop counts one down, not.
    word(ram::kRankTimer, 0x3c);
    word(ram::kRankStep, 0x258);
    word(ram::kRankStepTimer, 0x258);
    check(bloodbro::game_state(r.view(), scenes).intro, "the scene's timers as it begins: its intro");
    word(ram::kRankTimer, 0x3b);
    word(ram::kRankStepTimer, 0x257);
    check(!bloodbro::game_state(r.view(), scenes).intro, "counted down: the intro is over");
    word(ram::kRankTimer, 0x3c);
    check(!bloodbro::game_state(r.view(), scenes).intro, "one back round, not the other: still over");
    const auto slot = [&](u32 at, u8 type, u8 flags, int x, int y, int dy, int hw, int hh, u8 hp) {
        r.byte(at, type);
        r.byte(at + 1, flags);
        word(at + 0x18, x);
        word(at + 0x1c, y);
        word(at + 0x46, dy);
        word(at + 0x48, hw);
        word(at + 0x4a, hh);
        r.byte(at + 0x4c, hp);
    };
    slot(0x831c0, 4, 0, 40, 80, 0, 40, 24, 7);
    slot(0x83220, 4, 0x04, 216, 80, 0, 40, 24, 0);
    slot(0x818a0, 0x11, 0, 100, 65, 8, 6, 18, 1);
    slot(0x818a0 + 0x60, 0x55, 0, 10, 10, 0, 4, 4, 1);
    const std::vector<LiveObject> live = bloodbro::live_objects(r.view(), scenes, 0);
    check(live.size() == 3, "two objects and an enemy (the third object's slot is empty)");
    if (live.size() == 3) {
        check(live[0].kind == LiveObject::Kind::Object && live[0].x == 40 && live[0].y == 64 && live[0].hp == 7 &&
                  !live[0].broken,
              "an object's box on the picture: 16 lines up");
        check(live[1].broken, "the broken one");
        check(live[2].kind == LiveObject::Kind::Enemy && live[2].type == 0x11 && live[2].x == 100 && live[2].y == 41 &&
                  live[2].half_w == 6 && live[2].half_h == 18,
              "the enemy's box: its y offset up (as the enemies' hit test at 1a648 has it)");
    }
    // The scene's objects, read from the program: the tile object as its
    // area of the foreground's map (the cells its steps write, and its
    // box), then as each step leaves it.
    const std::vector<ObjectLook> looks = bloodbro::object_looks(scenes, 0, p.bytes, {kFrames, 0}, {1, 2});
    check(looks.size() == 3, "the scene's objects, one for each");
    auto at = [](const std::vector<SpriteInfo> &state, int col, int row) -> const SpriteInfo * {
        for (const SpriteInfo &s : state)
            if (s.x == col * 16 && s.y == row * 16 - 16) return &s;
        return nullptr;
    };
    auto cell = [&](const std::vector<SpriteInfo> &state, int col, int row, u32 colour, u32 code) {
        const SpriteInfo *s = at(state, col, row);
        return s && s->bank == 2 && s->colour == colour && s->tiles == std::vector<u32>{code} && s->w == 1 && s->h == 1;
    };
    if (looks.size() == 3) {
        const ObjectLook &t = looks[0];
        check(t.layer == 1 && t.states.size() == 3, "a tile object: in the foreground; as set up, then after each step");
        if (t.states.size() == 3) {
            check(t.states[0].size() == 5 * 6 && at(t.states[0], 0, 6) && !at(t.states[0], 5, 1) && !at(t.states[0], 0, 0),
                  "its whole area, in cells: columns 0-4 (its box: 0-79), rows 1 (its steps) to 6 (its box: 56-103)");
            check(cell(t.states[0], 2, 1, 5, 0x001) && cell(t.states[0], 3, 1, 0, 0),
                  "as set up: the map's cells (its setup writes none)");
            check(cell(t.states[1], 2, 1, 4, 0x408) && cell(t.states[1], 3, 1, 4, 0x40a) && cell(t.states[1], 2, 2, 0, 0x001) &&
                      cell(t.states[1], 4, 1, 0, 0),
                  "the first step: two tiles, 60 bytes on, a tile");
            check(cell(t.states[2], 2, 1, 4, 0x409) && cell(t.states[2], 3, 1, 4, 0x40b) && cell(t.states[2], 4, 1, 4, 0x40d) &&
                      cell(t.states[2], 2, 2, 0, 0x001),
                  "the second: from its place again, over the first");
        }
        check(looks[1].layer == -1 && looks[1].states.empty(), "no script, no place in video RAM: nothing");
        const ObjectLook &f = looks[2];
        check(f.layer == -1 && f.states.size() == 2, "a sprite object: its frame, and the one its script gives it");
        if (f.states.size() == 2) {
            check(f.states[0].size() == 1 && f.states[0][0].x == 120 && f.states[0][0].y == 72 - 16 - 16 &&
                      f.states[0][0].tiles == std::vector<u32>{0x100} && f.states[0][0].colour == 3 && f.states[0][0].bank == 3,
                  "frame 1 at its x, y (16 lines up)");
            check(f.states[1].size() == 1 && f.states[1][0].x == 128 && f.states[1][0].tiles == std::vector<u32>{0x200},
                  "then frame 2, once");
        }
    }
    check(bloodbro::object_looks(scenes, 3, p.bytes, {kFrames, 0}, {1, 2}).empty(), "no such scene: none");

    std::printf("bloodbro: moving a tile object\n");
    {
        // Its area is columns 0-4, rows 1-6; beside it two more cells.
        Program q = p;
        q.words(0x1200 + 2 * (1 * 16 + 5), {0x7777});
        q.words(0x1200 + 2 * (7 * 16 + 3), {0x6666});
        auto map_at = [](const Program &r, int col, int row) {
            const u32 a = 0x1200 + 2 * static_cast<u32>(row * 16 + col);
            return static_cast<u16>(r.bytes[a] << 8 | r.bytes[a + 1]);
        };
        auto word_at = [](const std::vector<u8> &b, u32 a) { return static_cast<int>(b[a] << 8 | b[a + 1]); };
        auto long_at = [&](const std::vector<u8> &b, u32 a) {
            return static_cast<u32>(word_at(b, a)) << 16 | static_cast<u32>(word_at(b, a + 2));
        };
        auto apply = [](Program r, const ScriptWrites &w) {
            for (const ScriptWrites::Write &k : w.writes) std::copy(k.bytes.begin(), k.bytes.end(), r.bytes.begin() + k.address);
            return r;
        };
        ScriptWrites w;
        std::string error;
        check(bloodbro::move_tile_object(q.bytes, 0, 0, 35, 13, w, error), "two cells right, one down (35, 13 pixels)");
        const Program moved = apply(q, w);
        check(map_at(moved, 4, 2) == 0x5001, "its cell in the map goes with it");
        check(map_at(moved, 0, 1) == 0x7777 && map_at(moved, 1, 1) == 0 && map_at(moved, 3, 1) == 0x6666,
              "the cells it went over take the place it left: from its right in its rows, from below in its columns");
        check(word_at(moved.bytes, kRecords + 2) == 72 && word_at(moved.bytes, kRecords + 4) == 96 &&
                  long_at(moved.bytes, kRecords + 18) == 0x8d088,
              "its box and the place its script writes go with it");
        const std::vector<SceneInfo> after = bloodbro::find_scenes(moved.bytes);
        const std::vector<ObjectLook> l = bloodbro::object_looks(after, 0, moved.bytes, {kFrames, 0}, {1, 2});
        check(l.size() == 3 && l[0].states.size() == 3 && cell(l[0].states[1], 4, 2, 4, 0x408) &&
                  cell(l[0].states[1], 4, 3, 0, 0x001) && !at(l[0].states[0], 0, 1),
              "its steps write where it is now");
        ScriptWrites back;
        check(bloodbro::move_tile_object(q.bytes, 0, 0, 0, 0, back, error) && apply(q, back).bytes == q.bytes,
              "moved by nothing from the program as it was: all as it was (a drag back writes over a move)");
        check(bloodbro::move_tile_object(q.bytes, 0, 0, 1000, -1000, w, error) &&
                  word_at(apply(q, w).bytes, kRecords + 2) == 40 + 11 * 16 && word_at(apply(q, w).bytes, kRecords + 4) == 80 - 16,
              "no further than the map's edge");
        check(!bloodbro::move_tile_object(q.bytes, 0, 2, 16, 0, w, error) && !error.empty(), "a sprite object: not this way");
        check(!bloodbro::move_tile_object(q.bytes, 3, 0, 16, 0, w, error), "no such scene");
    }

    // How they play: each state a while, then the fall frame by frame.
    auto frames = [](const std::vector<LookFrame> &play) {
        int n = 0;
        for (const LookFrame &f : play) n += f.frames;
        return n;
    };
    auto sprite = [](const std::vector<SpriteInfo> &picture, u32 tile, int x, int y) {
        for (const SpriteInfo &s : picture)
            if (s.bank == 3 && s.tiles == std::vector<u32>{tile} && s.x == x && (y < -100 || s.y == y)) return true;
        return false;
    };
    auto no_sprites = [](const std::vector<SpriteInfo> &picture) {
        return std::none_of(picture.begin(), picture.end(), [](const SpriteInfo &s) { return s.bank == 3; });
    };
    auto any = [](const std::vector<LookFrame> &play, auto pred) {
        return std::any_of(play.begin(), play.end(), [&](const LookFrame &f) { return pred(f.sprites); });
    };
    auto cell_at = [](const std::vector<SpriteInfo> &picture, int x, int y, u32 colour, u32 code) {
        for (const SpriteInfo &s : picture)
            if (s.bank == 2 && s.x == x && s.y == y) return s.colour == colour && s.tiles == std::vector<u32>{code};
        return false;
    };
    if (looks.size() == 3) {
        const ObjectLook &t = looks[0];
        check(t.falls && !t.lead && t.with == std::vector<u32>{kRecords + 44, kRecords + 22},
              "831c0 starts the first block; 822c0 and 83220 go with it (by their records)");
        check(t.play.size() > 4 && t.play[0].frames == 60 && t.play[1].frames == 40 && t.play[2].frames == 40,
              "it plays its three states, the first a while longer");
        check(frames(t.play) == 60 + 40 + 40 + 1 + 33 + 60,
              "then its fall: the start, 33 frames till the foreground's list ends (reading the list is a frame), "
              "and the end a second");
        if (t.play.size() > 4) {
            check(sprite(t.play[0].sprites, 0x100, 120, 40) && cell(t.play[0].sprites, 2, 1, 5, 0x001),
                  "its states show what goes with it, as set up: 822c0's frame 1");
            const std::vector<SpriteInfo> &first = t.play[3].sprites;
            check(sprite(first, 0x200, 128, 56) && cell(first, 2, 1, 6, 0x001) && cell(first, 3, 1, 6, 0x002) &&
                      cell(first, 2, 2, 6, 0x003) && cell(first, 4, 1, 4, 0x40d),
                  "the fall's start: the sprite as its record has it, the tiles 831c0 puts over all its steps'");
            check(any(t.play, [&](const auto &p) { return sprite(p, 0x100, 119, 64); }),
                  "the sprite's next frame at the next line, shaken 1 to the left");
            check(any(t.play, [&](const auto &p) { return sprite(p, 0x100, 135, -1000) || sprite(p, 0x100, 136, -1000); }),
                  "then 16 to the right");
            const std::vector<SpriteInfo> &last = t.play.back().sprites;
            check(no_sprites(last) && t.play.back().frames == 61, "at the end the sprite is gone, shown a second");
            check(cell_at(last, 66, 16, 4, 0x40d) && cell_at(last, 34, 16, 0, 0) && cell_at(last, 50, 16, 0, 0) &&
                      cell_at(last, 34, 32, 0, 0),
                  "the foreground 16 lines down and 2 to the right (the shake's last), the cells its list clears gone");
        }
        const ObjectLook &f = looks[2];
        check(f.falls && f.lead == kRecords, "822c0 goes with 831c0 (its record)");
        check(f.play.size() > 3 && f.play[0].frames == 60 && f.play[1].frames == 40 && frames(f.play) == 60 + 40 + 1 + 22 + 60,
              "it moves, so it plays its own: its two states, then its fall alone, gone at the 22nd frame");
        const ObjectLook &b = looks[1];
        check(b.falls && b.with == std::vector<u32>{kRecords, kRecords + 44} && frames(b.play) == 1 + 8 + 60,
              "83220 starts the second block: its fall, 8 frames");
        if (!b.play.empty()) {
            const std::vector<SpriteInfo> &first = b.play.front().sprites;
            check(no_sprites(first) && cell(first, 2, 1, 0, 0) && cell(first, 3, 1, 0, 0) && cell(first, 2, 2, 0, 0) &&
                      cell(first, 4, 1, 4, 0x40d),
                  "822c0 gone; 831c0 after its two steps, its first step's cells cleared");
            check(cell_at(b.play.back().sprites, 64, 4, 0, 0), "the foreground 4 lines down, the cell its list clears gone");
        }
    }
    {
        // A second sprite sinking with the first, nearer: drawn over it,
        // though its slot comes after.
        std::vector<SceneInfo> two = scenes;
        Program q = p;
        if (!two.empty() && two[0].objects.size() == 3 && !two[0].falls.empty()) {
            SceneObject near = two[0].objects[2];
            near.slot = 0x82320;
            two[0].objects.push_back(near);
            q.words(0x1e00, {0x0001, 0x0048, 0x0009, 0x0050, 0x0000, 0x8000, 0xffff});
            two[0].falls[0].starts.push_back({0x82320, 0x1e00, SceneFall::Kind::Sprite});
        }
        const std::vector<ObjectLook> l = bloodbro::object_looks(two, 0, q.bytes, {kFrames, 0}, {1, 2});
        bool nearer_first = false;
        if (!l.empty() && l[0].play.size() > 3) {
            const std::vector<SpriteInfo> &first = l[0].play[3].sprites;
            const auto a = std::find_if(first.begin(), first.end(), [](const SpriteInfo &s) { return s.tiles == std::vector<u32>{0x100}; });
            const auto b = std::find_if(first.begin(), first.end(), [](const SpriteInfo &s) { return s.tiles == std::vector<u32>{0x200}; });
            nearer_first = a != first.end() && b != first.end() && a < b;
        }
        check(nearer_first, "by depth (9 over 5), not by slot");
    }

    // The palette as 1-2's setup leaves it.
    const std::vector<int> colours = bloodbro::scene_palette(p.bytes, 1);
    check(colours.size() == 2048 && colours[0] == 0x123 && colours[0x400] == 0x456 && colours[0x700] == 0x789 &&
              colours[0x100] == -1 && colours[0x500] == 0,
          "1-2's colours: its first 100 to 8e800, its next 200 to 8f000 and 8f200; the start's to 8f600; none to 8ea00");
    Program bare = program();
    bare.words(0x1906, {0x1038});  // not the loader
    check(bloodbro::scene_palette(bare.bytes, 1).empty(), "no loader found: none");

    // The sound calls: the routine that queues a code, called with the code
    // loaded just before (also with numbers put into the object at a0 in
    // between); a code from another register isn't known.
    std::printf("bloodbro: sound calls\n");
    Program snd = program();
    snd.words(0x3c00, {0x0c79, 0x0010, 0x0008, 0x745c, 0x6444, 0x0c40, 0x0012, 0x4e75});
    snd.words(0x3c40, {0x303c, 0x0012, 0x4eb9, 0x0000, 0x3c00});
    snd.words(0x3c4a, {0x7005, 0x4eb9, 0x0000, 0x3c00});
    snd.words(0x3c52, {0x303c, 0x0055, 0x117c, 0x0001, 0x0012, 0x317c, 0x0004, 0x0046, 0x4eb9, 0x0000, 0x3c00});
    snd.words(0x3c68, {0x303c, 0x0012, 0x4eb9, 0x0000, 0x3c00});
    snd.words(0x3c72, {0x3001, 0x4eb9, 0x0000, 0x3c00});
    snd.words(0x3c7c, {0x303c, 0x0013, 0x4eb9, 0x0000, 0x3c02});
    const bloodbro::SoundCalls sc = bloodbro::find_sound_calls(snd.bytes);
    check(sc.routine == 0x3c00, "the queueing routine found by its code");
    check(sc.calls.size() == 3 && sc.calls.count(0x12) && sc.calls.at(0x12) == std::vector<u32>{0x3c44, 0x3c6c},
          "a code asked for from two places, at their jsr");
    check(sc.calls.count(5) && sc.calls.at(5) == std::vector<u32>{0x3c4c}, "moveq loads a code too");
    check(sc.calls.count(0x55) && sc.calls.at(0x55) == std::vector<u32>{0x3c62},
          "moves into the object between the code and the call are passed over");
    check(!sc.calls.count(0x13), "a jsr elsewhere isn't a sound call");
    // move.w #$14, d0; bra.b to the move.w #$17, d0's call: both at that jsr.
    snd.words(0x3c90, {0x303c, 0x0014, 0x6004, 0x303c, 0x0017, 0x4eb9, 0x0000, 0x3c00});
    {
        const bloodbro::SoundCalls sb = bloodbro::find_sound_calls(snd.bytes);
        check(sb.calls.count(0x14) && sb.calls.at(0x14) == std::vector<u32>{0x3c9a} && sb.calls.count(0x17) &&
                  sb.calls.at(0x17) == std::vector<u32>{0x3c9a},
              "a code that branches to a shared call: asked for at that call");
    }

    std::printf("bloodbro: high scores\n");
    {
        Program hs = program();
        constexpr u32 kInit = 0x3d00, kHud = 0x3d20, kScoreTable = 0x3e00, kHudText = 0x3f00;
        hs.words(kInit, {0x41fa, static_cast<u16>(kScoreTable - kInit - 2), 0x43f9, 0x0008, 0x5b44, 0x7e27, 0x22d8});
        hs.words(kHud, {0x41fa, static_cast<u16>(kHudText - kHud - 2), 0x43f9, 0x0008, 0x5b04, 0x7e1f, 0x32d8});
        for (u32 i = 0; i < 20; ++i) {
            u32 bcd = 0;  // 20000, 19900...
            for (u32 n = 20000 - 100 * i, d = 0; d < 8; ++d, n /= 10) bcd |= (n % 10) << (4 * d);
            hs.put_long(kScoreTable + 8 * i, bcd);
            hs.words(kScoreTable + 8 * i + 4, {0x5441, static_cast<u16>(0x4411 + (i == 0 ? 2 : 0))});  // TAD, 1-1 (1-3 first)
        }
        for (u32 w = 0; w < 32; ++w) hs.words(kHudText + 2 * w, {static_cast<u16>(w >= 13 && w <= 20 ? 0x1030 + (w == 16) * 2 : 0x1002)});
        const HighScores h = bloodbro::high_scores(hs.bytes);
        check(h.entries.size() == 20 && h.entries[0].score == 20000 && h.entries[1].score == 19900 &&
                  h.entries[0].name == "TAD" && h.entries[0].area == 0x13 && h.entries[19].area == 0x11 && h.all == 0x55,
              "20 scores: BCD, 3 letters, the area");
        std::vector<HighScore> want = h.entries;
        want[0] = {523450, "XY", 0x55};
        want[5].name = "A.!";
        ScriptWrites out;
        std::string error;
        check(bloodbro::edit_high_scores(hs.bytes, want, out, error), "edited");
        std::vector<u8> rom = hs.bytes;
        for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
        const HighScores back = bloodbro::high_scores(rom);
        want[0].name = "XY ";
        check(back.entries == want, "read back, a short name filled with spaces");
        check(rom[kScoreTable] == 0x00 && rom[kScoreTable + 1] == 0x52 && rom[kScoreTable + 2] == 0x34 && rom[kScoreTable + 3] == 0x50,
              "the score in BCD");
        std::string hi;
        for (u32 d = 0; d < 8; ++d) hi += static_cast<char>(rom[kHudText + 2 * (13 + d) + 1]);
        check(hi == "00523450" && rom[kHudText + 26] == 0x10, "the top line's HI: the best, its colour kept");
        want = h.entries;
        want[3].name = "a#";
        check(!bloodbro::edit_high_scores(hs.bytes, want, out, error), "a letter it can't show: refused");
        want = h.entries;
        want[3].score = 100000000;
        check(!bloodbro::edit_high_scores(hs.bytes, want, out, error), "9 digits: refused");
        want = h.entries;
        want.pop_back();
        check(!bloodbro::edit_high_scores(hs.bytes, want, out, error), "19 scores: refused");
        check(bloodbro::high_scores(program().bytes).entries.empty(), "no table: none");

        // The table a program keeps between runs: where the power-on copy
        // comes from, and which tables are the game's kind.
        const std::optional<bloodbro::ScoreSources> src = bloodbro::score_sources(hs.bytes);
        check(src && src->table == kScoreTable && src->hi_digits == kHudText + 26, "the copy's table and HI digits");
        check(!bloodbro::score_sources(program().bytes), "no copy: no sources");
        const std::vector<u8> table(hs.bytes.begin() + kScoreTable, hs.bytes.begin() + kScoreTable + 160);
        check(bloodbro::score_table_valid(table), "the program's table is one to keep");
        std::vector<u8> t = table;
        t[8 + 1] = 0x99;  // the second above the first
        check(!bloodbro::score_table_valid(t), "out of order: refused");
        t = table;
        t[3] = 0x0a;
        check(!bloodbro::score_table_valid(t), "not BCD: refused");
        t = table;
        t[5] = 'a';
        check(!bloodbro::score_table_valid(t), "a letter it can't show: refused");
        check(!bloodbro::score_table_valid(std::span<const u8>(table).first(159)), "159 bytes: refused");
    }

    std::printf("bloodbro: debug tools\n");
    {
        // A program with the places the patches need, then free space.
        Program d;
        constexpr u32 kFrame = 0x980, kInput = 0xa80, kHead = 0x2a00, kEnd = kHead + 0x52, kViewer = 0x2b00,
                      kSandbox = 0x2c00, kClear = 0x2e00, kPlayer1 = 0x2e40, kStart = 0x2e80, kRank = 0x2f00, kOld = 0x2f40;
        d.put_long(0, 0x8b000);  // the stack at power on
        d.words(0x994, {0x0839, 0x0007, 0x0008, 0x0048, 0x6700, 0x00a8, 0x4a39, 0x0008, 0x002d});  // the pause's flag
        d.words(0x2d00, {0x08f9, 0x0007, 0x0008, 0x0048, 0x13fc, 0x0006, 0x0008, 0x004b});      // the button code's
        // The play loop: jsr's (a bsr.w among them), the play's end, bne.w back.
        for (u32 a = kHead; a < kEnd; a += a == kHead + 0x12 ? 4 : 6)
            if (a == kHead + 0x12) d.words(a, {0x6100, 0x0100});
            else d.words(a, {0x4eb9, 0, static_cast<u16>(a == kHead ? kFrame : a == kHead + 12 ? kInput : 0x3000 + (a - kHead))});
        d.words(kEnd, {0x0839, 0x0006, 0x0008, 0x0058, 0x6628, 0x1039, 0x0008, 0x0820, 0x8039, 0x0008, 0x0ee0,
                       0x6600, static_cast<u16>(kHead - (kEnd + 0x18))});
        // The tools: their starts, and their loops 70 / 8c bytes on.
        d.words(kViewer, {0x4eb9, 0, kClear, 0x13fc, 0x0001, 0x0008, 0x6c5a});
        d.words(kViewer + 0x70, {0x4eb9, 0, kFrame, 0x4eb9, 0, kInput, 0x4eb9, 0, 0x0714, 0x6100});
        d.words(kSandbox, {0x4eb9, 0, kClear, 0x13fc, 0x0001, 0x0008, 0x6c5a});
        d.words(kSandbox + 0x8c, {0x4eb9, 0, kFrame, 0x4eb9, 0, kInput, 0x0839, 0x0003, 0x0008, 0x0000});
        d.words(0x2d40, {0x4eb9, 0, kClear, 0x4eb9, 0, kPlayer1, 0x23fc, 0, 0, 0x0008, 0x5be4});
        d.words(0x2d80, {0x08b9, 0x0007, 0x0008, 0x5aea, 0x4ef9, 0, kStart});
        d.words(kRank, {0x43f9, 0x0008, 0xdec8, 0x1039, 0x0008, 0x000c});
        d.words(kOld - 8, {0x4eb9, 0, 0x3f00, 0x4e75, 0x41f9, 0x0008, 0x22c0, 0x7e0f});
        constexpr u32 kFree = 0x4000;
        d.bytes.resize(0x5000, 0xff);
        const std::vector<u8> game = d.bytes;
        const auto long_of = [](const std::vector<u8> &r, u32 a) {
            return static_cast<u32>(r[a] << 24 | r[a + 1] << 16 | r[a + 2] << 8 | r[a + 3]);
        };
        const auto set = [&](std::vector<u8> &r, std::vector<bool> on, u32 free_from, std::string &error) {
            ScriptWrites out;
            if (!bloodbro::set_debug_tools(r, on, free_from, out, error)) return false;
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), r.begin() + w.address);
            return true;
        };
        std::vector<DebugTool> t = bloodbro::debug_tools(game);
        check(t.size() == 5 && std::all_of(t.begin(), t.end(), [](const DebugTool &x) { return x.found && !x.on; }),
              "five tools, all found, none in");
        check(t[1].enter == std::vector<std::string>{"start1", "p1_b1", "p1_b2", "p1_up"} && t[2].enter.back() == "p1_down" &&
                  t[1].leave == std::vector<std::string>{"start1", "start2"} && t[0].enter.empty(),
              "the viewer goes in with up, the sandbox with down; both leave with the Starts");
        std::vector<u8> rom = game;
        std::string error;
        check(set(rom, std::vector<bool>(5, true), kFree, error), "all in");
        t = bloodbro::debug_tools(rom);
        check(std::all_of(t.begin(), t.end(), [](const DebugTool &x) { return x.found && x.on; }), "all read back as in");
        // The viewer's hook: its stub makes the call it took the place of, then
        // tests the combo, then goes to the tool.
        const u32 entry = long_of(rom, kHead + 8);
        check(entry >= kFree && rom[entry] == 0x4e && rom[entry + 1] == 0xb9 && long_of(rom, entry + 2) == 0x3006 &&
                  long_of(rom, entry + 0x34) == 0x4ef9u << 16 && long_of(rom, entry + 0x36) == kViewer,
              "the viewer's stub: the call, then the tool");
        const u32 exit = long_of(rom, kViewer + 0x72);
        check(exit >= kFree && long_of(rom, exit + 2) == kFrame && long_of(rom, exit + 0x1a) == 0x8b000 &&
                  long_of(rom, exit + 0x28) == kClear && long_of(rom, exit + 0x2e) == kPlayer1 && long_of(rom, exit + 0x34) == kStart,
              "its loop's: the frame, then a new game (the stack, clear, player 1, the start)");
        check(rom[long_of(rom, kHead + 0x24) + 0x1d] == 0x32, "the sandbox's combo: down");
        const u32 rank = long_of(rom, kEnd - 4);
        check(long_of(rom, rank + 2) == 0x304c && long_of(rom, rank + 8) == kRank, "the rank line after the call");
        const u32 step = long_of(rom, 0x998);
        check(long_of(rom, 0x994) == 0x4e714eb9 && long_of(rom, 0x99c) == 0x4e714e71 && rom[step + 11] == 6,
              "the pause: its flag's test a call that sets the button code's step");
        const u32 old = long_of(rom, kOld - 6);
        check(long_of(rom, old + 2) == kOld && long_of(rom, old + 8) == 0x3f00, "1-4: the old routine, then the scene's");
        // One out: its bytes back, the others kept.
        std::vector<bool> some(5, true);
        some[1] = false;
        check(set(rom, some, kFree, error), "the viewer out");
        t = bloodbro::debug_tools(rom);
        check(!t[1].on && t[0].on && t[2].on && t[3].on && t[4].on && long_of(rom, kHead + 8) == 0x3006 &&
                  long_of(rom, kViewer + 0x72) == kFrame,
              "the viewer's calls as the game has them");
        check(set(rom, std::vector<bool>(5, false), kFree, error) && rom == game, "all out: the program as it was");
        std::vector<bool> one(5, false);
        one[0] = true;
        rom = game;
        check(!set(rom, one, 0, error), "no free space: refused");
        Program none;
        none.bytes.resize(0x5000, 0xff);
        check(bloodbro::debug_tools(none.bytes).empty(), "none of the places: no tools");
        rom = game;
        rom[kOld + 1] = 0;  // not the old routine
        t = bloodbro::debug_tools(rom);
        one.assign(5, false);
        one[4] = true;
        check(!t[4].found && t[0].found && !set(rom, one, kFree, error), "a tool not found: off, and refused");
    }

    snd.words(0x3c0a, {0x0013});
    check(bloodbro::find_sound_calls(snd.bytes).routine == 0 && bloodbro::find_sound_calls(snd.bytes).calls.empty(),
          "no such routine: no calls");

    // Hiding and copying spawns: the script is written again in the free
    // space (0xff) after the program, and its setter pointed at it.
    {
        using K = SpawnStep::Kind;
        constexpr u32 kFree = 0x4000;
        std::vector<u8> rom = program().bytes;
        rom.resize(0x5000, 0xff);
        const auto apply = [&](const ScriptEdit &e, ScriptWrites &out) {
            std::string error;
            if (!bloodbro::edit_script(rom, 0, e, kFree, out, error)) {
                std::printf("edit_script: %s\n", error.c_str());
                return std::vector<SpawnStep>{};
            }
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
            return bloodbro::find_scenes(rom)[0].steps;
        };
        const auto used = [&] {
            return std::count_if(rom.begin() + kFree, rom.end(), [](u8 b) { return b != 0xff; });
        };
        ScriptWrites out;
        {
            // An enemy whose routine reads its moves its own way can't be
            // copied (its copy's jump would be another command to it); a
            // copy of its scene shares its moves.
            std::vector<u8> other = rom;
            for (int i = 0; i < 4; ++i) other[kHandlers + 4 * 0x11 + i] = other[kHandlers + 4 * 0x15 + i];
            std::string error;
            check(!bloodbro::edit_script(other, 0, {{}, {}, {kScript}}, kFree, out, error) &&
                      error.find("can't be copied") != std::string::npos,
                  "an enemy that reads its moves its own way isn't copied");
            check(bloodbro::add_scene(other, 0, false, kFree, out, error), "its scene copied");
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), other.begin() + w.address);
            const std::vector<SceneInfo> s = bloodbro::find_scenes(other);
            check(s.size() == 4 && !s[1].steps.empty() && s[1].steps[0].moves == kMoves && s[1].script != kScript,
                  "the copy's enemy with the same moves");
        }
        // Hide the enemy 11 and copy it; the old script stays where it is.
        std::vector<SpawnStep> st = apply({{kScript}, {}, {kScript}}, out);
        const u32 script = bloodbro::find_scenes(rom)[0].script;
        check(script >= kFree + 16 && st.size() == 8 && st[0].at == script, "the script moved to the free space, whole");
        check(std::all_of(out.writes.begin(), out.writes.end(),
                          [&](const ScriptWrites::Write &w) { return w.address >= kFree || (w.address >= 0xb02 && w.address + w.bytes.size() <= 0xb06); }),
              "the old script is kept; only its setter's long changed");
        if (st.size() == 8) {
            check(st[0].kind == K::Spawn && st[0].hidden && st[0].type.value == 0x11 && st[0].wait.value == 0 &&
                      !st[0].wait && st[0].moves == kMoves,
                  "the enemy 11 hidden, its wait gone to its copy");
            check(st[1].kind == K::Spawn && !st[1].hidden && st[1].type.value == 0x11 && st[1].wait.value == 20 &&
                      st[1].moves >= kFree && st[1].x.value == 264 + 16 && st[1].y.value == 65 && st[1].shared == 1,
                  "the copy: the wait, and moves of its own a little to the right");
            check(rom[st[1].moves + 12] == 0x08 && rom[st[1].moves + 14] == 0 && rom[st[1].moves + 17] == 0x0c,
                  "its moves go on with the enemy's after their first");
            check(st[2].kind == K::If && st[2].target == st[6].at && st[6].kind == K::If && st[6].target == st[0].at &&
                      st[5].kind == K::Goto && st[5].target == st[0].at && st[7].kind == K::End,
                  "each step points where the one it went to went");
            check(st[3].kind == K::Wait && st[3].wait.value == 60 && st[4].type.value == 0x15, "the rest as it was");
            check(out.copies == std::vector<u32>{st[1].at} &&
                      std::count(out.moved.begin(), out.moved.end(), std::pair<u32, u32>{kScript, script}) == 1,
                  "where the steps went, and the copy");
        }
        // Show it again: the script moves again, its old place free.
        const long before = used();
        st = apply({{}, {st.size() == 8 ? st[0].at : 0}, {}}, out);
        check(st.size() == 8 && !st[0].hidden && st[0].wait.value == 0 && st[0].kind == K::Spawn &&
                  st[0].at == bloodbro::find_scenes(rom)[0].script,
              "shown again, as a spawn that waits none");
        check(used() == before - 6, "the script's old place is free again (6 bytes of the hiding gone)");
        // A spawn that waits, hidden: the wait stays a step, and changes in place.
        st = apply({{st.size() == 8 ? st[1].at : 0}, {}, {}}, out);
        check(st.size() == 8 && st[1].hidden && st[1].wait.value == 20 && st[1].wait.address == st[1].at + 1 &&
                  rom[st[1].at] == 0xf1 && st[2].at == st[1].at + 14,
              "hidden with its wait: a wait step, the jump, the spawn");
        std::string error;
        check(!bloodbro::edit_script(rom, 0, {}, static_cast<u32>(rom.size()), out, error) && !error.empty(),
              "no free space: nothing written, and why");

        // A new order: the wait first, then a new enemy 21 (with the 15's
        // moves), the rest as it was, a new If (more than 3 left: on to the
        // step after it) before the last; the hidden spawn and the go to
        // taken out.
        if (st.size() == 8) {
            const std::vector<SpawnStep> was = st;
            const u32 m = was[4].moves;
            ScriptEdit e;
            e.order = {{was[3].at, {}, 0},
                       {0, {0x21, 30, static_cast<u8>(m >> 24), static_cast<u8>(m >> 16), static_cast<u8>(m >> 8), static_cast<u8>(m)}, 0},
                       {was[0].at, {}, 0},
                       {was[2].at, {}, 0},
                       {was[4].at, {}, 0},
                       {0, {0xf6, 3, 0, 0, 0, 0}, 0},
                       {was[6].at, {}, 0},
                       {was[7].at, {}, 0}};
            st = apply(e, out);
            const u32 start = bloodbro::find_scenes(rom)[0].script;
            check(st.size() == 8 && st[0].at == start && st[0].kind == K::Wait && st[0].wait.value == 60,
                  "the scene begins with the step put first");
            if (st.size() == 8) {
                check(st[1].kind == K::Spawn && st[1].type.value == 0x21 && st[1].wait.value == 30 && st[1].moves == m &&
                          st[2].type.value == 0x11 && st[4].type.value == 0x15,
                      "the new enemy, then the steps in their new order");
                check(st[3].kind == K::If && st[3].target == st[6].at && st[6].kind == K::If && st[6].target == st[2].at,
                      "the steps go where those they went to went");
                check(st[5].kind == K::If && st[5].value.value == 3 && st[5].target == st[6].at && st[7].kind == K::End,
                      "the new If goes on to the step after it");
                check(out.added == std::vector<u32>{st[1].at, st[5].at}, "where the new steps are");
            }
            // One step left, which runs on: a stop comes after it.
            st = apply({{}, {}, {}, {{st.size() == 8 ? st[4].at : 0, {}, 0}}}, out);
            check(st.size() == 2 && st[0].type.value == 0x15 && st[1].kind == K::End, "a stop after a last step that runs on");
            check(!bloodbro::edit_script(rom, 0, {{}, {}, {}, {{0, {0x21, 30}, 0}}}, kFree, out, error) && !error.empty(),
                  "a new step cut short isn't written");
        }
    }

    {
        // Which spawn each enemy that came in during a frame came from. The
        // script: an enemy 05 that doesn't wait; if more than 5 are left,
        // go to 5020; an enemy 05 again, 10 frames; wait. At 5020: an
        // enemy 07. The moves put them at 100,50, 200,60 and 30,40.
        std::vector<u8> prog(0x6000, 0);
        const auto put = [&](u32 a, std::initializer_list<int> bytes) {
            for (int b : bytes) prog[a++] = static_cast<u8>(b);
        };
        put(0x5000, {0x05, 0x00, 0x00, 0x00, 0x51, 0x00, 0xf6, 0x05, 0x00, 0x00, 0x50, 0x20,
                     0x05, 0x0a, 0x00, 0x00, 0x51, 0x40, 0xf1, 0x3c});
        put(0x5020, {0x07, 0x05, 0x00, 0x00, 0x51, 0x80});
        put(0x5100, {0x01, 0x05, 0x04, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x32, 0x00, 0x00});
        put(0x5140, {0x01, 0x05, 0x04, 0x00, 0x00, 0xc8, 0x00, 0x00, 0x00, 0x3c, 0x00, 0x00});
        put(0x5180, {0x01, 0x05, 0x04, 0x00, 0x00, 0x1e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00});
        Ram e;
        const auto word = [&](u32 a, u16 v) {
            e.byte(a, static_cast<u8>(v >> 8));
            e.byte(a + 1, static_cast<u8>(v));
        };
        const auto script = [&](u32 a) {
            word(ram::kScript, static_cast<u16>(a >> 16));
            word(ram::kScript + 2, static_cast<u16>(a));
        };
        const auto enemy = [&](int i, u8 type, int x, int y, u32 moves) {
            const u32 slot = ram::kEnemySlots + static_cast<u32>(i) * ram::kSlotSize;
            e.byte(slot, type);
            word(slot + 0x18, static_cast<u16>(x));
            word(slot + 0x1c, static_cast<u16>(y));
            word(slot + 0x34, static_cast<u16>(moves >> 16));
            word(slot + 0x36, static_cast<u16>(moves));
        };
        script(0x5000);
        enemy(4, 0x0b, 0, 0, 0);  // on before the frame
        const bloodbro::SlotsBefore before = bloodbro::slots_before(e.view());
        check(before.script == 0x5000 && before.types[4] == 0x0b, "before the frame: the step, the slots");
        enemy(0, 0x05, 201, 61, 0x5141);
        enemy(1, 0x05, 99, 50, 0x5101);
        enemy(2, 0x07, 30, 40, 0x510c);
        enemy(3, 0x09, 0, 0, 0);
        script(0x5012);
        const std::vector<Birth> b = bloodbro::births(e.view(), prog, before);
        check(b.size() == 4, "four came in (the one on before didn't)");
        if (b.size() == 4)
            check(b[0].slot == ram::kEnemySlots && b[0].step == 0x500c && b[1].step == 0x5000 && b[2].step == 0x5020 &&
                      b[3].step == 0,
                  "each from its spawn: the nearest of its type, either way of the If; none of an enemy 09");
        script(0x5000);
        const std::vector<Birth> none = bloodbro::births(e.view(), prog, before);
        check(none.size() == 4 && std::all_of(none.begin(), none.end(), [](const Birth &x) { return x.step == 0; }),
              "the script didn't move on: none from it");
        const std::vector<LivePicture> pics = bloodbro::enemy_pictures(e.view(), prog, {});
        check(pics.size() == 5 && pics[0].x == 201 && pics[0].y == 61 + bloodbro::kScreenDy && pics[0].x0 == pics[0].x1,
              "where they are, as spawns have it; no picture without frames");
    }

    {
        // A stub that skips a record, run: three records of 22 bytes put
        // into slots 0x60 apart by a loop (lea, lea, moveq #2, jsr, lea,
        // dbra) through it; the routine copies the type and passes the
        // rest. The second is skipped: its slot empty, a0 past it.
        Memory mem;
        mem.words(0, {0x0000, 0xf000, 0x0000, 0x0100});  // SSP, PC
        mem.words(0x100, {0x41f9, 0, 0x1000, 0x43f9, 0, 0x8000, 0x7e02, 0x4eb9, 0, 0x2000, 0x43e9, 0x0060, 0x51cf,
                          0xfff4, 0x4e72, 0x2700});
        mem.words(0x300, {0x1298, 0x41e8, 0x0015, 0x4e75});  // move.b (a0)+, (a1); lea 21(a0), a0; rts
        for (u32 i = 0; i < 3; ++i) {
            mem.write8(0x1000 + 22 * i, static_cast<u8>(0x11 * (i + 1)));
            mem.write8(0x8000 + 0x60 * i, 0xee);
        }
        const std::vector<u8> stub = bloodbro::object_stub(0x300, {{0x1000 + 22, 22}});
        std::copy(stub.begin(), stub.end(), mem.m.begin() + 0x2000);
        m68k::Cpu cpu(mem);
        cpu.reset();
        for (int i = 0; i < 200 && !cpu.regs().stopped; ++i) cpu.step();
        check(cpu.regs().stopped && mem.m[0x8000] == 0x11 && mem.m[0x8060] == 0 && mem.m[0x80c0] == 0x33 &&
                  cpu.regs().a[0] == 0x1000 + 66,
              "the stub: the record skipped leaves its slot empty, the others go in");
        const std::vector<u8> two = bloodbro::object_stub(0x300, {{0x1000, 22}, {0x1000 + 44, 22}});
        std::copy(two.begin(), two.end(), mem.m.begin() + 0x2000);
        for (u32 i = 0; i < 3; ++i) mem.write8(0x8000 + 0x60 * i, 0xee);
        cpu.reset();
        for (int i = 0; i < 200 && !cpu.regs().stopped; ++i) cpu.step();
        check(cpu.regs().stopped && mem.m[0x8000] == 0 && mem.m[0x8060] == 0x22 && mem.m[0x80c0] == 0 &&
                  cpu.regs().a[0] == 0x1000 + 66,
              "... two skipped");
    }
    {
        // Hiding the scene's objects: the setup's calls go through stubs in
        // the free space; shown again, the program is as it was.
        constexpr u32 kFree = 0x4000;
        std::vector<u8> rom = program().bytes;
        rom.resize(0x5000, 0xff);
        const std::vector<u8> before = rom;
        const auto apply = [&](const std::vector<u32> &hide, const std::vector<u32> &show) {
            ScriptWrites out;
            std::string error;
            if (!bloodbro::hide_objects(rom, 0, hide, show, kFree, out, error)) {
                std::printf("hide_objects: %s\n", error.c_str());
                return std::vector<SceneObject>{};
            }
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
            return bloodbro::find_scenes(rom)[0].objects;
        };
        std::vector<SceneObject> o = apply({kRecords + 22, 0}, {});
        check(o.size() == 3 && !o[0].hidden && o[1].hidden && !o[2].hidden && o[1].record == kRecords + 22 && o[1].x.value == 0xd8,
              "the second of the loop hidden, and still listed as it was");
        o = apply({o.size() == 3 ? o[2].record : 0}, {});
        check(o.size() == 3 && o[1].hidden && o[2].hidden, "the one of the other kind too");
        const auto used = std::count_if(rom.begin() + kFree, rom.end(), [](u8 b) { return b != 0xff; });
        check(used == 24 + 24, "a stub for each call, of one record each");
        o = apply({}, {kRecords + 22});
        check(o.size() == 3 && !o[1].hidden && o[2].hidden, "shown again");
        o = apply({}, {o.size() == 3 ? o[2].record : 0});
        check(o.size() == 3 && !o[2].hidden && rom == before, "all shown: the program as it was");
    }

    // New scenes: the scene tables go into a block in the free space, what
    // else reads the scene's place (the palette here) through its routines.
    {
        using K = SpawnStep::Kind;
        constexpr u32 kFree = 0x4000;
        std::vector<u8> rom = program().bytes;
        rom.resize(0x6000, 0xff);
        // The debug tools' block (its magic, no patches, its length), with a
        // stub's read of the scene's place in it: move.b $85c28, d0; subq.b
        // #1, d0; move.b d0, $85c24. A tool loads a scene by its place, not
        // by its look, so the scene tables leave the read as it is.
        constexpr u32 kDebug = 0x5f00;
        constexpr u8 kDebugBlock[] = {'T',  'A',  'D',  'D',  'B',  'G',  0,    0,    0,    0,    0,    0x20, 0x10, 0x39, 0x00, 0x08,
                                      0x5c, 0x28, 0x53, 0x00, 0x13, 0xc0, 0x00, 0x08, 0x5c, 0x24, 0x4e, 0x75, 0x4e, 0x71, 0x4e, 0x71};
        std::copy(std::begin(kDebugBlock), std::end(kDebugBlock), rom.begin() + kDebug);
        const auto apply = [&](const ScriptWrites &out) {
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
            return bloodbro::find_scenes(rom);
        };
        const auto add = [&](int scene, bool empty) {
            ScriptWrites out;
            std::string error;
            if (!bloodbro::add_scene(rom, scene, empty, kFree, out, error)) {
                std::printf("add_scene: %s\n", error.c_str());
                return std::vector<SceneInfo>{};
            }
            return apply(out);
        };
        const auto word = [&](u32 a) { return static_cast<u16>(rom[a] << 8 | rom[a + 1]); };
        const std::vector<int> palette_1_2 = bloodbro::scene_palette(rom, 1);
        // 1-1's second object hidden first: its call goes through a stub.
        {
            ScriptWrites out;
            std::string error;
            check(bloodbro::hide_objects(rom, 0, {kRecords + 22}, {}, kFree, out, error), "an object of 1-1 hidden");
            apply(out);
        }
        const u32 stub = static_cast<u32>(rom[0xe26] << 24 | rom[0xe27] << 16 | rom[0xe28] << 8 | rom[0xe29]);
        std::vector<SceneInfo> s = add(0, false);
        check(s.size() == 4 && s[1].added && s[1].name == "1-1b" && s[1].id == 0x11 && s[1].look == 0 && !s[0].added &&
                  s[2].name == "1-2" && s[2].look == 1 && s[3].name == "2-1",
              "1-1's copy right after it, the others on after it");
        check(std::equal(std::begin(kDebugBlock), std::end(kDebugBlock), rom.begin() + kDebug),
              "the debug tools' read of the scene's place as it was");
        if (s.size() == 4) {
            check(s[1].setup >= kFree && s[1].script >= kFree && s[1].script != s[0].script && s[0].script == kScript,
                  "the copy's setup and script in the free space; 1-1's as they were");
            check(s[1].steps.size() == s[0].steps.size() && s[1].steps[0].kind == K::Spawn && s[1].steps[0].moves >= kFree &&
                      s[1].steps[0].x.value == 264 && s[1].steps[0].y.value == 65,
                  "its script a copy, its enemy with moves of its own, where 1-1's comes in");
            check(s[1].objects.size() == 3 && s[1].objects[0].record == kRecords && s[1].objects[1].hidden &&
                      !s[1].objects[2].hidden && s[1].maps.size() == 2 && s[1].routine == s[0].routine &&
                      s[1].enemies == s[0].enemies,
                  "1-1's objects (the hidden one hidden), maps, routine of each frame and gauge");
            const u32 copy_call = s[1].objects[1].call;
            const u32 copy_stub = static_cast<u32>(rom[copy_call + 2] << 24 | rom[copy_call + 3] << 16 |
                                                   rom[copy_call + 4] << 8 | rom[copy_call + 5]);
            check(copy_stub != stub && copy_stub >= kFree && word(copy_stub) == 0xb1fc, "the copy's call through a stub of its own");
            check(word(0x1900) == 0x4eb9 && word(0x1906) == 0x7000 && word(0x1908) == 0x4e71 && word(0x1a00) == 0x1039,
                  "the palette's table comes from the block's colours routine (a0 kept by d0 = 0); the routine of "
                  "each frame reads its own place");
            check(bloodbro::scene_palette(rom, 2) == palette_1_2 && bloodbro::scene_palette(rom, 1) == bloodbro::scene_palette(rom, 0) &&
                      s[1].colours == s[0].colours && s[2].colours == s[0].colours + 0x600,
                  "1-2's colours as they were; the copy has 1-1's");
            // Showing the copy's object again leaves 1-1's hidden.
            ScriptWrites out;
            std::string error;
            check(bloodbro::hide_objects(rom, 1, {}, {kRecords + 22}, kFree, out, error), "shown in the copy");
            s = apply(out);
            check(s.size() == 4 && !s[1].objects[1].hidden && s[0].objects[1].hidden && word(stub) == 0xb1fc,
                  "in the copy only; 1-1's stub kept");
        }
        s = add(2, true);
        check(s.size() == 5 && s[3].added && s[3].name == "1-2b" && s[3].look == 1 && s[3].enemies == 0 &&
                  s[3].steps.size() == 1 && s[3].steps[0].kind == K::End && s[1].name == "1-1b" && s[4].name == "2-1",
              "an empty scene after 1-2: its look, no enemies, its script a stop");
        const auto blocks = [&] {
            int n = 0;
            for (size_t a = 0; a + 6 <= rom.size(); a += 2) n += std::equal(rom.begin() + a, rom.begin() + a + 6, "TADSCN");
            return n;
        };
        check(blocks() == 1, "the block written again, the old one free");
        {
            const u32 last = static_cast<u32>(rom[0x1f02] << 24 | rom[0x1f03] << 16 | rom[0x1f04] << 8 | rom[0x1f05]);
            const u32 table = static_cast<u32>(rom[0x104] << 24 | rom[0x105] << 16 | rom[0x106] << 8 | rom[0x107]);
            check(word(0x1f00) == 0x4eb9 && word(0x1f06) == 0x4e71 && word(0x1f08) == 0x6600 && last + 36 == table &&
                      word(last) == 0x48e7,
                  "the check for the last scene goes through the new block");
        }
        check(bloodbro::find_scenes(rom).size() == 5 && bloodbro::scene_palette(rom, 2) == palette_1_2 &&
                  bloodbro::scene_palette(rom, 3) == palette_1_2,
              "the scenes, and the game's 1-2's colours (the empty copy's too), read again");
        // The copy's script edited: 1-1's stays as it was.
        if (s.size() == 5) {
            ScriptWrites out;
            std::string error;
            check(bloodbro::edit_script(rom, 1, {{s[1].steps[0].at}, {}, {}}, kFree, out, error), "the copy's enemy hidden");
            s = apply(out);
            check(s.size() == 5 && s[1].steps[0].hidden && !s[0].steps[0].hidden && s[0].script == kScript,
                  "hidden in the copy only");
        }
        // New levels: the scenes in another order, some taken out; a stage
        // card where one begins; maps and colours of their own.
        const auto run = [&](auto &&fn) {
            ScriptWrites out;
            std::string error;
            if (!fn(out, error)) {
                std::printf("  (%s)\n", error.c_str());
                return std::vector<SceneInfo>{};
            }
            return apply(out);
        };
        const std::vector<int> palette_1_1 = bloodbro::scene_palette(rom, 0);
        s = run([&](ScriptWrites &o, std::string &e) { return bloodbro::arrange_scenes(rom, {4, 0, 2}, kFree, o, e); });
        check(s.size() == 3 && s[0].name == "2-1" && s[1].name == "1-1" && s[2].name == "1-2" && s[1].card &&
                  !s[0].card && !s[2].card && blocks() == 1,
              "2-1, 1-1, 1-2: the copies out, 1-1 with its stage card");
        check(bloodbro::scene_palette(rom, 2) == palette_1_2 && bloodbro::scene_palette(rom, 1) == palette_1_1,
              "each with its own colours");
        {
            ScriptWrites out;
            std::string error;
            check(!bloodbro::arrange_scenes(rom, {0, 0}, kFree, out, error) &&
                      !bloodbro::arrange_scenes(rom, {}, kFree, out, error) &&
                      !bloodbro::arrange_scenes(rom, {3}, kFree, out, error),
                  "no scene twice, none, or one there isn't");
        }
        s = run([&](ScriptWrites &o, std::string &e) { return bloodbro::set_stage_card(rom, 0, true, kFree, o, e); });
        check(s.size() == 3 && s[0].card && s[1].card, "a card before 2-1 too");
        s = run([&](ScriptWrites &o, std::string &e) { return bloodbro::set_stage_card(rom, 1, false, kFree, o, e); });
        check(s.size() == 3 && s[0].card && !s[1].card && s[1].name == "1-1", "none before 1-1");
        // 1-1's background: a copy of its own, then 1-2's, then its own map again.
        const auto map_of = [](const SceneInfo &sc, int layer) {
            for (const SceneMap &m : sc.maps)
                if (m.layer == layer) return m.address;
            return 0u;
        };
        const u32 bg_1_1 = s.size() == 3 ? map_of(s[1], 0) : 0, bg_1_2 = s.size() == 3 ? map_of(s[2], 0) : 0;
        s = run([&](ScriptWrites &o, std::string &e) { return bloodbro::set_scene_map(rom, 1, 0, 0, kFree, o, e); });
        const u32 own = s.size() == 3 ? map_of(s[1], 0) : 0;
        check(own >= kFree && std::equal(rom.begin() + own, rom.begin() + own + 0x200, rom.begin() + bg_1_1) &&
                  map_of(s[2], 0) == bg_1_2,
              "1-1's background: a copy of its own in the free space");
        s = run([&](ScriptWrites &o, std::string &e) { return bloodbro::set_scene_map(rom, 1, 0, bg_1_2, kFree, o, e); });
        check(s.size() == 3 && map_of(s[1], 0) == bg_1_2 && rom[own] == 0xff && rom[own + 0x1ff] == 0xff,
              "then 1-2's; its copy free again");
        s = run([&](ScriptWrites &o, std::string &e) { return bloodbro::set_scene_map(rom, 1, 0, bg_1_1, kFree, o, e); });
        check(s.size() == 3 && map_of(s[1], 0) == bg_1_1, "then its own");
        {
            ScriptWrites out;
            std::string error;
            check(!bloodbro::set_scene_map(rom, 2, 1, 0, kFree, out, error), "1-2 keeps 1-1's foreground: no map to change");
        }
        // 1-2's colours: a copy of its own, then 1-1's.
        s = run([&](ScriptWrites &o, std::string &e) { return bloodbro::set_scene_colours(rom, 2, 0, kFree, o, e); });
        const u32 colours = s.size() == 3 ? s[2].colours : 0;
        check(colours >= kFree && bloodbro::scene_palette(rom, 2) == palette_1_2 && s[1].colours != colours,
              "1-2's colours: a copy of its own, the same");
        rom[colours] ^= 0x0f;
        check(bloodbro::scene_palette(rom, 2) != palette_1_2 && bloodbro::scene_palette(rom, 1) == palette_1_1,
              "an edit to it is 1-2's alone");
        s = run([&](ScriptWrites &o, std::string &e) { return bloodbro::set_scene_colours(rom, 2, s[1].colours, kFree, o, e); });
        check(s.size() == 3 && bloodbro::scene_palette(rom, 2) == palette_1_1 && rom[colours] == 0xff && blocks() == 1,
              "then 1-1's; its copy free again");
    }

    // The bonus cans: the placer the scene's setup calls (a free slot, the
    // scene's record from its place), the rewards' table; more cans a scene
    // through a block of the editor's, which calls the placer, then the
    // body for each of the scene's others.
    {
        constexpr u32 kFree = 0x4000, kCall = 0x3400, kSlot = 0x3480, kPlacer = 0x3500, kGive = 0x3600,
                      kTable = 0x3640, kGifts = 0x3680, kCans = 0x3700, kCanLook = 0x3740, kGiftLooks = 0x3750;
        std::vector<u8> rom = program().bytes;
        rom.resize(0x6000, 0xff);
        const auto put = [&](u32 at, std::initializer_list<u16> ws) { put16(rom, at, ws); };
        const auto word = [&](u32 a) { return static_cast<u16>(rom[a] << 8 | rom[a + 1]); };
        const auto long_at = [&](u32 a) { return static_cast<u32>(word(a) << 16 | word(a + 2)); };
        put(kCall, {0x4eb9, 0, kPlacer, 0x4e75});
        // A slot: 32 bytes on from the last, in a1 (Z set).
        put(kSlot, {0x4bed, 0x0020, 0x224d, 0x7c00, 0x4e75});
        // jsr slot; bne.w out; the scene's place; its record; the body: the
        // type, the attribute's two bytes, x, y, depth into the slot, the
        // rewards' place after them, its animation; out: rts.
        put(kPlacer, {0x4eb9, 0, kSlot, 0x6600, 0x003c, 0x1039, 0x0008, 0x5c28, 0x0240, 0x00ff, 0xe748, 0x41f9, 0, kCans,
                      0x41f0, 0x0000, 0x1358, 0x0000, 0x1358, 0x0006, 0x1358, 0x0007, 0x1358, 0x0008, 0x1358, 0x0009,
                      0x1358, 0x000a, 0x2348, 0x000c, 0x237c, 0, kCanLook, 0x0014, 0x4e75});
        // The reward: move.b 1(a1), d3; lsl.w #2, d3; lea table, a3;
        // movea.l (a3,d3.w), a3; jsr (a3). An item; 10000 points; 5000.
        put(kGive, {0x1629, 0x0001, 0xe54b, 0x47f9, 0, kTable, 0x2673, 0x3000, 0x4e93, 0x4e75});
        // A scene object's drop (5ecc) from the same table.
        put(kGive + 0x20, {0x3619, 0x2028, 0x001c, 0x48e7, 0xfffe, 0x3028, 0x0046, 0xd168, 0x001c, 0xe54b, 0x47f9, 0,
                           kTable, 0x2673, 0x3000, 0x4e93, 0x4cdf, 0x7fff, 0x2140, 0x001c, 0x4e75});
        put(kGifts, {0x103c, 0x0001, 0x7200, 0x243c, 0, kGiftLooks, 0x4e75});
        put(kGifts + 16, {0x103c, 0x0006, 0x223c, 0x0001, 0x0000, 0x243c, 0, kGiftLooks + 4, 0x4e75});
        put(kGifts + 32, {0x103c, 0x0006, 0x223c, 0x0000, 0x5000, 0x243c, 0, kGiftLooks + 4, 0x4e75});
        for (u32 k = 0; k < 3; ++k) put(kTable + 4 * k, {0, static_cast<u16>(kGifts + 16 * k)});
        put(kTable + 12, {0, 0});
        put(kCanLook, {0x0123, 0x0000});
        put(kGiftLooks, {0x0100, 0x0000, 0x0101, 0x0102, 0x0000});
        // 1-1's can and 2-1's; none in 1-2.
        put8(rom, kCans, {0x38, 0x01, 0x02, 0x50, 0xa0, 0xa8, 0x01, 0x02});
        put8(rom, kCans + 8, {0, 0, 0, 0, 0, 0, 0, 0});
        put8(rom, kCans + 16, {0x38, 0x00, 0x05, 0x80, 0x90, 0x98, 0x00, 0x00});
        const std::vector<u8> before = rom;
        const auto apply = [&](const ScriptWrites &out) {
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
            return bloodbro::bonus_cans(rom);
        };
        BonusCans c = bloodbro::bonus_cans(rom);
        check(c.found && c.type == 0x38 && c.most == 8 && c.frames == std::vector<u32>{0x123} && c.rewards.size() == 3 &&
                  c.rewards[0].item == 1 && c.rewards[0].points == 0 && c.rewards[0].frames == std::vector<u32>{0x100} &&
                  c.rewards[1].item == 6 && c.rewards[1].points == 10000 &&
                  c.rewards[1].frames == std::vector<u32>{0x101, 0x102} && c.rewards[2].points == 5000,
              "bonus cans: their type, look and the rewards (item or points, a digit a nibble)");
        {
            const std::vector<BonusReward> d = bloodbro::object_drops(rom);
            check(d.size() == 3 && d[0].item == 1 && !d[0].points_rom && d[0].item_rom.address == kGifts + 3 &&
                      d[1].routine == kGifts + 16 && d[1].points == 10000 && d[1].points_rom.address == kGifts + 22 &&
                      d[1].points_rom.value == 0x10000 && d[1].what == "points",
                  "the objects' drops: the table 5ecc reads, where each routine has its item and points");
        }
        check(c.cans.size() == 2 && c.cans[0].scene == 0 && c.cans[0].attr == 0x0102 && c.cans[0].x == 0x50 &&
                  c.cans[0].y == 0xa0 && c.cans[0].depth == 0xa8 && c.cans[0].first == 1 && c.cans[0].later == 2 &&
                  c.cans[1].scene == 2 && c.cans[1].x == 0x80 && c.own == std::vector<bool>{true, true, true},
              "1-1's can and 2-1's, from their records");
        ScriptWrites out;
        std::string error;
        check(bloodbro::set_bonus_cans(rom, c.cans, kFree, out, error) && out.writes.empty(), "as they are: nothing written");
        // Two more in 1-1, one in 1-2 (whose record has none: in the block).
        std::vector<BonusCan> want = c.cans;
        BonusCan k = c.cans[0];
        k.x = 0x30;
        k.first = 2;
        want.insert(want.begin() + 1, k);
        k.x = 0x70;
        want.insert(want.begin() + 2, k);
        k.scene = 1;
        k.x = 0x40;
        want.insert(want.begin() + 3, k);
        check(bloodbro::set_bonus_cans(rom, want, kFree, out, error), "cans added");
        c = apply(out);
        const u32 block = long_at(kCall + 2) - 12;
        check(c.cans.size() == 5 && c.cans[0].x == 0x50 && c.cans[1].x == 0x30 && c.cans[1].first == 2 && c.cans[2].x == 0x70 &&
                  c.cans[3].scene == 1 && c.cans[3].x == 0x40 && c.cans[4].scene == 2,
              "read back: each scene's, in order");
        check(block >= kFree && std::equal(rom.begin() + block, rom.begin() + block + 6, "TADCAN") && word(block + 6) == 3 &&
                  long_at(block + 14) == kPlacer && word(block + 20) == 0x1039 && rom[kCans + 8] == 0 &&
                  rom[kCans] == 0x38 && long_at(block + 80) != 0 && long_at(block + 88) == 0,
              "the call through a block in the free space: the placer first; 1-2's record still empty; 2-1 none of its own");
        // The block, run: each scene's cans into slots, the record's first.
        {
            Memory mem;
            std::copy(rom.begin(), rom.end(), mem.m.begin());
            mem.words(0, {0x0000, 0xf000, 0x0000, 0x0100});
            mem.words(0x100, {0x4bf9, 0x0000, 0x7fe0, 0x4eb9, 0, kCall, 0x4e72, 0x2700});
            const auto run = [&](u8 scene) {
                std::fill(mem.m.begin() + 0x8000, mem.m.begin() + 0x8100, u8{0});
                mem.write8(0x5c28, scene);
                m68k::Cpu cpu(mem);
                cpu.reset();
                for (int i = 0; i < 400 && !cpu.regs().stopped; ++i) cpu.step();
                return cpu.regs().stopped;
            };
            const auto l = [&](u32 a) { return static_cast<u32>(mem.read16(a) << 16 | mem.read16(a + 2)); };
            check(run(0) && mem.m[0x8000] == 0x38 && mem.m[0x8008] == 0x50 && l(0x800c) == kCans + 6 &&
                      l(0x8014) == kCanLook && mem.m[0x8020] == 0x38 && mem.m[0x8028] == 0x30 && mem.m[0x8040] == 0x38 &&
                      mem.m[0x8048] == 0x70 && mem.m[0x8007] == 0x02 && mem.m[0x8060] == 0,
                  "1-1: its record's can, then the block's two, each with its rewards");
            check(run(1) && mem.m[0x8000] == 0 && mem.m[0x8020] == 0x38 && mem.m[0x8028] == 0x40 && mem.m[0x8040] == 0,
                  "1-2: its empty record's slot, then its can");
            check(run(2) && mem.m[0x8000] == 0x38 && mem.m[0x8008] == 0x80 && mem.m[0x8020] == 0, "2-1: its own alone");
        }
        {
            std::vector<BonusCan> many(9, want[0]);
            check(!bloodbro::set_bonus_cans(rom, many, kFree, out, error), "9 in a scene: refused");
            many = want;
            many[0].later = 3;
            check(!bloodbro::set_bonus_cans(rom, many, kFree, out, error), "a reward not the game's: refused");
            many = want;
            many[0].scene = 3;
            check(!bloodbro::set_bonus_cans(rom, many, kFree, out, error), "no such scene: refused");
        }
        // A scene added after 1-1: its copy has 1-1's cans (it reads the
        // place through the scene block); written again, the block's code
        // does too.
        check(bloodbro::add_scene(rom, 0, false, kFree, out, error), "a scene added");
        c = apply(out);
        check(c.cans.size() == 5 && c.own == std::vector<bool>{true, false, true, true} && c.cans[3].scene == 2 &&
                  c.cans[4].scene == 3,
              "the copy shares 1-1's: the others' scenes on by one");
        check(bloodbro::set_bonus_cans(rom, c.cans, kFree, out, error), "written again");
        c = apply(out);
        const u32 again = long_at(kCall + 2) - 12;
        check(c.cans.size() == 5 && word(again + 20) == 0x4eb9 && word(kPlacer + 10) == 0x4eb9 &&
                  long_at(again + 22) == long_at(kPlacer + 12),
              "the block's code reads the place as the placer does, through the scene block");
        // Taken out again: the program as it was, but for the new scene.
        rom = before;
        check(bloodbro::set_bonus_cans(rom, want, kFree, out, error), "cans added again");
        apply(out);
        want = bloodbro::bonus_cans(before).cans;
        check(bloodbro::set_bonus_cans(rom, want, kFree, out, error), "the game's alone");
        apply(out);
        check(rom == before, "the program as it was");
        want.erase(want.begin());
        check(bloodbro::set_bonus_cans(rom, want, kFree, out, error), "1-1's taken out");
        c = apply(out);
        check(c.cans.size() == 1 && c.cans[0].scene == 2 && rom[kCans] == 0 && rom[kCans + 3] == 0x50 &&
                  long_at(kCall + 2) == kPlacer,
              "its record's type alone 0: none");
    }

    // What a scan doesn't meet: 1-1's first enemy 1d sent as the bull; a
    // bullet list's copy nothing points to; the coin count screen's title.
    {
        Program pr = program();
        pr.bytes[kScript] = 0x1d;
        pr.words(0x2400, {0x217c, 0, 0x2440, 0x0050, 0x4e75});
        for (u32 k = 0; k < 40; ++k) pr.words(0x2440 + 2 * k, {static_cast<u16>(0x1804 + 3 * k)});
        std::copy(pr.bytes.begin() + 0x2440, pr.bytes.begin() + 0x2440 + 80, pr.bytes.begin() + 0x2500);
        pr.bytes[0x2550] = 0x77;  // what comes after it
        pr.words(0x2600, {0x41f9, 0x0003, 0xffe0, 0x4eb9, 0, 0x2700, 0x4e75});
        std::vector<u8> rom = pr.bytes;
        rom.resize(0x40000, 0);
        for (u32 k = 0; k < 32; ++k) rom[0x3ffe0 + k] = k & 1 ? 0xff : static_cast<u8>('A' + k / 2);
        const std::vector<CatalogExtra> x = bloodbro::catalog_extras(rom, bloodbro::find_scenes(rom));
        const auto named = [&](const char *n) {
            const auto it = std::find_if(x.begin(), x.end(), [&](const CatalogExtra &e) { return e.name == n; });
            return it == x.end() ? nullptr : &*it;
        };
        const CatalogExtra *bull = named("Bull"), *list = named("Bullet list"), *title = named("Title string");
        check(bull && bull->scene == 0 && bull->type == 0x2f && bull->patches.size() == 1 &&
                  bull->patches[0].first == kScript && bull->patches[0].second == std::vector<u8>{0x2f} && !bull->in_play,
              "the bull: 1-1's first enemy 1d, as 2f");
        check(list && list->scene < 0 && list->address == "002500-002550", "the bullet list's copy, its 80 bytes");
        check(title && title->text == "A_B_C_D_E_F_G_H_I_J_K_L_M_N_O_P_" &&
                  title->about.find("Half erased") != std::string::npos,
              "the title string as the ROM has it, half erased");
        check(!named("Keg"), "no 5-4 boss: no keg");
    }

    // The players' looks: each player's setup (its colour, its first frame
    // from its walk lists), its code's pointers at its animation lists, and
    // a copy of the first frame elsewhere. Player 1 plays player 2's
    // character in colour 3, then the game's again.
    {
        std::vector<u8> rom = program().bytes;
        rom.resize(0x40000, 0);
        put16(rom, 0x30000, {0x41f9, 0x0008, 0x0820, 0x08e8, 0x0000, 0x0000, 0x317c, 0x0001, 0x0006,  // P1's setup
                             0x6100, 0x0100, 0x3179, 0x0000, 0x1d62, 0x0008, 0x4e75});
        put16(rom, 0x30040, {0x41f9, 0x0008, 0x0ee0, 0x08e8, 0x0001, 0x0000, 0x317c, 0x0002, 0x0006,  // P2's
                             0x6100, 0x00c0, 0x3179, 0x0000, 0x1ec6, 0x0008, 0x4e75});
        put16(rom, 0x30100, {0x217c, 0x0000, 0x1cf0, 0x0014, 0x47f9, 0x0000, 0x1d44, 0x4e75});  // P1's code
        put16(rom, 0x30200, {0x217c, 0x0000, 0x1e58, 0x0014, 0x47f9, 0x0000, 0x1ea8, 0x4e75});  // P2's
        put16(rom, 0x2f000, {0x33f9, 0x0000, 0x1d62, 0x0008, 0x2000});                          // a copy
        put16(rom, 0x1d62, {0x0004});
        put16(rom, 0x1ec6, {0x0040});
        const std::vector<u8> dump = rom;
        const auto long_at = [&](const std::vector<u8> &r, u32 a) {
            return static_cast<u32>(r[a] << 24 | r[a + 1] << 16 | r[a + 2] << 8 | r[a + 3]);
        };
        const PlayerLooks l = bloodbro::player_looks(rom, {});
        check(l.found && l.players.size() == 2 && l.players[0].character == 0 && l.players[0].colour == 1 &&
                  l.players[1].character == 1 && l.players[1].colour == 2 && l.frames == std::vector<u32>{4, 0x40},
              "the players' looks: their own characters, colours 1 and 2");
        ScriptWrites out;
        std::string error;
        check(bloodbro::set_player_looks(rom, dump, {{1, 3}, {1, 2}}, 0, out, error), "player 1 as player 2's character");
        for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
        check(long_at(rom, 0x30018) == 0x1ec6 && long_at(rom, 0x30102) == 0x1e58 && long_at(rom, 0x3010a) == 0x1ea8 &&
                  long_at(rom, 0x2f002) == 0x1ec6 && rom[0x3000f] == 3 && long_at(rom, 0x30202) == 0x1e58 &&
                  rom[0x3004f] == 2,
              "player 1's pointers at player 2's lists, its colour 3; player 2's as they were");
        const PlayerLooks m = bloodbro::player_looks(rom, dump);
        check(m.found && m.players[0].character == 1 && m.players[0].colour == 3 && m.players[1].character == 1 &&
                  m.game[0].character == 0 && m.game[0].colour == 1,
              "read again: player 1 plays player 2's character; the game's looks kept");
        check(bloodbro::set_player_looks(rom, dump, m.game, 0, out, error), "the game's looks again");
        for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
        check(rom == dump, "the program as dumped again");
        put16(rom, 0x30102, {0x0000, 0x1e58});
        check(bloodbro::player_looks(rom, dump).players[0].character == -1, "one pointer moved by hand: mixed");
    }

    // The attract mode: its loop of screens, the demo's pick, setup,
    // playback and the recorder left in the program, put together here.
    {
        constexpr u32 kFree = 0x4000, kEntry = 0x3300, kOut = kEntry + 120, kHigh = kEntry + 0x200,
                      kTitle = kEntry + 0x240, kNotice = kEntry + 0x280, kFbi = kEntry + 0x2c0, kNoticeEnd = kEntry + 0x2e0,
                      kFrame = kEntry + 0x300, kFade = kEntry + 0x800, kDips = kEntry + 0x320, kLogo = kEntry + 0x340,
                      kPick = kEntry + 0x400, kAfterPick = kPick + 52, kDatas = kEntry + 0x500, kRecordInit = kEntry + 0x620,
                      kPlayInit = kEntry + 0x640, kSetup = kPlayInit + 26, kForce = kEntry + 0x670,
                      kRecorder = kEntry + 0x720, kFrameCall = kEntry + 0x760, kPlayer = kEntry + 0x780;
        std::vector<u8> rom = program().bytes;
        check(std::all_of(rom.begin() + kEntry, rom.begin() + 0x4000, [](u8 b) { return b == 0; }), "room for it");
        rom.resize(0x6000, 0xff);
        const auto put = [&](u32 at, std::initializer_list<u16> ws) {
            for (u16 w : ws) {
                rom[at++] = static_cast<u8>(w >> 8);
                rom[at++] = static_cast<u8>(w);
            }
        };
        const auto word = [&](u32 a) { return static_cast<u16>(rom[a] << 8 | rom[a + 1]); };
        const auto long_at = [&](u32 a) { return static_cast<u32>(word(a) << 16 | word(a + 2)); };
        // The loop: high scores, the notice, the logo, the title, the demo;
        // a coin: out to the game.
        const std::pair<u16, u32> screens[] = {{0, kHigh}, {1, kNotice}, {4, kLogo}, {2, kTitle}, {1, kPick}};
        for (u32 k = 0; k < 5; ++k) {
            const u32 at = kEntry + 24 * k;
            put(at, {0x13fc, screens[k].first, 0x0008, 0x5aeb, 0x4eb9, static_cast<u16>(screens[k].second >> 16),
                     static_cast<u16>(screens[k].second), 0x0839, 0x0007, 0x0008, 0x5aea});
            put(at + 22, {static_cast<u16>(k < 4 ? 0x6600 | (kOut - (at + 24)) : 0x6700 | ((kEntry - (at + 24)) & 0xff))});
        }
        put(kOut, {0x08b9, 0x0007, 0x0008, 0x5aea, 0x4ef9, 0x0000, 0x0100});
        // The high scores fade in, then out.
        constexpr u32 kAttIn = kEntry + 0x8a0, kGameIn = kEntry + 0x940, kGameOut = kEntry + 0x9c0, kCopy = kEntry + 0xa60,
                      kGrey = kCopy + 8, kBlack = kCopy + 16, kStep = kCopy + 24, kClean = kCopy + 40;
        put(kHigh, {0x4eb9, 0x0000, kAttIn, 0x4eb9, 0x0000, kFade, 0x4e75});
        put(kLogo, {0x4e75});
        // The title ends with its fade out: a frame, a step of the fade.
        put(kTitle, {0x4eb9, 0x0000, kFrame, 0x0839, 0x0007, 0x0008, 0x5aea, 0x660e, 0x4eb9, 0x0000, kFade, 0x4a39, 0x0008,
                     0x6c52, 0x6ae2, 0x4e75});
        // The notice: both hidden parts cut off; the scene select's buttons
        // and fade in, the FBI's fade in, and the fade out of both.
        put(kNotice, {0x6000, kFbi - (kNotice + 2), 0x3039, 0x000e, 0x0002, 0x4640, 0x0c40, 0x0039, 0x6600,
                      kFbi - (kNotice + 18), 0x4eb9, 0x0000, kAttIn, 0x0839, 0x0004, 0x0008, 0x0019, 0x661c, 0x0839,
                      0x0005, 0x0008, 0x0019, 0x67d6, 0x4e75});
        put(kFbi, {0x6000, kNoticeEnd - (kFbi + 2), 0x4e71, 0x4e71, 0x4eb9, 0x0000, kAttIn, 0x4eb9, 0x0000, kFade});
        // The fades (the attract mode's with jsr, the game's with bsr.w),
        // their helpers counting their calls (at 80100...), the step there
        // at once.
        const auto bsr = [&](u32 at, u32 to) { return static_cast<u16>(to - (at + 2)); };
        put(kFade, {0x0c39, 0x0001, 0x0008, 0x6c52, 0x650e, 0x670e, 0x0c39, 0x0003, 0x0008, 0x6c52, 0x6520, 0x673c, 0x4e75,
                    0x33fc, 0x0000, 0x0008, 0x6c56, 0x33fc, 0x03ff, 0x0008, 0x6c58, 0x4eb9, 0x0000, kGrey, 0x5239, 0x0008,
                    0x6c52, 0x4eb9, 0x0000, kStep, 0x4a39, 0x0008, 0x6c54, 0x674a, 0x303c, 0x0000, 0x4eb9, 0x0000, kBlack,
                    0x5239, 0x0008, 0x6c52, 0x3039, 0x0008, 0x004e, 0x0240, 0x0001, 0x662e, 0x4eb9, 0x0000, kStep, 0x4a39,
                    0x0008, 0x6c54, 0x6720, 0x4eb9, 0x0000, kClean, 0x13fc, 0x00ff, 0x0008, 0x6c52, 0x4e75});
        put(kAttIn, {0x0c39, 0x0001, 0x0008, 0x6c52, 0x6500, 0x0094, 0x670e, 0x0c39, 0x0003, 0x0008, 0x6c52, 0x6538, 0x6762,
                     0x4e75, 0x33fc, 0x0000, 0x0008, 0x6c56, 0x33fc, 0x03ff, 0x0008, 0x6c58, 0x4eb9, 0x0000, kCopy, 0x0c39,
                     0x0004, 0x0008, 0x5aeb, 0x6608, 0x33fc, 0x0000, 0x0008, 0x683e, 0x4eb9, 0x0000, kGrey, 0x5239, 0x0008,
                     0x6c52, 0x4eb9, 0x0000, kStep, 0x4a39, 0x0008, 0x6c54, 0x6740, 0x4eb9, 0x0000, kCopy, 0x0c39, 0x0004,
                     0x0008, 0x5aeb, 0x6608, 0x33fc, 0x0000, 0x0008, 0x683e, 0x5239, 0x0008, 0x6c52, 0x3039, 0x0008, 0x004e,
                     0x0240, 0x0003, 0x6616, 0x4eb9, 0x0000, kStep, 0x4a39, 0x0008, 0x6c54, 0x6708, 0x13fc, 0x00ff, 0x0008,
                     0x6c52, 0x4e75});
        put(kGameIn, {0x0c39, 0x0001, 0x0008, 0x6c5a, 0x6564, 0x670e, 0x0c39, 0x0003, 0x0008, 0x6c5a, 0x6522, 0x6736, 0x4e75,
                      0x33fc, 0x0000, 0x0008, 0x6c56, 0x33fc, 0x03ff, 0x0008, 0x6c58, 0x6100, bsr(kGameIn + 42, kCopy),
                      0x6100, bsr(kGameIn + 46, kGrey), 0x5239, 0x0008, 0x6c5a, 0x6100, bsr(kGameIn + 56, kStep), 0x4a39,
                      0x0008, 0x6c54, 0x672a, 0x6100, bsr(kGameIn + 68, kCopy), 0x5239, 0x0008, 0x6c5a, 0x3039, 0x0008,
                      0x004e, 0x0240, 0x0003, 0x6614, 0x6100, bsr(kGameIn + 90, kStep), 0x4a39, 0x0008, 0x6c54, 0x6708,
                      0x13fc, 0x00ff, 0x0008, 0x6c5a, 0x4e75});
        put(kGameOut, {0x0c39, 0x0001, 0x0008, 0x6c5a, 0x650e, 0x670e, 0x0c39, 0x0003, 0x0008, 0x6c5a, 0x651e, 0x6736, 0x4e75,
                       0x33fc, 0x0000, 0x0008, 0x6c56, 0x33fc, 0x03ff, 0x0008, 0x6c58, 0x6100, bsr(kGameOut + 42, kGrey),
                       0x5239, 0x0008, 0x6c5a, 0x6100, bsr(kGameOut + 52, kStep), 0x4a39, 0x0008, 0x6c54, 0x6740, 0x303c,
                       0x0000, 0x6100, bsr(kGameOut + 68, kBlack), 0x5239, 0x0008, 0x6c5a, 0x6100, bsr(kGameOut + 78, kStep),
                       0x4a39, 0x0008, 0x6c54, 0x6726, 0x5239, 0x0008, 0x0105, 0x13fc, 0x00ff, 0x0008, 0x6c5a, 0x4e75});
        put(kCopy, {0x5239, 0x0008, 0x0100, 0x4e75});
        put(kGrey, {0x5239, 0x0008, 0x0101, 0x4e75});
        put(kBlack, {0x5239, 0x0008, 0x0102, 0x4e75});
        put(kStep, {0x5239, 0x0008, 0x0103, 0x13fc, 0x00ff, 0x0008, 0x6c54, 0x4e75});
        put(kClean, {0x5239, 0x0008, 0x0105, 0x4e75});
        put(kNoticeEnd, {0x4e75});
        // The demo: the pick (4 of them, by $85aea & 3), then the setup.
        put(kPick - 4, {0xff01, 0x00ff});  // the scenes' places - 1: 1-1, 2-1, 1-2, 1-1
        put(kPick, {0x1039, 0x0008, 0x5aea, 0x0240, 0x0003, 0x41fa, 0xfff0, 0x13f0, 0x0000, 0x0008, 0x5c28, 0xe548, 0x41f9,
                    0x0000, kDatas, 0x23f0, 0x0000, 0x0008, 0x5aee, 0x5239, 0x0008, 0x5aea, 0x0239, 0x0083, 0x0008, 0x5aea});
        put(kAfterPick, {0x4eb9, 0x0000, kDips, 0x6100, kSetup - (kAfterPick + 8), 0x4e75});
        for (u32 k = 0; k < 4; ++k) {
            const u32 data = kDatas + 0x40 + 0x20 * k;
            put(kDatas + 4 * k, {0x0000, static_cast<u16>(data)});
            put(data, {0x0000, 5, 0x0010, static_cast<u16>(3 + k), 0xffff, 0xffff});
        }
        put(kRecordInit, {0x33fc, 0x0000, 0x0008, 0x5af4, 0x33fc, 0x0001, 0x0008, 0x5af2, 0x4e75});
        put(kPlayInit, {0x2079, 0x0008, 0x5aee, 0x33d8, 0x0008, 0x5af4, 0x33d8, 0x0008, 0x5af2, 0x23c8, 0x0008, 0x5aee, 0x4e75});
        put(kSetup, {0x61e4, 0x4e71});
        put(kForce, {0x13fc, 0x003c, 0x0008, 0x000c, 0x23fc, 0x1234, 0x5678, 0x0008, 0x0054, 0x4e75});
        put(kRecorder, {0x48e7, 0x0080, 0x3c39, 0x000e, 0x0002, 0x4646, 0xbc79, 0x0008, 0x5af4, 0x4e75});
        put(kFrameCall, {static_cast<u16>(0x6100 | (kPlayer - (kFrameCall + 2))), 0x4e75});
        put(kPlayer, {0x48e7, 0x0080, 0x3c39, 0x000e, 0x0002, 0x4646, 0x5379, 0x0008, 0x5af2, 0x4e75});
        const std::vector<u8> before = rom;
        const std::vector<SceneInfo> scenes3 = bloodbro::find_scenes(rom);

        std::vector<DemoInfo> d = bloodbro::demos(rom);
        check(d.size() == 4 && d[0].scene == 0 && d[1].scene == 2 && d[2].scene == 1 && d[3].scene == 0 &&
                  d[0].difficulty == 3 && d[1].data == kDatas + 0x60 && d[1].frames == 5 + 4 && d[1].bytes == 12 && !d[1].own,
              "the game's demos: their scenes, Very hard, their data");
        Attract a = bloodbro::attract(rom);
        check(a.steps.size() == 5 && a.steps[0].name == "High scores" && a.steps[1].name == "Notice" &&
                  a.steps[2].name == "TAD logo" && a.steps[3].name == "Title" && a.steps[4].name == "Demo" &&
                  a.steps[4].routine == kPick && a.screens.size() == 5 && a.select == 0 && a.fbi == 0,
              "the attract mode's screens, the notice's parts off");
        check(a.steps[0].fade_in == kHigh && a.steps[0].fade_out == kHigh + 6 && a.steps[3].fade_in == 0 &&
                  a.steps[3].fade_out == kTitle + 16 && a.steps[1].fade_in == 0 && a.steps[1].fade_out == kFbi + 14 &&
                  a.select_fade == kNotice + 20 && a.fbi_fade == kFbi + 8,
              "each screen's fades: the notice's parts fade in on their own, out with it");
        check(a.select_hold == 0x39 && a.select_next == 4 && a.select_back == 5, "the scene select's controls");

        // The fades: as the game has them, then edited.
        {
            const std::vector<u8> unfaded = rom;
            Fades fd = bloodbro::fades(rom);
            const auto by = [&](const Fades &f, u32 routine) -> const FadeRoutine * {
                for (const FadeRoutine &r : f.routines)
                    if (r.routine == routine) return &r;
                return nullptr;
            };
            const FadeRoutine *gi = by(fd, kGameIn), *go = by(fd, kGameOut), *ai = by(fd, kAttIn), *ao = by(fd, kFade);
            check(fd.routines.size() == 4 && gi && go && ai && ao && gi->in && !go->in && ai->in && !ao->in &&
                      gi->name == "Fade in" && ao->name == "Attract mode's fade out",
                  "four fade routines, in and out");
            check(gi && go && ai && ao && gi->game == Fade{true, 1, 4, false} && go->game == Fade{true, 1, 1, false} &&
                      ai->game == Fade{true, 1, 4, false} && ao->game == Fade{true, 1, 2, false} && ao->fade == ao->game,
                  "as the game fades: through grey, the last part once in 4, 1 or 2 frames");
            check(ai && ao && ai->calls == std::vector<u32>{kHigh, kNotice + 20, kFbi + 8} &&
                      ao->calls == std::vector<u32>{kHigh + 6, kTitle + 16, kFbi + 14} && fd.own.empty(),
                  "their calls");
            for (FadeRoutine &r : fd.routines) {
                if (r.routine == kGameIn) r.fade = {false, 1, 8, false};
                if (r.routine == kFade) r.fade.cut = true;
            }
            fd.own.push_back({kTitle + 16, kFade, {true, 2, 2, false}});
            ScriptWrites out;
            std::string error;
            check(bloodbro::edit_fades(rom, fd, 0x4000, out, error), "fades edited");
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
            const Fades back = bloodbro::fades(rom);
            const FadeRoutine *gi2 = by(back, kGameIn), *ao2 = by(back, kFade);
            check(gi2 && ao2 && gi2->fade == Fade{false, 1, 8, false} && ao2->fade.cut && word(kGameIn) == 0x4ef9 &&
                      word(kFade) == 0x4ef9 && back.own.size() == 1 && back.own[0].at == kTitle + 16 &&
                      back.own[0].fade == Fade{true, 2, 2, false} && long_at(kTitle + 18) != kFade &&
                      ao2->calls.size() == 3 && bloodbro::attract(rom).steps[3].fade_out == kTitle + 16,
                  "read back: the routines jump to their copies, the title's call goes to its own");
            // The copies, run: the helpers count their calls.
            Memory mem;
            mem.words(0, {0x0000, 0xf000, 0x0000, 0x0200});
            std::copy(rom.begin() + 0x3000, rom.begin() + 0x6000, mem.m.begin() + 0x3000);
            const auto call = [&](u32 routine, u32 state, u16 frame) {
                mem.words(0x200, {0x4eb9, static_cast<u16>(routine >> 16), static_cast<u16>(routine), 0x4e72, 0x2700});
                mem.write16(0x004e, frame);
                mem.write8(0x6c54, 0);
                m68k::Cpu cpu(mem);
                cpu.reset();
                for (int i = 0; i < 4000 && !cpu.regs().stopped; ++i) cpu.step();
                return mem.m[state & 0xffff];
            };
            const auto counts = [&](int c, int g, int b, int st, int cl) {
                return mem.m[0x100] == c && mem.m[0x101] == g && mem.m[0x102] == b && mem.m[0x103] == st && mem.m[0x105] == cl;
            };
            mem.write8(0x6c5a, 1);
            check(call(kGameIn, 0x86c5a, 1) == 3 && counts(1, 0, 0, 0, 0), "in, not through grey: the colours, on to the last part");
            check(call(kGameIn, 0x86c5a, 5) == 3 && counts(1, 0, 0, 0, 0), "... a step once in 8 frames: not this one");
            check(call(kGameIn, 0x86c5a, 8) == 0xff && counts(1, 0, 0, 1, 0), "... this one: there, over");
            std::fill(mem.m.begin() + 0x100, mem.m.begin() + 0x110, u8{0});
            for (u32 i = 0; i < 0x800; ++i) mem.m[0x643e + i] = static_cast<u8>(i * 7 + 1);
            mem.write8(0x6c52, 1);
            check(call(kFade, 0x86c52, 1) == 0xff && counts(0, 0, 1, 1, 1) &&
                      std::equal(mem.m.begin() + 0x643e, mem.m.begin() + 0x6c3e, mem.m.begin() + 0x6c5c),
                  "out, cut: black at once, the clean up, over");
            std::fill(mem.m.begin() + 0x100, mem.m.begin() + 0x110, u8{0});
            const u32 own = long_at(kTitle + 18);
            mem.write8(0x6c52, 1);
            check(call(own, 0x86c52, 1) == 2 && counts(0, 1, 0, 0, 0), "the title's own: grey, a step once in 2 frames");
            check(call(own, 0x86c52, 2) == 0xff && counts(0, 1, 1, 2, 1), "... grey there, black, there, over");
            fd.own[0].fade.grey_every = 3;
            check(!bloodbro::edit_fades(rom, fd, 0x4000, out, error), "a step of 3 frames: refused");
            // As the game has them again.
            Fades game = bloodbro::fades(rom);
            for (FadeRoutine &r : game.routines) r.fade = r.game;
            game.own.clear();
            check(bloodbro::edit_fades(rom, game, 0x4000, out, error), "the game's fades again");
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
            check(rom == unfaded, "the program as it was");
        }

        // Recording: from reset straight to a demo of 2-1 at Normal, after
        // a fade out as the screens end, the recorder in the playback's place.
        const auto patches = bloodbro::record_patches(rom, 2, 1, 0x87800);
        check(patches.size() == 4, "four changes to record a demo");
        if (patches.size() == 4) {
            const std::vector<u8> &c = patches[0].second;
            const auto cw = [&](size_t i) { return static_cast<u16>(c[2 * i] << 8 | c[2 * i + 1]); };
            check(patches[0].first == kEntry && c.size() == 62 && cw(0) == 0x13fc && cw(3) == 0x6c52 && cw(6) == kFrame &&
                      cw(9) == kFade && cw(13) == 0x6aec && cw(14) == 0x13fc && cw(19) == 0x0001 && cw(20) == 0x0008 &&
                      cw(21) == 0x5c28 && cw(23) == 0x0008 && cw(24) == 0x7800 && cw(28) == 0x0000 &&
                      cw(29) == kAfterPick && cw(30) == 0x60fe,
                  "at the attract mode's start: the fade out, the scene (its place - 1), where to record, the demo");
            check(patches[1].first == kSetup && patches[1].second == std::vector<u8>{0x61, static_cast<u8>(kRecordInit - (kSetup + 2))},
                  "the setup starts the recorder");
            check(patches[2].first == kFrameCall && patches[2].second == std::vector<u8>{0x61, static_cast<u8>(kRecorder - (kFrameCall + 2))},
                  "each frame's input through the recorder");
            check(patches[3].first == kForce && patches[3].second == std::vector<u8>{0x13, 0xfc, 0x00, 0x14, 0x00, 0x08, 0x00, 0x0c},
                  "the difficulty asked for");
        }
        check(bloodbro::record_patches(rom, 3, 1, 0x87800).empty(), "no such scene: none");

        // The demos edited: one recorded first, the game's second at Easy;
        // the others out.
        const std::vector<u8> recorded = {0x00, 0x00, 0x00, 0x07, 0x00, 0x18, 0x00, 0x02, 0xff, 0xff, 0xff, 0xff};
        const auto apply = [&](const ScriptWrites &out) {
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), rom.begin() + w.address);
        };
        ScriptWrites out;
        std::string error;
        check(bloodbro::edit_demos(rom, {{2, 1, 0, recorded}, {2, 0, kDatas + 0x60, {}}}, kFree, out, error), "two demos");
        apply(out);
        d = bloodbro::demos(rom);
        const u32 block = long_at(kPick + 2);
        check(d.size() == 2 && d[0].scene == 2 && d[0].difficulty == 1 && d[0].own && d[0].frames == 9 && d[0].bytes == 12 &&
                  d[1].scene == 2 && d[1].difficulty == 0 && !d[1].own && d[1].data == kDatas + 0x60,
              "read back: the recorded one in the block, the game's where it was");
        check(word(kPick) == 0x4eb9 && block >= kFree && word(kPick + 6) == 0x6000 &&
                  kPick + 8 + static_cast<s16>(word(kPick + 8)) == kAfterPick && word(kForce) == 0x4eb9 &&
                  long_at(kForce + 2) == block + 70 && word(kForce + 6) == 0x4e71,
              "the game picks them, and sets their difficulty, through the block");
        // Its routines, run: the pick takes the demo $85aea counts (0 past
        // the last), keeps its bit 7 (a coin), counts on; the difficulty is
        // the one picked's.
        {
            Memory mem;
            mem.words(0, {0x0000, 0xf000, 0x0000, 0x0100});
            mem.words(0x100, {0x4eb9, static_cast<u16>(block >> 16), static_cast<u16>(block), 0x4eb9,
                              static_cast<u16>((block + 70) >> 16), static_cast<u16>(block + 70), 0x4e72, 0x2700});
            std::copy(rom.begin() + block, rom.begin() + block + 0x100, mem.m.begin() + (block & 0xffff));
            const auto run = [&](u8 count) {
                mem.write8(0x5aea, count);
                m68k::Cpu cpu(mem);
                cpu.reset();
                for (int i = 0; i < 200 && !cpu.regs().stopped; ++i) cpu.step();
                return cpu.regs().stopped;
            };
            const auto l = [&](u32 a) { return static_cast<u32>(mem.read16(a) << 16 | mem.read16(a + 2)); };
            check(run(0x81) && mem.m[0x5aea] == 0x82 && mem.m[0x5c28] == 1 && l(0x5aee) == kDatas + 0x60 && mem.m[0x000c] == 0,
                  "demo 2: its scene, data and difficulty; the coin's bit kept");
            check(run(0x02) && mem.m[0x5aea] == 0x01 && mem.m[0x5c28] == 1 && l(0x5aee) == d[0].data && mem.m[0x000c] == 0x14,
                  "past the last: the first again");
        }
        // Again, the recorded one alone: the block written again, the old one free.
        check(bloodbro::edit_demos(rom, {{2, 3, d[0].data, {}}}, kFree, out, error), "one demo");
        apply(out);
        {
            int blocks = 0;
            for (size_t at = 0; at + 6 <= rom.size(); at += 2) blocks += std::equal(rom.begin() + at, rom.begin() + at + 6, "TADDMO");
            const std::vector<DemoInfo> one = bloodbro::demos(rom);
            check(blocks == 1 && one.size() == 1 && one[0].own && one[0].difficulty == 3 && one[0].frames == 9 &&
                      std::equal(recorded.begin(), recorded.end(), rom.begin() + one[0].data),
                  "its data moved with the block");
        }
        check(!bloodbro::edit_demos(rom, {}, kFree, out, error), "none: refused");
        check(!bloodbro::edit_demos(rom, {{2, 3, 0, {0x00, 0x00}}}, kFree, out, error), "an empty recording: refused");
        // A scene added before it: the demo's scene is where it went.
        check(bloodbro::add_scene(rom, 0, true, kFree, out, error), "a scene added after 1-1");
        apply(out);
        d = bloodbro::demos(rom);
        check(d.size() == 1 && d[0].scene == 3, "the demo of 2-1 plays it still");

        // The screens: the title, the notice, two demos; the notice's parts on.
        rom = before;
        a.steps = {a.steps[3], a.steps[1], a.steps[4], a.steps[4]};
        a.select = a.fbi = 1;
        a.select_hold = 0x44;
        a.select_next = 6;
        a.select_back = 4;
        check(bloodbro::edit_attract(rom, a, kFree, out, error), "the screens edited");
        apply(out);
        Attract b = bloodbro::attract(rom);
        check(b.steps.size() == 4 && b.steps[0].name == "Title" && b.steps[1].name == "Notice" && b.steps[2].name == "Demo" &&
                  b.steps[3].name == "Demo" && b.screens.size() == 5 && b.select == 1 && b.fbi == 1 && word(kEntry) == 0x4ef9 &&
                  word(kNotice) == 0x4e71 && word(kFbi) == 0x4e71 && b.select_hold == 0x44 && b.select_next == 6 &&
                  b.select_back == 4,
              "read back: in a loop in the free space, the parts on, the scene select's controls");
        {
            Attract c = b;
            c.select_hold = 0;
            check(!bloodbro::edit_attract(rom, c, kFree, out, error), "nothing held: refused");
            c = b;
            c.select_next = 4;
            check(!bloodbro::edit_attract(rom, c, kFree, out, error), "next and back the same: refused");
        }
        check(bloodbro::record_patches(rom, 0, 3, 0x87800).size() == 4, "a demo recorded from the new loop's start");
        b.steps = b.screens;
        b.select = b.fbi = 0;
        b.select_hold = 0x39;
        b.select_next = 4;
        b.select_back = 5;
        check(bloodbro::edit_attract(rom, b, kFree, out, error), "as the game has them");
        apply(out);
        check(rom == before, "the program as it was");
        b.steps = {};
        check(!bloodbro::edit_attract(rom, b, kFree, out, error), "no screens: refused");
        (void)scenes3;
    }

    r.byte(ram::kSceneId, 0x55);
    check(bloodbro::game_state(r.view(), scenes).section == "ending", "the ending");
    check(bloodbro::game_state(r.view(), {}).section.empty(), "no scenes known: nothing told");

    // The texts: a printer (as the game's), three calls to it and the
    // strings they print, made here.
    std::printf("bloodbro: texts\n");
    {
        constexpr u32 kPrint = 0x400, kFree = 0x6000;
        std::vector<u8> rom(0x8000, 0);
        std::fill(rom.begin() + kFree, rom.end(), 0xff);
        put8(rom, kPrint, {0x10, 0x18, 0x0c, 0x00, 0x00, 0xff, 0x67, 0x10, 0x0c, 0x00, 0x00, 0x0f, 0x63,
                           0x04, 0x32, 0xc0, 0x60, 0xee, 0xe9, 0x48, 0xe1, 0x48, 0x60, 0xe8, 0x4e, 0x75});
        // lea $8d8d4,a1; lea $500,a0; jsr print; rts
        put16(rom, 0x100, {0x43f9, 0x0008, 0xd8d4, 0x41f9, 0x0000, 0x0500, 0x4eb9, 0x0000, kPrint, 0x4e75});
        // lea $520(pc),a0; bsr.w print; rts
        put16(rom, 0x120, {0x41fa, 0x520 - 0x122, 0x6100, kPrint - 0x126, 0x4e75});
        // lea $540,a0; lea (0,a0,d0.w),a0; jsr print; rts: a table
        put16(rom, 0x140, {0x41f9, 0x0000, 0x0540, 0x41f0, 0x0000, 0x4eb9, 0x0000, kPrint, 0x4e75});
        put8(rom, 0x500, {0x00, 'H', 'E', 'L', 'L', 'O', 0xff});
        put8(rom, 0x520, {0x03, 'P', 'C', 0xff});
        put8(rom, 0x540, {0x00, 'A', 'B', 0xff, 0xff, 0x00, 'C', 'D', 0xff, 0xff, 0x00, 'E', 'F', 0xff, 0xff});
        const auto find = [](const std::vector<TextString> &t, u32 a) -> const TextString * {
            for (const TextString &x : t)
                if (x.address == a) return &x;
            return nullptr;
        };
        std::vector<TextString> t = bloodbro::texts(rom);
        check(t.size() == 5, "five: one by a long, one by the pc, a table of three");
        const TextString *hello = find(t, 0x500), *pc = find(t, 0x520), *table = find(t, 0x545);
        check(hello && hello->bytes == std::vector<u8>{0, 'H', 'E', 'L', 'L', 'O'} && hello->row == 3 &&
                  hello->column == 10 && hello->room == 6 && hello->movable && hello->used_at == std::vector<u32>{0x106},
              "a string, where on screen, pointed at by a long: it can move");
        check(pc && pc->row < 0 && !pc->movable && pc->used_at == std::vector<u32>{0x120},
              "pointed at from the pc: it can't move; where it goes on screen not known");
        check(table && table->bytes == std::vector<u8>{0, 'C', 'D'} && !table->movable && !table->what.empty() &&
                  find(t, 0x54a),
              "a table's entries, one after another");
        ScriptWrites out;
        std::string error;
        const auto apply = [&](std::vector<u8> &r) {
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), r.begin() + w.address);
            out = {};
        };
        std::vector<u8> edited = rom;
        check(bloodbro::edit_text(edited, 0x500, {0, 'H', 'I'}, kFree, out, error), "shorter: written");
        apply(edited);
        t = bloodbro::texts(edited);
        check(find(t, 0x500) && find(t, 0x500)->bytes == std::vector<u8>{0, 'H', 'I'}, "where it was, ended sooner");
        const std::vector<u8> longer = {2, 'H', 'E', 'L', 'L', 'O', ' ', 'T', 'H', 'E', 'R', 'E'};
        check(bloodbro::edit_text(edited, 0x500, longer, kFree, out, error), "longer: written");
        apply(edited);
        t = bloodbro::texts(edited);
        const u32 moved = (static_cast<u32>(edited[0x108]) << 24) | (static_cast<u32>(edited[0x109]) << 16) |
                          (static_cast<u32>(edited[0x10a]) << 8) | edited[0x10b];
        check(moved >= kFree && find(t, moved) && find(t, moved)->bytes == longer && find(t, moved)->row == 3,
              "into free space, the lea pointing there");
        check(bloodbro::edit_text(edited, moved, {2, 'O', 'K'}, kFree, out, error), "the moved one, written again");
        apply(edited);
        check(bloodbro::texts(edited).size() == 5, "still five");
        check(!bloodbro::edit_text(rom, 0x520, {3, 'L', 'O', 'N', 'G'}, kFree, out, error) && out.writes.empty(),
              "longer, pointed at from the pc: refused");
        check(!bloodbro::edit_text(rom, 0x545, {0, 'L', 'O', 'N', 'G'}, kFree, out, error), "longer, in a table: refused");
        check(bloodbro::edit_text(rom, 0x545, {0, 'X'}, kFree, out, error) && !out.writes.empty(), "shorter, in a table: written");
        out = {};
        check(!bloodbro::edit_text(rom, 0x501, {0}, kFree, out, error), "no text there: refused");
        check(!bloodbro::edit_text(rom, 0x500, {0, 0xff}, kFree, out, error), "an end mark in it: refused");
        // Moved on screen: the lea a1's long changes; a text without one can't.
        t = bloodbro::texts(rom);
        check(find(t, 0x500)->place == 0x100 && find(t, 0x520)->place == 0 && find(t, 0x545)->place == 0,
              "the places: hello's lea a1");
        std::vector<u8> placed = rom;
        check(bloodbro::move_text(placed, 0x500, 20, 4, out, error) && !out.writes.empty(), "moved to row 20, column 4");
        apply(placed);
        check(std::vector<u8>(placed.begin() + 0x102, placed.begin() + 0x106) == std::vector<u8>{0x00, 0x08, 0xdd, 0x08},
              "08dd08 in the lea");
        check(find(bloodbro::texts(placed), 0x500)->row == 20 && find(bloodbro::texts(placed), 0x500)->column == 4,
              "and read back there");
        check(!bloodbro::move_text(rom, 0x520, 5, 5, out, error) && out.writes.empty(), "no place: refused");
        check(!bloodbro::move_text(rom, 0x500, 31, 30, out, error) && !bloodbro::move_text(rom, 0x500, 0, 32, out, error) &&
                  out.writes.empty(),
              "past the text RAM, or a column too far: refused");
        check(bloodbro::move_text(rom, 0x500, 31, 27, out, error), "the last row, to its end: written");
        out = {};
        const std::vector<TextFont> fonts = bloodbro::fonts(0);
        check(fonts.size() == 5 && fonts[3].w == 4 && fonts[3].order.size() == 16 && fonts[3].count == 28 * 16,
              "the fonts: the big one 4 x 4 a letter, 28 of them");
    }

    // The HUD: each part's routine, the other places that hold its cells,
    // and the top line's picture, as the game has them, made here.
    std::printf("bloodbro: HUD\n");
    {
        std::vector<u8> rom(0x8000, 0);
        put16(rom, 0x1000, {0x43f9, 0x0008, 0xd896, 0x32fc, 0x0006, 0x32fc, 0x0007, 0x41f9, 0x0008, 0x5c14, 0x4e75});
        put16(rom, 0x1020, {0x43f9, 0x0008, 0xd880, 0x32fc, 0x1002, 0x32fc, 0x1003, 0x41f9, 0x0008, 0x0860, 0x4e75});
        put16(rom, 0x1040, {0x43f9, 0x0008, 0xd8ac, 0x32fc, 0x2004, 0x32fc, 0x2005, 0x41f9, 0x0008, 0x0f20, 0x4e75});
        put16(rom, 0x1100, {0x1c39, 0x0008, 0x086c, 0x5306, 0x43f9, 0x0008, 0xdf00, 0x5306, 0x6b04, 0x32fc, 0x1364});
        put16(rom, 0x1138, {0x43f9, 0x0008, 0xdf40});
        put16(rom, 0x1200, {0x1c39, 0x0008, 0x0f2c, 0x5306, 0x43f9, 0x0008, 0xdf40, 0x5306, 0x6b04, 0x333c, 0x2364});
        put16(rom, 0x1238, {0x43f9, 0x0008, 0xdf80});
        put16(rom, 0x1248, {0x32fc, 0x0000});  // the slip: forward, where the rest go back
        put16(rom, 0x1300, {0x43f9, 0x0008, 0xde40, 0x32fc, 0x1360, 0x32bc, 0x1362, 0x43f9, 0x0008, 0xde80, 0x32fc, 0x1361,
                            0x32bc, 0x1363, 0x43f9, 0x0008, 0xdec0});
        put16(rom, 0x1340, {0x43f9, 0x0008, 0xde7c, 0x32fc, 0x2360, 0x32bc, 0x2362, 0x43f9, 0x0008, 0xdebc, 0x32fc, 0x2361,
                            0x32bc, 0x2363, 0x43f9, 0x0008, 0xdefc});
        put16(rom, 0x1400, {0x43f9, 0x0008, 0xdf08, 0x32fc, 0x0365, 0x32fc, 0x0366, 0x32fc, 0x0367, 0x32fc, 0x0368, 0x4e75});
        put16(rom, 0x1440, {0x43f9, 0x0008, 0xdf58, 0x0839, 0x0007, 0x0008, 0x002a, 0x6710, 0x7e04, 0x303c, 0x0398});
        // lea $8df10,a1; move.w #20,d7; jsr wipe; jsr gauge
        put16(rom, 0x1500, {0x43f9, 0x0008, 0xdf10, 0x3e3c, 0x0014, 0x4eb9, 0x0000, 0x4ecc, 0x4eb9, 0x0000, 0x1400});
        put16(rom, 0x1520, {0x33f9, 0x0008, 0xdf40, 0x0008, 0x5c08});  // the lives kept over a screen
        put16(rom, 0x1530, {0x33f9, 0x0008, 0x5c08, 0x0008, 0xdf40});  // and back
        put16(rom, 0x1540, {0x23fc, 0x0000, 0x0000, 0x0008, 0xde40});  // name entry wipes the dynamite
        put16(rom, 0x1550, {0x33f9, 0x0008, 0xdf40, 0x0008, 0xdf00});  // text to text: not a keep
        // lea picture(pc),a0; lea $85b04,a1; moveq #31,d7; move.w (a0)+,(a1)+
        put16(rom, 0x1600, {0x41fa, 0x1700 - 0x1602, 0x43f9, 0x0008, 0x5b04, 0x7e1f, 0x32d8});
        for (int c = 0; c < 32; ++c) put16(rom, 0x1700 + 2 * static_cast<u32>(c), {static_cast<u16>(0x100 + c)});
        const auto lng = [](const std::vector<u8> &r, u32 a) {
            return static_cast<u32>(r[a]) << 24 | static_cast<u32>(r[a + 1]) << 16 | static_cast<u32>(r[a + 2]) << 8 | r[a + 3];
        };
        const auto wd = [](const std::vector<u8> &r, u32 a) { return static_cast<u16>(r[a] << 8 | r[a + 1]); };
        const Hud hud = bloodbro::hud(rom);
        check(hud.parts.size() == 9 && hud.first_row == 2 && hud.last_row == 29 && hud.columns == 32, "nine parts, rows 2-29");
        if (hud.parts.size() == 9) {
            const HudPart &top = hud.parts[0], &lives1 = hud.parts[3], &lives2 = hud.parts[4], &dyn1 = hud.parts[5],
                          &gauge = hud.parts[7], &credits = hud.parts[8];
            check(top.row == 2 && top.column == 11 && top.w == 10 && top.places == std::vector<u32>{0x1002},
                  "the best score: row 2, column 11");
            check(lives1.row == 28 && lives1.column == 0 && lives1.h == 2 &&
                      lives1.places == std::vector<u32>{0x110a, 0x113a, 0x1522, 0x1536},
                  "1UP lives: its two leas, and where they are kept and put back");
            check(lives2.row == 28 && lives2.column == 29, "2UP lives: drawn back from column 32");
            check(dyn1.row == 25 && dyn1.h == 3 && dyn1.places == std::vector<u32>{0x1302, 0x1310, 0x131e, 0x1546},
                  "1UP dynamite: three rows, and name entry's wipe");
            check(gauge.w == 25 && gauge.places == std::vector<u32>{0x1402, 0x1502}, "the gauge, and its wipe");
            check(credits.row == 29 && credits.column == 12, "the credits");
        }
        ScriptWrites out;
        std::string error;
        const auto moved_in = [&](const std::vector<u8> &from, int part, int row, int column, u32 free_from) {
            std::vector<u8> r = from;
            out = {};
            if (!bloodbro::move_hud(from, part, row, column, free_from, out, error)) return std::vector<u8>{};
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), r.begin() + w.address);
            return r;
        };
        const auto moved = [&](int part, int row, int column) { return moved_in(rom, part, row, column, 0); };
        std::vector<u8> r = moved(0, 5, 11);
        check(!r.empty() && lng(r, 0x1002) == 0x8d800 + 5 * 0x40 + 22 && wd(r, 0x1700 + 22) == 0 && wd(r, 0x1700 + 40) == 0 &&
                  wd(r, 0x1700) == 0x100 && wd(r, 0x1700 + 44) == 0x116,
              "the best score to row 5: off the top line's picture");
        check(!r.empty() && bloodbro::hud(r).parts[0].row == 5, "found there again");
        r = moved(1, 2, 1);
        check(!r.empty() && lng(r, 0x1022) == 0x8d882 && wd(r, 0x1700) == 0 && wd(r, 0x1702) == 0x100 && wd(r, 0x1714) == 0x109 &&
                  wd(r, 0x1716) == 0x10b,
              "1UP one along: its words in the picture with it");
        r = moved(3, 10, 10);
        const u32 d = (10 - 28) * 0x40 + 20;
        check(!r.empty() && lng(r, 0x110a) == 0x8df00 + d && lng(r, 0x113a) == 0x8df40 + d && lng(r, 0x1522) == 0x8df40 + d &&
                  lng(r, 0x1536) == 0x8df40 + d && lng(r, 0x1552) == 0x8df40 && lng(r, 0x1556) == 0x8df00 && lng(r, 0x1526) == 0x85c08,
              "1UP lives: every place with it, the keep's other end as it was");
        r = moved(4, 10, 10);
        check(!r.empty() && wd(r, 0x1248) == 0x333c && bloodbro::hud(r).parts[4].column == 10, "2UP lives: its slip set right");
        r = moved(5, 20, 0);
        check(!r.empty() && lng(r, 0x1546) == 0x8d800 + 20 * 0x40, "1UP dynamite: name entry's wipe with it");
        check(moved(7, 28, 4).size() == rom.size() && out.writes.empty(), "where it is: nothing to write");
        check(moved(7, 28, 8).empty() && !error.empty(), "the gauge past the right edge: refused");
        check(moved(0, 1, 0).empty() && moved(5, 28, 0).empty(), "above row 2, or below 29: refused");
        check(moved(8, 29, 0).empty() && error.find("1UP lives") != std::string::npos, "over another part: refused, and which");
        check(moved(9, 10, 0).empty(), "no such part");
        std::vector<u8> missing = rom;
        put16(missing, 0x1400, {0x4e71});
        check(bloodbro::hud(missing).parts.empty() && moved(0, 3, 0).size() == rom.size(),
              "a routine not found: no HUD (the full one still moves)");
        ScriptWrites none;
        check(!bloodbro::move_hud(missing, 0, 3, 0, 0, none, error) && none.writes.empty(), "and none moved");

        // The top line kept as a game ends and put back for the attract
        // screens. With room, TOP, 1UP or 2UP off it makes copies of both
        // that keep and put back each of the three where it is.
        std::vector<u8> kept = rom;
        put16(kept, 0x1800, {0x43f9, 0x0008, 0xd880, 0x41f9, 0x0008, 0x5b04, 0x7e1f, 0x30d9, 0x51cf, 0xfffc, 0x4e75});
        put16(kept, 0x1820, {0x41f9, 0x0008, 0x5b04, 0x43f9, 0x0008, 0xd880, 0x7e1f, 0x32d8, 0x51cf, 0xfffc, 0x4e75});
        std::fill(kept.begin() + 0x6000, kept.end(), u8{0xff});
        r = moved_in(kept, 1, 2, 1, 0x6000);
        check(!r.empty() && wd(r, 0x1800) == 0x43f9 && wd(r, 0x1702) == 0x100, "1UP along the top line: no copies, the picture as before");
        r = moved_in(kept, 0, 5, 11, 0x6000);
        const u32 keep = lng(r, 0x1802), back = lng(r, 0x1822);
        check(!r.empty() && wd(r, 0x1800) == 0x4ef9 && wd(r, 0x1820) == 0x4ef9 && keep >= 0x6010 && back == keep + 62 &&
                  wd(r, 0x1806) == 0x41f9 && wd(r, 0x1826) == 0x43f9,
              "TOP to row 5: the keeping and putting back jump to copies in the free room");
        check(!r.empty() && lng(r, keep + 2) == 0x8d800 + 5 * 0x40 + 22 && lng(r, keep + 8) == 0x85b04 + 22 &&
                  lng(r, keep + 22) == 0x8d880 && lng(r, keep + 28) == 0x85b04 && lng(r, keep + 42) == 0x8d8ac &&
                  lng(r, keep + 48) == 0x85b04 + 44 && wd(r, keep + 60) == 0x4e75 && lng(r, back + 2) == 0x85b04 + 22 &&
                  lng(r, back + 8) == 0x8d800 + 5 * 0x40 + 22 && wd(r, back + 14) == 0x32d8,
              "each part kept from where it is, in the slot its letters have in the picture");
        check(!r.empty() && wd(r, 0x1700 + 22) == 0x10b && wd(r, 0x1700 + 40) == 0x114, "the picture left as it is");
        const Hud with = bloodbro::hud(r);
        check(with.parts.size() == 9 && with.parts[0].places == std::vector<u32>{0x1002, keep + 2, back + 8} &&
                  with.parts[1].places == std::vector<u32>{0x1022, keep + 22, back + 28},
              "the copies' places are the parts'");
        std::vector<u8> r2 = moved_in(r, 1, 20, 3, 0x6000);
        check(!r2.empty() && lng(r2, keep + 22) == 0x8d800 + 20 * 0x40 + 6 && lng(r2, back + 28) == 0x8d800 + 20 * 0x40 + 6 &&
                  lng(r2, keep + 28) == 0x85b04 && lng(r2, 0x1802) == keep,
              "then 1UP off it too: the copies follow, no more made");
        check(moved_in(kept, 0, 5, 11, 0).size() == kept.size() && wd(kept, 0x1800) == 0x43f9 && !out.writes.empty(),
              "with no room given: as before (off the picture)");
    }

    // Sprite frames: the code that reads the tables, the tables (every frame
    // at an empty record but frame 1), and free space, made here.
    std::printf("bloodbro: frames\n");
    {
        constexpr u32 kMain = 0x10000, kAltTable = 0x20000, kEmpty = 0x18000, kOne = 0x18010, kFree = 0x30000;
        std::vector<u8> rom(0x40000, 0);
        std::fill(rom.begin() + kFree, rom.end(), 0xff);
        // andi.w #$3ff,d0; lea alt,a1; bra; andi.w #$fff,d0; lea main,a1; lsl.w #2,d0; movea.l (a1,d0.w),a1
        put16(rom, 0x100, {0x0240, 0x03ff, 0x43f9, 0x0002, 0x0000, 0x6008});
        put16(rom, 0x110, {0x0240, 0x0fff, 0x43f9, 0x0001, 0x0000, 0xe548, 0x2271, 0x0000});
        for (u32 i = 0; i < 0x1000; ++i) put16(rom, kMain + 4 * i, {0x0001, 0x8000});
        for (u32 i = 0; i < 0x400; ++i) put16(rom, kAltTable + 4 * i, {0x0001, 0x8000});
        put16(rom, kEmpty, {0, 0, 0x1000, 0});
        put16(rom, kMain + 4, {0x0001, 0x8010});
        // 2x2 tiles from 100 at -8,-16; 1x1 from 200 (a high bit kept), flipped, colour 3, the last
        put16(rom, kOne, {0xfff8, 0xfff0, 0x0090, 0x0100, 0x0000, 0x0000, 0x3003, 0x8200});
        const auto lng = [](const std::vector<u8> &r, u32 a) {
            return static_cast<u32>(r[a]) << 24 | static_cast<u32>(r[a + 1]) << 16 | static_cast<u32>(r[a + 2]) << 8 | r[a + 3];
        };
        const auto frame = [](const std::vector<u8> &r, u32 n) {
            for (const SpriteFrame &f : bloodbro::sprite_frames(r))
                if (f.number == n) return f;
            return SpriteFrame{};
        };
        const std::vector<SpriteFrame> all = bloodbro::sprite_frames(rom);
        check(all.size() == 0x900 + 0x400 && all[0].pieces.empty() && all[0].shared == 0xd00 - 1, "every frame; all but one empty");
        const SpriteFrame one = frame(rom, 1);
        check(one.record == kOne && one.entry == kMain + 4 && one.bytes == 16 && one.pieces.size() == 2 &&
                  one.pieces[0].dx == -8 && one.pieces[0].dy == -16 && one.pieces[0].w == 2 && one.pieces[0].h == 2 &&
                  one.pieces[0].tile == 0x100 && one.pieces[1].flip_x && !one.pieces[1].flip_y && one.pieces[1].colour == 3 &&
                  one.pieces[1].tile == 0x200 && one.pieces[1].tile_bits == 0x8000,
              "frame 1: its two pieces");
        ScriptWrites out;
        std::string error;
        const auto edited = [&](const std::vector<u8> &from, u32 n, const std::vector<FramePiece> &pieces) {
            std::vector<u8> r = from;
            out = {};
            if (!bloodbro::edit_frame(from, n, pieces, kFree, 0x2000, out, error)) return std::vector<u8>{};
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), r.begin() + w.address);
            return r;
        };
        check(edited(rom, 1, one.pieces).size() == rom.size() && out.writes.empty(), "as it is: nothing written");
        std::vector<FramePiece> moved = one.pieces;
        moved[0].dx += 5;
        std::vector<u8> r = edited(rom, 1, moved);
        check(!r.empty() && lng(r, kMain + 4) == kOne && frame(r, 1).pieces[0].dx == -3 && r[kOne + 15] == 0x00 &&
                  frame(r, 1).pieces[1].tile_bits == 0x8000,
              "a piece moved: where it is, its other bits kept");
        std::vector<FramePiece> three = one.pieces;
        three.push_back(three[0]);
        r = edited(rom, 1, three);
        const u32 copy = r.empty() ? 0 : lng(r, kMain + 4);
        check(copy >= kFree && frame(r, 1).pieces.size() == 3 && frame(r, 1).record == copy, "longer: a copy in free space");
        std::vector<FramePiece> four = three;
        four.push_back(three[0]);
        const std::vector<u8> r4 = edited(r, 1, four);
        check(!r4.empty() && frame(r4, 1).pieces.size() == 4 && lng(r4, kMain + 4) >= kFree, "longer again");
        check(!r4.empty() && (lng(r4, kMain + 4) == copy || (r4[copy] == 0xff && r4[copy + 23] == 0xff)),
              "its last copy given back, or grown where it was");
        r = edited(rom, 5, {one.pieces[0]});
        check(!r.empty() && lng(r, kMain + 20) >= kFree && frame(r, 5).pieces.size() == 1 && frame(r, 6).pieces.empty() &&
                  frame(r, 0x1005).pieces.empty(),
              "an empty frame given a piece: its own copy, the others still empty");
        r = edited(rom, 1, {});
        check(!r.empty() && lng(r, kMain + 4) == kOne && frame(r, 1).pieces.empty(), "cleared, where it is");
        FramePiece wide = one.pieces[0];
        wide.w = 9;
        check(edited(rom, 1, {wide}).empty() && !error.empty(), "9 tiles wide: refused");
        check(edited(rom, 0x900, {one.pieces[0]}).empty(), "no frame 900");
        check(edited(rom, 1, std::vector<FramePiece>(65, one.pieces[0])).empty(), "65 pieces: refused");

        // Native mode: sprite tiles 2000 to 3fff, in the word whole.
        FramePiece more = one.pieces[0];
        more.tile = 0x2100;
        check(edited(rom, 1, {more}).empty() && !error.empty(), "tile 2100 on the PCB's 8192: refused");
        std::vector<u8> n = rom;
        out = {};
        if (bloodbro::edit_frame(rom, 1, {more, one.pieces[1]}, kFree, 0x4000, out, error))
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), n.begin() + w.address);
        const auto native_frame = [&](const std::vector<u8> &r, u32 f) {
            for (const SpriteFrame &x : bloodbro::sprite_frames(r, 0x4000))
                if (x.number == f) return x;
            return SpriteFrame{};
        };
        const SpriteFrame nf = native_frame(n, 1);
        check(nf.pieces.size() == 2 && nf.pieces[0].tile == 0x2100 && nf.pieces[0].tile_bits == 0 &&
                  nf.pieces[1].tile == 0x200 && nf.pieces[1].tile_bits == 0x8000 && frame(n, 1).pieces[0].tile == 0x100,
              "with 16384 tiles: tile 2100 kept; a high bit past them still masked; the PCB's sees tile 100");
        check(bloodbro::sprite_code(0x2100, 0x4000) == 0x2100 && bloodbro::sprite_code(0xc100, 0x4000) == 0x100 &&
                  bloodbro::sprite_code(0x2100, 0x2000) == 0x100,
              "a sprite's code: the word below the tiles, else its low 13 bits");
        check(bloodbro::sprite_bank(0x6100, 0x4000) == 1 && bloodbro::sprite_tile(0x6100, 0x4000) == 0x2100 &&
                  bloodbro::sprite_bank(0x8100, 0x4000) == 2 && bloodbro::sprite_tile(0x8100, 0x4000) == 0x100 &&
                  bloodbro::sprite_bank(0xc100, 0x4000) == 0 && bloodbro::sprite_tile(0xc100, 0x4000) == 0x100 &&
                  bloodbro::sprite_bank(0x6100, 0x2000) == 0 && bloodbro::sprite_tile(0x6100, 0x2000) == 0x100,
              "native mode's palette banks: top bits 01 and 10, not 11, and none on the PCB");
    }

    std::printf("bloodbro: players 3 to 6's looks as the game has them\n");
    {
        // 3 a green cowboy, 4 a yellow Indian, 5 a magenta cowboy, 6 a cyan
        // Indian; a program with no six-player block has no players 3-6.
        const std::vector<u8> none(0x1000, 0);
        check(bloodbro::kTints.size() == 6 && bloodbro::kTints[2] == "Green" && bloodbro::kTints[5] == "Cyan" &&
                  bloodbro::six_look(3) == PlayerLook{0, 2} && bloodbro::six_look(4) == PlayerLook{1, 3} &&
                  bloodbro::six_look(5) == PlayerLook{0, 4} && bloodbro::six_look(6) == PlayerLook{1, 5} &&
                  bloodbro::six_looks(none).empty(),
              "players 3-6: green cowboy, yellow Indian, magenta cowboy, cyan Indian");
        // A colour of its own: each channel the pen's dimmest plus the
        // colour's share of how far its brightest is over it; the tints are
        // the shares 0 and 15.
        check(bloodbro::kCustom == static_cast<int>(bloodbro::kTints.size()) &&
                  bloodbro::custom_channels(0) == std::pair{2, 0} && bloodbro::custom_channels(1) == std::pair{0, 2},
              "Custom past the six tints; the cowboy's brightest blue and dimmest red, the Indian's the other way");
        check(custom_channel(14, 4, 15) == 14 && custom_channel(14, 4, 0) == 4 && custom_channel(14, 4, 8) == 9 &&
                  custom_channel(3, 5, 15) == 5,
              "a channel: from the dimmest (share 0) to the brightest (15), the dimmest if the brightest is under it");
        for (int t = 0; t < 6; ++t) {
            const std::array<int, 3> m = bloodbro::tint_channels(0, t);
            const u32 full = (m[0] == 2 ? 0xf00u : 0u) | (m[1] == 2 ? 0x0f0u : 0u) | (m[2] == 2 ? 0x00fu : 0u);
            bool same = true;
            for (int o = 0; o < 3; ++o) same &= custom_channel(14, 4, full >> (8 - 4 * o) & 15) == (m[o] == 2 ? 14u : 4u);
            check(t == 0 || same, "a tint is a colour of its own with each channel 0 or 15 (the cowboy's pens)");
        }
        check(bloodbro::nearest_tint(0xf80) == 3 && bloodbro::nearest_tint(0xe22) == 1 && bloodbro::nearest_tint(0x0f8) == 5 &&
                  bloodbro::nearest_tint(0x888) == -1 && bloodbro::nearest_tint(0x000) == -1 && bloodbro::nearest_tint(0xfff) == -1,
              "the HUD number: the nearest tint (orange yellow, red red, sea green cyan), grey for greys");
    }

    std::printf("bloodbro: free space in native mode\n");
    {
        std::vector<u8> rom(bloodbro::kNativeProgramEnd, 0);
        std::fill(rom.begin() + 0x7ff00, rom.end(), 0xff);  // the hole too: not ROM
        check(bloodbro::free_place(rom, 0x7ff00, 0x40) == 0x7ff10u, "what fits: in the PCB's ROM");
        check(bloodbro::free_place(rom, 0x7ff00, 0x200) == 0x100010u, "what doesn't: from 100000, past RAM and chips");
        check(!bloodbro::free_place(std::vector<u8>(rom.begin(), rom.begin() + 0x80000), 0x7ff00, 0x200),
              "the PCB's size: no room");
    }

    // Animation lists: the debug walk's next-list routine, three lists after
    // it (one empty between), and the debug viewer's colour table after them.
    std::printf("bloodbro: animations\n");
    {
        std::vector<u8> rom(0x1000, 0);
        put16(rom, 0x400, {0x2668, 0x0014, 0x4a5b, 0x6702, 0x6afa, 0x4a53, 0x67f6, 0x214b, 0x0014, 0x4e75, 0x0000});
        put16(rom, 0x416, {0x0010, 0x0011, 0xfffa});           // loops to its first
        put16(rom, 0x41c, {0x0012, 0x0013, 0x0014, 0x0000});   // stops
        put16(rom, 0x424, {0x0000});                           // empty: the walk passes it
        put16(rom, 0x426, {0x1001, 0xffec});                   // goes on in the first
        put16(rom, 0x42a, {0x0003, 0x0005, 0x0007});           // their colours
        put16(rom, 0x500, {0x3028, 0x004c, 0xe348, 0x43f9, 0x0000, 0x042a, 0x3231, 0x0000});
        const std::vector<AnimationList> a = bloodbro::animations(rom);
        check(a.size() == 3, "three lists");
        if (a.size() == 3) {
            check(a[0].address == 0x416 && a[0].frames == std::vector<u32>{0x10, 0x11} && a[0].loop == 0 && a[0].colour == 3,
                  "the first loops back to its first frame");
            check(a[1].frames == std::vector<u32>{0x12, 0x13, 0x14} && a[1].loop == -1 && a[1].colour == 5, "the second stops");
            check(a[2].frames == std::vector<u32>{0x1001} && a[2].loop == -2 && a[2].loop_to == 0x416 && a[2].colour == 7,
                  "the third goes on in the first");
        }
        ScriptWrites out;
        std::string error;
        const auto edited = [&](int i, const std::vector<u32> &frames, int loop) {
            std::vector<u8> r = rom;
            out = {};
            if (!bloodbro::edit_animation(rom, i, frames, loop, out, error)) return std::vector<u8>{};
            for (const ScriptWrites::Write &w : out.writes) std::copy(w.bytes.begin(), w.bytes.end(), r.begin() + w.address);
            return r;
        };
        std::vector<u8> r = edited(1, {0x12, 0x15, 0x14}, -1);
        check(!r.empty() && r[0x41f] == 0x15 && bloodbro::animations(r)[1].frames[1] == 0x15, "a frame changed");
        r = edited(1, {0x12, 0x13}, 1);
        const std::vector<AnimationList> b = r.empty() ? std::vector<AnimationList>{} : bloodbro::animations(r);
        check(b.size() == 3 && b[1].frames == std::vector<u32>{0x12, 0x13} && b[1].loop == 1 && b[2].address == 0x426 &&
                  b[2].colour == 7,
              "shorter, looping on its last: the lists after it as they were");
        check(edited(2, {0x1001}, -2).size() == rom.size() && out.writes.empty(), "as it was: nothing written");
        r = edited(0, {0x10, 0x11}, -1);
        check(!r.empty() && bloodbro::animations(r)[0].loop == -1, "a loop made to stop");
        check(edited(0, {0x10, 0x11, 0x12}, 0).empty() && !error.empty(), "longer: refused");
        check(edited(0, {0x950}, -1).empty() && edited(0, {0}, -1).empty(), "not a frame: refused");
        check(edited(0, {0x10}, 1).empty() && edited(1, {0x12}, -2).empty(), "a loop to no frame of it: refused");
        put16(rom, 0x600, {0x0000, 0x0420});
        check(edited(1, {0x12}, -1).empty() && error.find("00600") != std::string::npos,
              "shorter, past where a long points into it: refused");
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
