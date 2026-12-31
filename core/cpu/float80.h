// 80-bit floating point, bit for bit like the x87 coprocessor. Integer arithmetic only, so the result is the same on
// every processor. tests/x87 compares it with a real one.
#pragma once
#include <cstdint>

namespace emu {

struct F80 {
    uint64_t m = 0;   // significand, with its leading 1 written out
    uint16_t se = 0;  // sign (bit 15) and exponent, bias 16383
    bool sign() const { return se >> 15; }
    int exponent() const { return se & 0x7FFF; }
};

namespace f80 {

enum : uint16_t { IE = 1, DE = 2, ZE = 4, OE = 8, UE = 16, PE = 32 };  // exceptions, as in the control and status words
enum Rounding { NEAREST, DOWN, UP, TO_ZERO };
enum Kind { ZERO, DENORMAL, NORMAL, INFINITE, NOT_A_NUMBER, UNSUPPORTED };

// Conditions for one operation, and what happened during it.
struct Env {
    int precision = 64;          // bits of the result for add, sub, mul, div, sqrt: 24, 53 or 64
    int rounding = NEAREST;
    uint16_t masked = 0x3F;      // exceptions that give a replacement value instead of an interrupt
    uint16_t raised = 0;
    bool up = false;             // the result was rounded away from zero
    bool denormal_operand = false;  // a 32 or 64-bit operand was denormal before it was converted

    bool stopped() const { return raised & ~masked & (IE | DE | ZE); }  // no result: the operands stay as they were
};

constexpr F80 kIndefinite{0xC000000000000000, 0xFFFF}, kOne{0x8000000000000000, 0x3FFF}, kZero{};

Kind kind(F80 a);

F80 add(F80 a, F80 b, bool subtract, Env& e);
F80 mul(F80 a, F80 b, Env& e);
F80 div(F80 a, F80 b, Env& e);
F80 sqrt(F80 a, Env& e);
F80 round_to_integer(F80 a, Env& e);
F80 scale(F80 a, F80 by, Env& e);
F80 extract(F80 a, F80& exponent, Env& e);              // returns the significand
// Remainder of a / b. `nearest`: the IEEE kind (FPREM1). `quotient`: its low 3 bits, or that the reduction is not finished
// yet, or that there is none because the result is not a number.
constexpr int kUnfinished = -1, kNoQuotient = -2;
F80 remainder(F80 a, F80 b, bool nearest, int& quotient, Env& e);
enum Order { LESS, EQUAL, GREATER, UNORDERED };
Order compare(F80 a, F80 b, bool quiet, Env& e);         // quiet: quiet NaNs are not an error

// Conversions. from_*: exact; `load` makes them behave like FLD, otherwise the operand belongs to an arithmetic instruction.
F80 from_float(uint32_t v, bool load, Env& e);
F80 from_double(uint64_t v, bool load, Env& e);
F80 from_integer(int64_t v);
F80 from_decimal(const uint8_t (&bcd)[10]);
uint64_t to_format(F80 a, int bits, Env& e);             // 32: float, 64: double
int64_t to_integer(F80 a, int bits, Env& e);             // 16, 32 or 64
void to_decimal(F80 a, uint8_t (&bcd)[10], Env& e);

// Transcendental functions: computed with about 120 bits, then rounded.
bool sin_cos(F80 a, F80* sin, F80* cos, Env& e);         // false: the operand is too large
bool tan(F80 a, F80& out, Env& e);
F80 atan2(F80 y, F80 x, Env& e);
F80 exp2_minus_1(F80 a, Env& e);
F80 y_log2(F80 y, F80 x, Env& e);
F80 y_log2_plus_1(F80 y, F80 x, Env& e);

}  // namespace f80
}  // namespace emu
