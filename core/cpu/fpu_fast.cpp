// The common x87 instructions once more, for compiled code: only for operands and results that are zero or ordinary numbers. Everything
// else - NaNs, infinities, denormal numbers, empty registers, unmasked exceptions - they leave to fpu.cpp, before anything has changed.
// What they do is exactly the same, to the last bit. tests/test_cpu.cpp compares both.
#include "fpu_fast.h"

#include <cstring>
#include <utility>

namespace emu {
namespace {

using u64 = uint64_t;
using f80::PE;
constexpr u64 kTop = 1ull << 63;
constexpr int kBias = 16383;
enum Arithmetic { ADD, MUL, COM, COMP, SUB, SUBR, DIV, DIVR };  // order of the opcodes

EMU_INLINE bool zero(const F80& a) { return !(a.m | (a.se & 0x7FFF)); }
EMU_INLINE bool ordinary(const F80& a) { return a.m >> 63 && uint32_t(a.exponent() - 1) < 0x7FFE; }
EMU_INLINE bool good(const F80& a) { return ordinary(a) || zero(a); }

// One instruction. The functions return false if it is not for them.
struct Op {
    Cpu& c;
    const uint32_t info;  // see fpu_fast.h
    Fpu& f;

    bool usable() const { return !((c.cr0 & (CR0_EM | CR0_TS)) | (f.status & Fpu::ERROR)); }
    int slot(int n) const { return (f.top + n) & 7; }
    bool has(int n) const { return f.used >> slot(n) & 1; }
    F80& st(int n) { return f.reg[slot(n)]; }
    int rounding() const { return f.control >> 10 & 3; }
    void pop() { f.used &= uint8_t(~(1 << f.top)); f.top = (f.top + 1) & 7; }
    void quiet() { f.status &= uint16_t(~Fpu::C1); }
    void rounded(bool inexact, bool up) { f.status = uint16_t((f.status & ~Fpu::C1) | (inexact ? PE : 0) | (up ? Fpu::C1 : 0)); }
    bool room() const { return !has(-1); }
    void push(F80 v) {
        f.top = (f.top - 1) & 7;
        f.reg[f.top] = v;
        f.used |= uint8_t(1 << f.top);
        quiet();
    }
    int n() const { return info & 7; }
    void done(uint32_t eip) {
        f.code_at = eip;
        f.code_sel = c.seg[CS].sel;
        f.opcode = info & 0x7FF;
    }
    void done(uint32_t eip, uint32_t la) {
        done(eip);
        const Segment& s = c.seg[info >> 11];
        f.data_at = la - s.base;
        f.data_sel = s.sel;
    }

    // Is hi:lo to be rounded away from zero, if `unit` is the last bit that stays and lo is the rest?
    bool away(u64 hi, u64 lo, u64 unit, bool sign) const {
        switch (rounding()) {
            case f80::NEAREST: return lo > kTop || (lo == kTop && hi & unit);
            case f80::UP: return lo && !sign;
            case f80::DOWN: return lo && sign;
            default: return false;
        }
    }
    // hi:lo / 2^127 * 2^(exp - bias), with its top bit set, becomes a number with the precision that the program has asked for
    bool deliver(bool sign, int exp, u64 hi, u64 lo, F80& out) {
        static constexpr uint8_t kDrop[4] = {40, 0, 11, 0};
        const int drop = kDrop[f.control >> 8 & 3];
        if (drop) {
            lo = hi << (64 - drop) | (lo != 0);
            hi &= ~0ull << drop;
        }
        const u64 unit = 1ull << drop;
        const bool up = away(hi, lo, unit, sign);
        if (up && !(hi += unit)) { hi = kTop; exp++; }
        if (uint32_t(exp - 1) >= 0x7FFE || (lo && !(f.control & PE))) return false;
        rounded(lo, up);
        out = {hi, uint16_t(sign << 15 | exp)};
        return true;
    }
    bool add(F80 a, F80 b, F80& out) {
        if (EMU_UNLIKELY(!ordinary(a) || !ordinary(b))) {
            if (!good(a) || !good(b)) return false;
            if (!zero(a)) return deliver(a.sign(), a.exponent(), a.m, 0, out);
            if (!zero(b)) return deliver(b.sign(), b.exponent(), b.m, 0, out);
            quiet();
            out = {0, uint16_t(a.sign() == b.sign() ? a.se : (rounding() == f80::DOWN) << 15)};
            return true;
        }
        if (a.exponent() < b.exponent() || (a.exponent() == b.exponent() && a.m < b.m)) std::swap(a, b);
        const int d = a.exponent() - b.exponent();
        int exp = a.exponent();
        u64 hi = d < 64 ? b.m >> d : 0, lo = !d ? 0 : d < 64 ? b.m << (64 - d) : d == 64 ? b.m : d < 128 ? b.m >> (d - 64) | (b.m << (128 - d) != 0) : 1;
        if (a.sign() == b.sign()) {
            hi += a.m;
            if (hi < a.m) {
                lo = hi << 63 | lo >> 1 | (lo & 1);
                hi = hi >> 1 | kTop;
                exp++;
            }
        } else {
            hi = a.m - hi - (lo != 0);
            lo = 0 - lo;
            if (!hi) {
                if (!lo) { quiet(); out = {0, uint16_t((rounding() == f80::DOWN) << 15)}; return true; }
                hi = lo;
                lo = 0;
                exp -= 64;
            }
            if (const int z = __builtin_clzll(hi)) {
                hi = hi << z | lo >> (64 - z);
                lo <<= z;
                exp -= z;
            }
        }
        return deliver(a.sign(), exp, hi, lo, out);
    }
    bool mul(F80 a, F80 b, F80& out) {
        const bool sign = a.sign() != b.sign();
        if (EMU_UNLIKELY(!ordinary(a) || !ordinary(b))) {
            if (!good(a) || !good(b)) return false;
            quiet();
            out = {0, uint16_t(sign << 15)};
            return true;
        }
        const unsigned __int128 p = static_cast<unsigned __int128>(a.m) * b.m;
        u64 hi = u64(p >> 64), lo = u64(p);
        int exp = a.exponent() + b.exponent() - kBias + 1;
        if (!(hi >> 63)) { hi = hi << 1 | lo >> 63; lo <<= 1; exp--; }
        return deliver(sign, exp, hi, lo, out);
    }
    bool div(F80 a, F80 b, F80& out) {
        const bool sign = a.sign() != b.sign();
        if (!ordinary(b) || !good(a)) return false;
        if (zero(a)) { quiet(); out = {0, uint16_t(sign << 15)}; return true; }
        const bool less = a.m < b.m;
        const unsigned __int128 n = static_cast<unsigned __int128>(a.m) << (less ? 64 : 63);
        const u64 q = u64(n / b.m), rest = u64(n) - q * b.m;
        // What comes next: compared with one half
        const u64 lo = !rest ? 0 : rest > b.m - rest ? kTop | 1 : rest == b.m - rest ? kTop : 1;
        return deliver(sign, a.exponent() - b.exponent() + kBias - less, q, lo, out);
    }
    bool calculate(int op, const F80& a, F80 b, F80& out) {
        switch (op) {
            case SUB: b.se ^= 0x8000; [[fallthrough]];
            case ADD: return add(a, b, out);
            case SUBR: return add(b, {a.m, uint16_t(a.se ^ 0x8000)}, out);
            case MUL: return mul(a, b, out);
            case DIV: return div(a, b, out);
            default: return div(b, a, out);
        }
    }
    bool order(const F80& a, const F80& b, f80::Order& o) const {
        if (!good(a) || !good(b)) return false;
        if (zero(a) && zero(b)) o = f80::EQUAL;
        else if (a.sign() != b.sign()) o = a.sign() ? f80::LESS : f80::GREATER;
        else if (a.se == b.se && a.m == b.m) o = f80::EQUAL;
        else o = (a.exponent() != b.exponent() ? a.exponent() < b.exponent() : a.m < b.m) != a.sign() ? f80::LESS : f80::GREATER;
        return true;
    }
    bool compare(const F80& b) {
        f80::Order o;
        if (!has(0) || !order(st(0), b, o)) return false;
        f.status = uint16_t((f.status & ~(Fpu::C0 | Fpu::C1 | Fpu::C2 | Fpu::C3)) | (o == f80::LESS ? Fpu::C0 : o == f80::EQUAL ? Fpu::C3 : 0));
        return true;
    }

    // --- operands in memory
    enum Format { F32, F64, I16, I32, I64 };
    template <class T> static T get(const uint8_t* at) { T v; std::memcpy(&v, at, sizeof v); return v; }
    template <class T> static void put(uint8_t* at, T v) { std::memcpy(at, &v, sizeof v); }
    static F80 integer(int64_t v) {
        if (!v) return {};
        const u64 m = v < 0 ? 0 - u64(v) : u64(v);
        const int z = __builtin_clzll(m);
        return {m << z, uint16_t((v < 0) << 15 | (kBias + 63 - z))};
    }
    template <Format From> static bool load(const uint8_t* at, F80& out) {
        if (From == I16) out = integer(get<int16_t>(at));
        else if (From == I32) out = integer(get<int32_t>(at));
        else if (From == I64) out = integer(get<int64_t>(at));
        else {
            constexpr int kBits = From == F32 ? 23 : 52, kMax = From == F32 ? 0xFF : 0x7FF;
            const u64 v = From == F32 ? get<uint32_t>(at) : get<u64>(at), part = v << (64 - kBits) >> 1;
            const int exp = int(v >> kBits) & kMax;
            const uint16_t sign = uint16_t(v >> (From == F32 ? 31 : 63) << 15);
            if (EMU_LIKELY(uint32_t(exp - 1) < uint32_t(kMax - 1))) out = {kTop | part, uint16_t(sign | (exp - (kMax >> 1) + kBias))};
            else if (!exp && !part) out = {0, sign};
            else return false;
        }
        return true;
    }
    template <Format To> bool store(uint8_t* at) {
        if (!has(0)) return false;
        const F80 a = st(0);
        const bool sign = a.sign();
        if (To >= I16) {
            constexpr int kBits = To == I16 ? 16 : To == I32 ? 32 : 64;
            const int exp = a.exponent() - kBias;
            if (!good(a) || exp >= kBits - 1) return false;
            u64 hi = exp < 0 ? 0 : a.m >> (63 - exp), lo = zero(a) ? 0 : exp < -1 ? 1 : a.m << (exp + 1);
            const bool up = away(hi, lo, 1, sign);
            hi += up;
            if (hi >> (kBits - 1) || (lo && !(f.control & PE))) return false;
            const int64_t v = sign ? -int64_t(hi) : int64_t(hi);
            if (To == I16) put(at, int16_t(v)); else if (To == I32) put(at, int32_t(v)); else put(at, v);
            rounded(lo, up);
            return true;
        }
        constexpr int kBits = To == F32 ? 23 : 52, kMax = To == F32 ? 0xFF : 0x7FF, kDrop = 63 - kBits;
        u64 v = u64(sign) << (To == F32 ? 31 : 63);
        if (ordinary(a)) {
            const u64 lo = a.m << (64 - kDrop), unit = 1ull << kDrop;
            u64 hi = a.m >> kDrop << kDrop;
            int exp = a.exponent() - kBias + (kMax >> 1);
            const bool up = away(hi, lo, unit, sign);
            if (up && !(hi += unit)) { hi = kTop; exp++; }
            if (uint32_t(exp - 1) >= uint32_t(kMax - 1) || (lo && !(f.control & PE))) return false;
            v |= u64(exp) << kBits | (hi << 1 >> (kDrop + 1));
            rounded(lo, up);
        } else if (zero(a)) quiet();
        else return false;
        if (To == F32) put(at, uint32_t(v)); else put(at, v);
        return true;
    }
};

#define FAST(name) uint32_t name(Cpu& c, [[maybe_unused]] uint32_t info, [[maybe_unused]] uint8_t* at, [[maybe_unused]] uint32_t la, [[maybe_unused]] uint32_t eip)
#define BEGIN Op op{c, info, c.fpu}; if (EMU_UNLIKELY(!op.usable())) return 1

template <Op::Format From> FAST(load) {
    BEGIN;
    F80 v;
    if (!op.room() || !Op::load<From>(at, v)) return 1;
    op.push(v);
    op.done(eip, la);
    return 0;
}
template <Op::Format To, bool Pop> FAST(store) {
    BEGIN;
    if (!op.store<To>(at)) return 1;
    if (Pop) op.pop();
    op.done(eip, la);
    return 0;
}
template <Op::Format From, int Which> FAST(arithmetic_memory) {
    BEGIN;
    F80 b;
    if (!Op::load<From>(at, b)) return 1;
    if constexpr (Which == COM || Which == COMP) {
        if (!op.compare(b)) return 1;
        if (Which == COMP) op.pop();
    } else {
        if (!op.has(0) || !op.calculate(Which, op.st(0), b, op.st(0))) return 1;
    }
    op.done(eip, la);
    return 0;
}
template <int Which, bool ToOther, bool Pop> FAST(arithmetic) {  // ST(0) and ST(n). ToOther: the result goes to ST(n)
    BEGIN;
    const int n = op.n();
    if (!op.has(0) || !op.has(n)) return 1;
    const int to = ToOther ? n : 0;
    if (!op.calculate(Which, op.st(to), op.st(n - to), op.st(to))) return 1;
    if (Pop) op.pop();
    op.done(eip);
    return 0;
}
template <int Pops> FAST(compare) {
    BEGIN;
    const int n = op.n();
    if (!op.has(n) || !op.compare(op.st(n))) return 1;
    for (int k = 0; k < Pops; k++) op.pop();
    op.done(eip);
    return 0;
}
FAST(compare_zero) {  // FTST
    BEGIN;
    if (!op.compare(F80{})) return 1;
    op.done(eip);
    return 0;
}
template <bool Pop> FAST(compare_to_flags) {  // FCOMI, FUCOMI: C1 stays as it is
    BEGIN;
    const int n = op.n();
    f80::Order o;
    if (!op.has(0) || !op.has(n) || !op.order(op.st(0), op.st(n), o)) return 1;
    c.f.set(o == f80::GREATER ? 0 : o == f80::LESS ? F_CF : F_ZF);
    if (Pop) op.pop();
    op.done(eip);
    return 0;
}
FAST(copy) {  // FLD ST(n)
    BEGIN;
    const int n = op.n();
    if (!op.has(n) || !op.room()) return 1;
    op.push(F80(op.st(n)));
    op.done(eip);
    return 0;
}
template <bool Pop> FAST(move) {  // FST ST(n)
    BEGIN;
    const int n = op.n();
    if (!op.has(0)) return 1;
    op.st(n) = F80(op.st(0));
    op.f.used |= uint8_t(1 << op.slot(n));
    op.quiet();
    if (Pop) op.pop();
    op.done(eip);
    return 0;
}
FAST(exchange) {
    BEGIN;
    const int n = op.n();
    if (!op.has(0) || !op.has(n)) return 1;
    std::swap(op.st(0), op.st(n));
    op.quiet();
    op.done(eip);
    return 0;
}
template <bool Absolute> FAST(sign) {  // FABS, FCHS
    BEGIN;
    if (!op.has(0)) return 1;
    F80& a = op.st(0);
    a.se = Absolute ? a.se & 0x7FFF : a.se ^ 0x8000;
    op.quiet();
    op.done(eip);
    return 0;
}
template <bool One> FAST(constant) {
    BEGIN;
    if (!op.room()) return 1;
    op.push(One ? f80::kOne : F80{});
    op.done(eip);
    return 0;
}
FAST(load_control) {
    BEGIN;
    op.f.control = (Op::get<uint16_t>(at) & 0x1F3F) | 0x40;
    op.f.update_error();
    return 0;
}
template <bool Status> FAST(store_word) {  // FNSTCW, FNSTSW: also while an error waits
    if (c.cr0 & (CR0_EM | CR0_TS)) return 1;
    Op::put<uint16_t>(at, Status ? c.fpu.status_word() : c.fpu.control);
    return 0;
}

#define EACH(name, ...) {name<__VA_ARGS__, ADD>, name<__VA_ARGS__, MUL>, name<__VA_ARGS__, COM>, name<__VA_ARGS__, COMP>, name<__VA_ARGS__, SUB>, name<__VA_ARGS__, SUBR>, name<__VA_ARGS__, DIV>, name<__VA_ARGS__, DIVR>}

FastFpu find(const Insn& i) {
    const int op = int(i.imm >> 8 & 7), sub = i.imm >> 3 & 7, n = i.imm & 7;
    if ((i.imm & 0xC0) != 0xC0) {
        static constexpr FastFpu::Fn kArithmetic[4][8] = {EACH(arithmetic_memory, Op::F32), EACH(arithmetic_memory, Op::I32), EACH(arithmetic_memory, Op::F64), EACH(arithmetic_memory, Op::I16)};
        if (!(op & 1)) { static constexpr uint8_t kSize[4] = {2, 2, 3, 1}; return {kArithmetic[op >> 1][sub], FastFpu::READS, kSize[op >> 1]}; }
        switch (op << 3 | sub) {
            case 0x08: return {load<Op::F32>, FastFpu::READS, 2};
            case 0x0A: return {store<Op::F32, false>, FastFpu::WRITES, 2};
            case 0x0B: return {store<Op::F32, true>, FastFpu::WRITES, 2};
            case 0x0D: return {load_control, FastFpu::READS, 1};
            case 0x0F: return {store_word<false>, FastFpu::WRITES, 1};
            case 0x18: return {load<Op::I32>, FastFpu::READS, 2};
            case 0x1A: return {store<Op::I32, false>, FastFpu::WRITES, 2};
            case 0x1B: return {store<Op::I32, true>, FastFpu::WRITES, 2};
            case 0x28: return {load<Op::F64>, FastFpu::READS, 3};
            case 0x2A: return {store<Op::F64, false>, FastFpu::WRITES, 3};
            case 0x2B: return {store<Op::F64, true>, FastFpu::WRITES, 3};
            case 0x2F: return {store_word<true>, FastFpu::WRITES, 1};
            case 0x38: return {load<Op::I16>, FastFpu::READS, 1};
            case 0x3A: return {store<Op::I16, false>, FastFpu::WRITES, 1};
            case 0x3B: return {store<Op::I16, true>, FastFpu::WRITES, 1};
            case 0x3D: return {load<Op::I64>, FastFpu::READS, 3};
            case 0x3F: return {store<Op::I64, true>, FastFpu::WRITES, 3};
            default: return {};
        }
    }
    // D8: ST(0) = ST(0) op ST(n). DC and DE: ST(n) = ST(n) op ST(0), and the two kinds of SUB and DIV have changed places
    static constexpr FastFpu::Fn kFirst[8] = {arithmetic<ADD, false, false>, arithmetic<MUL, false, false>, compare<0>, compare<1>, arithmetic<SUB, false, false>, arithmetic<SUBR, false, false>, arithmetic<DIV, false, false>, arithmetic<DIVR, false, false>};
    static constexpr FastFpu::Fn kOther[8] = {arithmetic<ADD, true, false>, arithmetic<MUL, true, false>, nullptr, nullptr, arithmetic<SUBR, true, false>, arithmetic<SUB, true, false>, arithmetic<DIVR, true, false>, arithmetic<DIV, true, false>};
    static constexpr FastFpu::Fn kPop[8] = {arithmetic<ADD, true, true>, arithmetic<MUL, true, true>, nullptr, nullptr, arithmetic<SUBR, true, true>, arithmetic<SUB, true, true>, arithmetic<DIVR, true, true>, arithmetic<DIV, true, true>};
    switch (op << 3 | sub) {
        case 0x00 ... 0x07: return {kFirst[sub]};
        case 0x20 ... 0x27: return {kOther[sub]};
        case 0x33: return {n == 1 ? compare<2> : nullptr};
        case 0x30 ... 0x32: case 0x34 ... 0x37: return {kPop[sub]};
        case 0x08: return {n == 7 ? nullptr : copy};  // ST(7) is where the result would go
        case 0x09: return {exchange};
        case 0x0C: return {n == 0 ? sign<false> : n == 1 ? sign<true> : n == 4 ? compare_zero : nullptr};
        case 0x0D: return {n == 0 ? constant<true> : n == 6 ? constant<false> : nullptr};
        case 0x15: return {n == 1 ? compare<2> : nullptr};
        case 0x1D: case 0x1E: return {compare_to_flags<false>, FastFpu::FLAGS};
        case 0x3D: case 0x3E: return {compare_to_flags<true>, FastFpu::FLAGS};
        case 0x2A: return {move<false>};
        case 0x2B: return {move<true>};
        case 0x2C: return {compare<0>};
        case 0x2D: return {compare<1>};
        default: return {};
    }
}

}  // namespace

FastFpu fast_fpu(const Insn& i) {
    FastFpu f = find(i);
    f.info = uint16_t((i.imm & 0x7FF) | uint32_t(i.seg) << 11);
    return f;
}

}  // namespace emu
