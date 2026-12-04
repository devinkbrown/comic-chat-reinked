#pragma once
#include <string_view>
#include <vector>
#include "../v2.5-beta-1-modern/textpose_rules.h"

struct ClassicExpression { comic_pose::Emotion emotion; int priority; };
std::vector<ClassicExpression> classicExpressions(std::string_view text);
const char* classicPoseName(std::string_view text);
