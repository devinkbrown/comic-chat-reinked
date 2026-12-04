#include "../classic_pose.h"
#include <iostream>
#include <string_view>

int main() {
    struct Case { std::string_view message, pose; };
    const Case cases[] = {
        {"", "neutral"}, {"?", "neutral"}, {"X", "neutral"}, {"AB", "shout"},
        {"Hello!", "wave"}, {"hello123", "neutral"}, {" Hello!", "neutral"},
        {"later. Hello!", "neutral"}, {"you said hello", "pointother"},
        {"who, are you?", "pointother"}, {"him(LOL)", "neutral"}, {"lOl!", "laugh"},
        {"MIXED :) LOL!", "laugh"}, {"well :) :(", "happy"}, {";)", "coy"},
        {"i'm happy!", "pointself"}, {"so... :-(", "sad"}, {"HeHe", "laugh"},
        {"\xc3\xa9 hello", "neutral"}, {"\xc3\xa9 :)", "happy"}
    };
    for (const auto& example : cases) {
        const auto actual = classicPoseName(example.message);
        if (example.pose != actual) {
            std::cerr << example.message << " expected " << example.pose << ", got " << actual << '\n';
            return 1;
        }
    }
    std::cout << "Classic text-to-pose fixtures passed\n";
}
