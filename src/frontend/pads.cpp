// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/pads.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace tad::frontend {

namespace {

const std::pair<const char *, const char *> kDefaultPad[] = {
    {"b1", "a"}, {"b2", "b"}, {"b3", "x"}, {"coin", "back"}, {"start", "start"},
};

std::string pad_guid(SDL_JoystickID id) {
    char buf[64];
    SDL_GUIDToString(SDL_GetGamepadGUIDForID(id), buf, sizeof buf);
    std::string s = buf;
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

Pads::~Pads() {
    for (Pad &p : pads_) SDL_CloseGamepad(p.pad);
}

bool Pads::load(Ini &ini, bool fill) {
    bool filled = false;
    const std::pair<const char *, u32> actions[] = {
        {"b1", kButton1}, {"b2", kButton2}, {"b3", kButton3}, {"coin", kCoin}, {"start", kStart}};
    for (int p = 0; p < kPlayers; ++p) {
        const std::string sec = "gamepad" + std::to_string(p + 1);
        bindings_[p].clear();
        for (const auto &[action, control] : actions) {
            std::string name;
            if (ini.has(sec, action)) {
                name = ini.get(sec, action);
            } else {
                for (const auto &[k, v] : kDefaultPad)
                    if (std::string(k) == action) name = v;
                if (fill) {
                    ini.set(sec, action, name);
                    filled = true;
                }
            }
            if (name.empty() || name == "none") continue;
            Binding b{control};
            b.button = SDL_GetGamepadButtonFromString(name.c_str());
            if (b.button == SDL_GAMEPAD_BUTTON_INVALID) b.axis = SDL_GetGamepadAxisFromString(name.c_str());
            if (b.button == SDL_GAMEPAD_BUTTON_INVALID && b.axis == SDL_GAMEPAD_AXIS_INVALID) {
                std::fprintf(stderr, "warning: [%s] %s: no gamepad input named '%s'\n", sec.c_str(), action, name.c_str());
                continue;
            }
            bindings_[p].push_back(b);
        }
    }
    ini_ = Ini();
    if (const auto *c = ini.section("controllers"))
        for (const auto &[k, v] : *c) ini_.set("controllers", k, v);
    return filled;
}

void Pads::added(SDL_JoystickID id) {
    for (const Pad &p : pads_)
        if (p.id == id) return;
    SDL_Gamepad *pad = SDL_OpenGamepad(id);
    if (!pad) return;
    // The player [controllers] names for this kind of pad ("<guid>", then
    // "<guid>-2" for a second of the same kind), else the first free one.
    // A pad that comes back takes the number it left free, not the next
    // after those still open: the first of two alike is the first again.
    const std::string guid = pad_guid(id);
    int nth = 1;
    for (bool held = true; held; nth += held) {
        held = false;
        for (const Pad &p : pads_) held |= p.guid == guid && p.nth == nth;
    }
    const std::string key = nth == 1 ? guid : guid + "-" + std::to_string(nth);
    int player = -1;
    if (ini_.has("controllers", key))
        player = std::clamp(std::atoi(ini_.get("controllers", key).c_str()) - 1, 0, kPlayers - 1);
    for (int p = 0; p < kPlayers && player < 0; ++p) {
        bool taken = false;
        for (const Pad &q : pads_) taken |= q.player == p;
        if (!taken) player = p;
    }
    if (player < 0) player = 0;
    pads_.push_back({pad, id, player, guid, nth});
    std::fprintf(stderr, "gamepad %s: player %d\n", SDL_GetGamepadName(pad), player + 1);
}

void Pads::removed(SDL_JoystickID id) {
    for (auto it = pads_.begin(); it != pads_.end(); ++it)
        if (it->id == id) {
            SDL_CloseGamepad(it->pad);
            pads_.erase(it);
            return;
        }
}

void Pads::read(Inputs &in, bool trackball) const {
    constexpr float kDeadzone = 0.4f;
    for (const Pad &p : pads_) {
        u32 &c = in.player[p.player];
        if (SDL_GetGamepadButton(p.pad, SDL_GAMEPAD_BUTTON_DPAD_UP)) c |= kUp;
        if (SDL_GetGamepadButton(p.pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN)) c |= kDown;
        if (SDL_GetGamepadButton(p.pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT)) c |= kLeft;
        if (SDL_GetGamepadButton(p.pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) c |= kRight;
        const float lx = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
        const float ly = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
        if (lx < -kDeadzone) c |= kLeft;
        if (lx > kDeadzone) c |= kRight;
        if (ly < -kDeadzone) c |= kUp;
        if (ly > kDeadzone) c |= kDown;
        for (const Binding &b : bindings_[p.player]) {
            const bool on = b.button != SDL_GAMEPAD_BUTTON_INVALID ? SDL_GetGamepadButton(p.pad, b.button)
                                                                   : SDL_GetGamepadAxis(p.pad, b.axis) > 16000;
            if (on) c |= b.control;
        }
        if (trackball && p.player < static_cast<int>(std::size(in.trackball_x))) {
            // The right stick rolls the trackball (the boards have two).
            const float rx = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f;
            const float ry = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;
            if (std::fabs(rx) > 0.15f) in.trackball_x[p.player] += static_cast<int>(rx * 12);
            if (std::fabs(ry) > 0.15f) in.trackball_y[p.player] += static_cast<int>(ry * 12);
        }
    }
}

bool Pads::coin_and_start() const {
    for (const Pad &p : pads_) {
        u32 c = 0;
        for (const Binding &b : bindings_[p.player]) {
            if (b.control != kCoin && b.control != kStart) continue;
            const bool on = b.button != SDL_GAMEPAD_BUTTON_INVALID ? SDL_GetGamepadButton(p.pad, b.button)
                                                                   : SDL_GetGamepadAxis(p.pad, b.axis) > 16000;
            if (on) c |= b.control;
        }
        if (c == (kCoin | kStart)) return true;
    }
    return false;
}

std::vector<std::string> Pads::names() const {
    std::vector<std::string> out;
    for (const Pad &p : pads_) {
        const char *name = SDL_GetGamepadName(p.pad);
        out.push_back(std::string(name ? name : "gamepad") + ": player " + std::to_string(p.player + 1));
    }
    return out;
}

}  // namespace tad::frontend
