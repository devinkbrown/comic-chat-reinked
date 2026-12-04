#pragma once
#include <array>

// Transient, process-local fixture buffer. The command pipe receives only a
// revision ticket or a pass/fail result. Neither DLL exports this in a release.
struct PairSpeech {
    int avatar{}, face{}, torso{};
    std::array<char,65> text{};
};
struct PairSnapshot {
    std::array<char,33> ticket{};
    std::array<PairSpeech,2> speech{};
};
