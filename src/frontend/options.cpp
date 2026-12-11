// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/options.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

#include "boards/games.h"
#include "boards/inspect.h"
#include "cpu/m68k/m68k.h"
#include "cpu/m68k/m68k_native.h"
#include "romset/patch.h"

namespace tad::frontend {

namespace fs = std::filesystem;

namespace {

// --cover: at exit, the addresses of the 68000 instructions that ran, added
// to those already in the file (hex, one a line), for tadrecomp-gen.
fs::path cover_path;

void write_cover() {
    std::vector<u32> pcs = m68k::covered();
    {
        std::ifstream in(cover_path);
        std::string line;
        while (std::getline(in, line)) {
            line = line.substr(0, line.find('#'));
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
            pcs.push_back(static_cast<u32>(std::strtoul(line.c_str(), nullptr, 16)));
        }
    }
    std::sort(pcs.begin(), pcs.end());
    pcs.erase(std::unique(pcs.begin(), pcs.end()), pcs.end());
    std::ofstream out(cover_path, std::ios::trunc);
    out << "# 68000 instructions that ran (tadrecomp-gen --cover)\n";
    char buf[16];
    for (u32 pc : pcs) {
        std::snprintf(buf, sizeof buf, "%06x\n", pc);
        out << buf;
    }
    std::fprintf(stderr, "%zu instruction addresses in %s\n", pcs.size(), cover_path.string().c_str());
}

std::string trim(std::string s) {
    const char *ws = " \t\r\n";
    const size_t a = s.find_first_not_of(ws);
    if (a == std::string::npos) return {};
    const size_t b = s.find_last_not_of(ws);
    return s.substr(a, b - a + 1);
}

void add_features(Options &o, const std::string &list) {
    std::stringstream ss(list);
    std::string item;
    while (std::getline(ss, item, ',')) {
        item = trim(item);
        if (item.empty()) continue;
        const size_t eq = item.find('=');
        if (eq != std::string::npos) {
            o.features[trim(item.substr(0, eq))] = trim(item.substr(eq + 1));
        } else if (item[0] == '-') {
            o.features[item.substr(1)] = "0";
        } else {
            o.features[item] = "1";
        }
    }
}

}  // namespace

std::string Options::feature(const std::string &name, const std::string &fallback) const {
    auto it = features.find(name);
    return it == features.end() ? fallback : it->second;
}

std::string default_set(const char *argv0, const char *builtin) {
    if (builtin && *builtin) return builtin;
    if (!argv0) return {};
    const std::string stem = fs::path(argv0).stem().string();
    return find_set(stem) ? stem : std::string();
}

bool parse_options(int argc, char **argv, bool headless, const char *builtin_set, Options &o, std::string &error) {
    o.game = default_set(argc > 0 ? argv[0] : nullptr, builtin_set);
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        std::string value;
        bool has_value = false;
        if (arg.rfind("--", 0) == 0) {
            const size_t eq = arg.find('=');
            if (eq != std::string::npos) {
                value = arg.substr(eq + 1);
                arg = arg.substr(0, eq);
                has_value = true;
            }
        }
        auto take = [&](std::string &out) -> bool {
            if (has_value) {
                out = value;
                return true;
            }
            if (i + 1 >= argc) {
                error = arg + " needs a value";
                return false;
            }
            out = argv[++i];
            return true;
        };
        std::string v;
        if (arg == "--roms" || arg == "--rom") {
            if (!take(v)) return false;
            o.roms = v;
        } else if (arg == "--game" || arg == "--set") {
            if (!take(o.game)) return false;
        } else if (arg == "--settings") {
            if (!take(v)) return false;
            o.settings = v;
        } else if (arg == "--saves") {
            if (!take(v)) return false;
            o.saves = v;
        } else if (arg == "--features") {
            if (!take(v)) return false;
            add_features(o, v);
        } else if (arg == "--patch") {
            if (!take(v)) return false;
            o.patches.emplace_back(v);
        } else if (arg == "--interpret") {
            o.interpret = true;
        } else if (arg == "--cover") {
            if (!take(v)) return false;
            o.cover = v;
        } else if (arg == "--fullscreen") {
            o.fullscreen = true;
        } else if (arg == "--windowed") {
            o.fullscreen = false;
        } else if (arg == "--list") {
            o.list = true;
        } else if (arg == "--help" || arg == "-h") {
            o.help = true;
        } else if (arg == "--version") {
            o.version = true;
        } else if (headless && arg == "--frames") {
            if (!take(v)) return false;
            o.frames = std::atoi(v.c_str());
            if (o.frames < 0) {
                error = "--frames must be 0 or more";
                return false;
            }
        } else if (headless && arg == "--screenshot") {
            if (!take(v)) return false;
            o.screenshot = v;
        } else if (headless && arg == "--wav") {
            if (!take(v)) return false;
            o.wav = v;
        } else if (headless && arg == "--press") {
            if (!take(v)) return false;
            const size_t colon = v.find(':');
            if (colon == std::string::npos) {
                error = "--press takes FRAME:CONTROL[,CONTROL...]";
                return false;
            }
            o.presses.emplace_back(std::atoi(v.substr(0, colon).c_str()), v.substr(colon + 1));
        } else if (headless && arg == "--agent") {
            o.agent = true;
        } else if (headless && arg == "--scene") {
            if (!take(v)) return false;
            o.scene = v;
        } else if (!arg.empty() && arg[0] != '-' && o.roms.empty()) {
            o.roms = arg;
        } else {
            error = "unknown option " + arg;
            return false;
        }
    }
    return true;
}

std::string usage(const char *program, bool headless) {
    std::string s = "usage: ";
    s += program;
    s += " --roms <zip or folder> [options]\n"
         "  --roms, --rom PATH   your dump of the game: a zip, a folder of its files,\n"
         "                       or a folder holding <set>.zip\n"
         "  --game SET           which set to play (see --list); by default this\n"
         "                       program's own, else found from the files\n"
         "  --settings FILE      settings.ini (controls, DIP switches, display)\n"
         "  --saves DIR          where screenshots and saves go\n"
         "  --features LIST      name=value,name,-name: display_shape=0|1|2 (4:3,\n"
         "                       whole pixels, fill), smooth, vsync, speed=1|2|4|8\n"
         "                       (fast forward; F9 and Shift+F9 change it)\n"
         "  --patch FILE         apply your edits (.tadpatch, from tadedit) to the ROMs;\n"
         "                       can be given more than once\n"
         "  --interpret          run the 68000 program in the interpreter, not the code\n"
         "                       generated from your dump (if the program has it)\n"
         "  --cover FILE         add the addresses of the 68000 code that ran to FILE,\n"
         "                       for tadrecomp-gen (interprets, like --interpret)\n"
         "  --fullscreen         start full screen\n"
         "  --list               list the sets and exit\n"
         "  --version            print the version and exit\n";
    if (headless) {
        s += "  --frames N           frames to run (default 600)\n"
             "  --screenshot FILE    write the last frame as PNG\n"
             "  --wav FILE           write the sound as WAV\n"
             "  --press F:C[,C]      hold controls from frame F for 6 frames: coin1, start1,\n"
             "                       p1_up/down/left/right, p1_b1..b3, the same for p2 (to p6), service\n"
             "  --scene NAME         games begin at this scene (Blood Bros.: 1-1 to 5-4)\n"
             "  --agent              a player of its own plays player 1 (Blood Bros.): coin,\n"
             "                       start, aims and fires; enemies take one hit, nothing\n"
             "                       hits it and its lives are kept. With --cover, to reach\n"
             "                       code a person seldom does (the bosses, the ending)\n";
    }
    return s;
}

// ---------------------------------------------------------------------------

bool Ini::load(const fs::path &path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line, current;
    for (bool first = true; std::getline(f, line); first = false) {
        // The mark some editors put before UTF-8 text isn't the first
        // section's name.
        if (first && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            current = trim(line.substr(1, line.size() - 2));
            if (!sections_.count(current)) order_.push_back(current);
            sections_[current];
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        set(current, trim(line.substr(0, eq)), trim(line.substr(eq + 1)));
    }
    return true;
}

bool Ini::save(const fs::path &path) const {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    const fs::path tmp = fs::path(path).concat(".tmp");
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return false;
        bool first = true;
        for (const auto &name : order_) {
            const auto &sec = sections_.at(name);
            if (!first) f << "\n";
            first = false;
            if (!name.empty()) f << "[" << name << "]\n";
            for (const auto &[k, v] : sec) f << k << " = " << v << "\n";
        }
        if (!f) return false;
    }
    fs::rename(tmp, path, ec);
    return !ec;
}

std::string Ini::get(const std::string &section, const std::string &key, const std::string &fallback) const {
    auto s = sections_.find(section);
    if (s == sections_.end()) return fallback;
    auto k = s->second.find(key);
    return k == s->second.end() ? fallback : k->second;
}

bool Ini::has(const std::string &section, const std::string &key) const {
    auto s = sections_.find(section);
    return s != sections_.end() && s->second.count(key);
}

void Ini::set(const std::string &section, const std::string &key, const std::string &value) {
    if (!sections_.count(section)) order_.push_back(section);
    sections_[section][key] = value;
}

void Ini::erase(const std::string &section, const std::string &key) {
    auto s = sections_.find(section);
    if (s == sections_.end() || !s->second.erase(key) || !s->second.empty()) return;
    sections_.erase(s);
    std::erase(order_, section);
}

const std::map<std::string, std::string> *Ini::section(const std::string &name) const {
    auto s = sections_.find(name);
    return s == sections_.end() ? nullptr : &s->second;
}

// ---------------------------------------------------------------------------

bool open_session(const Options &o, Session &session, std::string &error, bool keep_dump) {
    if (o.roms.empty()) {
        error = "no ROMs given: start it with --roms <your zip or folder>";
        return false;
    }
    std::error_code ec;
    if (!fs::exists(o.roms, ec)) {
        error = "no file or folder at " + o.roms.string();
        return false;
    }
    if (!o.game.empty() && !find_set(o.game)) {
        error = "unknown set '" + o.game + "' (see --list)";
        return false;
    }
    const romset::SetDef *def = identify_set(o.roms, o.game);
    if (!def) {
        error = "none of the sets this program plays is in " + o.roms.string();
        return false;
    }
    const romset::FileSource files = romset::sources_for(*def, o.roms);
    const romset::LoadReport report = romset::load(*def, files, session.set);
    if (!report.ok) {
        error = "the set " + std::string(def->name) + " couldn't be loaded from " + o.roms.string() + ": " +
                trim(report.summary());
        return false;
    }
    std::fprintf(stderr, "the set %s (%s)\n", def->name, def->title);
    if (!report.grown.empty()) std::fprintf(stderr, "note: %s\n", trim(report.summary()).c_str());
    else if (!report.wrong_crc.empty()) std::fprintf(stderr, "warning: %s\n", trim(report.summary()).c_str());
    for (const std::string &name : report.optional_missing)
        std::fprintf(stderr, "note: %s is not in the dump; the game doesn't need it\n", name.c_str());
    if (keep_dump) session.dumped = session.set;
    for (const fs::path &p : o.patches) {
        romset::Patch patch;
        if (!romset::load_patch(p, patch, error) || !romset::apply_patch(session.set, patch, error)) {
            error = p.string() + ": " + error;
            return false;
        }
        std::fprintf(stderr, "patch %s applied\n", p.string().c_str());
        session.patches.push_back(std::move(patch));
    }
    m68k::set_native_enabled(!o.interpret && o.cover.empty());
    if (!o.cover.empty()) {
        m68k::set_coverage(true);
        if (cover_path.empty()) std::atexit(write_cover);
        cover_path = o.cover;
    }
    session.game = create_game(session.set, error);
    return session.game != nullptr;
}

std::string dips_section(const romset::SetDef &set) { return std::string("dips.") + (set.parent ? set.parent : set.name); }

bool move_old_dips(const Game &game, Ini &ini, const std::string &section) {
    bool moved = false;
    for (const DipSetting &d : game.dip_settings()) {
        if (!ini.has("dips", d.name) || ini.has(section, d.name)) continue;
        const std::string value = ini.get("dips", d.name);
        for (const DipChoice &c : d.choices) {
            if (c.label != value) continue;
            ini.set(section, d.name, value);
            ini.erase("dips", d.name);
            moved = true;
            break;
        }
    }
    return moved;
}

void apply_dips(Game &game, const Ini &ini, const std::string &section) {
    u32 dips = game.dips();
    for (const DipSetting &d : game.dip_settings()) {
        if (!ini.has(section, d.name)) continue;
        const std::string want = ini.get(section, d.name);
        bool found = false;
        for (const DipChoice &c : d.choices) {
            if (c.label == want) {
                dips = (dips & ~d.mask) | (c.value & d.mask);
                found = true;
                break;
            }
        }
        if (!found)
            std::fprintf(stderr, "warning: [%s] %s = %s is not one of its choices\n", section.c_str(), d.name.c_str(),
                         want.c_str());
    }
    game.set_dips(dips);
}

void store_dips(const Game &game, Ini &ini, const std::string &section) {
    const u32 dips = game.dips();
    for (const DipSetting &d : game.dip_settings()) {
        for (const DipChoice &c : d.choices) {
            if ((dips & d.mask) == (c.value & d.mask)) {
                ini.set(section, d.name, c.label);
                break;
            }
        }
    }
}

fs::path nvram_path(const Options &o, const Session &session) {
    std::string name = session.set.def->name;
    if (Inspect *in = session.game->inspect())
        if (const std::optional<int> players = in->players(); players && *players > 2)
            name += "-" + std::to_string(*players) + "p";
    return (o.saves.empty() ? fs::path(".") : o.saves) / (name + ".hi");
}

std::vector<u8> load_nvram(Game &game, const fs::path &path) {
    std::vector<u8> data;
    std::ifstream f(path, std::ios::binary);
    if (f) data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    game.load_nvram(data);
    return data;
}

bool store_nvram(const Game &game, const fs::path &path, std::vector<u8> &written) {
    const std::vector<u8> data = game.save_nvram();
    if (data.empty() || data == written) return true;
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    // Whole or not at all: a new file, then in the old one's place.
    fs::path part = path;
    part += ".part";
    {
        std::ofstream f(part, std::ios::binary | std::ios::trunc);
        if (!f.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()))) return false;
    }
    fs::rename(part, path, ec);
    if (ec) return false;
    written = data;
    return true;
}

int next_speed(int speed, int step) {
    constexpr int n = static_cast<int>(std::size(kSpeeds));
    int at = 0;
    while (at + 1 < n && kSpeeds[at + 1] <= speed) ++at;
    return kSpeeds[((at + step) % n + n) % n];
}

int parse_speed(const std::string &text) {
    const int asked = std::atoi(text.c_str());
    int speed = kSpeeds[0];
    for (int s : kSpeeds)
        if (s <= asked) speed = s;
    return speed;
}

}  // namespace tad::frontend
