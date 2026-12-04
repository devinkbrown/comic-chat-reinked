#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace classic_wire {
enum class Mode { say=1, whisper=2, think=3, action=5 };
struct Pose {
    int index{}, emotion{}, intensity{};
};
struct Display {
    Pose gesture, expression;
    bool requested{};
    Mode mode{Mode::say};
    std::string addressees;
};

// Original bInsertAnnotations field order. Both forms carry the same body.
inline std::string encode(const Display& info,bool inlineMessage) {
    std::string out=inlineMessage ? "(#" : "#";
    auto pose=[&](char prefix,const Pose& p) {
        out.push_back(prefix);
        for (int value:{p.index,p.emotion,p.intensity}) out.push_back(static_cast<char>('0'+value));
    };
    pose('G',info.gesture);
    pose('E',info.expression);
    if(info.requested) out.push_back('R');
    out.push_back('M');
    out.push_back(static_cast<char>('0'+int(info.mode)));
    if (!info.addressees.empty()) {out.push_back('T');out+=info.addressees;}
    if (inlineMessage) out+=") ";
    return out;
}

// Wire format emitted by 2.5 bInsertAnnotations. Each data byte is its
// zero-based index plus '0', including punctuation above index nine.
inline std::optional<Display> display(std::string_view input) {
    Display out;
    auto pose=[&](char marker, Pose& p) {
        if (input.size()<4 || input.front()!=marker) return false;
        const auto number=[&](int i){return int(static_cast<unsigned char>(input[i]))-'0';};
        p={number(1),number(2),number(3)};
        if (p.index < -1 || p.emotion < 0 || p.intensity < 0) return false;
        input.remove_prefix(4);
        return true;
    };
    if (!input.starts_with('#')) return {};
    input.remove_prefix(1);
    if (!pose('G',out.gesture) || !pose('E',out.expression)) return {};
    if (input.starts_with('R')) { out.requested=true; input.remove_prefix(1); }
    if (input.starts_with('M')) {
        if (input.size()<2) return {};
        switch (input[1]) {
        case '2': out.mode=Mode::whisper; break;
        case '3': out.mode=Mode::think; break;
        case '5': out.mode=Mode::action; break;
        default: break; // SM2BM also maps SM_SHOUT to BM_SAY.
        }
        input.remove_prefix(2);
    }
    if (input.starts_with('T')) out.addressees=input.substr(1);
    else if (!input.empty()) return {};
    return out;
}
}
