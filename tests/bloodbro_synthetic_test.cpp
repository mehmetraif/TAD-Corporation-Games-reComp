// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the Blood Bros. board on a synthetic "ROM set" of hand-assembled test
// programs (no game data): the 68000's boot and level 4 vblank interrupt, the
// sound link round trip with a ROM bank switch, the tile layers and CRTC
// scroll, multi-tile sprites and their priorities, and the sound chips.
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "boards/bloodbro/bloodbro.h"
#include "synthetic.h"

using namespace tad;
using namespace synthetic;

namespace {

std::vector<u8> main_program() {
    std::vector<u8> rom(0x80000, 0xff);
    put16(rom, 0x000, {0x0008, 0xa000, 0x0000, 0x0400});  // SSP 0x8a000, PC 0x400
    put16(rom, 0x070, {0x0000, 0x0600});                    // level 4 autovector
    put16(rom, 0x400, {
        0x46fc, 0x2000,                          // move.w #$2000,sr
        0x33fc, 0x000f, 0x0008, 0xf000,          // palette[1024] (background colour 0) = red
        0x33fc, 0x00ff, 0x0008, 0xf020,          // palette[1040] (background colour 1) = yellow
        0x33fc, 0x0f0f, 0x0008, 0xf260,          // palette[1328] (foreground colour 3) = magenta
        0x33fc, 0x0f00, 0x0008, 0xf620,          // palette[1808] (text colour 1) = blue
        0x33fc, 0x00f0, 0x0008, 0xe840,          // palette[32] (sprite colour 2) = green
        0x33fc, 0x0ff0, 0x0008, 0xe880,          // palette[64] (sprite colour 4) = cyan
        0x33fc, 0x1000, 0x0008, 0xc084,          // background tile (2,2): colour 1
        0x33fc, 0x3001, 0x0008, 0xd210,          // foreground tile (8,8): tile 1, colour 3
        0x33fc, 0x1001, 0x0008, 0xd908,          // text tile (4,4) = char 1, colour 1
        0x33fc, 0x0092, 0x0008, 0xb000,          // sprite 0: 2x2 tiles, colour 2
        0x33fc, 0x0001, 0x0008, 0xb002,          //           tiles 1-4
        0x33fc, 0x0032, 0x0008, 0xb004,          //           x 50
        0x33fc, 0x0064, 0x0008, 0xb006,          //           y 100
        0x33fc, 0x0802, 0x0008, 0xb008,          // sprite 1: behind the foreground, colour 2
        0x33fc, 0x0001, 0x0008, 0xb00a,
        0x33fc, 0x0088, 0x0008, 0xb00c,          //           x 136
        0x33fc, 0x0078, 0x0008, 0xb00e,          //           y 120
        0x33fc, 0x0004, 0x0008, 0xb010,          // sprite 2: colour 4, under sprite 0
        0x33fc, 0x0001, 0x0008, 0xb012,
        0x33fc, 0x003c, 0x0008, 0xb014,          //           x 60
        0x33fc, 0x006e, 0x0008, 0xb016,          //           y 110
        0x33fc, 0x0042, 0x000a, 0x0000,          // sound command $42
        0x33fc, 0x0000, 0x000a, 0x0008,          // sound IRQ
        // loop: wait for the Z80's reply, $42 + 1 + the marker of ROM bank 1
        0x3039, 0x000a, 0x0004,                  // move.w ($a0004).l,d0
        0x0c40, 0x0044,                          // cmpi.w #$44,d0
        0x66f4,                                  // bne.s loop
        // wait: until 10 vblank interrupts have been counted
        0x0c79, 0x000a, 0x0008, 0x0000,          // cmpi.w #10,($80000).l
        0x65f6,                                  // bcs.s wait
        0x33fc, 0x0fff, 0x0008, 0xf000,          // palette[1024] = white
        0x33fc, 0x0010, 0x000c, 0x0020,          // CRTC: background X scroll 16
        // An enemy fires (for trace_test): its slot, then a fired thing's.
        0x13fc, 0x0011, 0x0008, 0x18a0,          // move.b #$11,($818a0).l: enemy slot 0, type 11
        0x13fc, 0x0001, 0x0008, 0x18d1,          // move.b #1,($818d1).l: its +31
        0x13fc, 0x0004, 0x0008, 0x00a0,          // move.b #4,($800a0).l: fired slot 0, type 04
        // ... and is hit, then shot down (for timeline_test): 3 hits
        // left; in frame 12 one fewer, and it flashes; in frame 14 the kill
        // count goes up as it takes a dying move.
        0x13fc, 0x0003, 0x0008, 0x18ec,          // move.b #3,($818ec).l: its +4c
        0x0c79, 0x000c, 0x0008, 0x0000,          // cmpi.w #12,($80000).l
        0x65f6,                                  // bcs.s *-8
        0x13fc, 0x0002, 0x0008, 0x18ec,          // move.b #2,($818ec).l
        0x13fc, 0x0003, 0x0008, 0x18a5,          // move.b #3,($818a5).l: its +05
        0x0c79, 0x000e, 0x0008, 0x0000,          // cmpi.w #14,($80000).l
        0x65f6,                                  // bcs.s *-8
        0x13fc, 0x001b, 0x0008, 0x18d0,          // move.b #$1b,($818d0).l: its +30
        0x5239, 0x0008, 0x5c22,                  // addq.b #1,($85c22).l
        0x60fe,                                  // bra.s *
    });
    put16(rom, 0x600, {
        0x5279, 0x0008, 0x0000,                  // addq.w #1,($80000).l
        0x4e73,                                  // rte
    });
    return rom;
}

// The sound EPROM: its first half is the Z80's 0000-7fff and bank 1 of
// 8000-ffff, its second half bank 0. The test code sits at 1000-15ff of each
// half, the same in both, so it runs at 9000 whichever bank is selected.
std::vector<u8> sound_program() {
    std::vector<u8> rom(0x10000, 0xff);
    put8(rom, 0x0000, {0xc3, 0x00, 0x90});  // reset: jp $9000
    put8(rom, 0x0010, {0xc3, 0x00, 0x95});  // RST 10h: YM3812 timer
    put8(rom, 0x0018, {0xc3, 0x00, 0x94});  // RST 18h: command from the main CPU
    std::vector<u8> code = {0x31, 0x00, 0x28, 0xed, 0x46};  // ld sp,$2800; im 0
    auto ym = [&](u8 reg, u8 val) {
        code.insert(code.end(), {0x3e, reg, 0x32, 0x08, 0x40, 0x3e, val, 0x32, 0x09, 0x40});
    };
    ym(0x20, 0x21);
    ym(0x23, 0x21);
    ym(0x40, 0x3f);
    ym(0x43, 0x00);
    ym(0x60, 0xf0);
    ym(0x63, 0xf0);
    ym(0x80, 0x00);
    ym(0x83, 0x00);
    ym(0xc0, 0x01);
    ym(0xa0, 0x41);
    ym(0xb0, 0x32);  // key on
    code.insert(code.end(), {0x3e, 0x01, 0x32, 0x07, 0x40});  // ROM bank 1
    code.insert(code.end(), {0xfb, 0x18, 0xfe});              // ei; jr $
    const u8 rst18[] = {
        0xf5, 0xc5, 0x3a, 0x10, 0x40,  // push af; push bc; ld a,($4010)
        0x47, 0x3a, 0x00, 0x93,        // ld b,a; ld a,($9300)  the bank's marker
        0x80, 0x3c,                    // add a,b; inc a
        0x32, 0x18, 0x40,              // ld ($4018),a  reply
        0x32, 0x03, 0x40,              // ld ($4003),a  RST 18h end of interrupt
        0xc1, 0xf1, 0xfb, 0xc9,        // pop bc; pop af; ei; ret
    };
    const u8 rst10[] = {0xf5, 0x32, 0x02, 0x40, 0xf1, 0xfb, 0xc9};
    // The sound program's table of sounds (seibu_driver.h), in bank 0 (the
    // second half): its address at 8008, then 20 bytes a sound, up to the
    // first channel's data at 9a00. Code 1 an FM effect, 3 an OKI effect,
    // 5 music of two channels.
    put8(rom, 0x8008, {0x00, 0x98});
    std::fill(rom.begin() + 0x9800, rom.begin() + 0x9a40, 0x00);
    put8(rom, 0x9800 + 1 * 20, {0x02, 0x80, 0x01, 0x00, 0x00, 0x9a});
    put8(rom, 0x9800 + 3 * 20, {0x06, 0x40, 0x01, 0x00, 0x10, 0x9a});
    put8(rom, 0x9800 + 5 * 20, {0x01, 0xff, 0x02, 0x00, 0x20, 0x9a, 0x30, 0x9a});
    for (u32 half : {0x0000u, 0x8000u}) {
        std::copy(code.begin(), code.end(), rom.begin() + half + 0x1000);
        rom[half + 0x1300] = half ? 0 : 1;  // bank 0 is the second half
        std::copy(std::begin(rst18), std::end(rst18), rom.begin() + half + 0x1400);
        std::copy(std::begin(rst10), std::end(rst10), rom.begin() + half + 0x1500);
    }
    return rom;
}

romset::LoadedSet synthetic_set() {
    romset::LoadedSet set;
    set.def = &bloodbro::kSetBloodbro;
    set.regions["maincpu"] = main_program();
    set.regions["audiocpu"] = sound_program();
    // Char 0, sprite tile 0 and foreground tile 0 (tile 0x1000 of the tile
    // ROM) transparent (pen 15); everything else pen 0.
    std::vector<u8> chars(0x20000, 0x00), tiles(0x100000, 0x00), sprites(0x100000, 0x00);
    std::fill(chars.begin(), chars.begin() + 16, 0xff);
    std::fill(chars.begin() + 0x10000, chars.begin() + 0x10010, 0xff);
    std::fill(tiles.begin() + 0x80000, tiles.begin() + 0x80080, 0xff);
    std::fill(sprites.begin(), sprites.begin() + 128, 0xff);
    set.regions["txtiles"] = chars;
    set.regions["bgtiles"] = tiles;
    set.regions["sprites"] = sprites;
    // One OKI sample: phrase 1, bytes 400-43f.
    std::vector<u8> oki(0x40000, 0x00);
    put8(oki, 8, {0x00, 0x04, 0x00, 0x00, 0x04, 0x3f});
    std::fill(oki.begin() + 0x400, oki.begin() + 0x440, 0x77);
    set.regions["oki"] = oki;
    set.regions["proms"] = std::vector<u8>(0x100, 0x00);
    return set;
}

u32 pixel(const Game &game, int x, int screen_y) { return game.frame()[(screen_y - 16) * 256 + x] & 0xffffff; }

void board_test() {
    romset::LoadedSet set = synthetic_set();
    std::string error;
    auto game = bloodbro::create(set, error);
    check(game != nullptr, "board created");
    if (!game) return;
    const VideoInfo v = game->video();
    check(v.width == 256 && v.height == 224, "picture is 256x224");

    Inputs in;
    for (int f = 0; f < 6; ++f) game->run_frame(in);
    check(pixel(*game, 0, 16) == 0xff0000, "before 10 vblanks: background red (palette, background layer)");
    check(pixel(*game, 40, 40) == 0xffff00, "background tile (2,2) yellow, not scrolled");
    for (int f = 0; f < 10; ++f) game->run_frame(in);
    std::printf("      (0,16) %06x (35,34) %06x (55,105) %06x (75,125) %06x (140,130) %06x (148,130) %06x\n",
                pixel(*game, 0, 16), pixel(*game, 35, 34), pixel(*game, 55, 105), pixel(*game, 75, 125),
                pixel(*game, 140, 130), pixel(*game, 148, 130));
    check(pixel(*game, 0, 16) == 0xffffff, "after the Z80's reply from ROM bank 1 and 10 vblank IRQs: background white");
    check(pixel(*game, 35, 34) == 0x0000ff, "text tile (4,4) blue");
    check(pixel(*game, 55, 105) == 0x00ff00 && pixel(*game, 75, 125) == 0x00ff00, "2x2 sprite at (50,100) green");
    check(pixel(*game, 65, 115) == 0x00ff00, "a later sprite stays under an earlier one");
    check(pixel(*game, 140, 130) == 0xff00ff, "the foreground hides a sprite with its priority bit");
    check(pixel(*game, 148, 130) == 0x00ff00 && pixel(*game, 140, 122) == 0x00ff00,
          "that sprite shows beside the foreground tile");
    check(pixel(*game, 20, 40) == 0xffff00 && pixel(*game, 40, 40) == 0xffffff, "background scrolled 16 pixels left");

    const size_t n = game->audio().size();
    std::printf("      %zu samples a frame, rms %.0f\n", n, rms(game->audio()));
    check(n >= 833 && n <= 841, "about 49716 / 59.39 samples a frame");
    check(rms(game->audio()) > 300, "YM3812 tone is playing");
}

// Six players (native mode): the players' RAM banked by pair at 0e0010,
// each pair's through its window at 0b0000 + pair x 2000, what's going in
// each at 0e0012, and each pair's sticks at 0e0002.
void pairs_test() {
    romset::LoadedSet set = synthetic_set();
    std::vector<u8> rom(0x200000, 0xff);  // native mode's size
    put16(rom, 0x000, {0x0008, 0xa000, 0x0000, 0x0400});
    put16(rom, 0x400, {
        0x46fc, 0x2700,                          // move.w #$2700,sr (no interrupts)
        0x33fc, 0x1111, 0x0008, 0x0820,          // pair 0: player 1's slot
        0x33fc, 0x0100, 0x0008, 0x0058,          //         its player 1 in
        0x33fc, 0x0001, 0x000e, 0x0010,          // pair 1
        0x33f9, 0x0008, 0x0820, 0x0008, 0x2000,  // 82000: its player 1's slot (none yet)
        0x33fc, 0x2222, 0x0008, 0x0820,          //        its slot
        0x33f9, 0x000b, 0x0820, 0x0008, 0x2002,  // 82002: pair 0's, through its window
        0x33f9, 0x000e, 0x0010, 0x0008, 0x2004,  // 82004: the pair
        0x33f9, 0x000e, 0x0012, 0x0008, 0x2006,  // 82006: what's going
        0x33f9, 0x000e, 0x0002, 0x0008, 0x2008,  // 82008: its sticks (players 3 and 4)
        0x33fc, 0x0000, 0x000e, 0x0010,          // pair 0
        0x33f9, 0x0008, 0x0820, 0x0008, 0x200a,  // 8200a: its slot again
        0x33f9, 0x000b, 0x2820, 0x0008, 0x200c,  // 8200c: pair 1's, through its window
        0x33f9, 0x000e, 0x0002, 0x0008, 0x200e,  // 8200e: its sticks (players 1 and 2)
        0x60fe,                                  // bra.s *
    });
    set.regions["maincpu"] = rom;
    std::string error;
    auto game = bloodbro::create(set, error);
    check(game != nullptr, "native board created");
    if (!game) return;
    Inputs in;
    in.player[2] = kButton1;  // player 3 fires
    game->run_frame(in);
    const RamView ram = game->inspect()->work_ram();
    std::printf("      %04x %04x %04x %04x %04x %04x %04x %04x\n", ram.word(0x82000), ram.word(0x82002), ram.word(0x82004),
                ram.word(0x82006), ram.word(0x82008), ram.word(0x8200a), ram.word(0x8200c), ram.word(0x8200e));
    check(ram.word(0x82000) == 0 && ram.word(0x82004) == 1, "pair 1 picked: its own RAM, not pair 0's");
    check(ram.word(0x82002) == 0x1111 && ram.word(0x8200c) == 0x2222, "the other pair's through its window");
    check(ram.word(0x8200a) == 0x1111, "pair 0's again as it was");
    check(ram.word(0x82006) == 0x8301, "going: pairs 0 and 1 (and so bit 15), pair 0's player 1 in");
    check(ram.word(0x82008) == 0xffef && ram.word(0x8200e) == 0xffff, "each pair's sticks: player 3 fires in pair 1's");
}

// A score is ranked without continues too. The program's name entry reads a
// player's record (085be4, 085bf6), which the program fills only past its
// Allow Continue test (bit 6 of its copy of the switches at 080002): at No
// the board has the record follow the score, between two frames of a game,
// for the pair picked and the pairs put aside.
void ranking_test() {
    romset::LoadedSet set = synthetic_set();
    std::vector<u8> rom(0x200000, 0xff);  // native mode's size
    put16(rom, 0x000, {0x0008, 0xa000, 0x0000, 0x0400});
    put16(rom, 0x070, {0x0000, 0x0300});                             // level 4 autovector
    put16(rom, 0x300, {0x08f9, 0x0007, 0x0008, 0x004c, 0x4e73});     // bset #7,$8004c; rte: the frame's flag
    put16(rom, 0x400, {
        0x23fc, 0x0001, 0x2300, 0x0008, 0x0860,  // player 1's score: 12300
        0x23fc, 0x0000, 0x4500, 0x0008, 0x0f20,  // player 2's: 4500
        0x23fc, 0x0000, 0x9900, 0x0008, 0x5bf6,  //   and a record of 9900 (a game before a continue)
        0x33fc, 0x8300, 0x0008, 0x0058,          // a game, players 1 and 2 in
        0x33fc, 0x0001, 0x000e, 0x0010,          // pair 1
        0x23fc, 0x0006, 0x7800, 0x0008, 0x0860,  // player 3's score: 67800
        0x23fc, 0x0005, 0x5500, 0x0008, 0x0f20,  // player 4's: 55500
        0x33fc, 0x8100, 0x0008, 0x0058,          // player 3 in, player 4 not
        0x33fc, 0x0000, 0x000e, 0x0010,          // pair 0
        0x33f9, 0x000e, 0x0000, 0x0008, 0x0002,  // the switches
        0x46fc, 0x2000,                          // move.w #$2000,sr
        0x0839, 0x0007, 0x0008, 0x004c,          // the frame's wait: btst #7,$8004c
        0x6700, 0xfff6,                          //   beq.w back to it
        0x08b9, 0x0007, 0x0008, 0x004c,          // bclr #7,$8004c
        0x33f9, 0x000e, 0x0000, 0x0008, 0x0002,  // the switches
        0x33fc, 0x0001, 0x000e, 0x0010,          // pair 1
        0x23f9, 0x0008, 0x5be4, 0x0008, 0x2010,  // 82010: player 3's record
        0x23f9, 0x0008, 0x5bf6, 0x0008, 0x2014,  // 82014: player 4's
        0x33fc, 0x0000, 0x000e, 0x0010,          // pair 0
        0x60bc,                                  // bra.s the wait
    });
    set.regions["maincpu"] = rom;
    std::string error;
    auto game = bloodbro::create(set, error);
    check(game != nullptr, "native board created");
    if (!game) return;
    RamView ram = game->inspect()->work_ram();
    const auto record = [&](u32 a) { return static_cast<u32>(ram.word(a)) << 16 | ram.word(a + 2); };
    const auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) game->run_frame({});
    };
    // A program without the continue screens' code (another game on the
    // board, a mod that has it right): its RAM is its own.
    game->set_dips(0x4000);
    frames(3);
    check(record(0x85be4) == 0 && record(0x82010) == 0, "a program without the continue screens' code: left alone");
    // The code, as the program has it for each player: the switch's test,
    // and past it the score's copy to the record.
    for (u32 p = 0; p < 2; ++p) {
        const u16 r = p ? 0x5bf6 : 0x5be4;
        put16(rom, 0x1000 + p * 0x100, {0x0839, 0x0006, 0x0008, 0x0002, 0x6600, 0x0100});                  // btst #6,$80002; bne.w
        put16(rom, 0x1040 + p * 0x100, {0x2028, 0x0040, 0xb0b9, 0x0008, r, 0x6506, 0x23c0, 0x0008, r});   // move.l $40(a0),d0; cmp.l; bcs.s; move.l
    }
    set.regions["maincpu"] = rom;
    game = bloodbro::create(set, error);
    check(game != nullptr, "native board created");
    if (!game) return;
    ram = game->inspect()->work_ram();
    game->set_dips(0x0000);  // continues allowed: the program's own business
    frames(3);
    check(record(0x85be4) == 0 && record(0x85bf6) == 0x9900 && record(0x82010) == 0, "continues allowed: the records as the program left them");
    game->set_dips(0x4000);
    frames(3);
    std::printf("      %08x %08x %08x %08x\n", record(0x85be4), record(0x85bf6), record(0x82010), record(0x82014));
    check(record(0x85be4) == 0x12300, "no continues: player 1's record is its score");
    check(record(0x85bf6) == 0x9900, "a record past the score stays");
    check(record(0x82010) == 0x67800, "a pair put aside: player 3's record is its score");
    check(record(0x82014) == 0, "a player not in: no record");
    // The attract mode's demo (080058 bit 7 clear) plays for no ranking.
    for (u32 i = 0; i < 4; ++i) game->inspect()->poke(0x80860 + i, static_cast<u8>(0x00456700u >> (24 - 8 * i)));
    game->inspect()->poke(0x80058, 0x03);
    frames(3);
    check(record(0x85be4) == 0x12300, "the demo's score isn't a record");
    game->inspect()->poke(0x80058, 0x83);
    frames(3);
    check(record(0x85be4) == 0x456700, "a game again: the record follows the score up");
    for (u32 i = 0; i < 4; ++i) game->inspect()->poke(0x80860 + i, 0);
    frames(3);
    check(record(0x85be4) == 0x456700, "and not down");
}

// What the editor's Sounds window reads: the sound program's table, the
// OKI's samples, and a sound board of its own.
void sounds_test() {
    romset::LoadedSet set = synthetic_set();
    std::string error;
    auto game = bloodbro::create(set, error);
    if (!game) return check(false, "board created");
    Inspect &ins = *game->inspect();
    const std::vector<SoundInfo> s = ins.sounds();
    check(s.size() == 3, "three sounds in the table, up to the first channel's data");
    if (s.size() == 3) {
        check(s[0].code == 1 && s[0].kind == SoundInfo::Kind::Fm && s[0].channels == 1 && s[0].priority == 0x80,
              "code 1: an FM effect, a channel, priority 80");
        check(s[1].code == 3 && s[1].kind == SoundInfo::Kind::Samples, "code 3: an effect of the OKI");
        check(s[2].code == 5 && s[2].kind == SoundInfo::Kind::Music && s[2].channels == 2, "code 5: music, two channels");
        check(s[0].calls.empty() && s[2].calls.empty(), "the program never asks for them");
    }
    const std::vector<SampleInfo> samples = ins.samples();
    check(samples.size() == 1 && samples[0].number == 1 && samples[0].start == 0x400 && samples[0].end == 0x43f,
          "one sample, phrase 1 at 400-43f");
    int rate = 0;
    const std::vector<s16> a = ins.sample_audio(1, rate);
    check(rate == 1'000'000 / 132 && a.size() == 2 * 0x40 && rms(a) > 100, "it plays once: two samples a byte");
    check(ins.sample_audio(2, rate).empty(), "no phrase 2: nothing");

    std::unique_ptr<SoundTest> t = ins.sound_test();
    if (!t) return check(false, "a sound test");
    check(t->rate() == game->audio_rate(), "at the board's rate");
    t->play(5);
    t->run(1.0);
    std::printf("      %zu samples in a second, rms %.0f\n", t->audio().size(), rms(t->audio()));
    check(t->audio().size() > 49000 && t->audio().size() < 50300, "a second of audio");
    check(rms(t->audio()) > 300, "the sound board runs on its own (its YM3812 tone)");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc == 3 && std::strcmp(argv[1], "--write-set") == 0) {
        const bool ok = write_set(synthetic_set(), argv[2]);
        std::printf("%s %s\n", ok ? "wrote" : "couldn't write", argv[2]);
        return ok ? 0 : 1;
    }
    board_test();
    pairs_test();
    ranking_test();
    sounds_test();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
