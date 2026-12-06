// SPDX-License-Identifier: GPL-3.0-or-later
// tadrecomp: plays a game in an SDL3 window, with sound, keyboard and gamepads.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "boards/games.h"
#include "frontend/controls.h"
#include "frontend/options.h"
#include "frontend/png.h"

using namespace tad;
using namespace tad::frontend;

#ifndef TADRECOMP_SET
#define TADRECOMP_SET ""  // the launcher: any set, by --game or from the files
#endif

namespace {

// Default keys; a [keyboard] line takes a comma-separated list of SDL key names.
const std::pair<const char *, const char *> kDefaultKeys[] = {
    {"p1_up", "Up"},     {"p1_down", "Down"},  {"p1_left", "Left"}, {"p1_right", "Right"},
    {"p1_b1", "Left Ctrl, Z"}, {"p1_b2", "Left Alt, X"}, {"p1_b3", "Space, C"},
    {"start1", "1"},     {"coin1", "5"},
    {"p2_up", "R"},      {"p2_down", "F"},     {"p2_left", "D"},    {"p2_right", "G"},
    {"p2_b1", "A"},      {"p2_b2", "S"},       {"p2_b3", "Q"},
    {"start2", "2"},     {"coin2", "6"},       {"service", "9"},
};

// Gamepad actions, as OSD/OS writes them to [gamepad1] and [gamepad2]: SDL
// gamepad button names, or lefttrigger/righttrigger, or none.
const std::pair<const char *, const char *> kDefaultPad[] = {
    {"b1", "a"}, {"b2", "b"}, {"b3", "x"}, {"coin", "back"}, {"start", "start"},
};

struct KeyBinding {
    std::string control;
    std::vector<SDL_Scancode> keys;
};

struct PadBinding {
    u32 control;
    SDL_GamepadButton button = SDL_GAMEPAD_BUTTON_INVALID;
    SDL_GamepadAxis axis = SDL_GAMEPAD_AXIS_INVALID;
};

struct Pad {
    SDL_Gamepad *pad;
    SDL_JoystickID id;
    int player;
};

std::vector<std::string> split_list(const std::string &s) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        const size_t end = s.find(',', start);
        std::string item = s.substr(start, end == std::string::npos ? std::string::npos : end - start);
        const size_t a = item.find_first_not_of(" \t"), b = item.find_last_not_of(" \t");
        if (a != std::string::npos) out.push_back(item.substr(a, b - a + 1));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return out;
}

std::string pad_guid(SDL_JoystickID id) {
    char buf[64];
    SDL_GUIDToString(SDL_GetGamepadGUIDForID(id), buf, sizeof buf);
    std::string s = buf;
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

class App {
public:
    App(const Options &o, Session &session) : o_(o), session_(session), game_(*session.game) {}
    ~App();
    bool init(std::string &error);
    void run();

private:
    void load_settings();
    void pad_added(SDL_JoystickID id);
    void pad_removed(SDL_JoystickID id);
    Inputs read_inputs();
    void present();
    void screenshot();
    void push_audio();

    const Options &o_;
    Session &session_;
    Game &game_;
    Ini ini_;
    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    SDL_Texture *texture_ = nullptr;
    SDL_AudioStream *audio_ = nullptr;
    std::vector<KeyBinding> keys_;
    std::vector<PadBinding> pad_bindings_[2];
    std::vector<Pad> pads_;
    int shape_ = 0;  // 0: the cabinet's 4:3, 1: whole pixels, 2: fill the window
    bool paused_ = false;
    bool fullscreen_ = false;
    float mouse_dx_ = 0, mouse_dy_ = 0;
};

App::~App() {
    for (Pad &p : pads_) SDL_CloseGamepad(p.pad);
    if (audio_) SDL_DestroyAudioStream(audio_);
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
}

void App::load_settings() {
    if (!o_.settings.empty()) ini_.load(o_.settings);
    bool changed = false;
    for (const auto &[k, v] : kDefaultKeys)
        if (!ini_.has("keyboard", k)) ini_.set("keyboard", k, v), changed = true;
    for (int p = 1; p <= 2; ++p) {
        const std::string sec = "gamepad" + std::to_string(p);
        for (const auto &[k, v] : kDefaultPad)
            if (!ini_.has(sec, k)) ini_.set(sec, k, v), changed = true;
    }
    for (const DipSetting &d : game_.dip_settings())
        if (!ini_.has("dips", d.name)) changed = true;
    apply_dips(game_, ini_);
    store_dips(game_, ini_);
    // Written back with what was missing, so there is a file to edit.
    if (changed && !o_.settings.empty() && !ini_.save(o_.settings))
        std::fprintf(stderr, "warning: couldn't write %s\n", o_.settings.string().c_str());

    for (const auto &[k, v] : kDefaultKeys) {
        KeyBinding b{k, {}};
        for (const std::string &name : split_list(ini_.get("keyboard", k))) {
            const SDL_Scancode sc = SDL_GetScancodeFromName(name.c_str());
            if (sc != SDL_SCANCODE_UNKNOWN) b.keys.push_back(sc);
            else std::fprintf(stderr, "warning: [keyboard] %s: no key named '%s'\n", k, name.c_str());
        }
        keys_.push_back(std::move(b));
    }
    const std::pair<const char *, u32> actions[] = {
        {"b1", kButton1}, {"b2", kButton2}, {"b3", kButton3}, {"coin", kCoin}, {"start", kStart}};
    for (int p = 0; p < 2; ++p) {
        const std::string sec = "gamepad" + std::to_string(p + 1);
        for (const auto &[action, control] : actions) {
            const std::string name = ini_.get(sec, action);
            if (name.empty() || name == "none") continue;
            PadBinding b{control};
            b.button = SDL_GetGamepadButtonFromString(name.c_str());
            if (b.button == SDL_GAMEPAD_BUTTON_INVALID) b.axis = SDL_GetGamepadAxisFromString(name.c_str());
            if (b.button == SDL_GAMEPAD_BUTTON_INVALID && b.axis == SDL_GAMEPAD_AXIS_INVALID) {
                std::fprintf(stderr, "warning: [%s] %s: no gamepad input named '%s'\n", sec.c_str(), action, name.c_str());
                continue;
            }
            pad_bindings_[p].push_back(b);
        }
    }
    const std::string shape = o_.feature("display_shape", ini_.get("display", "shape", "0"));
    shape_ = std::clamp(std::atoi(shape.c_str()), 0, 2);
}

bool App::init(std::string &error) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        error = std::string("SDL: ") + SDL_GetError();
        return false;
    }
    load_settings();

    const VideoInfo v = game_.video();
    const std::string title = std::string(session_.set.def->title) + " - TAD reComp";
    fullscreen_ = o_.fullscreen;
    window_ = SDL_CreateWindow(title.c_str(), v.width * 3, static_cast<int>(v.width * 3 / v.aspect),
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (fullscreen_ ? SDL_WINDOW_FULLSCREEN : 0));
    if (!window_) {
        error = std::string("SDL window: ") + SDL_GetError();
        return false;
    }
    renderer_ = SDL_CreateRenderer(window_, nullptr);
    if (!renderer_) {
        error = std::string("SDL renderer: ") + SDL_GetError();
        return false;
    }
    if (o_.feature("vsync", ini_.get("display", "vsync", "0")) == "1") SDL_SetRenderVSync(renderer_, 1);
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, v.width, v.height);
    if (!texture_) {
        error = std::string("SDL texture: ") + SDL_GetError();
        return false;
    }
    const bool smooth = o_.feature("smooth", ini_.get("display", "smooth", "0")) == "1";
    SDL_SetTextureScaleMode(texture_, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    if (fullscreen_) SDL_HideCursor();

    // Sound: without a device the game plays in silence.
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        const SDL_AudioSpec spec{SDL_AUDIO_S16, 1, game_.audio_rate()};
        audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (audio_) SDL_ResumeAudioStreamDevice(audio_);
    }
    if (!audio_) std::fprintf(stderr, "no sound: %s\n", SDL_GetError());

    if (game_.uses_trackball()) SDL_SetWindowRelativeMouseMode(window_, true);
    return true;
}

void App::pad_added(SDL_JoystickID id) {
    for (const Pad &p : pads_)
        if (p.id == id) return;
    SDL_Gamepad *pad = SDL_OpenGamepad(id);
    if (!pad) return;
    // The player [controllers] names for this kind of pad ("<guid>", then
    // "<guid>-2" for a second of the same kind), else the first free one.
    const std::string guid = pad_guid(id);
    int nth = 1;
    for (const Pad &p : pads_)
        if (pad_guid(p.id) == guid) ++nth;
    const std::string key = nth == 1 ? guid : guid + "-" + std::to_string(nth);
    int player = -1;
    if (ini_.has("controllers", key)) player = std::clamp(std::atoi(ini_.get("controllers", key).c_str()) - 1, 0, 1);
    if (player < 0) {
        for (int p = 0; p < 2 && player < 0; ++p) {
            bool taken = false;
            for (const Pad &q : pads_) taken |= q.player == p;
            if (!taken) player = p;
        }
    }
    if (player < 0) player = 0;
    pads_.push_back({pad, id, player});
    std::fprintf(stderr, "gamepad %s: player %d\n", SDL_GetGamepadName(pad), player + 1);
}

void App::pad_removed(SDL_JoystickID id) {
    for (auto it = pads_.begin(); it != pads_.end(); ++it) {
        if (it->id == id) {
            SDL_CloseGamepad(it->pad);
            pads_.erase(it);
            return;
        }
    }
}

Inputs App::read_inputs() {
    Inputs in;
    const bool *state = SDL_GetKeyboardState(nullptr);
    for (const KeyBinding &b : keys_) {
        for (SDL_Scancode sc : b.keys) {
            if (state[sc]) {
                press(in, b.control);
                break;
            }
        }
    }
    constexpr float kDeadzone = 0.4f;
    for (const Pad &p : pads_) {
        u32 &c = in.player[p.player];
        if (SDL_GetGamepadButton(p.pad, SDL_GAMEPAD_BUTTON_DPAD_UP)) c |= kUp;
        if (SDL_GetGamepadButton(p.pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN)) c |= kDown;
        if (SDL_GetGamepadButton(p.pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT)) c |= kLeft;
        if (SDL_GetGamepadButton(p.pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) c |= kRight;
        const float lx = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
        const float ly = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
        if (lx < -kDeadzone) c |= kLeft;
        if (lx > kDeadzone) c |= kRight;
        if (ly < -kDeadzone) c |= kUp;
        if (ly > kDeadzone) c |= kDown;
        for (const PadBinding &b : pad_bindings_[p.player]) {
            const bool on = b.button != SDL_GAMEPAD_BUTTON_INVALID
                                ? SDL_GetGamepadButton(p.pad, b.button)
                                : SDL_GetGamepadAxis(p.pad, b.axis) > 16000;
            if (on) c |= b.control;
        }
        if (game_.uses_trackball()) {
            // The right stick rolls the trackball.
            const float rx = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f;
            const float ry = SDL_GetGamepadAxis(p.pad, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;
            if (std::fabs(rx) > 0.15f) in.trackball_x[p.player] += static_cast<int>(rx * 12);
            if (std::fabs(ry) > 0.15f) in.trackball_y[p.player] += static_cast<int>(ry * 12);
        }
    }
    if (game_.uses_trackball()) {
        in.trackball_x[0] += static_cast<int>(mouse_dx_);
        in.trackball_y[0] += static_cast<int>(mouse_dy_);
        mouse_dx_ -= static_cast<int>(mouse_dx_);
        mouse_dy_ -= static_cast<int>(mouse_dy_);
        if (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) in.player[0] |= kButton1;
        if (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_RMASK) in.player[0] |= kButton2;
    }
    return in;
}

void App::present() {
    const VideoInfo v = game_.video();
    SDL_UpdateTexture(texture_, nullptr, game_.frame(), v.width * 4);
    int ow = 0, oh = 0;
    SDL_GetRenderOutputSize(renderer_, &ow, &oh);
    SDL_FRect dst{0, 0, static_cast<float>(ow), static_cast<float>(oh)};
    if (shape_ != 2 && ow > 0 && oh > 0) {
        float w, h;
        if (shape_ == 1) {
            // Whole pixels: the largest whole multiple of the picture's lines.
            const int scale = std::max(1, oh / v.height);
            h = static_cast<float>(v.height * scale);
            w = std::min(static_cast<float>(ow), static_cast<float>(h * v.aspect));
        } else {
            h = static_cast<float>(oh);
            w = static_cast<float>(oh * v.aspect);
            if (w > ow) {
                w = static_cast<float>(ow);
                h = static_cast<float>(ow / v.aspect);
            }
        }
        dst = {std::floor((ow - w) / 2), std::floor((oh - h) / 2), w, h};
    }
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    SDL_RenderTexture(renderer_, texture_, nullptr, &dst);
    SDL_RenderPresent(renderer_);
}

void App::screenshot() {
    const VideoInfo v = game_.video();
    std::filesystem::path dir = o_.saves.empty() ? std::filesystem::path(".") : o_.saves;
    dir /= "screenshots";
    for (int n = 0; n < 10000; ++n) {
        char name[64];
        std::snprintf(name, sizeof name, "%s-%04d.png", session_.set.def->name, n);
        const std::filesystem::path p = dir / name;
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) continue;
        if (write_png(p, v.width, v.height, game_.frame())) std::fprintf(stderr, "screenshot: %s\n", p.string().c_str());
        return;
    }
}

void App::push_audio() {
    if (!audio_) return;
    const std::vector<s16> &a = game_.audio();
    if (a.empty()) return;
    // Keep about three frames queued: play a little faster or slower as the
    // queue drifts, so the sound never runs dry nor lags behind.
    const int frame_bytes = static_cast<int>(a.size() * sizeof(s16));
    const int target = frame_bytes * 3;
    const int queued = SDL_GetAudioStreamQueued(audio_);
    if (queued > target * 4) SDL_ClearAudioStream(audio_);
    const float drift = static_cast<float>(target - queued) / static_cast<float>(target);
    SDL_SetAudioStreamFrequencyRatio(audio_, 1.0f - 0.005f * std::clamp(drift, -1.0f, 1.0f));
    SDL_PutAudioStreamData(audio_, a.data(), frame_bytes);
}

void App::run() {
    const VideoInfo v = game_.video();
    const u64 period = static_cast<u64>(1e9 / v.refresh_hz);
    u64 next = SDL_GetTicksNS();
    bool running = true;
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_GAMEPAD_ADDED: pad_added(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_REMOVED: pad_removed(e.gdevice.which); break;
            case SDL_EVENT_MOUSE_MOTION:
                mouse_dx_ += e.motion.xrel;
                mouse_dy_ += e.motion.yrel;
                break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.repeat) break;
                if (e.key.key == SDLK_ESCAPE) running = false;
                else if (e.key.key == SDLK_F3) game_.reset();
                else if (e.key.key == SDLK_F12) screenshot();
                else if (e.key.key == SDLK_P) paused_ = !paused_;
                else if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
                    fullscreen_ = !fullscreen_;
                    SDL_SetWindowFullscreen(window_, fullscreen_);
                    if (fullscreen_) SDL_HideCursor();
                    else SDL_ShowCursor();
                }
                break;
            default: break;
            }
        }
        if (!running) break;
        if (!paused_) {
            game_.run_frame(read_inputs());
            push_audio();
        }
        present();

        next += period;
        const u64 now = SDL_GetTicksNS();
        if (now < next) SDL_DelayNS(next - now);
        else if (now - next > 4 * period) next = now;  // fell far behind: don't rush to catch up
    }
}

}  // namespace

int main(int argc, char **argv) {
    Options o;
    std::string error;
    if (!parse_options(argc, argv, false, TADRECOMP_SET, o, error)) {
        std::fprintf(stderr, "%s\n%s", error.c_str(), usage(argv[0], false).c_str());
        return 2;
    }
    if (o.help) {
        std::printf("%s", usage(argv[0], false).c_str());
        return 0;
    }
    if (o.version) {
        std::printf("tadrecomp %s\n", TADRECOMP_VERSION);
        return 0;
    }
    if (o.list) {
        for (const romset::SetDef *s : all_sets())
            std::printf("%-10s %-10s %s, %s %s\n", s->name, s->parent ? s->parent : "", s->title, s->year,
                        s->manufacturer);
        return 0;
    }
    Session session;
    if (!open_session(o, session, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "TAD reComp", error.c_str(), nullptr);
        return 1;
    }
    App app(o, session);
    if (!app.init(error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    app.run();
    return 0;
}
