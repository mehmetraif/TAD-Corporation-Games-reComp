// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the Cabal board on a synthetic "ROM set" of hand-assembled test
// programs (no game data): checks the 68000's boot and vblank interrupt, the
// sound link round trip through the SEI80BU-encrypted Z80 ROM and its IM 0
// RST 18h interrupt, the three video layers, and the YM2151 and ADPCM sound.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include "boards/cabal/cabal.h"
#include "machine/seibu/sei80bu.h"
#include "machine/seibu/seibu_sound.h"

using namespace tad;

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

// The byte the SEI80BU turns into `plain` at `address`, for M1 fetches or data reads.
u8 encrypt(u16 address, u8 plain, bool opcode) {
    for (int e = 0; e < 256; ++e) {
        const u8 d = opcode ? seibu::sei80bu_opcode(address, static_cast<u8>(e)) : seibu::sei80bu_data(address, static_cast<u8>(e));
        if (d == plain) return static_cast<u8>(e);
    }
    std::printf("FAIL: no encryption of %02x at %04x\n", plain, address);
    ++failures;
    return 0;
}

// JP nn in the encrypted part of the sound ROM.
void encrypted_jp(std::vector<u8> &rom, u16 at, u16 target) {
    rom[at] = encrypt(at, 0xc3, true);
    rom[at + 1] = encrypt(static_cast<u16>(at + 1), static_cast<u8>(target), false);
    rom[at + 2] = encrypt(static_cast<u16>(at + 2), static_cast<u8>(target >> 8), false);
}

void put16(std::vector<u8> &rom, u32 at, std::initializer_list<u16> words) {
    for (u16 w : words) {
        rom[at++] = static_cast<u8>(w >> 8);
        rom[at++] = static_cast<u8>(w);
    }
}

std::vector<u8> main_program() {
    std::vector<u8> rom(0x50000, 0xff);
    put16(rom, 0x000, {0x0005, 0x0000, 0x0000, 0x0400});  // SSP 0x50000, PC 0x400
    put16(rom, 0x064, {0x0000, 0x0600});                    // level 1 autovector
    put16(rom, 0x400, {
        0x46fc, 0x2000,                          // move.w #$2000,sr
        0x33fc, 0x000f, 0x000e, 0x0400,          // palette[512] (background) = red
        0x33fc, 0x0f00, 0x000e, 0x0008,          // palette[4] (text colour 1) = blue
        0x33fc, 0x00f0, 0x000e, 0x0240,          // palette[288] (sprite colour 2) = green
        0x33fc, 0x0401, 0x0006, 0x0108,          // text tile (4,4) = char 1, colour 1
        0x33fc, 0x0164, 0x0004, 0x3800,          // sprite 0: enabled, y 100
        0x33fc, 0x0001, 0x0004, 0x3802,          //           tile 1
        0x33fc, 0x1032, 0x0004, 0x3804,          //           colour 2, x 50
        0x33fc, 0x0042, 0x000e, 0x8000,          // sound command $42
        0x33fc, 0x0000, 0x000e, 0x8008,          // sound IRQ
        // 0x44c loop: wait for the Z80's reply $43
        0x3039, 0x000e, 0x8004,                  // move.w ($e8004).l,d0
        0x0c40, 0x0043,                          // cmpi.w #$43,d0
        0x66f4,                                  // bne.s loop
        // 0x458 wait: until 10 vblank interrupts have been counted
        0x0c79, 0x000a, 0x0004, 0x0000,          // cmpi.w #10,($40000).l
        0x65f6,                                  // bcs.s wait
        0x33fc, 0x0fff, 0x000e, 0x0400,          // palette[512] = white
        0x60fe,                                  // bra.s *
    });
    put16(rom, 0x600, {
        0x5279, 0x0004, 0x0000,                  // addq.w #1,($40000).l
        0x4e73,                                  // rte
    });
    return rom;
}

std::vector<u8> sound_program() {
    std::vector<u8> rom(0x10000, 0xff);
    encrypted_jp(rom, 0x0000, 0x8000);  // reset
    encrypted_jp(rom, 0x0010, 0x8500);  // RST 10h: YM2151 timer
    encrypted_jp(rom, 0x0018, 0x8400);  // RST 18h: command from the main CPU
    std::vector<u8> code = {0x31, 0x00, 0x28, 0xed, 0x46};  // ld sp,$2800; im 0
    auto ym = [&](u8 reg, u8 val) {
        code.insert(code.end(), {0x3e, reg, 0x32, 0x08, 0x40, 0x3e, val, 0x32, 0x09, 0x40});
    };
    ym(0x20, 0xc7);  // channel 0: both outputs, algorithm 7
    ym(0x28, 0x4a);  // key code
    for (u8 slot = 0; slot < 4; ++slot) {
        ym(static_cast<u8>(0x40 + slot * 8), 0x01);  // multiple 1
        ym(static_cast<u8>(0x60 + slot * 8), 0x10);  // total level
        ym(static_cast<u8>(0x80 + slot * 8), 0x1f);  // attack rate
        ym(static_cast<u8>(0xa0 + slot * 8), 0x00);
        ym(static_cast<u8>(0xc0 + slot * 8), 0x00);
        ym(static_cast<u8>(0xe0 + slot * 8), 0x0f);
    }
    ym(0x08, 0x78);  // key on, channel 0
    code.insert(code.end(), {0xfb, 0x18, 0xfe});  // ei; jr $
    std::copy(code.begin(), code.end(), rom.begin() + 0x8000);
    const u8 rst18[] = {
        0xf5,              // push af
        0x3a, 0x10, 0x40,  // ld a,($4010)  command
        0x3c,              // inc a
        0x32, 0x18, 0x40,  // ld ($4018),a  reply
        0x32, 0x03, 0x40,  // ld ($4003),a  RST 18h end of interrupt
        0xf1, 0xfb, 0xc9,  // pop af; ei; ret
    };
    std::copy(std::begin(rst18), std::end(rst18), rom.begin() + 0x8400);
    const u8 rst10[] = {0xf5, 0x32, 0x02, 0x40, 0xf1, 0xfb, 0xc9};
    std::copy(std::begin(rst10), std::end(rst10), rom.begin() + 0x8500);
    return rom;
}

double rms(const std::vector<s16> &v) {
    double sum = 0;
    for (s16 s : v) sum += static_cast<double>(s) * s;
    return v.empty() ? 0 : std::sqrt(sum / v.size());
}

romset::LoadedSet synthetic_set() {
    romset::LoadedSet set;
    set.def = &cabal::kSetCabal;
    set.regions["maincpu"] = main_program();
    set.regions["audiocpu"] = sound_program();
    // Char 0 and sprite 0 all transparent (pens 3 and 15); char 1, sprite 1
    // and every background tile all pen 0.
    std::vector<u8> chars(0x4000, 0x00), sprites(0x80000, 0x00);
    std::fill(chars.begin(), chars.begin() + 16, 0xff);
    std::fill(sprites.begin(), sprites.begin() + 128, 0xff);
    set.regions["chars"] = chars;
    set.regions["tiles"] = std::vector<u8>(0x80000, 0x00);
    set.regions["sprites"] = sprites;
    set.regions["adpcm1"] = std::vector<u8>(0x10000, 0x00);
    set.regions["adpcm2"] = std::vector<u8>(0x10000, 0x00);
    set.regions["proms"] = std::vector<u8>(0x200, 0x00);
    return set;
}

// Writes the synthetic set as the files of the cabal set (with other CRCs
// than the real dumps), for running the programs on it.
bool write_set(const std::filesystem::path &dir) {
    const romset::LoadedSet set = synthetic_set();
    std::filesystem::create_directories(dir);
    for (const romset::Rom &rom : set.def->roms) {
        const std::span<const u8> region = set.region(rom.region);
        std::vector<u8> data(rom.size);
        for (u32 i = 0; i < rom.size; ++i)
            data[i] = region[rom.load == romset::Load::Interleave16 ? rom.offset + 2 * i : rom.offset + i];
        std::ofstream f(dir / rom.name, std::ios::binary);
        f.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!f) return false;
    }
    return true;
}

void board_test() {
    romset::LoadedSet set = synthetic_set();
    std::string error;
    auto game = cabal::create(set, error);
    check(game != nullptr, "board created");
    if (!game) return;
    const VideoInfo v = game->video();
    check(v.width == 256 && v.height == 224, "picture is 256x224");

    Inputs in;
    game->run_frame(in);
    const u32 *px = game->frame();
    for (int f = 0; f < 5; ++f) game->run_frame(in);
    check((px[0] & 0xffffff) == 0xff0000, "before 10 vblanks: background red (palette, background layer)");
    for (int f = 0; f < 10; ++f) game->run_frame(in);
    std::printf("      pixel (0,0) %06x, (35,18) %06x, (55,90) %06x\n", px[0] & 0xffffff, px[18 * 256 + 35] & 0xffffff,
                px[90 * 256 + 55] & 0xffffff);
    check((px[0] & 0xffffff) == 0xffffff, "after the Z80's reply and 10 vblank IRQs: background white");
    check((px[18 * 256 + 35] & 0xffffff) == 0x0000ff, "text tile (4,4) blue");
    check((px[90 * 256 + 55] & 0xffffff) == 0x00ff00, "sprite at (50,100) green");
    check((px[90 * 256 + 70] & 0xffffff) == 0xffffff, "beside the sprite: background");

    const size_t n = game->audio().size();
    std::printf("      %zu samples a frame, rms %.0f\n", n, rms(game->audio()));
    check(n >= 935 && n <= 942, "about 55930 / 59.6 samples a frame");
    check(rms(game->audio()) > 500, "YM2151 tone is playing");
}

void adpcm_test() {
    std::vector<u8> rom(0x1000);
    for (size_t i = 0; i < rom.size(); ++i) rom[i] = static_cast<u8>(i & 1 ? 0x17 : 0x9b);
    seibu::Adpcm::decrypt(rom);
    seibu::Adpcm adpcm;
    adpcm.set_rom(rom);
    adpcm.reset();
    adpcm.adr_write(0, 0x00);
    adpcm.adr_write(1, 0x08);  // 0x800 bytes: 4096 nibbles
    adpcm.ctl_write(0);
    adpcm.ctl_write(2);
    adpcm.ctl_write(1);
    int nonzero = 0;
    for (int i = 0; i < 4096; ++i) {
        adpcm.clock();
        nonzero += adpcm.output() != 0;
    }
    check(nonzero > 2000, "ADPCM plays a sample");
    for (int i = 0; i < 100; ++i) adpcm.clock();
    check(adpcm.output() == 0, "ADPCM is silent after the end address");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc == 3 && std::strcmp(argv[1], "--write-set") == 0) {
        const bool ok = write_set(argv[2]);
        std::printf("%s %s\n", ok ? "wrote" : "couldn't write", argv[2]);
        return ok ? 0 : 1;
    }
    board_test();
    adpcm_test();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
