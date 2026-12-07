// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/catalog.h"

#include <algorithm>
#include <memory>
#include <tuple>

#include "boards/games.h"
#include "frontend/agent.h"
#include "video/gfx.h"

namespace tad::editor {

namespace {

// The scene is on once its enemy script runs: a stage's first scene shows
// the stage's card before that (Blood Bros.: until about frame 530). Its
// objects are taken this many frames later, once it has faded in, before
// any firing; then the agent plays it, till it's cleared or for `frames`
// frames. If the scene never comes on, the agent plays from kNeverOn.
constexpr int kObjectsAfter = 200, kNeverOn = 900;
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

// Where a piece of an object is on the picture: the pixels it shows, or its
// box.
struct Mask {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<u8> solid;
    bool at(int px, int py) const {
        px -= x;
        py -= y;
        return px >= 0 && py >= 0 && px < w && py < h && solid[static_cast<size_t>(py) * w + px];
    }
    bool empty() const { return std::find(solid.begin(), solid.end(), 1) == solid.end(); }
};

bool drawable(const std::vector<GfxBank> &banks, const SpriteInfo &s) {
    return s.bank >= 0 && s.bank < static_cast<int>(banks.size()) && s.w > 0 && s.h > 0 &&
           s.tiles.size() == static_cast<size_t>(s.w * s.h);
}

Mask mask_of(const std::vector<GfxBank> &banks, const std::vector<SpriteInfo> &sprites, const TilePens &pens) {
    Mask m;
    int x1 = 0, y1 = 0;
    bool any = false;
    for (const SpriteInfo &s : sprites) {
        if (!drawable(banks, s)) continue;
        const gfx::Layout &l = banks[static_cast<size_t>(s.bank)].layout;
        const int w = s.w * l.width, h = s.h * l.height;
        m.x = any ? std::min(m.x, s.x) : s.x;
        m.y = any ? std::min(m.y, s.y) : s.y;
        x1 = any ? std::max(x1, s.x + w) : s.x + w;
        y1 = any ? std::max(y1, s.y + h) : s.y + h;
        any = true;
    }
    if (!any || x1 - m.x > 2048 || y1 - m.y > 2048) return {};
    m.w = x1 - m.x;
    m.h = y1 - m.y;
    m.solid.assign(static_cast<size_t>(m.w) * m.h, 0);
    std::vector<u8> tile;
    for (const SpriteInfo &s : sprites) {
        if (!drawable(banks, s)) continue;
        const GfxBank &b = banks[static_cast<size_t>(s.bank)];
        const int tw = b.layout.width, th = b.layout.height;
        tile.resize(static_cast<size_t>(tw) * th);
        for (int r = 0; r < s.h; ++r)
            for (int c = 0; c < s.w; ++c) {
                pens(s.bank, s.tiles[static_cast<size_t>(r * s.w + c)], tile.data());
                const int pc = s.flip_x ? s.w - 1 - c : c, pr = s.flip_y ? s.h - 1 - r : r;
                for (int ty = 0; ty < th; ++ty)
                    for (int tx = 0; tx < tw; ++tx) {
                        if (tile[static_cast<size_t>(ty * tw + tx)] == b.transparent) continue;
                        const int x = s.x - m.x + pc * tw + (s.flip_x ? tw - 1 - tx : tx);
                        const int y = s.y - m.y + pr * th + (s.flip_y ? th - 1 - ty : ty);
                        m.solid[static_cast<size_t>(y) * m.w + x] = 1;
                    }
            }
    }
    return m;
}

// How much of `a` is within `b`'s bounds: of its pixels, 0 to 1.
double within(const Mask &a, const Mask &b) {
    long in = 0, all = 0;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) {
            if (!a.solid[static_cast<size_t>(y) * a.w + x]) continue;
            ++all;
            const int px = a.x + x, py = a.y + y;
            in += px >= b.x && px < b.x + b.w && py >= b.y && py < b.y + b.h;
        }
    return all ? static_cast<double>(in) / static_cast<double>(all) : 0.0;
}

// The same look: the same sprites the same way apart, of the same kinds of
// objects with the same boxes.
bool same_look(const CatalogObject &a, const CatalogObject &b) {
    if (a.parts.size() != b.parts.size() || a.sprites.size() != b.sprites.size()) return false;
    for (size_t i = 0; i < a.parts.size(); ++i) {
        const SceneObject &p = a.parts[i], &q = b.parts[i];
        if (p.type != q.type || p.half_w.value != q.half_w.value || p.half_h.value != q.half_h.value) return false;
    }
    if (a.sprites.empty()) return true;
    auto origin = [](const std::vector<SpriteInfo> &s) {
        int x = s[0].x, y = s[0].y;
        for (const SpriteInfo &k : s) x = std::min(x, k.x), y = std::min(y, k.y);
        return std::pair{x, y};
    };
    const auto [ax, ay] = origin(a.sprites);
    const auto [bx, by] = origin(b.sprites);
    for (size_t i = 0; i < a.sprites.size(); ++i) {
        const SpriteInfo &s = a.sprites[i], &t = b.sprites[i];
        if (s.bank != t.bank || s.colour != t.colour || s.w != t.w || s.h != t.h || s.flip_x != t.flip_x ||
            s.flip_y != t.flip_y || s.behind != t.behind || s.tiles != t.tiles || s.x - ax != t.x - bx || s.y - ay != t.y - by)
            return false;
    }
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

std::vector<CatalogObject> scene_objects(const Inspect &ins, int scene, const TilePens &pens) {
    std::vector<CatalogObject> out;
    const std::vector<SceneInfo> &scenes = ins.scenes();
    if (scene < 0 || scene >= static_cast<int>(scenes.size())) return out;
    const std::vector<SceneObject> &objects = scenes[static_cast<size_t>(scene)].objects;
    const std::vector<ObjectLook> looks = ins.object_looks(scene);
    if (looks.size() != objects.size()) return out;
    const std::vector<GfxBank> banks = ins.gfx_banks();
    const std::vector<TileLayer> layers = ins.tile_layers();

    // A cell as a sprite of one tile, where the picture has it (the map
    // wraps round).
    auto cell_sprite = [&](int layer, int col, int row, SpriteInfo &s) {
        if (layer < 0 || layer >= static_cast<int>(layers.size())) return false;
        const TileLayer &l = layers[static_cast<size_t>(layer)];
        if (l.bank < 0 || l.bank >= static_cast<int>(banks.size()) || col < 0 || col >= l.cols || row < 0 || row >= l.rows)
            return false;
        const gfx::Layout &g = banks[static_cast<size_t>(l.bank)].layout;
        const int tw = g.width, th = g.height, mw = l.cols * tw, mh = l.rows * th;
        int x = ((col * tw - l.scroll_x) % mw + mw) % mw, y = ((row * th - l.scroll_y) % mh + mh) % mh;
        if (x > mw - tw) x -= mw;
        if (y > mh - th) y -= mh;
        const Cell c = ins.cell(layer, col, row);
        s = {};
        s.index = row * l.cols + col;
        s.bank = l.bank;
        s.colour = c.colour;
        s.x = x;
        s.y = y;
        s.tiles = {c.code};
        return true;
    };

    // A piece for each object still about: what it shows, or else its box.
    struct Piece {
        size_t object = 0;
        Mask mask;
        long area = 0;
    };
    std::vector<Piece> pieces;
    for (size_t i = 0; i < objects.size(); ++i) {
        const ObjectLook &look = looks[i];
        if (!look.here) continue;
        std::vector<SpriteInfo> shown = look.sprites;
        for (const auto &[col, row] : look.cells)
            if (SpriteInfo s; cell_sprite(look.layer, col, row, s)) shown.push_back(std::move(s));
        Piece p;
        p.object = i;
        p.mask = mask_of(banks, shown, pens);
        if (p.mask.empty() && look.half_w > 0 && look.half_h > 0) {
            p.mask = {look.x - look.half_w, look.y - look.half_h, 2 * look.half_w, 2 * look.half_h, {}};
            p.mask.solid.assign(static_cast<size_t>(p.mask.w) * p.mask.h, 1);
        }
        p.area = static_cast<long>(p.mask.w) * p.mask.h;
        pieces.push_back(std::move(p));
    }

    // A piece mostly within a bigger one is part of it (of the biggest such):
    // a building's railing and posts, what shows through its windows. What
    // only stands in front of it (a barrel) isn't, nor a frame with a box of
    // its own in it (a windmill before a barn): shots break that on its own.
    std::vector<size_t> root(pieces.size());
    for (size_t i = 0; i < root.size(); ++i) root[i] = i;
    auto find = [&](size_t i) {
        while (root[i] != i) i = root[i] = root[root[i]];
        return i;
    };
    auto bigger = [&](size_t a, size_t b) {
        return pieces[a].area > pieces[b].area || (pieces[a].area == pieces[b].area && a < b);
    };
    for (size_t a = 0; a < pieces.size(); ++a) {
        const ObjectLook &look = looks[pieces[a].object];
        if (!look.sprites.empty() && look.half_w > 0 && look.half_h > 0) continue;
        size_t in = a;
        for (size_t b = 0; b < pieces.size(); ++b)
            if (bigger(b, a) && (in == a || bigger(b, in)) && within(pieces[a].mask, pieces[b].mask) >= 0.5) in = b;
        if (in != a) root[find(a)] = find(in);
    }

    const std::vector<u32> palette = ins.palette();
    for (size_t r = 0; r < pieces.size(); ++r) {
        if (find(r) != r) continue;
        // First on top: the sprites in front, in the board's order, the
        // cells of the layers over the first (front first), the sprites
        // behind them, then the first layer's cells.
        CatalogObject o;
        o.scene = scene;
        o.palette = palette;
        std::vector<SpriteInfo> front, behind;
        std::set<std::tuple<int, int, int>> cells;  // (layer, row, column)
        for (size_t k = 0; k < pieces.size(); ++k) {
            if (find(k) != r) continue;
            const size_t i = pieces[k].object;
            o.parts.push_back(objects[i]);
            for (const SpriteInfo &s : looks[i].sprites) (s.behind ? behind : front).push_back(s);
            for (const auto &[col, row] : looks[i].cells) cells.insert({looks[i].layer, row, col});
        }
        auto by_index = [](const SpriteInfo &a, const SpriteInfo &b) { return a.index < b.index; };
        std::stable_sort(front.begin(), front.end(), by_index);
        std::stable_sort(behind.begin(), behind.end(), by_index);
        o.sprites = front;
        auto put_cells = [&](bool first_layer) {
            for (auto it = cells.rbegin(); it != cells.rend(); ++it) {
                const auto [layer, row, col] = *it;
                if ((layer == 0) != first_layer) continue;
                if (SpriteInfo s; cell_sprite(layer, col, row, s)) o.sprites.push_back(std::move(s));
            }
        };
        put_cells(false);
        o.sprites.insert(o.sprites.end(), behind.begin(), behind.end());
        put_cells(true);
        auto same = std::find_if(out.begin(), out.end(), [&](const CatalogObject &k) { return same_look(k, o); });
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
    scenes_ = static_cast<int>(scenes.size());
    const std::vector<GfxBank> banks = ins->gfx_banks();
    const TilePens pens = [&](int bank, u32 code, u8 *out) {
        const GfxBank &b = banks[static_cast<size_t>(bank)];
        const size_t n = static_cast<size_t>(b.layout.width) * b.layout.height;
        if (code >= b.count) std::fill(out, out + n, static_cast<u8>(0));
        else gfx::decode_tile(set_.region(b.region), b.layout, b.first + code, out);
    };
    int enemies = -1;
    for (size_t t = 0; t < cat.tables.size(); ++t)
        if (cat.tables[t].holds == CatalogTable::Holds::Enemies && enemies < 0) enemies = static_cast<int>(t);

    std::map<std::pair<int, int>, CatalogEntry> found;  // (table, type)
    auto close = [&](int table, const Life &l) {
        CatalogEntry &e = found[{table, l.type}];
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

    for (int sc = 0; sc < static_cast<int>(scenes.size()) && !stop_; ++sc) {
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
            if (!play && on >= 0 && f == on + kObjectsAfter) {
                play = true;
                play_from = f;
                for (CatalogObject &o : scene_objects(*ins, sc, pens)) cat.objects.push_back(std::move(o));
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
        done_ = sc + 1;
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
