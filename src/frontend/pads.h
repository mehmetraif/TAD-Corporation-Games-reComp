// SPDX-License-Identifier: GPL-3.0-or-later
// Gamepads (SDL3), as tadrecomp and tadedit read them: each pad a player's
// (1 to 6), its buttons as a settings file's [gamepad1] to [gamepad6] name
// them (as OSD/OS writes them, for 1 to 4: SDL gamepad button names, or
// lefttrigger/righttrigger, or none), the player of each kind of pad from
// [controllers]. Players 3 to 6 play only where the game has them.
#pragma once

#include <SDL3/SDL.h>

#include <string>
#include <vector>

#include "boards/game.h"
#include "frontend/options.h"

namespace tad::frontend {

class Pads {
public:
    // The players pads go to: as many as a game can have (OSD/OS has
    // sections for 4; 5 and 6 get the same defaults).
    static constexpr int kPlayers = kMostPlayers;

    ~Pads();
    // The actions of each player's pads ([gamepadN]), the defaults where
    // `ini` has none: with `fill`, written into it. True: something was
    // filled in.
    bool load(Ini &ini, bool fill);
    void added(SDL_JoystickID id);
    void removed(SDL_JoystickID id);
    // What the pads hold, added to `in`. With `trackball`, each pad's right
    // stick rolls its player's trackball.
    void read(Inputs &in, bool trackball) const;
    // Whether one pad holds its Coin and its Start together (the way out
    // of a game with a pad alone, held for a while: see sdl_main.cpp).
    bool coin_and_start() const;
    // The pads in: "name: player N".
    std::vector<std::string> names() const;

private:
    struct Binding {
        u32 control = 0;
        SDL_GamepadButton button = SDL_GAMEPAD_BUTTON_INVALID;
        SDL_GamepadAxis axis = SDL_GAMEPAD_AXIS_INVALID;
    };
    struct Pad {
        SDL_Gamepad *pad = nullptr;
        SDL_JoystickID id = 0;
        int player = 0;
        std::string guid;
        int nth = 1;  // among the open pads of its kind: 1, 2... ([controllers]'s "<guid>-2")
    };
    Ini ini_;  // its [controllers]
    std::vector<Binding> bindings_[kPlayers];
    std::vector<Pad> pads_;
};

}  // namespace tad::frontend
