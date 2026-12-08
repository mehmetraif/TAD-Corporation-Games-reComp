// SPDX-License-Identifier: GPL-3.0-or-later
// A text's bytes (TextString::bytes) as it is typed, and back: a colour
// byte (00-0f) is {0}-{f}, a character from space to ~ is itself, and any
// other byte (or a brace) is its code in two hex digits, {a0}. No UI here.
#pragma once

#include <string>
#include <vector>

#include "common/types.h"

namespace tad::editor {

std::string text_typed(const std::vector<u8> &bytes);
// False, and why: a brace isn't closed, or not round 1 or 2 hex digits; a
// character isn't ASCII (é, ş...: the fonts have none); or an end mark (ff).
bool text_bytes(const std::string &typed, std::vector<u8> &bytes, std::string &error);

}  // namespace tad::editor
