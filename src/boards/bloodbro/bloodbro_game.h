// SPDX-License-Identifier: GPL-3.0-or-later
// What the Blood Bros. program does, as the editor needs it: where it keeps
// the game's state in RAM, and where its scenes are defined in the program
// ROM. Nothing here comes from the ROMs: the scenes are found in the dump
// by the code that loads them, so every version of the program works.
#pragma once

#include <array>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "boards/inspect.h"

namespace tad::bloodbro {

// The sprite tiles the PCB has: a sprite's tile word holds 13 bits of it.
// Native mode (Inspect::native_room()) has more, from 2000 on: a word below
// the tiles there is is the tile, any other its 13 bits (as the PCB reads
// the few of the program's frames with the top bits set).
constexpr u32 kPcbSpriteTiles = 0x2000;
inline u32 sprite_code(u16 word, u32 tiles) { return word < tiles ? word : word & 0x1fffu; }
// In native mode a sprite list's tile word with its top two bits 01 or 10
// takes its colours from sprite palette bank 1 or 2 (palette 256-767, which
// the PCB doesn't show and the program doesn't write): the colours of
// players 3 to 6 (bloodbro_six.cpp). 11 is the program's own (a few frames
// have it), as on the PCB.
inline u32 sprite_bank(u16 word, u32 tiles) {
    const u32 top = word >> 14u;
    return tiles > kPcbSpriteTiles && (top == 1 || top == 2) ? top : 0;
}
inline u32 sprite_tile(u16 word, u32 tiles) { return sprite_bank(word, tiles) ? word & 0x3fffu : sprite_code(word, tiles); }
// The program's room in native mode: the PCB's ROM up to 80000, then from
// 100000 (80000-fffff is the work RAM and the chips).
constexpr u32 kPcbProgramEnd = 0x80000, kNativeProgram = 0x100000, kNativeProgramEnd = 0x200000;
constexpr u32 kNativeSpriteBytes = 0x200000;  // 16384 tiles of 128 bytes

// Work RAM (the same in every version dumped).
namespace ram {
constexpr u32 kGameFlags = 0x80058;     // bit 7: a game is on; bits 0-2: the attract mode's demo
constexpr u32 kAttractScreen = 0x85aeb; // 0 high scores, 4 TAD logo, 2 title, 1 demo
constexpr u32 kEnemies = 0x85c20;       // the scene's enemy gauge, full
constexpr u32 kEnemiesLeft = 0x85c21;   // ... and now
constexpr u32 kFirstScene = 0x85c24;    // a new game begins at the scene after this one (ff: the first)
constexpr u32 kScene = 0x85c28;         // the scene, counted from 0
constexpr u32 kSceneId = 0x85c29;       // the scene as stage and screen: 0x23 is 2-3; 0x55 the ending
constexpr u32 kScript = 0x859e4;        // the step the enemy script is at (a long)
constexpr u32 kScriptWait = 0x859e8;    // the frames till it runs that step (18306)
constexpr u32 kFade = 0x86c5a;          // the palette's fade: 1-3 while it fades in or out (1158, 11c8)
// The demo's controls: where the data is read from (or recorded to), the
// input of the frames now and how many frames are left of it (or have
// had it). As record_demo() runs the game, the recording is kept from
// kDemoBuffer on, where the game keeps nothing.
constexpr u32 kDemoData = 0x85aee;
constexpr u32 kDemoInput = 0x85af4, kDemoFrames = 0x85af2;
constexpr u32 kDemoBuffer = 0x87800, kDemoBufferEnd = 0x8ae00;
// Set as a scene begins (14a32: 3c, and the rank's step from a table),
// counted down by its main loop's first routine (14ae6) from its first frame.
constexpr u32 kRankTimer = 0x80062;      // a word: frames till the rank's second (3c)
constexpr u32 kRankStep = 0x8005c;       // a word: frames between the rank's steps up
constexpr u32 kRankStepTimer = 0x8005e;  // a word: ... till the next
constexpr u32 kEnemySlots = 0x818a0;    // the enemies, kSlotSize bytes each
constexpr int kEnemyCount = 27;
constexpr u32 kSlotSize = 0x60;
// The high score table: 20 scores of 8 bytes (the score's 8 BCD digits, the
// name's 3 letters, the area), the best first. The power-on routine (10f36,
// called once, from 442) copies it from the program, its best to
// kTopScore (the HI the HUD shows, 52fa; a game's score beyond it goes
// there, 14fd6), then the top line's text to kTopLine.
constexpr u32 kHighScores = 0x85b44;
constexpr u32 kHighScoreBytes = 160;
constexpr u32 kTopScore = 0x85c14;
constexpr u32 kTopLine = 0x85b04;
}  // namespace ram

// The picture's y of an object's y: the board shows lines 16 to 239.
constexpr int kScreenDy = -16;

// The scenes of the program ROM (empty if it isn't one this knows).
std::vector<SceneInfo> find_scenes(std::span<const u8> program);
GameState game_state(const RamView &ram, const std::vector<SceneInfo> &scenes);
// Inspect::ram_names().
std::vector<RamName> ram_names();
// Inspect::edit_script() on `program`.
bool edit_script(std::span<const u8> program, int scene, const ScriptEdit &edit, u32 free_from, ScriptWrites &out,
                 std::string &error);
// Inspect::add_scene() on `program`.
bool add_scene(std::span<const u8> program, int scene, bool empty, u32 free_from, ScriptWrites &out, std::string &error);
// Inspect::arrange_scenes(), set_stage_card(), set_scene_map() and
// set_scene_colours() on `program`.
bool arrange_scenes(std::span<const u8> program, const std::vector<int> &order, u32 free_from, ScriptWrites &out,
                    std::string &error);
bool set_stage_card(std::span<const u8> program, int scene, bool card, u32 free_from, ScriptWrites &out,
                    std::string &error);
bool set_scene_map(std::span<const u8> program, int scene, int layer, u32 map, u32 free_from, ScriptWrites &out,
                   std::string &error);
bool set_scene_colours(std::span<const u8> program, int scene, u32 colours, u32 free_from, ScriptWrites &out,
                       std::string &error);
// The instructions a setup's call to `routine` goes through to skip the
// records in `skip` (record, its size), leaving their slots empty
// (hide_objects()).
std::vector<u8> object_stub(u32 routine, const std::vector<std::pair<u32, u16>> &skip);
// Inspect::hide_objects() on `program`.
bool hide_objects(std::span<const u8> program, int scene, const std::vector<u32> &hide, const std::vector<u32> &show,
                  u32 free_from, ScriptWrites &out, std::string &error);
// Inspect::move_tile_object() on `program`.
bool move_tile_object(std::span<const u8> program, int scene, int object, int dx, int dy, ScriptWrites &out,
                      std::string &error);
// The enemies on screen, and the objects of the scene (`scene` in scenes).
std::vector<LiveObject> live_objects(const RamView &ram, const std::vector<SceneInfo> &scenes, int scene);

// Inspect::demos(), edit_demos(), attract() and edit_attract() on `program`.
std::vector<DemoInfo> demos(std::span<const u8> program);
bool edit_demos(std::span<const u8> program, const std::vector<DemoEdit> &demos, u32 free_from, ScriptWrites &out,
                std::string &error);
Attract attract(std::span<const u8> program);
bool edit_attract(std::span<const u8> program, const Attract &flow, u32 free_from, ScriptWrites &out, std::string &error);
// Inspect::game_flow(), high_scores() and edit_high_scores() on `program`.
GameFlow game_flow(std::span<const u8> program, const std::vector<SceneInfo> &scenes);
HighScores high_scores(std::span<const u8> program);
bool edit_high_scores(std::span<const u8> program, const std::vector<HighScore> &entries, ScriptWrites &out,
                      std::string &error);
// Where the power-on routine copies the high score table from in `program`
// (ram::kHighScores' kHighScoreBytes), and the HI score's 8 digits in the
// top line's text it copies (each a word's low byte; 0: not found).
struct ScoreSources {
    u32 table = 0, hi_digits = 0;
};
std::optional<ScoreSources> score_sources(std::span<const u8> program);
// Whether `table` is one the game could keep: 20 scores of 8 BCD digits,
// the best first, and names of the letters it takes.
bool score_table_valid(std::span<const u8> table);
// Inspect::debug_tools() and set_debug_tools() on `program`. With four or
// six players the tools hook the play loop's calls over theirs.
std::vector<DebugTool> debug_tools(std::span<const u8> program);
bool set_debug_tools(std::span<const u8> program, const std::vector<bool> &on, u32 free_from, ScriptWrites &out,
                     std::string &error);
// `program` without the debug tools' patch, and which tools it has on.
std::vector<u8> without_debug_tools(std::span<const u8> program, std::vector<bool> &on);
// Inspect::catalog_extras() on `program`.
std::vector<CatalogExtra> catalog_extras(std::span<const u8> program, const std::vector<SceneInfo> &scenes);
// Inspect::bonus_cans() and set_bonus_cans() on `program`.
BonusCans bonus_cans(std::span<const u8> program);
// Inspect::object_drops() of `program`.
std::vector<BonusReward> object_drops(std::span<const u8> program);
bool set_bonus_cans(std::span<const u8> program, const std::vector<BonusCan> &cans, u32 free_from, ScriptWrites &out,
                    std::string &error);
// Inspect::player_looks() and set_player_looks() on `program` (the places
// found in `dump`). With four or six players, players 3 on are the players'
// block's (six_looks()): a change of theirs makes the block again.
PlayerLooks player_looks(std::span<const u8> program, std::span<const u8> dump);
bool set_player_looks(std::span<const u8> program, std::span<const u8> dump, const std::vector<PlayerLook> &looks,
                      u32 free_from, ScriptWrites &out, std::string &error);
// Where the players' looks are, in the program as dumped: each player's
// colour operand (in its setup), its first frame, the longs that point at
// its animation lists, and for each of its lists the other player's same one.
struct PlayerPlaces {
    bool found = false;
    u32 colour[2] = {};
    u32 first[2] = {};
    // Each side's crosshair (80880, 80f40): its animation list, as its setup
    // reads its first frame (move.w (list).l, $80888: 5826 and 58c6 in
    // bloodbroja, lists 1b66 and 1b78). The crosshair is the side's, whatever
    // character the player plays. 0: not found.
    u32 crosshair[2] = {};
    std::vector<u32> sites[2];
    std::map<u32, u32> other[2];
};
PlayerPlaces player_places(std::span<const u8> dump);
// `dump` where it has the program's bytes (as long as `program` or
// shorter: in native mode the PCB's part), else `program`.
std::span<const u8> as_dumped(std::span<const u8> program, std::span<const u8> dump);
// Inspect::fades() and edit_fades() on `program`.
Fades fades(std::span<const u8> program);
bool edit_fades(std::span<const u8> program, const Fades &fades, u32 free_from, ScriptWrites &out, std::string &error);
// What Inspect::record_demo() changes in the program ROM, as the board runs
// it (not in the ROMs): from reset straight to a demo of scenes[scene] at
// `difficulty`, which the game's own recorder keeps from `buffer` (work RAM)
// on. Empty: it can't.
std::vector<std::pair<u32, std::vector<u8>>> record_patches(std::span<const u8> program, int scene, int difficulty,
                                                            u32 buffer);

// The animation frame tables (a frame's sprites): frames below 0x1000 in
// `main`, those with bit 12 in `alt`. 0 where not found.
struct FrameTables {
    u32 main = 0, alt = 0;
    u32 tiles = kPcbSpriteTiles;  // the sprite tiles the board has (more in native mode)
};
FrameTables find_frame_tables(std::span<const u8> program);
// The enemies on screen and where their pictures are.
std::vector<LivePicture> enemy_pictures(const RamView &ram, std::span<const u8> program, const FrameTables &t);
// Before a frame runs: the step the enemy script is at and what the enemy
// slots hold, for births().
struct SlotsBefore {
    u32 script = 0;
    std::array<u8, ram::kEnemyCount> types{};
};
SlotsBefore slots_before(const RamView &ram);
// The enemies that came in during the frame run since `before`, each with
// the spawn of the script it came from (Inspect::births()).
std::vector<Birth> births(const RamView &ram, std::span<const u8> program, const SlotsBefore &before);
// Frame `frame`'s sprites around (0, 0), drawn with the slot's attribute
// word `attr` (its colour in the low bits).
std::vector<SpriteInfo> frame_sprites(std::span<const u8> program, const FrameTables &t, u32 frame, u32 attr);

// The objects of scenes[scene] (Inspect::object_looks); `banks`: the gfx
// banks of the background and the foreground layers.
std::vector<ObjectLook> object_looks(const std::vector<SceneInfo> &scenes, int scene, std::span<const u8> program,
                                     const FrameTables &t, const std::array<int, 2> &banks);

// The palette RAM's words (from 8e800) as scene `scene`'s setup sets them,
// once faded in; -1 where it sets none. Empty: the routines weren't found.
std::vector<int> scene_palette(std::span<const u8> program, int scene);

// What the fields of an enemy slot hold, where the code says (no name: not
// known).
SlotField enemy_field(int offset);
// The same of the other slot tables (Board::slot_tables(): 1 what is fired
// and thrown, 2 what falls, 3 the scene objects).
SlotField thing_field(int table, int offset);

// Where the program asks the sound board for a sound: the routine that
// queues a sound code for it (found by its code; 0: not found), and each
// call to it with the code it loads into d0 just before, by code.
struct SoundCalls {
    u32 routine = 0;
    std::map<int, std::vector<u32>> calls;
};
SoundCalls find_sound_calls(std::span<const u8> program);

// The first even place in the program from `free_from` with n bytes of
// 0xff (and 16 more round them), and the writes that make `p` into `rom`.
std::optional<u32> free_place(const std::vector<u8> &rom, u32 free_from, size_t n);
void changes(std::span<const u8> p, const std::vector<u8> &rom, ScriptWrites &out);

// Inspect::texts(), fonts() and edit_text() (bloodbro_text.cpp). The fonts
// are in gfx_banks()'s `text_bank`.
std::vector<TextString> texts(std::span<const u8> program);
std::vector<TextFont> fonts(int text_bank);
// Inspect::move_text(): the long at the text's place changed so it prints
// from `row`, `column` of the text RAM on. text_length(): the characters a
// text prints (its bytes but the colours).
bool move_text(std::span<const u8> program, u32 address, int row, int column, ScriptWrites &out, std::string &error);
int text_length(const std::vector<u8> &bytes);
bool edit_text(std::span<const u8> program, u32 address, const std::vector<u8> &bytes, u32 free_from, ScriptWrites &out,
               std::string &error);

// Inspect::sprite_frames(), edit_frame(), animations() and edit_animation()
// (bloodbro_frames.cpp).
std::vector<SpriteFrame> sprite_frames(std::span<const u8> program, u32 tiles = kPcbSpriteTiles);
bool edit_frame(std::span<const u8> program, u32 number, const std::vector<FramePiece> &pieces, u32 free_from, u32 tiles,
                ScriptWrites &out, std::string &error);
std::vector<AnimationList> animations(std::span<const u8> program);
bool edit_animation(std::span<const u8> program, int index, const std::vector<u32> &frames, int loop, ScriptWrites &out,
                    std::string &error);

// Native mode's four or six players (bloodbro_six.cpp): how many `program`
// has (2, 4 or 6), and the writes that make it `count` (2 takes them out).
// The debug tools on are taken off and put back over the players' patches.
// Players 3 to 6 have their looks of their own (six_looks(): a character
// and one of kTints, as PlayerLook::colour), kept in the block; players 1
// and 2 have the program's own (player_looks()).
int players(std::span<const u8> program);
bool set_players(std::span<const u8> program, std::span<const u8> dump, int count, u32 free_from, ScriptWrites &out,
                 std::string &error);
// The colours players 3 to 6 take: their character's own, each red, green
// and blue channel the brightest of them or the dimmest (the cowboy's
// colours are blue, the Indian's red); and each one's number on the HUD in
// the text palette of that colour.
inline const std::vector<std::string> kTints = {"Blue", "Red", "Green", "Yellow", "Magenta", "Cyan"};
// A colour of the player's own (PlayerLook::colour kCustom, past kTints;
// PlayerLook::rgb the colour): each tinted pen's channels custom_channel()
// of the pen's brightest and dimmest, as custom_channels() says, and the
// colour's. Its number on the HUD takes the text palette of the tint
// nearest it, or the game's grey one (text palette 7) for a grey
// (nearest_tint() -1): the text layer's 16 palettes have none to spare.
inline constexpr int kCustom = 6;
std::pair<int, int> custom_channels(int character);  // brightest, dimmest: the cowboy's blue and red, the Indian's red and blue
int nearest_tint(u32 rgb);
// How tint `tint` makes a pen of `character`'s (0 the cowboy, 1 the
// Indian): which of the pen's red, green and blue (0-2) each of the new
// one's is. Its own colour keeps them; another has each the brightest (the
// cowboy's blue, the Indian's red) or the dimmest. The pens of the
// character's colour it changes (its clothes), first to last: the
// cowboy's 10-14, the Indian's 0-5.
std::array<int, 3> tint_channels(int character, int tint);
std::pair<int, int> tinted_pens(int character);
// The pens of colour 0 a side's crosshair has, first to last (the
// cowboy's 0-2, the Indian's 5-7): a tint makes them as it makes that
// side's character's (tint_channels(side, tint)).
std::pair<int, int> crosshair_pens(int side);
// Players 3 to `program`'s count as they look; and as six players gives
// them at first (3 and 5 the cowboy, green and magenta; 4 and 6 the
// Indian, yellow and cyan).
std::vector<PlayerLook> six_looks(std::span<const u8> program);
PlayerLook six_look(int player);
// set_players() with players 3 on as `looks` say.
bool set_players(std::span<const u8> program, std::span<const u8> dump, int count, const std::vector<PlayerLook> &looks,
                 u32 free_from, ScriptWrites &out, std::string &error);
// `program` with the places four or six players change as the program has
// them (and no block): what the finders that know the game's code by its
// bytes look in. `program` itself with two players.
std::vector<u8> without_players(std::span<const u8> program);
// Their HUD, drawn by the block's own code: each player's block (its number
// and score, 10 letters) and players 3 to 6's lives and dynamite (7), each
// at `place`, the text RAM address its lea loads. None with two players.
struct PlayersHud {
    int player = 0;
    bool stock = false;  // lives and dynamite
    u32 place = 0;
};
std::vector<PlayersHud> players_hud(std::span<const u8> program);

// Inspect::hud() and move_hud() (bloodbro_hud.cpp).
Hud hud(std::span<const u8> program);
bool move_hud(std::span<const u8> program, int part, int row, int column, u32 free_from, ScriptWrites &out,
              std::string &error);

}  // namespace tad::bloodbro
