// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/catalog.h"

#include <algorithm>
#include <memory>
#include <tuple>

#include "boards/games.h"
#include "frontend/agent.h"

namespace tad::editor {

namespace {

// The scene is on once its enemy script runs: a stage's first scene shows
// the stage's card before that (Blood Bros.: until about frame 530). The
// agent plays it once it has faded in, this many frames later, till it's
// cleared or for `frames` frames. If the scene never comes on, the agent
// plays from kNeverOn.
constexpr int kFadeIn = 200, kNeverOn = 900;
constexpr int kMaxBox = 256;  // a half box over this is something else in the field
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

// The same sprites the same way apart.
bool same_sprites(const std::vector<SpriteInfo> &a, const std::vector<SpriteInfo> &b) {
    if (a.size() != b.size()) return false;
    if (a.empty()) return true;
    auto origin = [](const std::vector<SpriteInfo> &s) {
        int x = s[0].x, y = s[0].y;
        for (const SpriteInfo &k : s) x = std::min(x, k.x), y = std::min(y, k.y);
        return std::pair{x, y};
    };
    const auto [ax, ay] = origin(a);
    const auto [bx, by] = origin(b);
    for (size_t i = 0; i < a.size(); ++i) {
        const SpriteInfo &s = a[i], &t = b[i];
        if (s.bank != t.bank || s.colour != t.colour || s.w != t.w || s.h != t.h || s.flip_x != t.flip_x ||
            s.flip_y != t.flip_y || s.behind != t.behind || s.tiles != t.tiles || s.x - ax != t.x - bx || s.y - ay != t.y - by)
            return false;
    }
    return true;
}

// The same kind of object, as hard to break, its box as big, looking the
// same in every state.
bool same_object(const CatalogObject &a, const CatalogObject &b) {
    const SceneObject &p = a.object, &q = b.object;
    if (p.tiles != q.tiles || p.type != q.type || p.hp.value != q.hp.value || p.half_w.value != q.half_w.value ||
        p.half_h.value != q.half_h.value || a.layer != b.layer || a.states.size() != b.states.size() ||
        a.falls != b.falls || a.with != b.with || a.lead != b.lead || a.play.size() != b.play.size())
        return false;
    for (size_t i = 0; i < a.states.size(); ++i)
        if (!same_sprites(a.states[i], b.states[i])) return false;
    for (size_t i = 0; i < a.play.size(); ++i)
        if (a.play[i].frames != b.play[i].frames || !same_sprites(a.play[i].sprites, b.play[i].sprites)) return false;
    return true;
}

}  // namespace

CatalogEntry::Kind kind_of(const CatalogTable &table, const CatalogEntry &e) {
    using K = CatalogEntry::Kind;
    switch (table.holds) {
    case CatalogTable::Holds::Shots:
    case CatalogTable::Holds::Thrown: return K::Weapon;
    case CatalogTable::Holds::Falling: return K::Item;
    case CatalogTable::Holds::Enemies: break;
    }
    if (!e.half_w && !e.half_h) return K::Effect;
    return e.hits >= 99 || e.hits == 0 || e.points == 0 ? K::Npc : K::Enemy;
}

std::string stage_of(const std::string &scene_name) {
    const size_t dash = scene_name.find('-');
    return dash == std::string::npos ? scene_name : scene_name.substr(0, dash);
}

std::vector<CatalogObject> scene_objects(const Inspect &ins, int scene) {
    std::vector<CatalogObject> out;
    const std::vector<SceneInfo> &scenes = ins.scenes();
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) return out;
    const std::vector<SceneObject> &objects = scenes[static_cast<size_t>(scene)].objects;
    std::vector<ObjectLook> looks = ins.object_looks(scene);
    if (looks.size() != objects.size()) return out;
    std::vector<u32> palette = ins.scene_palette(scene);
    if (palette.empty()) palette = ins.palette();
    for (size_t i = 0; i < objects.size(); ++i) {
        CatalogObject o;
        o.scene = scene;
        o.object = objects[i];
        o.layer = looks[i].layer;
        o.states = std::move(looks[i].states);
        o.play = std::move(looks[i].play);
        o.falls = looks[i].falls;
        o.with = std::move(looks[i].with);
        o.lead = looks[i].lead;
        o.palette = palette;
        auto same = std::find_if(out.begin(), out.end(), [&](const CatalogObject &k) { return same_object(k, o); });
        if (same != out.end()) ++same->count;
        else out.push_back(std::move(o));
    }
    return out;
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
    game->set_drawing(false);  // played for what the game does: no picture of it is looked at
    cat.tables = ins->catalog_tables();
    const std::vector<SceneInfo> scenes = ins->scenes();
    if (cat.tables.empty()) {
        error = "the database knows only Blood Bros. for now";
        return finish();
    }
    if (scenes.empty()) {
        error = "no scenes found in the program";
        return finish();
    }
    cat.extras = ins->catalog_extras();
    cat.seen.resize(cat.extras.size());
    int plays = static_cast<int>(scenes.size());
    for (const CatalogExtra &x : cat.extras) plays += x.scene >= 0 && x.scene < static_cast<int>(scenes.size());
    scenes_ = plays;
    int enemies = -1;
    for (size_t t = 0; t < cat.tables.size(); ++t)
        if (cat.tables[t].holds == CatalogTable::Holds::Enemies && enemies < 0) enemies = static_cast<int>(t);

    std::map<std::pair<int, int>, CatalogEntry> found;  // (table, type)
    std::map<std::pair<int, int>, CatalogEntry> *into = &found;
    auto close = [&](int table, const Life &l) {
        CatalogEntry &e = (*into)[{table, l.type}];
        e.table = table;
        e.type = l.type;
        for (CatalogEntry::Came *c : {&e.came, &e.scenes[l.scene]}) {
            ++c->lives;
            c->scripted += l.scripted;
        }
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

    // Plays scene `sc` till it's cleared, or till `until` (table, type) has
    // come and gone; the agent's one-hit aid leaves `spare` alone.
    const auto play_scene = [&](int sc, u32 spare, std::pair<int, int> until) {
        std::set<u32> moves;  // the scene's spawns' moves, as the origin field has them
        for (const SpawnStep &st : scenes[static_cast<size_t>(sc)].steps)
            if (st.kind == SpawnStep::Kind::Spawn) moves.insert(st.moves);
        ins->set_start_scene(sc);
        game->reset();
        std::vector<std::vector<std::unique_ptr<Life>>> open(cat.tables.size());
        for (size_t t = 0; t < cat.tables.size(); ++t) open[t].resize(static_cast<size_t>(cat.tables[t].count));
        // It plays with its aids: every enemy dies of a hit (but not before
        // its hits have been read) and player 1 keeps its lives.
        frontend::Agent agent(*game);
        auto leave = [&](u32 slot) {
            if (enemies < 0) return false;
            if (spare && slot == spare) return true;
            const CatalogTable &e = cat.tables[static_cast<size_t>(enemies)];
            const std::unique_ptr<Life> &l = open[static_cast<size_t>(enemies)][(slot - e.base) / e.stride];
            return !l || l->age < 1;
        };
        int on = -1, play_from = kNeverOn;
        bool play = false;
        for (int f = 0; f < play_from + frames_ && !stop_; ++f) {
            Inputs in = agent.inputs();
            if (!play && f < kNeverOn) in.player[0] &= kCoin | kStart;  // as it fades in
            game->run_frame(in);
            const RamView r = ins->work_ram();
            const GameState g = ins->game_state();
            auto word = [&](u32 a) { return static_cast<u16>(r.byte(a) << 8 | r.byte(a + 1)); };
            auto at = [&](u32 slot, int field) -> u32 { return slot + static_cast<u32>(field); };

            if (on < 0 && g.scene == sc && g.script) on = f;
            if (on >= 0 && (g.scene != sc || g.section == "ending")) break;  // cleared
            if (until.first >= 0) {
                const auto seen = into->find(until);
                if (seen != into->end() && seen->second.came.lives > 0) break;
            }
            if (!play && on >= 0 && f == on + kFadeIn) {
                play = true;
                play_from = f;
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
                    // Where its moves started: the field moves on as it does,
                    // so it's read on its first two frames.
                    auto scripted = [&] {
                        if (tab.origin < 0) return false;
                        const u32 origin = static_cast<u32>(word(at(slot, tab.origin))) << 16 | word(at(slot, tab.origin + 2));
                        return moves.count(origin - 1) > 0;
                    };
                    if (!l) {
                        l = std::make_unique<Life>();
                        l->type = type;
                        l->scene = g.scene >= 0 ? g.scene : sc;
                        l->scripted = scripted();
                        continue;  // its other fields can still be the slot's last thing's
                    }
                    Life &life = *l;
                    if (++life.age == 1) {
                        life.scripted = life.scripted || scripted();
                        // Who sent it: the nearest enemy.
                        if (enemies >= 0 && static_cast<int>(t) != enemies && tab.holds != CatalogTable::Holds::Shots &&
                            tab.x >= 0 && tab.y >= 0) {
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
                        // Hit for good: the agent leaves enemies one hit.
                        if (life.hits < 0) life.hits = hits;
                        else if (hits < std::min(life.hits, 1)) life.hit = true;
                    }
                    if (tab.points >= 0) {
                        const u32 p = static_cast<u32>(word(at(slot, tab.points))) << 16 | word(at(slot, tab.points + 2));
                        life.points = std::max(life.points, static_cast<int>(bcd(p)));
                    }
                    auto box = [&](int field, int &half) {
                        const int v = field >= 0 ? static_cast<s16>(word(at(slot, field))) : 0;
                        if (v > 0 && v <= kMaxBox) half = std::max(half, v);
                    };
                    box(tab.half_w, life.half_w);
                    box(tab.half_h, life.half_h);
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
            agent.after_frame(leave);
        }
        for (size_t t = 0; t < open.size(); ++t)
            for (const auto &l : open[t])
                if (l) close(static_cast<int>(t), *l);
        ++done_;
    };
    for (int sc = 0; sc < static_cast<int>(scenes.size()) && !stop_; ++sc) play_scene(sc, 0, {-1, 0});

    // The extras: each scene played again with the program patched (and
    // put back after), watching for what it shows alone.
    std::vector<u8> &program = set_.mutable_region("maincpu");
    for (size_t i = 0; i < cat.extras.size() && !stop_; ++i) {
        const CatalogExtra &x = cat.extras[i];
        if (x.scene < 0 || x.scene >= static_cast<int>(scenes.size()) || x.table < 0 ||
            x.table >= static_cast<int>(cat.tables.size()))
            continue;
        std::vector<std::pair<u32, std::vector<u8>>> before;
        bool fits = true;
        for (const auto &[at, bytes] : x.patches) fits = fits && at + bytes.size() <= program.size();
        if (!fits) {
            ++done_;
            continue;
        }
        for (const auto &[at, bytes] : x.patches) {
            before.push_back({at, std::vector<u8>(program.begin() + at, program.begin() + at + bytes.size())});
            std::copy(bytes.begin(), bytes.end(), program.begin() + at);
        }
        std::map<std::pair<int, int>, CatalogEntry> shown;
        into = &shown;
        play_scene(x.scene, x.spare, {x.table, x.type});
        into = &found;
        for (const auto &[at, bytes] : before) std::copy(bytes.begin(), bytes.end(), program.begin() + at);
        if (const auto e = shown.find({x.table, x.type}); e != shown.end() && !e->second.animation.empty()) {
            CatalogEntry &seen = cat.seen[i];
            seen = std::move(e->second);
            seen.kind = kind_of(cat.tables[static_cast<size_t>(seen.table)], seen);
            seen.extra = static_cast<int>(i);
        }
    }

    for (auto &[key, e] : found) {
        if (e.animation.empty()) continue;  // never on screen
        e.kind = kind_of(cat.tables[static_cast<size_t>(e.table)], e);
        cat.entries.push_back(std::move(e));
    }
    if (stop_) error = "stopped";
    finish();
}

}  // namespace tad::editor
