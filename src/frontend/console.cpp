// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend/console.h"

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS  // freopen
#include <cstdio>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace tad::frontend {

void use_parent_console() {
#ifdef _WIN32
    // Asked before attaching: attaching can fill in the handles.
    const auto elsewhere = [](DWORD which) {
        const HANDLE h = GetStdHandle(which);
        return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
    };
    const bool out = elsewhere(STD_OUTPUT_HANDLE), err = elsewhere(STD_ERROR_HANDLE);
    if ((out && err) || !AttachConsole(ATTACH_PARENT_PROCESS)) return;
    if (!out && !std::freopen("CONOUT$", "w", stdout)) return;
    if (!err && std::freopen("CONOUT$", "w", stderr)) std::setvbuf(stderr, nullptr, _IONBF, 0);
#endif
}

}  // namespace tad::frontend
