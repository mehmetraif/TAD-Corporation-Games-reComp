// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/timeline.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

namespace tad::editor {

const std::vector<Lane> kLanes = {
    {"coin1", 0, kCoin},    {"start1", 0, kStart},  {"p1_up", 0, kUp},      {"p1_down", 0, kDown},
    {"p1_left", 0, kLeft},  {"p1_right", 0, kRight}, {"p1_b1", 0, kButton1}, {"p1_b2", 0, kButton2},
    {"p1_b3", 0, kButton3}, {"coin2", 1, kCoin},     {"start2", 1, kStart},  {"p2_up", 1, kUp},
    {"p2_down", 1, kDown},  {"p2_left", 1, kLeft},   {"p2_right", 1, kRight}, {"p2_b1", 1, kButton1},
    {"p2_b2", 1, kButton2}, {"p2_b3", 1, kButton3},
    // Players 3 to 6: Blood Bros.'s four and six players (native mode).
    {"coin3", 2, kCoin},    {"start3", 2, kStart},  {"p3_up", 2, kUp},      {"p3_down", 2, kDown},
    {"p3_left", 2, kLeft},  {"p3_right", 2, kRight}, {"p3_b1", 2, kButton1}, {"p3_b2", 2, kButton2},
    {"p3_b3", 2, kButton3},
    {"coin4", 3, kCoin},    {"start4", 3, kStart},  {"p4_up", 3, kUp},      {"p4_down", 3, kDown},
    {"p4_left", 3, kLeft},  {"p4_right", 3, kRight}, {"p4_b1", 3, kButton1}, {"p4_b2", 3, kButton2},
    {"p4_b3", 3, kButton3},
    {"coin5", 4, kCoin},    {"start5", 4, kStart},  {"p5_up", 4, kUp},      {"p5_down", 4, kDown},
    {"p5_left", 4, kLeft},  {"p5_right", 4, kRight}, {"p5_b1", 4, kButton1}, {"p5_b2", 4, kButton2},
    {"p5_b3", 4, kButton3},
    {"coin6", 5, kCoin},    {"start6", 5, kStart},  {"p6_up", 5, kUp},      {"p6_down", 5, kDown},
    {"p6_left", 5, kLeft},  {"p6_right", 5, kRight}, {"p6_b1", 5, kButton1}, {"p6_b2", 5, kButton2},
    {"p6_b3", 5, kButton3},
    {"service", -1, 0},
};

bool held(const Inputs &in, const Lane &lane) {
    return lane.player < 0 ? in.service : (in.player[lane.player] & lane.bit) != 0;
}

void hold(Inputs &in, const Lane &lane, bool on) {
    if (lane.player < 0) in.service = on;
    else if (on) in.player[lane.player] |= lane.bit;
    else in.player[lane.player] &= ~lane.bit;
}

namespace {

bool same_controls(const Inputs &a, const Inputs &b) {
    return std::equal(std::begin(a.player), std::end(a.player), std::begin(b.player)) && a.service == b.service;
}

bool any(const Inputs &in) {
    return in.service || std::any_of(std::begin(in.player), std::end(in.player), [](u32 p) { return p != 0; });
}

// The trackballs moved.
bool rolled(const Inputs &in) {
    return in.trackball_x[0] || in.trackball_y[0] || in.trackball_x[1] || in.trackball_y[1];
}

void picture(const Game &game, std::vector<u32> &t) {
    const VideoInfo v = game.video();
    t.resize(static_cast<size_t>(Timeline::kThumbW) * Timeline::kThumbH);
    const u32 *src = game.frame();
    for (int y = 0; y < Timeline::kThumbH; ++y)
        for (int x = 0; x < Timeline::kThumbW; ++x)
            t[static_cast<size_t>(y) * Timeline::kThumbW + x] =
                src[(y * v.height / Timeline::kThumbH) * v.width + x * v.width / Timeline::kThumbW];
}

}  // namespace

Timeline::Timeline(Game &game) : game_(game), default_dips_(game.dips()) {
    if (Inspect *inspect = game_.inspect())
        if (const std::vector<SlotTable> t = inspect->slot_tables(); !t.empty() && t[0].count <= 256) enemies_ = t[0];
    game_.reset();
    std::vector<u8> state;
    states_ = game_.save_state(state);
    if (states_) snapshots_[0] = std::move(state);
}

Inputs Timeline::inputs(int f) const {
    return f >= 0 && f < length() ? inputs_[static_cast<size_t>(f)] : Inputs{};
}

bool Timeline::is_keyframe(int f) const {
    if (f < 0 || f >= length()) return false;
    return f == 0 ? any(inputs_[0]) : !same_controls(inputs_[static_cast<size_t>(f)], inputs_[static_cast<size_t>(f - 1)]);
}

void Timeline::set_shield(bool on) {
    if (on == shield_) return;
    shield_ = on;
    changed_from(0);
}

void Timeline::set_dips(u32 value) {
    if (value == game_.dips()) return;
    game_.set_dips(value);
    changed_from(0);
}

void Timeline::poke(int f, u32 address, u8 value) {
    if (f < 1) return;
    auto &at = pokes_[f];
    if (const auto it = at.find(address); it != at.end() && it->second == value) return;
    at[address] = value;
    changed_from(f - 1);
}

void Timeline::unpoke(int f, u32 address) {
    const auto it = pokes_.find(f);
    if (it == pokes_.end() || !it->second.erase(address)) return;
    if (it->second.empty()) pokes_.erase(it);
    changed_from(f - 1);
}

std::vector<EnemyLife> Timeline::enemy_lives() const {
    std::vector<EnemyLife> out;
    std::map<int, size_t> open;  // slot -> its life in out
    for (const auto &[f, changes] : slot_changes_)
        for (const auto &[slot, type] : changes) {
            if (const auto it = open.find(slot); it != open.end()) {
                out[it->second].last = f;
                open.erase(it);
            }
            if (type == 0 || type >= enemies_.types) continue;
            EnemyLife l;
            l.slot = slot;
            l.type = type;
            l.first = f;
            if (const auto b = births_.find(f); b != births_.end())
                for (const Birth &x : b->second)
                    if (x.slot == enemies_.base + enemies_.stride * slot) l.step = x.step;
            open[slot] = out.size();
            out.push_back(l);
        }
    // Hits and kills, to the life in their slot then.
    std::map<int, std::vector<size_t>> by_slot;
    for (size_t i = 0; i < out.size(); ++i) by_slot[out[i].slot].push_back(i);
    for (const auto &[f, events] : slot_events_)
        for (const auto &[slot, kind] : events) {
            const auto it = by_slot.find(slot);
            if (it == by_slot.end()) continue;
            for (const size_t i : it->second) {
                EnemyLife &l = out[i];
                if (f < l.first || (l.last >= 0 && f >= l.last)) continue;
                if (kind == kKilled && l.died < 0) l.died = f;
                else if (kind == kHit && l.died < 0) l.hits.push_back(f);
                break;
            }
        }
    return out;
}

u32 Timeline::spawn_step(u32 slot, int f) const {
    for (auto it = births_.upper_bound(f); it != births_.begin();) {
        --it;
        for (const Birth &b : it->second)
            if (b.slot == slot) return b.step;
    }
    return 0;
}

// Where the section of frame f begins, given which it is: looked for no
// further back than a section's picture is taken.
int Timeline::section_start(int f, u16 section) const {
    int start = f;
    while (start > 0 && frame_states_[static_cast<size_t>(start - 1)].section == section && f - start <= kSectionPicture)
        --start;
    return start;
}

// Before frame f runs: whether its picture is one run() keeps. A keyframe's
// thumbnail; and a section's picture, taken kSectionPicture frames into it,
// which this frame is if it is still in the section of the frame before
// (if it begins another, no picture is taken of it, and one drawn for
// nothing does no harm).
bool Timeline::picture_kept(int f) const {
    if (is_keyframe(f) && !thumbnails_.count(f)) return true;
    if (f < kSectionPicture || static_cast<size_t>(f) > frame_states_.size()) return false;
    const int start = section_start(f, frame_states_[static_cast<size_t>(f - 1)].section);
    return f - start == kSectionPicture && !section_pictures_.count(start);
}

void Timeline::run(const Inputs &in, bool shown) {
    if (states_) last_at_ = game_.save_state(last_) ? current_ : -1;
    Inspect *board = game_.inspect();
    if (board) board->before_frame();
    // The enemy slots' types before the frame, to see which change in it;
    // their moves and hits left, and the kill count, to see which are hit
    // or shot down.
    std::array<u8, 256> types{}, moves{}, hits{}, flashes{};
    int kills = -1;
    const auto slot_at = [&](int i) { return enemies_.base + enemies_.stride * static_cast<u32>(i); };
    if (board && enemies_.count) {
        const RamView ram = board->work_ram();
        for (int i = 0; i < enemies_.count; ++i) {
            types[static_cast<size_t>(i)] = ram.byte(slot_at(i));
            if (enemies_.move >= 0) moves[static_cast<size_t>(i)] = ram.byte(slot_at(i) + static_cast<u32>(enemies_.move));
            if (enemies_.hits >= 0) hits[static_cast<size_t>(i)] = ram.byte(slot_at(i) + static_cast<u32>(enemies_.hits));
            if (enemies_.flash >= 0) flashes[static_cast<size_t>(i)] = ram.byte(slot_at(i) + static_cast<u32>(enemies_.flash));
        }
        if (enemies_.kills) kills = ram.byte(enemies_.kills);
    }
    drawn_ = pictures_ && (shown || picture_kept(current_));
    game_.set_drawing(drawn_);
    game_.run_frame(in);
    game_.set_drawing(true);
    if (board) {
        std::vector<Birth> born = board->births();
        if (born.empty()) births_.erase(current_);
        else births_[current_] = std::move(born);
    }
    if (board && enemies_.count) {
        const RamView ram = board->work_ram();
        std::vector<std::pair<u8, u8>> changed;
        for (int i = 0; i < enemies_.count; ++i)
            if (const u8 now = ram.byte(enemies_.base + enemies_.stride * static_cast<u32>(i)); now != types[static_cast<size_t>(i)])
                changed.emplace_back(static_cast<u8>(i), now);
        if (changed.empty()) slot_changes_.erase(current_);
        else slot_changes_[current_] = std::move(changed);
        std::vector<std::pair<u8, u8>> events;
        const bool killed = kills >= 0 && ram.byte(enemies_.kills) != kills;
        for (int i = 0; i < enemies_.count; ++i) {
            const size_t k = static_cast<size_t>(i);
            const u8 type = ram.byte(slot_at(i));
            if (!type || type >= enemies_.types) continue;
            if (killed && enemies_.move >= 0) {
                const u8 move = ram.byte(slot_at(i) + static_cast<u32>(enemies_.move));
                if (move != moves[k] && std::find(enemies_.dying.begin(), enemies_.dying.end(), move) != enemies_.dying.end()) {
                    events.emplace_back(static_cast<u8>(i), kKilled);
                    continue;
                }
            }
            if (type == types[k] && enemies_.hits >= 0 && ram.byte(slot_at(i) + static_cast<u32>(enemies_.hits)) < hits[k] &&
                (enemies_.flash < 0 || ram.byte(slot_at(i) + static_cast<u32>(enemies_.flash)) > flashes[k]))
                events.emplace_back(static_cast<u8>(i), kHit);
        }
        if (events.empty()) slot_events_.erase(current_);
        else slot_events_[current_] = std::move(events);
    }
    // The players can't be hit: their shields' bits kept set, and their
    // time kept up, while they're about (as frontend::Agent does).
    if (Inspect *inspect = game_.inspect(); shield_ && inspect) {
        const PlayAids aids = inspect->play_aids();
        const RamView ram = inspect->work_ram();
        for (int player = 0; player < (aids.player2 ? 2 : 1); ++player) {
            const u32 on = player ? aids.player2 : 0;
            const u32 shield = aids.shield + on, time = aids.shield_time ? aids.shield_time + on : 0;
            if (!aids.in(ram, on)) continue;
            if (const u8 flags = ram.byte(shield); (flags & aids.shield_bits) != aids.shield_bits)
                inspect->poke(shield, static_cast<u8>(flags | aids.shield_bits));
            if (time && ram.byte(time) < aids.shield_min) inspect->poke(time, aids.shield_min);
        }
    }
    // The writes to work RAM as the next frame is reached.
    if (Inspect *inspect = game_.inspect(); inspect && !pokes_.empty())
        if (const auto it = pokes_.find(current_ + 1); it != pokes_.end())
            for (const auto &[address, value] : it->second) inspect->poke(address, value);
    const int f = current_++;
    ran_to_ = std::max(ran_to_, current_);
    if (states_ && current_ % kInterval == 0 && !snapshots_.count(current_)) game_.save_state(snapshots_[current_]);
    if (drawn_ && is_keyframe(f) && !thumbnails_.count(f)) picture(game_, thumbnails_[f]);
    note_state(f);
    if (f == old_from_)
        old_from_ = f + 1 < static_cast<int>(frame_states_.size()) ? f + 1 : std::numeric_limits<int>::max();
}

void Timeline::note_state(int f) {
    Inspect *inspect = game_.inspect();
    if (!inspect) return;
    const GameState g = inspect->game_state();
    if (g.section.empty()) return;
    FrameState s;
    const auto name = std::find(section_names_.begin(), section_names_.end(), g.section);
    s.section = static_cast<u16>(name - section_names_.begin());
    if (name == section_names_.end()) section_names_.push_back(g.section);
    if (g.enemies >= 0) {
        s.enemies = static_cast<u8>(std::min(g.enemies, 254));
        s.enemies_left = static_cast<u8>(std::clamp(g.enemies_left, 0, 254));
    }
    s.scene = static_cast<s8>(std::clamp(g.scene, -1, 127));
    s.script = g.script;
    s.fading = g.fading;
    s.intro = g.intro;
    if (static_cast<size_t>(f) >= frame_states_.size()) frame_states_.resize(static_cast<size_t>(f) + 1);
    frame_states_[static_cast<size_t>(f)] = s;
    // The section's picture, a little way into it.
    const int start = section_start(f, s.section);
    if (drawn_ && f - start == kSectionPicture && !section_pictures_.count(start)) picture(game_, section_pictures_[start]);
}

std::vector<Section> Timeline::sections() const {
    std::vector<Section> out;
    for (int f = 0; f < static_cast<int>(frame_states_.size()); ++f) {
        const FrameState &s = frame_states_[static_cast<size_t>(f)];
        if (s.section == 0xffff) continue;
        if (!out.empty() && out.back().end == f && out.back().name == section_names_[s.section] &&
            out.back().scene == s.scene) {
            ++out.back().end;
            continue;
        }
        out.push_back({f, f + 1, section_names_[s.section], s.scene});
    }
    return out;
}

const std::vector<u32> *Timeline::section_picture(int start) const {
    const auto it = section_pictures_.find(start);
    return it == section_pictures_.end() ? nullptr : &it->second;
}

bool Timeline::played_from(int f) const {
    for (int i = std::max(f, 0); i < length(); ++i)
        if (any(inputs_[static_cast<size_t>(i)]) || rolled(inputs_[static_cast<size_t>(i)])) return true;
    return false;
}

void Timeline::advance(const Inputs &live) {
    if (current_ < length() && (any(live) || rolled(live)) && !played_from(current_)) cut(current_);
    if (current_ >= length()) {
        // Past the end: what is played becomes the timeline.
        inputs_.resize(static_cast<size_t>(current_));
        inputs_.push_back(live);
    }
    run(inputs_[static_cast<size_t>(current_)], true);
}

Timeline::Timeline(Game &game, Copy copy)
    : game_(game), inputs_(std::move(copy.inputs)), shield_(copy.shield), default_dips_(copy.default_dips),
      pokes_(std::move(copy.pokes)) {
    game_.set_dips(copy.dips);
    game_.reset();
    std::vector<u8> state;
    states_ = game_.save_state(state);
    if (states_ && !copy.state.empty() && game_.load_state(copy.state)) {
        snapshots_[copy.at] = std::move(copy.state);
        current_ = copy.at;
    } else if (states_) {
        snapshots_[0] = std::move(state);
    }
}

Timeline::Copy Timeline::copy(int at) const {
    Copy c;
    c.inputs = inputs_;
    c.pokes = pokes_;
    c.shield = shield_;
    c.dips = game_.dips();
    c.default_dips = default_dips_;
    if (auto it = snapshots_.upper_bound(std::max(at, 0)); it != snapshots_.begin()) {
        --it;
        c.at = it->first;
        c.state = it->second;
    }
    return c;
}

// The latest state before f (at f itself only for f = 0: a frame has to run
// for its picture): a snapshot's frame, or the frame last run.
int Timeline::nearest_state(int f) const {
    const auto it = snapshots_.upper_bound(f == 0 ? 0 : f - 1);
    const int from = it == snapshots_.begin() ? 0 : std::prev(it)->first;
    return last_at_ > from && last_at_ < f ? last_at_ : from;
}

int Timeline::frames_to(int f) const {
    f = std::clamp(f, 0, std::max(length(), 0));
    if (f == current_ && !stale_) return 0;
    const int from = nearest_state(f);
    return stale_ || current_ > f || current_ < from ? f - from : f - current_;
}

bool Timeline::seek_toward(int f, int frames) {
    f = std::clamp(f, 0, std::max(length(), 0));
    if (f == current_ && !stale_) return true;
    // From the latest state before f, unless running on from here is
    // shorter.
    const int from = nearest_state(f);
    if (stale_ || current_ > f || current_ < from) {
        const auto it = snapshots_.upper_bound(f == 0 ? 0 : f - 1);
        if (from == last_at_ && game_.load_state(last_)) {
            current_ = from;
        } else if (it != snapshots_.begin() && game_.load_state(std::prev(it)->second)) {
            current_ = std::prev(it)->first;
        } else {
            game_.reset();
            current_ = 0;
        }
        stale_ = false;
    }
    // Drawn: the frame gone to, or the last of this part.
    for (; current_ < f && frames > 0; --frames) run(inputs(current_), current_ + 1 == f || frames == 1);
    return current_ == f;
}

void Timeline::invalidate_from(int f) {
    snapshots_.erase(snapshots_.upper_bound(std::max(f, 0)), snapshots_.end());
    if (last_at_ > std::max(f, 0)) last_at_ = -1;
    // A keyframe at f - 1 or f can come or go, so their pictures go too.
    thumbnails_.erase(thumbnails_.lower_bound(std::max(f - 1, 0)), thumbnails_.end());
    // What the game did from f on comes again when it runs.
    if (frame_states_.size() > static_cast<size_t>(std::max(f, 0))) frame_states_.resize(static_cast<size_t>(std::max(f, 0)));
    births_.erase(births_.lower_bound(std::max(f, 0)), births_.end());
    slot_changes_.erase(slot_changes_.lower_bound(std::max(f, 0)), slot_changes_.end());
    slot_events_.erase(slot_events_.lower_bound(std::max(f, 0)), slot_events_.end());
    ran_to_ = std::min(ran_to_, std::max(f, 0));
    section_pictures_.erase(section_pictures_.lower_bound(std::max(f - kSectionPicture, 0)), section_pictures_.end());
    if (current_ > f) stale_ = true;
    if (old_from_ >= static_cast<int>(frame_states_.size())) old_from_ = std::numeric_limits<int>::max();
}

void Timeline::changed_from(int f) {
    f = std::max(f, 0);
    snapshots_.erase(snapshots_.upper_bound(f), snapshots_.end());
    if (last_at_ > f) last_at_ = -1;
    thumbnails_.erase(thumbnails_.lower_bound(std::max(f - 1, 0)), thumbnails_.end());
    section_pictures_.erase(section_pictures_.lower_bound(std::max(f - kSectionPicture, 0)), section_pictures_.end());
    if (current_ > f) stale_ = true;
    if (f < static_cast<int>(frame_states_.size())) old_from_ = std::min(old_from_, f);
}

void Timeline::cut(int f) {
    f = std::max(f, 0);
    if (f >= length()) return;
    inputs_.resize(static_cast<size_t>(f));
    invalidate_from(f);
    rerun(std::min(current_, f));
}

void Timeline::set(int lane, int from, int to, bool on) {
    if (lane < 0 || lane >= static_cast<int>(kLanes.size())) return;
    from = std::max(from, 0);
    if (on && to > length()) inputs_.resize(static_cast<size_t>(to));
    to = std::min(to, length());
    if (from >= to) return;
    for (int f = from; f < to; ++f) hold(inputs_[static_cast<size_t>(f)], kLanes[static_cast<size_t>(lane)], on);
    invalidate_from(from);
    rerun(current_);
}

std::vector<Press> Timeline::presses(int lane) const {
    std::vector<Press> out;
    const Lane &l = kLanes[static_cast<size_t>(lane)];
    for (int f = 0; f < length();) {
        if (!held(inputs_[static_cast<size_t>(f)], l)) {
            ++f;
            continue;
        }
        Press p{lane, f, 0};
        while (f < length() && held(inputs_[static_cast<size_t>(f)], l)) ++f;
        p.length = f - p.start;
        out.push_back(p);
    }
    return out;
}

void Timeline::move(const Press &press, int start) {
    start = std::max(start, 0);
    if (start == press.start) return;
    const int at = std::min(start, press.start);
    // Both edits at once, so that the game runs again only once.
    for (int f = press.start; f < press.end() && f < length(); ++f)
        hold(inputs_[static_cast<size_t>(f)], kLanes[static_cast<size_t>(press.lane)], false);
    if (start + press.length > length()) inputs_.resize(static_cast<size_t>(start + press.length));
    for (int f = start; f < start + press.length; ++f)
        hold(inputs_[static_cast<size_t>(f)], kLanes[static_cast<size_t>(press.lane)], true);
    invalidate_from(at);
    rerun(current_);
}

std::vector<int> Timeline::keyframes() const {
    std::vector<int> out;
    for (int f = 0; f < length(); ++f)
        if (is_keyframe(f)) out.push_back(f);
    return out;
}

Phases Timeline::phases() const {
    Phases p;
    for (int f = 0; f < length(); ++f) {
        const Inputs &in = inputs_[static_cast<size_t>(f)];
        u32 any = 0;
        for (const u32 x : in.player) any |= x;
        if (p.credit < 0 && (any & kCoin)) p.credit = f;
        if (p.credit >= 0 && (any & kStart)) {
            p.playing = f;
            break;
        }
    }
    return p;
}

const std::vector<u32> *Timeline::thumbnail(int f) const {
    const auto it = thumbnails_.find(f);
    return it == thumbnails_.end() ? nullptr : &it->second;
}

size_t Timeline::snapshot_bytes() const {
    size_t n = 0;
    for (const auto &[f, s] : snapshots_) n += s.size();
    return n;
}

Timeline::Kept Timeline::kept() const {
    Kept k;
    k.inputs = inputs_;
    k.pokes = pokes_;
    k.shield = shield_;
    k.dips = game_.dips();
    if (const Inspect *inspect = game_.inspect()) k.start_scene = inspect->start_scene();
    k.current = current_;
    return k;
}

void Timeline::put_back(const Kept &k) {
    inputs_ = k.inputs;
    pokes_ = k.pokes;
    shield_ = k.shield;
    game_.set_dips(k.dips);
    if (Inspect *inspect = game_.inspect()) inspect->set_start_scene(k.start_scene);
    invalidate_from(0);
    rerun(std::min(k.current, length()));
}

bool Timeline::save(const std::filesystem::path &path, std::string &error) const {
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        error = "can't write " + path.string();
        return false;
    }
    out << "# tadedit timeline: the controls held, from reset\n";
    out << "length " << length() << "\n";
    if (const Inspect *inspect = game_.inspect(); inspect && inspect->start_scene() > 0)
        out << "start-scene " << inspect->start_scene() << "\n";
    if (shield_) out << "shield\n";
    if (game_.dips() != default_dips_) {
        // The settings that differ, for a reader.
        std::string what;
        for (const DipSetting &d : game_.dip_settings())
            if ((game_.dips() & d.mask) != (default_dips_ & d.mask))
                for (const DipChoice &c : d.choices)
                    if ((c.value & d.mask) == (game_.dips() & d.mask)) what += (what.empty() ? "" : ", ") + d.name + ": " + c.label;
        char line[32];
        std::snprintf(line, sizeof line, "dips %x", game_.dips());
        out << line << (what.empty() ? "" : "  # " + what) << "\n";
    }
    for (const auto &[f, writes] : pokes_)
        for (const auto &[address, value] : writes) {
            char line[48];
            std::snprintf(line, sizeof line, "poke %d %x %02x\n", f, address, value);
            out << line;
        }
    for (int lane = 0; lane < static_cast<int>(kLanes.size()); ++lane)
        for (const Press &p : presses(lane))
            out << "press " << kLanes[static_cast<size_t>(lane)].name << " " << p.start << " " << p.length << "\n";
    // The trackballs' movement, frame by frame.
    for (size_t f = 0; f < inputs_.size(); ++f)
        for (int p = 0; p < 2; ++p)
            if (inputs_[f].trackball_x[p] || inputs_[f].trackball_y[p])
                out << "roll " << p + 1 << " " << f << " " << inputs_[f].trackball_x[p] << " " << inputs_[f].trackball_y[p] << "\n";
    if (!out) {
        error = "can't write " + path.string();
        return false;
    }
    return true;
}

bool Timeline::load(const std::filesystem::path &path, std::string &error) {
    std::ifstream in(path);
    if (!in) {
        error = "can't read " + path.string();
        return false;
    }
    std::vector<Inputs> inputs;
    std::string line;
    int number = 0, start_scene = 0;
    bool shield = false;
    u32 dips = default_dips_;
    std::map<int, std::map<u32, u8>> pokes;
    // The most frames a file may name: 18 hours of play, and little memory
    // for a line that names a frame by mistake.
    constexpr int kMostFrames = 4'000'000;
    // A hexadecimal number of up to `digits` digits.
    const auto hex = [](const std::string &text, size_t digits, u32 &value) {
        if (text.empty() || text.size() > digits || text.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
            return false;
        value = static_cast<u32>(std::stoul(text, nullptr, 16));
        return true;
    };
    while (std::getline(in, line)) {
        ++number;
        line = line.substr(0, line.find('#'));
        std::istringstream words(line);
        std::string word;
        if (!(words >> word)) continue;
        if (word == "start-scene") {
            if (!(words >> start_scene) || start_scene < 0) {
                error = path.string() + ":" + std::to_string(number) + ": not a scene";
                return false;
            }
            continue;
        }
        if (word == "shield") {
            shield = true;
            continue;
        }
        if (word == "dips") {
            std::string value;
            if (!(words >> value) || !hex(value, 8, dips)) {
                error = path.string() + ":" + std::to_string(number) + ": not DIP switches";
                return false;
            }
            continue;
        }
        if (word == "poke") {
            int f = -1;
            std::string address, value;
            u32 at = 0, byte = 0;
            if (!(words >> f >> address >> value) || f < 1 || f > kMostFrames || !hex(address, 8, at) || !hex(value, 2, byte)) {
                error = path.string() + ":" + std::to_string(number) + ": not a write to RAM";
                return false;
            }
            pokes[f][at] = static_cast<u8>(byte);
            continue;
        }
        if (word == "roll") {
            int player = 0, f = -1, dx = 0, dy = 0;
            if (!(words >> player >> f >> dx >> dy) || player < 1 || player > 2 || f < 0 || f >= kMostFrames) {
                error = path.string() + ":" + std::to_string(number) + ": not a trackball's movement";
                return false;
            }
            if (static_cast<size_t>(f) >= inputs.size()) inputs.resize(static_cast<size_t>(f) + 1);
            inputs[static_cast<size_t>(f)].trackball_x[player - 1] = dx;
            inputs[static_cast<size_t>(f)].trackball_y[player - 1] = dy;
            continue;
        }
        if (word == "length") {
            int n = -1;
            if (!(words >> n) || n < 0 || n > kMostFrames) {
                error = path.string() + ":" + std::to_string(number) + ": not a length";
                return false;
            }
            if (static_cast<size_t>(n) > inputs.size()) inputs.resize(static_cast<size_t>(n));
            continue;
        }
        std::string name;
        int start = -1, count = -1;
        if (word != "press" || !(words >> name >> start >> count) || start < 0 || count < 0 || start > kMostFrames ||
            count > kMostFrames - start) {
            error = path.string() + ":" + std::to_string(number) + ": not a timeline line";
            return false;
        }
        const auto lane = std::find_if(kLanes.begin(), kLanes.end(), [&](const Lane &l) { return name == l.name; });
        if (lane == kLanes.end()) {
            error = path.string() + ":" + std::to_string(number) + ": no control " + name;
            return false;
        }
        if (static_cast<size_t>(start + count) > inputs.size()) inputs.resize(static_cast<size_t>(start + count));
        for (int f = start; f < start + count; ++f) hold(inputs[static_cast<size_t>(f)], *lane, true);
    }
    inputs_ = std::move(inputs);
    if (Inspect *inspect = game_.inspect()) inspect->set_start_scene(start_scene);
    shield_ = shield;
    game_.set_dips(dips);
    pokes_ = std::move(pokes);
    invalidate_from(0);
    rerun(std::min(current_, length()));
    return true;
}

}  // namespace tad::editor
