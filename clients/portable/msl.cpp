// SPDX-License-Identifier: MIT
// The mIRC scripting language interpreter. Scripts are read once into a tree
// of commands, ifs and whiles; each command line is worked out (identifiers,
// variables, $+) when it runs, as mIRC does. Text from the network is never
// read as script unless a script asks for it with $eval or a timer.
#include "msl.h"

#include "hashing.h"
#include "script_native.h"
#include "script_sockets.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iterator>
#include <map>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace comic_script {

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}
fs::path pathOf(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

// ---------------------------------------------------------------- text helpers

char lowerChar(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }
char upperChar(char c) { return (c >= 'a' && c <= 'z') ? char(c - 'a' + 'A') : c; }

std::string lowerOf(std::string text) {
    for (char& c : text) c = lowerChar(c);
    return text;
}

std::string upperOf(std::string text) {
    for (char& c : text) c = upperChar(c);
    return text;
}

bool sameText(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t at = 0; at < a.size(); ++at)
        if (lowerChar(a[at]) != lowerChar(b[at])) return false;
    return true;
}

struct CiLess {
    bool operator()(const std::string& a, const std::string& b) const {
        const size_t n = a.size() < b.size() ? a.size() : b.size();
        for (size_t at = 0; at < n; ++at) {
            const char x = lowerChar(a[at]), y = lowerChar(b[at]);
            if (x != y) return x < y;
        }
        return a.size() < b.size();
    }
};

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
bool isAlnum(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }

std::string trim(const std::string& text) {
    size_t start = 0, end = text.size();
    while (start < end && isSpace(text[start])) ++start;
    while (end > start && isSpace(text[end - 1])) --end;
    return text.substr(start, end - start);
}

std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out;
    std::string current;
    for (char c : text) {
        if (isSpace(c)) {
            if (!current.empty()) out.push_back(std::move(current));
            current.clear();
        } else {
            current += c;
        }
    }
    if (!current.empty()) out.push_back(std::move(current));
    return out;
}

std::string joinWords(const std::vector<std::string>& list, size_t from = 0, size_t to = std::string::npos,
                      const std::string& glue = " ") {
    std::string out;
    if (to > list.size()) to = list.size();
    for (size_t at = from; at < to; ++at) {
        if (at > from) out += glue;
        out += list[at];
    }
    return out;
}

std::string firstWord(const std::string& text) {
    const std::string t = trim(text);
    const size_t space = t.find_first_of(" \t");
    return t.substr(0, space);
}

std::string afterFirstWord(const std::string& text) {
    const std::string t = trim(text);
    const size_t space = t.find_first_of(" \t");
    return space == std::string::npos ? std::string() : trim(t.substr(space));
}

bool isNumber(const std::string& text) {
    if (text.empty()) return false;
    size_t at = 0;
    if (text[0] == '-' || text[0] == '+') at = 1;
    bool digits = false, dot = false;
    for (; at < text.size(); ++at) {
        if (isDigit(text[at])) digits = true;
        else if (text[at] == '.' && !dot) dot = true;
        else return false;
    }
    return digits;
}

double toNumber(const std::string& text) {
    const std::string t = trim(text);
    if (t.empty()) return 0;
    char* end = nullptr;
    const double value = std::strtod(t.c_str(), &end);
    return std::isfinite(value) ? value : 0;
}

long long toInteger(const std::string& text) { return static_cast<long long>(std::trunc(toNumber(text))); }

std::string numberText(double value) {
    if (!std::isfinite(value)) return "0";
    if (value == std::floor(value) && std::fabs(value) < 1e15) {
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%lld", static_cast<long long>(value));
        return buffer;
    }
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.6f", value);
    std::string out = buffer;
    while (!out.empty() && out.back() == '0') out.pop_back();
    if (!out.empty() && out.back() == '.') out.pop_back();
    return out;
}

// UTF-8 for $chr and $asc.
std::string utf8Of(unsigned long code) {
    std::string out;
    if (code < 0x80) out += char(code);
    else if (code < 0x800) { out += char(0xC0 | (code >> 6)); out += char(0x80 | (code & 0x3F)); }
    else if (code < 0x10000) { out += char(0xE0 | (code >> 12)); out += char(0x80 | ((code >> 6) & 0x3F)); out += char(0x80 | (code & 0x3F)); }
    else if (code < 0x110000) {
        out += char(0xF0 | (code >> 18)); out += char(0x80 | ((code >> 12) & 0x3F));
        out += char(0x80 | ((code >> 6) & 0x3F)); out += char(0x80 | (code & 0x3F));
    }
    return out;
}

unsigned long firstCodePoint(const std::string& text) {
    if (text.empty()) return 0;
    const auto b = static_cast<unsigned char>(text[0]);
    if (b < 0x80) return b;
    int extra = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
    unsigned long code = b & (0x3F >> extra);
    for (int k = 1; k <= extra && k < int(text.size()); ++k) code = (code << 6) | (static_cast<unsigned char>(text[size_t(k)]) & 0x3F);
    return code;
}

// IRC formatting codes: bold, colour (with its numbers), reset, reverse,
// italic, underline, strike-through, monospace.
std::string stripCodes(const std::string& text) {
    std::string out;
    for (size_t at = 0; at < text.size(); ++at) {
        const char c = text[at];
        if (c == '\x03') {
            int digits = 0;
            while (digits < 2 && at + 1 < text.size() && isDigit(text[at + 1])) { ++at; ++digits; }
            if (digits && at + 2 < text.size() && text[at + 1] == ',' && isDigit(text[at + 2])) {
                ++at;
                int bg = 0;
                while (bg < 2 && at + 1 < text.size() && isDigit(text[at + 1])) { ++at; ++bg; }
            }
            continue;
        }
        if (c == '\x02' || c == '\x0F' || c == '\x16' || c == '\x1D' || c == '\x1F' || c == '\x1E' || c == '\x11') continue;
        out += c;
    }
    return out;
}

// Case-insensitive find.
size_t findCi(const std::string& text, const std::string& part, size_t from = 0) {
    if (part.empty()) return from <= text.size() ? from : std::string::npos;
    if (part.size() > text.size()) return std::string::npos;
    for (size_t at = from; at + part.size() <= text.size(); ++at) {
        size_t k = 0;
        while (k < part.size() && lowerChar(text[at + k]) == lowerChar(part[k])) ++k;
        if (k == part.size()) return at;
    }
    return std::string::npos;
}

std::string replaceAll(std::string text, const std::string& from, const std::string& to, bool caseSensitive) {
    if (from.empty()) return text;
    size_t at = 0;
    for (;;) {
        at = caseSensitive ? text.find(from, at) : findCi(text, from, at);
        if (at == std::string::npos) break;
        text.replace(at, from.size(), to);
        at += to.size();
    }
    return text;
}

std::vector<std::string> splitChar(const std::string& text, char separator) {
    std::vector<std::string> out;
    std::string current;
    for (char c : text) {
        if (c == separator) {
            if (!current.empty()) out.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    if (!current.empty()) out.push_back(current);
    return out;
}

std::string joinChar(const std::vector<std::string>& list, char separator) {
    std::string out;
    for (size_t at = 0; at < list.size(); ++at) {
        if (at) out += separator;
        out += list[at];
    }
    return out;
}

// Splits at top-level commas (not inside parentheses).
std::vector<std::string> splitParams(const std::string& text) {
    std::vector<std::string> out;
    int depth = 0;
    std::string current;
    for (char c : text) {
        if (c == '(') ++depth;
        else if (c == ')' && depth > 0) --depth;
        if (c == ',' && depth == 0) {
            out.push_back(current);
            current.clear();
            continue;
        }
        current += c;
    }
    out.push_back(current);
    return out;
}

size_t matchingParen(const std::string& text, size_t open) {
    int depth = 0;
    for (size_t at = open; at < text.size(); ++at) {
        if (text[at] == '(') ++depth;
        else if (text[at] == ')' && --depth == 0) return at;
    }
    return std::string::npos;
}

// Like words(), but "$ident(a b, c)" stays one token.
std::vector<std::string> tokens(const std::string& text) {
    std::vector<std::string> out;
    size_t at = 0;
    const size_t n = text.size();
    while (at < n) {
        while (at < n && isSpace(text[at])) ++at;
        if (at >= n) break;
        const size_t start = at;
        int depth = 0;
        while (at < n) {
            const char c = text[at];
            if (depth == 0 && isSpace(c)) break;
            if (c == '(') {
                if (depth > 0) ++depth;
                else {
                    size_t back = at;
                    while (back > start && (isAlnum(text[back - 1]) || text[back - 1] == '_')) --back;
                    if (back > start && text[back - 1] == '$') depth = 1;
                }
            } else if (c == ')' && depth > 0) {
                --depth;
            }
            ++at;
        }
        out.push_back(text.substr(start, at - start));
    }
    return out;
}

// mIRC $calc: + - * / % ^, parentheses and decimals.
struct Calc {
    const std::string& s;
    size_t at = 0;
    int depth = 0;
    explicit Calc(const std::string& text) : s(text) {}
    void space() { while (at < s.size() && isSpace(s[at])) ++at; }
    double primary() {
        space();
        if (at < s.size() && s[at] == '(') {
            ++at;
            if (++depth > 200) throw std::runtime_error("$calc: too deep");
            const double v = expression();
            --depth;
            space();
            if (at < s.size() && s[at] == ')') ++at;
            return v;
        }
        const size_t start = at;
        while (at < s.size() && (isDigit(s[at]) || s[at] == '.')) ++at;
        if (at == start) { if (at < s.size()) ++at; return 0; }
        return std::strtod(s.substr(start, at - start).c_str(), nullptr);
    }
    double unary() {
        space();
        if (at < s.size() && (s[at] == '-' || s[at] == '+')) {
            const bool negative = s[at] == '-';
            ++at;
            if (++depth > 200) throw std::runtime_error("$calc: too deep");
            const double v = unary();
            --depth;
            return negative ? -v : v;
        }
        return primary();
    }
    double power() {
        const double base = unary();
        space();
        if (at < s.size() && s[at] == '^') {
            ++at;
            if (++depth > 200) throw std::runtime_error("$calc: too deep");
            const double exponent = power();
            --depth;
            return std::pow(base, exponent);
        }
        return base;
    }
    double term() {
        double v = power();
        for (;;) {
            space();
            if (at >= s.size()) return v;
            const char op = s[at];
            if (op == '/' && at + 1 < s.size() && s[at + 1] == '/') {  // integer division
                at += 2;
                const double d = power();
                v = d == 0 ? 0 : std::floor(v / d);
            } else if (op == '*' || op == '/' || op == '%') {
                ++at;
                const double d = power();
                if (op == '*') v *= d;
                else if (op == '/') v = d == 0 ? 0 : v / d;
                else v = d == 0 ? 0 : std::fmod(v, d);
            } else {
                return v;
            }
        }
    }
    double expression() {
        double v = term();
        for (;;) {
            space();
            if (at >= s.size() || (s[at] != '+' && s[at] != '-')) return v;
            const char op = s[at++];
            const double d = term();
            v = op == '+' ? v + d : v - d;
        }
    }
};

double calculate(const std::string& text) {
    Calc calc(text);
    const double v = calc.expression();
    return std::isfinite(v) ? v : 0;
}

std::string base64Encode(const std::string& in) {
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t at = 0;
    while (at + 2 < in.size()) {
        const unsigned v = (unsigned char)in[at] << 16 | (unsigned char)in[at + 1] << 8 | (unsigned char)in[at + 2];
        out += table[v >> 18]; out += table[(v >> 12) & 63]; out += table[(v >> 6) & 63]; out += table[v & 63];
        at += 3;
    }
    if (at + 1 == in.size()) {
        const unsigned v = (unsigned char)in[at] << 16;
        out += table[v >> 18]; out += table[(v >> 12) & 63]; out += "==";
    } else if (at + 2 == in.size()) {
        const unsigned v = (unsigned char)in[at] << 16 | (unsigned char)in[at + 1] << 8;
        out += table[v >> 18]; out += table[(v >> 12) & 63]; out += table[(v >> 6) & 63]; out += '=';
    }
    return out;
}

std::string base64Decode(const std::string& in) {
    std::string out;
    unsigned value = 0;
    int bits = 0;
    for (char c : in) {
        int d;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+') d = 62;
        else if (c == '/') d = 63;
        else continue;
        value = (value << 6) | unsigned(d);
        bits += 6;
        if (bits >= 8) { bits -= 8; out += char((value >> bits) & 0xFF); }
    }
    return out;
}

// mIRC's time formats: yyyy yy mmmm mmm mm m dddd ddd dd d HH H hh h nn n ss s tt t
std::string formatTime(std::time_t when, const std::string& format) {
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &when);
#else
    localtime_r(&when, &local);
#endif
    static const char* days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char* months[] = {"January", "February", "March", "April", "May", "June", "July",
                                   "August", "September", "October", "November", "December"};
    auto two = [](int v) { char b[8]; std::snprintf(b, sizeof b, "%02d", v); return std::string(b); };
    std::string out;
    size_t at = 0;
    while (at < format.size()) {
        auto run = [&](char c) { size_t n = 0; while (at + n < format.size() && format[at + n] == c) ++n; return n; };
        const char c = format[at];
        size_t n = 0;
        if (c == 'y') { n = run('y'); out += n >= 4 ? std::to_string(local.tm_year + 1900) : two(local.tm_year % 100); }
        else if (c == 'm') { n = run('m'); const int m = local.tm_mon;
            out += n >= 4 ? months[m] : n == 3 ? std::string(months[m]).substr(0, 3) : n == 2 ? two(m + 1) : std::to_string(m + 1); }
        else if (c == 'd') { n = run('d'); const int d = local.tm_mday;
            out += n >= 4 ? days[local.tm_wday] : n == 3 ? std::string(days[local.tm_wday]).substr(0, 3) : n == 2 ? two(d) : std::to_string(d); }
        else if (c == 'H') { n = run('H'); out += n >= 2 ? two(local.tm_hour) : std::to_string(local.tm_hour); }
        else if (c == 'h') { n = run('h'); const int h = local.tm_hour % 12 == 0 ? 12 : local.tm_hour % 12; out += n >= 2 ? two(h) : std::to_string(h); }
        else if (c == 'n') { n = run('n'); out += n >= 2 ? two(local.tm_min) : std::to_string(local.tm_min); }
        else if (c == 's') { n = run('s'); out += n >= 2 ? two(local.tm_sec) : std::to_string(local.tm_sec); }
        else if (c == 't') { n = run('t'); const bool pm = local.tm_hour >= 12; out += n >= 2 ? (pm ? "pm" : "am") : (pm ? "p" : "a"); }
        else if (c == 'T') { n = run('T'); const bool pm = local.tm_hour >= 12; out += n >= 2 ? (pm ? "PM" : "AM") : (pm ? "P" : "A"); }
        else if (c == 'o' && at + 1 < format.size() && format[at + 1] == 'o') {  // day ordinal
            n = 2;
            const int d = local.tm_mday;
            out += (d % 10 == 1 && d != 11) ? "st" : (d % 10 == 2 && d != 12) ? "nd" : (d % 10 == 3 && d != 13) ? "rd" : "th";
        }
        else { n = 1; out += c; }
        at += n;
    }
    return out;
}

std::string durationText(long long seconds, int style) {
    const bool negative = seconds < 0;
    if (negative) seconds = -seconds;
    const long long w = seconds / 604800, d = seconds / 86400 % 7, h = seconds / 3600 % 24, m = seconds / 60 % 60, s = seconds % 60;
    if (style == 3) {
        char b[48];
        std::snprintf(b, sizeof b, "%02lld:%02lld:%02lld", seconds / 3600, m, s);
        return b;
    }
    std::string out;
    auto part = [&](long long v, const char* one, const char* many) {
        if (!v) return;
        if (!out.empty()) out += ' ';
        out += std::to_string(v) + (v == 1 ? one : many);
    };
    part(w, "wk", "wks"); part(d, "day", "days"); part(h, "hr", "hrs"); part(m, "min", "mins");
    if (style != 2) part(s, "sec", "secs");
    if (out.empty()) out = style == 2 ? "0mins" : "0secs";
    return negative ? "-" + out : out;
}

// A mask from nick!user@host, by mIRC's types 0-9.
std::string maskOf(const std::string& address, int type) {
    const size_t bang = address.find('!'), at = address.find('@');
    if (at == std::string::npos) return address;
    std::string nick = bang == std::string::npos ? "*" : address.substr(0, bang);
    std::string user = bang == std::string::npos ? address.substr(0, at) : address.substr(bang + 1, at - bang - 1);
    const std::string host = address.substr(at + 1);
    std::string bareUser = user;
    if (!bareUser.empty() && bareUser[0] == '~') bareUser.erase(0, 1);
    std::string domain = host;
    const bool ip = !host.empty() && std::all_of(host.begin(), host.end(), [](char c) { return isDigit(c) || c == '.'; });
    if (ip) {
        const size_t dot = host.rfind('.');
        if (dot != std::string::npos) domain = host.substr(0, dot) + ".*";
    } else {
        const size_t dot = host.find('.');
        if (dot != std::string::npos && host.find('.', dot + 1) != std::string::npos) domain = "*" + host.substr(dot);
    }
    type %= 10;
    if (type < 0) type = 0;
    const std::string who = type >= 5 ? nick : "*";
    switch (type % 5) {
    case 0: return who + "!" + user + "@" + host;
    case 1: return who + "!*" + bareUser + "@" + host;
    case 2: return who + "!*@" + host;
    case 3: return who + "!*" + bareUser + "@" + domain;
    default: return who + "!*@" + domain;
    }
}

// ---------------------------------------------------------------- script tree

struct Node {
    enum Kind { Command, If, While, Block, Label };
    Kind kind = Command;
    std::string text;
    std::vector<Node> body;
    std::vector<std::pair<std::string, std::vector<Node>>> elseIfs;
    std::vector<Node> otherwise;
    bool hasElse = false;
    int line = 0;
};
using Body = std::vector<Node>;

struct Alias {
    std::string name;
    bool local = false;
    Body body;
    std::string script;
};

struct Handler {
    std::string kind;   // on, ctcp, raw
    std::string event;  // TEXT, JOIN... (ctcp: CTCP, raw: RAW)
    std::string level = "*";
    bool caret = false, meOp = false, notMe = false, regex = false;
    std::string match;
    std::string target;
    std::string extra;  // raw: the numeric or command
    std::string group;
    Body body;
    int line = 0;
    // The compiled /regex/, made the first time the handler is tried.
    struct Compiled {
        std::regex re;
        bool strip = false;
        bool bad = false;
    };
    mutable std::shared_ptr<const Compiled> compiled;
};

// One line of a "menu nicklist { ... }" block: ".Label:command", "-" or a
// submenu's "Label".
struct MenuLine {
    int depth = 0;
    bool separator = false;
    std::string label;
    std::string command;  // empty for a submenu
    int line = 0;
};

struct MenuDef {
    std::vector<std::string> kinds;  // status, channel, query, nicklist, menubar
    std::vector<MenuLine> lines;
};

struct Script {
    std::string name;
    std::vector<MenuDef> menus;
    std::vector<DialogSpec> dialogs;
    std::vector<Alias> aliases;
    std::vector<Handler> handlers;
    std::vector<std::pair<std::string, bool>> groups;
};

struct Item {
    enum Kind { Text, Open, Close } kind;
    std::string text;
    int line;
};

void tokenizeBody(const std::string& text, int firstLine, std::vector<Item>& items) {
    std::istringstream in(text);
    std::string lineText;
    int line = firstLine;
    while (std::getline(in, lineText)) {
        std::vector<std::string> current;
        auto flush = [&] {
            if (!current.empty()) items.push_back({Item::Text, joinWords(current), line});
            current.clear();
        };
        for (const auto& w : words(lineText)) {
            if (w == "{") { flush(); items.push_back({Item::Open, {}, line}); }
            else if (w == "}") { flush(); items.push_back({Item::Close, {}, line}); }
            else if (w == "|") flush();
            else current.push_back(w);
        }
        flush();
        ++line;
    }
}

// "(cond) rest" or "(a) && (b) rest".
void splitCondition(const std::string& text, std::string& condition, std::string& rest) {
    std::string t = trim(text);
    if (t.empty() || t[0] != '(') { condition = t; rest.clear(); return; }
    size_t end = matchingParen(t, 0);
    if (end == std::string::npos) { condition = t.substr(1); rest.clear(); return; }
    std::string whole = t.substr(0, end + 1);
    std::string remaining = trim(t.substr(end + 1));
    while (remaining.rfind("&&", 0) == 0 || remaining.rfind("||", 0) == 0) {
        const std::string op = remaining.substr(0, 2);
        const std::string next = trim(remaining.substr(2));
        if (next.empty() || next[0] != '(') break;
        const size_t close = matchingParen(next, 0);
        if (close == std::string::npos) break;
        whole += " " + op + " " + next.substr(0, close + 1);
        remaining = trim(next.substr(close + 1));
    }
    condition = whole == t.substr(0, end + 1) ? t.substr(1, end - 1) : whole;
    rest = remaining;
}

Body parseBlock(const std::vector<Item>& items, size_t& at, bool inBlock);

Body inlineBody(const std::string& text, int line) {
    std::vector<Item> items;
    items.push_back({Item::Text, text, line});
    size_t at = 0;
    return parseBlock(items, at, false);
}

Body bodyAfterHeader(const std::vector<Item>& items, size_t& at, const std::string& rest, int line) {
    if (!rest.empty()) return inlineBody(rest, line);
    if (at < items.size() && items[at].kind == Item::Open) {
        ++at;
        return parseBlock(items, at, true);
    }
    return {};
}

Body parseBlock(const std::vector<Item>& items, size_t& at, bool inBlock) {
    Body out;
    while (at < items.size()) {
        const Item& item = items[at];
        if (item.kind == Item::Close) {
            ++at;
            if (inBlock) return out;
            continue;
        }
        if (item.kind == Item::Open) {
            ++at;
            Node block;
            block.kind = Node::Block;
            block.line = item.line;
            block.body = parseBlock(items, at, true);
            out.push_back(std::move(block));
            continue;
        }
        const std::string keyword = lowerOf(firstWord(item.text));
        if (keyword == "if" || keyword == "while") {
            Node node;
            node.kind = keyword == "if" ? Node::If : Node::While;
            node.line = item.line;
            std::string rest;
            splitCondition(afterFirstWord(item.text), node.text, rest);
            ++at;
            node.body = bodyAfterHeader(items, at, rest, item.line);
            if (node.kind == Node::If) {
                while (at < items.size() && items[at].kind == Item::Text) {
                    const std::string& next = items[at].text;
                    const std::string k1 = lowerOf(firstWord(next));
                    const std::string k2 = lowerOf(firstWord(afterFirstWord(next)));
                    if (k1 == "elseif" || (k1 == "else" && k2 == "if")) {
                        const std::string header = k1 == "elseif" ? afterFirstWord(next) : afterFirstWord(afterFirstWord(next));
                        std::string condition, restOf;
                        splitCondition(header, condition, restOf);
                        const int line = items[at].line;
                        ++at;
                        Body branch = bodyAfterHeader(items, at, restOf, line);
                        node.elseIfs.emplace_back(condition, std::move(branch));
                        continue;
                    }
                    if (k1 == "else") {
                        const int line = items[at].line;
                        const std::string restOf = afterFirstWord(next);
                        ++at;
                        node.hasElse = true;
                        node.otherwise = bodyAfterHeader(items, at, restOf, line);
                    }
                    break;
                }
            }
            out.push_back(std::move(node));
            continue;
        }
        Node node;
        node.line = item.line;
        const std::string text = trim(item.text);
        if (text.size() > 1 && text[0] == ':' && text.find(' ') == std::string::npos) {
            node.kind = Node::Label;
            node.text = lowerOf(text.substr(1));
        } else {
            node.text = text;
        }
        out.push_back(std::move(node));
        ++at;
    }
    return out;
}

Body parseBody(const std::string& text, int firstLine) {
    std::vector<Item> items;
    tokenizeBody(text, firstLine, items);
    size_t at = 0;
    return parseBlock(items, at, false);
}

// Fields of "on level:EVENT:...:" after EVENT, before the commands.
int fieldsAfter(const std::string& event) {
    static const std::set<std::string> three = {"DIALOG"};
    static const std::set<std::string> two = {"TEXT", "ACTION", "NOTICE", "PARSELINE"};
    static const std::set<std::string> none = {"QUIT", "NICK", "CONNECT", "DISCONNECT", "START", "EXIT", "LOAD",
                                               "UNLOAD", "LOGON", "CONNECTFAIL", "ACTIVE", "APPACTIVE", "BACK",
                                               "PING", "PONG", "USERMODE", "NOTIFY", "UNOTIFY"};
    if (three.count(event)) return 3;
    if (two.count(event)) return 2;
    if (none.count(event)) return 0;
    return 1;
}

// Reads a script file into a Script.
std::vector<std::string> parseScript(const std::string& name, const std::string& source, Script& script) {
    std::vector<std::string> problems;
    script.name = name;
    // Lines, without comments; mIRC .ini script files have "n0=" prefixes.
    std::vector<std::string> lines;
    {
        std::istringstream in(source);
        std::string raw;
        bool comment = false;
        bool aliasSection = false;
        static const std::regex iniLine("^n[0-9]+=(.*)$");
        while (std::getline(in, raw)) {
            if (!raw.empty() && raw.back() == '\r') raw.pop_back();
            if (lines.empty() && raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB &&
                (unsigned char)raw[2] == 0xBF)
                raw.erase(0, 3);
            std::smatch m;
            if (std::regex_match(raw, m, iniLine)) raw = m[1].str();
            else if (trim(raw).size() > 2 && trim(raw)[0] == '[' && trim(raw).back() == ']') {
                aliasSection = sameText(trim(raw), "[aliases]");
                lines.emplace_back();
                continue;
            }
            std::string t = trim(raw);
            if (comment) {
                if (t.find("*/") != std::string::npos) comment = false;
                lines.emplace_back();
                continue;
            }
            if (t.rfind("/*", 0) == 0) {
                if (t.find("*/", 2) == std::string::npos) comment = true;
                lines.emplace_back();
                continue;
            }
            if (!t.empty() && t[0] == ';') { lines.emplace_back(); continue; }
            if (aliasSection && !t.empty() && t[0] != '}' && lowerOf(firstWord(t)) != "alias" && raw.size() && !isSpace(raw[0]))
                t = "alias " + (t[0] == '/' ? t.substr(1) : t);
            lines.push_back(t);
        }
        // "$&" continues a line on the next.
        for (size_t at = 0; at + 1 < lines.size(); ++at) {
            std::string& line = lines[at];
            if (line.size() >= 2 && line.compare(line.size() - 2, 2, "$&") == 0) {
                line = trim(line.substr(0, line.size() - 2)) + " " + lines[at + 1];
                lines[at + 1].clear();
            }
        }
    }

    // The commands after a header: "cmd", or "{ ... }" over several lines.
    auto collect = [&](size_t& index, std::string rest, int& firstLine) -> std::string {
        rest = trim(rest);
        firstLine = int(index) + 1;
        if (rest.empty() && index + 1 < lines.size() && trim(lines[index + 1]).rfind("{", 0) == 0) {
            ++index;
            rest = trim(lines[index]);
            firstLine = int(index) + 1;
        }
        if (rest.empty() || rest[0] != '{') return rest;
        rest.erase(0, 1);
        int depth = 1;
        std::string out;
        std::string current = rest;
        for (;;) {
            std::vector<std::string> kept;
            bool done = false;
            for (const auto& w : words(current)) {
                if (w == "{") ++depth;
                else if (w == "}" && --depth == 0) { done = true; break; }
                kept.push_back(w);
            }
            out += joinWords(kept) + "\n";
            if (done) break;
            if (index + 1 >= lines.size()) {
                problems.push_back("line " + std::to_string(firstLine) + ": a { has no matching }");
                break;
            }
            current = lines[++index];
        }
        return out;
    };

    std::string group;
    for (size_t index = 0; index < lines.size(); ++index) {
        const std::string line = lines[index];
        if (line.empty()) continue;
        const int lineNumber = int(index) + 1;
        const std::string keyword = lowerOf(firstWord(line));
        if (line[0] == '#') {
            const auto parts = words(line);
            const std::string state = parts.size() > 1 ? lowerOf(parts[1]) : "";
            if (state == "end") group.clear();
            else if (state == "on" || state == "off") {
                group = lowerOf(parts[0]);
                script.groups.emplace_back(group, state == "on");
            } else problems.push_back("line " + std::to_string(lineNumber) + ": a group needs on, off or end");
            continue;
        }
        if (keyword == "alias") {
            std::string rest = afterFirstWord(line);
            Alias alias;
            while (rest.size() > 1 && rest[0] == '-') {
                if (lowerOf(firstWord(rest)) == "-l") alias.local = true;
                rest = afterFirstWord(rest);
            }
            alias.name = lowerOf(firstWord(rest));
            if (!alias.name.empty() && alias.name[0] == '/') alias.name.erase(0, 1);
            rest = afterFirstWord(rest);
            int first = lineNumber;
            const std::string bodyText = collect(index, rest, first);
            if (alias.name.empty()) { problems.push_back("line " + std::to_string(lineNumber) + ": alias without a name"); continue; }
            alias.body = parseBody(bodyText, first);
            alias.script = script.name;
            script.aliases.push_back(std::move(alias));
            continue;
        }
        if (keyword == "on" || keyword == "ctcp" || keyword == "raw") {
            std::string rest = afterFirstWord(line);
            Handler handler;
            handler.kind = keyword;
            handler.group = group;
            handler.line = lineNumber;
            // Prefixes on the level.
            size_t p = 0;
            while (p < rest.size() && std::string("^@!&$+=").find(rest[p]) != std::string::npos) {
                if (rest[p] == '^') handler.caret = true;
                else if (rest[p] == '@') handler.meOp = true;
                else if (rest[p] == '!') handler.notMe = true;
                else if (rest[p] == '$') handler.regex = true;
                ++p;
            }
            rest = rest.substr(p);
            auto field = [&](std::string& into) -> bool {
                const size_t colon = rest.find(':');
                if (colon == std::string::npos) return false;
                into = rest.substr(0, colon);
                rest = rest.substr(colon + 1);
                return true;
            };
            bool ok = field(handler.level);
            if (keyword == "on") {
                std::string eventName;
                ok = ok && field(eventName);
                handler.event = upperOf(trim(eventName));
                const int count = fieldsAfter(handler.event);
                if (ok && count == 3) {
                    ok = field(handler.target) && field(handler.extra) && field(handler.match);
                } else if (ok && count == 2) {
                    if (handler.event == "PARSELINE") ok = field(handler.target) && field(handler.match);
                    else ok = field(handler.match) && field(handler.target);
                } else if (ok && count == 1) {
                    static const std::set<std::string> matchEvents = {
                        "SNOTICE", "CTCPREPLY", "SIGNAL", "WALLOPS", "ERROR", "HOTLINK",
                        "SOCKOPEN", "SOCKREAD", "SOCKWRITE", "SOCKCLOSE", "SOCKLISTEN", "UDPREAD"};
                    ok = field(matchEvents.count(handler.event) ? handler.match : handler.target);
                }
            } else if (keyword == "ctcp") {
                handler.event = "CTCP";
                ok = ok && field(handler.match) && field(handler.target);
            } else {
                handler.event = "RAW";
                handler.extra = handler.level;
                handler.level = "*";
                ok = ok && field(handler.match);
            }
            int first = lineNumber;
            const std::string bodyText = collect(index, rest, first);
            if (!ok) { problems.push_back("line " + std::to_string(lineNumber) + ": could not read this event's fields"); continue; }
            handler.body = parseBody(bodyText, first);
            script.handlers.push_back(std::move(handler));
            continue;
        }
        if (keyword == "menu") {
            MenuDef def;
            for (const auto& kind : splitChar(firstWord(afterFirstWord(line)), ','))
                if (!trim(kind).empty()) def.kinds.push_back(lowerOf(trim(kind)));
            std::string open = trim(afterFirstWord(afterFirstWord(line)));
            if (open.empty() && index + 1 < lines.size() && trim(lines[index + 1]) == "{") { ++index; open = "{"; }
            if (open != "{") { problems.push_back("line " + std::to_string(lineNumber) + ": a menu needs { on its line"); continue; }
            // The menu's lines, to its closing brace. A line ending in { opens a
            // command block, and a line starting with } closes one.
            std::vector<std::pair<std::string, int>> body;
            int depth = 1;
            while (++index < lines.size()) {
                const std::string t = trim(lines[index]);
                if (t.empty()) continue;
                if (t[0] == '}' && --depth == 0) break;
                body.emplace_back(t, int(index) + 1);
                if (t.back() == '{') ++depth;
            }
            if (depth != 0) problems.push_back("line " + std::to_string(lineNumber) + ": the menu has no closing }");
            for (size_t k = 0; k < body.size(); ++k) {
                std::string t = body[k].first;
                MenuLine item;
                item.line = body[k].second;
                while (item.depth < int(t.size()) && t[size_t(item.depth)] == '.') ++item.depth;
                t = trim(t.substr(size_t(item.depth)));
                if (t == "-") { item.separator = true; def.lines.push_back(item); continue; }
                // The label ends at the first colon outside parentheses.
                size_t colon = std::string::npos;
                int paren = 0;
                for (size_t c = 0; c < t.size(); ++c) {
                    if (t[c] == '(') ++paren;
                    else if (t[c] == ')') --paren;
                    else if (t[c] == ':' && paren == 0) { colon = c; break; }
                }
                if (colon == std::string::npos) { item.label = t; def.lines.push_back(item); continue; }
                item.label = trim(t.substr(0, colon));
                std::string command = trim(t.substr(colon + 1));
                if (!command.empty() && command.back() == '{') {  // "Label:{" then lines, then "}"
                    command.pop_back();
                    std::string block = trim(command);
                    int nest = 1;
                    while (++k < body.size()) {
                        const std::string& inner = body[k].first;
                        const bool closes = inner[0] == '}', opens = inner.back() == '{';
                        if (closes && !opens && --nest == 0) break;  // "} else {" stays inside
                        if (opens && !closes) ++nest;
                        block += "\n" + inner;
                    }
                    command = block;
                } else if (command.size() >= 2 && command.front() == '{' && command.back() == '}') {
                    command = trim(command.substr(1, command.size() - 2));
                }
                item.command = command.empty() ? std::string("noop") : command;
                def.lines.push_back(item);
            }
            script.menus.push_back(std::move(def));
            continue;
        }
        if (keyword == "dialog") {
            DialogSpec spec;
            const std::string header = afterFirstWord(line);
            const auto hw = words(header);
            size_t hIdx = 0;
            if (hIdx < hw.size() && hw[hIdx][0] == '-') ++hIdx;
            if (hIdx >= hw.size()) {
                problems.push_back("line " + std::to_string(lineNumber) + ": dialog needs a name");
                continue;
            }
            spec.name = hw[hIdx];
            spec.title = spec.name;
            int first = lineNumber;
            const std::string bodyText = collect(index, afterFirstWord(header), first);
            std::istringstream din(bodyText);
            std::string dline;
            while (std::getline(din, dline)) {
                dline = trim(dline);
                if (dline.empty() || dline[0] == ';') continue;
                const std::string dk = lowerOf(firstWord(dline));
                const std::string drest = trim(afterFirstWord(dline));
                auto unquote = [](std::string s) {
                    s = trim(s);
                    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') return s.substr(1, s.size() - 2);
                    return s;
                };
                if (dk == "title") {
                    spec.title = unquote(drest);
                } else if (dk == "size") {
                    const auto nums = words(drest);
                    if (nums.size() >= 4) {
                        spec.x = int(toInteger(nums[0]));
                        spec.y = int(toInteger(nums[1]));
                        spec.w = std::max(80, int(toInteger(nums[2])));
                        spec.h = std::max(60, int(toInteger(nums[3])));
                    }
                } else if (dk == "option") {
                    if (lowerOf(drest).find("pixels") != std::string::npos) spec.pixels = true;
                } else if (dk == "text" || dk == "edit" || dk == "button" || dk == "check" || dk == "radio" ||
                           dk == "list" || dk == "combo" || dk == "box" || dk == "tab") {
                    DialogControl ctrl;
                    ctrl.kind = dk;
                    std::vector<std::string> parts;
                    std::string cur;
                    bool inQ = false;
                    for (char ch : drest) {
                        if (ch == '"') { inQ = !inQ; cur += ch; }
                        else if (ch == ',' && !inQ) { parts.push_back(trim(cur)); cur.clear(); }
                        else cur += ch;
                    }
                    if (!trim(cur).empty()) parts.push_back(trim(cur));
                    size_t pAt = 0;
                    if (pAt < parts.size() && !parts[pAt].empty() && (parts[pAt][0] == '"' || !isNumber(parts[pAt]))) {
                        ctrl.text = unquote(parts[pAt++]);
                    }
                    if (pAt < parts.size()) ctrl.id = int(toInteger(parts[pAt++]));
                    if (pAt < parts.size()) {
                        const auto coords = words(parts[pAt++]);
                        if (coords.size() >= 4) {
                            ctrl.x = int(toInteger(coords[0]));
                            ctrl.y = int(toInteger(coords[1]));
                            ctrl.w = std::max(10, int(toInteger(coords[2])));
                            ctrl.h = std::max(10, int(toInteger(coords[3])));
                        }
                    }
                    while (pAt < parts.size()) {
                        if (!ctrl.style.empty()) ctrl.style += ' ';
                        ctrl.style += lowerOf(parts[pAt++]);
                    }
                    if (ctrl.style.find("disable") != std::string::npos) ctrl.enabled = false;
                    if (ctrl.style.find("hide") != std::string::npos) ctrl.visible = false;
                    if (!ctrl.text.empty() && (ctrl.kind == "edit" || ctrl.kind == "list" || ctrl.kind == "combo"))
                        ctrl.items.push_back(ctrl.text);
                    if (ctrl.id > 0) spec.controls.push_back(std::move(ctrl));
                }
            }
            script.dialogs.push_back(std::move(spec));
            continue;
        }
        if (line == "}") continue;
        problems.push_back("line " + std::to_string(lineNumber) + ": not understood: " + line.substr(0, 60));
    }
    return problems;
}

// ---------------------------------------------------------------- running

struct ScriptError : std::runtime_error {
    explicit ScriptError(const std::string& what) : std::runtime_error(what) {}
};
struct HaltSignal {};

struct Frame {
    std::vector<std::string> args;
    std::map<std::string, std::string, CiLess> locals;
    const Event* event = nullptr;
    std::string script;
    bool isid = false;
    int line = 0;
};

struct Flow {
    bool ret = false, brk = false, cont = false;
    std::string value;
    std::string label;
};

struct Timer {
    std::string name;
    long long reps = 1;       // 0: forever
    long long delayMs = 1000;
    long long nextMs = 0;
    std::string command;
    std::string script;
};

struct User {
    std::string mask;
    std::vector<std::string> levels;
};

using Table = std::map<std::string, std::string, CiLess>;

long long steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

bool wildMatch(const std::string& pattern, const std::string& text, bool caseSensitive) {
    size_t p = 0, t = 0, starP = std::string::npos, starT = 0;
    auto same = [&](char a, char b) { return caseSensitive ? a == b : lowerChar(a) == lowerChar(b); };
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            starP = p++;
            starT = t;
        } else if (p < pattern.size() && pattern[p] == '&' && text[t] != ' ') {
            while (t < text.size() && text[t] != ' ') ++t;
            ++p;
        } else if (p < pattern.size() && (pattern[p] == '?' || same(pattern[p], text[t]))) {
            ++p;
            ++t;
        } else if (starP != std::string::npos) {
            p = starP + 1;
            t = ++starT;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

struct MircEngine::Impl {
    MircEngine& owner;
    Host& host;
    fs::path data;
    std::vector<Script> scripts;
    std::map<std::string, bool, CiLess> groups;
    Table vars;
    std::map<std::string, long long, CiLess> varExpiry;
    std::map<std::string, Table, CiLess> tables;
    std::map<std::string, Timer, CiLess> timers;
    std::vector<User> users;
    std::map<std::string, std::string, CiLess> ial;  // nick -> user@host
    std::map<std::string, std::vector<std::string>, CiLess> regml;
    std::string v1, v2;
    std::mt19937 random{std::random_device{}()};
    long long steps = 0;
    int depth = 0;
    bool halting = false;
    bool haltdef = false;
    bool varsDirty = false;
    long long lastSave = 0;
    long long nowMs = 0;
    int timerSerial = 0;

    ScriptPermissions perms;
    ScriptSockets sockets;
    ScriptNative native;
    std::string activeSockName;
    int lastSockErr = 0;
    std::size_t lastSockBr = 0;
    std::string currentParseLine;
    std::string currentParseType;
    bool parseHalted = false;

    struct OpenDialog {
        DialogSpec spec;
        std::string tableName;
        std::string scriptName;
        bool active = false;
    };
    std::map<std::string, OpenDialog, CiLess> openDialogs;
    std::string activeDname, activeDevent;
    int activeDid = 0;

    struct CustomWindow {
        std::string name;
        std::vector<std::string> lines;
        bool picture = false;
        int w = 0, h = 0;
        std::vector<std::uint32_t> pixels;
    };
    std::map<std::string, CustomWindow, CiLess> customWindows;

    Impl(MircEngine& engine, Host& h, std::string folder, std::string scriptsDir)
        : owner(engine), host(h), data(pathOf(folder)), sockets(h),
          native(scriptsDir.empty() ? utf8(pathOf(folder).parent_path()) : std::move(scriptsDir)) {
        loadVariables();
    }

    // ------------------------------------------------------------ files
    fs::path dataPath(const std::string& name) {
        std::string clean = trim(name);
        if (clean.size() >= 2 && clean.front() == '"' && clean.back() == '"') clean = clean.substr(1, clean.size() - 2);
        if (clean.empty()) throw ScriptError("no file name");
        const fs::path relative = pathOf(clean);
        if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory() ||
            clean.find("..") != std::string::npos || clean.find(':') != std::string::npos)
            throw ScriptError("scripts keep their files in the scripts data folder; use a plain file name");
        std::error_code ignored;
        fs::create_directories(data, ignored);
        return data / relative;
    }

    std::vector<std::string> readLines(const fs::path& file) {
        std::vector<std::string> out;
        std::ifstream in(file, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            out.push_back(line);
        }
        return out;
    }

    void writeLines(const fs::path& file, const std::vector<std::string>& lines) {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        for (const auto& line : lines) out << line << "\r\n";
    }

    using Ini = std::vector<std::pair<std::string, std::vector<std::pair<std::string, std::string>>>>;
    Ini readIni(const fs::path& file) {
        Ini ini;
        for (const auto& raw : readLines(file)) {
            const std::string line = trim(raw);
            if (line.size() > 1 && line[0] == '[' && line.back() == ']') ini.emplace_back(line.substr(1, line.size() - 2), std::vector<std::pair<std::string, std::string>>{});
            else if (!line.empty() && !ini.empty()) {
                const size_t eq = line.find('=');
                if (eq != std::string::npos) ini.back().second.emplace_back(line.substr(0, eq), line.substr(eq + 1));
            }
        }
        return ini;
    }
    void writeIni(const fs::path& file, const Ini& ini) {
        std::vector<std::string> lines;
        for (const auto& section : ini) {
            lines.push_back("[" + section.first + "]");
            for (const auto& item : section.second) lines.push_back(item.first + "=" + item.second);
        }
        writeLines(file, lines);
    }

    void loadVariables() {
        std::error_code ignored;
        if (!fs::exists(data / "vars.ini", ignored)) return;
        for (const auto& line : readLines(data / "vars.ini")) {
            const size_t space = line.find(' ');
            if (line.size() > 1 && line[0] == '%') vars[line.substr(0, space)] = space == std::string::npos ? "" : line.substr(space + 1);
        }
    }
    void saveVariables() {
        if (!varsDirty) return;
        std::error_code ignored;
        fs::create_directories(data, ignored);
        std::vector<std::string> lines;
        for (const auto& item : vars) lines.push_back(item.first + " " + item.second);
        writeLines(data / "vars.ini", lines);
        varsDirty = false;
    }

    // ------------------------------------------------------------ errors
    void report(const std::string& message, const Frame& f) {
        std::string where;
        if (!f.script.empty()) where = " (" + f.script + (f.line ? " line " + std::to_string(f.line) : std::string()) + ")";
        host.echo("* " + message + where);
    }
    void step() {
        if (++steps > 1000000) throw ScriptError("script stopped: too many steps (an endless loop?)");
    }

    // ------------------------------------------------------------ lookups
    const Alias* findAlias(const std::string& name, const std::string& fromScript) const {
        const std::string key = lowerOf(name);
        for (const auto& s : scripts)
            for (const auto& a : s.aliases)
                if (a.name == key && (!a.local || a.script == fromScript)) return &a;
        return nullptr;
    }

    std::string channelOf(const Frame& f) const {
        if (f.event) return f.event->channel;
        return host.activeChannel();
    }

    std::string replyTarget(const Frame& f) const {
        if (f.event) {
            if (!f.event->channel.empty()) return f.event->channel;
            if (!f.event->nick.empty() && f.event->type != "INPUT") return f.event->nick;
        }
        return host.activeChannel();
    }

    std::string getVariable(const std::string& name, const Frame& f) const {
        auto local = f.locals.find(name);
        if (local != f.locals.end()) return local->second;
        auto global = vars.find(name);
        return global == vars.end() ? std::string() : global->second;
    }

    void setGlobal(const std::string& name, const std::string& value) {
        vars[name] = value;
        varsDirty = true;
    }

    bool memberHas(const std::string& channel, const std::string& nick, const std::string& prefixes) const {
        for (const auto& m : host.members(channel))
            if (sameText(m.nick, nick)) return m.prefixes.find_first_of(prefixes) != std::string::npos;
        return false;
    }
    bool isMember(const std::string& channel, const std::string& nick) const {
        for (const auto& m : host.members(channel))
            if (sameText(m.nick, nick)) return true;
        return false;
    }

    std::string addressOf(const std::string& nick) const {
        auto found = ial.find(nick);
        return found == ial.end() ? std::string() : found->second;
    }

    // ------------------------------------------------------------ evaluation
    std::string evalLine(const std::string& text, Frame& f) {
        if (text.find_first_of("$%#[") == std::string::npos) {
            // Nothing to work out: only spacing changes.
            return joinWords(words(text));
        }
        const auto list = tokens(text);
        // raw: the token as written, so a following [ $+ ... ] can build a
        // name from it: %score. [ $+ [ $nick ] ] is the variable %score.<nick>.
        struct Piece { std::string value; bool glued; std::string raw; };
        std::vector<Piece> pieces;
        bool glueNext = false;
        for (size_t at = 0; at < list.size(); ++at) {
            const std::string& tok = list[at];
            if (tok == "$+") { glueNext = true; continue; }
            std::string value, raw;
            if (tok == "[") {
                int nest = 1;
                size_t close = at + 1;
                while (close < list.size()) {
                    if (list[close] == "[") ++nest;
                    else if (list[close] == "]" && --nest == 0) break;
                    ++close;
                }
                const std::string inner = joinWords(list, at + 1, close);
                if (close > at + 1 && list[at + 1] == "$+" && !pieces.empty() && !pieces.back().raw.empty()) {
                    Piece& before = pieces.back();
                    before.raw += evalLine(joinWords(list, at + 2, close), f);
                    before.value = evalToken(before.raw, f);
                    at = close < list.size() ? close : list.size();
                    glueNext = false;
                    continue;
                }
                value = evalLine(inner, f);
                if (!inner.empty() && trim(inner)[0] == '[') value = evalLine(value, f);
                at = close < list.size() ? close : list.size();
            } else if (tok == "]") {
                continue;
            } else {
                value = evalToken(tok, f);
                raw = tok;
            }
            pieces.push_back({value, glueNext, raw});
            glueNext = false;
        }
        std::string out;
        bool first = true;
        for (const auto& piece : pieces) {
            if (piece.glued) { out += piece.value; first = false; continue; }
            if (piece.value.empty()) continue;
            if (!first) out += ' ';
            out += piece.value;
            first = false;
        }
        return out;
    }

    std::string evalToken(const std::string& tok, Frame& f) {
        if (tok.size() > 1 && tok[0] == '$') return evalIdentifier(tok, f);
        if (tok.size() > 1 && tok[0] == '%') return getVariable(tok, f);
        if (tok == "#") return channelOf(f);
        if (tok.size() > 2 && tok[0] == '#' && tok[1] == '$') return "#" + evalIdentifier(tok.substr(1), f);
        return tok;
    }

    std::string evalIdentifier(const std::string& tok, Frame& f) {
        size_t at = 1;
        bool must = false;
        if (tok.size() > 2 && tok[1] == '$' && (isAlnum(tok[2]) || tok[2] == '_')) { must = true; at = 2; }
        if (at < tok.size() && tok[at] == '!') return "$" + tok.substr(at + 1);  // $!name stays $name for later
        const size_t nameStart = at;
        if (at < tok.size() && isDigit(tok[at])) {
            while (at < tok.size() && isDigit(tok[at])) ++at;
            if (at < tok.size() && tok[at] == '-') {
                ++at;
                while (at < tok.size() && isDigit(tok[at])) ++at;
            }
        } else {
            while (at < tok.size() && (isAlnum(tok[at]) || tok[at] == '_')) ++at;
        }
        const std::string name = lowerOf(tok.substr(nameStart, at - nameStart));
        std::vector<std::string> params;
        bool hasParams = false;
        if (at < tok.size() && tok[at] == '(') {
            const size_t close = matchingParen(tok, at);
            if (close != std::string::npos) {
                params = splitParams(tok.substr(at + 1, close - at - 1));
                hasParams = true;
                at = close + 1;
            }
        }
        std::string prop;
        if (at + 1 < tok.size() && tok[at] == '.' && std::isalpha(static_cast<unsigned char>(tok[at + 1]))) {
            ++at;
            const size_t propStart = at;
            while (at < tok.size() && isAlnum(tok[at])) ++at;
            prop = lowerOf(tok.substr(propStart, at - propStart));
        }
        if (name.empty() && !hasParams) return tok;  // a lone "$" or "$." stays as written
        std::string value = identifier(name, params, hasParams, prop, f);
        if (must && value.empty()) { halting = true; throw HaltSignal{}; }
        return value + tok.substr(at);
    }

    // ------------------------------------------------------------ conditions
    bool truthy(const std::string& value) const { return !(value.empty() || value == "0" || sameText(value, "$false")); }

    bool condition(const std::string& text, Frame& f) {
        step();
        const std::string s = trim(text);
        if (s.empty()) return false;
        // || then && at the top level.
        for (const char* op : {"||", "&&"}) {
            std::vector<std::string> parts;
            int nest = 0;
            size_t last = 0;
            for (size_t at = 0; at + 1 < s.size(); ++at) {
                if (s[at] == '(') ++nest;
                else if (s[at] == ')') --nest;
                else if (nest == 0 && s[at] == op[0] && s[at + 1] == op[1]) {
                    parts.push_back(s.substr(last, at - last));
                    last = at + 2;
                    ++at;
                }
            }
            if (!parts.empty()) {
                parts.push_back(s.substr(last));
                if (op[0] == '|') {
                    for (const auto& part : parts) if (condition(part, f)) return true;
                    return false;
                }
                for (const auto& part : parts) if (!condition(part, f)) return false;
                return true;
            }
        }
        if (s[0] == '(') {
            const size_t close = matchingParen(s, 0);
            if (close == s.size() - 1) return condition(s.substr(1, close - 1), f);
        }
        const auto list = tokens(s);
        static const std::set<std::string> operators = {
            "==", "===", "!=", "!==", "<", ">", "<=", ">=", "//", "\\\\", "&", "isin", "isincs", "iswm", "iswmcs",
            "isnum", "isletter", "isalnum", "isalpha", "islower", "isupper", "ison", "isop", "ishop", "isvoice",
            "isreg", "isowner", "isadmin", "ischan", "isban", "isaop", "isavoice", "isprotect", "isignore",
            "isnotify", "isquiet", "isinvite", "isexcept"};
        for (size_t at = 0; at < list.size(); ++at) {
            std::string op = lowerOf(list[at]);
            bool negate = false;
            if (op.size() > 1 && op[0] == '!' && op != "!=" && op != "!==" && operators.count(op.substr(1))) {
                negate = true;
                op = op.substr(1);
            }
            if (!operators.count(op) || (at == 0 && op != "isnum")) continue;
            if (at == 0) break;
            const std::string left = evalLine(joinWords(list, 0, at), f);
            const std::string right = evalLine(joinWords(list, at + 1), f);
            v1 = left;
            v2 = right;
            const bool result = compare(left, op, right, f);
            return negate ? !result : result;
        }
        if (s[0] == '!' && s.size() > 1 && s[1] != '=') return !condition(s.substr(1), f);
        const std::string value = evalLine(s, f);
        v1 = value;
        return truthy(value);
    }

    bool compare(const std::string& a, const std::string& op, const std::string& b, Frame& f) {
        const bool numbers = isNumber(a) && isNumber(b);
        if (op == "==") return numbers ? toNumber(a) == toNumber(b) : sameText(a, b);
        if (op == "===") return a == b;
        if (op == "!=") return numbers ? toNumber(a) != toNumber(b) : !sameText(a, b);
        if (op == "!==") return a != b;
        if (op == "<" || op == ">" || op == "<=" || op == ">=") {
            int order;
            if (numbers) { const double x = toNumber(a), y = toNumber(b); order = x < y ? -1 : x > y ? 1 : 0; }
            else order = CiLess{}(a, b) ? -1 : CiLess{}(b, a) ? 1 : 0;
            if (op == "<") return order < 0;
            if (op == ">") return order > 0;
            if (op == "<=") return order <= 0;
            return order >= 0;
        }
        if (op == "//") { const long long d = toInteger(b); return d != 0 && toInteger(a) % d == 0; }
        if (op == "\\\\") { const long long d = toInteger(b); return d == 0 || toInteger(a) % d != 0; }
        if (op == "&") return (toInteger(a) & toInteger(b)) != 0;
        if (op == "isin") return findCi(b, a) != std::string::npos;
        if (op == "isincs") return b.find(a) != std::string::npos;
        if (op == "iswm") return wildMatch(a, b, false);
        if (op == "iswmcs") return wildMatch(a, b, true);
        if (op == "isnum") {
            if (!isNumber(a)) return false;
            if (b.empty()) return true;
            const size_t dash = b.find('-', 1);
            const double v = toNumber(a);
            if (dash == std::string::npos) return v == toNumber(b);
            const std::string low = b.substr(0, dash), high = b.substr(dash + 1);
            return v >= toNumber(low) && (high.empty() || v <= toNumber(high));
        }
        auto every = [&](auto test) { return !a.empty() && std::all_of(a.begin(), a.end(), test); };
        if (op == "isletter") return every([&](char c) { return std::isalpha((unsigned char)c) && (b.empty() || findCi(b, std::string(1, c)) != std::string::npos); });
        if (op == "isalnum") return every([](char c) { return isAlnum(c); });
        if (op == "isalpha") return every([](char c) { return std::isalpha((unsigned char)c) != 0; });
        if (op == "islower") return every([](char c) { return !std::isupper((unsigned char)c); });
        if (op == "isupper") return every([](char c) { return !std::islower((unsigned char)c); });
        const std::string channel = b.empty() ? channelOf(f) : b;
        if (op == "ison") return isMember(channel, a);
        if (op == "isop") return memberHas(channel, a, "@&~");
        if (op == "ishop") return memberHas(channel, a, "%");
        if (op == "isvoice") return memberHas(channel, a, "+");
        if (op == "isowner") return memberHas(channel, a, "~");
        if (op == "isadmin") return memberHas(channel, a, "&");
        if (op == "isreg") {
            for (const auto& m : host.members(channel))
                if (sameText(m.nick, a)) return m.prefixes.empty();
            return false;
        }
        if (op == "ischan") return !a.empty() && sameText(a, host.activeChannel());
        return false;  // ban lists, notify and the like are not kept
    }

    // ------------------------------------------------------------ identifiers
    struct Call {
        Impl& e;
        Frame& f;
        const std::vector<std::string>& raw;
        bool hasParams;
        std::string prop;
        std::vector<std::string> cache;
        std::vector<bool> done;
        Call(Impl& engine, Frame& frame, const std::vector<std::string>& params, bool has, std::string p)
            : e(engine), f(frame), raw(params), hasParams(has), prop(std::move(p)), cache(params.size()), done(params.size()) {}
        size_t count() const { return hasParams ? raw.size() : 0; }
        const std::string& arg(size_t i) {
            static const std::string none;
            if (i >= raw.size()) return none;
            if (!done[i]) { cache[i] = e.evalLine(raw[i], f); done[i] = true; }
            return cache[i];
        }
        double num(size_t i) { return toNumber(arg(i)); }
        long long integer(size_t i) { return toInteger(arg(i)); }
    };

    std::string argsRange(const Frame& f, long long from, long long to) const {
        const long long n = (long long)f.args.size();
        if (from < 1) from = 1;
        if (to < 0 || to > n) to = n;
        if (from > to) return {};
        return joinWords(f.args, size_t(from - 1), size_t(to));
    }

    // Token helpers: N may be negative (from the end).
    static long long tokenIndex(long long n, long long count) { return n < 0 ? count + n + 1 : n; }

    std::string identifier(const std::string& name, const std::vector<std::string>& params, bool hasParams,
                           const std::string& prop, Frame& f) {
        step();
        if (name.empty()) {  // $( ... ) is $eval
            Call c(*this, f, params, hasParams, prop);
            return evalN(c);
        }
        if (isDigit(name[0])) {
            const size_t dash = name.find('-');
            if (name == "0") return std::to_string(f.args.size());
            if (dash == std::string::npos) {
                const long long n = std::atoll(name.c_str());
                return n >= 1 && n <= (long long)f.args.size() ? f.args[size_t(n - 1)] : std::string();
            }
            const long long from = std::atoll(name.substr(0, dash).c_str());
            const std::string high = name.substr(dash + 1);
            return argsRange(f, from, high.empty() ? -1 : std::atoll(high.c_str()));
        }
        Call c(*this, f, params, hasParams, prop);
        std::string out;
        if (builtin(name, c, out)) return out;
        if (const Alias* alias = findAlias(name, f.script)) {
            std::vector<std::string> args;
            for (size_t i = 0; i < c.count(); ++i) args.push_back(c.arg(i));
            return callAlias(*alias, args, f, true, prop);
        }
        return {};
    }

    std::string evalN(Call& c) {
        if (c.count() == 0) return {};
        const long long times = c.count() > 1 ? c.integer(1) : 1;
        if (times <= 0) return trim(c.raw[0]);
        std::string value = c.arg(0);
        for (long long k = 1; k < times && k < 10; ++k) value = evalLine(value, c.f);
        return value;
    }

    bool builtin(const std::string& name, Call& c, std::string& out);
    bool moreBuiltin(const std::string& name, Call& c, std::string& out);

    // ------------------------------------------------------------ commands
    std::string callAlias(const Alias& alias, const std::vector<std::string>& args, Frame& caller, bool isid, const std::string& prop) {
        if (++depth > 100) { --depth; throw ScriptError("too many nested alias calls"); }
        Frame f;
        f.args = args;
        f.event = caller.event;
        f.script = alias.script;
        f.isid = isid;
        f.locals["%__prop"] = prop;  // $prop
        Flow flow;
        try {
            execBody(alias.body, f, flow);
        } catch (...) {
            --depth;
            throw;
        }
        --depth;
        return flow.value;
    }

    void execBody(const Body& body, Frame& f, Flow& flow) {
        for (size_t idx = 0; idx < body.size(); ++idx) {
            if (halting || flow.ret || flow.brk || flow.cont) return;
            const Node& node = body[idx];
            step();
            f.line = node.line;
            switch (node.kind) {
            case Node::Command: execCommand(node.text, f, flow, true); break;
            case Node::Block: execBody(node.body, f, flow); break;
            case Node::Label: break;
            case Node::If: {
                if (condition(node.text, f)) { execBody(node.body, f, flow); break; }
                bool taken = false;
                for (const auto& branch : node.elseIfs) {
                    if (condition(branch.first, f)) { execBody(branch.second, f, flow); taken = true; break; }
                }
                if (!taken && node.hasElse) execBody(node.otherwise, f, flow);
                break;
            }
            case Node::While:
                while (!halting && condition(node.text, f)) {
                    execBody(node.body, f, flow);
                    if (flow.brk) { flow.brk = false; break; }
                    flow.cont = false;
                    if (flow.ret || halting || !flow.label.empty()) break;
                }
                break;
            }
            if (!flow.label.empty()) {
                size_t found = body.size();
                for (size_t k = 0; k < body.size(); ++k)
                    if (body[k].kind == Node::Label && body[k].text == flow.label) { found = k; break; }
                if (found == body.size()) return;  // the label is further out
                flow.label.clear();
                idx = found;
            }
        }
    }

    // "%name. $+ $nick" as a variable name.
    std::string varName(const std::vector<std::string>& list, size_t& at, Frame& f) {
        std::string name;
        bool glue = true;
        while (at < list.size()) {
            const std::string& tok = list[at];
            if (tok == "[" || tok == "]") { ++at; continue; }
            if (tok == "$+") { glue = true; ++at; continue; }
            if (!glue) break;
            name += tok[0] == '%' ? tok : evalToken(tok, f);
            glue = false;
            ++at;
        }
        return name;
    }

    // "1 + 2" and the like, as /set and /var work out.
    std::string arithmetic(const std::string& value) {
        const auto list = words(value);
        if (list.size() == 3 && isNumber(list[0]) && isNumber(list[2]) && list[1].size() == 1 &&
            std::string("+-*/%^").find(list[1][0]) != std::string::npos)
            return numberText(calculate(value));
        return value;
    }

    void assign(const std::string& args, Frame& f, bool local) {
        const auto list = tokens(args);
        size_t at = 0;
        long long unsetAfter = -1;
        bool plain = false;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-' && list[at][1] != '%') {
            const std::string flag = lowerOf(list[at]);
            for (size_t k = 1; k < flag.size(); ++k) {
                if (flag[k] == 'u') { unsetAfter = std::atoll(flag.c_str() + k + 1); break; }
                if (flag[k] == 'n') plain = true;
                if (flag[k] == 'g') local = false;
            }
            ++at;
        }
        const std::string name = varName(list, at, f);
        if (name.size() < 2 || name[0] != '%') throw ScriptError("/" + std::string(local ? "var" : "set") + ": a variable name starts with %");
        if (at < list.size() && list[at] == "=") ++at;
        std::string value = evalLine(joinWords(list, at), f);
        if (!plain) value = arithmetic(value);
        if (local) f.locals[name] = value;
        else {
            setGlobal(name, value);
            if (unsetAfter > 0) varExpiry[name] = nowMs + unsetAfter * 1000;
            else varExpiry.erase(name);
        }
    }

    void execVar(const std::string& args, Frame& f) {
        // "%a = 1, %b = 2": split before each ", %".
        std::vector<std::string> parts;
        int nest = 0;
        size_t last = 0;
        for (size_t at = 0; at < args.size(); ++at) {
            if (args[at] == '(') ++nest;
            else if (args[at] == ')' && nest > 0) --nest;
            else if (nest == 0 && args[at] == ',') {
                size_t next = at + 1;
                while (next < args.size() && isSpace(args[next])) ++next;
                if (next < args.size() && args[next] == '%') {
                    parts.push_back(args.substr(last, at - last));
                    last = next;
                }
            }
        }
        parts.push_back(args.substr(last));
        bool global = false;
        for (auto& part : parts) {
            std::string p = trim(part);
            while (p.size() > 1 && p[0] == '-' && p[1] != '%') {
                if (lowerOf(firstWord(p)).find('g') != std::string::npos) global = true;
                p = afterFirstWord(p);
            }
            assign(p, f, !global);
        }
    }

    void incDec(const std::string& args, Frame& f, int sign) {
        auto list = tokens(args);
        size_t at = 0;
        long long unsetAfter = -1;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-' && list[at][1] != '%' && !isDigit(list[at][1])) {
            const std::string flag = lowerOf(list[at]);
            const size_t u = flag.find('u');
            if (u != std::string::npos) unsetAfter = std::atoll(flag.c_str() + u + 1);
            ++at;
        }
        const std::string name = varName(list, at, f);
        if (name.size() < 2 || name[0] != '%') throw ScriptError(std::string("/") + (sign > 0 ? "inc" : "dec") + ": a variable name starts with %");
        const std::string amountText = evalLine(joinWords(list, at), f);
        const double amount = amountText.empty() ? 1 : calculate(amountText);
        auto local = f.locals.find(name);
        if (local != f.locals.end()) local->second = numberText(toNumber(local->second) + sign * amount);
        else {
            setGlobal(name, numberText(toNumber(getVariable(name, f)) + sign * amount));
            if (unsetAfter > 0) varExpiry[name] = nowMs + unsetAfter * 1000;
        }
    }

    void execTimer(const std::string& cmd, const std::string& rawArgs, Frame& f) {
        if (cmd == "timers") {
            const std::string a = lowerOf(trim(evalLine(rawArgs, f)));
            if (a == "off" || a == "-a off") timers.clear();
            else if (timers.empty()) host.echo("* No active timers");
            else for (const auto& t : timers) host.echo("* Timer " + t.second.name + " " + std::to_string(t.second.delayMs / 1000.0).substr(0, 5) + "s delay " + t.second.command);
            return;
        }
        std::string name = cmd.substr(5);
        auto list = tokens(evalLine(rawArgs, f));
        size_t at = 0;
        bool millis = false, high = false;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-') {
            const std::string flag = lowerOf(list[at]);
            if (flag.find('m') != std::string::npos) millis = true;
            if (flag.find('h') != std::string::npos) high = true;
            ++at;
        }
        (void)high;
        if (at < list.size() && sameText(list[at], "off")) {
            if (name.empty()) timers.clear();
            else {
                for (auto it = timers.begin(); it != timers.end();) {
                    if (wildMatch(name, it->first)) it = timers.erase(it);
                    else ++it;
                }
            }
            return;
        }
        if (at < list.size() && list[at].find(':') != std::string::npos) ++at;  // a clock time: run at the delay instead
        if (at + 2 > list.size()) {
            if (name.empty()) execTimer("timers", "", f);
            else {
                auto found = timers.find(name);
                host.echo(found == timers.end() ? "* No such timer: " + name : "* Timer " + name + " " + found->second.command);
            }
            return;
        }
        if (name.empty()) {
            do name = std::to_string(++timerSerial); while (timers.count(name));
        }
        Timer t;
        t.name = name;
        t.reps = std::max<long long>(0, toInteger(list[at]));
        const double delay = toNumber(list[at + 1]);
        t.delayMs = std::max<long long>(millis ? (long long)delay : (long long)(delay * 1000), 10);
        t.command = joinWords(list, at + 2);
        t.script = f.script;
        t.nextMs = nowMs + t.delayMs;
        if (t.command.empty()) throw ScriptError("/timer: no command");
        if (timers.size() >= 500 && !timers.count(name)) throw ScriptError("/timer: too many timers");
        timers[name] = t;
    }

    void echoCommand(const std::string& args) {
        auto list = words(args);
        size_t at = 0;
        if (at < list.size() && isNumber(list[at]) && list.size() > 1) ++at;  // a colour
        bool window = false;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-') {
            if (list[at].find_first_of("aAsSdD") == std::string::npos) window = false;
            ++at;
        }
        if (at + 1 < list.size() && !list[at].empty() && (list[at][0] == '#' || list[at][0] == '@' || list[at][0] == '=') && !window) ++at;
        host.echo(joinWords(list, at));
    }

    std::string targetOr(const std::string& word, const Frame& f) const {
        if (word == "#") return channelOf(f);
        return word;
    }

    void modeCommand(const std::string& args, Frame& f, char sign, char mode) {
        auto list = words(args);
        std::string channel = channelOf(f);
        size_t at = 0;
        if (at < list.size() && !list[at].empty() && (list[at][0] == '#' || list[at][0] == '&')) channel = list[at++];
        std::vector<std::string> nicks(list.begin() + long(at), list.end());
        for (size_t start = 0; start < nicks.size(); start += 4) {  // four per MODE line, which every server takes
            const size_t end = std::min(nicks.size(), start + 4);
            host.raw("MODE " + channel + " " + std::string(1, sign) + std::string(end - start, mode) + " " + joinWords(nicks, start, end));
        }
    }

    void fileCommand(const std::string& cmd, const std::string& args) {
        auto list = tokens(args);
        size_t at = 0;
        std::string flags;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-') flags += lowerOf(list[at++]).substr(1);
        if (at >= list.size()) throw ScriptError("/" + cmd + ": no file name");
        const fs::path file = dataPath(list[at++]);
        if (cmd == "write") {
            std::vector<std::string> lines = readLines(file);
            const std::string text = joinWords(list, at);
            if (flags.find('c') != std::string::npos) { lines.clear(); if (!text.empty()) lines.push_back(text); }
            else {
                long long n = -1;
                char how = 0;
                for (size_t k = 0; k < flags.size(); ++k) {
                    if (flags[k] == 'l' || flags[k] == 'i') {
                        how = flags[k];
                        n = std::atoll(flags.c_str() + k + 1);
                        break;
                    }
                }
                const bool remove = flags.find('d') != std::string::npos;
                if (remove) {
                    if (n < 1) n = (long long)lines.size();
                    if (n >= 1 && n <= (long long)lines.size()) lines.erase(lines.begin() + long(n - 1));
                } else if (how == 'l' && n >= 1) {
                    while ((long long)lines.size() < n) lines.emplace_back();
                    lines[size_t(n - 1)] = text;
                } else if (how == 'i' && n >= 1) {
                    if (n > (long long)lines.size()) lines.push_back(text);
                    else lines.insert(lines.begin() + long(n - 1), text);
                } else {
                    lines.push_back(text);
                }
            }
            if (lines.size() > 100000) throw ScriptError("/write: the file is too long");
            writeLines(file, lines);
        } else if (cmd == "remove") {
            std::error_code ignored;
            fs::remove(file, ignored);
        } else if (cmd == "writeini") {
            if (at + 2 > list.size()) throw ScriptError("/writeini: file section item value");
            const std::string section = list[at], item = list[at + 1], value = joinWords(list, at + 2);
            Ini ini = readIni(file);
            auto s = std::find_if(ini.begin(), ini.end(), [&](const auto& x) { return sameText(x.first, section); });
            if (s == ini.end()) { ini.emplace_back(section, std::vector<std::pair<std::string, std::string>>{}); s = ini.end() - 1; }
            auto it = std::find_if(s->second.begin(), s->second.end(), [&](const auto& x) { return sameText(x.first, item); });
            if (it == s->second.end()) s->second.emplace_back(item, value);
            else it->second = value;
            writeIni(file, ini);
        } else if (cmd == "remini") {
            if (at >= list.size()) throw ScriptError("/remini: file section [item]");
            const std::string section = list[at];
            Ini ini = readIni(file);
            auto s = std::find_if(ini.begin(), ini.end(), [&](const auto& x) { return sameText(x.first, section); });
            if (s != ini.end()) {
                if (at + 1 < list.size()) {
                    const std::string item = list[at + 1];
                    s->second.erase(std::remove_if(s->second.begin(), s->second.end(), [&](const auto& x) { return sameText(x.first, item); }), s->second.end());
                } else {
                    ini.erase(s);
                }
                writeIni(file, ini);
            }
        }
    }

    void hashCommand(const std::string& cmd, const std::string& args) {
        auto list = words(args);
        size_t at = 0;
        std::string flags;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-') flags += lowerOf(list[at++]).substr(1);
        if (at >= list.size()) throw ScriptError("/" + cmd + ": no table name");
        const std::string table = list[at++];
        if (cmd == "hmake") { tables[table]; return; }
        if (cmd == "hfree") {
            if (flags.find('w') != std::string::npos) {
                for (auto it = tables.begin(); it != tables.end();) {
                    if (wildMatch(table, it->first)) it = tables.erase(it);
                    else ++it;
                }
            } else tables.erase(table);
            return;
        }
        auto found = tables.find(table);
        if (found == tables.end()) {
            if (cmd == "hadd" || cmd == "hinc" || cmd == "hdec" || cmd == "hload") found = tables.emplace(table, Table{}).first;
            else if (cmd == "hdel") return;
            else throw ScriptError("/" + cmd + ": no such table " + table);
        }
        Table& t = found->second;
        if (cmd == "hsave" || cmd == "hload") {
            if (at >= list.size()) throw ScriptError("/" + cmd + ": no file name");
            const fs::path file = dataPath(list[at]);
            if (cmd == "hsave") {
                std::vector<std::string> lines;
                for (const auto& item : t) { lines.push_back(item.first); lines.push_back(item.second); }
                writeLines(file, lines);
            } else {
                const auto lines = readLines(file);
                for (size_t k = 0; k + 1 < lines.size(); k += 2) t[lines[k]] = lines[k + 1];
            }
            return;
        }
        if (at >= list.size()) throw ScriptError("/" + cmd + ": no item");
        const std::string item = list[at++];
        if (cmd == "hadd") {
            if (t.size() >= 1000000 && !t.count(item)) throw ScriptError("/hadd: the table is full");
            t[item] = joinWords(list, at);
        } else if (cmd == "hdel") {
            if (flags.find('w') != std::string::npos) {
                for (auto it = t.begin(); it != t.end();) {
                    if (wildMatch(item, it->first)) it = t.erase(it);
                    else ++it;
                }
            } else t.erase(item);
        } else if (cmd == "hinc" || cmd == "hdec") {
            const double amount = at < list.size() ? toNumber(list[at]) : 1;
            t[item] = numberText(toNumber(t[item]) + (cmd == "hinc" ? amount : -amount));
        }
    }

    void execCommand(const std::string& text, Frame& f, Flow& flow, bool evaluate) {
        std::string line = trim(text);
        while (!line.empty() && line[0] == '/') line.erase(0, 1);
        bool noAlias = false;
        while (!line.empty() && (line[0] == '.' || line[0] == '!')) {
            if (line[0] == '!') noAlias = true;
            line.erase(0, 1);
        }
        if (line.empty()) return;
        const std::string name = firstWord(line);
        const std::string cmd = lowerOf(name);
        const std::string rawArgs = afterFirstWord(line);

        // "%x = value" sets a variable: the local one if there is one.
        if (cmd.size() > 1 && cmd[0] == '%' && firstWord(rawArgs) == "=") {
            const std::string value = arithmetic(evalLine(afterFirstWord(rawArgs), f));
            auto local = f.locals.find(name);
            if (local != f.locals.end()) local->second = value;
            else setGlobal(name, value);
            return;
        }
        // Commands that read their own words.
        if (cmd == "set") { assign(rawArgs, f, false); return; }
        if (cmd == "var") { execVar(rawArgs, f); return; }
        if (cmd == "inc" || cmd == "dec") { incDec(rawArgs, f, cmd == "inc" ? 1 : -1); return; }
        if (cmd == "unset") {
            auto list = tokens(rawArgs);
            size_t at = 0;
            while (at < list.size() && list[at].size() > 1 && list[at][0] == '-') ++at;
            while (at < list.size()) {
                const std::string pattern = varName(list, at, f);
                if (pattern.find_first_of("*?") != std::string::npos) {
                    for (auto it = vars.begin(); it != vars.end();) {
                        if (wildMatch(pattern, it->first)) { varExpiry.erase(it->first); it = vars.erase(it); varsDirty = true; }
                        else ++it;
                    }
                } else if (vars.erase(pattern)) {
                    varExpiry.erase(pattern);
                    varsDirty = true;
                }
            }
            return;
        }
        if (cmd == "halt") { halting = true; return; }
        if (cmd == "haltdef") { haltdef = true; return; }
        if (cmd == "return") { flow.ret = true; flow.value = evaluate ? evalLine(rawArgs, f) : rawArgs; return; }
        if (cmd == "break") { flow.brk = true; return; }
        if (cmd == "continue") { flow.cont = true; return; }
        if (cmd == "goto") { flow.label = lowerOf(evalLine(rawArgs, f)); return; }
        if (cmd.rfind("timer", 0) == 0) { execTimer(cmd, evaluate ? rawArgs : rawArgs, f); return; }
        if (cmd == "sockread") { socketCommand(cmd, words(rawArgs), f); return; }

        const std::string args = evaluate ? evalLine(rawArgs, f) : rawArgs;

        if (!noAlias) {
            if (const Alias* alias = findAlias(cmd, f.script)) {
                callAlias(*alias, words(args), f, false, {});
                return;
            }
            if (owner.externalAlias && owner.externalAlias(cmd, args)) return;
        }
        if (runBuiltin(cmd, name, args, f)) return;
        if (host.command("/" + name + (args.empty() ? "" : " " + args))) return;
        if (!host.connected()) throw ScriptError("/" + name + ": not connected to a server");
        host.raw(upperOf(name) + (args.empty() ? "" : " " + args));
    }

    bool runBuiltin(const std::string& cmd, const std::string& name, const std::string& args, Frame& f) {
        const auto list = words(args);
        auto rest = [&](size_t from) { return joinWords(list, from); };
        auto need = [&](size_t n, const char* usage) {
            if (list.size() < n) throw ScriptError(std::string("/") + name + ": " + usage);
        };
        if (cmd == "echo") { echoCommand(args); return true; }
        if (cmd == "aline" || cmd == "iline" || cmd == "rline" || cmd == "dline" || cmd == "clear") {
            windowTextCommand(cmd, list, args);
            return true;
        }
        if (cmd == "window") { windowCommand(list); return true; }
        if (cmd == "drawrect" || cmd == "drawline" || cmd == "drawdot" || cmd == "drawfill" ||
            cmd == "drawtext" || cmd == "drawcopy" || cmd == "drawreplace" || cmd == "drawsave") {
            drawCommand(cmd, list);
            return true;
        }
        if (cmd == "dialog") { dialogCommand(list, f); return true; }
        if (cmd == "did") { didCommand(list, f); return true; }
        if (cmd == "didtok") { didtokCommand(list, f); return true; }
        if (cmd == "parseline") { parselineCommand(list, f); return true; }
        if (cmd == "sockopen" || cmd == "sockwrite" || cmd == "sockread" || cmd == "sockclose" ||
            cmd == "socklisten" || cmd == "sockaccept" || cmd == "sockudp" || cmd == "sockrename" ||
            cmd == "sockmark" || cmd == "sockpause") {
            socketCommand(cmd, list, f);
            return true;
        }
        if (cmd == "run") {
            if (!perms.run) throw ScriptError("/run is disabled; enable it in Tools > Scripts or run /script allow run");
            std::string err;
            if (!ScriptNative::runProgram(args, utf8(data), err)) throw ScriptError("/run: " + err);
            return true;
        }
        if (cmd == "dll") {
            if (!perms.nativePlugins)
                throw ScriptError("/dll is disabled; enable it in Tools > Scripts or run /script allow dll");
            need(2, "[-u] library proc [data]");
            if (list[0] == "-u") { native.unload(list[1]); return true; }
            DllResult res;
            std::string err;
            if (!native.call(list[0], list[1], rest(2), {}, res, err)) throw ScriptError("/dll: " + err);
            if (res.code == 0) halting = true;
            else if (res.code == 2 && !res.data.empty()) {
                Flow dllFlow;
                execCommand(res.data, f, dllFlow, false);
            }
            return true;
        }
        if (cmd == "noop" || cmd == "beep" || cmd == "flash" || cmd == "splay" || cmd == "titlebar" ||
            cmd == "linesep" || cmd == "debug" || cmd == "flushini" || cmd == "localinfo" || cmd == "identd" ||
            cmd == "editbox" || cmd == "font" || cmd == "background")
            return true;
        if (cmd == "say") {
            const std::string target = replyTarget(f);
            if (target.empty()) throw ScriptError("/say: no room is open");
            host.say(target, args, false);
            return true;
        }
        if (cmd == "msg" || cmd == "privmsg") { need(2, "target message"); host.say(targetOr(list[0], f), rest(1), false); return true; }
        if (cmd == "me") {
            const std::string target = replyTarget(f);
            if (target.empty()) throw ScriptError("/me: no room is open");
            host.say(target, args, true);
            return true;
        }
        if (cmd == "describe" || cmd == "action") { need(2, "target action"); host.say(targetOr(list[0], f), rest(1), true); return true; }
        if (cmd == "amsg") { host.say(host.activeChannel(), args, false); return true; }
        if (cmd == "ame") { host.say(host.activeChannel(), args, true); return true; }
        if (cmd == "notice") { need(2, "target message"); host.notice(targetOr(list[0], f), rest(1)); return true; }
        if (cmd == "ctcp") {
            need(2, "target request");
            host.raw("PRIVMSG " + targetOr(list[0], f) + " :\x01" + upperOf(list[1]) + (list.size() > 2 ? " " + rest(2) : "") + "\x01");
            return true;
        }
        if (cmd == "ctcpreply") {
            need(2, "nick request [text]");
            host.raw("NOTICE " + list[0] + " :\x01" + upperOf(list[1]) + (list.size() > 2 ? " " + rest(2) : "") + "\x01");
            return true;
        }
        if (cmd == "query") {
            need(1, "nick [message]");
            if (list.size() > 1) host.say(list[0], rest(1), false);
            return true;
        }
        if (cmd == "raw" || cmd == "quote") {
            size_t at = 0;
            while (at < list.size() && list[at].size() > 1 && list[at][0] == '-') ++at;
            if (at < list.size()) host.raw(rest(at));
            return true;
        }
        if (cmd == "op" || cmd == "deop" || cmd == "voice" || cmd == "devoice" || cmd == "hop" || cmd == "dehop") {
            if (cmd == "hop" && list.size() <= 1 && (list.empty() || list[0][0] == '#')) {  // /hop is also part-and-rejoin
                const std::string channel = list.empty() ? channelOf(f) : list[0];
                host.raw("PART " + channel);
                host.raw("JOIN " + channel);
                return true;
            }
            const bool take = cmd.rfind("de", 0) == 0;
            const char mode = cmd.find("op") == cmd.size() - 2 && cmd != "hop" && cmd != "dehop" ? 'o' : cmd.find("voice") != std::string::npos ? 'v' : 'h';
            modeCommand(args, f, take ? '-' : '+', mode);
            return true;
        }
        if (cmd == "ban" || cmd == "unban") {
            size_t at = 0;
            bool kick = false;
            while (at < list.size() && list[at][0] == '-') { if (list[at].find('k') != std::string::npos) kick = true; ++at; }
            std::string channel = channelOf(f);
            if (at < list.size() && (list[at][0] == '#' || list[at][0] == '&')) channel = list[at++];
            if (at >= list.size()) throw ScriptError("/ban: [#channel] nick|mask [type]");
            const std::string who = list[at++];
            std::string mask = who;
            if (who.find_first_of("!@*") == std::string::npos) {
                const std::string address = addressOf(who);
                const int type = at < list.size() && isNumber(list[at]) ? int(toInteger(list[at++])) : 2;
                mask = address.empty() ? who + "!*@*" : maskOf(who + "!" + address, type);
            }
            host.raw("MODE " + channel + (cmd == "ban" ? " +b " : " -b ") + mask);
            if (kick && cmd == "ban" && mask != who) host.raw("KICK " + channel + " " + who + (at < list.size() ? " :" + rest(at) : ""));
            return true;
        }
        if (cmd == "kick") {
            std::string channel = channelOf(f);
            size_t at = 0;
            if (at < list.size() && (list[at][0] == '#' || list[at][0] == '&')) channel = list[at++];
            if (at >= list.size()) throw ScriptError("/kick: [#channel] nick [reason]");
            host.raw("KICK " + channel + " " + list[at] + (at + 1 < list.size() ? " :" + rest(at + 1) : ""));
            return true;
        }
        if (cmd == "join" || cmd == "j") {
            size_t at = 0;
            while (at < list.size() && list[at][0] == '-') ++at;
            need(at + 1, "#channel [key]");
            std::string channel = list[at];
            if (channel[0] != '#' && channel[0] != '&' && channel[0] != '!' && channel[0] != '+') channel = "#" + channel;
            host.raw("JOIN " + channel + (at + 1 < list.size() ? " " + list[at + 1] : ""));
            return true;
        }
        if (cmd == "part") {
            std::string channel = channelOf(f);
            size_t at = 0;
            if (at < list.size() && (list[at][0] == '#' || list[at][0] == '&')) channel = list[at++];
            if (channel.empty()) throw ScriptError("/part: no channel");
            host.raw("PART " + channel + (at < list.size() ? " :" + rest(at) : ""));
            return true;
        }
        if (cmd == "topic") {
            std::string channel = channelOf(f);
            size_t at = 0;
            if (at < list.size() && (list[at][0] == '#' || list[at][0] == '&')) channel = list[at++];
            host.raw("TOPIC " + channel + (at < list.size() ? " :" + rest(at) : ""));
            return true;
        }
        if (cmd == "mode") { need(1, "target modes"); host.raw("MODE " + targetOr(list[0], f) + (list.size() > 1 ? " " + rest(1) : "")); return true; }
        if (cmd == "invite") { need(1, "nick [#channel]"); host.raw("INVITE " + list[0] + " " + (list.size() > 1 ? list[1] : channelOf(f))); return true; }
        if (cmd == "away") { host.raw(args.empty() ? "AWAY" : "AWAY :" + args); return true; }
        if (cmd == "quit") { host.raw(args.empty() ? "QUIT" : "QUIT :" + args); return true; }
        if (cmd == "tokenize") {
            need(1, "C text");
            const char separator = char(toInteger(list[0]));
            f.args = splitChar(rest(1), separator);
            return true;
        }
        if (cmd == "signal") {
            size_t at = 0;
            if (at < list.size() && list[at][0] == '-') ++at;
            need(at + 1, "name [parameters]");
            Event e;
            e.type = "SIGNAL";
            e.other = list[at];
            e.text = rest(at + 1);
            fire(e, false);
            if (owner.signalled) owner.signalled(e);
            return true;
        }
        if (cmd == "enable" || cmd == "disable") {
            for (const auto& g : list) {
                if (g.empty() || g[0] == '-') continue;
                groups[lowerOf(g[0] == '#' ? g : "#" + g)] = cmd == "enable";
            }
            return true;
        }
        if (cmd == "load" || cmd == "unload" || cmd == "reload") {
            size_t at = 0;
            while (at < list.size() && list[at][0] == '-') ++at;
            need(at + 1, "-rs file");
            if (owner.scriptFile) owner.scriptFile(cmd, rest(at));
            return true;
        }
        if (cmd == "auser") {
            size_t at = 0;
            bool add = false;
            if (at < list.size() && list[at][0] == '-') { add = list[at].find('a') != std::string::npos; ++at; }
            need(at + 2, "level nick|address");
            std::string mask = list[at + 1];
            if (mask.find_first_of("!@") == std::string::npos) {
                const std::string address = addressOf(mask);
                mask = address.empty() ? mask + "!*@*" : maskOf(mask + "!" + address, 3);
            }
            auto found = std::find_if(users.begin(), users.end(), [&](const User& u) { return sameText(u.mask, mask); });
            if (found == users.end()) { users.push_back({mask, {}}); found = users.end() - 1; }
            if (!add) found->levels.clear();
            for (const auto& level : splitChar(list[at], ',')) found->levels.push_back(level);
            return true;
        }
        if (cmd == "ruser") {
            need(1, "nick|address");
            users.erase(std::remove_if(users.begin(), users.end(), [&](const User& u) {
                return sameText(u.mask, list[0]) || wildMatch(u.mask, list[0] + "!" + addressOf(list[0]));
            }), users.end());
            return true;
        }
        if (cmd == "hmake" || cmd == "hadd" || cmd == "hdel" || cmd == "hfree" || cmd == "hinc" || cmd == "hdec" ||
            cmd == "hsave" || cmd == "hload") {
            hashCommand(cmd, args);
            return true;
        }
        if (cmd == "write" || cmd == "writeini" || cmd == "remini" || cmd == "remove") { fileCommand(cmd, args); return true; }
        if (cmd == "scid" || cmd == "scon") {
            size_t at = 0;
            while (at < list.size() && (list[at][0] == '-' || isNumber(list[at]))) ++at;
            if (at < list.size()) {
                Flow inner;
                execCommand(rest(at), f, inner, false);
            }
            return true;
        }
        if (storageCommand(cmd, args)) return true;
        if (cmd == "notify") { notifyCommand(args); return true; }
        if (cmd == "play") { playCommand(args, f); return true; }
        if (cmd == "filter") { filterCommand(args); return true; }
        if (cmd == "alias") { aliasCommand(args); return true; }
        if (cmd == "ialclear") { ial.clear(); return true; }
        if (cmd == "ialfill") {
            if (list.empty()) throw ScriptError("/ialfill: #room");
            host.raw("WHO " + list.back());
            return true;
        }
        if (cmd == "server") {
            if (!host.command("/server " + args)) throw ScriptError("/server: this client cannot change servers from a script");
            return true;
        }
        static const std::set<std::string> unavailable = {"dde", "comopen", "comclose", "comreg", "exit", "dcc"};
        if (unavailable.count(cmd)) throw ScriptError("/" + name + " is not available in Comic Chat scripts");
        return false;
    }

    // ------------------------------------------------------------ events
    bool levelMatches(const std::string& level, const Event& ev) const {
        const std::string l = trim(level);
        if (l.empty() || l == "*") return true;
        std::vector<std::string> mine;
        if (!ev.nick.empty()) {
            const std::string address = ev.nick + "!" + ev.user + "@" + ev.host;
            for (const auto& u : users)
                if (wildMatch(u.mask, address)) mine.insert(mine.end(), u.levels.begin(), u.levels.end());
        }
        long long highest = 1;
        for (const auto& m : mine) if (isNumber(m)) highest = std::max(highest, toInteger(m));
        for (const auto& want : splitChar(l, ',')) {
            if (want == "*") return true;
            if (isNumber(want)) { if (highest >= toInteger(want)) return true; continue; }
            for (const auto& m : mine) if (sameText(m, want)) return true;
        }
        return false;
    }

    bool targetMatches(const std::string& target, const Event& ev) const {
        const std::string t = trim(target);
        if (t.empty() || t == "*") return true;
        for (const auto& part : splitChar(t, ',')) {
            if (part == "*") return true;
            if (part == "#" && !ev.channel.empty()) return true;
            if (part == "?" && ev.channel.empty()) return true;
            if ((part[0] == '#' || part[0] == '&') && part.size() > 1 && sameText(part, ev.channel)) return true;
        }
        return false;
    }

    bool textMatches(const Handler& h, const std::string& text, Frame& f) {
        if (h.match.empty() || h.match == "*") return true;
        if (h.regex) return regexMatches(h, h.match, text);
        if (h.match.rfind("$(", 0) == 0 || h.match.rfind("$eval(", 0) == 0 || h.match[0] == '%')
            return wildMatch(evalLine(h.match, f), text);
        return wildMatch(h.match, text);
    }

    bool regexMatches(const Handler& h, const std::string& pattern, const std::string& text) {
        {
            if (!h.compiled) {
                auto made = std::make_shared<Handler::Compiled>();
                std::string re = pattern;
                auto flags = std::regex::ECMAScript | std::regex::optimize;
                if (re.size() > 1 && re[0] == '/') {
                    const size_t end = re.rfind('/');
                    if (end > 0) {
                        const std::string options = re.substr(end + 1);
                        re = re.substr(1, end - 1);
                        if (options.find('i') != std::string::npos) flags |= std::regex::icase;
                        made->strip = options.find('S') != std::string::npos;
                    }
                }
                try {
                    made->re = std::regex(re, flags);
                } catch (const std::exception&) {
                    made->bad = true;
                }
                h.compiled = std::move(made);
            }
            const Handler::Compiled& compiled = *h.compiled;
            if (compiled.bad) return false;
            try {
                std::smatch found;
                const std::string stripped = compiled.strip ? stripCodes(text) : std::string();
                const std::string& subject = compiled.strip ? stripped : text;
                if (!std::regex_search(subject, found, compiled.re)) return false;
                auto& matches = regml[""];
                matches.clear();
                for (size_t g = 1; g < found.size(); ++g) matches.push_back(found[g].str());
                return true;
            } catch (const std::exception&) {
                return false;
            }
        }
        return false;
    }

    // The checks that need no frame: the event kind and the raw numeric.
    static bool handlerWants(const Handler& h, const Event& ev) {
        if (h.kind == "ctcp") return ev.type == "CTCP";
        if (h.kind == "raw") return ev.type == "RAW" && (h.extra == "*" || sameText(h.extra, ev.other));
        return h.event == ev.type || (h.event == "MODE" && ev.type == "RAWMODE");
    }

    bool handlerMatches(const Handler& h, const Event& ev, Frame& f, const std::string& me) {
        if (!h.group.empty()) {
            auto g = groups.find(h.group);
            if (g != groups.end() && !g->second) return false;
        }
        if (ev.type == "DIALOG") {
            if (!wildMatch(h.target, ev.target)) return false;
            if (!wildMatch(h.extra, ev.other)) return false;
            if (!h.match.empty() && h.match != "*" && !wildMatch(h.match, ev.channel)) return false;
            return true;
        }
        if (ev.type == "PARSELINE") {
            if (!wildMatch(h.target, ev.other)) return false;
            if (!h.match.empty() && !textMatches(h, ev.text, f)) return false;
            return true;
        }
        if (ev.type == "SOCKOPEN" || ev.type == "SOCKREAD" || ev.type == "SOCKWRITE" ||
            ev.type == "SOCKCLOSE" || ev.type == "SOCKLISTEN" || ev.type == "UDPREAD") {
            return h.match.empty() || wildMatch(h.match, ev.other);
        }
        if (h.notMe && sameText(ev.nick, me)) return false;
        if (h.meOp && (ev.channel.empty() || !memberHas(ev.channel, me, "@&~%"))) return false;
        if (!levelMatches(h.level, ev)) return false;
        static const std::set<std::string> targeted = {"TEXT", "ACTION", "NOTICE", "CTCP", "JOIN", "PART", "KICK", "TOPIC", "SERVERMODE",
                                                       "INVITE", "INPUT", "OP", "DEOP", "VOICE", "DEVOICE", "HELP",
                                                       "DEHELP", "BAN", "UNBAN", "RAWMODE", "MODE"};
        if (targeted.count(ev.type) && !targetMatches(h.target, ev)) return false;
        std::string subject = ev.text;
        if (ev.type == "SIGNAL") subject = ev.other;
        if (!h.match.empty() && !textMatches(h, subject, f)) return false;
        return true;
    }

    // Runs matching handlers: the ^ handlers first, then the others; in each
    // script only the first match of each kind runs, as in mIRC.
    bool fire(const Event& ev, bool resetSteps = true) {
        if (resetSteps) steps = 0;
        trackServer(ev);
        if (!ev.nick.empty() && !ev.user.empty() && !ev.host.empty()) {
            if (ial.size() > 20000) ial.clear();
            ial[ev.nick] = ev.user + "@" + ev.host;
            if (ev.type == "NICK" && !ev.other.empty()) ial[ev.other] = ev.user + "@" + ev.host;
        }
        bool suppressed = false;
        std::string me;
        bool haveMe = false;
        std::vector<std::string> args;
        bool haveArgs = false;
        for (int pass = 0; pass < 2; ++pass) {
            for (size_t s = 0; s < scripts.size(); ++s) {
                const Script& script = scripts[s];
                for (const auto& h : script.handlers) {
                    if (h.caret != (pass == 0) || !handlerWants(h, ev)) continue;
                    if (!haveMe) { me = host.me(); haveMe = true; }
                    if (!haveArgs) { args = words(ev.text); haveArgs = true; }
                    Frame f;
                    f.event = &ev;
                    f.script = script.name;
                    f.line = h.line;
                    f.args = args;
                    bool matched = false;
                    try {
                        matched = handlerMatches(h, ev, f, me);
                    } catch (...) {
                        matched = false;
                    }
                    if (!matched) continue;
                    halting = false;
                    haltdef = false;
                    Flow flow;
                    try {
                        execBody(h.body, f, flow);
                    } catch (const HaltSignal&) {
                    } catch (const std::exception& error) {
                        report(error.what(), f);
                    }
                    // ^ handlers hide what the client would show; a plain handler's halt
                    // stops what the client would do next: send the typed line, or
                    // answer the CTCP.
                    if (pass == 0 && (haltdef || halting)) suppressed = true;
                    if (pass == 1 && halting && (ev.type == "INPUT" || ev.type == "CTCP")) suppressed = true;
                    halting = false;
                    break;  // one handler per script
                }
            }
        }
        haltdef = false;
        return suppressed;
    }

    void run(const std::string& line, bool evaluate) {
        steps = 0;
        halting = false;
        Frame f;
        Flow flow;
        try {
            execCommand(line, f, flow, evaluate);
        } catch (const HaltSignal&) {
        } catch (const std::exception& error) {
            report(error.what(), f);
        }
        halting = false;
    }

    // ------------------------------------------------------ server state
    // What the server's 005 lines said ($isupport, $chantypes, $prefix...).
    std::map<std::string, std::string, CiLess> isupport;
    std::string usermode;  // without the +, such as "iwx"

    void trackServer(const Event& ev) {
        if (ev.type != "RAW") return;
        const auto& p = ev.params;
        const std::string me = host.me();
        if (ev.other == "001") {
            isupport.clear();
            usermode.clear();
            online.clear();
            monitoring = false;
            notifySent = false;
        } else if (ev.other == "005" && p.size() > 2) {
            for (size_t k = 1; k + 1 < p.size(); ++k) {
                const std::string& token = p[k];
                if (token.empty()) continue;
                if (token[0] == '-') { isupport.erase(token.substr(1)); continue; }
                const size_t eq = token.find('=');
                isupport[upperOf(token.substr(0, eq))] = eq == std::string::npos ? std::string() : token.substr(eq + 1);
            }
        } else if (ev.other == "221" && p.size() > 1) {
            usermode = p[1];
            usermode.erase(std::remove(usermode.begin(), usermode.end(), '+'), usermode.end());
        } else if (ev.other == "MODE" && p.size() > 1 && sameText(p[0], me)) {
            char sign = '+';
            for (char m : p[1]) {
                if (m == '+' || m == '-') { sign = m; continue; }
                const size_t at = usermode.find(m);
                if (sign == '+' && at == std::string::npos) usermode += m;
                if (sign == '-' && at != std::string::npos) usermode.erase(at, 1);
            }
        } else if (ev.other == "376" || ev.other == "422") {
            startNotify();
        } else if (ev.other == "303" && p.size() > 1) {
            std::set<std::string, CiLess> now;
            for (const auto& nick : words(p[1])) now.insert(nick);
            for (const auto& nick : notifyList()) {
                const bool was = online.count(nick) != 0, is = now.count(nick) != 0;
                if (is && !was) notifyChanged(nick, {}, {}, true);
                if (!is && was) notifyChanged(nick, {}, {}, false);
            }
        } else if ((ev.other == "730" || ev.other == "731") && p.size() > 1) {
            for (const auto& target : splitChar(p[1], ',')) {
                const size_t bang = target.find('!'), at = target.find('@');
                const std::string nick = target.substr(0, bang == std::string::npos ? at : bang);
                std::string user, hostName;
                if (bang != std::string::npos && at != std::string::npos && at > bang) {
                    user = target.substr(bang + 1, at - bang - 1);
                    hostName = target.substr(at + 1);
                }
                const bool is = ev.other == "730";
                if (is != (online.count(nick) != 0)) notifyChanged(nick, user, hostName, is);
            }
        }
    }

    // --------------------------------------------------------- notify list
    std::vector<std::string> notifyNicks;
    bool notifyLoaded = false;
    std::set<std::string, CiLess> online;
    bool monitoring = false;
    bool notifySent = false;
    long long nextIson = 0;

    std::vector<std::string>& notifyList() {
        if (!notifyLoaded) {
            notifyLoaded = true;
            std::error_code missing;
            const fs::path file = data / "notify.txt";
            if (fs::exists(file, missing))
                for (const auto& line : readLines(file))
                    if (!trim(line).empty()) notifyNicks.push_back(trim(line));
        }
        return notifyNicks;
    }

    void saveNotify() { writeLines(dataPath("notify.txt"), notifyList()); }

    void notifyChanged(const std::string& nick, const std::string& user, const std::string& hostName, bool isOnline) {
        if (isOnline) online.insert(nick);
        else online.erase(nick);
        Event e;
        e.type = isOnline ? "NOTIFY" : "UNOTIFY";
        e.nick = nick;
        e.user = user;
        e.host = hostName;
        fire(e, false);
    }

    // MONITOR where the server has it (UnrealIRCd, Solanum, InspIRCd), ISON every 30 seconds otherwise.
    void startNotify() {
        notifySent = true;
        const auto& list = notifyList();
        if (list.empty() || !host.connected()) return;
        monitoring = isupport.count("MONITOR") != 0;
        if (monitoring) {
            std::string batch;
            for (const auto& nick : list) {
                if (!batch.empty() && batch.size() + nick.size() > 400) { host.raw("MONITOR + " + batch); batch.clear(); }
                batch += (batch.empty() ? "" : ",") + nick;
            }
            if (!batch.empty()) host.raw("MONITOR + " + batch);
        } else {
            nextIson = 0;
        }
    }

    void pollNotify(long long now) {
        if (monitoring || !notifySent || !host.connected() || now < nextIson) return;
        nextIson = now + 30000;
        const auto& list = notifyList();
        if (list.empty()) return;
        std::string batch;
        for (const auto& nick : list) {
            if (!batch.empty() && batch.size() + nick.size() > 400) { host.raw("ISON " + batch); batch.clear(); }
            batch += (batch.empty() ? "" : " ") + nick;
        }
        if (!batch.empty()) host.raw("ISON " + batch);
    }

    void notifyCommand(const std::string& args) {
        auto list = words(args);
        bool remove = false;
        size_t at = 0;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-') {
            if (list[at].find('r') != std::string::npos) remove = true;
            ++at;
        }
        auto& nicks = notifyList();
        if (at >= list.size()) {
            if (nicks.empty()) { host.echo("* Your notify list is empty"); return; }
            for (const auto& nick : nicks) host.echo(std::string("* ") + nick + (online.count(nick) ? " is online" : " is offline"));
            return;
        }
        const std::string nick = list[at];
        auto found = std::find_if(nicks.begin(), nicks.end(), [&](const std::string& n) { return sameText(n, nick); });
        if (remove) {
            if (found == nicks.end()) return;
            nicks.erase(found);
            online.erase(nick);
            if (monitoring && host.connected()) host.raw("MONITOR - " + nick);
        } else {
            if (found != nicks.end()) return;
            nicks.push_back(nick);
            if (monitoring && host.connected()) host.raw("MONITOR + " + nick);
            else nextIson = 0;
        }
        saveNotify();
    }

    // ------------------------------------------------------- file handles
    struct Handle {
        std::fstream stream;
        std::string file;
        bool eof = false;
        bool error = false;
    };
    std::map<std::string, std::unique_ptr<Handle>, CiLess> handles;
    std::map<std::string, std::string, CiLess> bvars;  // &name -> bytes

    Handle& handle(const std::string& name) {
        auto found = handles.find(name);
        if (found == handles.end()) throw ScriptError("no file is open as " + name);
        return *found->second;
    }

    std::string& bvar(const std::string& name) {
        if (name.empty() || name[0] != '&') throw ScriptError(name + " is not a binary variable (&name)");
        return bvars[name];
    }

    static std::string readAll(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    static void writeAll(const fs::path& file, const std::string& bytes) {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), std::streamsize(bytes.size()));
        if (!out) throw ScriptError("could not write " + file.filename().string());
    }

    // /fopen /fwrite /fclose /fseek /fflush, /bset /bunset /bwrite /bread
    // /bcopy /breplace /btrunc, /copy /rename /mkdir /rmdir: all in the data folder.
    bool storageCommand(const std::string& cmd, const std::string& args) {
        auto list = tokens(args);
        size_t at = 0;
        std::string flags;
        auto options = [&] {
            while (at < list.size() && list[at].size() > 1 && list[at][0] == '-' && !isNumber(list[at]))
                flags += lowerOf(list[at++]).substr(1);
        };
        auto has = [&](char c) { return flags.find(c) != std::string::npos; };
        auto word = [&](const char* what) -> std::string {
            if (at >= list.size()) throw ScriptError("/" + cmd + ": " + what);
            return list[at++];
        };
        auto restText = [&] { return joinWords(list, at); };
        options();
        if (cmd == "fopen") {
            const std::string name = word("name file");
            const fs::path file = dataPath(word("name file"));
            if (handles.count(name)) throw ScriptError("/fopen: " + name + " is already open");
            if (handles.size() >= 32) throw ScriptError("/fopen: too many open files");
            std::error_code ignored;
            if (has('n') && fs::exists(file, ignored)) throw ScriptError("/fopen: the file already exists");
            if (has('o') || has('n') || !fs::exists(file, ignored)) {
                if (!has('o') && !has('n')) throw ScriptError("/fopen: no such file (use -n to create it)");
                std::ofstream(file, std::ios::binary | std::ios::trunc);
            }
            auto h = std::make_unique<Handle>();
            h->file = file.filename().string();
            h->stream.open(file, std::ios::in | std::ios::out | std::ios::binary);
            if (!h->stream) throw ScriptError("/fopen: could not open the file");
            handles[name] = std::move(h);
            return true;
        }
        if (cmd == "fclose") {
            const std::string pattern = word("name");
            for (auto it = handles.begin(); it != handles.end();)
                it = wildMatch(pattern, it->first) ? handles.erase(it) : std::next(it);
            return true;
        }
        if (cmd == "fwrite" || cmd == "fflush" || cmd == "fseek") {
            Handle& h = handle(word("name"));
            h.stream.clear();
            if (cmd == "fflush") { h.stream.flush(); return true; }
            if (cmd == "fwrite") {
                // A file stream has one position for reading and writing.
                const std::string value = has('b') ? bvar(word("name &binvar")) : restText() + (has('n') ? "\r\n" : "");
                h.stream.write(value.data(), std::streamsize(value.size()));
                h.error = !h.stream;
                h.stream.flush();
                return true;
            }
            // fseek: a byte position, or -l line, -n next line, -w wildcard line.
            h.eof = false;
            std::string line;
            if (has('l')) {  // the start of line N
                const long long target = toInteger(word("name line"));
                h.stream.seekg(0);
                for (long long k = 1; k < target; ++k)
                    if (!std::getline(h.stream, line)) { h.eof = true; break; }
            } else if (has('n')) {  // the start of the next line
                if (!std::getline(h.stream, line)) h.eof = true;
            } else if (has('w')) {  // the start of the next line that matches
                const std::string pattern = word("name wildcard");
                for (;;) {
                    h.stream.clear();
                    const std::streamoff where = h.stream.tellg();
                    if (!std::getline(h.stream, line)) { h.eof = true; break; }
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (wildMatch(pattern, line)) { h.stream.seekg(where); break; }
                }
            } else {
                h.stream.seekg(std::streamoff(std::max<long long>(0, toInteger(word("name position")))));
            }
            h.stream.clear();
            if (h.eof) h.stream.seekg(0, std::ios::end);
            return true;
        }
        if (cmd == "bset") {
            std::string& v = bvar(word("&binvar N value"));
            long long pos = std::max<long long>(1, toInteger(word("&binvar N value")));
            std::string bytes;
            if (has('t')) bytes = restText();
            else for (size_t k = at; k < list.size(); ++k) bytes.push_back(char(toInteger(list[k]) & 0xff));
            if (has('c')) v.clear();
            const size_t start = size_t(pos - 1);
            if (v.size() < start + bytes.size()) v.resize(start + bytes.size(), '\0');
            v.replace(start, bytes.size(), bytes);
            if (v.size() > 8 * 1024 * 1024) throw ScriptError("/bset: the variable is too big");
            return true;
        }
        if (cmd == "bunset") {
            for (size_t k = at; k < list.size(); ++k) bvars.erase(list[k]);
            return true;
        }
        if (cmd == "bread" || cmd == "bwrite") {
            const fs::path file = dataPath(word("file start length &binvar"));
            const long long start = toInteger(word("file start length &binvar"));
            const long long length = toInteger(word("file start length &binvar"));
            std::error_code ignored;
            std::string contents = fs::exists(file, ignored) ? readAll(file) : std::string();
            if (cmd == "bread") {
                std::string& v = bvar(word("file start length &binvar"));
                const size_t from = size_t(std::max<long long>(0, start));
                v = from < contents.size() ? contents.substr(from, size_t(std::max<long long>(0, length))) : std::string();
                return true;
            }
            std::string bytes = at < list.size() && !list[at].empty() && list[at][0] == '&' ? bvar(list[at]) : restText();
            if (length >= 0 && size_t(length) < bytes.size()) bytes.resize(size_t(length));
            const size_t from = start < 0 ? contents.size() : size_t(start);
            if (contents.size() < from + bytes.size()) contents.resize(from + bytes.size(), '\0');
            contents.replace(from, bytes.size(), bytes);
            if (contents.size() > 64 * 1024 * 1024) throw ScriptError("/bwrite: the file is too big");
            writeAll(file, contents);
            return true;
        }
        if (cmd == "bcopy") {
            std::string& to = bvar(word("&to N &from N M"));
            const long long toPos = std::max<long long>(1, toInteger(word("&to N &from N M")));
            const std::string from = bvar(word("&to N &from N M"));
            const long long fromPos = std::max<long long>(1, toInteger(word("&to N &from N M")));
            long long count = toInteger(word("&to N &from N M"));
            if (fromPos - 1 >= (long long)from.size()) return true;
            if (count < 0 || fromPos - 1 + count > (long long)from.size()) count = (long long)from.size() - (fromPos - 1);
            const std::string piece = from.substr(size_t(fromPos - 1), size_t(count));
            if (to.size() < size_t(toPos - 1) + piece.size()) to.resize(size_t(toPos - 1) + piece.size(), '\0');
            to.replace(size_t(toPos - 1), piece.size(), piece);
            return true;
        }
        if (cmd == "breplace") {
            std::string& v = bvar(word("&binvar old new"));
            while (at + 1 < list.size()) {
                const char from = char(toInteger(list[at]) & 0xff), to = char(toInteger(list[at + 1]) & 0xff);
                std::replace(v.begin(), v.end(), from, to);
                at += 2;
            }
            return true;
        }
        if (cmd == "btrunc") {
            const fs::path file = dataPath(word("file bytes"));
            const long long size = std::max<long long>(0, toInteger(word("file bytes")));
            std::error_code ignored;
            std::string contents = fs::exists(file, ignored) ? readAll(file) : std::string();
            contents.resize(size_t(size), '\0');
            writeAll(file, contents);
            return true;
        }
        if (cmd == "copy" || cmd == "rename") {
            const fs::path from = dataPath(word("from to"));
            fs::path to = dataPath(word("from to"));
            std::error_code error;
            if (fs::is_directory(to, error)) to /= from.filename();
            if (cmd == "rename") fs::rename(from, to, error);
            else if (has('a')) {
                std::ofstream out(to, std::ios::binary | std::ios::app);
                const std::string bytes = readAll(from);
                out.write(bytes.data(), std::streamsize(bytes.size()));
            } else fs::copy_file(from, to, has('o') ? fs::copy_options::overwrite_existing : fs::copy_options::none, error);
            if (error) throw ScriptError("/" + cmd + ": " + error.message());
            return true;
        }
        if (cmd == "mkdir" || cmd == "rmdir") {
            const fs::path dir = dataPath(word("folder"));
            std::error_code error;
            if (cmd == "mkdir") fs::create_directories(dir, error);
            else fs::remove(dir, error);  // only an empty folder, as in mIRC
            if (error) throw ScriptError("/" + cmd + ": " + error.message());
            return true;
        }
        return false;
    }

    // ---------------------------------------------------------- /play
    struct Play {
        std::string target;
        std::vector<std::string> lines;
        size_t next = 0;
        long long delayMs = 1000;
        long long nextMs = 0;
        std::string alias;  // -a: run this alias with each line instead of saying it
        bool commands = false;  // -c: each line is a command
        std::string script;
    };
    std::vector<Play> plays;

    void playCommand(const std::string& args, Frame& f) {
        auto list = tokens(args);
        size_t at = 0;
        std::string flags;
        Play play;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-' && !isNumber(list[at])) {
            flags += lowerOf(list[at++]).substr(1);
            if (flags.back() == 'a' && at < list.size()) play.alias = list[at++];
        }
        play.commands = flags.find('c') != std::string::npos;
        if (at < list.size() && lowerOf(list[at]) == "stop") { plays.clear(); return; }
        // "/play file", "/play file 1500", "/play #room file", "/play #room file 1500".
        if (at + 1 < list.size() && !isNumber(list[at + 1])) play.target = list[at++];
        if (at >= list.size()) throw ScriptError("/play: [target] file [delay]");
        const fs::path file = dataPath(list[at++]);
        if (at < list.size() && isNumber(list[at])) play.delayMs = std::max<long long>(250, toInteger(list[at]));
        if (play.target.empty()) play.target = replyTarget(f);
        play.lines = readLines(file);
        play.script = f.script;
        play.nextMs = nowMs;
        if (plays.size() >= 8) throw ScriptError("/play: too many files are already playing");
        plays.push_back(std::move(play));
    }

    void tickPlays(long long now) {
        for (auto it = plays.begin(); it != plays.end();) {
            if (it->nextMs > now) { ++it; continue; }
            while (it->next < it->lines.size() && trim(it->lines[it->next]).empty()) ++it->next;
            if (it->next >= it->lines.size()) { it = plays.erase(it); continue; }
            const std::string line = it->lines[it->next++];
            it->nextMs = now + it->delayMs;
            if (!it->alias.empty() || it->commands) {
                steps = 0;
                Frame f;
                f.script = it->script;
                Flow flow;
                try {
                    execCommand(it->commands ? line : it->alias + " " + line, f, flow, false);
                } catch (const HaltSignal&) {
                } catch (const std::exception& error) {
                    report(error.what(), f);
                }
                halting = false;
            } else if (!it->target.empty() && host.connected()) {
                host.say(it->target, line, false);
            }
            ++it;
        }
    }

    // ---------------------------------------------------------- /filter
    // /filter [-ffxcnt] infile outfile [matchtext]: lines of a data file that
    // match (or with -x do not) go to another data file.
    void filterCommand(const std::string& args) {
        auto list = tokens(args);
        size_t at = 0;
        std::string flags;
        while (at < list.size() && list[at].size() > 1 && list[at][0] == '-') flags += lowerOf(list[at++]).substr(1);
        if (at + 2 > list.size()) throw ScriptError("/filter: -ff infile outfile [matchtext]");
        const fs::path in = dataPath(list[at++]);
        const fs::path out = dataPath(list[at++]);
        const std::string pattern = at < list.size() ? joinWords(list, at) : "*";
        const bool exclude = flags.find('x') != std::string::npos;
        const bool number = flags.find('n') != std::string::npos;
        std::vector<std::string> kept;
        long long index = 0;
        for (const auto& line : readLines(in)) {
            ++index;
            if (wildMatch(pattern, line) == exclude) continue;
            kept.push_back(number ? std::to_string(index) + " " + line : line);
        }
        if (flags.find('a') != std::string::npos) std::sort(kept.begin(), kept.end());
        writeLines(out, kept);
        lastFilter = (long long)kept.size();
    }
    long long lastFilter = 0;

    // ----------------------------------------------------- runtime /alias
    void aliasCommand(const std::string& args) {
        std::string rest = trim(args);
        bool local = false;
        while (rest.size() > 1 && rest[0] == '-') {
            if (lowerOf(firstWord(rest)) == "-l") local = true;
            rest = afterFirstWord(rest);
        }
        std::string name = lowerOf(firstWord(rest));
        if (!name.empty() && name[0] == '/') name.erase(0, 1);
        const std::string body = afterFirstWord(rest);
        if (name.empty()) throw ScriptError("/alias: name [commands]");
        auto runtime = std::find_if(scripts.begin(), scripts.end(), [](const Script& s) { return s.name == "*aliases*"; });
        if (runtime == scripts.end()) {
            Script s;
            s.name = "*aliases*";
            scripts.push_back(std::move(s));
            runtime = scripts.end() - 1;
        }
        auto& aliases = runtime->aliases;
        aliases.erase(std::remove_if(aliases.begin(), aliases.end(), [&](const Alias& a) { return a.name == name; }), aliases.end());
        if (trim(body).empty()) return;  // /alias name alone removes it
        Alias alias;
        alias.name = name;
        alias.local = local;
        alias.script = runtime->name;
        std::string text = trim(body);
        if (text.size() >= 2 && text.front() == '{' && text.back() == '}') text = trim(text.substr(1, text.size() - 2));
        for (auto& c : text) if (c == '|') c = '\n';
        alias.body = parseBody(text, 0);
        aliases.push_back(std::move(alias));
    }

    // ------------------------------------------------------------ menus
    struct MenuCommand {
        std::string script;
        std::string body;
        std::vector<std::string> args;
        std::shared_ptr<Event> event;
        int line = 0;
    };
    std::map<int, MenuCommand> menuCommands;
    int menuSerial = 0;

    std::vector<MenuItem> buildMenu(const std::string& kind, const std::vector<std::string>& selection, const std::string& channel) {
        menuCommands.clear();
        std::vector<MenuItem> top;
        steps = 0;
        for (const auto& script : scripts) {
            for (const auto& def : script.menus) {
                if (std::none_of(def.kinds.begin(), def.kinds.end(), [&](const std::string& k) { return sameText(k, kind); }))
                    continue;
                auto ev = std::make_shared<Event>();
                ev->type = "MENU";
                ev->channel = channel;
                ev->target = !channel.empty() ? channel : selection.empty() ? std::string() : selection[0];
                if (kind == "nicklist" || kind == "query") ev->nick = selection.empty() ? std::string() : selection[0];
                std::vector<std::vector<MenuItem>*> levels{&top};
                int hiddenBelow = -1;
                for (const auto& line : def.lines) {
                    if (hiddenBelow >= 0 && line.depth > hiddenBelow) continue;
                    hiddenBelow = -1;
                    const size_t depth = std::min<size_t>(size_t(line.depth), levels.size() - 1);
                    levels.resize(depth + 1);
                    auto& into = *levels[depth];
                    if (line.separator) {
                        if (!into.empty() && !into.back().separator) {
                            MenuItem sep;
                            sep.separator = true;
                            into.push_back(sep);
                        }
                        continue;
                    }
                    Frame f;
                    f.event = ev.get();
                    f.script = script.name;
                    f.args = selection;
                    f.line = line.line;
                    std::string label;
                    try {
                        label = trim(evalLine(line.label, f));
                    } catch (...) {
                        label.clear();
                    }
                    halting = false;
                    if (label.empty()) { hiddenBelow = line.depth; continue; }
                    MenuItem item;
                    item.label = label;
                    if (line.command.empty()) {
                        into.push_back(item);
                        levels.push_back(&into.back().children);
                        continue;
                    }
                    item.id = ++menuSerial;
                    menuCommands[item.id] = MenuCommand{script.name, line.command, selection, ev, line.line};
                    into.push_back(item);
                }
            }
        }
        // No separator at either end of a list.
        std::function<void(std::vector<MenuItem>&)> tidy = [&](std::vector<MenuItem>& items) {
            while (!items.empty() && items.back().separator) items.pop_back();
            while (!items.empty() && items.front().separator) items.erase(items.begin());
            for (auto& item : items) tidy(item.children);
        };
        tidy(top);
        return top;
    }

    bool runMenu(int id) {
        auto found = menuCommands.find(id);
        if (found == menuCommands.end()) return false;
        const MenuCommand command = found->second;
        steps = 0;
        halting = false;
        Frame f;
        f.event = command.event.get();
        f.script = command.script;
        f.args = command.args;
        f.line = command.line;
        Flow flow;
        try {
            execBody(parseBody(command.body, command.line), f, flow);
        } catch (const HaltSignal&) {
        } catch (const std::exception& error) {
            report(error.what(), f);
        }
        halting = false;
        return true;
    }

    void tick(long long now) {
        nowMs = now;
        pollNotify(now);
        tickPlays(now);
        for (const auto& se : sockets.poll(now)) {
            const std::string prevSock = activeSockName;
            const int prevErr = lastSockErr;
            activeSockName = se.name;
            lastSockErr = se.err;
            Event ev;
            ev.type = se.type;
            ev.other = se.name;
            ev.text = se.errMsg;
            ev.host = se.peerIp;
            ev.channel = se.peerPort ? std::to_string(se.peerPort) : std::string();
            fire(ev);
            activeSockName = prevSock;
            lastSockErr = prevErr;
        }
        for (auto it = varExpiry.begin(); it != varExpiry.end();) {
            if (it->second <= now) {
                vars.erase(it->first);
                varsDirty = true;
                it = varExpiry.erase(it);
            } else ++it;
        }
        std::vector<std::string> due;
        for (const auto& t : timers)
            if (t.second.nextMs <= now) due.push_back(t.first);
        for (const auto& key : due) {
            auto found = timers.find(key);
            if (found == timers.end()) continue;
            Timer t = found->second;
            if (t.reps == 1) timers.erase(found);
            else {
                if (t.reps > 1) --found->second.reps;
                found->second.nextMs = now + t.delayMs;
            }
            steps = 0;
            halting = false;
            Frame f;
            f.script = t.script;
            Flow flow;
            try {
                execCommand(t.command, f, flow, true);
            } catch (const HaltSignal&) {
            } catch (const std::exception& error) {
                report(error.what(), f);
            }
            halting = false;
        }
        if (varsDirty && now - lastSave > 5000) {
            saveVariables();
            lastSave = now;
        }
    }

    // ------------------------------------------------------------ dialogs / input / parseline / sockets / windows
    const DialogSpec* findDialogTable(const std::string& table) const {
        for (const auto& s : scripts)
            for (const auto& d : s.dialogs)
                if (sameText(d.name, table)) return &d;
        return nullptr;
    }

    std::string findDialogScript(const std::string& table) const {
        for (const auto& s : scripts)
            for (const auto& d : s.dialogs)
                if (sameText(d.name, table)) return s.name;
        return {};
    }

    DialogControl* findControl(OpenDialog& dlg, int id) {
        for (auto& c : dlg.spec.controls) if (c.id == id) return &c;
        return nullptr;
    }

    void fireDialogEvent(const std::string& name, const std::string& event, int id) {
        const std::string prevName = activeDname, prevEv = activeDevent;
        const int prevId = activeDid;
        activeDname = name;
        activeDevent = event;
        activeDid = id;
        Event ev;
        ev.type = "DIALOG";
        ev.target = name;
        ev.other = event;
        ev.channel = std::to_string(id);
        fire(ev, false);
        activeDname = prevName;
        activeDevent = prevEv;
        activeDid = prevId;
    }

    void dialogCommand(const std::vector<std::string>& list, Frame&) {
        if (list.empty()) throw ScriptError("/dialog: missing switches or name");
        std::string flags;
        size_t at = 0;
        if (list[0][0] == '-') flags = lowerOf(list[at++].substr(1));
        if (at >= list.size()) throw ScriptError("/dialog: missing dialog name");
        const std::string name = list[at++];

        if (flags.find('x') != std::string::npos || flags.find('c') != std::string::npos) {
            auto it = openDialogs.find(name);
            if (it != openDialogs.end()) {
                host.closeDialog(it->second.spec.name);
                openDialogs.erase(it);
                fireDialogEvent(name, "close", 0);
            }
            return;
        }
        if (flags.find('t') != std::string::npos) {
            auto it = openDialogs.find(name);
            if (it != openDialogs.end()) it->second.spec.title = joinWords(list, at);
            return;
        }
        if (flags.find('v') != std::string::npos) {
            for (auto& [k, d] : openDialogs) d.active = sameText(k, name);
            return;
        }
        if (flags.find('m') != std::string::npos || flags.empty()) {
            const std::string table = at < list.size() ? list[at] : name;
            const DialogSpec* def = findDialogTable(table);
            if (!def) throw ScriptError("/dialog: unknown table " + table);
            OpenDialog od;
            od.spec = *def;
            od.spec.name = name;
            od.spec.modal = flags.find('d') == std::string::npos && flags.find('m') != std::string::npos;
            od.tableName = table;
            od.scriptName = findDialogScript(table);
            od.active = true;
            for (auto& [k, d] : openDialogs) d.active = false;
            openDialogs[name] = od;
            host.openDialog(od.spec, [this, name](const std::string& ev, int id, const std::string& txt, bool checked, int sel) {
                auto it = openDialogs.find(name);
                if (it == openDialogs.end()) return;
                bool closeAfter = false;
                if (DialogControl* c = findControl(it->second, id)) {
                    if (c->kind == "edit" || c->kind == "combo") c->text = txt;
                    if (c->kind == "check" || c->kind == "radio") c->checked = checked;
                    if (c->kind == "list" || c->kind == "combo") {
                        c->selected = sel;
                        if (sel >= 0 && size_t(sel) < c->items.size() && c->kind == "list") c->text = c->items[size_t(sel)];
                    }
                    if (c->kind == "button" && ev == "sclick" &&
                        (c->style.find("ok") != std::string::npos || c->style.find("cancel") != std::string::npos))
                        closeAfter = true;
                }
                if (ev == "close") {
                    openDialogs.erase(it);
                    fireDialogEvent(name, "close", 0);
                    return;
                }
                fireDialogEvent(name, ev, id);
                if (closeAfter && openDialogs.count(name)) {
                    host.closeDialog(name);
                    openDialogs.erase(name);
                    fireDialogEvent(name, "close", 0);
                }
            });
            fireDialogEvent(name, "init", 0);
        }
    }

    void didCommand(const std::vector<std::string>& list, Frame&) {
        if (list.size() < 2) throw ScriptError("/did: -[flags] name id [text]");
        std::string flags;
        size_t at = 0;
        if (list[0][0] == '-') flags = lowerOf(list[at++].substr(1));
        if (at + 1 >= list.size()) throw ScriptError("/did: missing name or id");
        const std::string name = list[at++];
        const std::string idSpec = list[at++];
        const std::string val = joinWords(list, at);
        auto it = openDialogs.find(name);
        if (it == openDialogs.end()) return;
        for (const auto& idStr : splitChar(idSpec, ',')) {
            const int id = int(toInteger(idStr));
            DialogControl* c = findControl(it->second, id);
            if (!c) continue;
            if (flags == "ra") { c->items.clear(); c->text = val; if (!val.empty()) c->items.push_back(val); }
            else if (flags.find('r') != std::string::npos) { c->items.clear(); c->text.clear(); c->selected = -1; }
            if (flags.find('a') != std::string::npos && flags != "ra") {
                if (c->kind == "list" || c->kind == "combo") c->items.push_back(val);
                else c->text += val;
            }
            if (flags.find('o') != std::string::npos) {
                const auto sp = val.find(' ');
                const int lineIdx = int(toInteger(val.substr(0, sp))) - 1;
                const std::string lineTxt = sp == std::string::npos ? std::string() : val.substr(sp + 1);
                if (lineIdx >= 0 && size_t(lineIdx) < c->items.size()) c->items[size_t(lineIdx)] = lineTxt;
                else if (lineIdx == 0) c->text = lineTxt;
            }
            if (flags.find('i') != std::string::npos) {
                const auto sp = val.find(' ');
                const int lineIdx = std::max(0, int(toInteger(val.substr(0, sp))) - 1);
                const std::string lineTxt = sp == std::string::npos ? std::string() : val.substr(sp + 1);
                const size_t pos = std::min(size_t(lineIdx), c->items.size());
                c->items.insert(c->items.begin() + std::ptrdiff_t(pos), lineTxt);
            }
            if (flags.find('d') != std::string::npos) {
                const int lineIdx = int(toInteger(val)) - 1;
                if (lineIdx >= 0 && size_t(lineIdx) < c->items.size()) c->items.erase(c->items.begin() + lineIdx);
            }
            if (flags.find('c') != std::string::npos) {
                c->checked = true;
                if (!val.empty()) c->selected = int(toInteger(val)) - 1;
            }
            if (flags.find('u') != std::string::npos) { c->checked = false; c->selected = -1; }
            if (flags.find('e') != std::string::npos) c->enabled = true;
            if (flags.find('b') != std::string::npos) c->enabled = false;
            if (flags.find('v') != std::string::npos) c->visible = true;
            if (flags.find('h') != std::string::npos) c->visible = false;
            host.updateDialog(it->second.spec.name, *c);
        }
    }

    void didtokCommand(const std::vector<std::string>& list, Frame&) {
        if (list.size() < 4) throw ScriptError("/didtok: name id C tokens");
        auto it = openDialogs.find(list[0]);
        if (it == openDialogs.end()) return;
        DialogControl* c = findControl(it->second, int(toInteger(list[1])));
        if (!c) return;
        const char sep = char(toInteger(list[2]));
        const std::string toks = joinWords(list, 3);
        for (const auto& tok : splitChar(toks, sep)) c->items.push_back(tok);
        host.updateDialog(it->second.spec.name, *c);
    }

    void parselineCommand(const std::vector<std::string>& list, Frame&) {
        if (list.empty()) return;
        size_t at = 0;
        std::string flags;
        if (list[0][0] == '-') flags = lowerOf(list[at++].substr(1));
        const std::string line = joinWords(list, at);
        if (flags.find('t') != std::string::npos) {
            currentParseLine = line;
            if (flags.find('n') != std::string::npos) parseHalted = true;
        }
        if (flags.find('o') != std::string::npos && !line.empty() && flags.find('t') == std::string::npos) {
            host.raw(line);
        }
    }

    void socketCommand(const std::string& cmd, const std::vector<std::string>& list, Frame& f) {
        if (!perms.sockets && cmd != "sockclose")
            throw ScriptError("script sockets are disabled; enable them in Tools > Scripts or run /script allow sockets");
        size_t at = 0;
        std::string flags;
        if (at < list.size() && !list[at].empty() && list[at][0] == '-') flags = lowerOf(list[at++].substr(1));
        std::string err;
        if (cmd == "sockopen") {
            std::string bindIp;
            if (flags.find('d') != std::string::npos && at < list.size()) bindIp = list[at++];
            if (at + 2 >= list.size()) throw ScriptError("/sockopen: [-e] name host port");
            const std::string name = list[at++], h = list[at++];
            const int port = int(toInteger(list[at++]));
            if (!sockets.openTcp(name, h, port, flags.find('e') != std::string::npos, bindIp, err))
                throw ScriptError("/sockopen: " + err);
            return;
        }
        if (cmd == "socklisten") {
            if (at + 1 >= list.size()) throw ScriptError("/socklisten: name port");
            const std::string name = list[at++];
            const int port = int(toInteger(list[at++]));
            if (!sockets.listenTcp(name, port, {}, err)) throw ScriptError("/socklisten: " + err);
            return;
        }
        if (cmd == "sockaccept") {
            if (at >= list.size()) throw ScriptError("/sockaccept: newname");
            if (!sockets.acceptTcp(activeSockName, list[at], err)) throw ScriptError("/sockaccept: " + err);
            return;
        }
        if (cmd == "sockudp") {
            if (at + 3 >= list.size()) throw ScriptError("/sockudp: name ip port data");
            const std::string name = list[at++], ip = list[at++];
            const int port = int(toInteger(list[at++]));
            std::string data = joinWords(list, at);
            if (!data.empty() && data[0] == '&') data = bvar(data);
            if (!sockets.sendUdp(name, ip, port, data, err)) throw ScriptError("/sockudp: " + err);
            return;
        }
        if (cmd == "sockwrite") {
            if (at >= list.size()) throw ScriptError("/sockwrite: [-n] name data");
            const std::string name = list[at++];
            std::string data = joinWords(list, at);
            if (flags.find('b') != std::string::npos || (!data.empty() && data[0] == '&' && words(data).size() == 1))
                data = bvar(data);
            if (flags.find('n') != std::string::npos) data += "\r\n";
            if (!sockets.write(name, data, err)) throw ScriptError("/sockwrite: " + err);
            return;
        }
        if (cmd == "sockread") {
            if (at >= list.size()) throw ScriptError("/sockread: [-f] %var|&binvar");
            const std::string target = list[at++];
            const bool isBin = !target.empty() && target[0] == '&';
            const bool raw = isBin || flags.find('f') != std::string::npos;
            std::string out;
            lastSockBr = sockets.read(activeSockName, raw, 0, out);
            if (isBin) bvar(target) = out;
            else if (!target.empty() && target[0] == '%') {
                if (f.locals.count(target)) f.locals[target] = out;
                else setGlobal(target, out);
            }
            return;
        }
        if (cmd == "sockclose") {
            if (at >= list.size()) { sockets.closeAll(); return; }
            for (const auto& info : sockets.list(list[at])) sockets.close(info.name);
            return;
        }
        if (cmd == "sockrename") {
            if (at + 1 >= list.size()) throw ScriptError("/sockrename: old new");
            if (!sockets.rename(list[at], list[at + 1], err)) throw ScriptError("/sockrename: " + err);
            return;
        }
        if (cmd == "sockmark") {
            if (at >= list.size()) throw ScriptError("/sockmark: name mark");
            sockets.setMark(list[at], joinWords(list, at + 1));
            return;
        }
        if (cmd == "sockpause") {
            if (at >= list.size()) throw ScriptError("/sockpause: name");
            sockets.setPaused(list[at], flags.find('r') == std::string::npos);
            return;
        }
    }

    void windowCommand(const std::vector<std::string>& list) {
        size_t at = 0;
        std::string flags;
        if (at < list.size() && !list[at].empty() && list[at][0] == '-') flags = lowerOf(list[at++].substr(1));
        if (at >= list.size() || list[at].empty() || list[at][0] != '@') return;
        const std::string wname = list[at++];
        if (flags.find('c') != std::string::npos) { customWindows.erase(wname); return; }
        auto& win = customWindows[wname];
        win.name = wname;
        if (flags.find('p') != std::string::npos) {
            win.picture = true;
            if (at + 3 < list.size()) {
                win.w = std::clamp(int(toInteger(list[at + 2])), 16, 1024);
                win.h = std::clamp(int(toInteger(list[at + 3])), 16, 1024);
            } else {
                win.w = win.w ? win.w : 320;
                win.h = win.h ? win.h : 240;
            }
            win.pixels.assign(size_t(win.w) * size_t(win.h), 0xffffffffu);
        }
    }

    void windowTextCommand(const std::string& cmd, const std::vector<std::string>& list, const std::string&) {
        size_t at = 0;
        while (at < list.size() && !list[at].empty() && (list[at][0] == '-' || isNumber(list[at]))) ++at;
        if (at < list.size() && !list[at].empty() && list[at][0] == '@') {
            const std::string wname = list[at++];
            auto& win = customWindows[wname];
            win.name = wname;
            const std::string txt = joinWords(list, at);
            if (cmd == "clear") { win.lines.clear(); return; }
            if (cmd == "dline") {
                const int idx = int(toInteger(txt)) - 1;
                if (idx >= 0 && size_t(idx) < win.lines.size()) win.lines.erase(win.lines.begin() + idx);
                return;
            }
            if (cmd == "aline") { win.lines.push_back(txt); return; }
            if (cmd == "iline" || cmd == "rline") {
                const auto sp = txt.find(' ');
                const int idx = std::max(0, int(toInteger(txt.substr(0, sp))) - 1);
                const std::string val = sp == std::string::npos ? std::string() : txt.substr(sp + 1);
                if (cmd == "iline") win.lines.insert(win.lines.begin() + std::ptrdiff_t(std::min(size_t(idx), win.lines.size())), val);
                else if (size_t(idx) < win.lines.size()) win.lines[size_t(idx)] = val;
                return;
            }
            return;
        }
        if (cmd != "clear") host.echo(joinWords(list, at));
    }

    static std::uint32_t mircPaletteColor(int idx) {
        static const std::uint32_t pal[16] = {
            0xffffffff, 0xff000000, 0xff00007f, 0xff009300, 0xffff0000, 0xff7f0000, 0xff9c009c, 0xfffc7f00,
            0xffffff00, 0xff00fc00, 0xff009393, 0xff00ffff, 0xff0000fc, 0xffff00ff, 0xff7f7f7f, 0xffd2d2d2};
        return pal[((idx % 16) + 16) % 16];
    }

    void saveBmp(const CustomWindow& win, const fs::path& file) {
        const std::uint32_t w = std::uint32_t(win.w), h = std::uint32_t(win.h);
        const std::uint32_t stride = ((w * 3 + 3) / 4) * 4;
        const std::uint32_t dataSize = stride * h;
        const std::uint32_t fileSize = 54 + dataSize;
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        auto le16 = [&](std::uint16_t v) { char b[2] = {char(v & 255), char((v >> 8) & 255)}; out.write(b, 2); };
        auto le32 = [&](std::uint32_t v) { char b[4] = {char(v & 255), char((v >> 8) & 255), char((v >> 16) & 255), char((v >> 24) & 255)}; out.write(b, 4); };
        out.write("BM", 2);
        le32(fileSize); le16(0); le16(0); le32(54);
        le32(40); le32(w); le32(h); le16(1); le16(24); le32(0); le32(dataSize); le32(2835); le32(2835); le32(0); le32(0);
        std::vector<char> row(stride, 0);
        for (int y = int(h) - 1; y >= 0; --y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint32_t c = win.pixels[size_t(y) * w + x];
                row[x * 3 + 0] = char(c & 255);
                row[x * 3 + 1] = char((c >> 8) & 255);
                row[x * 3 + 2] = char((c >> 16) & 255);
            }
            out.write(row.data(), std::streamsize(stride));
        }
    }

    void drawCommand(const std::string& cmd, const std::vector<std::string>& list) {
        size_t at = 0;
        std::string flags;
        if (at < list.size() && !list[at].empty() && list[at][0] == '-') flags = lowerOf(list[at++].substr(1));
        if (at >= list.size() || list[at].empty() || list[at][0] != '@') return;
        auto it = customWindows.find(list[at++]);
        if (it == customWindows.end() || !it->second.picture || it->second.pixels.empty()) return;
        CustomWindow& win = it->second;
        auto setPx = [&](int x, int y, std::uint32_t col) {
            if (x >= 0 && y >= 0 && x < win.w && y < win.h) win.pixels[size_t(y) * size_t(win.w) + size_t(x)] = col;
        };
        if (cmd == "drawsave") {
            if (at < list.size()) saveBmp(win, dataPath(list[at]));
            return;
        }
        if (cmd == "drawrect" && at + 5 < list.size()) {
            const std::uint32_t col = mircPaletteColor(int(toInteger(list[at++])));
            const int pen = std::max(1, int(toInteger(list[at++])));
            const int rx = int(toInteger(list[at++])), ry = int(toInteger(list[at++]));
            const int rw = int(toInteger(list[at++])), rh = int(toInteger(list[at++]));
            const bool fill = flags.find('f') != std::string::npos;
            for (int y = ry; y < ry + rh; ++y)
                for (int x = rx; x < rx + rw; ++x)
                    if (fill || x < rx + pen || x >= rx + rw - pen || y < ry + pen || y >= ry + rh - pen) setPx(x, y, col);
        } else if (cmd == "drawdot" && at + 3 < list.size()) {
            const std::uint32_t col = mircPaletteColor(int(toInteger(list[at++])));
            const int r = std::max(1, int(toInteger(list[at++])) / 2);
            const int cx = int(toInteger(list[at++])), cy = int(toInteger(list[at++]));
            for (int y = cy - r; y <= cy + r; ++y)
                for (int x = cx - r; x <= cx + r; ++x)
                    if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) setPx(x, y, col);
        } else if (cmd == "drawline" && at + 5 < list.size()) {
            const std::uint32_t col = mircPaletteColor(int(toInteger(list[at++])));
            (void)toInteger(list[at++]);
            int x0 = int(toInteger(list[at++])), y0 = int(toInteger(list[at++]));
            const int x1 = int(toInteger(list[at++])), y1 = int(toInteger(list[at++]));
            const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
            const int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
            int err = dx + dy;
            for (;;) {
                setPx(x0, y0, col);
                if (x0 == x1 && y0 == y1) break;
                const int e2 = 2 * err;
                if (e2 >= dy) { err += dy; x0 += sx; }
                if (e2 <= dx) { err += dx; y0 += sy; }
            }
        } else if (cmd == "drawfill" && at + 3 < list.size()) {
            const std::uint32_t fill = mircPaletteColor(int(toInteger(list[at++])));
            const int sx = int(toInteger(list[at++])), sy = int(toInteger(list[at++]));
            if (sx >= 0 && sy >= 0 && sx < win.w && sy < win.h) std::fill(win.pixels.begin(), win.pixels.end(), fill);
        } else if (cmd == "drawreplace" && at + 1 < list.size()) {
            const std::uint32_t oldC = mircPaletteColor(int(toInteger(list[at++])));
            const std::uint32_t newC = mircPaletteColor(int(toInteger(list[at++])));
            for (auto& px : win.pixels) if (px == oldC) px = newC;
        }
    }
};

// -------------------------------------------------------------------- identifiers

bool MircEngine::Impl::builtin(const std::string& name, Call& c, std::string& out) {
    Frame& f = c.f;
    const Event* ev = f.event;
    const size_t n = c.count();
    auto text = [&](const std::string& v) { out = v; return true; };
    auto boolText = [&](bool v) { out = v ? "$true" : "$false"; return true; };
    auto evArg = [&](const std::string Event::* field) { out = ev ? ev->*field : std::string(); return true; };

    // A few identifiers share code with one under another letter.
    static const std::map<std::string, char> sharing = {
        {"activecid", 'c'}, {"isfile", 'e'}, {"site", 'h'}, {"user", 'i'}, {"wildtok", 'm'}, {"scriptdir", 'm'}};
    const auto shared = sharing.find(name);
    switch (shared != sharing.end() ? shared->second : name[0]) {
    case 'a':
        if (name == "active") return text(host.activeChannel().empty() ? "Status Window" : host.activeChannel());
        if (name == "abs") return text(numberText(std::fabs(c.num(0))));
        if (name == "asc") return text(std::to_string(firstCodePoint(c.arg(0))));
        if (name == "address") {
            if (n == 0) return text(ev && !ev->user.empty() ? ev->user + "@" + ev->host : std::string());
            const std::string address = addressOf(c.arg(0));
            if (address.empty()) return text("");
            return text(n > 1 ? maskOf(c.arg(0) + "!" + address, int(c.integer(1))) : address);
        }
        if (name == "addtok") {
            auto list = splitChar(c.arg(0), char(c.integer(2)));
            const std::string& token = c.arg(1);
            if (std::none_of(list.begin(), list.end(), [&](const std::string& x) { return sameText(x, token); })) list.push_back(token);
            return text(joinChar(list, char(c.integer(2))));
        }
        if (name == "asctime") {
            const std::time_t when = n > 0 && isNumber(c.arg(0)) ? std::time_t(c.integer(0)) : std::time(nullptr);
            const std::string format = n > 1 ? c.arg(1) : n == 1 && !isNumber(c.arg(0)) ? c.arg(0) : "ddd mmm dd HH:nn:ss yyyy";
            return text(formatTime(when, format));
        }
        if (name == "away") return text("$false");
        if (name == "awaymsg") return text("");
        break;
    case 'b':
        if (name == "base") {
            const long long from = std::max<long long>(2, std::min<long long>(36, c.integer(1)));
            const long long to = std::max<long long>(2, std::min<long long>(36, c.integer(2)));
            unsigned long long value = std::strtoull(c.arg(0).c_str(), nullptr, int(from));
            std::string digits;
            do { digits.insert(digits.begin(), "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[value % to]); value /= to; } while (value);
            const long long pad = n > 3 ? c.integer(3) : 0;
            while ((long long)digits.size() < pad) digits.insert(digits.begin(), '0');
            return text(digits);
        }
        if (name == "banmask") return evArg(&Event::other);
        break;
    case 'c':
        if (name == "chan") {
            if (n == 0) return text(channelOf(f));
            const std::string active = host.activeChannel();
            const std::string& which = c.arg(0);
            std::string channel;
            if (isNumber(which)) {
                if (c.integer(0) == 0) return text(active.empty() ? "0" : "1");
                if (c.integer(0) == 1) channel = active;
            } else if (sameText(which, active)) channel = active;
            else if (!which.empty() && std::string("#&!+").find(which[0]) != std::string::npos) channel = which;
            if (channel.empty()) return text("");
            if (c.prop == "topic") return text(host.topic(channel));
            return text(channel);
        }
        if (name == "calc") return text(numberText(calculate(c.arg(0))));
        if (name == "ceil") return text(numberText(std::ceil(c.num(0))));
        if (name == "chr") return text(utf8Of((unsigned long)std::max<long long>(0, c.integer(0))));
        if (name == "cr") return text("\r");
        if (name == "crlf") return text("\r\n");
        if (name == "ctime") return text(std::to_string((long long)std::time(nullptr)));
        if (name == "cid" || name == "activecid") return text("1");
        if (name == "count") {
            long long total = 0;
            for (size_t k = 1; k < n; ++k) {
                const std::string& part = c.arg(k);
                if (part.empty()) continue;
                for (size_t at = findCi(c.arg(0), part); at != std::string::npos; at = findCi(c.arg(0), part, at + part.size())) ++total;
            }
            return text(std::to_string(total));
        }
        if (name == "comchan") {
            const std::string active = host.activeChannel();
            if (!isMember(active, c.arg(0))) return text(c.integer(1) == 0 ? "0" : "");
            return text(c.integer(1) == 0 ? "1" : c.integer(1) == 1 ? active : "");
        }
        if (name == "cos") return text(numberText(std::cos(c.num(0))));
        break;
    case 'd':
        if (name == "date") {
            if (n == 0) return text(formatTime(std::time(nullptr), "dd/mm/yyyy"));
            if (isNumber(c.arg(0))) return text(formatTime(std::time_t(c.integer(0)), n > 1 ? c.arg(1) : "dd/mm/yyyy"));
            return text(formatTime(std::time(nullptr), c.arg(0)));
        }
        if (name == "day") return text(formatTime(std::time(nullptr), "dddd"));
        if (name == "duration") return text(durationText(c.integer(0), n > 1 ? int(c.integer(1)) : 1));
        if (name == "deltok") {
            const char sep = char(c.integer(2));
            auto list = splitChar(c.arg(0), sep);
            const std::string& range = c.arg(1);
            const long long count = (long long)list.size();
            const size_t dash = range.find('-', 1);
            long long from = tokenIndex(toInteger(range.substr(0, dash)), count);
            long long to = dash == std::string::npos ? from : range.substr(dash + 1).empty() ? count : tokenIndex(toInteger(range.substr(dash + 1)), count);
            if (from >= 1 && from <= count) {
                to = std::min(to, count);
                if (to >= from) list.erase(list.begin() + long(from - 1), list.begin() + long(to));
            }
            return text(joinChar(list, sep));
        }
        if (name == "decode") return text(c.arg(1).find('m') != std::string::npos || n < 2 ? base64Decode(c.arg(0)) : c.arg(0));
        break;
    case 'e':
        if (name == "eval") return text(evalN(c));
        if (name == "event") return text(ev ? lowerOf(ev->type) : std::string());
        if (name == "encode") return text(c.arg(1).find('m') != std::string::npos || n < 2 ? base64Encode(c.arg(0)) : c.arg(0));
        if (name == "exists" || name == "isfile") {
            try {
                std::error_code ignored;
                return boolText(fs::exists(dataPath(c.arg(0)), ignored));
            } catch (const ScriptError&) {
                return boolText(false);
            }
        }
        break;
    case 'f':
        if (name == "false") return text("$false");
        if (name == "fulladdress") return text(ev && !ev->user.empty() ? ev->nick + "!" + ev->user + "@" + ev->host : std::string());
        if (name == "fulldate") return text(formatTime(std::time(nullptr), "ddd mmm dd HH:nn:ss yyyy"));
        if (name == "floor") return text(numberText(std::floor(c.num(0))));
        if (name == "findtok" || name == "findtokcs") {
            const auto list = splitChar(c.arg(0), char(c.integer(3)));
            const long long want = c.integer(2);
            long long seen = 0;
            for (size_t k = 0; k < list.size(); ++k) {
                if (name == "findtok" ? sameText(list[k], c.arg(1)) : list[k] == c.arg(1)) {
                    ++seen;
                    if (want != 0 && seen == want) return text(std::to_string(k + 1));
                }
            }
            return text(want == 0 ? std::to_string(seen) : std::string());
        }
        break;
    case 'g':
        if (name == "gettok") {
            const auto list = splitChar(c.arg(0), char(c.integer(2)));
            const std::string& range = c.arg(1);
            const long long count = (long long)list.size();
            const size_t dash = range.find('-', 1);
            if (dash == std::string::npos) {
                const long long at = toInteger(range);
                if (at == 0) return text(std::to_string(count));
                const long long index = tokenIndex(at, count);
                return text(index >= 1 && index <= count ? list[size_t(index - 1)] : std::string());
            }
            long long from = tokenIndex(toInteger(range.substr(0, dash)), count);
            long long to = range.substr(dash + 1).empty() ? count : tokenIndex(toInteger(range.substr(dash + 1)), count);
            from = std::max<long long>(1, from);
            to = std::min(to, count);
            std::vector<std::string> part;
            for (long long k = from; k <= to; ++k) part.push_back(list[size_t(k - 1)]);
            return text(joinChar(part, char(c.integer(2))));
        }
        if (name == "group") {
            auto g = groups.find(lowerOf(c.arg(0)));
            return text(g == groups.end() ? std::string() : g->second ? "on" : "off");
        }
        break;
    case 'h':
        if (name == "hget") {
            auto table = tables.find(c.arg(0));
            if (n == 1) return text(table == tables.end() ? std::string() : table->first);
            if (table == tables.end()) return text("");
            const std::string& key = c.arg(1);
            if (c.prop == "item" || c.prop == "data") {
                const long long index = toInteger(key);
                if (index == 0) return text(std::to_string(table->second.size()));
                if (index < 1 || index > (long long)table->second.size()) return text("");
                auto it = table->second.begin();
                std::advance(it, long(index - 1));
                return text(c.prop == "item" ? it->first : it->second);
            }
            auto item = table->second.find(key);
            return text(item == table->second.end() ? std::string() : item->second);
        }
        if (name == "hfind") {
            auto table = tables.find(c.arg(0));
            if (table == tables.end()) return text("");
            const long long want = c.integer(2);
            const bool byData = n > 3 && c.arg(3).find('d') != std::string::npos;
            long long seen = 0;
            for (const auto& item : table->second) {
                if (wildMatch(c.arg(1), byData ? item.second : item.first)) {
                    ++seen;
                    if (want != 0 && seen == want) return text(item.first);
                }
            }
            return text(want == 0 ? std::to_string(seen) : std::string());
        }
        if (name == "host" || name == "site") return evArg(&Event::host);
        if (name == "hnick") return evArg(&Event::other);
        break;
    case 'i':
        if (name == "iif") {
            const bool yes = n > 0 && condition(c.raw[0], f);
            return text(yes ? c.arg(1) : c.arg(2));
        }
        if (name == "int") return text(numberText(std::trunc(c.num(0))));
        if (name == "isid") return boolText(f.isid);
        if (name == "istok" || name == "istokcs") {
            const auto list = splitChar(c.arg(0), char(c.integer(2)));
            for (const auto& x : list) if (name == "istok" ? sameText(x, c.arg(1)) : x == c.arg(1)) return boolText(true);
            return boolText(false);
        }
        if (name == "instok") {
            const char sep = char(c.integer(3));
            auto list = splitChar(c.arg(0), sep);
            long long at = c.integer(2);
            if (at < 1) at = 1;
            if (at > (long long)list.size()) list.push_back(c.arg(1));
            else list.insert(list.begin() + long(at - 1), c.arg(1));
            return text(joinChar(list, sep));
        }
        if (name == "ial") return text(n > 0 ? (addressOf(c.arg(0)).empty() ? "" : c.arg(0) + "!" + addressOf(c.arg(0))) : "");
        if (name == "idle") return text("0");
        if (name == "ident" || name == "user") return evArg(&Event::user);
        break;
    case 'k':
        if (name == "knick") return evArg(&Event::other);
        break;
    case 'l':
        if (name == "len") return text(std::to_string(c.arg(0).size()));
        if (name == "lower") return text(lowerOf(c.arg(0)));
        if (name == "left") {
            const std::string& s = c.arg(0);
            long long count = c.integer(1);
            if (count < 0) count = std::max<long long>(0, (long long)s.size() + count);
            count = std::min<long long>(count, (long long)s.size());
            return text(s.substr(0, size_t(count)));
        }
        if (name == "lf") return text("\n");
        if (name == "log") return text(numberText(c.num(0) > 0 ? std::log(c.num(0)) : 0));
        if (name == "lines") {
            try { return text(std::to_string(readLines(dataPath(c.arg(0))).size())); }
            catch (const ScriptError&) { return text("0"); }
        }
        if (name == "level") {
            for (const auto& u : users) if (wildMatch(u.mask, c.arg(0))) return text(joinChar(u.levels, ','));
            return text("1");
        }
        break;
    case 'm':
        if (name == "me") return text(host.me());
        if (name == "mid") {
            const std::string& s = c.arg(0);
            long long start = c.integer(1);
            if (start < 0) start = (long long)s.size() + start + 1;
            if (start < 1) start = 1;
            if (start > (long long)s.size()) return text("");
            long long length = n > 2 ? c.integer(2) : (long long)s.size();
            if (length < 0) length = std::max<long long>(0, (long long)s.size() - (start - 1) + length);
            return text(s.substr(size_t(start - 1), size_t(length)));
        }
        if (name == "mask") return text(maskOf(c.arg(0), int(c.integer(1))));
        if (name == "matchtok" || name == "wildtok") {
            const auto list = splitChar(c.arg(0), char(c.integer(3)));
            const long long want = c.integer(2);
            long long seen = 0;
            for (const auto& x : list) {
                const bool hit = name == "matchtok" ? findCi(x, c.arg(1)) != std::string::npos : wildMatch(c.arg(1), x);
                if (!hit) continue;
                ++seen;
                if (want != 0 && seen == want) return text(x);
            }
            return text(want == 0 ? std::to_string(seen) : std::string());
        }
        if (name == "mircdir" || name == "scriptdir" || name == "mircexe") return text(utf8(data) + "/");
        break;
    case 'n':
        if (name == "nick") {
            if (n == 0) return text(ev ? ev->nick : std::string());
            const auto members = host.members(c.arg(0));
            const std::string& which = c.arg(1);
            if (isNumber(which)) {
                const long long index = c.integer(1);
                if (index == 0) return text(std::to_string(members.size()));
                if (index < 1 || index > (long long)members.size()) return text("");
                const auto& m = members[size_t(index - 1)];
                return text(c.prop == "pnick" ? (m.prefixes.empty() ? "" : m.prefixes.substr(0, 1)) + m.nick : m.nick);
            }
            for (size_t k = 0; k < members.size(); ++k)
                if (sameText(members[k].nick, which)) return text(std::to_string(k + 1));
            return text("");
        }
        if (name == "network") return text(host.network());
        if (name == "newnick") return evArg(&Event::other);
        if (name == "null") return text("");
        if (name == "numeric") return text(ev && ev->type == "RAW" && isNumber(ev->other) ? ev->other : std::string());
        if (name == "numtok") return text(std::to_string(splitChar(c.arg(0), char(c.integer(1))).size()));
        if (name == "nopath") {
            const std::string& path = c.arg(0);
            const size_t slash = path.find_last_of("/\\");
            return text(slash == std::string::npos ? path : path.substr(slash + 1));
        }
        break;
    case 'o':
        if (name == "os") {
#ifdef _WIN32
            return text("Windows");
#elif defined(__APPLE__)
            return text("macOS");
#elif defined(__FreeBSD__)
            return text("FreeBSD");
#else
            return text("Linux");
#endif
        }
        if (name == "opnick") return evArg(&Event::other);
        if (name == "ord") {
            const long long v = c.integer(0);
            const long long t = v % 100, u = v % 10;
            return text(std::to_string(v) + ((t >= 11 && t <= 13) ? "th" : u == 1 ? "st" : u == 2 ? "nd" : u == 3 ? "rd" : "th"));
        }
        break;
    case 'p':
        if (name == "pos" || name == "poscs") {
            const std::string& s = c.arg(0);
            const std::string& part = c.arg(1);
            const long long want = n > 2 ? c.integer(2) : 1;
            long long seen = 0;
            if (part.empty()) return text("");
            for (size_t at = name == "pos" ? findCi(s, part) : s.find(part); at != std::string::npos;
                 at = name == "pos" ? findCi(s, part, at + 1) : s.find(part, at + 1)) {
                ++seen;
                if (want != 0 && seen == want) return text(std::to_string(at + 1));
            }
            return text(want == 0 ? std::to_string(seen) : std::string());
        }
        if (name == "puttok") {
            const char sep = char(c.integer(3));
            auto list = splitChar(c.arg(0), sep);
            const long long index = tokenIndex(c.integer(2), (long long)list.size());
            if (index >= 1 && index <= (long long)list.size()) list[size_t(index - 1)] = c.arg(1);
            return text(joinChar(list, sep));
        }
        if (name == "prop") return text(getVariable("%__prop", f));
        if (name == "parms") return text(argsRange(f, 1, -1));
        if (name == "pi") return text("3.14159265358979323846");
        if (name == "port") return text("");
        break;
    case 'r':
        if (name == "right") {
            const std::string& s = c.arg(0);
            long long count = c.integer(1);
            if (count < 0) count = std::max<long long>(0, (long long)s.size() + count);
            count = std::min<long long>(count, (long long)s.size());
            return text(s.substr(s.size() - size_t(count)));
        }
        if (name == "rand") {
            const std::string &a = c.arg(0), &b = c.arg(1);
            if (a.size() == 1 && b.size() == 1 && !isDigit(a[0]) && !isDigit(b[0])) {
                const char lo = std::min(a[0], b[0]), hi = std::max(a[0], b[0]);
                return text(std::string(1, char(std::uniform_int_distribution<int>(lo, hi)(random))));
            }
            long long lo = c.integer(0), hi = c.integer(1);
            if (lo > hi) std::swap(lo, hi);
            return text(std::to_string(std::uniform_int_distribution<long long>(lo, hi)(random)));
        }
        if (name == "round") {
            const double v = c.num(0);
            const long long places = std::max<long long>(0, std::min<long long>(12, c.integer(1)));
            const double scale = std::pow(10.0, double(places));
            const double rounded = std::round(v * scale) / scale;
            if (places == 0) return text(numberText(rounded));
            char buffer[64];
            std::snprintf(buffer, sizeof buffer, "%.*f", int(places), rounded);
            std::string s = buffer;
            while (s.find('.') != std::string::npos && (s.back() == '0' || s.back() == '.')) {
                const bool dot = s.back() == '.';
                s.pop_back();
                if (dot) break;
            }
            return text(s);
        }
        if (name == "replace" || name == "replacecs") {
            std::string s = c.arg(0);
            for (size_t k = 1; k + 1 < n; k += 2) s = replaceAll(s, c.arg(k), c.arg(k + 1), name == "replacecs");
            return text(s);
        }
        if (name == "remove" || name == "removecs") {
            std::string s = c.arg(0);
            for (size_t k = 1; k < n; ++k) s = replaceAll(s, c.arg(k), "", name == "removecs");
            return text(s);
        }
        if (name == "rawmsg") return evArg(&Event::raw);
        if (name == "readini") {
            size_t at = 0;
            const std::string& file = c.arg(at++);
            if (n == 4) ++at;  // the n flag
            try {
                const Ini ini = readIni(dataPath(file));
                for (const auto& section : ini) {
                    if (!sameText(section.first, c.arg(at))) continue;
                    for (const auto& item : section.second) if (sameText(item.first, c.arg(at + 1))) return text(item.second);
                }
            } catch (const ScriptError&) {
            }
            return text("");
        }
        if (name == "read") {
            std::vector<std::string> lines;
            try { lines = readLines(dataPath(c.arg(0))); }
            catch (const ScriptError&) { return text(""); }
            std::string flags;
            size_t at = 1;
            if (n > 1 && !isNumber(c.arg(1))) flags = lowerOf(c.arg(at++));
            const bool wild = flags.find('w') != std::string::npos, start = flags.find('s') != std::string::npos;
            const bool regex = flags.find('r') != std::string::npos;
            if (lines.empty()) return text("");
            if ((wild || start || regex) && at < n) {
                const std::string& what = c.arg(at);
                for (const auto& line : lines) {
                    if (wild && wildMatch(what, line)) return text(line);
                    if (start && sameText(firstWord(line), what)) return text(afterFirstWord(line));
                    if (regex) {
                        try { if (std::regex_search(line, std::regex(what))) return text(line); } catch (...) { return text(""); }
                    }
                }
                return text("");
            }
            if (at < n) {
                const long long index = c.integer(at);
                if (index == 0) return text(std::to_string(lines.size()));
                return text(index >= 1 && index <= (long long)lines.size() ? lines[size_t(index - 1)] : std::string());
            }
            return text(lines[std::uniform_int_distribution<size_t>(0, lines.size() - 1)(random)]);
        }
        if (name == "regex" || name == "regsub" || name == "regml") {
            size_t at = 0;
            std::string key = "";
            const size_t plain = name == "regex" ? 2 : name == "regsub" ? 4 : 1;
            if (n > plain) key = c.arg(at++);
            if (name == "regml") {
                const auto& matches = regml[key];
                const long long index = c.integer(at);
                if (index == 0) return text(std::to_string(matches.size()));
                return text(index >= 1 && index <= (long long)matches.size() ? matches[size_t(index - 1)] : std::string());
            }
            std::string subject = c.arg(at++);
            if (subject.size() > 8192) subject.resize(8192);
            std::string re = c.arg(at++);
            auto flags = std::regex::ECMAScript;
            bool global = false;
            if (re.size() > 1 && re[0] == '/') {
                const size_t end = re.rfind('/');
                if (end > 0) {
                    const std::string options = re.substr(end + 1);
                    re = re.substr(1, end - 1);
                    if (options.find('i') != std::string::npos) flags |= std::regex::icase;
                    if (options.find('g') != std::string::npos) global = true;
                    if (options.find('S') != std::string::npos) subject = stripCodes(subject);
                }
            }
            try {
                const std::regex pattern(re, flags);
                auto& matches = regml[key];
                matches.clear();
                long long count = 0;
                for (auto it = std::sregex_iterator(subject.begin(), subject.end(), pattern); it != std::sregex_iterator(); ++it) {
                    ++count;
                    for (size_t g = 1; g < it->size(); ++g) matches.push_back((*it)[g].str());
                    if (!global) break;
                }
                if (name == "regex") return text(std::to_string(count));
                // $regsub: \1 in the replacement is the first group.
                std::string replacement;
                const std::string& with = c.arg(at++);
                for (size_t k = 0; k < with.size(); ++k) {
                    if (with[k] == '\\' && k + 1 < with.size() && isDigit(with[k + 1])) { replacement += '$'; replacement += with[++k]; }
                    else if (with[k] == '$') replacement += "$$";
                    else replacement += with[k];
                }
                const std::string result = std::regex_replace(subject, pattern, replacement,
                                                              global ? std::regex_constants::format_default : std::regex_constants::format_first_only);
                const std::string variable = at < c.raw.size() ? trim(c.raw[at]) : std::string();
                if (variable.size() > 1 && variable[0] == '%') {
                    auto local = f.locals.find(variable);
                    if (local != f.locals.end()) local->second = result;
                    else setGlobal(variable, result);
                }
                return text(std::to_string(count));
            } catch (const std::exception&) {
                return text("");
            }
        }
        if (name == "reptok") {
            const char sep = char(c.integer(n > 4 ? 4 : 3));
            auto list = splitChar(c.arg(0), sep);
            const long long want = n > 4 ? c.integer(3) : 1;
            long long seen = 0;
            for (auto& x : list) {
                if (sameText(x, c.arg(1)) && (want == 0 || ++seen == want)) { x = c.arg(2); if (want) break; }
            }
            return text(joinChar(list, sep));
        }
        if (name == "remtok") {
            const char sep = char(c.integer(n > 3 ? 3 : 2));
            auto list = splitChar(c.arg(0), sep);
            const long long want = n > 3 ? c.integer(2) : 1;
            long long seen = 0;
            for (auto it = list.begin(); it != list.end();) {
                if (sameText(*it, c.arg(1)) && (want == 0 || ++seen == want)) { it = list.erase(it); if (want) break; }
                else ++it;
            }
            return text(joinChar(list, sep));
        }
        break;
    case 's':
        if (name == "server") return text(host.server());
        if (name == "status") return text(host.connected() ? "connected" : "disconnected");
        if (name == "script") return text(f.script);
        if (name == "scriptline") return text(std::to_string(f.line));
        if (name == "str") {
            std::string s;
            const long long times = std::min<long long>(c.integer(1), 100000 / std::max<size_t>(1, c.arg(0).size()));
            for (long long k = 0; k < times; ++k) s += c.arg(0);
            return text(s);
        }
        if (name == "strip") return text(stripCodes(c.arg(0)));
        if (name == "sqrt") return text(numberText(c.num(0) >= 0 ? std::sqrt(c.num(0)) : 0));
        if (name == "signal") return evArg(&Event::other);
        if (name == "sin") return text(numberText(std::sin(c.num(0))));
        if (name == "sorttok") {
            const char sep = char(c.integer(1));
            auto list = splitChar(c.arg(0), sep);
            const std::string flags = n > 2 ? lowerOf(c.arg(2)) : "";
            if (flags.find('n') != std::string::npos) std::stable_sort(list.begin(), list.end(), [](const std::string& a, const std::string& b) { return toNumber(a) < toNumber(b); });
            else if (flags.find('c') != std::string::npos) std::stable_sort(list.begin(), list.end());
            else std::stable_sort(list.begin(), list.end(), CiLess{});
            if (flags.find('r') != std::string::npos) std::reverse(list.begin(), list.end());
            return text(joinChar(list, sep));
        }
        break;
    case 't':
        if (name == "time") {
            if (n == 0) return text(formatTime(std::time(nullptr), "HH:nn:ss"));
            if (isNumber(c.arg(0))) return text(formatTime(std::time_t(c.integer(0)), n > 1 ? c.arg(1) : "HH:nn:ss"));
            return text(formatTime(std::time(nullptr), c.arg(0)));
        }
        if (name == "true") return text("$true");
        if (name == "target") return evArg(&Event::target);
        if (name == "ticks") return text(std::to_string(steadyMs()));
        if (name == "timestamp") return text(formatTime(std::time(nullptr), "[HH:nn]"));
        if (name == "tan") return text(numberText(std::tan(c.num(0))));
        if (name == "topic") return text(host.topic(channelOf(f)));
        if (name == "timer") {
            const std::string& key = c.arg(0);
            if (isNumber(key) && c.integer(0) == 0) return text(std::to_string(timers.size()));
            auto t = timers.end();
            if (isNumber(key)) {
                long long index = c.integer(0);
                for (auto it = timers.begin(); it != timers.end(); ++it) if (--index == 0) { t = it; break; }
                if (t == timers.end()) t = timers.find(key);
            } else t = timers.find(key);
            if (t == timers.end()) return text("");
            if (c.prop == "reps") return text(std::to_string(t->second.reps));
            if (c.prop == "delay") return text(numberText(t->second.delayMs / 1000.0));
            if (c.prop == "com") return text(t->second.command);
            if (c.prop == "secs") return text(numberText(static_cast<double>(std::max<long long>(0, t->second.nextMs - nowMs) / 1000)));
            return text(t->first);
        }
        break;
    case 'u':
        if (name == "upper") return text(upperOf(c.arg(0)));
        if (name == "ulevel") return text("1");
        if (name == "uptime") return text(std::to_string(steadyMs() / 1000));
        break;
    case 'v':
        if (name == "version") return text(host.clientVersion());
        if (name == "vnick") return evArg(&Event::other);
        if (name == "v1") return text(v1);
        if (name == "v2") return text(v2);
        if (name == "var") {
            const std::string& pattern = c.arg(0);
            const long long want = c.integer(1);
            long long seen = 0;
            for (const auto& item : vars) {
                if (!wildMatch(pattern, item.first)) continue;
                ++seen;
                if (want != 0 && seen == want) return text(c.prop == "value" ? item.second : item.first);
            }
            return text(want == 0 ? std::to_string(seen) : std::string());
        }
        break;
    case 'w':
        if (name == "wildsite") return text(ev && !ev->host.empty() ? "*!*@" + ev->host : std::string());
        break;
    default:
        break;
    }
    return moreBuiltin(name, c, out);
}

// Identifiers added after the first set: hashes, bit and maths functions,
// file handles and binary variables, the server's 005 settings, notify,
// IRCv3 message tags and more string functions.
bool MircEngine::Impl::moreBuiltin(const std::string& name, Call& c, std::string& out) {
    Frame& f = c.f;
    const Event* ev = f.event;
    const size_t n = c.count();
    auto text = [&](const std::string& v) { out = v; return true; };
    auto boolText = [&](bool v) { out = v ? "$true" : "$false"; return true; };
    auto number = [&](double v) { out = numberText(v); return true; };
    auto integer = [&](long long v) { out = std::to_string(v); return true; };

    // The text, a binary variable (1) or a data file (2), for the hashes.
    auto hashInput = [&]() -> std::string {
        const long long kind = n > 1 ? c.integer(1) : 0;
        if (kind == 1) return bvar(c.arg(0));
        if (kind == 2) return readAll(dataPath(c.arg(0)));
        return c.arg(0);
    };
    if (name == "md5") return text(comic_hash::md5(hashInput()));
    if (name == "sha1") return text(comic_hash::sha1(hashInput()));
    if (name == "sha256") return text(comic_hash::sha256(hashInput()));
    if (name == "sha384") return text(comic_hash::sha384(hashInput()));
    if (name == "sha512") return text(comic_hash::sha512(hashInput()));
    if (name == "crc") {
        const long long kind = n > 1 ? c.integer(1) : 2;  // mIRC's default is a file
        if (kind == 2) return text(comic_hash::crc32(readAll(dataPath(c.arg(0)))));
        return text(comic_hash::crc32(kind == 1 ? bvar(c.arg(0)) : c.arg(0)));
    }
    if (name == "hmac") {  // $hmac(text, key, algorithm, N)
        const long long kind = n > 3 ? c.integer(3) : 0;
        const std::string data = kind == 1 ? bvar(c.arg(0)) : kind == 2 ? readAll(dataPath(c.arg(0))) : c.arg(0);
        return text(comic_hash::hmac(lowerOf(n > 2 ? c.arg(2) : "sha256"), c.arg(1), data));
    }

    if (name == "qt") {
        std::string v = c.arg(0);
        if (v.size() < 2 || v.front() != '"' || v.back() != '"') v = "\"" + v + "\"";
        return text(v);
    }
    if (name == "noqt") {
        std::string v = c.arg(0);
        if (!v.empty() && v.front() == '"') v.erase(0, 1);
        if (!v.empty() && v.back() == '"') v.pop_back();
        return text(v);
    }

    // Bits and maths.
    if (name == "and") return integer(c.integer(0) & c.integer(1));
    if (name == "or") return integer(c.integer(0) | c.integer(1));
    if (name == "xor") return integer(c.integer(0) ^ c.integer(1));
    if (name == "not") return integer((~c.integer(0)) & 0xffffffffLL);
    if (name == "isbit") return boolText(c.integer(1) >= 1 && c.integer(1) <= 64 && ((c.integer(0) >> (c.integer(1) - 1)) & 1));
    if (name == "biton") return integer(c.integer(1) >= 1 && c.integer(1) <= 63 ? c.integer(0) | (1LL << (c.integer(1) - 1)) : c.integer(0));
    if (name == "bitoff") return integer(c.integer(1) >= 1 && c.integer(1) <= 63 ? c.integer(0) & ~(1LL << (c.integer(1) - 1)) : c.integer(0));
    auto angle = [&](double radians) { return c.prop == "deg" ? radians * 180.0 / 3.14159265358979323846 : radians; };
    if (name == "acos") return number(angle(std::acos(std::clamp(c.num(0), -1.0, 1.0))));
    if (name == "asin") return number(angle(std::asin(std::clamp(c.num(0), -1.0, 1.0))));
    if (name == "atan") return number(angle(std::atan(c.num(0))));
    if (name == "atan2") return number(angle(std::atan2(c.num(0), c.num(1))));
    if (name == "cosh") return number(std::cosh(c.num(0)));
    if (name == "sinh") return number(std::sinh(c.num(0)));
    if (name == "tanh") return number(std::tanh(c.num(0)));
    if (name == "log10") return number(c.num(0) > 0 ? std::log10(c.num(0)) : 0);
    if (name == "r") {
        long long lo = c.integer(0), hi = c.integer(1);
        if (lo > hi) std::swap(lo, hi);
        return integer(std::uniform_int_distribution<long long>(lo, hi)(random));
    }
    if (name == "bytes") {  // $bytes(N, b|k|m|g|t|3).suf
        double value = c.num(0);
        const std::string how = n > 1 ? lowerOf(c.arg(1)) : "";
        static const char* units[] = {"B", "KB", "MB", "GB", "TB"};
        int unit = 0;
        if (how.find('3') != std::string::npos || how.find('b') != std::string::npos) {  // digits in threes
            std::string digits = std::to_string(static_cast<long long>(value));
            for (int k = int(digits.size()) - 3; k > (digits[0] == '-' ? 1 : 0); k -= 3) digits.insert(size_t(k), ",");
            return text(digits + (c.prop == "suf" ? "B" : ""));
        }
        const size_t want = how.empty() ? std::string::npos : std::string("kmgt").find(how[0]);
        if (want == std::string::npos)  // the largest unit that keeps the number at 1 or more
            while (unit < 4 && std::fabs(value) >= 1024) { value /= 1024; ++unit; }
        else
            while (unit < int(want) + 1) { value /= 1024; ++unit; }
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.2f", value);
        return text(std::string(buf) + (c.prop == "suf" ? units[unit] : ""));
    }
    if (name == "rgb") {
        if (n == 1) {  // $rgb(N): "r,g,b"
            const long long v = c.integer(0);
            return text(std::to_string(v & 255) + "," + std::to_string((v >> 8) & 255) + "," + std::to_string((v >> 16) & 255));
        }
        return integer((c.integer(0) & 255) | ((c.integer(1) & 255) << 8) | ((c.integer(2) & 255) << 16));
    }
    if (name == "longip") {
        const std::string& v = c.arg(0);
        if (isNumber(v)) {
            const unsigned long long ip = static_cast<unsigned long long>(c.integer(0));
            return text(std::to_string((ip >> 24) & 255) + "." + std::to_string((ip >> 16) & 255) + "." +
                        std::to_string((ip >> 8) & 255) + "." + std::to_string(ip & 255));
        }
        const auto parts = splitChar(v, '.');
        if (parts.size() != 4) return text("");
        unsigned long long ip = 0;
        for (const auto& part : parts) ip = (ip << 8) | (static_cast<unsigned long long>(toInteger(part)) & 255);
        return text(std::to_string(ip));
    }

    // Strings.
    if (name == "replacex" || name == "replacexcs") {  // every pair at once, so replacements are not replaced again
        const std::string source = c.arg(0);
        const bool cs = name == "replacexcs";
        std::string result;
        size_t at = 0;
        while (at < source.size()) {
            bool replaced = false;
            for (size_t k = 1; k + 1 < n; k += 2) {
                const std::string& from = c.arg(k);
                if (from.empty() || at + from.size() > source.size()) continue;
                const bool match = cs ? source.compare(at, from.size(), from) == 0 : sameText(source.substr(at, from.size()), from);
                if (!match) continue;
                result += c.arg(k + 1);
                at += from.size();
                replaced = true;
                break;
            }
            if (!replaced) result += source[at++];
        }
        return text(result);
    }
    if (name == "utfencode" || name == "utfdecode") {
        const std::string& v = c.arg(0);
        std::string result;
        if (name == "utfencode") {  // each byte as a Latin-1 character, in UTF-8
            for (unsigned char ch : v) result += utf8Of(ch);
        } else {  // UTF-8 back to Latin-1 bytes where it fits
            for (size_t k = 0; k < v.size(); ++k) {
                const unsigned char ch = static_cast<unsigned char>(v[k]);
                if ((ch & 0xe0) == 0xc0 && k + 1 < v.size()) {
                    const unsigned code = ((ch & 0x1fu) << 6) | (static_cast<unsigned char>(v[k + 1]) & 0x3fu);
                    if (code < 256) { result.push_back(char(code)); ++k; continue; }
                }
                result.push_back(char(ch));
            }
        }
        return text(result);
    }
    if (name == "regsubex") {  // $regsubex([name,] text, /re/, subtext): subtext worked out for each match
        size_t first = n >= 4 ? 1 : 0;
        const std::string subject = c.arg(first);
        std::string re = c.arg(first + 1);
        const std::string& sub = c.raw.size() > first + 2 ? c.raw[first + 2] : std::string();
        auto flags = std::regex::ECMAScript;
        bool global = false;
        if (re.size() > 1 && re[0] == '/') {
            const size_t end = re.rfind('/');
            if (end > 0) {
                const std::string options = re.substr(end + 1);
                re = re.substr(1, end - 1);
                if (options.find('i') != std::string::npos) flags |= std::regex::icase;
                global = options.find('g') != std::string::npos;
            }
        }
        std::regex pattern;
        try { pattern = std::regex(re, flags); } catch (const std::exception&) { return text(subject); }
        std::string result;
        auto begin = std::sregex_iterator(subject.begin(), subject.end(), pattern);
        size_t last = 0;
        long long index = 0;
        auto& matches = regml[n >= 4 ? lowerOf(c.arg(0)) : std::string()];
        matches.clear();
        for (auto it = begin; it != std::sregex_iterator(); ++it) {
            const std::smatch& m = *it;
            ++index;
            result += subject.substr(last, size_t(m.position()) - last);
            // \0 is the match count, \n the match number, \t the text matched, \1.. the groups.
            std::string piece;
            for (size_t k = 0; k < sub.size(); ++k) {
                if (sub[k] == '\\' && k + 1 < sub.size()) {
                    const char next = sub[k + 1];
                    if (next >= '1' && next <= '9') { piece += m.str(size_t(next - '0')); ++k; continue; }
                    if (next == 'n') { piece += std::to_string(index); ++k; continue; }
                    if (next == 't') { piece += m.str(0); ++k; continue; }
                    if (next == '0') { piece += std::to_string(m.size() - 1); ++k; continue; }
                }
                piece += sub[k];
            }
            result += evalLine(piece, f);
            for (size_t g = 1; g < m.size(); ++g) matches.push_back(m.str(g));
            last = size_t(m.position() + m.length());
            if (!global) break;
        }
        result += subject.substr(last);
        return text(result);
    }

    // Case-sensitive token identifiers.
    // $addtokcs(text,token,C) $sorttokcs(text,C,flags) $remtokcs(text,token,N,C)
    // $reptokcs(text,token,new,N,C) $matchtokcs(text,string,N,C) $wildtokcs(text,wild,N,C)
    if (name == "addtokcs" || name == "remtokcs" || name == "matchtokcs" || name == "wildtokcs" || name == "reptokcs" ||
        name == "sorttokcs") {
        const size_t sepAt = name == "addtokcs" ? 2 : name == "sorttokcs" ? 1 : name == "reptokcs" ? 4 : 3;
        const size_t nAt = name == "reptokcs" ? 3 : 2;
        // With one argument fewer, N was left out (it defaults to 1).
        const bool hasN = name != "addtokcs" && name != "sorttokcs" && n > sepAt;
        const char sep = char(c.integer(hasN || name == "addtokcs" || name == "sorttokcs" ? sepAt : sepAt - 1));
        const long long which = hasN ? c.integer(nAt) : 1;
        auto list = splitChar(c.arg(0), sep);
        if (name == "addtokcs") {
            if (std::find(list.begin(), list.end(), c.arg(1)) == list.end()) list.push_back(c.arg(1));
            return text(joinChar(list, sep));
        }
        if (name == "sorttokcs") {
            std::sort(list.begin(), list.end());
            if (n > 2 && lowerOf(c.arg(2)).find('r') != std::string::npos) std::reverse(list.begin(), list.end());
            return text(joinChar(list, sep));
        }
        if (name == "remtokcs" || name == "reptokcs") {
            const std::string token = c.arg(1);
            std::vector<std::string> kept;
            long long seen = 0;
            for (const auto& item : list) {
                if (item == token && (which == 0 || ++seen == which)) {
                    if (name == "reptokcs") kept.push_back(c.arg(2));
                    continue;
                }
                kept.push_back(item);
            }
            return text(joinChar(kept, sep));
        }
        // matchtokcs / wildtokcs: the Nth token containing / matching the text, or the count with N = 0.
        const long long want = which;
        long long seen = 0;
        for (const auto& token : list) {
            const bool match = name == "matchtokcs" ? token.find(c.arg(1)) != std::string::npos : wildMatch(c.arg(1), token, true);
            if (!match) continue;
            if (++seen == want && want != 0) return text(token);
        }
        return text(want == 0 ? std::to_string(seen) : std::string());
    }

    // Time.
    if (name == "gmt") {
        const std::time_t now = std::time(nullptr);
        if (n == 0) return integer(static_cast<long long>(now));
        std::tm parts{};
#ifdef _WIN32
        gmtime_s(&parts, &now);
#else
        gmtime_r(&now, &parts);
#endif
        char buf[128];
        std::strftime(buf, sizeof buf, "%a %b %d %H:%M:%S %Y", &parts);
        return text(buf);
    }
    if (name == "timezone" || name == "daylight") {
        const std::time_t now = std::time(nullptr);
        std::tm local{}, utc{};
#ifdef _WIN32
        localtime_s(&local, &now);
        gmtime_s(&utc, &now);
#else
        localtime_r(&now, &local);
        gmtime_r(&now, &utc);
#endif
        if (name == "daylight") return integer(local.tm_isdst > 0 ? 3600 : 0);
        utc.tm_isdst = local.tm_isdst;
        return integer(static_cast<long long>(std::difftime(std::mktime(&utc), std::mktime(&local))));
    }

    // Files and binary variables (the data folder only).
    if (name == "isdir") {
        std::error_code ignored;
        try { return boolText(fs::is_directory(dataPath(c.arg(0)), ignored)); } catch (const ScriptError&) { return boolText(false); }
    }
    if (name == "lof" || name == "file") {
        std::error_code error;
        fs::path file;
        try { file = dataPath(c.arg(0)); } catch (const ScriptError&) { return text(""); }
        if (!fs::exists(file, error)) return text("");
        if (name == "lof" || c.prop == "size" || c.prop.empty()) return integer(static_cast<long long>(fs::file_size(file, error)));
        if (c.prop == "name") return text(file.filename().string());
        if (c.prop == "path") return text("");
        if (c.prop == "mtime") {
            const auto when = fs::last_write_time(file, error);
            const auto system = std::chrono::time_point_cast<std::chrono::seconds>(
                when - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
            return integer(static_cast<long long>(std::chrono::system_clock::to_time_t(system)));
        }
        return text("");
    }
    if (name == "mkfn") {
        std::string v = c.arg(0);
        for (auto& ch : v) if (std::string("\\/:*?\"<>|").find(ch) != std::string::npos || static_cast<unsigned char>(ch) < 32) ch = '_';
        return text(v);
    }
    if (name == "fopen") {
        if (n == 0) return text("");
        const std::string& key = c.arg(0);
        if (isNumber(key)) {  // $fopen(0) is the count, $fopen(N) the Nth name
            const long long want = c.integer(0);
            if (want == 0) return integer(static_cast<long long>(handles.size()));
            long long seen = 0;
            for (const auto& h : handles) if (++seen == want) return text(h.first);
            return text("");
        }
        auto found = handles.find(key);
        if (found == handles.end()) return text("");
        Handle& h = *found->second;
        if (c.prop == "fname") return text(h.file);
        if (c.prop == "pos") { h.stream.clear(); return integer(static_cast<long long>(h.stream.tellg())); }
        if (c.prop == "eof") return boolText(h.eof);
        if (c.prop == "err") return boolText(h.error);
        return text(found->first);
    }
    if (name == "fread") {  // $fread(name): the next line; $fread(name, N, &binvar): N bytes
        Handle& h = handle(c.arg(0));
        h.stream.clear();
        if (n >= 3) {
            const long long count = std::max<long long>(0, std::min<long long>(c.integer(1), 8 * 1024 * 1024));
            std::string bytes(size_t(count), '\0');
            h.stream.read(bytes.data(), std::streamsize(count));
            bytes.resize(size_t(h.stream.gcount()));
            if (bytes.size() < size_t(count)) h.eof = true;
            bvar(c.arg(2)) = bytes;
            return integer(static_cast<long long>(bytes.size()));
        }
        std::string line;
        if (!std::getline(h.stream, line)) { h.eof = true; return text(""); }
        if (h.stream.peek() == std::char_traits<char>::eof()) h.eof = true;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return text(line);
    }
    if (name == "feof") return boolText(n > 0 ? handle(c.arg(0)).eof : false);
    if (name == "ferr") return boolText(n > 0 ? handle(c.arg(0)).error : false);
    if (name == "bvar") {
        const auto found = bvars.find(c.arg(0));
        const std::string empty;
        const std::string& v = found == bvars.end() ? empty : found->second;
        if (n < 2 || c.integer(1) == 0) return integer(static_cast<long long>(v.size()));
        const long long from = c.integer(1) - 1;
        const long long count = n > 2 ? std::max<long long>(1, c.integer(2)) : 1;
        if (from < 0 || from >= (long long)v.size()) return text("");
        const std::string piece = v.substr(size_t(from), size_t(count));
        if (c.prop == "text") return text(piece);
        std::string list;
        for (unsigned char b : piece) list += (list.empty() ? "" : " ") + std::to_string(b);
        return text(list);
    }
    if (name == "bfind") {  // $bfind(&binvar, start, text or byte list).text
        const auto found = bvars.find(c.arg(0));
        if (found == bvars.end()) return integer(0);
        std::string needle;
        if (c.prop == "text" || !isNumber(firstWord(c.arg(2)))) needle = c.arg(2);
        else for (const auto& b : words(c.arg(2))) needle.push_back(char(toInteger(b) & 0xff));
        const size_t at = found->second.find(needle, size_t(std::max<long long>(0, c.integer(1) - 1)));
        return integer(at == std::string::npos ? 0 : static_cast<long long>(at) + 1);
    }

    // The server.
    if (name == "isupport") {
        if (n == 0) return text("");
        const auto found = isupport.find(upperOf(c.arg(0)));
        if (found == isupport.end()) return text("");
        return text(found->second.empty() ? "$true" : found->second);
    }
    auto support = [&](const char* key, const char* fallback) {
        const auto found = isupport.find(key);
        return found == isupport.end() ? std::string(fallback) : found->second;
    };
    if (name == "chantypes") return text(support("CHANTYPES", "#&"));
    if (name == "prefix") return text(support("PREFIX", "(ov)@+"));
    if (name == "chanmodes") return text(support("CHANMODES", "b,k,l,imnpst"));
    if (name == "modespl") return text(support("MODES", "3"));
    if (name == "nickmode") {  // the rank symbols, highest first
        const std::string prefix = support("PREFIX", "(ov)@+");
        const size_t close = prefix.find(')');
        return text(close == std::string::npos ? prefix : prefix.substr(close + 1));
    }
    if (name == "usermode") return text(usermode.empty() ? std::string() : "+" + usermode);
    if (name == "anick") return text("");
    if (name == "fullname") return text(host.clientVersion());
    if (name == "notify") {
        auto& list = notifyList();
        if (n == 0) return text("");
        if (isNumber(c.arg(0))) {
            const long long want = c.integer(0);
            if (want == 0) return integer(static_cast<long long>(list.size()));
            if (want < 1 || want > (long long)list.size()) return text("");
            const std::string& nick = list[size_t(want - 1)];
            if (c.prop == "ison") return boolText(online.count(nick) != 0);
            return text(nick);
        }
        const auto found = std::find_if(list.begin(), list.end(), [&](const std::string& x) { return sameText(x, c.arg(0)); });
        if (found == list.end()) return text("");
        if (c.prop == "ison") return boolText(online.count(*found) != 0);
        return text(*found);
    }

    // IRCv3 message tags on the line being handled.
    if (name == "msgtags" || name == "msgstamp") {
        std::map<std::string, std::string> tags;
        if (ev && !ev->raw.empty() && ev->raw[0] == '@') {
            const std::string all = ev->raw.substr(1, ev->raw.find(' ') - 1);
            for (const auto& tag : splitChar(all, ';')) {
                const size_t eq = tag.find('=');
                std::string value = eq == std::string::npos ? std::string() : tag.substr(eq + 1);
                std::string unescaped;
                for (size_t k = 0; k < value.size(); ++k) {
                    if (value[k] == '\\' && k + 1 < value.size()) {
                        const char e = value[++k];
                        unescaped += e == ':' ? ';' : e == 's' ? ' ' : e == 'r' ? '\r' : e == 'n' ? '\n' : e;
                    } else unescaped += value[k];
                }
                tags[tag.substr(0, eq)] = unescaped;
            }
            if (name == "msgtags" && n == 0) return text(all);
        }
        if (name == "msgstamp") {
            const auto t = tags.find("time");
            if (t == tags.end() || t->second.size() < 19) return text("");
            std::tm parts{};
            std::istringstream in(t->second.substr(0, 19));
            in >> std::get_time(&parts, "%Y-%m-%dT%H:%M:%S");
            if (in.fail()) return text("");
#ifdef _WIN32
            return integer(static_cast<long long>(_mkgmtime(&parts)));
#else
            return integer(static_cast<long long>(timegm(&parts)));
#endif
        }
        if (n == 0) return text("");
        if (isNumber(c.arg(0))) {
            const long long want = c.integer(0);
            if (want == 0) return integer(static_cast<long long>(tags.size()));
            long long seen = 0;
            for (const auto& tag : tags) if (++seen == want) return text(c.prop == "key" ? tag.second : tag.first);
            return text("");
        }
        const auto found = tags.find(c.arg(0));
        if (found == tags.end()) return text("");
        return text(c.prop == "key" ? found->second : found->first);
    }

    if (name == "isalias") {
        if (n == 0) return boolText(false);
        return boolText(findAlias(lowerOf(c.arg(0)), f.script) != nullptr);
    }
    if (name == "ifmatch") return text(v1);
    if (name == "ifmatch2") return text(v2);
    if (name == "show") return boolText(true);
    if (name == "filtered") return integer(lastFilter);
    if (name == "ialchan") {  // $ialchan(mask, #, N): who in the room matches the mask
        const std::string mask = c.arg(0), channel = c.arg(1);
        const long long want = c.integer(2);
        long long seen = 0;
        for (const auto& member : host.members(channel)) {
            const auto address = ial.find(member.nick);
            const std::string full = member.nick + "!" + (address == ial.end() ? std::string("*@*") : address->second);
            if (!wildMatch(mask, full)) continue;
            if (++seen == want && want != 0) return text(c.prop == "nick" ? member.nick : full);
        }
        return text(want == 0 ? std::to_string(seen) : std::string());
    }
    if (name == "input") {
        PromptSpec spec;
        spec.prompt = c.arg(0);
        const std::string opts = lowerOf(c.arg(1));
        spec.edit = opts.find('e') != std::string::npos;
        spec.password = opts.find('p') != std::string::npos;
        spec.yesNo = opts.find('y') != std::string::npos;
        spec.yesNoCancel = opts.find('n') != std::string::npos;
        spec.okCancel = opts.find('o') != std::string::npos || opts.find('k') != std::string::npos;
        spec.title = c.count() > 3 ? c.arg(3) : std::string("Script Input");
        spec.initial = c.count() > 4 ? c.arg(4) : std::string();
        PromptResult res;
        if (!host.prompt(spec, res)) return text("");
        if (res.cancelled) return text(spec.yesNoCancel ? "$cancel" : "");
        if (spec.edit || spec.password) return text(res.accepted ? res.text : "");
        if (spec.yesNo || spec.yesNoCancel) return text(res.accepted ? "$yes" : "$no");
        return boolText(res.accepted);
    }
    if (name == "dname") return text(activeDname);
    if (name == "devent") return text(activeDevent);
    if (name == "dialog") {
        if (n == 0) return integer(0);
        const std::string key = c.arg(0);
        if (isNumber(key)) {
            const int idx = int(toInteger(key));
            if (idx == 0) return integer(static_cast<long long>(openDialogs.size()));
            if (idx < 1 || size_t(idx) > openDialogs.size()) return text("");
            auto it = openDialogs.begin();
            std::advance(it, idx - 1);
            return text(it->second.spec.name);
        }
        auto it = openDialogs.find(key);
        if (it == openDialogs.end()) return text("");
        const auto& d = it->second;
        if (c.prop == "title") return text(d.spec.title);
        if (c.prop == "table") return text(d.tableName);
        if (c.prop == "active") return boolText(d.active);
        if (c.prop == "modal") return boolText(d.spec.modal);
        if (c.prop == "x") return integer(d.spec.x);
        if (c.prop == "y") return integer(d.spec.y);
        if (c.prop == "w") return integer(d.spec.w);
        if (c.prop == "h") return integer(d.spec.h);
        return text(d.spec.name);
    }
    if (name == "did") {
        if (n == 0 && c.prop.empty()) return integer(activeDid);
        const std::string dname = n >= 2 ? c.arg(0) : activeDname;
        const int id = int(toInteger(n >= 2 ? c.arg(1) : c.arg(0)));
        const int itemN = n >= 3 ? int(c.integer(2)) : 0;
        auto it = openDialogs.find(dname);
        if (it == openDialogs.end()) return text("");
        DialogControl* ctrl = findControl(it->second, id);
        if (!ctrl) return text("");
        if (c.prop == "lines") return integer(static_cast<long long>(ctrl->items.size()));
        if (c.prop == "state") return integer(ctrl->checked ? 1 : 0);
        if (c.prop == "sel") return integer(ctrl->selected >= 0 ? ctrl->selected + 1 : 0);
        if (c.prop == "seltext") {
            return text(ctrl->selected >= 0 && size_t(ctrl->selected) < ctrl->items.size()
                            ? ctrl->items[size_t(ctrl->selected)] : std::string());
        }
        if (c.prop == "enabled") return boolText(ctrl->enabled);
        if (c.prop == "visible") return boolText(ctrl->visible);
        if (c.prop == "len") return integer(static_cast<long long>(ctrl->text.size()));
        if (itemN >= 1 && size_t(itemN) <= ctrl->items.size()) return text(ctrl->items[size_t(itemN - 1)]);
        return text(ctrl->text);
    }
    if (name == "didwm") {
        auto it = openDialogs.find(c.arg(0));
        if (it == openDialogs.end()) return integer(0);
        DialogControl* ctrl = findControl(it->second, int(c.integer(1)));
        if (!ctrl) return integer(0);
        const std::string pat = c.arg(2);
        const size_t start = n >= 4 ? std::max<size_t>(1, size_t(c.integer(3))) - 1 : 0;
        for (size_t i = start; i < ctrl->items.size(); ++i)
            if (wildMatch(pat, ctrl->items[i])) return integer(static_cast<long long>(i + 1));
        return integer(0);
    }
    if (name == "didtok") {
        auto it = openDialogs.find(c.arg(0));
        if (it == openDialogs.end()) return text("");
        DialogControl* ctrl = findControl(it->second, int(c.integer(1)));
        if (!ctrl) return text("");
        return text(joinChar(ctrl->items, char(c.integer(2))));
    }
    if (name == "parseline") return text(currentParseLine);
    if (name == "parsetype") return text(currentParseType);
    if (name == "parseutf") return boolText(true);
    if (name == "sockname") return text(activeSockName);
    if (name == "sockerr") return integer(lastSockErr);
    if (name == "sockbr") return integer(static_cast<long long>(lastSockBr));
    if (name == "sock") {
        const std::string pat = n >= 1 ? c.arg(0) : "*";
        const auto list = sockets.list(pat);
        if (n >= 2 && isNumber(c.arg(1))) {
            const int idx = int(c.integer(1));
            if (idx == 0) return integer(static_cast<long long>(list.size()));
            if (idx < 1 || size_t(idx) > list.size()) return text("");
            const auto& s = list[size_t(idx - 1)];
            if (c.prop == "name") return text(s.name);
            if (c.prop == "type") return text(s.type);
            if (c.prop == "status") return text(s.status);
            if (c.prop == "addr" || c.prop == "ip") return text(s.addr);
            if (c.prop == "port") return integer(s.port);
            if (c.prop == "mark") return text(s.mark);
            if (c.prop == "ssl") return boolText(s.ssl);
            if (c.prop == "sent") return integer(static_cast<long long>(s.sent));
            if (c.prop == "rcvd") return integer(static_cast<long long>(s.rcvd));
            if (c.prop == "sq") return integer(static_cast<long long>(s.sq));
            if (c.prop == "rq") return integer(static_cast<long long>(s.rq));
            return text(s.name);
        }
        SocketInfo s;
        if (!sockets.info(pat, s)) return text("");
        if (c.prop == "name") return text(s.name);
        if (c.prop == "type") return text(s.type);
        if (c.prop == "status") return text(s.status);
        if (c.prop == "addr" || c.prop == "ip") return text(s.addr);
        if (c.prop == "port") return integer(s.port);
        if (c.prop == "mark") return text(s.mark);
        if (c.prop == "ssl") return boolText(s.ssl);
        if (c.prop == "sent") return integer(static_cast<long long>(s.sent));
        if (c.prop == "rcvd") return integer(static_cast<long long>(s.rcvd));
        if (c.prop == "sq") return integer(static_cast<long long>(s.sq));
        if (c.prop == "rq") return integer(static_cast<long long>(s.rq));
        return text(s.name);
    }
    if (name == "dll" || name == "dllcall") {
        if (!perms.nativePlugins)
            throw ScriptError("$dll is disabled; enable it in Tools > Scripts or run /script allow dll");
        const std::string lib = c.arg(0);
        const std::string proc = n >= 2 ? c.arg(1) : std::string();
        const std::string payload = n >= 3 ? c.arg(2) : std::string();
        DllResult res;
        std::string err;
        if (!native.call(lib, proc, payload, {}, res, err)) throw ScriptError("$dll: " + err);
        return text(res.data);
    }
    if (name == "line") {
        auto it = customWindows.find(c.arg(0));
        if (it == customWindows.end()) return text("");
        const int idx = int(c.integer(1));
        if (idx == 0) return integer(static_cast<long long>(it->second.lines.size()));
        if (idx < 1 || size_t(idx) > it->second.lines.size()) return text("");
        return text(it->second.lines[size_t(idx - 1)]);
    }
    if (name == "window") {
        auto it = customWindows.find(c.arg(0));
        if (it == customWindows.end()) return text("");
        if (c.prop == "w") return integer(it->second.w);
        if (c.prop == "h") return integer(it->second.h);
        return text(it->second.name);
    }
    if (name == "com" || name == "chat" || name == "send" || name == "get")
        return text("");
    return false;
}

// -------------------------------------------------------------------- MircEngine

MircEngine::MircEngine(Host& host, std::string dataFolder, std::string scriptsFolder)
    : impl_(std::make_unique<Impl>(*this, host, std::move(dataFolder), std::move(scriptsFolder))) {}

MircEngine::~MircEngine() {
    try {
        impl_->sockets.closeAll();
        for (const auto& [k, d] : impl_->openDialogs) impl_->host.closeDialog(d.spec.name);
        impl_->native.unloadAll();
        impl_->saveVariables();
    } catch (...) {}
}

void MircEngine::setPermissions(const ScriptPermissions& permissions) { impl_->perms = permissions; }
ScriptPermissions MircEngine::permissions() const { return impl_->perms; }

bool MircEngine::parseLine(bool incoming, std::string& line) {
    impl_->currentParseLine = line;
    impl_->currentParseType = incoming ? "in" : "out";
    impl_->parseHalted = false;
    Event ev;
    ev.type = "PARSELINE";
    ev.other = incoming ? "in" : "out";
    ev.text = line;
    ev.raw = line;
    const bool halted = impl_->fire(ev);
    line = impl_->currentParseLine;
    return halted || impl_->parseHalted;
}

std::vector<std::string> MircEngine::load(const std::string& name, const std::string& text) {
    unload(name);
    Script script;
    auto problems = parseScript(name, text, script);
    for (const auto& g : script.groups) impl_->groups[g.first] = g.second;
    impl_->scripts.push_back(std::move(script));
    return problems;
}

void MircEngine::unload(const std::string& name) {
    auto& list = impl_->scripts;
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Script& s) { return sameText(s.name, name); }), list.end());
    for (auto it = impl_->timers.begin(); it != impl_->timers.end();) {
        if (sameText(it->second.script, name)) it = impl_->timers.erase(it);
        else ++it;
    }
}

bool MircEngine::loaded(const std::string& name) const {
    for (const auto& s : impl_->scripts) if (sameText(s.name, name)) return true;
    return false;
}

bool MircEngine::fire(const Event& event) { return impl_->fire(event); }

bool MircEngine::hasAlias(const std::string& name) const { return impl_->findAlias(name, {}) != nullptr; }

bool MircEngine::scriptCommand(const std::string& name) {
    static const std::set<std::string> commands = {
        "echo", "set", "unset", "inc", "dec", "timers", "load", "unload", "reload", "hmake", "hadd", "hdel", "hfree",
        "hinc", "hdec", "hsave", "hload", "writeini", "remini", "write", "signal", "enable", "disable", "auser",
        "ruser", "tokenize", "aline", "iline", "rline", "dline", "clear", "window", "var", "noop", "fopen", "fwrite",
        "fclose", "fseek", "fflush", "bset", "bunset", "bwrite", "bread", "bcopy", "breplace", "btrunc", "copy",
        "rename", "mkdir", "rmdir", "alias", "play", "filter", "notify", "ialclear", "ialfill", "dialog", "did",
        "didtok", "parseline", "sockopen", "sockwrite", "sockread", "sockclose", "socklisten", "sockaccept",
        "sockudp", "sockrename", "sockmark", "sockpause", "run", "dll", "drawrect", "drawline", "drawdot",
        "drawfill", "drawtext", "drawcopy", "drawreplace", "drawsave"};
    const std::string key = lowerOf(name);
    return commands.count(key) || key.rfind("timer", 0) == 0;
}

void MircEngine::run(const std::string& line, bool evaluate) { impl_->run(line, evaluate); }

std::string MircEngine::evaluate(const std::string& text) {
    Frame f;
    try {
        return impl_->evalLine(text, f);
    } catch (const HaltSignal&) {
        return {};
    } catch (const std::exception& error) {
        impl_->report(error.what(), f);
        return {};
    }
}

void MircEngine::tick(long long nowMs) { impl_->tick(nowMs); }

void MircEngine::save() { impl_->saveVariables(); }

std::vector<MenuItem> MircEngine::menu(const std::string& kind, const std::vector<std::string>& selection,
                                       const std::string& channel) {
    return impl_->buildMenu(kind, selection, channel);
}

bool MircEngine::runMenu(int id) { return impl_->runMenu(id); }

} // namespace comic_script
