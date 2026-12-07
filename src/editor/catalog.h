// SPDX-License-Identifier: GPL-3.0-or-later
// The editor's database of the game's things: enemies, people and animals,
// items, weapons and the scenes' objects, each with how it looks and moves.
// It's found by playing every scene from its start, in a game of its own on
// a thread of its own (the editor's game runs on): a coin, start, then
// firing about, watching the board's catalog tables (Inspect::
// catalog_tables) for what comes into their slots. No UI here.
#pragma once

#include <atomic>
#include <functional>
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
};

// An object a scene puts on screen, whole, as it was once the scene was
// on: the scene's objects it's made of (a building, its railing and posts,
// what shows through its windows) and its look as sprites, where the
// picture had them: the frames as the game draws them and the cells of the
// tile layers, as one picture. The first is on top.
struct CatalogObject {
    int scene = 0;
    std::vector<SceneObject> parts;   // as the scene has them
    std::vector<SpriteInfo> sprites;  // none: nothing of its own shows (a box over the backdrop)
    std::vector<u32> palette;         // XRGB, as it was
    int count = 1;                    // objects of the scene that look the same
};

// A tile's pens, as the ROMs have them now.
using TilePens = std::function<void(int bank, u32 code, u8 *pens)>;

// The objects of scenes()[scene] whole, as the game has them now
// (Inspect::object_looks): each one's frame or cells, and a piece mostly
// within a bigger one joined to it (a building's railing, what shows
// through its windows). Objects that look the same are counted once.
std::vector<CatalogObject> scene_objects(const Inspect &ins, int scene, const TilePens &pens);

struct Catalog {
    std::vector<CatalogTable> tables;
    std::vector<CatalogEntry> entries;  // by table, then type
    std::vector<CatalogObject> objects;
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
    // cleared or for `frames` frames once it's on.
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
