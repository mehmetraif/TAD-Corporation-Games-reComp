// SPDX-License-Identifier: GPL-3.0-or-later
// Command line and settings file, shared by the window and headless programs.
//
// The options follow the recomp program contract of OSD/OS
// (modules/arcade/recomp-projects.json there): a program per game, started as
//   <game> --roms <zip or folder> --settings <dir>/settings.ini
//          --saves <dir>/saves [--fullscreen] [--features a=1,-b,c]
#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "boards/game.h"
#include "romset/patch.h"
#include "romset/romset.h"

namespace tad::frontend {

struct Options {
    std::filesystem::path roms;      // --roms / --rom: a zip, or a folder of files or of zips
    std::string game;                // --game: the set; by default the program's own, else found from the files
    std::filesystem::path settings;  // --settings: settings.ini
    std::filesystem::path saves;     // --saves: folder for screenshots and saves
    bool fullscreen = false;
    std::map<std::string, std::string> features;  // --features: "name=value", "name" (=1), "-name" (=0)
    std::vector<std::filesystem::path> patches;    // --patch: edits (.tadpatch) applied to the ROMs, in order
    bool interpret = false;          // --interpret: no code generated from the dump; the 68000 interpreted
    std::filesystem::path cover;     // --cover: where to add the addresses of the 68000 code that ran
    bool list = false;
    bool help = false;
    bool version = false;

    // Headless runner only.
    int frames = 600;
    std::filesystem::path screenshot;
    std::filesystem::path wav;
    std::vector<std::pair<int, std::string>> presses;  // --press FRAME:CONTROL[,CONTROL]
    bool agent = false;   // --agent: a player of its own plays player 1 (frontend/agent.h)
    std::string scene;    // --scene: games begin at this scene ("5-4"), where the board knows them

    std::string feature(const std::string &name, const std::string &fallback = "") const;
};

// The set this program plays when nothing says otherwise: the build's own
// (`builtin`, for a program per game), else the program file's name if it
// names a set.
std::string default_set(const char *argv0, const char *builtin);

bool parse_options(int argc, char **argv, bool headless, const char *builtin_set, Options &out, std::string &error);
std::string usage(const char *program, bool headless);

// A small INI file: [section] then key = value lines; ';' and '#' comments.
class Ini {
public:
    bool load(const std::filesystem::path &path);
    bool save(const std::filesystem::path &path) const;
    std::string get(const std::string &section, const std::string &key, const std::string &fallback = "") const;
    bool has(const std::string &section, const std::string &key) const;
    void set(const std::string &section, const std::string &key, const std::string &value);
    // Takes a key out, and its section with its last key.
    void erase(const std::string &section, const std::string &key);
    const std::map<std::string, std::string> *section(const std::string &name) const;

private:
    std::vector<std::string> order_;
    std::map<std::string, std::map<std::string, std::string>> sections_;
};

// A game ready to run: its loaded ROMs (which the game points into) and the
// runtime. Prints the set it plays, or the reason it can't, to stderr.
struct Session {
    romset::LoadedSet set;
    std::unique_ptr<Game> game;
    romset::LoadedSet dumped;              // the ROMs as loaded, before patches (kept when asked)
    std::vector<romset::Patch> patches;    // those applied, in order
};
// Loads the set, applies the options' patches and creates the game. With
// `keep_dump`, keeps a copy of the ROMs before the patches in `dumped`.
bool open_session(const Options &options, Session &session, std::string &error, bool keep_dump = false);

// What a game keeps between runs (Game::save_nvram(): Blood Bros.'s high
// score table), in the saves folder (else the current one): <set>.hi, or
// with four or six players <set>-4p.hi or <set>-6p.hi, a table for each.
std::filesystem::path nvram_path(const Options &options, const Session &session);
// Gives the game what the file keeps, or nothing where there is none (the
// game keeps it from then on), and returns what was read.
std::vector<u8> load_nvram(Game &game, const std::filesystem::path &path);
// Writes what the game keeps now, where it has some and it isn't `written`
// (what the file has: what was read or last written), then it is.
bool store_nvram(const Game &game, const std::filesystem::path &path, std::vector<u8> &written);

// DIP switches by name and choice label, in a section of settings.ini for
// each game ("dips.bloodbro", the same for every version of it): games
// share names ("Lives", "Bonus Life") with other choices.
std::string dips_section(const romset::SetDef &set);
void apply_dips(Game &game, const Ini &ini, const std::string &section);
void store_dips(const Game &game, Ini &ini, const std::string &section);
// Up to 0.0.3 one [dips] was every game's: moves out of it, into `section`,
// each of this game's switches that it has there with one of its choices
// and `section` hasn't. True: something moved.
bool move_old_dips(const Game &game, Ini &ini, const std::string &section);

// Game speed: the frames run for each frame shown (fast forward). F9 takes
// the next, Shift+F9 the one before; `--features speed=N` or [game] speed
// in settings.ini the one to start at.
inline constexpr int kSpeeds[] = {1, 2, 4, 8};
// The speed `step` places on from `speed` (+1 faster, -1 slower), wrapping.
int next_speed(int speed, int step);
// The fastest of kSpeeds not over the number in `text`; 1 for no number.
int parse_speed(const std::string &text);

}  // namespace tad::frontend
