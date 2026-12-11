// SPDX-License-Identifier: GPL-3.0-or-later
// tadrecomp: plays a game in an SDL3 window, with sound, keyboard and gamepads.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "boards/games.h"
#include "frontend/console.h"
#include "frontend/controls.h"
#include "frontend/options.h"
#include "frontend/pads.h"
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

struct KeyBinding {
    std::string control;
    std::vector<SDL_Scancode> keys;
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

class App {
public:
    App(const Options &o, Session &session) : o_(o), session_(session), game_(*session.game) {}
    ~App();
    bool init(std::string &error);
    void run();

private:
    void load_settings();
    Inputs read_inputs();
    void present();
    void screenshot();
    void push_audio();
    void set_speed(int speed);

    const Options &o_;
    Session &session_;
    Game &game_;
    Ini ini_;
    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    SDL_Texture *texture_ = nullptr;
    SDL_AudioStream *audio_ = nullptr;
    std::vector<KeyBinding> keys_;
    Pads pads_;
    int shape_ = 0;  // 0: the cabinet's 4:3, 1: whole pixels, 2: fill the window
    bool paused_ = false;
    int speed_ = 1;  // frames run for each shown (kSpeeds)
    std::string title_;
    bool fullscreen_ = false;
    float mouse_dx_ = 0, mouse_dy_ = 0;
    u64 held_since_ = 0;  // when a pad's Coin and Start were first held together
    // What the game keeps between runs (its high scores): the file, what it
    // has, and the frames till it is looked at again.
    std::filesystem::path nvram_path_;
    std::vector<u8> nvram_written_;
    int nvram_wait_ = 0;
    void store_nvram();
};

App::~App() {
    if (audio_) SDL_DestroyAudioStream(audio_);
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
}

void App::store_nvram() {
    if (!frontend::store_nvram(game_, nvram_path_, nvram_written_))
        std::fprintf(stderr, "warning: couldn't write %s\n", nvram_path_.string().c_str());
}

void App::load_settings() {
    if (!o_.settings.empty()) ini_.load(o_.settings);
    bool changed = false;
    for (const auto &[k, v] : kDefaultKeys)
        if (!ini_.has("keyboard", k)) ini_.set("keyboard", k, v), changed = true;
    if (pads_.load(ini_, true)) changed = true;
    const std::string dips = dips_section(*session_.set.def);
    if (move_old_dips(game_, ini_, dips)) changed = true;
    for (const DipSetting &d : game_.dip_settings())
        if (!ini_.has(dips, d.name)) changed = true;
    apply_dips(game_, ini_, dips);
    store_dips(game_, ini_, dips);
    // The display and the speed, as --features has them.
    static constexpr const char *kOthers[][3] = {
        {"display", "shape", "0"}, {"display", "smooth", "0"}, {"display", "vsync", "0"}, {"game", "speed", "1"}};
    for (const auto &[section, key, value] : kOthers)
        if (!ini_.has(section, key)) ini_.set(section, key, value), changed = true;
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
    const std::string shape = o_.feature("display_shape", ini_.get("display", "shape", "0"));
    shape_ = std::clamp(std::atoi(shape.c_str()), 0, 2);
    speed_ = parse_speed(o_.feature("speed", ini_.get("game", "speed", "1")));
}

// The window's title says the speed, where it's fast (and so does the
// picture's corner, in present()).
void App::set_speed(int speed) {
    speed_ = speed;
    std::string title = title_;
    if (speed_ > 1) title += " (" + std::to_string(speed_) + "x)";
    SDL_SetWindowTitle(window_, title.c_str());
}

bool App::init(std::string &error) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        error = std::string("SDL: ") + SDL_GetError();
        return false;
    }
    load_settings();
    nvram_path_ = nvram_path(o_, session_);
    nvram_written_ = load_nvram(game_, nvram_path_);

    const VideoInfo v = game_.video();
    title_ = std::string(session_.set.def->title) + " - TAD reComp";
    fullscreen_ = o_.fullscreen;
    window_ = SDL_CreateWindow(title_.c_str(), v.width * 3, static_cast<int>(v.width * 3 / v.aspect),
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
    set_speed(speed_);
    return true;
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
    pads_.read(in, game_.uses_trackball());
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
    if (speed_ > 1) {
        // ">> 4x" in the window's top left corner (on the bars beside a
        // picture narrower than the screen), in SDL's own 8x8 font.
        char text[16];
        std::snprintf(text, sizeof text, ">> %dx", speed_);
        const float k = std::max(1.0f, std::floor(static_cast<float>(oh) / 360.0f));
        const float x = 4, y = 4;
        SDL_SetRenderScale(renderer_, k, k);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        const SDL_FRect back{x - 2, y - 2, 8.0f * static_cast<float>(std::strlen(text)) + 4, 12};
        SDL_RenderFillRect(renderer_, &back);
        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
        SDL_RenderDebugText(renderer_, x, y, text);
        SDL_SetRenderScale(renderer_, 1, 1);
    }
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
        else std::fprintf(stderr, "warning: the screenshot couldn't be written to %s\n", p.string().c_str());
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
            case SDL_EVENT_GAMEPAD_ADDED: pads_.added(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_REMOVED: pads_.removed(e.gdevice.which); break;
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
                else if (e.key.key == SDLK_F9) set_speed(next_speed(speed_, (e.key.mod & SDL_KMOD_SHIFT) ? -1 : 1));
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
        // Coin and Start held together on one pad for two seconds end the
        // game, as Esc does: the way back with a pad alone (as OSD/OS's own
        // for its recomp engines; a moment's press of both stays the game's).
        if (pads_.coin_and_start()) {
            const u64 now = SDL_GetTicksNS();
            if (held_since_ == 0) held_since_ = now;
            else if (now - held_since_ >= 2'000'000'000ull) running = false;
        } else {
            held_since_ = 0;
        }
        if (!running) break;
        // Fast: more frames for each shown, the last one's sound played (so
        // it keeps its pitch, in pieces). Only the one shown is drawn.
        for (int i = 0; !paused_ && i < speed_; ++i) {
            game_.set_drawing(i + 1 == speed_);
            game_.run_frame(read_inputs());
            if (i + 1 == speed_) push_audio();
            // A new high score is on the disk within a second of play.
            if (++nvram_wait_ >= 60) {
                nvram_wait_ = 0;
                store_nvram();
            }
        }
        present();

        next += period;
        const u64 now = SDL_GetTicksNS();
        if (now < next) SDL_DelayNS(next - now);
        else if (now - next > 4 * period) next = now;  // fell far behind: don't rush to catch up
    }
    store_nvram();
}

}  // namespace

int main(int argc, char **argv) {
    use_parent_console();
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
