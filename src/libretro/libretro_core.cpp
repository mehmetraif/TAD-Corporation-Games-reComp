// SPDX-License-Identifier: GPL-3.0-or-later
// TAD reComp as a libretro core (tadrecomp_libretro): the four boards for
// RetroArch and OSD/OS's libretro module, whose netplay carries the LAN.
//
// Content: a set's zip (as the programs' --roms takes it), or a mod's
// .tadpatch, played on the ROMs beside it (else in the system folder).
// Each port is a player (1 to 6: the games read 1 and 2, a mod may read
// more): the d-pad or left stick, B fire (button 1), A button 2, Y button 3,
// Select coin, Start start, L3 service; on trackball sets the right stick
// (and port 1's mouse) rolls the trackball. The DIP switches are core
// options. Save states are the boards' own, so netplay can roll back.
#include <libretro.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "frontend/options.h"
#include "romset/patch.h"

#ifndef TADRECOMP_VERSION
#define TADRECOMP_VERSION "dev"
#endif

using namespace tad;
namespace fs = std::filesystem;

namespace {

retro_environment_t environ_cb;
retro_video_refresh_t video_cb;
retro_audio_sample_batch_t audio_batch_cb;
retro_input_poll_t input_poll_cb;
retro_input_state_t input_state_cb;
retro_log_printf_t log_cb;

std::unique_ptr<frontend::Session> session;
std::vector<s16> stereo;
size_t state_size = 0;

// The DIP switches as core options: a key and "Name; default|other|..." each.
struct DipOption {
    std::string key, value;
    const DipSetting *setting;
};
std::vector<DipOption> dip_options;

void say(retro_log_level level, const char *format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (log_cb) log_cb(level, "%s\n", text);
    else std::fprintf(stderr, "tadrecomp_libretro: %s\n", text);
}

// What a core option can't hold in a choice: its separators.
std::string option_text(std::string s) {
    for (char &c : s)
        if (c == '|' || c == ';') c = '/';
    return s;
}

// A core option's key for a switch: the game's name and the switch's in
// small letters, digits and "_". A frontend keeps one value for each key
// of the core, so a key can't be the same for two games' switches.
std::string option_key(const romset::SetDef &set, const std::string &name) {
    std::string key = std::string("tadrecomp_") + (set.parent ? set.parent : set.name) + "_";
    for (const char ch : name) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalnum(c)) key += static_cast<char>(std::tolower(c));
        else if (key.back() != '_') key += '_';
    }
    while (key.back() == '_') key.pop_back();
    return key;
}

void set_dip_options(Game &game, const romset::SetDef &set) {
    dip_options.clear();
    for (const DipSetting &d : game.dip_settings()) {
        if (d.choices.empty()) continue;
        std::string value = option_text(d.name) + "; ";
        // The default first: a frontend takes the first choice as the default.
        std::vector<const DipChoice *> order;
        for (const DipChoice &c : d.choices)
            if ((c.value & d.mask) == (d.default_value & d.mask)) order.push_back(&c);
        for (const DipChoice &c : d.choices)
            if ((c.value & d.mask) != (d.default_value & d.mask)) order.push_back(&c);
        for (size_t i = 0; i < order.size(); ++i) value += (i ? "|" : "") + option_text(order[i]->label);
        dip_options.push_back({option_key(set, d.name), value, &d});
    }
    std::vector<retro_variable> vars;
    for (const DipOption &o : dip_options) vars.push_back({o.key.c_str(), o.value.c_str()});
    vars.push_back({nullptr, nullptr});
    environ_cb(RETRO_ENVIRONMENT_SET_VARIABLES, vars.data());
}

// The DIP switches as the core options have them now.
void read_dip_options(Game &game) {
    u32 dips = game.dips();
    for (const DipOption &o : dip_options) {
        retro_variable var{o.key.c_str(), nullptr};
        if (!environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) || !var.value) continue;
        for (const DipChoice &c : o.setting->choices)
            if (option_text(c.label) == var.value) dips = (dips & ~o.setting->mask) | (c.value & o.setting->mask);
    }
    if (dips != game.dips()) game.set_dips(dips);
}

void describe_inputs() {
    static const std::pair<unsigned, const char *> kButtons[] = {
        {RETRO_DEVICE_ID_JOYPAD_UP, "Up"},       {RETRO_DEVICE_ID_JOYPAD_DOWN, "Down"},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, "Left"},   {RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right"},
        {RETRO_DEVICE_ID_JOYPAD_B, "Button 1"},  {RETRO_DEVICE_ID_JOYPAD_A, "Button 2"},
        {RETRO_DEVICE_ID_JOYPAD_Y, "Button 3"},  {RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin"},
        {RETRO_DEVICE_ID_JOYPAD_START, "Start"}, {RETRO_DEVICE_ID_JOYPAD_L3, "Service"},
    };
    std::vector<retro_input_descriptor> d;
    for (unsigned port = 0; port < kMostPlayers; ++port)
        for (const auto &[id, name] : kButtons) d.push_back({port, RETRO_DEVICE_JOYPAD, 0, id, name});
    d.push_back({0, 0, 0, 0, nullptr});
    environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, d.data());

    static const retro_controller_description kPad[] = {{"RetroPad", RETRO_DEVICE_JOYPAD}};
    std::vector<retro_controller_info> ports(kMostPlayers, {kPad, 1});
    ports.push_back({nullptr, 0});
    environ_cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, ports.data());
}

Inputs read_inputs(bool trackball) {
    constexpr int kDeadzone = 0x3333;  // 0.4 of the stick's travel
    Inputs in;
    for (unsigned port = 0; port < kMostPlayers; ++port) {
        const auto held = [&](unsigned id) { return input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, id) != 0; };
        const auto axis = [&](unsigned stick, unsigned id) {
            return static_cast<int>(input_state_cb(port, RETRO_DEVICE_ANALOG, stick, id));
        };
        u32 &c = in.player[port];
        const int lx = axis(RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
        const int ly = axis(RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
        if (held(RETRO_DEVICE_ID_JOYPAD_UP) || ly < -kDeadzone) c |= kUp;
        if (held(RETRO_DEVICE_ID_JOYPAD_DOWN) || ly > kDeadzone) c |= kDown;
        if (held(RETRO_DEVICE_ID_JOYPAD_LEFT) || lx < -kDeadzone) c |= kLeft;
        if (held(RETRO_DEVICE_ID_JOYPAD_RIGHT) || lx > kDeadzone) c |= kRight;
        if (held(RETRO_DEVICE_ID_JOYPAD_B)) c |= kButton1;
        if (held(RETRO_DEVICE_ID_JOYPAD_A)) c |= kButton2;
        if (held(RETRO_DEVICE_ID_JOYPAD_Y)) c |= kButton3;
        if (held(RETRO_DEVICE_ID_JOYPAD_SELECT)) c |= kCoin;
        if (held(RETRO_DEVICE_ID_JOYPAD_START)) c |= kStart;
        if (held(RETRO_DEVICE_ID_JOYPAD_L3)) in.service = true;
        if (trackball && port < 2) {
            // The right stick rolls it, as the programs' pads do.
            const int rx = axis(RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X);
            const int ry = axis(RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y);
            if (std::abs(rx) > 0x1333) in.trackball_x[port] += rx * 12 / 32767;
            if (std::abs(ry) > 0x1333) in.trackball_y[port] += ry * 12 / 32767;
            if (port == 0) {
                in.trackball_x[0] += input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X);
                in.trackball_y[0] += input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y);
                if (input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT)) c |= kButton1;
                if (input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT)) c |= kButton2;
            }
        }
    }
    return in;
}

bool open(const fs::path &content, std::string &error) {
    frontend::Options o;
    o.roms = content;
    if (content.extension() == ".tadpatch") {
        // A mod: its set's ROMs beside it, else in the frontend's system folder.
        romset::Patch patch;
        if (!romset::load_patch(content, patch, error)) return false;
        o.game = patch.set;
        o.patches = {content};
        o.roms = content.parent_path();
        auto s = std::make_unique<frontend::Session>();
        if (frontend::open_session(o, *s, error)) {
            session = std::move(s);
            return true;
        }
        const char *system = nullptr;
        if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system) || !system) return false;
        o.roms = system;
    }
    auto s = std::make_unique<frontend::Session>();
    if (!frontend::open_session(o, *s, error)) return false;
    session = std::move(s);
    return true;
}

}  // namespace

RETRO_API void retro_set_environment(retro_environment_t cb) {
    environ_cb = cb;
    retro_log_callback log{};
    if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log)) log_cb = log.log;
}
RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t) {}
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }

RETRO_API void retro_init() {}
RETRO_API void retro_deinit() { session.reset(); }
RETRO_API unsigned retro_api_version() { return RETRO_API_VERSION; }

RETRO_API void retro_get_system_info(retro_system_info *info) {
    *info = {};
    info->library_name = "TAD reComp";
    info->library_version = TADRECOMP_VERSION;
    info->valid_extensions = "zip|tadpatch";
    info->need_fullpath = true;  // the zip itself, read as the programs read it
    info->block_extract = true;
}

RETRO_API void retro_get_system_av_info(retro_system_av_info *info) {
    *info = {};
    if (!session) return;
    const VideoInfo v = session->game->video();
    info->geometry.base_width = info->geometry.max_width = static_cast<unsigned>(v.width);
    info->geometry.base_height = info->geometry.max_height = static_cast<unsigned>(v.height);
    info->geometry.aspect_ratio = static_cast<float>(v.aspect);
    info->timing.fps = v.refresh_hz;
    info->timing.sample_rate = session->game->audio_rate();
}

RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}

RETRO_API bool retro_load_game(const retro_game_info *game) {
    if (!game || !game->path) {
        say(RETRO_LOG_ERROR, "no content: give it a set's zip or a .tadpatch");
        return false;
    }
    retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
        say(RETRO_LOG_ERROR, "the frontend has no XRGB8888");
        return false;
    }
    std::string error;
    if (!open(fs::path(reinterpret_cast<const char8_t *>(game->path)), error)) {
        say(RETRO_LOG_ERROR, "%s", error.c_str());
        session.reset();
        return false;
    }
    say(RETRO_LOG_INFO, "%s (%s)", session->set.def->title, session->set.def->name);
    describe_inputs();
    set_dip_options(*session->game, *session->set.def);
    read_dip_options(*session->game);
    std::vector<u8> state;
    state_size = session->game->save_state(state) ? state.size() : 0;
    return true;
}

RETRO_API bool retro_load_game_special(unsigned, const retro_game_info *, size_t) { return false; }

RETRO_API void retro_unload_game() {
    session.reset();
    dip_options.clear();
    state_size = 0;
}

RETRO_API unsigned retro_get_region() { return RETRO_REGION_NTSC; }

RETRO_API void retro_reset() {
    if (session) session->game->reset();
}

RETRO_API void retro_run() {
    if (!session) return;
    Game &game = *session->game;
    bool changed = false;
    if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &changed) && changed) read_dip_options(game);
    input_poll_cb();
    game.run_frame(read_inputs(game.uses_trackball()));
    const VideoInfo v = game.video();
    video_cb(game.frame(), static_cast<unsigned>(v.width), static_cast<unsigned>(v.height),
             static_cast<size_t>(v.width) * 4);
    // Mono to both sides.
    const std::vector<s16> &mono = game.audio();
    stereo.resize(mono.size() * 2);
    for (size_t i = 0; i < mono.size(); ++i) stereo[2 * i] = stereo[2 * i + 1] = mono[i];
    for (size_t done = 0, n = 1; done < mono.size() && n; done += n)
        n = audio_batch_cb(stereo.data() + 2 * done, mono.size() - done);
}

// A board's state is the same size from frame to frame: netplay needs that.
RETRO_API size_t retro_serialize_size() { return state_size; }

RETRO_API bool retro_serialize(void *data, size_t size) {
    std::vector<u8> state;
    if (!session || !session->game->save_state(state) || state.size() > size) return false;
    std::memcpy(data, state.data(), state.size());
    std::memset(static_cast<u8 *>(data) + state.size(), 0, size - state.size());
    return true;
}

RETRO_API bool retro_unserialize(const void *data, size_t size) {
    if (!session || size < state_size) return false;
    return session->game->load_state({static_cast<const u8 *>(data), state_size});
}

RETRO_API void retro_cheat_reset() {}
RETRO_API void retro_cheat_set(unsigned, bool, const char *) {}
RETRO_API void *retro_get_memory_data(unsigned) { return nullptr; }
RETRO_API size_t retro_get_memory_size(unsigned) { return 0; }
