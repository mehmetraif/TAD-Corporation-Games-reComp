// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/sounds.h"

#include <algorithm>
#include <cstdlib>

namespace tad::editor {

namespace {

constexpr int kLoud = 64;  // above this a sample sounds

}  // namespace

std::vector<s16> sound_audio(const Inspect &inspect, const SoundInfo &sound, double music_seconds, int &rate) {
    rate = 0;
    std::unique_ptr<SoundTest> test = inspect.sound_test();
    if (!test) return {};
    rate = test->rate();
    test->play(sound.code);
    std::vector<s16> &a = test->audio();
    const bool music = sound.kind == SoundInfo::Kind::Music;
    const size_t r = static_cast<size_t>(rate);
    const size_t want = static_cast<size_t>(music_seconds * rate), quiet = r * 3 / 2, longest = r * 30;
    constexpr size_t kNone = static_cast<size_t>(-1);
    size_t first = kNone, last_loud = 0;
    for (;;) {
        const size_t from = a.size();
        test->run(0.25);
        for (size_t i = from; i < a.size(); ++i) {
            if (std::abs(a[i]) <= kLoud) continue;
            if (first == kNone) first = i;
            last_loud = i;
        }
        // Music can begin with a long rest; a sound that hasn't begun in
        // 30 seconds gives nothing.
        if (first == kNone) {
            if (a.size() >= longest) return {};
        } else if (music ? a.size() >= first + want : a.size() - last_loud > quiet || a.size() - first >= longest) {
            break;
        }
    }
    const size_t end = music ? std::min(a.size(), first + want) : a.size();
    return {a.begin() + static_cast<std::ptrdiff_t>(first), a.begin() + static_cast<std::ptrdiff_t>(end)};
}

}  // namespace tad::editor
