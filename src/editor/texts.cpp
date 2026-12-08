// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/texts.h"

#include <cstdio>

namespace tad::editor {

std::string text_typed(const std::vector<u8> &bytes) {
    std::string s;
    for (u8 b : bytes) {
        char code[8];
        if (b <= 0x0f)
            std::snprintf(code, sizeof code, "{%x}", b);
        else if (b >= 0x20 && b <= 0x7e && b != '{' && b != '}')
            code[0] = static_cast<char>(b), code[1] = 0;
        else
            std::snprintf(code, sizeof code, "{%02x}", b);
        s += code;
    }
    return s;
}

namespace {
int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
}  // namespace

bool text_bytes(const std::string &typed, std::vector<u8> &bytes, std::string &error) {
    bytes.clear();
    for (size_t i = 0; i < typed.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(typed[i]);
        if (c == '{') {
            const size_t close = typed.find('}', i);
            const std::string in = close == std::string::npos ? "" : typed.substr(i + 1, close - i - 1);
            int v = in.empty() || in.size() > 2 ? -1 : 0;
            for (char h : in) v = v < 0 || hex(h) < 0 ? -1 : v * 16 + hex(h);
            if (v < 0) {
                error = "{...} is a colour, {0} to {f}, or a byte in two hex digits, {a0}";
                return false;
            }
            if (v == 0xff) {
                error = "{ff} is the end mark: a text can't have it";
                return false;
            }
            bytes.push_back(static_cast<u8>(v));
            i = close;
            continue;
        }
        if (c < 0x20 || c > 0x7e) {
            error = "Only the letters of ASCII (space to ~): the fonts have no others";
            return false;
        }
        bytes.push_back(c);
    }
    return true;
}

}  // namespace tad::editor
