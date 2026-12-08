// SPDX-License-Identifier: GPL-3.0-or-later
// The editor's database of the game's things: enemies, people and animals,
// items, weapons and the scenes' objects, each with how it looks and moves.
// The things that come and go are found by playing every scene from its
// start, in a game of its own on a thread of its own (the editor's game
// runs on): a coin, start, then firing about, watching the board's catalog
// tables (Inspect::catalog_tables) for what comes into their slots. The
// scenes' objects are read from the program. No UI here.
#pragma once

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "boards/inspect.h"
#include "romset/romset.h"

namespace tad::editor {

// A frame of an animation, and the frames it stays on screen.
struct AnimStep {
    u32 frame = 0, attr = 0;
    int frames = 1;
};

struct CatalogEntry {
    enum class Kind {
        Enemy,   // can be shot down for points
        Npc,     // people and animals: shots don't take it down, or it gives nothing
        Item,    // what falls and can be picked up
        Weapon,  // the players' shots, and what enemies fire or throw
        Effect,  // smoke, blasts, blood: nothing to hit
    };
    Kind kind = Kind::Enemy;
    int table = 0;  // in Inspect::catalog_tables()
    int type = 0;   // its slot's type
    struct Came {
        int lives = 0;     // the times it came
        int scripted = 0;  // of them, sent in by the scene's enemy script
    };
    Came came;                    // in all
    std::map<int, Came> scenes;  // by scene (in Inspect::scenes())
    int hits = -1;        // the hits it takes (-1: the table has none)
    int points = 0;       // given for it, at most
    int half_w = 0, half_h = 0;  // its box, at most
    std::set<int> damage;        // Weapons: what it takes off what it hits
    std::set<int> sent_by;       // Weapons, items: types of the enemies nearest where it came in
    // As it moved in its longest life, until it was first hit; the palette
    // then.
    std::vector<AnimStep> animation;
    std::vector<u32> palette;
    int extra = -1;  // seen in the play of Catalog::extras[extra], patched
};

// An object of a scene as the game's code has it (Inspect::object_looks):
// one of the records its setup loads, as it puts it on screen and then as
// each step of its script leaves it. A tile object is its whole area of
// the one layer it's in; a sprite object its frames. The first sprite of a
// state is on top.
struct CatalogObject {
    int scene = 0;
    SceneObject object;  // as the scene has it
    int layer = -1;      // a tile object's layer in Inspect::tile_layers(); -1: sprites
    std::vector<std::vector<SpriteInfo>> states;  // [0]: as set up; none: nothing to show
    std::vector<LookFrame> play;                  // its states, then how it falls (ObjectLook::play)
    bool falls = false;
    std::vector<u32> with;                        // records of what falls or goes with it
    u32 lead = 0;                                 // the record of what takes it along when it falls
    std::vector<u32> palette;                     // XRGB, as the scene's setup sets it
    int count = 1;                                // objects of the scene that are the same
};

// The objects of scenes()[scene], from the program (no game played): those
// that are the same (kind, hits, box, looks) counted once.
std::vector<CatalogObject> scene_objects(const Inspect &ins, int scene);

struct Catalog {
    std::vector<CatalogTable> tables;
    std::vector<CatalogEntry> entries;  // by table, then type
    // What a scan doesn't meet in play (Inspect::catalog_extras()), and by
    // each, what its patched play showed (no animation: nothing).
    std::vector<CatalogExtra> extras;
    std::vector<CatalogEntry> seen;
};

// What a thing of `table` is, from what was seen of it: the table says
// weapons and items; in the enemy table, no box is an effect, and no hits to
// lose (none, or 99 and more) or no points is a person or an animal.
CatalogEntry::Kind kind_of(const CatalogTable &table, const CatalogEntry &e);

// Stage `stage` of a scene's name ("2-3": "2"), for grouping.
std::string stage_of(const std::string &scene_name);

class CatalogScan {
public:
    // Plays every scene of `set` (copied) with frontend::Agent, till it's
    // cleared or for `frames` frames once it's on; then the scenes of the
    // extras that have one, patched, till what they show has come and gone.
    explicit CatalogScan(const romset::LoadedSet &set, int frames = 12000);
    ~CatalogScan();  // stops it
    CatalogScan(const CatalogScan &) = delete;
    CatalogScan &operator=(const CatalogScan &) = delete;

    int scenes() const { return scenes_; }  // to play (0 until known)
    int done() const { return done_; }      // played
    bool finished() const { return finished_; }
    // Why it couldn't play, once finished (empty: it did).
    std::string error() const;
    // What it found, once finished.
    Catalog take();

private:
    void run();

    romset::LoadedSet set_;
    int frames_;
    std::atomic<int> scenes_{0}, done_{0};
    std::atomic<bool> finished_{false}, stop_{false};
    mutable std::mutex mutex_;
    std::string error_;
    Catalog result_;
    std::thread thread_;
};

}  // namespace tad::editor
