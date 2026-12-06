// SPDX-License-Identifier: GPL-3.0-or-later
// A small JSON reader for the CPU test suites (test code only).
#pragma once

#include <cstdint>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace tad::json {

struct Member;

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string string;
    std::vector<Value> array;
    std::vector<Member> object;

    const Value *find(std::string_view key) const;
    const Value &operator[](std::string_view key) const {
        const Value *v = find(key);
        if (!v) throw std::runtime_error("json: missing key " + std::string(key));
        return *v;
    }
    const Value &operator[](size_t i) const { return array.at(i); }
    size_t size() const;
    std::int64_t i64() const { return static_cast<std::int64_t>(number); }
    std::uint32_t u32() const { return static_cast<std::uint32_t>(static_cast<std::int64_t>(number)); }
};

struct Member {
    std::string first;
    Value second;
};

inline size_t Value::size() const { return type == Type::Array ? array.size() : object.size(); }

inline const Value *Value::find(std::string_view key) const {
    for (const auto &kv : object)
        if (kv.first == key) return &kv.second;
    return nullptr;
}

class Parser {
public:
    explicit Parser(std::string_view text) : s_(text) {}

    Value parse() {
        Value v = value();
        ws();
        if (p_ != s_.size()) fail("trailing data");
        return v;
    }

private:
    std::string_view s_;
    size_t p_ = 0;

    [[noreturn]] void fail(const char *what) {
        throw std::runtime_error(std::string("json: ") + what + " at offset " + std::to_string(p_));
    }
    void ws() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\n' || s_[p_] == '\r' || s_[p_] == '\t')) ++p_;
    }
    char peek() {
        ws();
        if (p_ >= s_.size()) fail("unexpected end");
        return s_[p_];
    }
    void expect(char c) {
        if (peek() != c) fail("unexpected character");
        ++p_;
    }

    Value value() {
        char c = peek();
        Value v;
        if (c == '{') {
            v.type = Value::Type::Object;
            ++p_;
            if (peek() == '}') { ++p_; return v; }
            for (;;) {
                Value key = value();
                if (key.type != Value::Type::String) fail("object key is not a string");
                expect(':');
                v.object.push_back(Member{std::move(key.string), value()});
                char d = peek();
                ++p_;
                if (d == '}') break;
                if (d != ',') fail("expected , or }");
            }
        } else if (c == '[') {
            v.type = Value::Type::Array;
            ++p_;
            if (peek() == ']') { ++p_; return v; }
            for (;;) {
                v.array.push_back(value());
                char d = peek();
                ++p_;
                if (d == ']') break;
                if (d != ',') fail("expected , or ]");
            }
        } else if (c == '"') {
            v.type = Value::Type::String;
            ++p_;
            while (p_ < s_.size() && s_[p_] != '"') {
                if (s_[p_] == '\\') {
                    ++p_;
                    if (p_ >= s_.size()) fail("bad escape");
                    char e = s_[p_];
                    switch (e) {
                    case 'n': v.string += '\n'; break;
                    case 't': v.string += '\t'; break;
                    case 'r': v.string += '\r'; break;
                    case 'b': v.string += '\b'; break;
                    case 'f': v.string += '\f'; break;
                    case 'u': v.string += '?'; p_ += 4; break;
                    default: v.string += e; break;
                    }
                    ++p_;
                } else {
                    v.string += s_[p_++];
                }
            }
            if (p_ >= s_.size()) fail("unterminated string");
            ++p_;
        } else if (c == 't' && s_.substr(p_, 4) == "true") {
            v.type = Value::Type::Bool;
            v.boolean = true;
            p_ += 4;
        } else if (c == 'f' && s_.substr(p_, 5) == "false") {
            v.type = Value::Type::Bool;
            p_ += 5;
        } else if (c == 'n' && s_.substr(p_, 4) == "null") {
            p_ += 4;
        } else {
            v.type = Value::Type::Number;
            const char *begin = s_.data() + p_;
            char *end = nullptr;
            v.number = std::strtod(begin, &end);
            if (end == begin) fail("bad value");
            p_ += static_cast<size_t>(end - begin);
        }
        return v;
    }
};

inline Value parse(std::string_view text) { return Parser(text).parse(); }

}  // namespace tad::json
