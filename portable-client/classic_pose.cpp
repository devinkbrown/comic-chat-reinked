#include "classic_pose.h"

std::vector<ClassicExpression> classicExpressions(std::string_view text) {
    static const auto rules = [] {
        comic_pose::Rules rules;
#include "classic_pose_resources.inc"
        return rules;
    }();
    std::vector<ClassicExpression> matches;
    rules.match(text, [&](comic_pose::Emotion emotion, int priority) {
        const auto found = std::find_if(matches.begin(), matches.end(), [&](const auto& match) { return match.emotion == emotion; });
        if (found != matches.end()) found->priority = std::max(found->priority, priority);
        else if (matches.size() < 10) matches.push_back({emotion, priority});
    });
    std::stable_sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) { return a.priority > b.priority; });
    return matches;
}

const char* classicPoseName(std::string_view text) {
    const auto matches = classicExpressions(text);
    return matches.empty() ? "neutral" : comic_pose::names[static_cast<unsigned>(matches.front().emotion)];
}
