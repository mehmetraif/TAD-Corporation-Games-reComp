// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the Exzisus board on a synthetic "ROM set" of hand-assembled Z80
// programs (no game data): the three game CPUs' vblank interrupts and shared
// RAM, CPU A's ROM banking and its reset of CPU C, the PC060HA round trip with
// the sound CPU (its reset by CPU B, the NMI, the reply), sprites and tilemap
// columns on both TC0010VCUs, the PROM palette, inputs and the YM2151.
#include <cstdio>
#include <cstring>
#include <vector>

#include "boards/exzisus/exzisus.h"
#include "synthetic.h"

using namespace tad;
using namespace synthetic;

namespace {

// Z80 helpers.
void ld_a_store(std::vector<u8> &c, u8 value, u16 addr) {  // ld a,value; ld (addr),a
    c.insert(c.end(), {0x3e, value, 0x32, static_cast<u8>(addr), static_cast<u8>(addr >> 8)});
}
// A 16x16 sprite's four tile entries (all tile 1) at the VCU's RAM offset 0x600 + num * 8.
void sprite_tiles(std::vector<u8> &c, u16 vcu, u8 num) {
    for (int i = 0; i < 4; ++i) {
        const u16 at = static_cast<u16>(vcu + 0x600 + num * 8 + i * 2);
        ld_a_store(c, 0x01, at);
        ld_a_store(c, 0x00, static_cast<u16>(at + 1));
    }
}
void object(std::vector<u8> &c, u16 at, u8 y, u8 num, u8 x, u8 attr) {
    ld_a_store(c, y, at);
    ld_a_store(c, num, static_cast<u16>(at + 1));
    ld_a_store(c, x, static_cast<u16>(at + 2));
    ld_a_store(c, attr, static_cast<u16>(at + 3));  // last: an all-zero object is skipped
}
void put(std::vector<u8> &rom, u32 at, const std::vector<u8> &code) { std::copy(code.begin(), code.end(), rom.begin() + at); }

// The vblank handler at 38h: counts interrupts at `counter`.
void irq_handler(std::vector<u8> &rom, u16 counter) {
    put(rom, 0x38, {0xf5, 0x3a, static_cast<u8>(counter), static_cast<u8>(counter >> 8),  // push af; ld a,(counter)
                    0x3c, 0x32, static_cast<u8>(counter), static_cast<u8>(counter >> 8),  // inc a; ld (counter),a
                    0xf1, 0xfb, 0xed, 0x4d});                                           // pop af; ei; reti
}

// CPU A: resets CPU C, builds a sprite on VCU 1 from an object in ROM bank 5,
// then tells B (f800 RAM) and C (e000 RAM) to go on.
std::vector<u8> cpu_a_program() {
    std::vector<u8> rom(0x40000, 0x00);
    std::vector<u8> c = {0xf3, 0x31, 0x00, 0xf0, 0xed, 0x56};  // di; ld sp,$f000; im 1
    ld_a_store(c, 0x00, 0xf404);                               // reset CPU C
    sprite_tiles(c, 0xc000, 3);
    ld_a_store(c, 0x05, 0xf400);                                    // ROM bank 5
    c.insert(c.end(), {0x21, 0x00, 0x80, 0x11, 0x00, 0xc0,          // ld hl,$8000; ld de,$c000
                       0x01, 0x04, 0x00, 0xed, 0xb0});              // ld bc,4; ldir
    ld_a_store(c, 0x99, 0xf900);                                    // to B
    ld_a_store(c, 0x77, 0xe010);                                    // to C
    c.insert(c.end(), {0xfb, 0x18, 0xfe});                          // ei; jr $
    put(rom, 0x100, c);
    put(rom, 0x000, {0xc3, 0x00, 0x01});
    irq_handler(rom, 0xe100);
    // Bank 5: sprite 3 at (160, 100), VCU 1 colour 1. Bank 0 would copy code.
    put(rom, 0x14000, {140, 0x03, 160, 0x01});
    return rom;
}

// CPU B: after two vblanks resets the sound CPU through the CIU, waits for A,
// sends command 0x40 and, when the reply is 0x42 (the command plus the sound
// CPU's boot count), shows a sprite on VCU 0; a second sprite while coin 1 is
// held.
std::vector<u8> cpu_b_program() {
    std::vector<u8> rom(0x40000, 0x00);
    std::vector<u8> c = {0xf3, 0x31, 0x00, 0xf0, 0xed, 0x56, 0xfb};  // di; ld sp,$f000; im 1; ei
    sprite_tiles(c, 0xc000, 1);
    sprite_tiles(c, 0xc000, 2);
    // wait for two vblanks
    c.insert(c.end(), {0x3a, 0x00, 0xe1, 0xfe, 0x02, 0x38, 0xf9});  // ld a,($e100); cp 2; jr c,-7
    ld_a_store(c, 0x04, 0xf000);                                    // mode 4: the sound CPU's reset
    ld_a_store(c, 0x01, 0xf001);
    c.insert(c.end(), {0x06, 0x00, 0x10, 0xfe});                    // ld b,0; djnz $
    ld_a_store(c, 0x00, 0xf001);
    c.insert(c.end(), {0x06, 0x00, 0x10, 0xfe});                    // let it boot
    c.insert(c.end(), {0x3a, 0x00, 0xf9, 0xfe, 0x99, 0x20, 0xf9});  // wait for A: ld a,($f900); cp $99; jr nz,-7
    ld_a_store(c, 0x00, 0xf000);                                    // mode 0
    ld_a_store(c, 0x00, 0xf001);                                    // command 0x40, low nibble first
    ld_a_store(c, 0x04, 0xf001);
    // wait: status (mode 4) until the slave filled ports 0-1
    const size_t wait = c.size();
    ld_a_store(c, 0x04, 0xf000);
    c.insert(c.end(), {0x3a, 0x01, 0xf0, 0xe6, 0x04});  // ld a,($f001); and 4
    c.insert(c.end(), {0x28, static_cast<u8>(-(static_cast<int>(c.size() - wait) + 2))});  // jr z,wait
    ld_a_store(c, 0x00, 0xf000);
    c.insert(c.end(), {0x3a, 0x01, 0xf0, 0x4f,               // ld a,($f001); ld c,a
                       0x3a, 0x01, 0xf0,                     // ld a,($f001)
                       0x87, 0x87, 0x87, 0x87, 0xb1,         // add a,a x4; or c
                       0xfe, 0x42, 0x20, 0xfe});             // cp $42; jr nz,$
    object(c, 0xc000, 140, 0x01, 100, 0x01);  // sprite 1 at (100, 100), VCU 0 colour 1
    // loop: sprite 2 while coin 1 (active high) is in
    const size_t loop = c.size();
    c.insert(c.end(), {0x3a, 0x02, 0xf4, 0xe6, 0x10});  // ld a,($f402); and $10
    c.insert(c.end(), {0x28, 0x00});                    // jr z,off
    const size_t jr_off = c.size() - 1;
    object(c, 0xc004, 140, 0x02, 40, 0x02);  // sprite 2 at (40, 100), colour 2
    c.insert(c.end(), {0x18, static_cast<u8>(-(static_cast<int>(c.size() - loop) + 2))});  // jr loop
    c[jr_off] = static_cast<u8>(c.size() - jr_off - 1);
    // off: clear the object
    for (u16 i = 0; i < 4; ++i) ld_a_store(c, 0x00, static_cast<u16>(0xc004 + i));
    c.insert(c.end(), {0x18, static_cast<u8>(-(static_cast<int>(c.size() - loop) + 2))});  // jr loop
    put(rom, 0x100, c);
    put(rom, 0x000, {0xc3, 0x00, 0x01});
    irq_handler(rom, 0xe100);
    return rom;
}

// CPU C: once A has written $77 to their shared RAM, fills VCU 1's tilemap
// RAM and shows two 16-pixel columns of it, the second placed by the first.
std::vector<u8> cpu_c_program() {
    std::vector<u8> rom(0x10000, 0x00);
    std::vector<u8> c = {0xf3, 0x31, 0x00, 0xc0, 0xed, 0x56, 0xfb};  // di; ld sp,$c000; im 1; ei
    c.insert(c.end(), {0x3a, 0x10, 0xa0, 0xfe, 0x77, 0x20, 0xf9});   // ld a,($a010); cp $77; jr nz,-7
    c.insert(c.end(), {0x21, 0x00, 0x8a, 0x06, 0x40,                 // ld hl,$8a00; ld b,64
                       0x36, 0x02, 0x23, 0x36, 0x00, 0x23,           // ld (hl),2; inc hl; ld (hl),0; inc hl
                       0x10, 0xf8});                                 // djnz
    object(c, 0x8004, 0, 0x80, 200, 0x00);  // column 0 at x 200, colour 0
    object(c, 0x8008, 0, 0xc0, 0, 0x00);    // the next column, 16 pixels right
    c.insert(c.end(), {0x18, 0xfe});
    put(rom, 0x100, c);
    put(rom, 0x000, {0xc3, 0x00, 0x01});
    irq_handler(rom, 0xb100);
    return rom;
}

// The sound CPU: counts its boots, plays a YM2151 tone, enables the CIU's NMI
// and answers each command with the command plus the boot count.
std::vector<u8> sound_program() {
    std::vector<u8> rom(0x10000, 0x00);
    std::vector<u8> c = {0xf3, 0x31, 0x00, 0x90, 0x21, 0x00, 0x80, 0x34};  // di; ld sp,$9000; ld hl,$8000; inc (hl)
    auto ym = [&](u8 reg, u8 val) {
        ld_a_store(c, reg, 0x9000);
        ld_a_store(c, val, 0x9001);
    };
    ym(0x20, 0xc7);  // channel 0: both outputs, algorithm 7
    ym(0x28, 0x4a);  // key code
    for (int slot = 0; slot < 4; ++slot) {
        ym(static_cast<u8>(0x40 + slot * 8), 0x01);
        ym(static_cast<u8>(0x60 + slot * 8), 0x10);
        ym(static_cast<u8>(0x80 + slot * 8), 0x1f);
        ym(static_cast<u8>(0xa0 + slot * 8), 0x00);
        ym(static_cast<u8>(0xc0 + slot * 8), 0x00);
        ym(static_cast<u8>(0xe0 + slot * 8), 0x0f);
    }
    ym(0x08, 0x78);  // key on
    ld_a_store(c, 0x06, 0xa000);  // mode 6: NMI on
    ld_a_store(c, 0x00, 0xa001);
    c.insert(c.end(), {0x18, 0xfe});
    put(rom, 0x100, c);
    put(rom, 0x000, {0xc3, 0x00, 0x01});
    put(rom, 0x066, {
        0xf5, 0xc5,                    // push af; push bc
        0xaf, 0x32, 0x00, 0xa0,        // xor a; ld ($a000),a  mode 0
        0x3a, 0x01, 0xa0, 0x47,        // ld a,($a001); ld b,a
        0x3a, 0x01, 0xa0,              // ld a,($a001)
        0x87, 0x87, 0x87, 0x87, 0xb0,  // add a,a x4; or b
        0x47, 0x3a, 0x00, 0x80, 0x80,  // ld b,a; ld a,($8000); add a,b
        0x47, 0xaf, 0x32, 0x00, 0xa0,  // ld b,a; xor a; ld ($a000),a
        0x78, 0x32, 0x01, 0xa0,        // ld a,b; ld ($a001),a
        0x0f, 0x0f, 0x0f, 0x0f,        // rrca x4
        0x32, 0x01, 0xa0,              // ld ($a001),a
        0xc1, 0xf1, 0xed, 0x45,        // pop bc; pop af; retn
    });
    return rom;
}

// A tile of one pen everywhere, in the layout the board decodes (before the
// ROMs' inversion).
void solid_tile(std::vector<u8> &gfx, u32 code, u8 pen) {
    const u32 half = static_cast<u32>(gfx.size() / 2);
    const u8 lo = static_cast<u8>(((pen & 2) ? 0xf0 : 0) | ((pen & 1) ? 0x0f : 0));
    const u8 hi = static_cast<u8>(((pen & 8) ? 0xf0 : 0) | ((pen & 4) ? 0x0f : 0));
    for (u32 i = 0; i < 16; ++i) {
        gfx[code * 16 + i] = lo;
        gfx[half + code * 16 + i] = hi;
    }
}

romset::LoadedSet synthetic_set() {
    romset::LoadedSet set;
    set.def = &exzisus::kSetExzisus;
    set.regions["cpua"] = cpu_a_program();
    set.regions["cpub"] = cpu_b_program();
    set.regions["cpuc"] = cpu_c_program();
    set.regions["audiocpu"] = sound_program();
    // Pen 15 (transparent) everywhere but tiles 1 (pen 1) and 2 (pen 2).
    for (const char *r : {"bg0", "bg1"}) {
        std::vector<u8> gfx(0x80000, 0xff);
        solid_tile(gfx, 1, 1);
        solid_tile(gfx, 2, 2);
        for (u8 &b : gfx) b = static_cast<u8>(~b);  // the ROMs hold it inverted
        set.regions[r] = gfx;
    }
    // R, G, B PROMs at 0x000, 0x400, 0x800; entries 0-511 only.
    std::vector<u8> proms(0xc00, 0x00);
    auto colour = [&](u32 entry, u8 r, u8 g, u8 b) {
        proms[entry] = r;
        proms[0x400 + entry] = g;
        proms[0x800 + entry] = b;
    };
    colour(0 * 256 + 1 * 16 + 1, 15, 0, 0);   // VCU 0 colour 1 pen 1: red
    colour(0 * 256 + 2 * 16 + 1, 0, 15, 0);   // VCU 0 colour 2 pen 1: green
    colour(1 * 256 + 1 * 16 + 1, 0, 0, 15);   // VCU 1 colour 1 pen 1: blue
    colour(1 * 256 + 0 * 16 + 2, 15, 15, 15); // VCU 1 colour 0 pen 2: white
    set.regions["proms"] = proms;
    return set;
}

// Screen line y (0-223) of the 256x224 picture, which starts at line 16.
u32 pixel(const Game &game, int x, int y) { return game.frame()[y * 256 + x] & 0xffffff; }

void board_test() {
    romset::LoadedSet set = synthetic_set();
    std::string error;
    auto game = exzisus::create(set, error);
    check(game != nullptr, "board created");
    if (!game) return;
    const VideoInfo v = game->video();
    check(v.width == 256 && v.height == 224, "picture is 256x224");

    Inputs in;
    game->run_frame(in);
    check(pixel(*game, 0, 0) == 0x000000, "pen 1023 (outside the PROMs) is black");
    for (int f = 0; f < 10; ++f) game->run_frame(in);
    std::printf("      (105,90) %06x (165,90) %06x (205,10) %06x (225,200) %06x (235,100) %06x\n",
                pixel(*game, 105, 90), pixel(*game, 165, 90), pixel(*game, 205, 10), pixel(*game, 225, 200),
                pixel(*game, 235, 100));
    check(pixel(*game, 105, 90) == 0xff0000 && pixel(*game, 115, 99) == 0xff0000,
          "the sound CPU, reset by CPU B, answered through the CIU: VCU 0 sprite red at (100,100)");
    check(pixel(*game, 116, 90) == 0x000000 && pixel(*game, 105, 83) == 0x000000, "the sprite is 16x16");
    check(pixel(*game, 165, 90) == 0x0000ff, "CPU A's sprite from ROM bank 5 blue at (160,100) on VCU 1");
    check(pixel(*game, 205, 0) == 0xffffff && pixel(*game, 205, 223) == 0xffffff,
          "CPU C's tilemap column white over the whole height at x 200");
    check(pixel(*game, 225, 100) == 0xffffff && pixel(*game, 232, 100) == 0x000000,
          "the next column 16 pixels right");
    check(pixel(*game, 45, 90) == 0x000000, "no coin: no second sprite");

    in.player[0] = kCoin;
    for (int f = 0; f < 2; ++f) game->run_frame(in);
    check(pixel(*game, 45, 90) == 0x00ff00, "coin 1 (active high) read by CPU B: green sprite at (40,100)");
    in.player[0] = 0;
    for (int f = 0; f < 2; ++f) game->run_frame(in);
    check(pixel(*game, 45, 90) == 0x000000, "and gone without it");

    const size_t n = game->audio().size();
    std::printf("      %zu samples a frame, rms %.0f\n", n, rms(game->audio()));
    check(n >= 1040 && n <= 1044, "about 62500 / 60 samples a frame");
    check(rms(game->audio()) > 300, "YM2151 tone is playing");

    game->reset();
    for (int f = 0; f < 11; ++f) game->run_frame(in);
    check(pixel(*game, 105, 90) == 0xff0000, "the same after a reset");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc == 3 && std::strcmp(argv[1], "--write-set") == 0) {
        const bool ok = write_set(synthetic_set(), argv[2]);
        std::printf("%s %s\n", ok ? "wrote" : "couldn't write", argv[2]);
        return ok ? 0 : 1;
    }
    board_test();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
