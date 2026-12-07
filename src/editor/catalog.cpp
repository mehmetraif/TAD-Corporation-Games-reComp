// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/catalog.h"

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <tuple>

#include "boards/games.h"

namespace tad::editor {

namespace {

constexpr int kCoinAt = 60, kStartAt = 120, kFireFrom = 200;
constexpr int kObjectsAt = kFireFrom - 10;  // the scene on, nothing shot yet
constexpr int kMaxSteps = 48, kMaxAnimFrames = 600;

u32 bcd(u32 v) {
    u32 out = 0;
    for (int shift = 28; shift >= 0; shift -= 4) out = out * 10 + std::min<u32>((v >> shift) & 15, 9);
    return out;
}

// A slot's life: from the frame its type was set to the frame it changed.
struct Life {
    int type = 0, scene = -1, age = 0;
    bool scripted = false, hit = false;
    int hits = -1, points = 0, half_w = 0, half_h = 0, sent_by = -1, anim_frames = 0;
    std::set<int> damage;
    std::vector<AnimStep> anim;
    std::vector<u32> palette;
};

int total_frames(const std::vector<AnimStep> &a) {
    int n = 0;
    for (const AnimStep &s : a) n += s.frames;
    return n;
}

}  // namespace

std::string stage_of(const std::string &scene_name) {
    const size_t dash = scene_name.find('-');
    return dash == std::string::npos ? scene_name : scene_name.substr(0, dash);
}

CatalogScan::CatalogScan(const romset::LoadedSet &set, int frames) : set_(set), frames_(frames) {
    thread_ = std::thread([this] { run(); });
}

CatalogScan::~CatalogScan() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

std::string CatalogScan::error() const {
    std::lock_guard lock(mutex_);
    return error_;
}

Catalog CatalogScan::take() {
    std::lock_guard lock(mutex_);
    return std::move(result_);
}

void CatalogScan::run() {
    std::string error;
    Catalog cat;
    auto finish = [&] {
        std::lock_guard lock(mutex_);
        error_ = error;
        result_ = std::move(cat);
        finished_ = true;
    };
    std::unique_ptr<Game> game = create_game(set_, error);
    Inspect *ins = game ? game->inspect() : nullptr;
    if (!ins) {
        if (error.empty()) error = "the board shows the editor nothing";
        return finish();
    }
    cat.tables = ins->catalog_tables();
    const std::vector<SceneInfo> scenes = ins->scenes();
    if (cat.tables.empty() || scenes.empty()) {
        error = "the database knows only Blood Bros. for now";
        return finish();
    }
    scenes_ = static_cast<int>(scenes.size());
    int enemies = -1;
    for (size_t t = 0; t < cat.tables.size(); ++t)
        if (cat.tables[t].holds == CatalogTable::Holds::Enemies && enemies < 0) enemies = static_cast<int>(t);

    std::map<std::pair<int, int>, CatalogEntry> found;  // (table, type)
    auto close = [&](int table, const Life &l) {
        CatalogEntry &e = found[{table, l.type}];
        e.table = table;
        e.type = l.type;
        ++e.lives;
        e.scripted += l.scripted;
        ++e.scenes[l.scene];
        e.hits = std::max(e.hits, l.hits);
        e.points = std::max(e.points, l.points);
        e.half_w = std::max(e.half_w, l.half_w);
        e.half_h = std::max(e.half_h, l.half_h);
        e.damage.insert(l.damage.begin(), l.damage.end());
        if (l.sent_by > 0) e.sent_by.insert(l.sent_by);
        if (std::make_tuple(l.anim.size(), total_frames(l.anim)) >
            std::make_tuple(e.animation.size(), total_frames(e.animation))) {
            e.animation = l.anim;
            e.palette = l.palette;
        }
    };

    for (int sc = 0; sc < static_cast<int>(scenes.size()) && !stop_; ++sc) {
        std::set<u32> moves;  // the scene's spawns' moves, as the origin field has them
        for (const SpawnStep &st : scenes[static_cast<size_t>(sc)].steps)
            if (st.kind == SpawnStep::Kind::Spawn) moves.insert(st.moves);
        ins->set_start_scene(sc);
        game->reset();
        std::vector<std::vector<std::unique_ptr<Life>>> open(cat.tables.size());
        for (size_t t = 0; t < cat.tables.size(); ++t) open[t].resize(static_cast<size_t>(cat.tables[t].count));
        std::srand(static_cast<unsigned>(sc) * 77u + 1u);
        int dir = 0;
        for (int f = 0; f < frames_ && !stop_; ++f) {
            Inputs in;
            if (f >= kCoinAt && f < kCoinAt + 6) in.player[0] |= kCoin;
            if (f >= kStartAt && f < kStartAt + 6) in.player[0] |= kStart;
            if (f > kFireFrom) {
                if ((f / 4) % 2) in.player[0] |= kButton1;
                if (f % 97 == 0) in.player[0] |= kButton2;
                if (f % 40 == 0) dir = std::rand() % 5;
                in.player[0] |= dir == 0 ? kLeft : dir == 1 ? kRight : dir == 2 ? kUp : dir == 3 ? kDown : 0;
            }
            game->run_frame(in);
            const RamView r = ins->work_ram();
            const GameState g = ins->game_state();
            auto word = [&](u32 a) { return static_cast<u16>(r.byte(a) << 8 | r.byte(a + 1)); };
            auto at = [&](u32 slot, int field) -> u32 { return slot + static_cast<u32>(field); };

            if (f == kObjectsAt && g.scene == sc) {
                const VideoInfo v = game->video();
                const u32 *px = game->frame();
                for (const SceneObject &o : scenes[static_cast<size_t>(sc)].objects) {
                    const int hw = o.half_w ? o.half_w.value : 16, hh = o.half_h ? o.half_h.value : 16;
                    const int x0 = std::max(0, o.x.value - hw), y0 = std::max(0, o.y.value + o.screen_dy - hh);
                    const int x1 = std::min(v.width, o.x.value + hw), y1 = std::min(v.height, o.y.value + o.screen_dy + hh);
                    if (x1 <= x0 || y1 <= y0) continue;
                    CatalogObject c{sc, o, x1 - x0, y1 - y0, {}};
                    c.picture.resize(static_cast<size_t>(c.w) * c.h);
                    for (int y = y0; y < y1; ++y)
                        for (int x = x0; x < x1; ++x)
                            c.picture[static_cast<size_t>(y - y0) * c.w + x - x0] = 0xff000000u | px[y * v.width + x];
                    cat.objects.push_back(std::move(c));
                }
            }

            for (size_t t = 0; t < cat.tables.size(); ++t) {
                const CatalogTable &tab = cat.tables[t];
                for (int i = 0; i < tab.count; ++i) {
                    const u32 slot = tab.base + static_cast<u32>(i) * tab.stride;
                    const int type = r.byte(slot);
                    std::unique_ptr<Life> &l = open[t][static_cast<size_t>(i)];
                    if (l && l->type != type) {
                        close(static_cast<int>(t), *l);
                        l.reset();
                    }
                    if (!type) continue;
                    if (!l) {
                        l = std::make_unique<Life>();
                        l->type = type;
                        l->scene = g.scene >= 0 ? g.scene : sc;
                        continue;  // its other fields can still be the slot's last thing's
                    }
                    Life &life = *l;
                    if (++life.age == 1) {
                        if (tab.origin >= 0) {
                            const u32 origin = static_cast<u32>(word(at(slot, tab.origin))) << 16 | word(at(slot, tab.origin + 2));
                            life.scripted = moves.count(origin - 1) > 0;
                        }
                        // Who sent it: the nearest enemy.
                        if (enemies >= 0 && static_cast<int>(t) != enemies && tab.x >= 0 && tab.y >= 0) {
                            const CatalogTable &e = cat.tables[static_cast<size_t>(enemies)];
                            long best = -1;
                            for (int k = 0; k < e.count; ++k) {
                                const u32 es = e.base + static_cast<u32>(k) * e.stride;
                                if (!r.byte(es) || e.x < 0 || e.y < 0) continue;
                                const long dx = static_cast<s16>(word(at(es, e.x))) - static_cast<s16>(word(at(slot, tab.x)));
                                const long dy = static_cast<s16>(word(at(es, e.y))) - static_cast<s16>(word(at(slot, tab.y)));
                                if (best < 0 || dx * dx + dy * dy < best) best = dx * dx + dy * dy, life.sent_by = r.byte(es);
                            }
                        }
                    }
                    if (tab.hits >= 0) {
                        const int hits = r.byte(at(slot, tab.hits));
                        if (life.hits < 0) life.hits = hits;
                        else if (hits < life.hits) life.hit = true;
                    }
                    if (tab.points >= 0) {
                        const u32 p = static_cast<u32>(word(at(slot, tab.points))) << 16 | word(at(slot, tab.points + 2));
                        life.points = std::max(life.points, static_cast<int>(bcd(p)));
                    }
                    if (tab.half_w >= 0) life.half_w = std::max<int>(life.half_w, static_cast<s16>(word(at(slot, tab.half_w))));
                    if (tab.half_h >= 0) life.half_h = std::max<int>(life.half_h, static_cast<s16>(word(at(slot, tab.half_h))));
                    if (tab.damage >= 0) life.damage.insert(r.byte(at(slot, tab.damage)));
                    if (tab.frame < 0 || life.hit || life.anim_frames >= kMaxAnimFrames) continue;
                    const u32 frame = word(at(slot, tab.frame)), attr = tab.attr >= 0 ? word(at(slot, tab.attr)) : 0;
                    if (!frame) continue;
                    ++life.anim_frames;
                    if (!life.anim.empty() && life.anim.back().frame == frame && life.anim.back().attr == attr) {
                        ++life.anim.back().frames;
                    } else if (static_cast<int>(life.anim.size()) < kMaxSteps) {
                        if (life.anim.empty()) life.palette = ins->palette();
                        life.anim.push_back({frame, attr, 1});
                    } else {
                        life.anim_frames = kMaxAnimFrames;  // as much as it shows
                    }
                }
            }
        }
        for (size_t t = 0; t < open.size(); ++t)
            for (const auto &l : open[t])
                if (l) close(static_cast<int>(t), *l);
        done_ = sc + 1;
    }

    using K = CatalogEntry::Kind;
    using H = CatalogTable::Holds;
    for (auto &[key, e] : found) {
        if (e.animation.empty()) continue;  // never on screen
        switch (cat.tables[static_cast<size_t>(e.table)].holds) {
        case H::Shots:
        case H::Thrown: e.kind = K::Weapon; break;
        case H::Falling: e.kind = K::Item; break;
        case H::Enemies:
            e.kind = !e.half_w && !e.half_h ? K::Effect : e.hits >= 99 || e.hits == 0 || e.points == 0 ? K::Npc : K::Enemy;
            break;
        }
        cat.entries.push_back(std::move(e));
    }
    if (stop_) error = "stopped";
    finish();
}

}  // namespace tad::editor
