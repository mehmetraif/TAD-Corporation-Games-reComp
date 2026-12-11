// SPDX-License-Identifier: GPL-3.0-or-later
// The libretro core, driven as a frontend drives it, on the synthetic sets
// (libretro_test DIR, DIR holding cabal/, toki/, bloodbro/, exzisus/): its
// frames and sound are the board's own for the same inputs from its ports;
// a state it serializes is the same size every frame and plays the same
// frames again (as netplay rolls back); its DIP switches are core options;
// a mod's .tadpatch plays on the set's ROMs beside it.
#include <libretro.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "editor/document.h"
#include "frontend/options.h"
#include "romset/crc32.h"
#include "synthetic.h"

using namespace tad;
using namespace synthetic;
namespace fs = std::filesystem;

namespace {

std::vector<u32> picture;
unsigned picture_w = 0, picture_h = 0;
size_t sound_frames = 0;
int frame_now = 0;
bool pixel_format_set = false;
std::map<std::string, std::string> option_values;  // key -> "Name; a|b"
std::map<std::string, std::string> option_choice;  // key -> choice
bool options_changed = false;
std::string system_dir;

bool environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        pixel_format_set = *static_cast<retro_pixel_format *>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
        return pixel_format_set;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
        option_values.clear();
        for (const retro_variable *v = static_cast<const retro_variable *>(data); v->key; ++v)
            option_values[v->key] = v->value;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto *v = static_cast<retro_variable *>(data);
        const auto it = option_choice.find(v->key);
        v->value = it == option_choice.end() ? nullptr : it->second.c_str();
        return v->value != nullptr;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *static_cast<bool *>(data) = options_changed;
        options_changed = false;
        return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *static_cast<const char **>(data) = system_dir.c_str();
        return true;
    default:
        return false;
    }
}

void video(const void *data, unsigned w, unsigned h, size_t pitch) {
    picture_w = w;
    picture_h = h;
    picture.resize(static_cast<size_t>(w) * h);
    for (unsigned y = 0; y < h; ++y)
        std::memcpy(&picture[static_cast<size_t>(y) * w], static_cast<const u8 *>(data) + y * pitch, w * 4);
}

size_t audio(const s16 *, size_t frames) {
    sound_frames += frames;
    return frames;
}

void poll() {}

// Port 1: a coin at frames 2-7, start at 20-25, then fire and right; port
// 2: up from frame 40.
s16 input(unsigned port, unsigned device, unsigned, unsigned id) {
    if (device != RETRO_DEVICE_JOYPAD) return 0;
    const int f = frame_now;
    if (port == 0) {
        if (id == RETRO_DEVICE_ID_JOYPAD_SELECT) return f >= 2 && f < 8;
        if (id == RETRO_DEVICE_ID_JOYPAD_START) return f >= 20 && f < 26;
        if (id == RETRO_DEVICE_ID_JOYPAD_B) return f >= 30 && (f / 4) % 2;
        if (id == RETRO_DEVICE_ID_JOYPAD_RIGHT) return f >= 30;
    }
    if (port == 1 && id == RETRO_DEVICE_ID_JOYPAD_UP) return f >= 40;
    return 0;
}

// The same, as the board's inputs.
Inputs inputs_at(int f) {
    Inputs in;
    if (f >= 2 && f < 8) in.player[0] |= kCoin;
    if (f >= 20 && f < 26) in.player[0] |= kStart;
    if (f >= 30 && (f / 4) % 2) in.player[0] |= kButton1;
    if (f >= 30) in.player[0] |= kRight;
    if (f >= 40) in.player[1] |= kUp;
    return in;
}

u32 crc(const std::vector<u32> &p) { return romset::crc32({reinterpret_cast<const u8 *>(p.data()), p.size() * 4}); }

bool load(const fs::path &path) {
    const std::string s = path.string();
    retro_game_info info{s.c_str(), nullptr, 0, nullptr};
    return retro_load_game(&info);
}

void board(const char *name, const fs::path &roms) {
    std::printf("%s\n", name);
    frontend::Options o;
    o.roms = roms;
    frontend::Session s;
    std::string error;
    if (!frontend::open_session(o, s, error)) return check(false, "the set opens");
    Game &game = *s.game;
    const std::string game_name = s.set.def->parent ? s.set.def->parent : s.set.def->name;

    if (!load(roms)) return check(false, "the core loads the set");
    check(pixel_format_set, "XRGB8888");
    retro_system_av_info av;
    retro_get_system_av_info(&av);
    check(av.geometry.base_width == static_cast<unsigned>(game.video().width) &&
              av.geometry.base_height == static_cast<unsigned>(game.video().height) &&
              av.timing.fps == game.video().refresh_hz && av.timing.sample_rate == game.audio_rate(),
          "its picture's size, rate and sound rate are the board's");

    // The DIP switches as options, the default first.
    check(option_values.size() == game.dip_settings().size() && !option_values.empty(), "a core option per DIP switch");
    // An option's key, by its switch's name. A frontend keeps one value for
    // each key of the core, so the key names the game too: no two games'
    // switches share one.
    const auto key_of = [&](const DipSetting &d) {
        for (const auto &[key, value] : option_values)
            if (value.starts_with(d.name + "; ")) return key;
        return std::string();
    };
    bool defaults_first = true, keys_named = true;
    for (const DipSetting &d : game.dip_settings()) {
        const std::string key = key_of(d);
        keys_named &= key.starts_with("tadrecomp_" + game_name + "_");
        const std::string &v = option_values[key];
        std::string label;
        for (const DipChoice &c : d.choices)
            if ((c.value & d.mask) == (d.default_value & d.mask)) label = c.label;
        const size_t at = v.find("; ");
        defaults_first &= at != std::string::npos && v.compare(at + 2, label.size(), label) == 0;
    }
    check(defaults_first, "each with its default choice first");
    check(keys_named, "each key with the game's name in it");

    // Frame by frame the board's own, from the ports' inputs.
    bool same = true;
    size_t samples = 0;
    sound_frames = 0;
    game.reset();
    for (frame_now = 0; frame_now < 60; ++frame_now) {
        retro_run();
        game.run_frame(inputs_at(frame_now));
        samples += game.audio().size();
        same &= picture.size() == static_cast<size_t>(game.video().width) * game.video().height &&
                std::memcmp(picture.data(), game.frame(), picture.size() * 4) == 0;
    }
    check(same, "60 frames as the board draws them");
    check(sound_frames == samples && samples > 0, "its sound, mono on both sides");

    // A state, and the frames after it again from it.
    const size_t size = retro_serialize_size();
    std::vector<u8> state(size);
    check(size > 0 && retro_serialize(state.data(), size), "a state");
    std::vector<u32> after;
    bool sizes = true;
    for (int k = 0; k < 20; ++k, ++frame_now) {
        retro_run();
        after.push_back(crc(picture));
        std::vector<u8> now(size);
        sizes &= retro_serialize_size() == size && retro_serialize(now.data(), size);
    }
    check(sizes, "the same size every frame");
    frame_now -= 20;
    check(retro_unserialize(state.data(), size), "loaded back");
    std::vector<u32> again;
    for (int k = 0; k < 20; ++k, ++frame_now) {
        retro_run();
        again.push_back(crc(picture));
    }
    check(after == again, "the 20 frames after it the same again");
    check(!retro_unserialize(state.data(), size / 2), "a state cut short: refused");

    // A DIP switch changed in the options reaches the board, as on the core's own.
    if (!game.dip_settings().empty()) {
        const DipSetting &d = game.dip_settings()[0];
        const DipChoice *other = nullptr;
        for (const DipChoice &c : d.choices)
            if ((c.value & d.mask) != (d.default_value & d.mask) && !other) other = &c;
        if (other) {
            option_choice[key_of(d)] = other->label;
            options_changed = true;
            retro_reset();
            game.reset();
            game.set_dips((game.dips() & ~d.mask) | (other->value & d.mask));
            bool alike = true;
            for (frame_now = 0; frame_now < 30; ++frame_now) {
                retro_run();
                game.run_frame(inputs_at(frame_now));
                alike &= std::memcmp(picture.data(), game.frame(), picture.size() * 4) == 0;
            }
            check(alike, "a DIP switch from the options: as the board with it set");
            option_choice.clear();
        }
    }
    retro_unload_game();
}

// A mod's patch as content: the ROMs beside it, and the system folder.
void mod(const fs::path &sets) {
    std::printf("bloodbro: a .tadpatch\n");
    frontend::Options o;
    o.roms = sets / "bloodbro";
    frontend::Session s;
    std::string error;
    if (!frontend::open_session(o, s, error, true)) return check(false, "the set opens");
    editor::Document doc(s);
    const std::vector<u8> clear(64, 15);
    doc.write_tile(0, 1, clear.data());  // char 1 drawn in the transparent pen: the text at (35,18) goes
    const fs::path patch = sets / "libretro-mod.tadpatch";
    if (!doc.save_patch(patch, error)) return check(false, "a patch saved");
    const auto text_shows = [] {
        for (frame_now = 0; frame_now < 16; ++frame_now) retro_run();
        return (picture[18 * picture_w + 35] & 0xffffff) == 0x0000ff;
    };
    if (!load(sets / "bloodbro")) return check(false, "the set loads");
    check(text_shows(), "without the patch: the text at (35,18)");
    retro_unload_game();
    check(load(patch) && !text_shows(), "the patch as content: played on the ROMs beside it");
    retro_unload_game();
    // Elsewhere: the set from the system folder.
    const fs::path away = sets / "libretro-away";
    fs::create_directories(away);
    fs::copy_file(patch, away / patch.filename(), fs::copy_options::overwrite_existing);
    system_dir = sets.string();
    check(load(away / patch.filename()) && !text_shows(), "away from them: the system folder's");
    retro_unload_game();
    system_dir.clear();
    check(!load(away / patch.filename()), "and with no system folder holding them: refused");
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::printf("usage: %s <folder of synthetic sets>\n", argv[0]);
        return 2;
    }
    const fs::path sets = argv[1];
    retro_set_environment(environment);
    retro_set_video_refresh(video);
    retro_set_audio_sample_batch(audio);
    retro_set_input_poll(poll);
    retro_set_input_state(input);
    retro_init();
    check(retro_api_version() == RETRO_API_VERSION, "libretro API 1");
    retro_system_info info;
    retro_get_system_info(&info);
    check(info.need_fullpath && std::strcmp(info.valid_extensions, "zip|tadpatch") == 0, "takes a set's zip or a patch, by path");
    retro_game_info none{nullptr, nullptr, 0, nullptr};
    check(!retro_load_game(&none), "no content: refused");
    for (const char *b : {"cabal", "toki", "bloodbro", "exzisus"}) board(b, sets / b);
    mod(sets);
    retro_deinit();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
