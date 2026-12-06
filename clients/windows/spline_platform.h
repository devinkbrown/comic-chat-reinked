#pragma once
// Platform types for building the classic spline geometry without its GDI sink.
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
struct POINT { std::int32_t x, y; };
using BOOL = int;
class CSeg { public: virtual ~CSeg() = default; };
#define ASSERT(expr) assert(expr)
#define TRACE(...) ((void)0)
