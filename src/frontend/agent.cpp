// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/agent.h"

#include <algorithm>

namespace tad::frontend {

namespace {
constexpr int kDeadZone = 2;         // pixels from the target the crosshair can stay
constexpr int kDynamiteEvery = 150;  // frames
constexpr int kGiveUp = 300;         // frames aimed at a thing whose hits don't go down
}  // namespace

Agent::Agent(Game &game, Aids aids) : game_(game), ins_(game.inspect()), aid_(aids) {
    if (!ins_) return;
    aids_ = ins_->play_aids();
    for (const CatalogTable &t : ins_->catalog_tables())
        if (t.holds == CatalogTable::Holds::Enemies && t.x >= 0 && t.y >= 0) {
            enemies_ = t;
            break;
        }
    slots_.resize(static_cast<size_t>(std::max(enemies_.count, 0)));
}

bool Agent::killable(const Slot &s) const {
    if (!s.type || s.skip || !s.aid || s.age < 1) return false;
    return enemies_.hits < 0 || (s.hits > 0 && (!aids_.no_kill || s.hits < aids_.no_kill));
}

Inputs Agent::inputs() {
    Inputs in;
    if (!usable()) return in;
    ++frame_;
    const GameState g = ins_->game_state();
    if (g.section == "ending") ended_ = true;
    target_ = -1;
    if (!g.playing) {
        lives_ = 0;
        if (stop_at_ending && ended_) return in;
        const int k = idle_++ % 120;  // a coin, then start, over and over
        if (k < 6) in.player[0] |= kCoin;
        else if (k >= 60 && k < 66) in.player[0] |= kStart;
        return in;
    }
    idle_ = 0;
    const RamView r = ins_->work_ram();
    auto word = [&](u32 a) { return static_cast<int>(static_cast<s16>(r.byte(a) << 8 | r.byte(a + 1))); };
    auto field = [&](u32 slot, int f) { return f >= 0 ? word(slot + static_cast<u32>(f)) : 0; };
    const int cx = word(aids_.aim_x), cy = word(aids_.aim_y);
    const VideoInfo v = game_.video();
    // The nearest enemy on screen it can kill, at its box's centre.
    int tx = v.width / 2, ty = v.height / 2 - aids_.aim_dy;
    long best = -1;
    for (int i = 0; i < enemies_.count; ++i) {
        const u32 slot = enemies_.base + static_cast<u32>(i) * enemies_.stride;
        if (!killable(slots_[static_cast<size_t>(i)])) continue;
        if (enemies_.half_w >= 0 && field(slot, enemies_.half_w) <= 0) continue;
        const int x = field(slot, enemies_.x), y = field(slot, enemies_.y) - field(slot, enemies_.box_up);
        if (x < 0 || x >= v.width || y + aids_.aim_dy < 0 || y + aids_.aim_dy >= v.height) continue;
        const long d = static_cast<long>(x - cx) * (x - cx) + static_cast<long>(y - cy) * (y - cy);
        if (best < 0 || d < best) {
            best = d;
            tx = x;
            ty = y;
            target_ = i;
        }
    }
    in.player[0] |= kButton1;  // held: the stick moves the crosshair
    if (tx > cx + kDeadZone) in.player[0] |= kRight;
    else if (tx < cx - kDeadZone) in.player[0] |= kLeft;
    if (ty > cy + kDeadZone) in.player[0] |= kDown;
    else if (ty < cy - kDeadZone) in.player[0] |= kUp;
    if (frame_ % kDynamiteEvery == 0) in.player[0] |= aids_.bomb;
    return in;
}

void Agent::after_frame(const std::function<bool(u32 slot)> &leave) {
    if (!usable()) return;
    const RamView r = ins_->work_ram();
    for (int i = 0; i < enemies_.count; ++i) {
        const u32 slot = enemies_.base + static_cast<u32>(i) * enemies_.stride;
        Slot &s = slots_[static_cast<size_t>(i)];
        const int type = r.byte(slot);
        if (type != s.type) s = Slot{type};
        if (!type) continue;
        if (s.age++ < 1) continue;  // its other fields can still be the slot's last thing's
        if (enemies_.hits < 0) continue;
        const int hits = r.byte(slot + static_cast<u32>(enemies_.hits));
        // A field that reads 0 as the thing comes isn't its hits. (Later, 0
        // is a thing hit for good, or the slot's next thing of the same
        // type, come with no frame between.)
        if (s.hits < 0 && !hits) s.aid = false;
        if (hits != s.hits) {
            s.aimed = 0;
            s.skip = false;
        } else if (i == target_ && ++s.aimed > kGiveUp) {
            s.skip = true;
        }
        s.hits = hits;
    }
    const GameState g = ins_->game_state();
    if (!g.playing) return;
    if (aid_.lives && aids_.lives) {
        const int now = r.byte(aids_.lives);
        if (!lives_) lives_ = now;
        else if (now < lives_) ins_->poke(aids_.lives, static_cast<u8>(lives_));
    }
    if (aid_.shield && aids_.shield) {
        const u8 flags = r.byte(aids_.shield);
        if (aids_.in(r)) {
            if ((flags & aids_.shield_bits) != aids_.shield_bits) ins_->poke(aids_.shield, static_cast<u8>(flags | aids_.shield_bits));
            if (aids_.shield_time && r.byte(aids_.shield_time) < aids_.shield_min)
                ins_->poke(aids_.shield_time, aids_.shield_min);
        }
    }
    if (aid_.one_hit && enemies_.hits >= 0)
        for (int i = 0; i < enemies_.count; ++i) {
            const u32 slot = enemies_.base + static_cast<u32>(i) * enemies_.stride;
            Slot &s = slots_[static_cast<size_t>(i)];
            if (!killable(s) || s.hits <= 1 || (leave && leave(slot))) continue;
            ins_->poke(slot + static_cast<u32>(enemies_.hits), 1);
            s.hits = 1;
        }
}

}  // namespace tad::frontend
