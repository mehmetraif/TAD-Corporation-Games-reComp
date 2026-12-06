// SPDX-License-Identifier: GPL-3.0-or-later
// What a frontend sees of a running game, whatever board plays it.
#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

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

struct Inputs {
    u32 player[2] = {};
    bool service = false;
    // Trackball movement since the last frame (trackball cabinets).
    int trackball_x[2] = {};
    int trackball_y[2] = {};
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

    // The last frame, XRGB8888, video().width x video().height.
    virtual const u32 *frame() const = 0;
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
};

}  // namespace tad
