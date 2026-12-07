// SPDX-License-Identifier: GPL-3.0-or-later
// The editor's timeline: the game from reset as a run of frames, each with
// the controls held in it. Going to any frame restores the nearest snapshot
// (a save state, every kInterval frames) and runs the frames after it with
// their inputs, so the game is the same every time. Editing the inputs (a
// coin, a button held longer) runs the game again from that frame.
//
// Keyframes are the frames where the controls change: a coin drops, a
// button is pressed or let go. No UI here.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "boards/game.h"

namespace tad::editor {

// A control on the timeline: one lane.
struct Lane {
    const char *name;  // as --press spells it: coin1, p1_b1...
    int player;        // 0, 1; -1 for the service button
    u32 bit;           // in Inputs::player[player]
};
extern const std::vector<Lane> kLanes;

bool held(const Inputs &in, const Lane &lane);
void hold(Inputs &in, const Lane &lane, bool on);

// A control held from `start` for `length` frames.
struct Press {
    int lane = 0;
    int start = 0;
    int length = 0;
    int end() const { return start + length; }
};

// What the controls say of the game (from the inputs alone): the attract
// mode, with its demo, until the first coin; a credit until a start; then
// playing.
struct Phases {
    int credit = -1;   // the first coin's frame (-1: none)
    int playing = -1;  // the first start's after it
};

class Timeline {
public:
    static constexpr int kInterval = 60;  // frames between snapshots

    // Starts the game from reset, at frame 0.
    explicit Timeline(Game &game);

    // Frames with inputs on the timeline.
    int length() const { return static_cast<int>(inputs_.size()); }
    // Frames run since reset: the picture is frame current() - 1's.
    int current() const { return current_; }
    // The inputs of frame `f` (none past the end).
    Inputs inputs(int f) const;

    // Runs the next frame. On the timeline, with its inputs; at its end,
    // with `live`, which then become the timeline's.
    void advance(const Inputs &live);
    // Goes to `f` frames since reset.
    void seek(int f);
    // Throws away the inputs from `f` on: the game goes on from there with
    // what you play.
    void cut(int f);
    // Drops every snapshot (the DIP switches changed, say).
    void invalidate() { invalidate_from(0); }
    // Runs the frame on screen again, for a picture drawn differently (the
    // editor hid a layer).
    void redraw() {
        if (current_ == 0) return;
        stale_ = true;
        seek(current_);
    }

    // Holds (or lets go of) a lane's control over frames [from, to).
    void set(int lane, int from, int to, bool on);
    // The presses of a lane, in order.
    std::vector<Press> presses(int lane) const;
    // Moves a press to start at `start` (and keeps its length).
    void move(const Press &press, int start);
    void remove(const Press &press) { set(press.lane, press.start, press.end(), false); }

    // Frames where the controls change, in order.
    std::vector<int> keyframes() const;
    Phases phases() const;

    // A small picture of the frame at each keyframe, taken as the game runs
    // through it (kThumbW x kThumbH, XRGB8888).
    static constexpr int kThumbW = 64, kThumbH = 56;
    const std::vector<u32> *thumbnail(int f) const;

    // A text file of the presses ("press p1_b1 120 6" and "length N").
    bool save(const std::filesystem::path &path, std::string &error) const;
    bool load(const std::filesystem::path &path, std::string &error);

    // Snapshots held, and their bytes (for the status line).
    size_t snapshot_count() const { return snapshots_.size(); }
    size_t snapshot_bytes() const;

private:
    void run(const Inputs &in);
    void invalidate_from(int f);  // the inputs of frame f changed
    bool is_keyframe(int f) const;

    Game &game_;
    std::vector<Inputs> inputs_;
    std::map<int, std::vector<u8>> snapshots_;  // frames since reset -> the state then
    std::map<int, std::vector<u32>> thumbnails_;
    int current_ = 0;
    bool states_ = false;  // the game has save states
    bool stale_ = false;   // the inputs of a frame already run changed
};

}  // namespace tad::editor
