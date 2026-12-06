// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the Toki board on a synthetic "ROM set" of hand-assembled test
// programs (no game data): the 68000's boot and vblank interrupt, the sound
// link round trip through the SEI80BU-encrypted Z80 ROM with a bank switch,
// the tile layers, scrolling, buffered sprites, and the YM3812 and MSM6295.
#include <cstdio>
#include <cstring>
#include <vector>

#include "boards/toki/toki.h"
#include "sound/okim6295.h"
#include "synthetic.h"

using namespace tad;
using namespace synthetic;

namespace {

std::vector<u8> main_program() {
    std::vector<u8> rom(0x60000, 0xff);
    put16(rom, 0x000, {0x0006, 0xd000, 0x0000, 0x0400});  // SSP 0x6d000, PC 0x400
    put16(rom, 0x064, {0x0000, 0x0600});                    // level 1 autovector
    put16(rom, 0x400, {
        0x46fc, 0x2000,                          // move.w #$2000,sr
        0x33fc, 0x000f, 0x0006, 0xe400,          // palette[512] (background colour 0) = red
        0x33fc, 0x00ff, 0x0006, 0xe420,          // palette[528] (background colour 1) = yellow
        0x33fc, 0x0f00, 0x0006, 0xe220,          // palette[272] (text colour 1) = blue
        0x33fc, 0x00f0, 0x0006, 0xe040,          // palette[32] (sprite colour 2) = green
        0x33fc, 0x8100, 0x000a, 0x0050,          // layer control: not flipped, background at the back
        0x33fc, 0x1000, 0x0006, 0xe884,          // background tile (2,2): colour 1
        0x33fc, 0x1001, 0x0006, 0xf908,          // text tile (4,4) = char 1, colour 1
        0x33fc, 0x0000, 0x0006, 0xd800,          // sprite 0: no offsets
        0x33fc, 0x2001, 0x0006, 0xd802,          //           colour 2, tile 1
        0x33fc, 0x0032, 0x0006, 0xd804,          //           x 50
        0x33fc, 0x0064, 0x0006, 0xd806,          //           y 100
        0x33fc, 0x0042, 0x0008, 0x0000,          // sound command $42
        0x33fc, 0x0000, 0x0008, 0x0008,          // sound IRQ
        // loop: wait for the Z80's reply, $42 + 1 + the marker of ROM bank 1
        0x3039, 0x0008, 0x0004,                  // move.w ($80004).l,d0
        0x0c40, 0x0044,                          // cmpi.w #$44,d0
        0x66f4,                                  // bne.s loop
        // wait: until 10 vblank interrupts have been counted
        0x0c79, 0x000a, 0x0006, 0x0000,          // cmpi.w #10,($60000).l
        0x65f6,                                  // bcs.s wait
        0x33fc, 0x0fff, 0x0006, 0xe400,          // palette[512] = white
        0x33fc, 0x0008, 0x000a, 0x000c,          // background X scroll 16
        0x60fe,                                  // bra.s *
    });
    put16(rom, 0x600, {
        0x5279, 0x0006, 0x0000,                  // addq.w #1,($60000).l
        0x4e73,                                  // rte
    });
    return rom;
}

std::vector<u8> sound_program() {
    std::vector<u8> rom(0x20000, 0xff);
    encrypted_jp(rom, 0x0000, 0x8000);  // reset
    encrypted_jp(rom, 0x0010, 0x8500);  // RST 10h: YM3812 timer
    encrypted_jp(rom, 0x0018, 0x8400);  // RST 18h: command from the main CPU

    // 8000-ffff is banked; both banks hold the same code, so the switch to
    // bank 1 below carries on where it was. Only the marker at 8300 differs.
    std::vector<u8> bank(0x8000, 0xff);
    std::vector<u8> code = {0x31, 0x00, 0x28, 0xed, 0x46};  // ld sp,$2800; im 0
    auto ym = [&](u8 reg, u8 val) {
        code.insert(code.end(), {0x3e, reg, 0x32, 0x08, 0x40, 0x3e, val, 0x32, 0x09, 0x40});
    };
    ym(0x20, 0x21);  // operator 1 (modulator): sustained, multiple 1
    ym(0x23, 0x21);  // operator 2 (carrier)
    ym(0x40, 0x3f);  // modulator silent
    ym(0x43, 0x00);  // carrier at full level
    ym(0x60, 0xf0);  // attack 15, decay 0
    ym(0x63, 0xf0);
    ym(0x80, 0x00);
    ym(0x83, 0x00);
    ym(0xc0, 0x01);  // additive
    ym(0xa0, 0x41);  // frequency number
    ym(0xb0, 0x32);  // key on, block 4
    // MSM6295: play sample 1 on voice 1 at full volume.
    code.insert(code.end(), {0x3e, 0x81, 0x32, 0x00, 0x60, 0x3e, 0x10, 0x32, 0x00, 0x60});
    code.insert(code.end(), {0x3e, 0x01, 0x32, 0x07, 0x40});  // ld a,1; ld ($4007),a: ROM bank 1
    code.insert(code.end(), {0xfb, 0x18, 0xfe});              // ei; jr $
    std::copy(code.begin(), code.end(), bank.begin());
    const u8 rst18[] = {
        0xf5, 0xc5,        // push af; push bc
        0x3a, 0x10, 0x40,  // ld a,($4010)  command
        0x47,              // ld b,a
        0x3a, 0x00, 0x83,  // ld a,($8300)  the bank's marker
        0x80, 0x3c,        // add a,b; inc a
        0x32, 0x18, 0x40,  // ld ($4018),a  reply
        0x32, 0x03, 0x40,  // ld ($4003),a  RST 18h end of interrupt
        0xc1, 0xf1,        // pop bc; pop af
        0xfb, 0xc9,        // ei; ret
    };
    std::copy(std::begin(rst18), std::end(rst18), bank.begin() + 0x400);
    const u8 rst10[] = {0xf5, 0x32, 0x02, 0x40, 0xf1, 0xfb, 0xc9};
    std::copy(std::begin(rst10), std::end(rst10), bank.begin() + 0x500);
    for (int b = 0; b < 2; ++b) {
        bank[0x300] = static_cast<u8>(b);
        std::copy(bank.begin(), bank.end(), rom.begin() + 0x10000 + b * 0x8000);
    }
    return rom;
}

// MSM6295 sample 1: 0x400-0xbff (4096 nibbles).
std::vector<u8> oki_rom() {
    std::vector<u8> rom(0x40000, 0x00);
    put8(rom, 8, {0x00, 0x04, 0x00, 0x00, 0x0b, 0xff});
    for (u32 i = 0x400; i < 0xc00; ++i) rom[i] = static_cast<u8>(i & 1 ? 0x17 : 0x9b);
    return rom;
}

romset::LoadedSet synthetic_set() {
    romset::LoadedSet set;
    set.def = &toki::kSetToki;
    set.regions["maincpu"] = main_program();
    set.regions["audiocpu"] = sound_program();
    // Char 0, sprite 0 and foreground tile 0 transparent (pen 15); everything
    // else pen 0. The characters' planes 0-1 are in the region's upper half.
    std::vector<u8> chars(0x20000, 0x00), sprites(0x100000, 0x00), fg(0x80000, 0x00);
    std::fill(chars.begin(), chars.begin() + 16, 0xff);
    std::fill(chars.begin() + 0x10000, chars.begin() + 0x10010, 0xff);
    std::fill(sprites.begin(), sprites.begin() + 128, 0xff);
    std::fill(fg.begin(), fg.begin() + 128, 0xff);
    set.regions["chars"] = chars;
    set.regions["sprites"] = sprites;
    set.regions["bgtiles"] = std::vector<u8>(0x80000, 0x00);
    set.regions["fgtiles"] = fg;
    set.regions["oki"] = oki_rom();
    set.regions["proms"] = std::vector<u8>(0x200, 0x00);
    return set;
}

u32 pixel(const Game &game, int x, int y) { return game.frame()[y * 256 + x] & 0xffffff; }

void board_test() {
    romset::LoadedSet set = synthetic_set();
    std::string error;
    auto game = toki::create(set, error);
    check(game != nullptr, "board created");
    if (!game) return;
    const VideoInfo v = game->video();
    check(v.width == 256 && v.height == 224, "picture is 256x224");
    check(v.refresh_hz > 59.6 && v.refresh_hz < 59.7, "refresh 59.63 Hz");

    Inputs in;
    for (int f = 0; f < 6; ++f) game->run_frame(in);
    check(pixel(*game, 0, 0) == 0xff0000, "before 10 vblanks: background red (palette, background layer)");
    check(pixel(*game, 40, 20) == 0xffff00, "background tile (2,2) yellow, not scrolled");
    for (int f = 0; f < 10; ++f) game->run_frame(in);
    std::printf("      pixel (0,0) %06x, (35,18) %06x, (55,90) %06x, (20,20) %06x\n", pixel(*game, 0, 0),
                pixel(*game, 35, 18), pixel(*game, 55, 90), pixel(*game, 20, 20));
    check(pixel(*game, 0, 0) == 0xffffff, "after the Z80's reply from ROM bank 1 and 10 vblank IRQs: background white");
    check(pixel(*game, 35, 18) == 0x0000ff, "text tile (4,4) blue, over the background");
    check(pixel(*game, 55, 90) == 0x00ff00, "buffered sprite at (50,100) green");
    check(pixel(*game, 70, 90) == 0xffffff, "beside the sprite: background");
    check(pixel(*game, 20, 20) == 0xffff00 && pixel(*game, 40, 20) == 0xffffff,
          "background scrolled 16 pixels left");

    const size_t n = game->audio().size();
    std::printf("      %zu samples a frame, rms %.0f\n", n, rms(game->audio()));
    check(n >= 830 && n <= 838, "about 49716 / 59.63 samples a frame");
    check(rms(game->audio()) > 300, "YM3812 tone and MSM6295 sample are playing");
}

void oki_test() {
    std::vector<u8> rom = oki_rom();
    sound::OkiM6295 oki(1'000'000, true);
    oki.set_rom(rom);
    oki.reset();
    oki.write(0x81);
    oki.write(0x20);  // voice 2, full volume
    check((oki.read() & 0x0f) == 0x02, "MSM6295 voice 2 playing");
    int nonzero = 0;
    for (int i = 0; i < 4096; ++i) nonzero += oki.generate() != 0;
    check(nonzero > 2000, "MSM6295 plays the sample");
    check((oki.read() & 0x0f) == 0, "MSM6295 voice stops at the sample's end");
    oki.write(0x81);
    oki.write(0x18);  // voice 1, -24 dB
    oki.generate();
    oki.write(0x08);  // stop voice 1
    check((oki.read() & 0x0f) == 0 && oki.generate() == 0, "MSM6295 stop command");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc == 3 && std::strcmp(argv[1], "--write-set") == 0) {
        const bool ok = write_set(synthetic_set(), argv[2]);
        std::printf("%s %s\n", ok ? "wrote" : "couldn't write", argv[2]);
        return ok ? 0 : 1;
    }
    board_test();
    oki_test();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
