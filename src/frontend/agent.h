// SPDX-License-Identifier: GPL-3.0-or-later
// A player of its own, for player 1, on boards that show where their game
// keeps what it needs (Inspect::play_aids, catalog_tables): when no game is
// on, it puts in a coin and starts; in a game, it aims at the nearest enemy
// it can kill and fires, and throws a bomb now and then. With its aids,
// after each frame enemies have one hit left at most (bosses too) and
// player 1 keeps its lives and nothing hits it: enough to see the game
// through to its ending.
// It's for finding code (--cover) and the game's things (the editor's
// database), not for play.
//
// Not every slot's hits field counts hits: some things keep a count of
// their own there. A thing whose field reads 0 as it comes is left alone
// for the rest of its life, and one the agent has aimed at for a while to
// no end until its hits change.
#pragma once

#include <functional>
#include <vector>

#include "boards/game.h"
#include "boards/inspect.h"

namespace tad::frontend {

class Agent {
public:
    struct Aids {
        bool one_hit = true;  // enemies have one hit left at most
        bool lives = true;    // player 1 keeps the lives it began with
        bool shield = true;   // nothing hits player 1
    };
    explicit Agent(Game &game) : Agent(game, Aids{}) {}
    Agent(Game &game, Aids aids);

    // The board shows what the agent needs.
    bool usable() const { return ins_ && aids_ && enemies_.count > 0; }
    // Inputs for the next frame.
    Inputs inputs();
    // After the frame: the aids. `leave(slot)`: an enemy slot to leave as it
    // is for now (one still being read).
    void after_frame(const std::function<bool(u32 slot)> &leave = {});
    // The game's ending has been on.
    bool ended() const { return ended_; }
    // Coins: none once the ending has been on (the attract mode then runs).
    bool stop_at_ending = false;

private:
    struct Slot {  // what's in an enemy slot, while it's the same thing
        int type = 0, age = 0;
        int hits = -1;     // as last read
        bool aid = true;   // its field counts hits
        int aimed = 0;     // frames aimed at with its hits as they are
        bool skip = false;  // aimed at to no end, its hits as they are
    };
    bool killable(const Slot &s) const;

    Game &game_;
    Inspect *ins_;
    Aids aid_;
    PlayAids aids_;
    CatalogTable enemies_;
    std::vector<Slot> slots_;
    int target_ = -1;  // the slot aimed at
    int frame_ = 0, idle_ = 0;
    int lives_ = 0;  // as the game began
    bool ended_ = false;
};

}  // namespace tad::frontend
