#pragma once
#include <cmath>
#include <numbers>

namespace classic_panel {

// The angular and intensity ordering in CAvatar{Simple,Complex}. An AVB
// gesture is outside the emotion wheel and must match its stored code exactly.
template<class At>
int matchingRecord(int count, At at, double emotion, double intensity) {
    constexpr double pi = std::numbers::pi;
    int best = -1;
    double nearest = 3 * pi, nearestIntensity = 2;
    for (int i = 0; i < count; ++i) {
        const auto& pose = at(i);
        if (emotion > 2 * pi) {
            if (pose.emotion == emotion) return i;
            continue;
        }
        // value_to_angle from vector2d.cpp, including its boundary convention.
        double angle = pose.emotion - emotion;
        if (!(angle > -pi && angle <= pi)) {
            double turns = angle / (2 * pi);
            angle = (turns - static_cast<int>(turns)) * (2 * pi);
            if (angle > pi) angle -= 2 * pi;
            else if (angle <= -pi) angle += 2 * pi;
        }
        angle = std::fabs(angle);
        const double delta = std::fabs(intensity - pose.intensity);
        if (angle < nearest || (angle == nearest && delta < nearestIntensity)) {
            nearest = angle;
            nearestIntensity = delta;
            best = i;
        }
    }
    return best;
}
} // namespace classic_panel
