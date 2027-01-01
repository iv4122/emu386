// 32-bit floating point, bit for bit like the SSE instructions of a Pentium III: results, exceptions, NaNs and the approximations of
// RCPPS and RSQRTPS. The result is the same on every processor. tests/simd compares it with a real one.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace emu::f32 {

enum : uint32_t { IE = 1, DE = 2, ZE = 4, OE = 8, UE = 16, PE = 32 };  // exceptions, as in the lowest bits of MXCSR
enum Rounding { NEAREST, DOWN, UP, TO_ZERO };
constexpr uint32_t kIndefinite = 0xFFC00000;

struct Env {
    int rounding = NEAREST;
    bool flush = false;       // tiny results become 0
    bool report_over = false, report_under = false;  // these exceptions are not masked: then there is no result, and PE has another meaning
    uint32_t raised = 0;
};

inline float number(uint32_t v) { float f; std::memcpy(&f, &v, sizeof f); return f; }
inline uint32_t bits(float f) { uint32_t v; std::memcpy(&v, &f, sizeof v); return v; }
inline bool nan(uint32_t v) { return v << 1 > 0xFF000000u; }
inline bool signalling(uint32_t v) { return nan(v) && !(v & 0x400000); }
inline bool zero(uint32_t v) { return v << 1 == 0; }
inline bool denormal(uint32_t v) { return !zero(v) && !(v & 0x7F800000); }
inline bool normal(uint32_t v) { return (v >> 23 & 0xFF) - 1 < 254; }

enum Op { ADD, SUB, MUL, DIV, SQRT, MIN, MAX };
uint32_t exact(Op op, uint32_t a, uint32_t b, Env& e);  // works for everything. SQRT: of b

// The usual case, with the floating point of this processor: a double holds the exact result or is close enough to round it again
template <Op op> inline uint32_t calculate(uint32_t a, uint32_t b, Env& e) {
    if constexpr (op == MIN || op == MAX) return exact(op, a, b, e);
    if (e.rounding != NEAREST || !(normal(b) || (zero(b) && op != DIV)) || (op != SQRT && !normal(a) && !zero(a))) return exact(op, a, b, e);
    const double x = number(a), y = number(b);
    double d = 0;
    bool inexact = false;
    if constexpr (op == ADD || op == SUB) {
        const double z = op == SUB ? -y : y;
        d = x + z;
        const double part = d - x;
        inexact = (x - (d - part)) + (z - part) != 0;
    } else if constexpr (op == MUL) d = x * y;
    else if constexpr (op == DIV) d = x / y;
    else {
        if (b >> 31) return exact(op, a, b, e);
        d = std::sqrt(y);
    }
    const double size = std::fabs(d);
    if (d != 0 && !(size >= 0x1p-126 && size < 0x1p127)) return exact(op, a, b, e);
    const float r = float(d);
    if constexpr (op == DIV) inexact = double(r) * y != x;
    else if constexpr (op == SQRT) inexact = double(r) * double(r) != y;
    else inexact = inexact || double(r) != d;
    if (inexact) e.raised |= PE;
    return bits(r);
}

enum Order { LESS, EQUAL, GREATER, UNORDERED };
Order compare(uint32_t a, uint32_t b, bool quiet, Env& e);  // quiet: only signalling NaNs are an error
uint32_t from_integer(int32_t v, Env& e);
int32_t to_integer(uint32_t a, int rounding, Env& e);
uint32_t reciprocal(uint32_t a);       // RCPPS
uint32_t reciprocal_root(uint32_t a);  // RSQRTPS

}  // namespace emu::f32
