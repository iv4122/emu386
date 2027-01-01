#include "float32.h"

#include <utility>

namespace emu::f32 {
namespace {

struct Parts { bool sign; int exponent; uint64_t m; };  // value = m * 2^exponent
Parts split(uint32_t v) {
    const int e = v >> 23 & 0xFF;
    const uint64_t m = v & 0x7FFFFF;
    return {bool(v >> 31), (e ? e : 1) - 150, e ? m | 0x800000 : m};
}
uint32_t infinite(bool sign) { return uint32_t(sign) << 31 | 0x7F800000; }

// Rounds m * 2^exponent. The lowest bit of m may stand for everything that was lost behind it.
uint32_t round(bool sign, int exponent, uint64_t m, Env& e) {
    if (!m) return uint32_t(sign) << 31;
    const int up = __builtin_clzll(m);
    m <<= up;
    exponent -= up;
    int top = exponent + 63;  // exponent of the leading 1
    const auto cut = [&](int keep, bool& inexact) {  // keeps so many bits of m, rounded
        const uint64_t rest = keep <= 0 ? m : m << keep, half = 1ull << 63;
        uint64_t v = keep <= 0 ? 0 : m >> (64 - keep);
        inexact = rest != 0;
        bool more;
        if (e.rounding == NEAREST) more = keep < 0 ? false : rest > half || (rest == half && v & 1);
        else more = inexact && e.rounding == (sign ? DOWN : UP);
        return v + more;
    };
    bool inexact = false;
    uint64_t v = cut(24, inexact);
    if (v >> 24) { v >>= 1; top++; }
    if (top < -126) {  // too small, also after rounding
        if (e.report_under) { e.raised |= UE | (inexact ? PE : 0); return 0; }
        if (e.flush) { e.raised |= UE | PE; return uint32_t(sign) << 31; }
        v = cut(exponent + 63 + 150, inexact);  // 24 bits for a top of -126, one less for each step down
        if (inexact) e.raised |= UE | PE;
        return uint32_t(sign) << 31 | uint32_t(v);
    }
    if (top > 127) {
        e.raised |= OE | (inexact || !e.report_over ? PE : 0);
        const bool away = e.rounding == NEAREST || e.rounding == (sign ? DOWN : UP);
        return away ? infinite(sign) : uint32_t(sign) << 31 | 0x7F7FFFFF;
    }
    if (inexact) e.raised |= PE;
    return uint32_t(sign) << 31 | uint32_t(top + 127) << 23 | (uint32_t(v) & 0x7FFFFF);
}

uint64_t root(uint64_t v, bool& exact) {
    uint64_t r = 0;
    for (uint64_t bit = 1ull << 31; bit; bit >>= 1)
        if ((r | bit) * (r | bit) <= v) r |= bit;
    exact = r * r == v;
    return r;
}

}  // namespace

uint32_t exact(Op op, uint32_t a, uint32_t b, Env& e) {
    if (op == SQRT) a = b;
    if (op == MIN || op == MAX) {
        if (nan(a) || nan(b)) { e.raised |= IE; return b; }
        if (denormal(a) || denormal(b)) e.raised |= DE;
        const float x = number(a), y = number(b);
        return (op == MIN ? x < y : x > y) ? a : b;
    }
    if (nan(a) || nan(b)) {
        if (signalling(a) || signalling(b)) e.raised |= IE;
        return (nan(a) ? a : b) | 0x400000;
    }
    const auto invalid = [&] { e.raised |= IE; return kIndefinite; };
    const auto infinity = [](uint32_t v) { return v << 1 == 0xFF000000u; };
    Parts x = split(a), y = split(b);
    if (op == SQRT) {
        if (zero(a)) return a;
        if (x.sign) return invalid();
        if (denormal(a)) e.raised |= DE;
        if (infinity(a)) return a;
        // An even exponent and a number of 62 or 63 bits, whose root has 31 or 32
        const int up = __builtin_clzll(x.m) - 1;
        uint64_t m = x.m << up;
        int exponent = x.exponent - up;
        if (exponent & 1) { m >>= 1; exponent++; }  // the lowest bits are 0
        bool whole;
        const uint64_t r = root(m, whole);
        return round(false, exponent / 2 - 1, r << 1 | !whole, e);
    }
    const bool sign = op == SUB ? !y.sign : y.sign;
    if (op == ADD || op == SUB) {
        if (infinity(a) && infinity(b) && x.sign != sign) return invalid();
        if (denormal(a) || denormal(b)) e.raised |= DE;
        if (infinity(a)) return a;
        if (infinity(b)) return infinite(sign);
        y.sign = sign;
        if (zero(a) && zero(b)) return uint32_t(x.sign == y.sign ? x.sign : e.rounding == DOWN) << 31;
        if (x.exponent < y.exponent) std::swap(x, y);
        // The larger one moves up by 32 bits, the other one down from there
        const int distance = x.exponent - y.exponent;
        uint64_t big = x.m << 32, small = y.m << 32;
        small = distance > 62 ? small != 0 : small >> distance | ((small & ((1ull << distance) - 1)) != 0);
        if (x.sign == y.sign) return round(x.sign, x.exponent - 32, big + small, e);
        if (big == small) return uint32_t(e.rounding == DOWN) << 31;
        const bool other = small > big;
        return round(x.sign != other, x.exponent - 32, other ? small - big : big - small, e);
    }
    const bool result = x.sign != y.sign;
    if (op == MUL) {
        if ((infinity(a) && zero(b)) || (zero(a) && infinity(b))) return invalid();
        if (denormal(a) || denormal(b)) e.raised |= DE;
        if (infinity(a) || infinity(b)) return infinite(result);
        return round(result, x.exponent + y.exponent, x.m * y.m, e);
    }
    if ((infinity(a) && infinity(b)) || (zero(a) && zero(b))) return invalid();
    if (infinity(a)) { if (denormal(b)) e.raised |= DE; return infinite(result); }
    if (zero(b)) { e.raised |= ZE; return infinite(result); }
    if (denormal(a) || denormal(b)) e.raised |= DE;
    if (infinity(b) || zero(a)) return uint32_t(result) << 31;
    const int up = __builtin_clzll(x.m), down = __builtin_clzll(y.m) - 32;
    const uint64_t n = x.m << up, d = y.m << down;
    return round(result, x.exponent - up - (y.exponent - down) - 1, n / d << 1 | (n % d != 0), e);
}

Order compare(uint32_t a, uint32_t b, bool quiet, Env& e) {
    if (nan(a) || nan(b)) {
        if (!quiet || signalling(a) || signalling(b)) e.raised |= IE;
        return UNORDERED;
    }
    if (denormal(a) || denormal(b)) e.raised |= DE;
    const float x = number(a), y = number(b);
    return x < y ? LESS : x > y ? GREATER : EQUAL;
}

uint32_t from_integer(int32_t v, Env& e) { return round(v < 0, 0, v < 0 ? 0ull - uint64_t(int64_t(v)) : uint64_t(v), e); }

int32_t to_integer(uint32_t a, int rounding, Env& e) {
    const Parts x = split(a);
    const auto invalid = [&] { e.raised |= IE; return int32_t(0x80000000); };
    if (nan(a) || x.exponent > 8) return invalid();
    uint64_t v = x.m;
    bool inexact = false;
    if (x.exponent >= 0) v <<= x.exponent;
    else {
        const int down = x.exponent < -40 ? 40 : -x.exponent;
        const uint64_t rest = v & ((1ull << down) - 1), half = 1ull << (down - 1);
        v >>= down;
        inexact = rest != 0;
        if (rounding == NEAREST ? rest > half || (rest == half && v & 1) : inexact && rounding == (x.sign ? DOWN : UP)) v++;
    }
    if (v > (x.sign ? 0x80000000ull : 0x7FFFFFFFull)) return invalid();
    if (inexact) e.raised |= PE;
    return int32_t(x.sign ? 0u - uint32_t(v) : uint32_t(v));
}

// Both functions look at the first bits of the number only, and answer with 13 bits for the middle of that interval. Measured: the
// formulas are right for all of them. Denormal numbers count as 0, and no result is denormal.
uint32_t reciprocal(uint32_t a) {
    const uint32_t sign = a & 0x80000000, e = a >> 23 & 0xFF, m = a & 0x7FFFFF;
    if (nan(a)) return a | 0x400000;
    if (e == 0) return sign | 0x7F800000;
    if (e >= 253) return sign;
    const uint32_t d = 2 * (2048 + (m >> 12)) + 1, v = ((8192u * 2048 * 4) / d + 1) / 2;  // 4097 to 8190
    return sign | (253 - e) << 23 | (v - 4096) << 11;
}
uint32_t reciprocal_root(uint32_t a) {
    const uint32_t sign = a & 0x80000000, e = a >> 23 & 0xFF, m = a & 0x7FFFFF;
    if (nan(a)) return a | 0x400000;
    if (e == 0) return sign | 0x7F800000;
    if (sign) return kIndefinite;
    if (e == 255) return 0;
    // 8192 / sqrt(x) for 1 <= x < 4, rounded: the largest v with (2v - 1)^2 * x <= 4 * 8192^2, and x = (2 * (1024 + m) + 1) / 2048 or twice that
    const bool odd = !(e & 1);  // the exponent itself, without 127
    const uint64_t x = uint64_t(2 * (1024 + (m >> 13)) + 1) << odd, most = 4ull * 8192 * 8192 * 2048;
    uint32_t v = 0;
    for (uint32_t bit = 4096; bit; bit >>= 1) {
        const uint64_t k = 2 * uint64_t(v | bit) - 1;
        if (k * k * x <= most) v |= bit;
    }
    return (379 + odd - e) / 2 << 23 | (v - 4096) << 11;
}

}  // namespace emu::f32
