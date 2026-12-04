#pragma once

// Text-to-pose rules from Microsoft Chat 2.5's textpose.cpp. Both renderers
// use this matcher. The classic avatar engine still chooses a body from the
// resulting priorities and the poses supplied by the character's AVB file.
#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace comic_pose {

enum class Emotion { shout, laugh, happy, sad, pointother, pointself, wave, coy, angry, scared, bored };
inline constexpr std::array names{"shout", "laugh", "happy", "sad", "pointother", "pointself", "wave", "coy", "angry", "scared", "bored"};

inline std::string lower(std::string_view text) {
    std::string result(text);
    for (char& ch : result) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return result;
}

inline bool allCaps(std::string_view text) {
    int capitals = 0;
    for (unsigned char ch : text) {
        if (std::islower(ch)) return false;
        if (std::isupper(ch)) ++capitals;
    }
    return capitals > 1;
}

inline bool checkWord(std::string_view text, std::string_view word) {
    if (word.empty()) return false;
    for (auto pos = text.find(word); pos != text.npos; pos = text.find(word, pos + 1)) {
        if (pos && !std::isspace(static_cast<unsigned char>(text[pos - 1]))) continue;
        const auto after = pos + word.size();
        if (after == text.size()) return true;
        const auto ch = static_cast<unsigned char>(text[after]);
        if (std::isspace(ch) || std::ispunct(ch)) return true;
    }
    return false;
}

class Rules {
    enum class Kind { caps, substring, word, start };
    struct Rule {
        Emotion emotion;
        int priority;
        bool caseSensitive;
        std::string argument;
    };
    std::array<std::vector<Rule>, 4> groups_;

    void addLine(Emotion emotion, std::string_view line) {
        const auto open = line.find("(\"");
        if (open == line.npos) return;
        const auto end = line.find("\");", open + 2);
        if (end == line.npos) return;
        const auto strength = line.substr(end + 3);
        int priority;
        auto parsed = std::from_chars(strength.data(), strength.data() + strength.size(), priority);
        if (parsed.ec != std::errc{} || parsed.ptr != strength.data() + strength.size()
            || priority < 0 || priority > 255) return;

        std::string function = lower(line.substr(0, open));
        const bool sensitive = !function.ends_with('*');
        if (!sensitive) function.pop_back();
        auto argument = line.substr(open + 2, end - open - 2);
        Kind kind;
        if (function == "allcaps") kind = Kind::caps;
        else if (function == "findstring") kind = Kind::substring;
        else if (function == "checkword") kind = Kind::word;
        else if (function == "checkstart") kind = Kind::start;
        else return;

        auto& group = groups_[static_cast<unsigned>(kind)];
        if (kind == Kind::caps) group.clear();
        else if (argument.empty()) return;
        group.push_back({emotion, priority, sensitive, sensitive ? std::string(argument) : lower(argument)});
    }

public:
    void load(Emotion emotion, std::string_view resource) {
        while (!resource.empty()) {
            const auto newline = resource.find('\n');
            auto line = resource.substr(0, newline);
            if (line.ends_with('\r')) line.remove_suffix(1);
            addLine(emotion, line);
            if (newline == resource.npos) break;
            resource.remove_prefix(newline + 1);
        }
    }

    template<class Add>
    void match(std::string_view text, Add add) const {
        const auto folded = lower(text);
        for (unsigned group = 0; group < groups_.size(); ++group) {
            for (const auto& rule : groups_[group]) {
                const auto input = rule.caseSensitive ? text : std::string_view(folded);
                const std::string_view arg = rule.argument;
                bool found = false;
                switch (static_cast<Kind>(group)) {
                case Kind::caps: found = rule.priority && allCaps(input); break;
                case Kind::substring: found = input.find(arg) != input.npos; break;
                case Kind::word: found = checkWord(input, arg); break;
                case Kind::start:
                    // Original CheckStart compares the message prefix even when
                    // scanning later sentences. Repeated hits have the same priority.
                    found = input.starts_with(arg) && (input.size() == arg.size()
                        || !std::isalnum(static_cast<unsigned char>(input[arg.size()])));
                    break;
                }
                if (found) add(rule.emotion, rule.priority);
            }
        }
    }
};

} // namespace comic_pose
