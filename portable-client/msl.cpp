// SPDX-License-Identifier: MIT
// The mIRC scripting language interpreter. Scripts are read once into a tree
// of commands, ifs and whiles; each command line is worked out (identifiers,
// variables, $+) when it runs, as mIRC does. Text from the network is never
// read as script unless a script asks for it with $eval or a timer.
#include "msl.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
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

struct Script {
    std::string name;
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
    static const std::set<std::string> two = {"TEXT", "ACTION", "NOTICE"};
    static const std::set<std::string> none = {"QUIT", "NICK", "CONNECT", "DISCONNECT", "START", "EXIT", "LOAD",
                                               "UNLOAD", "LOGON", "CONNECTFAIL", "ACTIVE", "APPACTIVE", "BACK"};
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
                if (ok && count == 2) ok = field(handler.match) && field(handler.target);
                else if (ok && count == 1) {
                    static const std::set<std::string> matchEvents = {"SNOTICE", "CTCPREPLY", "SIGNAL", "WALLOPS", "ERROR",
                                                                      "NOTIFY", "UNOTIFY", "HOTLINK"};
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
        if (keyword == "menu" || keyword == "dialog") {
            int first = lineNumber;
            collect(index, afterFirstWord(afterFirstWord(line)), first);
            continue;  // menus and dialogs belong to mIRC's own windows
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

    Impl(MircEngine& engine, Host& h, std::string folder) : owner(engine), host(h), data(pathOf(folder)) {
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
        if (cmd == "aline" || cmd == "iline" || cmd == "rline") {
            size_t at = 0;
            while (at < list.size() && (list[at][0] == '-' || isNumber(list[at]))) ++at;
            if (at < list.size() && list[at][0] == '@') ++at;
            host.echo(rest(at));
            return true;
        }
        if (cmd == "noop" || cmd == "beep" || cmd == "flash" || cmd == "splay" || cmd == "clear" || cmd == "titlebar" ||
            cmd == "linesep" || cmd == "debug" || cmd == "flushini" || cmd == "localinfo" || cmd == "identd" ||
            cmd == "editbox" || cmd == "window" || cmd == "font" || cmd == "background")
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
        static const std::set<std::string> unavailable = {
            "run", "dll", "dde", "sockopen", "sockwrite", "sockread", "sockclose", "socklisten", "sockaccept", "sockudp",
            "sockrename", "sockmark", "sockpause", "dialog", "did", "didtok", "comopen", "comclose", "comreg", "fopen",
            "fwrite", "fclose", "fseek", "fflush", "bread", "bwrite", "bset", "bunset", "bcopy", "breplace", "btrunc",
            "copy", "rename", "mkdir", "rmdir", "exit", "server", "dcc", "drawtext", "drawrect", "drawline",
            "drawpic", "drawfill", "drawdot", "drawcopy", "drawsave", "drawscroll", "drawreplace", "drawrot"};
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
        if (h.notMe && sameText(ev.nick, me)) return false;
        if (h.meOp && (ev.channel.empty() || !memberHas(ev.channel, me, "@&~%"))) return false;
        if (!levelMatches(h.level, ev)) return false;
        static const std::set<std::string> targeted = {"TEXT", "ACTION", "NOTICE", "CTCP", "JOIN", "PART", "KICK", "TOPIC",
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

    void tick(long long now) {
        nowMs = now;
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
};

// -------------------------------------------------------------------- identifiers

bool MircEngine::Impl::builtin(const std::string& name, Call& c, std::string& out) {
    Frame& f = c.f;
    const Event* ev = f.event;
    const size_t n = c.count();
    auto text = [&](const std::string& v) { out = v; return true; };
    auto boolText = [&](bool v) { out = v ? "$true" : "$false"; return true; };
    auto evArg = [&](const std::string Event::* field) { out = ev ? ev->*field : std::string(); return true; };

    switch (name[0]) {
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
    return false;
}

// -------------------------------------------------------------------- MircEngine

MircEngine::MircEngine(Host& host, std::string dataFolder) : impl_(std::make_unique<Impl>(*this, host, std::move(dataFolder))) {}

MircEngine::~MircEngine() {
    try { impl_->saveVariables(); } catch (...) {}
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
        "ruser", "tokenize", "aline", "var", "noop"};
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

} // namespace comic_script
