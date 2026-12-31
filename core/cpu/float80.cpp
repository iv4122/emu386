#include "float80.h"

#include <algorithm>

namespace emu::f80 {
namespace {

using u64 = uint64_t;
using u128 = unsigned __int128;
constexpr int kBias = 16383;
constexpr u64 kTop = 1ull << 63, kQuiet = 1ull << 62;
constexpr u128 kTop128 = u128(1) << 127;

constexpr u128 wide(u64 hi, u64 lo) { return u128(hi) << 64 | lo; }
int zeros(u64 v) { return __builtin_clzll(v); }
int zeros(u128 v) { return v >> 64 ? zeros(u64(v >> 64)) : 64 + zeros(u64(v)); }
F80 make(bool sign, int exponent, u64 m) { return {m, uint16_t(sign << 15 | exponent)}; }
F80 infinity(bool sign) { return make(sign, 0x7FFF, kTop); }
F80 zero(bool sign) { return make(sign, 0, 0); }
F80 negated(F80 a, bool yes = true) { return {a.m, uint16_t(a.se ^ (yes << 15))}; }
u128 shift_right_sticky(u128 v, int n) {
    if (n <= 0) return v;
    if (n >= 128) return v != 0;
    return v >> n | ((v << (128 - n)) != 0);
}

// A finite number that is not zero: m has its top bit set, value = m / 2^63 * 2^exp
struct Number { bool sign; int exp; u64 m; };
Number unpack(F80 a) {
    const int z = zeros(a.m);
    return {a.sign(), std::max(a.exponent(), 1) - kBias - z, a.m << z};
}

// A denormal number with its leading 1 set has a normal encoding too, which is what every result gets.
F80 plain(F80 a) { return {a.m, uint16_t(a.se | (a.exponent() == 0 && a.m & kTop))}; }

F80 invalid(Env& e) { e.raised |= IE; return kIndefinite; }

// Handles NaNs and invalid encodings. True: `out` is the result.
bool nan_result(F80 a, F80 b, Env& e, F80& out) {
    const Kind ka = kind(a), kb = kind(b);
    if (ka == UNSUPPORTED || kb == UNSUPPORTED) { out = invalid(e); return true; }
    const bool na = ka == NOT_A_NUMBER, nb = kb == NOT_A_NUMBER;
    if (!na && !nb) return false;
    const bool sa = na && !(a.m & kQuiet), sb = nb && !(b.m & kQuiet);
    if (sa || sb) e.raised |= IE;
    const F80 qa{a.m | kQuiet, a.se}, qb{b.m | kQuiet, b.se};
    if (!nb) out = qa;
    else if (!na) out = qb;
    else if (sa != sb) out = sa ? qb : qa;  // the one that was quiet to begin with
    else if (a.m != b.m) out = a.m > b.m ? qa : qb;
    else out = a.se < b.se ? qa : qb;
    return true;
}
// Reports a denormal operand. True: stop here, the exception is not masked.
bool denormal(F80 a, F80 b, Env& e) {
    if (kind(a) == DENORMAL || kind(b) == DENORMAL || e.denormal_operand) e.raised |= DE;
    return e.stopped();
}

struct Rounded { u128 sig; bool carry, inexact, up; };
// Keeps the top `bits` bits of a 128-bit significand.
Rounded round_top(u128 sig, int bits, bool sign, int mode) {
    const u128 unit = u128(1) << (128 - bits), rest = sig & (unit - 1), half = unit >> 1;
    Rounded r{sig - rest, false, rest != 0, false};
    r.up = mode == NEAREST ? rest > half || (rest == half && sig & unit) : mode == UP ? rest && !sign : mode == DOWN && rest && sign;
    if (r.up) {
        r.sig += unit;
        r.carry = r.sig < unit;
        if (r.carry) r.sig = kTop128;
    }
    return r;
}

// Rounds sig / 2^127 * 2^exp (top bit of sig set, bit 0 sticky) to a number with `bits` bits and exponents min..max.
// Returns the significand on top of a 128-bit number; `exp` becomes the final exponent, min - 1 for a denormal result.
// `scale`: what an unmasked overflow or underflow adds to the exponent. 0: such a result is not delivered at all.
u128 round_number(bool sign, int& exp, u128 sig, int bits, int min, int max, int scale, Env& e, bool& infinite) {
    infinite = false;
    Rounded r = round_top(sig, bits, sign, e.rounding);
    if (exp + r.carry < min) {
        if (!(e.masked & UE)) {
            e.raised |= UE;
            exp += r.carry + scale;
        } else {
            r = round_top(shift_right_sticky(sig, min - exp), bits, sign, e.rounding);
            if (r.inexact) e.raised |= UE;
            exp = r.sig & kTop128 ? min : min - 1;
        }
    } else {
        exp += r.carry;
        if (exp > max) {
            e.raised |= OE;
            if (!(e.masked & OE)) exp -= scale;
            else {
                infinite = e.rounding == NEAREST || e.rounding == (sign ? DOWN : UP);
                e.raised |= PE;
                e.up = infinite;
                exp = max;
                return infinite ? kTop128 : ~u128(0) << (128 - bits);
            }
        }
    }
    if (r.inexact) e.raised |= PE;
    e.up = r.up;
    return r.sig;
}

F80 finish(bool sign, int exp, u128 sig, Env& e, int bits = 64) {
    bool infinite;
    const u128 r = round_number(sign, exp, sig, bits, 1 - kBias, kBias, 24576, e, infinite);
    if (infinite) return infinity(sign);
    if (exp > kBias || exp < -kBias) {  // even after the correction: only FSCALE can do that
        e.raised |= PE;
        e.up = exp > 0;
        return exp > 0 ? infinity(sign) : zero(sign);
    }
    return make(sign, exp + kBias, u64(r >> 64));
}

// --- numbers with a 128-bit significand, for the transcendental functions

struct Long { bool sign; int exp; u128 m; };  // m / 2^127 * 2^exp. m is 0 or has its top bit set

u128 mul_high(u128 a, u128 b) {
    const u64 ah = u64(a >> 64), al = u64(a), bh = u64(b >> 64), bl = u64(b);
    const u128 mid1 = u128(ah) * bl, mid2 = u128(al) * bh, low = (u128(al) * bl >> 64) + u64(mid1) + u64(mid2);
    return u128(ah) * bh + (mid1 >> 64) + (mid2 >> 64) + (low >> 64);
}
Long normal(bool sign, int exp, u128 m) {
    if (!m) return {sign, 0, 0};
    const int z = zeros(m);
    return {sign, exp - z, m << z};
}
Long widen(const Number& n) { return {n.sign, n.exp, u128(n.m) << 64}; }
Long operator*(const Long& a, const Long& b) { return normal(a.sign != b.sign, a.exp + b.exp + 1, mul_high(a.m, b.m)); }
Long operator-(const Long& a) { return {!a.sign, a.exp, a.m}; }
Long operator+(Long a, Long b) {
    if (!a.m) return b;
    if (!b.m) return a;
    if (a.exp < b.exp || (a.exp == b.exp && a.m < b.m)) std::swap(a, b);
    const int d = a.exp - b.exp;
    const u128 x = a.m >> 1, y = d > 126 ? 0 : b.m >> 1 >> d;
    return normal(a.sign, a.exp + 1, a.sign == b.sign ? x + y : x - y);
}
Long operator/(const Long& a, const Long& b) {
    u128 rest = a.m, q = 0;
    int exp = a.exp - b.exp;
    bool carry = false;
    if (rest < b.m) { exp--; carry = rest >> 127; rest <<= 1; }
    for (int n = 0; n < 128; n++) {
        q <<= 1;
        if (carry || rest >= b.m) { rest -= b.m; q |= 1; }
        carry = rest >> 127;
        rest <<= 1;
    }
    return normal(a.sign != b.sign, exp, q);
}
F80 finish(const Long& v, Env& e) {  // never exact
    if (!v.m) return zero(v.sign);
    return finish(v.sign, v.exp, v.m | 1, e);
}

// Fixed point with 126 bits after the point, for series whose sums stay below 4.
constexpr u128 kUnit = u128(1) << 126;
u128 fixed_mul(u128 a, u128 b) { return mul_high(a, b) << 2; }
u128 to_fixed(const Long& v) { return v.exp < -126 ? 0 : v.m >> (1 - v.exp); }  // for v < 2
Long from_fixed(u128 v) { return normal(false, 1, v); }

const Long kPi{false, 1, wide(0xC90FDAA22168C234, 0xC4C6628B80DC1CD1)}, kHalfPi{false, 0, kPi.m};
const Long kLn2{false, -1, wide(0xB17217F7D1CF79AB, 0xC9E3B39803F2F6AF)};
const Long kTwoOverLn2{false, 1, wide(0xB8AA3B295C17F0BB, 0xBE87FED0691D3E89)};
const Long kAtan[33] = {  // atan(n / 32)
    {false, 0, 0},
    {false, -6, wide(0xFFEAADDD4BB12542, 0x779D776DDA8C6214)}, {false, -5, wide(0xFFAADDB967EF4E36, 0xCB2792DC0E2E0D51)},
    {false, -4, wide(0xBF70C13017887460, 0x93567E784CF83676)}, {false, -4, wide(0xFEADD4D5617B6E32, 0xC897989F3E888EF8)},
    {false, -3, wide(0x9EB77746331362C3, 0x47619D250360FE85)}, {false, -3, wide(0xBDCBDA5E72D81134, 0x7B0B4F881C9C7488)},
    {false, -3, wide(0xDC86BA9493051022, 0xF621A5C1CB552F03)}, {false, -3, wide(0xFADBAFC96406EB15, 0x6DC79EF5F7A217E6)},
    {false, -2, wide(0x8C5FAD185F8BC130, 0xCA4748B1BF88298D)}, {false, -2, wide(0x9B13B9B83F5E5E69, 0xC5ABB498D27AF328)},
    {false, -2, wide(0xA9856CCA8E6A4EDA, 0x99B7F77BF7D9E8C1)}, {false, -2, wide(0xB7B0CA0F26F78473, 0x8AA32122DCFE4483)},
    {false, -2, wide(0xC59269CA50D92B6D, 0xA1746E91F50A28DE)}, {false, -2, wide(0xD327761E611FE5B6, 0x427C95E9001E7136)},
    {false, -2, wide(0xE06DA64A764F7C67, 0xC631ED96798CB804)}, {false, -2, wide(0xED63382B0DDA7B45, 0x6FE445ECBC3A8D03)},
    {false, -2, wide(0xFA06E85AA0A0BE5C, 0x66D23C7D5DC8ECC2)}, {false, -1, wide(0x832BF4A6D9867E2A, 0x4B6A09CB61A515C1)},
    {false, -1, wide(0x892AECDFDE9547B5, 0x094478FC472B4AFC)}, {false, -1, wide(0x8F005D5EF7F59F9B, 0x5C835E1665C43748)},
    {false, -1, wide(0x94AC72C9847186F6, 0x18C4F393F78A32F9)}, {false, -1, wide(0x9A2F80E671BDDA20, 0x4226F8E2204FF3BD)},
    {false, -1, wide(0x9F89FDC4F4B7A1EC, 0xF8B492644F0701E0)}, {false, -1, wide(0xA4BC7D1934F70924, 0x19A87F2A457DAC9F)},
    {false, -1, wide(0xA9C7ABDC4830F5C8, 0x916A84B5BE7933F6)}, {false, -1, wide(0xAEAC4C38B4D8C080, 0x14725E2F3E52070A)},
    {false, -1, wide(0xB36B31C91F043691, 0x590141744462F93A)}, {false, -1, wide(0xB8053E2BC2319E73, 0xCB2DA55210A4443D)},
    {false, -1, wide(0xBC7B5DEAE98AF280, 0xD4113006E80FB290)}, {false, -1, wide(0xC0CE85B8AC526640, 0x89DD62C46E92FA25)},
    {false, -1, wide(0xC4FFAFFABF8FBD54, 0x8CB43D10BC9E0221)}, {false, -1, wide(0xC90FDAA22168C234, 0xC4C6628B80DC1CD1)}
};

// Below 2^kTiny the first correction of sin, tan and atan is too small to compute, but its direction still decides
// how the result is rounded.
constexpr int kTiny = -60;
Long just_below(const Long& v) { return {v.sign, v.exp - (v.m == kTop128), v.m == kTop128 ? ~u128(0) : v.m - 1}; }

// Both work for 0 <= z <= 0.62, with z = x * x. sin(x) = x * sin_part(z)
u128 sin_part(u128 z) {
    u128 t = kUnit;
    for (int n = 17; n > 0; n--) t = kUnit - fixed_mul(z, t) / unsigned(2 * n * (2 * n + 1));
    return t;
}
u128 cos_part(u128 z) {
    u128 t = kUnit;
    for (int n = 17; n > 0; n--) t = kUnit - fixed_mul(z, t) / unsigned(2 * n * (2 * n - 1));
    return t;
}

// Angle = quarter * pi/2 + rest, |rest| <= pi/4. The processor uses pi with 66 bits here, and so do we.
bool reduce(const Number& a, int& quarter, Long& rest) {
    constexpr u128 kHalf = wide(3, 0x243F6A8885A308D3);  // pi/2 in units of 2^-65
    quarter = 0;
    rest = widen({false, a.exp, a.m});
    if (a.exp > 62) return false;
    if (a.exp < -1 || (a.exp == -1 && a.m <= 0xC90FDAA22168C234)) return true;
    const u128 n = u128(a.m) << (a.exp + 2);
    u128 r = n % kHalf;
    quarter = int(n / kHalf & 3);
    const bool over = r > kHalf / 2;
    if (over) { r = kHalf - r; quarter = (quarter + 1) & 3; }
    rest = normal(over, 127 - 65, r);
    return true;
}
void sin_cos_reduced(const Long& x, Long& sin, Long& cos) {
    if (x.exp < kTiny) {
        sin = just_below(x);
        cos = {false, -1, ~u128(0)};
        return;
    }
    const u128 z = to_fixed(x * x);
    sin = x * from_fixed(sin_part(z));
    cos = from_fixed(cos_part(z));
}

// log2(x) for x = m * 2^exp. Exact if x is a power of two.
Long log2(const Number& x, bool& exact) {
    int exp = x.exp;
    u64 m = x.m;
    exact = m == kTop;
    if (exact) return normal(exp < 0, 127, u128(unsigned(exp < 0 ? -exp : exp)));
    const bool above = m > 0xB504F333F9DE6484;  // more than the root of 2: use m / 2, a little below 1
    if (above) exp++;
    // s = (m - 1) / (m + 1), log(m) = 2 atanh(s)
    const u128 one = above ? u128(1) << 64 : u128(kTop), v = m;
    const Long s = normal(above, 0, above ? one - v : v - one) / normal(false, 0, one + v);
    const u128 z = to_fixed(s * s);
    u128 t = kUnit / 59;
    for (int n = 57; n > 0; n -= 2) t = kUnit / unsigned(n) + fixed_mul(z, t);
    const Long part = s * from_fixed(t) * kTwoOverLn2;
    return normal(exp < 0, 127, u128(unsigned(exp < 0 ? -exp : exp))) + part;
}

}  // namespace

Kind kind(F80 a) {
    if (a.exponent() == 0) return a.m ? DENORMAL : ZERO;
    if (!(a.m & kTop)) return UNSUPPORTED;
    if (a.exponent() == 0x7FFF) return a.m == kTop ? INFINITE : NOT_A_NUMBER;
    return NORMAL;
}

// --- arithmetic

F80 add(F80 a, F80 b, bool subtract, Env& e) {
    F80 out;
    if (nan_result(a, b, e, out)) return out;
    b = negated(b, subtract);
    const Kind ka = kind(a), kb = kind(b);
    if (ka == INFINITE && kb == INFINITE && a.sign() != b.sign()) return invalid(e);
    if (denormal(a, b, e)) return a;
    if (ka == INFINITE) return a;
    if (kb == INFINITE) return b;
    if (ka == ZERO && kb == ZERO) return a.sign() == b.sign() ? a : zero(e.rounding == DOWN);
    if (ka == ZERO || kb == ZERO) {
        const Number n = unpack(ka == ZERO ? b : a);
        return finish(n.sign, n.exp, u128(n.m) << 64, e, e.precision);
    }
    Number x = unpack(a), y = unpack(b);
    if (x.exp < y.exp || (x.exp == y.exp && x.m < y.m)) std::swap(x, y);
    const u128 p = u128(x.m) << 63, q = shift_right_sticky(u128(y.m) << 63, x.exp - y.exp), sum = x.sign == y.sign ? p + q : p - q;
    if (!sum) return zero(e.rounding == DOWN);
    const int z = zeros(sum);
    return finish(x.sign, x.exp + 1 - z, sum << z, e, e.precision);
}

F80 mul(F80 a, F80 b, Env& e) {
    F80 out;
    if (nan_result(a, b, e, out)) return out;
    const Kind ka = kind(a), kb = kind(b);
    const bool sign = a.sign() != b.sign();
    if ((ka == INFINITE && kb == ZERO) || (ka == ZERO && kb == INFINITE)) return invalid(e);
    if (denormal(a, b, e)) return a;
    if (ka == INFINITE || kb == INFINITE) return infinity(sign);
    if (ka == ZERO || kb == ZERO) return zero(sign);
    const Number x = unpack(a), y = unpack(b);
    const u128 p = u128(x.m) * y.m;
    const int z = zeros(p);
    return finish(sign, x.exp + y.exp + 1 - z, p << z, e, e.precision);
}

F80 div(F80 a, F80 b, Env& e) {
    F80 out;
    if (nan_result(a, b, e, out)) return out;
    const Kind ka = kind(a), kb = kind(b);
    const bool sign = a.sign() != b.sign();
    if ((ka == INFINITE && kb == INFINITE) || (ka == ZERO && kb == ZERO)) return invalid(e);
    if (kb == ZERO && ka != INFINITE) { e.raised |= ZE; return infinity(sign); }
    if (denormal(a, b, e)) return a;
    if (ka == INFINITE) return infinity(sign);
    if (ka == ZERO || kb == INFINITE) return zero(sign);
    const Number x = unpack(a), y = unpack(b);
    const bool less = x.m < y.m;
    const u128 n = u128(x.m) << (less ? 64 : 63);
    const u64 q = u64(n / y.m), r = u64(n % y.m);
    const u128 rest = u128(r) << 64;
    return finish(sign, x.exp - y.exp - less, u128(q) << 64 | u64(rest / y.m) | (rest % y.m != 0), e, e.precision);
}

F80 sqrt(F80 a, Env& e) {
    F80 out;
    if (nan_result(a, a, e, out)) return out;
    if (kind(a) == ZERO) return a;
    if (a.sign()) return invalid(e);
    if (denormal(a, a, e) || kind(a) == INFINITE) return a;
    const Number x = unpack(a);
    const u128 n = u128(x.m) << (x.exp & 1 ? 64 : 63);  // the root of this has 64 bits
    u128 rest = 0, root = 0;
    for (int at = 126; at >= 0; at -= 2) {
        rest = rest << 2 | (n >> at & 3);
        root <<= 1;
        if (rest > root << 1) { rest -= root << 1 | 1; root |= 1; }
    }
    const u64 tail = !rest ? 0 : rest <= root ? 1ull << 62 : 3ull << 62;  // below or above one half, never equal
    return finish(false, x.exp >> 1, root << 64 | tail, e, e.precision);
}

F80 round_to_integer(F80 a, Env& e) {
    F80 out;
    if (nan_result(a, a, e, out)) return out;
    if (denormal(a, a, e) || kind(a) == ZERO || kind(a) == INFINITE) return a;
    const Number x = unpack(a);
    if (x.exp >= 63) return a;
    u128 v = shift_right_sticky(u128(x.m) << 63, 63 - x.exp);  // 63 bits after the point
    const u128 unit = u128(1) << 63, rest = v & (unit - 1), half = unit >> 1;
    const bool up = e.rounding == NEAREST ? rest > half || (rest == half && v & unit) : e.rounding == UP ? rest && !x.sign : e.rounding == DOWN && rest && x.sign;
    if (rest) e.raised |= PE;
    e.up = up;
    v = (v >> 63) + up;
    if (!v) return zero(x.sign);
    const int z = zeros(u64(v));
    return make(x.sign, kBias + 63 - z, u64(v) << z);
}

F80 scale(F80 a, F80 by, Env& e) {
    F80 out;
    if (nan_result(a, by, e, out)) return out;
    const Kind ka = kind(a), kb = kind(by);
    if (kb == INFINITE && ((ka == INFINITE && by.sign()) || (ka == ZERO && !by.sign()))) return invalid(e);
    if (denormal(a, by, e)) return a;
    if (kb == INFINITE) return by.sign() ? zero(a.sign()) : infinity(a.sign());
    if (ka == ZERO || ka == INFINITE || kb == ZERO) return plain(a);
    const Number n = unpack(a), s = unpack(by);
    int steps = s.exp < 0 ? 0 : s.exp > 16 ? 0x10000 : int(s.m >> (63 - s.exp));
    return finish(n.sign, n.exp + (s.sign ? -steps : steps), u128(n.m) << 64, e);
}

F80 extract(F80 a, F80& exponent, Env& e) {
    F80 out;
    if (nan_result(a, a, e, out)) return exponent = out;
    if (kind(a) == INFINITE) { exponent = infinity(false); return a; }
    if (kind(a) == ZERO) { e.raised |= ZE; exponent = infinity(true); return a; }
    if (denormal(a, a, e)) return a;
    const Number n = unpack(a);
    exponent = from_integer(n.exp);
    return make(n.sign, kBias, n.m);
}

F80 remainder(F80 a, F80 b, bool nearest, int& quotient, Env& e) {
    F80 out;
    quotient = kNoQuotient;
    if (nan_result(a, b, e, out)) return out;
    const Kind ka = kind(a), kb = kind(b);
    if (ka == INFINITE || kb == ZERO) return invalid(e);
    if (denormal(a, b, e)) return a;
    quotient = 0;
    if (ka == ZERO) return a;
    if (kb == INFINITE) return plain(a);
    const Number x = unpack(a);
    const Number y = unpack(b);
    const int d = x.exp - y.exp;
    if (d < -1 || (d < 0 && !nearest)) return finish(x.sign, x.exp, u128(x.m) << 64, e);
    // A large difference is reduced in steps of 32 to 63 bits per instruction.
    const int bits = d < 64 ? d : 32 + d % 32;
    u128 rest = x.m;
    u64 q = 0;
    int exp = y.exp;
    if (d < 0) exp = x.exp;  // half of y may still be less than x: handled below
    else {
        for (int n = bits; n >= 0; n--) {
            q <<= 1;
            if (rest >= y.m) { rest -= y.m; q |= 1; }
            if (n) rest <<= 1;
        }
        exp = d < 64 ? y.exp : x.exp - bits;
    }
    bool sign = x.sign;
    if (d >= 64) quotient = kUnfinished;
    else {
        if (nearest) {
            const u128 size = d < 0 ? u128(y.m) << 1 : y.m;  // y in units of the rest
            if (rest * 2 > size || (rest * 2 == size && q & 1)) { rest = size - rest; sign = !sign; q++; }
        }
        quotient = int(q & 7);
    }
    if (!rest) return zero(x.sign);
    const int z = zeros(rest);
    return finish(sign, exp + 64 - z, rest << z, e);
}

Order compare(F80 a, F80 b, bool quiet, Env& e) {
    const Kind ka = kind(a), kb = kind(b);
    if (ka >= NOT_A_NUMBER || kb >= NOT_A_NUMBER) {
        const bool bad = ka == UNSUPPORTED || kb == UNSUPPORTED || (ka == NOT_A_NUMBER && !(a.m & kQuiet)) || (kb == NOT_A_NUMBER && !(b.m & kQuiet));
        if (!quiet || bad) e.raised |= IE;
        return UNORDERED;
    }
    denormal(a, b, e);
    if (ka == ZERO && kb == ZERO) return EQUAL;
    if (a.sign() != b.sign()) return a.sign() ? LESS : GREATER;
    if (a.se == b.se && a.m == b.m) return EQUAL;
    // A denormal with its top bit set equals the number with exponent 1.
    const int ea = std::max(a.exponent(), 1), eb = std::max(b.exponent(), 1);
    if (ea == eb && a.m == b.m) return EQUAL;
    return (ea != eb ? ea < eb : a.m < b.m) != a.sign() ? LESS : GREATER;
}

// --- conversions

static F80 from_format(bool sign, int exponent, u64 fraction, int bits, int bias, bool load, Env& e) {  // fraction at the top of 63 bits
    const int last = (1 << bits) - 1;
    if (exponent == last) {
        if (!fraction) return infinity(sign);
        F80 a = make(sign, 0x7FFF, kTop | fraction);
        if (load && !(a.m & kQuiet)) { e.raised |= IE; a.m |= kQuiet; }
        return a;
    }
    if (!exponent) {
        if (!fraction) return zero(sign);
        if (load) e.raised |= DE;
        else e.denormal_operand = true;
        const int z = zeros(fraction);
        return make(sign, kBias - bias + 1 - z, fraction << z);
    }
    return make(sign, exponent - bias + kBias, kTop | fraction);
}
F80 from_float(uint32_t v, bool load, Env& e) { return from_format(v >> 31, v >> 23 & 0xFF, u64(v & 0x7FFFFF) << 40, 8, 127, load, e); }
F80 from_double(uint64_t v, bool load, Env& e) { return from_format(v >> 63, v >> 52 & 0x7FF, (v & 0xFFFFFFFFFFFFF) << 11, 11, 1023, load, e); }

F80 from_integer(int64_t v) {
    if (!v) return kZero;
    const u64 m = v < 0 ? 0 - u64(v) : u64(v);
    const int z = zeros(m);
    return make(v < 0, kBias + 63 - z, m << z);
}

uint64_t to_format(F80 a, int bits, Env& e) {
    const bool wide_format = bits == 64;
    const int precision = wide_format ? 53 : 24, bias = wide_format ? 1023 : 127, all = wide_format ? 0x7FF : 0xFF;
    const u64 sign = u64(a.sign()) << (bits - 1);
    auto pack = [&](int exponent, u64 m) { return sign | u64(exponent) << (precision - 1) | (m & ~kTop) >> (64 - precision); };
    const Kind k = kind(a);
    if (k == UNSUPPORTED) e.raised |= IE;
    if (k == UNSUPPORTED) return u64(1) << (bits - 1) | u64(all) << (precision - 1) | u64(1) << (precision - 2);
    if (k == NOT_A_NUMBER) {
        if (!(a.m & kQuiet)) e.raised |= IE;
        return pack(all, a.m | kQuiet);
    }
    if (k == INFINITE) return pack(all, kTop);
    if (k == ZERO) return sign;
    const Number n = unpack(a);
    int exp = n.exp;
    bool infinite;
    const u128 r = round_number(n.sign, exp, u128(n.m) << 64, precision, 1 - bias, bias, 0, e, infinite);
    if (infinite) return pack(all, kTop);
    if (exp > bias || exp < -bias) return 0;  // not delivered
    return pack(exp + bias, u64(r >> 64));
}

int64_t to_integer(F80 a, int bits, Env& e) {
    const int64_t indefinite = int64_t(~0ull << (bits - 1));
    const Kind k = kind(a);
    if (k == ZERO) return 0;
    if (k >= INFINITE || a.exponent() > kBias + 63) { e.raised |= IE; return indefinite; }
    Env inner = e;
    inner.masked = 0x3F;
    const F80 r = round_to_integer(a, inner);
    if (kind(r) == ZERO) {
        e.raised |= inner.raised & PE;
        return 0;
    }
    const int shift = 63 - (r.exponent() - kBias);
    const u64 limit = (u64(1) << (bits - 1)) - !r.sign(), m = shift < 0 ? ~0ull : r.m >> shift;
    if (shift < 0 || m > limit) { e.raised |= IE; return indefinite; }
    e.raised |= inner.raised & PE;
    e.up = inner.up;
    return r.sign() ? int64_t(0 - m) : int64_t(m);
}

F80 from_decimal(const uint8_t (&bcd)[10]) {
    int64_t v = 0;
    for (int n = 8; n >= 0; n--) v = v * 100 + (bcd[n] >> 4) * 10 + (bcd[n] & 15);
    F80 a = from_integer(v);
    a.se = uint16_t((a.se & 0x7FFF) | (bcd[9] & 0x80) << 8);
    return a;
}

void to_decimal(F80 a, uint8_t (&bcd)[10], Env& e) {
    constexpr int64_t kLimit = 999999999999999999;
    Env inner = e;
    const int64_t v = to_integer(a, 64, inner), size = v < 0 ? int64_t(0 - u64(v)) : v;  // the smallest number stays negative
    if (inner.raised & IE || size < 0 || size > kLimit) {
        e.raised |= IE;
        for (uint8_t& b : bcd) b = 0;
        bcd[7] = 0xC0;
        bcd[8] = bcd[9] = 0xFF;
        return;
    }
    e = inner;
    u64 rest = u64(size);
    for (int n = 0; n < 9; n++, rest /= 100) bcd[n] = uint8_t(rest / 10 % 10 << 4 | rest % 10);
    bcd[9] = a.sign() ? 0x80 : 0;
}

// --- transcendental functions

bool sin_cos(F80 a, F80* sin, F80* cos, Env& e) {
    F80 out;
    const Kind k = kind(a);
    if (nan_result(a, a, e, out) || k == INFINITE) {
        if (k == INFINITE) out = invalid(e);
        if (sin) *sin = out;
        if (cos) *cos = out;
        return true;
    }
    if (k == ZERO) {
        if (sin) *sin = a;
        if (cos) *cos = kOne;
        return true;
    }
    const Number n = unpack(a);
    int quarter;
    Long rest;
    if (!reduce(n, quarter, rest)) return false;
    if (denormal(a, a, e)) return true;
    Long s, c;
    sin_cos_reduced(rest, s, c);
    if (quarter & 1) { std::swap(s, c); c.sign = !c.sign; }
    if (quarter & 2) { s.sign = !s.sign; c.sign = !c.sign; }
    s.sign = s.sign != n.sign;
    if (sin) *sin = finish(s, e);
    if (cos) *cos = finish(c, e);  // FSINCOS: C1 describes the cosine
    return true;
}

bool tan(F80 a, F80& out, Env& e) {
    const Kind k = kind(a);
    if (nan_result(a, a, e, out)) return true;
    if (k == INFINITE) { out = invalid(e); return true; }
    if (k == ZERO) { out = a; return true; }
    const Number n = unpack(a);
    int quarter;
    Long rest;
    if (!reduce(n, quarter, rest)) return false;
    if (denormal(a, a, e)) return true;
    Long s, c;
    if (rest.exp < kTiny) {
        s = {rest.sign, rest.exp, rest.m + 1};
        c = {false, 0, kTop128};
    } else sin_cos_reduced(rest, s, c);
    Long t = quarter & 1 ? -(c / s) : s / c;
    t.sign = t.sign != n.sign;
    out = finish(t, e);
    return true;
}

F80 atan2(F80 y, F80 x, Env& e) {
    F80 out;
    if (nan_result(y, x, e, out)) return out;
    if (denormal(y, x, e)) return y;
    const Kind kx = kind(x), ky = kind(y);
    const bool sign = y.sign(), left = x.sign();
    auto angle = [&](Long v) { v.sign = sign; return finish(v, e); };
    if (ky == ZERO || (kx == INFINITE && ky != INFINITE)) return left ? angle(kPi) : zero(sign);
    if (ky == INFINITE && kx == INFINITE) return angle(left ? kPi + -Long{false, -1, kPi.m} : Long{false, -1, kPi.m});
    if (kx == ZERO || ky == INFINITE) return angle(kHalfPi);
    Number a = unpack(y), b = unpack(x);
    a.sign = b.sign = false;
    const bool steep = a.exp > b.exp || (a.exp == b.exp && a.m > b.m);
    if (steep) std::swap(a, b);
    const int d = b.exp - a.exp;  // a <= b
    // atan(a/b) = atan(k/32) + atan((32a - kb) / (32b + ka))
    unsigned k = 0;
    Long t;
    if (d < 7) {
        const u128 big = u128(b.m) << d;
        k = unsigned((u128(a.m) * 64 + big) / (big * 2));
        const u128 p = u128(a.m) * 32, q = big * k;
        t = normal(p < q, 0, p < q ? q - p : p - q);
        if (t.m) t = t / normal(false, 0, big * 32 + u128(a.m) * k);
    } else {
        t = widen(a) / widen(b);
    }
    Long v = t;
    if (t.m && t.exp >= kTiny) {
        const u128 z = to_fixed(t * t);
        u128 s = kUnit / 23;
        for (int n = 21; n > 0; n -= 2) s = kUnit / unsigned(n) - fixed_mul(z, s);
        v = t * from_fixed(s);
    } else if (t.m) {
        v = just_below(t);
    }
    v = kAtan[k] + v;
    if (steep) v = kHalfPi + -v;
    if (left) v = kPi + -v;
    return angle(v);
}

F80 exp2_minus_1(F80 a, Env& e) {
    F80 out;
    if (nan_result(a, a, e, out)) return out;
    if (denormal(a, a, e) || kind(a) == ZERO) return a;
    if (kind(a) == INFINITE) return a.sign() ? negated(kOne) : a;
    const Number n = unpack(a);
    if (n.exp >= 0) {  // 1 and -1 are exact, but the processor never says so. The result outside of them is undefined
        e.raised |= PE;
        return n.m == kTop && n.exp == 0 ? (n.sign ? make(true, kBias - 1, kTop) : kOne) : a;
    }
    const Long y = widen(n) * kLn2;
    if (y.exp < -66) return finish(y, e);
    const u128 v = to_fixed(y);
    u128 t = kUnit;
    for (unsigned k = 34; k > 1; k--) t = n.sign ? kUnit - fixed_mul(v, t) / k : kUnit + fixed_mul(v, t) / k;
    return finish(y * from_fixed(t), e);
}

// Some results are exact, but the processor does not say so.
F80 never_exact(F80 v, Env& e) {
    e.raised |= kind(v) == DENORMAL ? PE | UE : PE;
    return v;
}

F80 y_log2(F80 y, F80 x, Env& e) {
    F80 out;
    if (nan_result(y, x, e, out)) return out;
    const Kind kx = kind(x), ky = kind(y);
    if (kx != ZERO && x.sign()) return invalid(e);
    if (kx == ZERO) {
        if (ky == ZERO) return invalid(e);
        if (ky != INFINITE) e.raised |= ZE;  // not together with a denormal operand
        return infinity(!y.sign());
    }
    if (kx == INFINITE) {
        if (ky == ZERO) return invalid(e);
        if (denormal(y, x, e)) return y;
        return infinity(y.sign());
    }
    const Number n = unpack(x);
    const bool one = n.exp == 0 && n.m == kTop, below = n.exp < 0;
    if (ky == INFINITE) {
        if (one) return invalid(e);
        if (denormal(y, x, e)) return y;
        return infinity(y.sign() != below);
    }
    if (denormal(y, x, e)) return y;
    if (one || ky == ZERO) return zero(y.sign() != below);
    bool exact;
    const Long l = log2(n, exact);
    const Number f = unpack(y);
    if (exact) {  // a whole number times y: may be exact, may need rounding
        const u128 p = u128(f.m) * u64(l.m >> 64);
        const int z = zeros(p);
        return never_exact(finish(f.sign != l.sign, f.exp + l.exp + 1 - z, p << z, e), e);
    }
    return finish(widen(f) * l, e);
}

F80 y_log2_plus_1(F80 y, F80 x, Env& e) {
    F80 out;
    if (nan_result(y, x, e, out)) return out;
    const Kind kx = kind(x), ky = kind(y);
    if (kx == ZERO) {
        if (ky == INFINITE) return invalid(e);
        if (denormal(y, x, e)) return y;
        return zero(y.sign() != x.sign());
    }
    if (kx == INFINITE) {
        if (x.sign() || ky == ZERO) return invalid(e);
        if (denormal(y, x, e)) return y;
        return infinity(y.sign());
    }
    const Number n = unpack(x);
    if (denormal(y, x, e)) return y;
    if (ky == INFINITE) return infinity(y.sign() != n.sign);
    if (ky == ZERO) return zero(y.sign() != n.sign);
    if (n.exp >= 0) {  // more than -1..1 is undefined
        const Number f = unpack(y);
        if (n.sign || (n.exp == 0 && n.m == kTop)) return never_exact(n.sign ? x : finish(f.sign, f.exp, u128(f.m) << 64, e), e);
    }
    const Long v = widen(n), s = v / (Long{false, 1, kTop128} + v);
    const u128 z = to_fixed(s * s);
    u128 t = kUnit / 59;
    for (int k = 57; k > 0; k -= 2) t = kUnit / unsigned(k) + fixed_mul(z, t);
    return finish(widen(unpack(y)) * (s * from_fixed(t) * kTwoOverLn2), e);
}

}  // namespace emu::f80
