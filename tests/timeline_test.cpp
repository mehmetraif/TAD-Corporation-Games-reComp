// SPDX-License-Identifier: GPL-3.0-or-later
// The editor's timeline on a set (timeline_test --roms PATH): going to a
// frame, by snapshots, gives the same picture as playing to it from reset
// with the same inputs, before and after the inputs are edited; presses,
// keyframes and phases read back as they were made; a timeline file loads
// back the same.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "editor/timeline.h"
#include "frontend/options.h"
#include "romset/crc32.h"

using namespace tad;
using editor::Timeline;

namespace {

int failures = 0;

void expect(bool ok, const char *what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

u32 picture(Game &g) {
    const VideoInfo v = g.video();
    return romset::crc32({reinterpret_cast<const u8 *>(g.frame()), static_cast<size_t>(v.width) * v.height * 4});
}

// The picture after `frames` frames of the timeline's inputs, played from
// reset on a game of its own.
u32 truth(Game &g, const Timeline &t, int frames) {
    g.reset();
    for (int f = 0; f < frames; ++f) g.run_frame(t.inputs(f));
    return picture(g);
}

int lane(const char *name) {
    for (size_t i = 0; i < editor::kLanes.size(); ++i)
        if (std::string(editor::kLanes[i].name) == name) return static_cast<int>(i);
    return -1;
}

}  // namespace

int main(int argc, char **argv) {
    std::filesystem::path roms;
    int frames = 600;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--roms") roms = argv[++i];
        else if (a == "--frames") frames = std::atoi(argv[++i]);
    }
    if (roms.empty()) {
        std::fprintf(stderr, "usage: timeline_test --roms PATH [--frames N]\n");
        return 2;
    }
    // The files it writes, by the set's name: the boards' tests run at the
    // same time.
    const std::string set_name = (roms.has_filename() ? roms : roms.parent_path()).stem().string();
    frontend::Options o;
    o.roms = roms;
    o.game.clear();
    frontend::Session a, b;
    std::string error;
    if (!frontend::open_session(o, a, error) || !frontend::open_session(o, b, error)) {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    Game &game = *a.game;
    Game &check = *b.game;
    Timeline t(game);

    // Play: a coin, start, then fire and move, as live inputs.
    const int coin = lane("coin1"), start = lane("start1"), fire = lane("p1_b1"), left = lane("p1_left");
    for (int f = 0; f < frames; ++f) {
        Inputs in;
        if (f >= 30 && f < 36) in.player[0] |= kCoin;
        if (f >= 90 && f < 96) in.player[0] |= kStart;
        if (f >= 200 && f % 20 < 4) in.player[0] |= kButton1;
        if (f >= 300 && f < 340) in.player[0] |= kLeft;
        t.advance(in);
    }
    expect(t.length() == frames && t.current() == frames, "playing makes the timeline");
    const u32 end = picture(game);
    expect(end == truth(check, t, frames), "the picture played is the picture from reset");

    // Going back and forth.
    for (int to : {frames / 2, 1, frames - 1, Timeline::kInterval, Timeline::kInterval + 1, frames / 3, frames}) {
        t.seek(to);
        expect(t.current() == to, "seek goes to the frame");
        if (picture(game) != truth(check, t, to)) {
            std::printf("  at frame %d\n", to);
            expect(false, "a frame gone to by snapshots is the frame from reset");
        }
    }

    // The enemies' lives: each in its slot from the frame it came in, gone
    // from it by the frame after the one it went; the same when gone back to.
    if (Inspect *ins = game.inspect(); ins && !ins->slot_tables().empty()) {
        const SlotTable st = ins->slot_tables()[0];
        const std::vector<editor::EnemyLife> lives = t.enemy_lives();
        for (size_t i = 0; i < lives.size() && i < 12; ++i) {
            const editor::EnemyLife &l = lives[i];
            const u32 at = st.base + st.stride * static_cast<u32>(l.slot);
            t.seek(l.first + 1);
            expect(ins->work_ram().byte(at) == l.type, "an enemy is in its slot from the frame it came in");
            if (l.last >= 0) {
                t.seek(l.last + 1);
                expect(ins->work_ram().byte(at) != l.type, "... and not after the frame it went");
            }
        }
        t.seek(frames);
        const std::vector<editor::EnemyLife> again = t.enemy_lives();
        bool same = again.size() == lives.size();
        for (size_t i = 0; same && i < lives.size(); ++i)
            same = again[i].slot == lives[i].slot && again[i].type == lives[i].type && again[i].first == lives[i].first &&
                   again[i].last == lives[i].last && again[i].step == lives[i].step;
        expect(same, "the enemies' lives, the same after going back and forth");
        if (st.kills) {
            bool shot = false;
            for (const editor::EnemyLife &l : again)
                shot = shot || (l.hits.size() == 1 && l.died > l.hits[0]);
            expect(shot, "an enemy hit, then shot down (SlotTable::hits, kills)");
        }
        expect(t.ran_to() == frames, "the frames run");
        std::printf("  %zu enemy lives\n", lives.size());
    }

    // What was played reads back as presses, keyframes and phases.
    const std::vector<editor::Press> coins = t.presses(coin);
    expect(coins.size() == 1 && coins[0].start == 30 && coins[0].length == 6, "the coin press");
    expect(t.presses(left).size() == 1 && t.presses(left)[0].length == 40, "the stick press");
    const std::vector<int> keys = t.keyframes();
    expect(!keys.empty() && keys.front() == 30, "the first keyframe is the coin");
    const editor::Phases p = t.phases();
    expect(p.credit == 30 && p.playing == 90, "attract until the coin, credit until start");
    expect(t.thumbnail(30) != nullptr, "a picture at the coin's keyframe");

    // Edits: start later, fire longer, a press moved. The game is the same
    // as one played from reset with the edited inputs.
    t.seek(frames / 2);
    t.remove(t.presses(start)[0]);
    t.set(start, 150, 156, true);
    t.set(fire, 210, 260, true);
    t.move(t.presses(left)[0], 360);
    // Players 3 to 6 have lanes too (Blood Bros.'s four and six players).
    const int coin3 = lane("coin3"), fire6 = lane("p6_b1");
    expect(coin3 >= 0 && fire6 >= 0 && lane("service") == static_cast<int>(editor::kLanes.size()) - 1,
           "lanes for players 3 to 6, service last");
    t.set(coin3, frames * 2 / 3, frames * 2 / 3 + 6, true);
    t.set(fire6, frames * 2 / 3 + 10, frames * 2 / 3 + 30, true);
    expect(t.presses(fire6).size() == 1 && t.presses(fire6)[0].length == 20 &&
               (t.inputs(frames * 2 / 3 + 10).player[5] & kButton1),
           "a press on player 6's fire lane");
    expect(t.current() == frames / 2, "edits keep the frame");
    expect(picture(game) == truth(check, t, frames / 2), "after edits, the frame is the frame from reset");
    t.seek(frames);
    expect(picture(game) == truth(check, t, frames), "after edits, the last frame too");
    expect(t.phases().playing == 150, "the start moved");
    expect(t.presses(left)[0].start == 360, "the stick press moved");

    // Saved and loaded back.
    const std::filesystem::path file = std::filesystem::temp_directory_path() / ("tad_timeline_test_" + set_name + ".txt");
    expect(t.save(file, error), "the timeline saves");
    Timeline u(check);
    expect(u.load(file, error), "the timeline loads");
    expect(u.length() == t.length(), "the same length");
    for (size_t l = 0; l < editor::kLanes.size(); ++l) {
        const auto x = t.presses(static_cast<int>(l)), y = u.presses(static_cast<int>(l));
        bool same = x.size() == y.size();
        for (size_t i = 0; same && i < x.size(); ++i) same = x[i].start == y[i].start && x[i].length == y[i].length;
        if (!same) expect(false, editor::kLanes[l].name);
    }
    expect(u.presses(fire6).size() == 1 && u.presses(coin3).size() == 1, "player 3's and 6's presses load back");
    u.seek(frames);
    t.seek(frames);
    expect(picture(check) == picture(game), "the loaded timeline plays the same");
    // The pictures kept (a keyframe's, a section's) are the same whether the
    // frames were stepped through, each of them drawn, or gone to in one
    // run, which draws only the frames whose picture is kept.
    {
        u.seek(0);
        expect(u.load(file, error) && u.current() == 0, "loaded at the start");
        while (u.current() < frames) u.step();
        expect(t.load(file, error) && t.current() == frames, "loaded and run again to the frame");
        int kept = 0;
        bool same = picture(check) == picture(game);
        for (const int k : t.keyframes()) {
            if (k >= frames) continue;
            const std::vector<u32> *x = t.thumbnail(k), *y = u.thumbnail(k);
            same = same && x && y && *x == *y;
            ++kept;
        }
        const std::vector<editor::Section> sections = t.sections();
        same = same && sections.size() == u.sections().size();
        for (const editor::Section &s : sections) {
            const std::vector<u32> *x = t.section_picture(s.start), *y = u.section_picture(s.start);
            same = same && !x == !y && (!x || *x == *y);
            kept += x != nullptr;
        }
        expect(same && kept > 0, "the kept pictures, the same of a run that draws only them");
    }
    // The frame on screen runs again alone, from the state kept of before
    // it: for a picture drawn differently, and for an edit that begins in
    // it. An edit before it runs from the snapshot, as ever.
    {
        const int at = frames - 7;
        t.seek(at);
        t.picture_changed();
        expect(t.stale() && t.frames_to(at) == 1, "the frame on screen, a frame's run away");
        t.seek(at);
        expect(picture(game) == truth(check, t, at), "run again alone, the frame is the frame from reset");
        t.run_edits_later(true);
        t.set(fire, at - 1, at, !(t.inputs(at - 1).player[0] & kButton1));
        expect(t.stale() && t.frames_to(at) == 1, "an edit in the frame on screen: a frame's run");
        t.seek(at);
        expect(picture(game) == truth(check, t, at), "after it, the frame is the frame from reset");
        t.set(fire, at - 2, at - 1, !(t.inputs(at - 2).player[0] & kButton1));
        expect(t.stale() && t.frames_to(at) > 1, "an edit a frame before: from the snapshot");
        t.seek(at);
        expect(picture(game) == truth(check, t, at), "after that, the frame is the frame from reset");
        t.run_edits_later(false);
        // As they were, for what follows (truth() ran u's game from reset).
        expect(t.load(file, error) && u.load(file, error), "loaded again");
        t.seek(frames);
        u.seek(frames);
        expect(picture(check) == picture(game), "and the two play the same");
    }
    expect(!u.shield(), "player 1 can be hit, as saved");
    // A file with a line that isn't a timeline's is refused, with what it
    // has left as it was: no number in it is taken as it stands.
    {
        const std::filesystem::path bad = std::filesystem::temp_directory_path() / ("tad_timeline_bad_" + set_name + ".txt");
        const int length = u.length();
        for (const char *line : {"poke 5 zz 1", "poke 5 fffffffffffffffffffff 1", "poke 5 80000 100", "length 2000000000",
                                 "length -3", "press coin1 2147483000 2000", "press coin1 0 2000000000", "roll 1 2000000000 1 1",
                                 "dips 123456789", "jump 3"}) {
            std::ofstream(bad) << "press coin1 10 4\n" << line << "\n";
            std::string why;
            if (u.load(bad, why) || why.empty() || u.length() != length) expect(false, line);
        }
        std::filesystem::remove(bad);
    }
    t.set_shield(true);
    expect(t.save(file, error) && u.load(file, error) && u.shield(), "can't be hit: saved and loaded");
    t.set_shield(false);
    // The DIP switches: the timeline keeps them, runs again with them, and
    // saves them when they aren't the defaults.
    if (!game.dip_settings().empty()) {
        const DipSetting &d = game.dip_settings().back();
        const DipChoice *other = nullptr;
        for (const DipChoice &c : d.choices)
            if (!other && (c.value & d.mask) != (t.default_dips() & d.mask)) other = &c;
        if (other) {
            const u32 dips = (t.default_dips() & ~d.mask) | (other->value & d.mask);
            const int was = t.current();
            t.seek(100);
            t.set_dips(dips);
            expect(t.dips() == dips && game.dips() == dips && t.stale(), "a DIP switch changed: the frames run again");
            t.seek(t.current());
            expect(t.save(file, error) && u.load(file, error) && u.dips() == dips && check.dips() == dips,
                   "DIP switches: saved and loaded");
            t.set_dips(t.default_dips());
            expect(t.save(file, error) && u.load(file, error) && u.dips() == u.default_dips(),
                   "the defaults: loaded as the defaults");
            t.seek(was);
            u.seek(was);
        }
    }
    // A write to work RAM at a frame: there each time the game runs there,
    // saved and loaded (on boards that can write it).
    if (Inspect *ins = game.inspect(); ins && ins->work_ram().words.size() > 0x100) {
        const u32 at = ins->work_ram().base + 0x101;
        t.seek(200);
        if (ins->poke(at, ins->work_ram().byte(at))) {
            t.poke(200, at, 0x5a);
            expect(t.stale(), "a write to RAM: the frames from it run again");
            t.seek(t.current());
            expect(ins->work_ram().byte(at) == 0x5a, "the write is there at its frame");
            t.seek(300);
            t.seek(200);
            expect(ins->work_ram().byte(at) == 0x5a, "... and again, gone back to");
            u.set_shield(false);
            expect(t.save(file, error) && u.load(file, error) && u.pokes() == t.pokes(), "writes to RAM: saved and loaded");
            u.seek(200);
            expect(check.inspect()->work_ram().byte(at) == 0x5a, "... and there in the loaded timeline");
            t.unpoke(200, at);
            expect(t.pokes().empty(), "taken back");
            t.seek(frames);
            u.load(file, error);
            std::printf("  writes to work RAM checked\n");
        }
    }
    std::filesystem::remove(file);

    // Cut: the inputs after it go, the game goes on from there.
    t.cut(250);
    expect(t.length() == 250 && t.current() == 250, "cut ends the timeline there");
    t.advance(Inputs{});
    expect(t.length() == 251, "playing on adds to it");

    // Played back, a control held doesn't change what was played...
    t.set(fire, 244, t.length(), false);  // fire, held from 210 (above), ends at 244
    Inputs fire_held;
    fire_held.player[0] = kButton1;
    t.seek(240);
    t.advance(fire_held);
    expect(t.length() == 251 && t.played_from(241), "a control held where more was played is ignored");
    // ...but where nothing was played to the end, it takes over from there.
    t.seek(245);
    expect(!t.played_from(245), "nothing played after 244");
    t.advance(fire_held);
    expect(t.length() == 246 && t.current() == 246 && editor::held(t.inputs(245), editor::kLanes[static_cast<size_t>(fire)]),
           "a control held where nothing more was played records from there");
    expect(picture(game) == truth(check, t, 246), "the game goes on with it");

    // A trackball rolled: kept with the frame, saved and loaded.
    Inputs rolling;
    rolling.trackball_x[0] = 7;
    rolling.trackball_y[1] = -2;
    t.advance(rolling);
    expect(t.length() == 247 && t.played_from(246), "a roll is played");
    {
        const std::filesystem::path rolls = std::filesystem::temp_directory_path() / ("tad_timeline_roll_" + set_name + ".txt");
        Timeline v(check);
        expect(t.save(rolls, error) && v.load(rolls, error) && v.length() == 247 && v.inputs(246).trackball_x[0] == 7 &&
                   v.inputs(246).trackball_y[1] == -2 && v.inputs(246).trackball_x[1] == 0,
               "a roll: saved and loaded");
        std::filesystem::remove(rolls);
    }

    std::printf("%s: %d frames, %zu snapshots (%zu KiB): %s\n", roms.string().c_str(), frames, t.snapshot_count(),
                t.snapshot_bytes() / 1024, failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
