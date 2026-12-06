// SPDX-License-Identifier: GPL-3.0-or-later
// tadrecomp-headless: runs a game without a window or sound device, for
// checking a dump, comparing runs (a checksum of the last frame and of the
// sound) and taking screenshots.
#include <cstdio>
#include <string>

#include "boards/games.h"
#include "frontend/controls.h"
#include "frontend/options.h"
#include "frontend/png.h"
#include "romset/crc32.h"

using namespace tad;
using namespace tad::frontend;

int main(int argc, char **argv) {
    Options o;
    std::string error;
    if (!parse_options(argc, argv, true, nullptr, o, error)) {
        std::fprintf(stderr, "%s\n%s", error.c_str(), usage(argv[0], true).c_str());
        return 2;
    }
    if (o.help) {
        std::printf("%s", usage(argv[0], true).c_str());
        return 0;
    }
    if (o.version) {
        std::printf("tadrecomp-headless %s\n", TADRECOMP_VERSION);
        return 0;
    }
    if (o.list) {
        for (const romset::SetDef *s : all_sets())
            std::printf("%-10s %-10s %s, %s %s\n", s->name, s->parent ? s->parent : "", s->title, s->year,
                        s->manufacturer);
        return 0;
    }
    for (const auto &[frame, controls] : o.presses) {
        Inputs probe;
        size_t start = 0;
        while (start <= controls.size()) {
            const size_t end = controls.find(',', start);
            const std::string name = controls.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!press(probe, name)) {
                std::fprintf(stderr, "--press: unknown control '%s'\n", name.c_str());
                return 2;
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }

    Session session;
    if (!open_session(o, session, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    Game &game = *session.game;
    Ini ini;
    if (!o.settings.empty() && ini.load(o.settings)) apply_dips(game, ini);

    std::vector<s16> sound;
    for (int f = 0; f < o.frames; ++f) {
        Inputs in;
        for (const auto &[frame, controls] : o.presses) {
            if (f < frame || f >= frame + 6) continue;
            size_t start = 0;
            while (true) {
                const size_t end = controls.find(',', start);
                press(in, controls.substr(start, end == std::string::npos ? std::string::npos : end - start));
                if (end == std::string::npos) break;
                start = end + 1;
            }
        }
        game.run_frame(in);
        const auto &a = game.audio();
        if (!o.wav.empty()) sound.insert(sound.end(), a.begin(), a.end());
    }

    const VideoInfo v = game.video();
    const u32 *px = game.frame();
    const u32 frame_crc =
        romset::crc32({reinterpret_cast<const u8 *>(px), static_cast<size_t>(v.width) * v.height * sizeof(u32)});
    std::printf("frames %d, last frame crc32 %08x, %zu sound samples in the last frame at %d Hz\n", o.frames,
                frame_crc, game.audio().size(), game.audio_rate());
    if (!o.screenshot.empty()) {
        if (!write_png(o.screenshot, v.width, v.height, px)) {
            std::fprintf(stderr, "couldn't write %s\n", o.screenshot.string().c_str());
            return 1;
        }
        std::printf("screenshot: %s\n", o.screenshot.string().c_str());
    }
    if (!o.wav.empty()) {
        if (!write_wav(o.wav, game.audio_rate(), sound)) {
            std::fprintf(stderr, "couldn't write %s\n", o.wav.string().c_str());
            return 1;
        }
        std::printf("sound: %s (%zu samples)\n", o.wav.string().c_str(), sound.size());
    }
    return 0;
}
