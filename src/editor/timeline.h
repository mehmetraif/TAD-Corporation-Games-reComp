// SPDX-License-Identifier: GPL-3.0-or-later
// The editor's timeline: the game from reset as a run of frames, each with
// the controls held in it. Going to any frame restores the nearest snapshot
// (a save state, every kInterval frames) and runs the frames after it with
// their inputs, so the game is the same every time. Editing the inputs (a
// coin, a button held longer) runs the game again from that frame.
//
// Keyframes are the frames where the controls change: a coin drops, a
// button is pressed or let go. On boards that know their game, the frames
// run are also cut into sections (the title, a demo, scene 1-2...), each
// with a picture. No UI here.
#pragma once

#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "boards/game.h"
#include "boards/inspect.h"

namespace tad::editor {

// A control on the timeline: one lane.
struct Lane {
    const char *name;  // as --press spells it: coin1, p1_b1...
    int player;        // 0 to 5 (kMostPlayers); -1 for the service button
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

// A part of the game, as the board tells it (Inspect::game_state()): the
// frames [start, end).
struct Section {
    int start = 0, end = 0;
    std::string name;
    int scene = -1;  // in Inspect::scenes(), or -1
};

// An enemy's time in its slot (Inspect::slot_tables()[0]), as the frames
// ran: from the frame it came in to the frame it went, or became something
// else (SlotTable::types).
struct EnemyLife {
    int slot = 0;   // in the table
    int type = 0;
    int first = 0;  // the frame it came in
    int last = -1;  // the frame it went; -1: still in, as far as the frames ran
    u32 step = 0;   // the step of the scene's enemy script that sent it in (0: none known)
    int died = -1;  // the frame it was shot down (SlotTable::kills; -1: it wasn't)
    std::vector<int> hits;  // the frames it was hit in (SlotTable::hits went down), before that
};

// What the board said of a frame when it ran.
struct FrameState {
    u16 section = 0xffff;  // index into Timeline::section_names(); ffff: none
    u8 enemies_left = 0xff, enemies = 0xff;  // ff: none
    s8 scene = -1;
    u32 script = 0;  // GameState::script
    bool fading = false;  // GameState::fading
    bool intro = false;   // GameState::intro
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
    // with `live`, which then become the timeline's. Where nothing is played
    // from here to its end (after a reset, say), a control held in `live`
    // cuts it here: what is played from then on is recorded.
    void advance(const Inputs &live);
    // Whether a control is held on any frame from `f` to the end.
    bool played_from(int f) const;
    // Goes to `f` frames since reset.
    void seek(int f) { seek_toward(f, std::numeric_limits<int>::max()); }
    // The same a part at a time: runs no more than `frames` frames toward f
    // (from the snapshot before it, or on from here), so that a long run
    // can be spread over the editor's frames. True once at f, and the frame
    // there up to date (stale() false). The game draws the last frame run
    // (Game::frame() is the picture of where the timeline is) and the frames
    // whose picture is kept (thumbnail(), section_picture()); the frames on
    // the way aren't drawn.
    bool seek_toward(int f, int frames);
    // A timeline run for what the game does and not for how it looks (a
    // trace's own copy): no frame is drawn and no picture kept.
    void set_pictures(bool on) { pictures_ = on; }
    // How many frames seek(f) runs from here.
    int frames_to(int f) const;
    // Edits (set(), move(), cut(), redraw()) run the frames they change
    // again at once, unless the caller runs them later: then they leave
    // stale() set (and current() where it was, though past length() after a
    // cut) for seek_toward() to run them, a part at a time.
    void run_edits_later(bool on) { later_ = on; }
    // Runs the next frame on the timeline, as seek() would (with the shield
    // and the writes to RAM): what a trace of its frames sees is what it
    // plays (trace_slots()).
    void step() { run(inputs(current_), true); }
    // Throws away the inputs from `f` on: the game goes on from there with
    // what you play.
    void cut(int f);
    // Drops every snapshot (the DIP switches changed, say).
    void invalidate() { invalidate_from(0); }
    // The game changes from frame f on (its program ROM was edited): the
    // frames after f run again when gone to. What they did (the sections)
    // stays shown until then (from old_from() on), and the picture stays as
    // it is: seek(current()) runs it again.
    void changed_from(int f);
    // A frame already run is out of date (its inputs or the game changed).
    bool stale() const { return stale_; }
    // What the frames from here on did is from before the game changed
    // (INT_MAX: none is).
    int old_from() const { return old_from_; }
    // Runs the frame on screen again, for a picture drawn differently (the
    // editor hid a layer).
    void redraw() {
        if (current_ == 0) return;
        stale_ = true;
        rerun(current_);
    }
    // The same, later: the picture is out of date (the graphics were
    // edited), and seek(current()) runs the frame again.
    void picture_changed() {
        if (current_ > 0) stale_ = true;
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

    // The sections of the frames run since their inputs last changed (none
    // if the board can't tell), and what the board said of frame f.
    std::vector<Section> sections() const;
    const FrameState *state_at(int f) const {
        return f >= 0 && f < static_cast<int>(frame_states_.size()) && frame_states_[static_cast<size_t>(f)].section != 0xffff
                   ? &frame_states_[static_cast<size_t>(f)]
                   : nullptr;
    }
    const std::vector<std::string> &section_names() const { return section_names_; }
    // A section's picture: the game kSectionPicture frames into it.
    static constexpr int kSectionPicture = 45;
    const std::vector<u32> *section_picture(int start) const;

    // A small picture of the frame at each keyframe, taken as the game runs
    // through it (kThumbW x kThumbH, XRGB8888).
    static constexpr int kThumbW = 64, kThumbH = 56;
    const std::vector<u32> *thumbnail(int f) const;

    // The players can't be hit, every frame: as just after they come back
    // (Inspect::play_aids()'s shield), they blink and nothing hits them, so
    // a scene can be played through. The game changes: the frames run again.
    void set_shield(bool on);
    bool shield() const { return shield_; }

    // The DIP switches the game runs with (Game::set_dips(): the difficulty,
    // the lives...). The game changes: the frames run again.
    void set_dips(u32 value);
    u32 dips() const { return game_.dips(); }
    // As the board has them after it's made (its default settings).
    u32 default_dips() const { return default_dips_; }

    // A byte of work RAM written as frame `f` (1 on) is reached, after frame
    // f - 1 runs (Inspect::poke()): each time the game runs there it holds
    // `value` then, to see what the game does with it. The frames from f
    // run again.
    void poke(int f, u32 address, u8 value);
    // Takes back the write to `address` at f.
    void unpoke(int f, u32 address);
    // Every write: frame -> address -> value.
    const std::map<int, std::map<u32, u8>> &pokes() const { return pokes_; }

    // The step of the scene's enemy script that the enemy in `slot` at
    // frame f came in from (Inspect::births()), as frames up to f ran; 0:
    // not known.
    u32 spawn_step(u32 slot, int f) const;
    // Frame -> the enemies that came in during it.
    const std::map<int, std::vector<Birth>> &births() const { return births_; }
    // Every enemy's time in its slot, in the order they came.
    std::vector<EnemyLife> enemy_lives() const;
    // The frames run since the inputs last changed: [0, ran_to()).
    int ran_to() const { return ran_to_; }

    // A text file of the presses ("press p1_b1 120 6" and "length N"), the
    // scene new games begin at ("start-scene N", Inspect::set_start_scene),
    // "shield" when the players can't be hit (set_shield()), the DIP switches
    // when they aren't the defaults ("dips VALUE", hex; set_dips()), and the
    // writes to work RAM ("poke F ADDRESS VALUE", hex address and value;
    // poke()).
    bool save(const std::filesystem::path &path, std::string &error) const;
    bool load(const std::filesystem::path &path, std::string &error);

    // What another game of the same set (its ROMs edited the same, the same
    // start scene) needs to run this timeline's frames from `at` on: its
    // inputs, writes to RAM, shield, DIP switches and the snapshot before
    // `at`. Timeline(game, copy) is the timeline again on that game: for a
    // run on another thread (trace_slots()) while this one goes on.
    struct Copy {
        std::vector<Inputs> inputs;
        std::map<int, std::map<u32, u8>> pokes;
        bool shield = false;
        u32 dips = 0, default_dips = 0;
        int at = 0;  // the snapshot's frame
        std::vector<u8> state;
    };
    Copy copy(int at) const;
    Timeline(Game &game, Copy copy);

    // The timeline as it is (its inputs, settings and the frame on screen),
    // kept aside while another runs (a demo recorded), then put back; the
    // frames run again.
    struct Kept {
        std::vector<Inputs> inputs;
        std::map<int, std::map<u32, u8>> pokes;
        bool shield = false;
        u32 dips = 0;
        int start_scene = 0, current = 0;
    };
    Kept kept() const;
    void put_back(const Kept &k);

    // Snapshots held, and their bytes (for the status line).
    size_t snapshot_count() const { return snapshots_.size(); }
    size_t snapshot_bytes() const;

private:
    // Runs the next frame. `shown`: its picture is looked at (it is drawn);
    // otherwise it is drawn only if its picture is kept.
    void run(const Inputs &in, bool shown);
    bool picture_kept(int f) const;  // frame f, about to run, is drawn for a thumbnail or a section's picture
    int section_start(int f, u16 section) const;
    void rerun(int f) {
        if (!later_) seek(f);
    }
    void invalidate_from(int f);  // the inputs of frame f changed
    bool is_keyframe(int f) const;
    void note_state(int f);       // what the board says of frame f, just run

    Game &game_;
    std::vector<Inputs> inputs_;
    std::map<int, std::vector<u8>> snapshots_;  // frames since reset -> the state then
    // One more, of before the frame last run (the state at frame last_at_;
    // -1: none): the frame on screen runs again alone when its picture is
    // drawn differently (graphics edited, a layer hidden) or an edit begins
    // in it, not from the snapshot up to kInterval frames before it.
    std::vector<u8> last_;
    int last_at_ = -1;
    int nearest_state(int f) const;  // the frame of the latest state kept before frame f's picture
    std::map<int, std::vector<u32>> thumbnails_;
    std::vector<FrameState> frame_states_;  // of the frames run since their inputs changed
    std::vector<std::string> section_names_;
    std::map<int, std::vector<u32>> section_pictures_;  // by the section's first frame
    int current_ = 0;
    bool states_ = false;  // the game has save states
    bool stale_ = false;   // the inputs of a frame already run changed
    bool shield_ = false;  // set_shield()
    bool later_ = false;   // run_edits_later()
    bool pictures_ = true; // set_pictures()
    bool drawn_ = true;    // the frame just run was drawn
    u32 default_dips_ = 0;
    std::map<int, std::map<u32, u8>> pokes_;
    std::map<int, std::vector<Birth>> births_;  // frame -> the enemies that came in during it
    SlotTable enemies_;  // Inspect::slot_tables()[0] (count 0: none)
    int ran_to_ = 0;
    // Frame -> the enemy slots whose type changed in it: slot, the new type.
    std::map<int, std::vector<std::pair<u8, u8>>> slot_changes_;
    // Frame -> the enemy slots hit in it (kHit) or shot down (kKilled).
    enum : u8 { kHit = 1, kKilled = 2 };
    std::map<int, std::vector<std::pair<u8, u8>>> slot_events_;
    int old_from_ = std::numeric_limits<int>::max();
};

}  // namespace tad::editor
