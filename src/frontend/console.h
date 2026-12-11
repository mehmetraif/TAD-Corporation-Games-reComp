// SPDX-License-Identifier: GPL-3.0-or-later
// On Windows a program with a window has no console of its own, so what it
// prints (--help, --list, the set it plays, a warning) goes nowhere when it
// is started from a console. use_parent_console(), called first in main,
// sends that to the console the program was started from. Output that
// already goes to a file or a pipe stays there. Elsewhere it does nothing.
#pragma once

namespace tad::frontend {

void use_parent_console();

}  // namespace tad::frontend
