// SPDX-License-Identifier: GPL-3.0-or-later
// Control names, as settings files and the headless runner's --press spell them.
#pragma once

#include <string_view>

#include "boards/game.h"

namespace tad::frontend {

// "p1_up", "p2_b3", "coin1", "start2", "service": sets the control in `in`.
// Players 1 to 6 (kMostPlayers). False for a name it doesn't know.
inline bool press(Inputs &in, std::string_view name) {
    const auto player = [](char c) { return c >= '1' && c < '1' + kMostPlayers ? c - '1' : -1; };
    if (name == "service") {
        in.service = true;
        return true;
    }
    if (name.size() == 5 && name.substr(0, 4) == "coin" && player(name[4]) >= 0) {
        in.player[player(name[4])] |= kCoin;
        return true;
    }
    if (name.size() == 6 && name.substr(0, 5) == "start" && player(name[5]) >= 0) {
        in.player[player(name[5])] |= kStart;
        return true;
    }
    if (name.size() < 4 || name[0] != 'p' || player(name[1]) < 0 || name[2] != '_') return false;
    u32 &p = in.player[player(name[1])];
    const std::string_view c = name.substr(3);
    if (c == "up") p |= kUp;
    else if (c == "down") p |= kDown;
    else if (c == "left") p |= kLeft;
    else if (c == "right") p |= kRight;
    else if (c == "b1") p |= kButton1;
    else if (c == "b2") p |= kButton2;
    else if (c == "b3") p |= kButton3;
    else if (c == "start") p |= kStart;
    else if (c == "coin") p |= kCoin;
    else return false;
    return true;
}

}  // namespace tad::frontend
