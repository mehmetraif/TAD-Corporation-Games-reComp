// SPDX-License-Identifier: GPL-3.0-or-later
// What the editors see of a running board: its tile graphics (where they are
// in the ROM regions and how they are laid out), the palette as it is now,
// the tilemaps in video RAM and the sprites on screen.
#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "common/types.h"
#include "video/gfx.h"

namespace tad {

// A kind of tile in the ROMs: text, background tiles, sprites...
struct GfxBank {
    std::string name;
    std::string region;     // the ROM region holding them
    gfx::Layout layout;
    u32 first = 0;          // tile `first` of the region is this bank's tile 0
    u32 count = 0;          // tiles in the bank
    u32 palette_base = 0;   // pen 0 of colour 0, in palette()
    u32 colours = 16;       // colours its tiles are drawn in, of 1 << planes pens each
    int transparent = 15;   // the pen not drawn, or -1
    bool inverted = false;  // the ROM files hold the data inverted (the region, once loaded, doesn't)
};

// A tilemap in video RAM.
struct TileLayer {
    std::string name;
    int bank = 0;  // into gfx_banks()
    int cols = 0, rows = 0;
    u32 colours = 16;  // colour values a cell holds
    // The picture's top left is this pixel of the map, as it is now (the
    // map wraps round).
    int scroll_x = 0, scroll_y = 0;
};

struct Cell {
    u32 code = 0;  // tile, within the bank
    u32 colour = 0;
};

// A sprite on screen, of w x h tiles.
struct SpriteInfo {
    int index = 0;  // in the board's sprite list
    int bank = 0;
    u32 colour = 0;
    int x = 0, y = 0;  // top left, in the picture
    int w = 1, h = 1;
    bool flip_x = false, flip_y = false;
    std::vector<u32> tiles;  // w * h codes within the bank, row by row, unflipped
    bool behind = false;     // drawn under the tile layers but the first (Blood Bros.: the foreground)
};

// The main CPU's work RAM, as 16-bit words from `base` on its bus: what the
// editor reads the game's state from (the stage, the enemies left...).
struct RamView {
    u32 base = 0;
    std::span<const u16> words;
    u8 byte(u32 address) const {
        const u32 i = (address - base) >> 1;
        if (address < base || i >= words.size()) return 0;
        return static_cast<u8>(address & 1 ? words[i] : words[i] >> 8);
    }
    // The word at an even address.
    u16 word(u32 address) const { return static_cast<u16>(byte(address) << 8 | byte(address + 1)); }
};

// What the game is doing, read from its RAM by a board that knows its game.
struct GameState {
    // The part of the game: "high scores", "title", "demo 1-1", "1-1",
    // "ending"... Empty: the board can't tell.
    std::string section;
    int scene = -1;         // in Inspect::scenes(); -1: none
    int enemies_left = -1;  // the scene's enemy gauge, -1: none
    int enemies = -1;       // ... full
    u32 script = 0;         // the step the scene's enemy script is at (SpawnStep::at), 0: none
    int script_wait = -1;   // ... the frames till it runs it (1: the next), -1: none
    bool playing = false;   // a game is on (not the attract mode)
    bool fading = false;    // the palette is fading in or out
    // The scene's intro runs (the stage's card, the fades, its name on the
    // picture): its main loop hasn't begun. Its first frames after that
    // still put the picture's text right (the scores...).
    bool intro = false;
};

// Where the game keeps what a player of its own needs (frontend::Agent):
// player 1's lives, what keeps it from being hit, and its crosshair.
struct PlayAids {
    u32 lives = 0;             // a byte; 0: not known
    // While the byte at in_game isn't 0 (player 1 is in the game; 0: while
    // the byte at shield isn't), its shield_bits set and the byte at
    // shield_time kept at shield_min at least, nothing hits player 1 (as
    // just after it comes back). 0: none.
    u32 shield = 0, shield_time = 0, in_game = 0;
    u8 shield_bits = 0, shield_min = 0;
    u32 player2 = 0;           // player 2's in_game, shield and shield_time are this far on (0: none)
    // Whether player 1 (+player2: player 2) is in the game now.
    bool in(const RamView &ram, u32 on = 0) const { return shield && ram.byte(in_game ? in_game + on : shield + on) != 0; }
    u32 aim_x = 0, aim_y = 0;  // words, positions as the catalog tables have them; 0: none
    int aim_dy = 0;            // the picture's y of such a position's y is y + aim_dy
    u32 bomb = 0;              // the button (Inputs) that throws a bomb; 0: none
    int no_kill = 0;           // the hits the game gives what can't be killed; 0: none
    explicit operator bool() const { return aim_x && aim_y; }
};

// A scene's tile map in the program ROM: the cells of the top left w x h of
// a tile layer, row by row, each a word as video RAM holds it (map_word()).
struct SceneMap {
    int layer = 0;    // in Inspect::tile_layers()
    u32 address = 0;  // in the program ROM, the region "maincpu"
    int w = 16, h = 16;
    u32 lea = 0;      // the instruction of the scene's setup that has the address
};

// A number in the program ROM that the editor can change in place: `size`
// bytes (1 or 2), big-endian, at `address` in the region "maincpu". Words
// are signed.
struct RomValue {
    u32 address = 0;  // 0: none
    int size = 2;
    int value = 0;    // as the ROM has it now
    explicit operator bool() const { return address != 0; }
};

// A drop of a scene object's (the hit script's command): which reward of
// Inspect::object_drops() it gives, and on which hit.
struct ObjectDrop {
    RomValue which;  // a word of the script
    int hit = 0;     // the hits it takes till then (its hp each stage of the script)
};

// Something a scene puts on screen as it begins, from a record its setup
// routine reads: what can be shot to pieces (and a few things that can't).
// Positions are the picture's pixels: the box's centre, and half its size.
struct SceneObject {
    u32 record = 0;  // in the program ROM
    u32 slot = 0;    // where the game keeps it in work RAM
    int type = 0;
    RomValue x, y, hp, half_w, half_h;  // hp, half_w, half_h: none for what can't be hit
    int screen_dy = 0;                  // the picture's y is y.value + screen_dy
    bool tiles = false;                 // drawn in a tile layer, not as sprites
    // The editor hid it (Inspect::hide_objects()): the setup leaves its slot
    // empty. `call`: the setup's call that puts it in.
    bool hidden = false;
    u32 call = 0;
    // What can be hit: the points it gives as it's shot to pieces (a long
    // of BCD digits), the script its hits run (in the program ROM) and the
    // drops in it. A script can be shared by several objects.
    RomValue points;
    u32 script = 0;
    std::vector<ObjectDrop> drops;
};

// A step of a scene's enemy script: the game runs it from the scene's start,
// one step after another, waiting between enemies.
struct SpawnStep {
    enum class Kind { Spawn, Wait, Goto, If, End };
    u32 at = 0;  // in the program ROM
    Kind kind = Kind::End;
    std::string text;  // what it does, in words
    // Spawn: the enemy's type, the frames until the next step, and where
    // it comes in (from the data its moves start with: x and y on the
    // picture's pixels, y.value + screen_dy). Types that can take its
    // place: those the game runs with the same code.
    RomValue type, wait, x, y;
    int screen_dy = 0;
    u32 moves = 0;       // the enemy's moves, in the program ROM
    int shared = 1;      // spawns of the scene that start with these moves
    std::vector<int> alike;
    u32 target = 0;      // Goto, If: the step it goes to (`text` ends "go to")
    RomValue jump;       // ... where the program ROM has it (a long)
    RomValue value;      // If: the number it tests with (the rank, the enemies left...), if it has one
    u32 object = 0;      // If: the work RAM slot of the object it looks at
    std::vector<u32> reads;  // If: the work RAM bytes it tests (Inspect::ram_names() says what they are)
    // Spawn: the editor hid it (Inspect::edit_script()): the game waits as
    // it would after it, and sends nothing in.
    bool hidden = false;
    // Spawn: its type runs its moves with the routine most enemies share,
    // which can go on with moves elsewhere: so the editor can give it moves
    // of its own (a copy of its first, then on to the rest). Other types
    // read their moves their own way.
    bool own_moves = false;
};

// What a scene's routine of each frame makes fall, read from its code: a
// block that runs once, when the scene's enemies are all beaten or when
// `trigger` is done (bit 1 of its slot's +1), and no more once its first
// slot falls (bit 2). Slots are work RAM's.
struct SceneFall {
    enum class Kind {
        Sprite,    // the sprite sinks, shaking, a frame and a y at a time (Blood Bros.: 6164)
        PutTiles,  // its tiles are put in, then the foreground sinks, shaking, its rows going (6206)
        Tiles,     // the same without the tiles (625a)
    };
    struct Start {
        u32 slot = 0;
        u32 record = 0;  // how it falls, in the program ROM
        Kind kind = Kind::Sprite;
    };
    u32 at = 0;                                // the block, in the program ROM
    u32 trigger = 0;                           // 0: the scene's end only
    std::vector<Start> starts;
    std::vector<u32> removed;                  // slots it frees (a tile object's cells stay)
    std::vector<std::pair<u32, u32>> cleared;  // slot, script: the cells the script's first step writes go to 0, the slot freed
    std::vector<std::pair<u32, int>> steps;    // slot, how many steps of its script it runs
};

// A scene of the game (one screen of a stage), as its program ROM defines
// it. Addresses are the program ROM's (the 68000's).
struct SceneInfo {
    std::string name;         // "1-1"
    int enemies = 0;          // the enemy gauge: how many to beat (0: the scene ends at once)
    RomValue gauge;           // ... in the program ROM
    int left = 0, right = 0;  // the players walk between these x
    u32 entry = 0;            // the scene's entry in the scene table
    u32 setup = 0;            // the routine that sets the scene up
    std::vector<SceneMap> maps;  // a layer without one keeps the scene before's
    std::vector<SceneObject> objects;
    int id = 0;                  // as the game has it: 0x23 is 2-3
    // Where the game's own tables (colours, stage start, rank) have the
    // scene: its place in them, or for a scene the editor added
    // (add_scene()), that of the scene it was made from. The same as its
    // place in scenes() till a scene is added before it.
    int look = -1;
    bool added = false;
    bool card = false;     // a stage's card shows before it (that of the stage of its look), in a game
    u32 colours = 0;       // its colours in the program ROM (0x600 bytes; 0: not found)
    u32 script = 0;              // its enemy script's first step
    std::vector<SpawnStep> steps;  // ... and every step it can get to, in address order
    u32 routine = 0;               // the routine it runs each frame
    std::vector<SceneFall> falls;  // ... and what that makes fall
};

// A step of a scene's enemy script as an edit lays it out
// (ScriptEdit::order): one of the script's (SpawnStep::at), or a new one.
struct ScriptItem {
    u32 at = 0;               // a step of the script; 0: a new one
    std::vector<u8> bytes;    // a new step, as it is written (an If or a go to ends with where it goes, which...)
    u32 target = 0;           // ... is this step of the script (its address); 0: the step after it
};

// A change to a scene's enemy script that doesn't fit where it is
// (Inspect::edit_script()): the spawns (SpawnStep::at) to hide, to show
// again, and to copy (the copy comes in with it, a little to the right);
// and the steps in a new order, with new ones among them and those left
// out taken away (none: as they are, in address order).
struct ScriptEdit {
    std::vector<u32> hide, show, copy;
    std::vector<ScriptItem> order = {};
    // A copy of the script, written apart: each spawn with moves of its own
    // (its first move, then on to the rest), nothing pointed at it and the
    // script as it was (ScriptWrites::moved: where each step's copy is).
    bool fresh = false;
};

// What Inspect::edit_script() writes to the program ROM (the region
// "maincpu"), and where the script's steps went.
struct ScriptWrites {
    struct Write {
        u32 address = 0;
        std::vector<u8> bytes;
    };
    std::vector<Write> writes;
    std::vector<std::pair<u32, u32>> moved;  // a step's address before, after
    std::vector<u32> copies;                 // the copies' steps
    std::vector<u32> added;                  // the new steps (ScriptEdit::order), in its order
};

// Something on screen that can hit or be hit, as the game has it in work RAM
// now: its box on the picture's pixels (centre and half size).
// A main CPU write to work RAM while tracing (Inspect::trace_writes), and
// where in the program ROM its value was read from just before, if it was:
// a move from a ROM table, or an instruction's immediate operand.
struct TracedWrite {
    u32 address = 0;  // on the main CPU's bus
    int size = 1;     // 1 or 2 bytes
    u32 value = 0;
    u32 rom = 0;  // in the region "maincpu"; valid if `found`
    bool found = false;
    bool immediate = false;
    // The long on top of the stack as it was written: where the routine
    // that wrote it returns to, if it was called (0: not known).
    u32 returns_to = 0;
};
using WriteTrace = std::function<void(const TracedWrite &)>;

// Where a game keeps things that move, in work RAM: `count` slots of
// `stride` bytes from `base`, each with its type at +0 (0: free).
struct SlotTable {
    std::string name;
    u32 base = 0, stride = 0;
    int count = 0;
    // The field whose first value comes from what sent the slot's thing in
    // (an enemy's moves, in the ROM), or -1.
    int origin = -1;
    // The table's own things have types 1 to types - 1; above, what they
    // turn into (a blast, say).
    int types = 256;
    // Its types are multiples of this (a type indexes a table of longs, say).
    int type_step = 1;
    // How the game shows a thing of it shot down, for the timeline to see
    // frame by frame: a byte of work RAM that changes in the frame it is
    // (0: none known), and the slot's move byte taking one of `dying`.
    u32 kills = 0;
    int move = -1;
    std::vector<u8> dying;
    // The slot's byte of hits left (-1: none): a hit takes from it, and
    // puts the byte `flash` up (to count down as it flashes; -1: none).
    int hits = -1, flash = -1;
    // Its look and place (as CatalogTable has them; -1: none): a trace keeps
    // each value they took, for the editor to play its animation and draw
    // where it went.
    int frame = -1, attr = -1, x = -1, y = -1;
};

// A slot table for the editor's database of the game's things: what its
// slots hold, and which fields have a thing's look and numbers (offsets in
// the slot; -1: none). Frame and attribute are as frame_sprites() takes
// them, the position in whole pixels (words), hits a byte, points a long of
// BCD digits.
struct CatalogTable {
    enum class Holds {
        Enemies,  // enemies, people, animals, and effects (no box)
        Shots,    // the players' shots
        Thrown,   // what enemies fire or throw
        Falling,  // what drops and falls
    };
    std::string name;
    Holds holds = Holds::Enemies;
    u32 base = 0, stride = 0;
    int count = 0;
    int player = 0;  // Shots: whose (0: the first)
    int frame = -1, attr = -1, x = -1, y = -1, hits = -1, points = -1, half_w = -1, half_h = -1;
    int box_up = -1;  // a word: the box's centre is this far above y
    int damage = -1;  // what one takes off what it hits
    int origin = -1;  // as SlotTable::origin: where it came from (an enemy's moves)
};

// Something the game has that a database scan doesn't meet in play
// (Inspect::catalog_extras()): seen by playing a scene with the program
// ROM patched, or only told of.
struct CatalogExtra {
    std::string name, about;
    std::string address;  // where the program ROM has it, as text
    int scene = -1;       // the scene to play to see it, patched (-1: nothing to play)
    std::vector<std::pair<u32, std::vector<u8>>> patches;  // program ROM bytes, for that play only
    int table = 0, type = 0;  // what the play shows (in catalog_tables())
    u32 spare = 0;            // an enemy slot the scan's one-hit aid leaves alone (0: none)
    bool in_play = false;     // the game has it in play (a scan only misses it)
    std::string text;         // a string, as the ROM has it now (0xff: _)
};

// What a field of a table's slots is.
struct SlotField {
    const char *name = nullptr;  // nullptr: not known
    // 4: a long, this word and the next (the game writes it in halves);
    // 0: as written.
    int size = 0;
    enum class Shown { Number, Hex, Fixed, Bcd } shown = Shown::Number;  // Fixed: 16.16 pixels
    const char *about = nullptr;
};

// Where the palette's colours are kept, so the editor can change them in
// the ROMs.
struct PaletteSource {
    enum class Kind {
        None,
        // Palette RAM of xBGR 4-4-4 words (Inspect::palette_words()), pen i
        // at `address` + 2i on the main CPU's bus. The program fills it from
        // tables of the same words in the region `region` (big-endian), or
        // a word at a time with `move.w #colour, address`.
        Program,
        // PROMs in the region `region`: pen i's red, green and blue are the
        // low 4 bits of the bytes at i, i + green and i + blue, each giving
        // the level levels[bits] (0-255).
        Proms,
    };
    Kind kind = Kind::None;
    std::string region;
    u32 address = 0;
    u32 green = 0, blue = 0;
    u8 levels[16] = {};
};

struct LiveObject {
    enum class Kind { Enemy, Object };
    Kind kind = Kind::Enemy;
    u32 slot = 0;
    int type = 0;
    int x = 0, y = 0, half_w = 0, half_h = 0;
    int hp = 0;
    bool broken = false;  // shot to pieces, going
};

// A place in work RAM the board knows: `size` bytes at `address` (big-
// endian), what it is, and more on it.
struct RamName {
    u32 address = 0;
    int size = 1;
    const char *name = "";
    const char *about = "";
    bool number = false;  // a count (shown in decimal), not bits
};

// An enemy on screen now, one that can be hit or not, and the bounds of its
// picture on the picture's pixels: its frame's sprites where it is.
struct LivePicture {
    u32 slot = 0;
    int type = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // x0 == x1: no picture (none drawn now)
    int x = 0, y = 0;  // where it is, as a spawn has it (SpawnStep::x, y + screen_dy)
    std::vector<SpriteInfo> parts;  // its frame's sprites, where they are in the picture
};

// An enemy that came in during a frame: its slot, and the step of the
// scene's enemy script it came in from (0: none found, as for one another
// enemy sent in).
struct Birth {
    u32 slot = 0;
    u32 step = 0;
};

// One of a scene's objects as the game's code has it (Inspect::
// object_looks), read from the program, not from the game as it runs: as
// the scene's setup puts it on screen, then as each step of its script
// leaves it (a step a hit). A tile object is the cells of its area in the
// layer its script writes, from the map the setup copies there, the whole
// area each time; a sprite object is its frames. As sprites where the
// picture has them, the first on top.
// What falls with it (SceneInfo::falls) is in `play`: the pictures to play,
// as the game's frames have it.
struct LookFrame {
    std::vector<SpriteInfo> sprites;
    int frames = 1;  // how long it shows, in the game's frames
};
struct ObjectLook {
    int layer = -1;  // a tile object's layer in tile_layers(); -1: sprites
    std::vector<std::vector<SpriteInfo>> states;  // [0]: as set up; then each look a step changes it to
    // To play: each state a while, then its fall, frame by frame, with what
    // falls or goes with it; empty when it has one state and doesn't fall.
    std::vector<LookFrame> play;
    bool falls = false;
    std::vector<u32> with;  // the records of the scene's objects that fall or go when it does
    u32 lead = 0;           // the record of the object whose fall takes this one along; 0: none
};

// A sound of the sound program, by the code the main CPU asks for it with:
// music, or an effect of the FM chip or of the sample chip; how many of the
// program's channels it takes, and its priority over the sounds playing.
// `calls`: where in the program ROM the game asks for it (none: never).
struct SoundInfo {
    enum class Kind { Music, Fm, Samples };
    int code = 0;
    Kind kind = Kind::Fm;
    int channels = 0;
    int priority = 0;
    std::vector<u32> calls;
};

// A sample of the sample chip's ROM: its number and its bytes [start, end].
struct SampleInfo {
    int number = 0;
    u32 start = 0, end = 0;
};

// A demo of the attract mode (Inspect::demos()): a scene played from
// controls recorded on the PCB, the game set as the demo sets it.
struct DemoInfo {
    int scene = -1;      // its place in scenes() (-1: not one of them)
    int difficulty = 3;  // as the demo forces it: 0 Easy, 1 Normal, 2 Hard, 3 Very hard
    u32 data = 0;        // its controls in the program ROM: (input, frames) words, input ffff ends
    u32 bytes = 0;       // ... with the end
    int frames = 0;      // how long it plays
    bool own = false;    // recorded in the editor: its data is in the editor's demo block
};

// A demo as Inspect::edit_demos() writes it: one of demos() (by its data)
// or one just recorded (its data).
struct DemoEdit {
    int scene = 0;
    int difficulty = 3;
    u32 data = 0;            // demos()'s, or 0 and...
    std::vector<u8> inputs;  // ... these: (input, frames) words with the end
};

// A fade of the palette (Inspect::fades()): from black to the colours (in)
// or from them to black (out), a step at a time: each channel of each
// colour 1 nearer (4 bits a channel: 15 steps at most). As the game has
// them, through grey first (each colour as bright as its brightest channel).
struct Fade {
    bool grey = true;    // through grey first
    int grey_every = 1;  // frames a step of the grey part takes: 1, 2, 4, 8 or 16
    int every = 1;       // ... of the rest (to the colours, or to black)
    bool cut = false;    // no fade: the colours (or black) at once
    bool operator==(const Fade &) const = default;
};
// One of the game's fade routines: what calls it calls it once a frame till
// it's over.
struct FadeRoutine {
    u32 routine = 0;
    std::string name;       // "Fade in"...
    bool in = true;         // in from black, or out to it
    Fade fade, game;        // as it is now, as the game has it
    std::vector<u32> calls; // the calls of it (jsr), with fades of their own or not
};
// A call of a fade routine with a fade of its own.
struct FadeCall {
    u32 at = 0;       // the jsr
    u32 routine = 0;  // FadeRoutine::routine
    Fade fade;
    bool operator==(const FadeCall &) const = default;
};
struct Fades {
    std::vector<FadeRoutine> routines;  // empty: not found
    std::vector<FadeCall> own;          // the calls with fades of their own
    // The fade of the call at `at` (of FadeRoutine routines[k]): its own,
    // or its routine's.
    const Fade *of(u32 at) const {
        for (const FadeCall &c : own)
            if (c.at == at) return &c.fade;
        for (const FadeRoutine &r : routines)
            for (u32 c : r.calls)
                if (c == at) return &r.fade;
        return nullptr;
    }
};

// A screen of the attract mode, in the order they come (Inspect::attract()).
struct AttractStep {
    int screen = 0;    // as the game has it in RAM while it shows (its number)
    u32 routine = 0;   // what shows it
    std::string name;  // "High scores"...
    u32 fade_in = 0, fade_out = 0;  // its calls of the fades (Fades), 0: none
};
struct Attract {
    std::vector<AttractStep> steps;    // empty: not found
    std::vector<AttractStep> screens;  // every screen the game has, as its own loop has them
    // The notice screen's hidden parts: -1 not found, 0 off (as the game
    // has them), 1 on. The scene select comes with the coin counts when
    // player 1 holds up, right and both buttons as the screen begins; the
    // FBI's "Winners don't use drugs" shows after. Each fades in with a
    // call of its own (0: none); they fade out with the notice's.
    int select = -1, fbi = -1;
    u32 select_fade = 0, fbi_fade = 0;
    // The scene select's controls: what's held as the notice begins (the
    // controls' word, inverted: player 1 in the low byte, 2 in the high;
    // up 1, down 2, left 4, right 8, button 1 10, 2 20, 3 40), and the bit
    // of player 1's byte whose press goes to the next scene, and to the one
    // before. -1: not found.
    int select_hold = -1, select_next = -1, select_back = -1;
};

// A number of the game's flow (GameFlow) that the editor can change in the
// program ROM: the same number at each place in `at` (both players' code...).
struct FlowValue {
    std::string name;          // "frames it stays"
    std::vector<RomValue> at;  // where the ROM has it; the first is the one shown
    std::string about;
    bool hex = false;          // shown in hex: a sound's code, a count in BCD
    bool sound = false;        // a sound's code (Inspect::sounds()): it can be played
    int min = 0, max = 255;
};
// A step of what the game runs through: a screen, a fade, a part of a scene.
struct FlowStep {
    std::string name;
    std::string about;
    u32 fade_in = 0, fade_out = 0;  // its calls of the fades (Fades), 0: none
    std::vector<FlowValue> values;
    int frames = -1;  // the frames it takes as the ROM has it now, its fades not counted; -1: as it's played
};
// The game from the coin to its end (Inspect::game_flow()), around the
// attract mode (Attract): how a game begins, each scene's steps (its
// stage's card, its fades, the play, its end), what comes when the
// players are out, and the end of the game after the last scene.
struct GameFlow {
    std::vector<FlowStep> start;                // from the start button to the first scene
    std::vector<std::vector<FlowStep>> scenes;  // each scene's (Inspect::scenes()), in the order they come
    std::vector<FlowStep> over;                 // the players out: the name entry, game over
    std::vector<FlowStep> ending;               // after the last scene
    // The ending's variants, by who finished the game, and how to see one:
    // a new game at the last scene, then bytes of work RAM written as its
    // play begins, each (the byte & keep) | set: the scene cleared with
    // those players in (and the others' objects gone).
    struct Write {
        u32 address = 0;
        u8 keep = 0, set = 0;
    };
    struct Ending {
        std::string name, about;
        std::vector<Write> writes;
    };
    std::vector<Ending> endings;
    explicit operator bool() const { return !scenes.empty(); }
};

// The high score table the game begins with (Inspect::high_scores()), as
// its program ROM has it: the best first. A game puts a score that beats
// the last into it, in its place, and the player gives it a name.
struct HighScore {
    u32 score = 0;     // as the game shows it (0 to 99999999)
    std::string name;  // 3 letters
    int area = 0;      // the scene it got to, as SceneInfo::id (0x13: 1-3); `all` past the last
    bool operator==(const HighScore &) const = default;
};
struct HighScores {
    std::vector<HighScore> entries;  // empty: not known
    int all = -1;                    // the area of a score that got to the end ("ALL")
    std::string letters;             // what a name can have
};

// A tool for testing the game that its code has and never runs, or runs
// only after a hidden code (Inspect::debug_tools()), with the editor's
// patch that reaches it.
struct DebugTool {
    std::string name, about;
    std::vector<std::pair<std::string, std::string>> controls;  // a control, what it does
    // The controls held together that go in and that leave (the timeline's
    // lanes: start1, p1_b1, p1_up ...); none: it's always on.
    std::vector<std::string> enter, leave;
    bool found = false;  // the program has it, and the places the patch needs
    bool on = false;     // the patch is in
};

// What a scene puts in as it begins to be shot about for rewards
// (Inspect::bonus_cans(); Blood Bros.: the can, type 38). A gunshot kicks
// it up; every few of them it gives a reward: its `first` the first time,
// its `later` from then on.
struct BonusReward {
    int item = 0;              // the falling thing's type it gives
    int points = 0;            // what that is worth (0: an item to pick up)
    std::vector<u32> frames;   // its animation's pictures
    // The routine that makes it, and where it has the item and the points
    // (a long of BCD digits; none for an item that gives none).
    u32 routine = 0;
    RomValue item_rom, points_rom;
    std::string what;          // what picking it up does
};
struct BonusCan {
    int scene = 0;          // in scenes()
    int x = 0, y = 0;       // where it is put (the slot's x and y, 0-255)
    int depth = 0;          // its draw order: the higher, the nearer
    int attr = 0;           // the sprite attribute word (frame_sprites())
    int first = 0, later = 0;  // in BonusCans::rewards
};
struct BonusCans {
    bool found = false;
    int type = 0;                 // its slot's type
    int most = 0;                 // cans a scene can have
    std::vector<u32> frames;      // its animation's pictures
    std::vector<BonusReward> rewards;
    std::vector<BonusCan> cans;   // by scene
    std::vector<bool> own;        // by scene in scenes(): it has cans of its own (an added scene has its source's)
};

// How each player looks (Inspect::player_looks()): whose animations it
// plays, the character's (Blood Bros.: each player has a character of its
// own, drawn in its own colour), and the colour its sprites take.
struct PlayerLook {
    int character = 0;  // whose animations: 0 player 1's, 1 player 2's; -1 mixed (the ROM edited otherwise)
    int colour = 0;     // its sprites' colour, 0-15; past the program's own players, an index in PlayerLooks::tints
    // Past the program's own players, with colour tints.size(): a colour
    // of its own (PlayerLooks::custom), 0xRGB, 4 bits a channel.
    u32 rgb = 0;
    bool operator==(const PlayerLook &) const = default;
};
struct PlayerLooks {
    bool found = false;
    std::vector<PlayerLook> players;  // as the ROM has them now (Blood Bros.: 2, 4 or 6)
    std::vector<PlayerLook> game;     // as the dump has them (players 3 on: as four or six players begin)
    std::vector<u32> frames;          // each character's first frame (frame_sprites()), standing
    std::vector<std::string> tints;   // the colours of the players past the program's own two
    // How the game colours those players: of each character's colour
    // (game[character].colour), the pens a tint changes, first to last; and
    // for each tint and character, which of a pen's red, green and blue
    // (0-2) each of the tinted pen's is.
    std::array<std::pair<int, int>, 2> tinted_pens{};
    std::vector<std::array<std::array<int, 3>, 2>> tint_channels;  // [tint][character]
    // Each side's crosshair (player 1's, player 2's: the side's, whatever
    // character plays it): its animation's frames (frame_sprites(), in
    // colour 0; Blood Bros. shows each 8 frames, round and round), and the
    // pens of colour 0 a tint changes in it, as it changes the character of
    // that side's (tint_channels[tint][side]).
    std::vector<std::vector<u32>> crosshairs;
    std::array<std::pair<int, int>, 2> crosshair_pens{};
    // Whether those players can have a colour of their own past the tints
    // (PlayerLook::rgb): each tinted pen's red, green and blue then
    // custom_channel() of the pen's brightest and dimmest channel (0 red, 1
    // green, 2 blue), as each character (or side, for the crosshair) has
    // them, and the colour's own (the tints are the colours with each 0 or
    // 15).
    bool custom = false;
    std::array<std::pair<int, int>, 2> custom_channels{};  // [character]: brightest, dimmest
};

// A channel (0-15) of a pen in a colour of a player's own
// (PlayerLooks::custom): the pen's dimmest channel `low` plus `share`
// fifteenths of how much its brightest `high` is over it, rounded.
inline u32 custom_channel(u32 high, u32 low, u32 share) { return high < low ? low : low + ((high - low) * share + 7) / 15; }

// A string the program prints with its text printer (Inspect::texts()). Its
// bytes: 00-0f set the colour of the characters after them, any other is a
// character (its tile in the text bank), up to an end mark (not in them).
struct TextString {
    u32 address = 0;              // its first byte, in the program ROM
    std::vector<u8> bytes;        // as the ROM has it now
    std::vector<u32> used_at;     // the instructions that point at it
    // Where the text RAM has its first character, in characters (-1: where
    // the last text printed ended).
    int row = -1, column = -1;
    // The instruction that loads where it goes (its long, at place + 2, is
    // the text RAM's address): what move_text() changes. 0: none the editor
    // can change (it goes where the last text ended, or is put there some
    // other way).
    u32 place = 0;
    int room = 0;                 // bytes it can have where it is
    bool movable = false;         // a longer one can go into free space (each pointer at it changes)
    std::string what;             // what it is (a table's entry...), or empty
};

// A font in a bank of tiles (Inspect::fonts()): `count` tiles from `first`,
// in letters of w x h tiles each, numbered across rows or down columns.
struct TextFont {
    std::string name;
    int bank = 0;        // into gfx_banks()
    u32 first = 0, count = 0;
    int w = 1, h = 1;
    bool columns = false;
    std::vector<int> order;  // if not empty: the tile at each place of a letter, row by row (from its first)
    std::string letters;     // what its letters are, in order, as words
};

// A piece of a sprite frame: a sprite of w x h tiles (numbered down each
// column from `tile`) at (dx, dy) from the object's place, in `colour`
// (or-ed with the object's).
struct FramePiece {
    int dx = 0, dy = 0, w = 1, h = 1;
    u32 tile = 0;
    int colour = 0;
    bool flip_x = false, flip_y = false, behind = false;
    u16 attr_bits = 0, tile_bits = 0;  // the words' other bits, kept as they are
};
// A frame of the game's animations (Inspect::sprite_frames()): the pieces
// at `record`, which the table's long at `entry` points at.
struct SpriteFrame {
    u32 number = 0;
    u32 entry = 0, record = 0, bytes = 0;
    std::vector<FramePiece> pieces;  // none: it draws nothing
    int shared = 1;                  // frames with the same record
};
// An animation list (Inspect::animations()): the frames an object shows one
// after another, and what comes after its last.
struct AnimationList {
    u32 address = 0;
    std::vector<u32> frames;
    int loop = -1;    // the frame it goes back to; -1: it stops on its last; -2: back to `loop_to`, outside it
    u32 loop_to = 0;
    int colour = 0;   // the colour the game's debug viewer shows it in
};

// A part of the game's HUD on the text layer (a score, the lives, ...): a
// box of `w` by `h` characters at `row`, `column`. The program has it at
// `places`: longs, each the text RAM address of a cell of the box, that
// move with it.
struct HudPart {
    std::string name, about;
    std::vector<u32> places;
    int row = 0, column = 0, w = 1, h = 1;
};
struct Hud {
    int columns = 32, first_row = 0, last_row = 31;  // the text layer's rows on screen
    int cell = 8;                                     // pixels a character
    std::vector<HudPart> parts;
};

// The sound board on its own, from its reset: it plays what it is asked for
// as the game asks for it.
class SoundTest {
public:
    virtual ~SoundTest() = default;
    virtual void play(int code) = 0;
    // Runs on for `seconds`, the audio going to audio().
    virtual void run(double seconds) = 0;
    virtual std::vector<s16> &audio() = 0;  // at rate(); the caller takes it
    virtual int rate() const = 0;
};

// Native mode: a ROM region a mod can grow past the PCB's, to `size` bytes
// (the growth reads as 0xff), which only these programs run.
struct NativeRoom {
    std::string region;
    u32 size = 0;
    std::string what;  // what the room is for
};

class Inspect {
public:
    virtual ~Inspect() = default;

    // The regions native mode grows, and to what (empty: the board has none).
    virtual std::vector<NativeRoom> native_room() const { return {}; }

    virtual std::vector<GfxBank> gfx_banks() const = 0;
    // XRGB8888 of every pen, as the palette is now.
    virtual std::vector<u32> palette() const = 0;
    // The graphics regions were edited: decode them again.
    virtual void graphics_changed() = 0;
    // A region that holds no bank's tiles was edited (the program, say): the
    // board looks at it again, its graphics as they were. graphics_changed()
    // does this too.
    virtual void bytes_changed() { graphics_changed(); }
    // One tile of a bank (gfx_banks()) was edited and nothing else: decode
    // it alone. False if the board doesn't (graphics_changed() then).
    virtual bool tile_changed(int bank, u32 code) {
        (void)bank, (void)code;
        return false;
    }

    virtual std::vector<TileLayer> tile_layers() const = 0;
    virtual Cell cell(int layer, int col, int row) const = 0;
    virtual void set_cell(int layer, int col, int row, const Cell &cell) = 0;

    virtual std::vector<SpriteInfo> sprites() const = 0;

    // The layers the picture is drawn from, back to front, and the ones the
    // editor hides (bit n: layer n). Only the picture changes: the game runs
    // the same. Hidden layers show from the next frame drawn.
    virtual std::vector<std::string> layers() const { return {}; }
    virtual void set_hidden_layers(u32 mask) { (void)mask; }
    // The editor's: the sprites of enemies (LivePicture::slot) drawn or not.
    // `only`: no sprite but those of the enemies in `slots`; else all but
    // theirs (none in `slots`: all, as the game draws them). As for hidden
    // layers, only the picture changes, from the next frame drawn.
    virtual void set_enemy_sprites(const std::vector<u32> &slots, bool only) { (void)slots, (void)only; }

    // Where palette()'s colours come from, and (Program) the palette RAM's
    // words as they are now.
    virtual PaletteSource palette_source() const { return {}; }
    virtual std::vector<u16> palette_words() const { return {}; }

    // The main CPU's work RAM (no video RAM), if the board shows it.
    virtual RamView work_ram() const { return {}; }
    // Writes a byte of it, between frames, as the game would (a cheat, a
    // test). False: not in it, or the board doesn't let it be written.
    virtual bool poke(u32 address, u8 value) {
        (void)address;
        (void)value;
        return false;
    }

    // What the game is doing now, and its scenes, for boards that know
    // their game (empty otherwise).
    virtual GameState game_state() const { return {}; }
    // The places in work RAM the board knows, in address order.
    virtual std::vector<RamName> ram_names() const { return {}; }
    // The scenes stay as they are until the board looks at its ROMs again
    // (graphics_changed()).
    virtual const std::vector<SceneInfo> &scenes() const {
        static const std::vector<SceneInfo> none;
        return none;
    }
    // Makes the next game started begin at scene `scene` of scenes() (0: as
    // the game does). It changes the game: a timeline has to run again.
    virtual void set_start_scene(int scene) { (void)scene; }
    virtual int start_scene() const { return 0; }
    // The writes to the program ROM that make scenes()[scene]'s enemy
    // script as `edit` says: the board writes the script again, whole, into
    // free space (0xff bytes from `free_from` on) and points the scene at
    // it, so it runs on the PCB too. False, with why in `error`, when it
    // can't.
    // Hides objects of scenes()[scene] (SceneObject::record) and shows
    // hidden ones again, in a copy of the program ROM: the bytes to write.
    // The setup's call that puts them in goes through a few instructions in
    // the free space from `free_from`, which leave a hidden one's slot
    // empty. False, and why: it can't.
    virtual bool hide_objects(int scene, const std::vector<u32> &hide, const std::vector<u32> &show, u32 free_from,
                              ScriptWrites &out, std::string &error) const {
        (void)scene, (void)hide, (void)show, (void)free_from, (void)out;
        error = "This board can't hide objects.";
        return false;
    }
    virtual bool edit_script(int scene, const ScriptEdit &edit, u32 free_from, ScriptWrites &out,
                             std::string &error) const {
        (void)scene, (void)edit, (void)free_from, (void)out;
        error = "This game's enemy scripts aren't known.";
        return false;
    }
    // The writes to the program ROM that put a new scene right after
    // scenes()[scene], so the game plays it next: a copy of it (its setup,
    // and its enemy script with moves of its own), or (empty) one that
    // looks as it does (its maps, objects and colours) with no enemies, its
    // script a stop and its gauge 0. It has the scene's id, colours, rank
    // and bosses' gauge (and a copy its gauge); no stage title before it. In free space from
    // `free_from`, so it runs on the PCB too. False, and why: it can't.
    virtual bool add_scene(int scene, bool empty, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)scene, (void)empty, (void)free_from, (void)out;
        error = "This game's scenes aren't known.";
        return false;
    }
    // The writes that make the game play scenes()[order[0]], then
    // scenes()[order[1]]... (those not in it: not at all); in the free space.
    virtual bool arrange_scenes(const std::vector<int> &order, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)order, (void)free_from, (void)out;
        error = "This game's scenes aren't known.";
        return false;
    }
    // ... that show (or not) a stage's card before scenes()[scene]
    // (SceneInfo::card).
    virtual bool set_stage_card(int scene, bool card, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)scene, (void)card, (void)free_from, (void)out;
        error = "This game's scenes aren't known.";
        return false;
    }
    // ... that give scenes()[scene] the map at `map` on `layer` (0: a copy
    // of its own of the one it has, in the free space).
    virtual bool set_scene_map(int scene, int layer, u32 map, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)scene, (void)layer, (void)map, (void)free_from, (void)out;
        error = "This game's scenes aren't known.";
        return false;
    }
    // ... that give scenes()[scene] the colours at `colours`
    // (SceneInfo::colours; 0: a copy of its own of those it has).
    virtual bool set_scene_colours(int scene, u32 colours, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)scene, (void)colours, (void)free_from, (void)out;
        error = "This game's scenes aren't known.";
        return false;
    }
    // The writes to the program ROM that move scenes()[scene].objects
    // [object], a tile object (SceneObject::tiles), dx, dy pixels on the
    // screen, to the nearest whole cells: its cells in the map of its layer
    // (the scene's, or the one an earlier scene left there), its box and
    // the place its script writes; the cells it goes over take the place it
    // leaves, so moving it back puts all as it was. From `program` (the
    // program ROM as it was before a drag, say), the whole map each time.
    virtual bool move_tile_object(int scene, int object, int dx, int dy, std::span<const u8> program,
                                  ScriptWrites &out, std::string &error) const {
        (void)scene, (void)object, (void)dx, (void)dy, (void)program, (void)out;
        error = "This game's tile objects aren't known.";
        return false;
    }
    // What can hit or be hit on screen now.
    virtual std::vector<LiveObject> live_objects() const { return {}; }
    // The enemies on screen now and where their pictures are.
    virtual std::vector<LivePicture> enemy_pictures() const { return {}; }
    // Called before each frame the timeline runs; after it, births() are
    // the enemies that came in during it.
    virtual void before_frame() {}
    virtual std::vector<Birth> births() const { return {}; }
    // The objects of scenes()[scene], one for each (empty: not known).
    virtual std::vector<ObjectLook> object_looks(int scene) const {
        (void)scene;
        return {};
    }
    // The palette as scenes()[scene]'s setup sets it, as palette() has it
    // (empty: not known).
    virtual std::vector<u32> scene_palette(int scene) const {
        (void)scene;
        return {};
    }
    // The slot tables, and what a field of a table's slots is.
    virtual std::vector<SlotTable> slot_tables() const { return {}; }
    // Where in work RAM the game puts the points something gives (a long of
    // BCD digits, copied from its slot) just before adding them to a
    // player's score: the write says what gave them (0: not known).
    virtual u32 points_given() const { return 0; }
    // The tables the editor's database plays the scenes to look in.
    virtual std::vector<CatalogTable> catalog_tables() const { return {}; }
    // What a scan doesn't meet in play: never sent, too seldom, or not used.
    virtual std::vector<CatalogExtra> catalog_extras() const { return {}; }
    virtual PlayAids play_aids() const { return {}; }
    virtual SlotField slot_field(int table, int offset) const {
        (void)table;
        (void)offset;
        return {};
    }
    // A frame of the game's own animations, as the sprites it puts around
    // its slot's position (0, 0) with the attribute word `attr`.
    virtual std::vector<SpriteInfo> frame_sprites(u32 frame, u32 attr) const {
        (void)frame;
        (void)attr;
        return {};
    }
    // Calls `fn` for each main CPU write to [from, to) on its bus, with the
    // ROM bytes its value came from. While tracing, the board interprets the
    // program instead of running native code (whose immediates are in the
    // code, not read from the ROM). An empty `fn` stops tracing.
    virtual void trace_writes(u32 from, u32 to, WriteTrace fn) {
        (void)from;
        (void)to;
        (void)fn;
    }
    // Where a cell's word is on the main CPU's bus (0: not known), so a
    // write traced there (trace_writes) is the cell's.
    virtual u32 cell_address(int layer, int col, int row) const {
        (void)layer;
        (void)col;
        (void)row;
        return 0;
    }
    // A cell as a scene map holds it (the word video RAM has for it).
    virtual u16 map_word(int layer, const Cell &cell) const {
        (void)layer;
        (void)cell;
        return 0;
    }

    // The sound program's sounds, read from the sound ROM, and the sample
    // chip's samples.
    virtual std::vector<SoundInfo> sounds() const { return {}; }
    virtual std::vector<SampleInfo> samples() const { return {}; }
    // Sample `number` played once; `rate` gets its sample rate.
    virtual std::vector<s16> sample_audio(int number, int &rate) const {
        (void)number;
        rate = 0;
        return {};
    }
    // A sound board of its own, from the ROMs as they are now (none: the
    // board has no sound test).
    virtual std::unique_ptr<SoundTest> sound_test() const { return nullptr; }

    // The attract mode's demos, in the order they play.
    virtual std::vector<DemoInfo> demos() const { return {}; }
    // The writes to the program ROM that make the demos `demos`, in that
    // order: the game picks them through a table in free space (from
    // `free_from`) that has each one's scene and difficulty, with the data
    // of those recorded in the editor. False, and why: it can't.
    virtual bool edit_demos(const std::vector<DemoEdit> &demos, u32 free_from, ScriptWrites &out,
                            std::string &error) const {
        (void)demos, (void)free_from, (void)out;
        error = "This game's demos aren't known.";
        return false;
    }
    // Records a demo of scenes()[scene] (-1: back to the game as it is): from
    // reset, the game goes straight to a demo of it at `difficulty`, the
    // demo's controls the ones played, which the game's own recorder keeps
    // in work RAM. It changes the game: a timeline has to run again.
    virtual bool record_demo(int scene, int difficulty) {
        (void)scene, (void)difficulty;
        return false;
    }
    virtual int recording_demo() const { return -1; }  // the scene; -1: none
    // What it has recorded by now, as demo data ((input, frames) words with
    // the end); `full`: its room in RAM is used up. Empty: nothing yet.
    virtual std::vector<u8> recorded_demo(bool *full = nullptr) const {
        if (full) *full = false;
        return {};
    }
    // The attract mode's screens, and the writes that make them `flow`.
    virtual Attract attract() const { return {}; }
    virtual bool edit_attract(const Attract &flow, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)flow, (void)free_from, (void)out;
        error = "This game's attract mode isn't known.";
        return false;
    }
    // The fades of the palette, and the writes that make them `fades`:
    // each routine's fade, and the calls with fades of their own (through
    // copies of the routine in free space, from `free_from`).
    virtual Fades fades() const { return {}; }
    virtual bool edit_fades(const Fades &fades, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)fades, (void)free_from, (void)out;
        error = "This game's fades aren't known.";
        return false;
    }
    // The game around its scenes: the steps, with the numbers the editor
    // can change in place (RomValue) and the fades' calls.
    virtual GameFlow game_flow() const { return {}; }
    // The high score table it begins with, and the writes that make it
    // `entries` (in place: the same count).
    virtual HighScores high_scores() const { return {}; }
    virtual bool edit_high_scores(const std::vector<HighScore> &entries, ScriptWrites &out, std::string &error) const {
        (void)entries, (void)out;
        error = "This game's high scores aren't known.";
        return false;
    }
    // The tools for testing the game that its code has but never runs (or
    // runs only after a hidden code), and the writes that put in the
    // patches reaching those `on` asks for (in debug_tools()'s order: in
    // free space, from `free_from`) and take out the others.
    virtual std::vector<DebugTool> debug_tools() const { return {}; }
    virtual bool set_debug_tools(const std::vector<bool> &on, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)on, (void)free_from, (void)out;
        error = "This game's debug tools aren't known.";
        return false;
    }
    // Four or six players (two or three pairs: player 1's side, player 2's
    // side) where the game can have them (nullopt: it can't): how many the
    // program has (2: its own), and the writes that make it `count` (in
    // native mode's room, from `free_from`; `dump` as player_looks() has it).
    virtual std::optional<int> players() const { return std::nullopt; }
    virtual bool set_players(int count, std::span<const u8> dump, u32 free_from, ScriptWrites &out,
                             std::string &error) const {
        (void)count, (void)dump, (void)free_from, (void)out;
        error = "This game can't have more players.";
        return false;
    }
    // How the players look; and the writes that make them look as `looks`
    // say. The places are found in `dump`, the program as dumped (empty:
    // the program as it is now), which edits don't move. What they change
    // past the program's own places goes in its room from `free_from`.
    virtual PlayerLooks player_looks(std::span<const u8> dump) const {
        (void)dump;
        return {};
    }
    virtual bool set_player_looks(std::span<const u8> dump, const std::vector<PlayerLook> &looks, u32 free_from,
                                  ScriptWrites &out, std::string &error) const {
        (void)dump, (void)looks, (void)free_from, (void)out;
        error = "This game's players aren't known.";
        return false;
    }
    // The scenes' bonus cans; and the writes that give them `cans` (the
    // first of a scene in the game's own table, the others in a block in
    // free space, from `free_from`).
    virtual BonusCans bonus_cans() const { return {}; }
    // What a scene object's drop (ObjectDrop::which) can give: the game's
    // table of them, in order.
    virtual std::vector<BonusReward> object_drops() const { return {}; }
    virtual bool set_bonus_cans(const std::vector<BonusCan> &cans, u32 free_from, ScriptWrites &out,
                                std::string &error) const {
        (void)cans, (void)free_from, (void)out;
        error = "This game's bonus cans aren't known.";
        return false;
    }
    // The strings the program prints, by address, and the fonts the text
    // bank has.
    virtual std::vector<TextString> texts() const { return {}; }
    virtual std::vector<TextFont> fonts() const { return {}; }
    // The writes that make texts()'s string at `address` hold `bytes` (no
    // end mark): where it is when they fit its room, else a copy in free
    // space (from `free_from`), each pointer at it moved there. False, and
    // why: it can't.
    virtual bool edit_text(u32 address, const std::vector<u8> &bytes, u32 free_from, ScriptWrites &out,
                           std::string &error) const {
        (void)address, (void)bytes, (void)free_from, (void)out;
        error = "This game's texts aren't known.";
        return false;
    }
    // The text at `address` (one of texts(), with a place) printed from
    // `row`, `column` of the text RAM on: the long at its place changed. Every
    // text that place puts there moves with it.
    virtual bool move_text(u32 address, int row, int column, ScriptWrites &out, std::string &error) const {
        (void)address, (void)row, (void)column, (void)out;
        error = "This game's texts can't be moved.";
        return false;
    }
    // The sprite frames, and the writes that give frame `number` these
    // pieces: where it is when they fit (and no other frame shares it), else
    // a copy in free space (from `free_from`) the table points at.
    virtual std::vector<SpriteFrame> sprite_frames() const { return {}; }
    virtual bool edit_frame(u32 number, const std::vector<FramePiece> &pieces, u32 free_from, ScriptWrites &out,
                            std::string &error) const {
        (void)number, (void)pieces, (void)free_from, (void)out;
        error = "This game's frames aren't known.";
        return false;
    }
    // The animation lists, and the writes that make animations()'s list
    // `index` show `frames` and go back to `loop` (as AnimationList::loop),
    // where it is: no longer than it was.
    virtual std::vector<AnimationList> animations() const { return {}; }
    virtual bool edit_animation(int index, const std::vector<u32> &frames, int loop, ScriptWrites &out,
                                std::string &error) const {
        (void)index, (void)frames, (void)loop, (void)out;
        error = "This game's animations aren't known.";
        return false;
    }
    // The HUD's parts, and the writes that move hud()'s part `part` to
    // `row`, `column` (code it needs from `free_from` in the program ROM).
    // False, and why: it can't go there.
    virtual Hud hud() const { return {}; }
    virtual bool move_hud(int part, int row, int column, u32 free_from, ScriptWrites &out, std::string &error) const {
        (void)part, (void)row, (void)column, (void)free_from, (void)out;
        error = "This game's HUD isn't known.";
        return false;
    }
};

}  // namespace tad
