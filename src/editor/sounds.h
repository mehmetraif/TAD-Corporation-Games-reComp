// SPDX-License-Identifier: GPL-3.0-or-later
// The sound program's sounds as audio, for the Sounds window's WAV out: a
// sound board of its own (Inspect::sound_test) asked for the sound as the
// game asks for it. No UI here.
#pragma once

#include <vector>

#include "boards/inspect.h"

namespace tad::editor {

// Music for `music_seconds` (it loops on); an effect until it has been
// quiet for a second and a half after sounding (30 seconds at most). From
// the sound's start: the silence before it begins is cut. `rate` gets the
// sample rate; empty when the board has no sound test or it stays silent.
std::vector<s16> sound_audio(const Inspect &inspect, const SoundInfo &sound, double music_seconds, int &rate);

// What sounds the game never asks for (no call in its program).
inline bool unused(const SoundInfo &s) { return s.calls.empty(); }

}  // namespace tad::editor
