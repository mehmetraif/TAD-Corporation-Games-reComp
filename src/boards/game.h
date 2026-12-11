// SPDX-License-Identifier: GPL-3.0-or-later
// What a frontend sees of a running game, whatever board plays it.
#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

#include "common/state.h"
#include "common/types.h"
#include "romset/romset.h"

namespace tad {

class Inspect;

// Controls held this frame. Bits of Inputs::player[n].
enum Control : u32 {
    kUp = 1u << 0,
    kDown = 1u << 1,
    kLeft = 1u << 2,
    kRight = 1u << 3,
    kButton1 = 1u << 4,
    kButton2 = 1u << 5,
    kButton3 = 1u << 6,
    kStart = 1u << 7,
    kCoin = 1u << 8,
};

// Players the controls go to: the boards' two, and more for a mod that
// plays more (Blood Bros.' native mode).
constexpr int kMostPlayers = 6;

struct Inputs {
    u32 player[kMostPlayers] = {};
    bool service = false;
    // Trackball movement since the last frame (trackball cabinets).
    int trackball_x[2] = {};
    int trackball_y[2] = {};

    // Member by member: the padding after `service` isn't the state.
    // Players 1 and 2 only, as the states saved before there were more: a
    // board that reads the others saves them itself.
    void state(State &s) {
        s(player[0]);
        s(player[1]);
        s(service);
        s(trackball_x);
        s(trackball_y);
    }
};

struct VideoInfo {
    int width = 0;
    int height = 0;
    double refresh_hz = 60.0;
    double aspect = 4.0 / 3.0;  // of the visible picture on the cabinet's monitor
};

struct DipChoice {
    std::string label;
    u32 value;
};

struct DipSetting {
    std::string name;
    u32 mask;
    u32 default_value;
    std::vector<DipChoice> choices;
};

class Game {
public:
    virtual ~Game() = default;

    virtual void reset() = 0;
    // Emulates one video frame.
    virtual void run_frame(const Inputs &in) = 0;

    // The last frame drawn, XRGB8888, video().width x video().height.
    virtual const u32 *frame() const = 0;
    // Whether run_frame() draws its picture. It does unless told not to,
    // for frames run only to get to a later one (fast forward, the editor's
    // timeline on its way to a frame): frame() then stays the last picture
    // drawn. The game, its sound and its state are the same either way.
    void set_drawing(bool on) { drawing_ = on; }
    bool drawing() const { return drawing_; }
    virtual VideoInfo video() const = 0;

    // Mono samples produced by the last run_frame(), at audio_rate() Hz.
    virtual const std::vector<s16> &audio() const = 0;
    virtual int audio_rate() const = 0;

    virtual const std::vector<DipSetting> &dip_settings() const = 0;
    virtual u32 dips() const = 0;
    virtual void set_dips(u32 value) = 0;

    // Whether the cabinet has trackballs (Inputs::trackball_x/y) rather than joysticks.
    virtual bool uses_trackball() const { return false; }

    // Non-volatile state to keep between runs (none on boards without it).
    virtual std::vector<u8> save_nvram() const { return {}; }
    virtual void load_nvram(std::span<const u8>) {}

    // The board's graphics, video RAM and sprites, for the editors.
    virtual Inspect *inspect() { return nullptr; }

    // The machine's state between frames: CPUs, RAM, chips, timing. Not the
    // last frame's picture and sound (the next frame makes them again), nor
    // the DIP switches. load_state() takes a state this game saved; it
    // fails, changing nothing, on any other. For the editor's timeline and
    // save states; false on a board that has none.
    bool save_state(std::vector<u8> &out) {
        if (!has_state()) return false;
        out.clear();
        State s(out);
        s.tag(state_tag("TADS"));
        s.tag(kStateVersion);
        state(s);
        return true;
    }
    bool load_state(std::span<const u8> in) {
        std::vector<u8> now;
        if (!save_state(now) || now.size() != in.size()) return false;
        if (restore(in)) return true;
        restore(now);
        return false;
    }

protected:
    static constexpr u32 kStateVersion = 2;
    virtual bool has_state() const { return false; }
    // Lists the board's state, for saving and restoring (common/state.h).
    virtual void state(State &s) { (void)s; }

private:
    bool drawing_ = true;

    bool restore(std::span<const u8> in) {
        State s(in);
        s.tag(state_tag("TADS"));
        s.tag(kStateVersion);
        state(s);
        return s.ok() && s.left() == 0;
    }
};

}  // namespace tad
