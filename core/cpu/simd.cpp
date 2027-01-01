// MMX and SSE, as a Pentium III has them. MMX registers are the significands of the coprocessor's registers.
// Operands: Insn::reg and rm are register numbers here, or byte offsets into Cpu::r where the operand is a normal register.
#include <array>
#include <utility>

#include "float32.h"
#include "handler.h"

namespace emu {
namespace {

using ops::INMEM, ops::INREG;

// --- what has to be right before such an instruction

// False: an interrupt has to be handled first, which reports an error of the coprocessor.
EMU_INLINE bool mmx_ready(Cpu& c, const Insn* i) {
    if (EMU_UNLIKELY(c.cr0 & (CR0_EM | CR0_TS))) c.fault(i, c.cr0 & CR0_EM ? EX_UD : EX_NM);
    return c.fpu_ready(i);
}
#define MMX_READY if (EMU_UNLIKELY(!mmx_ready(c, i))) { [[clang::musttail]] return handler_resync()(c, i); }
EMU_INLINE void mmx_begin(Cpu& c) { c.fpu.top = 0; c.fpu.used = 0xFF; }  // after the last thing that can fail
EMU_INLINE u64 mm(const Cpu& c, u8 n) { return c.fpu.reg[n].m; }
EMU_INLINE void set_mm(Cpu& c, u8 n, u64 v) { c.fpu.reg[n].m = v; c.fpu.reg[n].se = 0xFFFF; }

EMU_INLINE void sse_ready(Cpu& c, const Insn* i) {
    if (EMU_UNLIKELY((c.cr0 & (CR0_EM | CR0_TS)) != 0 || !(c.cr4 & CR4_OSFXSR))) c.fault(i, c.cr0 & CR0_EM || !(c.cr4 & CR4_OSFXSR) ? EX_UD : EX_NM);
}
EMU_INLINE u32 aligned(Cpu& c, const Insn* i) {  // most 16-byte operands must be
    const u32 off = address(c, i);
    if (EMU_UNLIKELY((c.seg[i->seg].base + off) & 15)) c.fault(i, EX_GP);
    return off;
}
EMU_INLINE Xmm xmm_operand(Cpu& c, const Insn* i, int place) { return place == INMEM ? c.read_wide<Xmm>(i, i->seg, aligned(c, i)) : c.xmm[i->rm]; }

// Reports the exceptions of a calculation. Does not come back if one of them is not masked: then there is no result.
EMU_INLINE void finish(Cpu& c, const Insn* i, f32::Env& e) {
    const u32 masked = c.mxcsr >> 7 & 0x3F;
    if (EMU_UNLIKELY(masked != 0x3F)) {
        if (e.raised & ~masked & (f32::IE | f32::DE | f32::ZE)) e.raised &= f32::IE | f32::DE | f32::ZE;  // found before the calculation
        c.mxcsr |= e.raised;
        if (e.raised & ~masked) c.fault(i, c.cr4 & CR4_OSXMMEXCPT ? EX_XM : EX_UD);
    }
    c.mxcsr |= e.raised;
}
EMU_INLINE f32::Env environment(const Cpu& c) {
    f32::Env e;
    e.rounding = int(c.mxcsr >> 13 & 3);
    e.flush = (c.mxcsr & 0x8800) == 0x8800;  // only if underflow is masked
    e.report_over = !(c.mxcsr & 0x400);
    e.report_under = !(c.mxcsr & 0x800);
    return e;
}

// --- MMX arithmetic

template <class T, class F> EMU_INLINE u64 each(u64 a, u64 b, F f) {
    constexpr size_t n = 8 / sizeof(T);
    T x[n], y[n];
    std::memcpy(x, &a, 8);
    std::memcpy(y, &b, 8);
    for (size_t k = 0; k < n; k++) x[k] = T(f(x[k], y[k]));
    std::memcpy(&a, x, 8);
    return a;
}
template <class T> EMU_INLINE int limit(int v) { return std::clamp<int>(v, std::numeric_limits<T>::min(), std::numeric_limits<T>::max()); }
// The elements of a, then those of b, with half the size
template <class From, class To> EMU_INLINE u64 pack(u64 a, u64 b) {
    constexpr size_t n = 8 / sizeof(From);
    From x[2 * n];
    std::memcpy(x, &a, 8);
    std::memcpy(x + n, &b, 8);
    To r[2 * n];
    for (size_t k = 0; k < 2 * n; k++) r[k] = To(limit<To>(x[k]));
    std::memcpy(&a, r, 8);
    return a;
}
template <class T, bool High> EMU_INLINE u64 unpack(u64 a, u64 b) {  // in turns from a and b
    constexpr size_t n = 8 / sizeof(T);
    T x[n], y[n], r[n];
    std::memcpy(x, &a, 8);
    std::memcpy(y, &b, 8);
    for (size_t k = 0; k < n / 2; k++) { r[2 * k] = x[k + High * n / 2]; r[2 * k + 1] = y[k + High * n / 2]; }
    std::memcpy(&a, r, 8);
    return a;
}
EMU_INLINE u64 shuffle(u64 v, u32 order) {
    u64 r = 0;
    for (int k = 0; k < 4; k++) r |= (v >> 16 * (order >> 2 * k & 3) & 0xFFFF) << 16 * k;
    return r;
}
template <class T, class F> EMU_INLINE u64 shift(u64 a, u64 count, F f) { return each<T>(a, 0, [&](T x, T) ALWAYS { return f(x, count); }); }

// 0F Op mm, mm/m64
constexpr bool mmx_exists(int op) {
    return (op >= 0x60 && op <= 0x6B) || op == 0x6F || (op >= 0x74 && op <= 0x76) || (op >= 0xD1 && op <= 0xD3) || op == 0xD5 || (op >= 0xD8 && op <= 0xE5) ||
           (op >= 0xE8 && op <= 0xEF) || (op >= 0xF1 && op <= 0xF3) || op == 0xF5 || op == 0xF6 || (op >= 0xF8 && op <= 0xFE && op != 0xFB);
}
template <int Op> EMU_INLINE u64 mmx(u64 a, u64 b) {
    using s8 = int8_t; using s16 = int16_t; using s32 = int32_t;
    switch (Op) {
        case 0x60: return unpack<u8, false>(a, b);
        case 0x61: return unpack<u16, false>(a, b);
        case 0x62: return unpack<u32, false>(a, b);
        case 0x63: return pack<s16, s8>(a, b);
        case 0x64: return each<s8>(a, b, [](int x, int y) { return x > y ? -1 : 0; });
        case 0x65: return each<s16>(a, b, [](int x, int y) { return x > y ? -1 : 0; });
        case 0x66: return each<s32>(a, b, [](int x, int y) { return x > y ? -1 : 0; });
        case 0x67: return pack<s16, u8>(a, b);
        case 0x68: return unpack<u8, true>(a, b);
        case 0x69: return unpack<u16, true>(a, b);
        case 0x6A: return unpack<u32, true>(a, b);
        case 0x6B: return pack<s32, s16>(a, b);
        case 0x6F: return b;
        case 0x74: return each<u8>(a, b, [](u32 x, u32 y) { return x == y ? ~0u : 0; });
        case 0x75: return each<u16>(a, b, [](u32 x, u32 y) { return x == y ? ~0u : 0; });
        case 0x76: return each<u32>(a, b, [](u32 x, u32 y) { return x == y ? ~0u : 0; });
        case 0xD1: return shift<u16>(a, b, [](u16 x, u64 n) { return n > 15 ? 0 : x >> n; });
        case 0xD2: return shift<u32>(a, b, [](u32 x, u64 n) { return n > 31 ? 0 : x >> n; });
        case 0xD3: return b > 63 ? 0 : a >> b;
        case 0xD5: return each<u16>(a, b, [](u32 x, u32 y) { return x * y; });
        case 0xD8: return each<u8>(a, b, [](int x, int y) { return limit<u8>(x - y); });
        case 0xD9: return each<u16>(a, b, [](int x, int y) { return limit<u16>(x - y); });
        case 0xDA: return each<u8>(a, b, [](u32 x, u32 y) { return std::min(x, y); });
        case 0xDB: return a & b;
        case 0xDC: return each<u8>(a, b, [](int x, int y) { return limit<u8>(x + y); });
        case 0xDD: return each<u16>(a, b, [](int x, int y) { return limit<u16>(x + y); });
        case 0xDE: return each<u8>(a, b, [](u32 x, u32 y) { return std::max(x, y); });
        case 0xDF: return ~a & b;
        case 0xE0: return each<u8>(a, b, [](u32 x, u32 y) { return (x + y + 1) >> 1; });
        case 0xE1: return shift<s16>(a, b, [](s16 x, u64 n) { return x >> (n > 15 ? 15 : n); });
        case 0xE2: return shift<s32>(a, b, [](s32 x, u64 n) { return x >> (n > 31 ? 31 : n); });
        case 0xE3: return each<u16>(a, b, [](u32 x, u32 y) { return (x + y + 1) >> 1; });
        case 0xE4: return each<u16>(a, b, [](u32 x, u32 y) { return x * y >> 16; });
        case 0xE5: return each<s16>(a, b, [](int x, int y) { return x * y >> 16; });
        case 0xE8: return each<s8>(a, b, [](int x, int y) { return limit<s8>(x - y); });
        case 0xE9: return each<s16>(a, b, [](int x, int y) { return limit<s16>(x - y); });
        case 0xEA: return each<s16>(a, b, [](int x, int y) { return std::min(x, y); });
        case 0xEB: return a | b;
        case 0xEC: return each<s8>(a, b, [](int x, int y) { return limit<s8>(x + y); });
        case 0xED: return each<s16>(a, b, [](int x, int y) { return limit<s16>(x + y); });
        case 0xEE: return each<s16>(a, b, [](int x, int y) { return std::max(x, y); });
        case 0xEF: return a ^ b;
        case 0xF1: return shift<u16>(a, b, [](u16 x, u64 n) { return n > 15 ? 0 : x << n; });
        case 0xF2: return shift<u32>(a, b, [](u32 x, u64 n) { return n > 31 ? 0 : x << n; });
        case 0xF3: return b > 63 ? 0 : a << b;
        case 0xF5: {  // the sums of two products
            u64 r = 0;
            for (int k = 0; k < 2; k++) {
                const auto part = [&](u64 v, int n) { return u32(s32(s16(v >> (32 * k + 16 * n)))); };
                r |= u64(part(a, 0) * part(b, 0) + part(a, 1) * part(b, 1)) << 32 * k;
            }
            return r;
        }
        case 0xF6: {
            u32 sum = 0;
            for (int k = 0; k < 8; k++) sum += u32(std::abs(int(a >> 8 * k & 0xFF) - int(b >> 8 * k & 0xFF)));
            return sum;
        }
        case 0xF8: return each<u8>(a, b, [](u32 x, u32 y) { return x - y; });
        case 0xF9: return each<u16>(a, b, [](u32 x, u32 y) { return x - y; });
        case 0xFA: return each<u32>(a, b, [](u32 x, u32 y) { return x - y; });
        case 0xFC: return each<u8>(a, b, [](u32 x, u32 y) { return x + y; });
        case 0xFD: return each<u16>(a, b, [](u32 x, u32 y) { return x + y; });
        default: return each<u32>(a, b, [](u32 x, u32 y) { return x + y; });
    }
}
EMU_INLINE u64 mm_operand(Cpu& c, const Insn* i, int place) { return place == INMEM ? c.read_wide<u64>(i, i->seg, address(c, i)) : mm(c, i->rm); }

template <int Op, int Place> H(h_mmx) {
    MMX_READY
    const u64 b = mm_operand(c, i, Place);
    mmx_begin(c);
    set_mm(c, i->reg, mmx<Op>(mm(c, i->reg), b));
    NEXT;
}
template <int Op> H(h_mmx_shift) {  // 71 72 73 with a number. Op is the one that takes the count from a register
    MMX_READY
    mmx_begin(c);
    set_mm(c, i->rm, mmx<Op>(mm(c, i->rm), i->imm));
    NEXT;
}
H(h_mmx_store) {  // MOVQ, MOVNTQ
    MMX_READY
    c.write_wide<u64>(i, i->seg, address(c, i), mm(c, i->reg));
    mmx_begin(c);
    NEXT;
}
H(h_mmx_copy) { MMX_READY mmx_begin(c); set_mm(c, i->rm, mm(c, i->reg)); NEXT; }
template <int Place> H(h_movd_to) {
    MMX_READY
    const u32 v = Place == INMEM ? c.read<u32>(i, i->seg, address(c, i)) : get<u32>(c, i->rm);
    mmx_begin(c);
    set_mm(c, i->reg, v);
    NEXT;
}
template <int Place> H(h_movd_from) {
    MMX_READY
    const u32 v = u32(mm(c, i->reg));
    if (Place == INMEM) c.write<u32>(i, i->seg, address(c, i), v);
    else put<u32>(c, i->rm, v);
    mmx_begin(c);
    NEXT;
}
template <int Place> H(h_pshufw) {
    MMX_READY
    const u64 b = mm_operand(c, i, Place);
    mmx_begin(c);
    set_mm(c, i->reg, shuffle(b, i->imm));
    NEXT;
}
template <int Place> H(h_pinsrw) {
    MMX_READY
    const u64 v = Place == INMEM ? c.read<u16>(i, i->seg, address(c, i)) : get<u16>(c, i->rm);
    const int at = int(i->imm & 3) * 16;
    mmx_begin(c);
    set_mm(c, i->reg, (mm(c, i->reg) & ~(0xFFFFull << at)) | v << at);
    NEXT;
}
H(h_pextrw) { MMX_READY mmx_begin(c); put<u32>(c, i->reg, u32(mm(c, i->rm) >> (i->imm & 3) * 16 & 0xFFFF)); NEXT; }
H(h_pmovmskb) {
    MMX_READY
    mmx_begin(c);
    put<u32>(c, i->reg, u32((mm(c, i->rm) >> 7 & 0x0101010101010101) * 0x0102040810204080 >> 56));
    NEXT;
}
H(h_maskmovq) {  // only the bytes of reg whose top bit is set in rm
    MMX_READY
    const u32 off = c.r[EDI] & i->amask;
    const u64 mask = (mm(c, i->rm) >> 7 & 0x0101010101010101) * 0xFF;
    if (mask) {
        c.check_write(i, i->seg, off, 8);
        c.write_wide<u64>(i, i->seg, off, (c.read_wide<u64>(i, i->seg, off) & ~mask) | (mm(c, i->reg) & mask));
    }
    mmx_begin(c);
    NEXT;
}
H(h_emms) { MMX_READY c.fpu.top = 0; c.fpu.used = 0; NEXT; }

// --- SSE

template <int Op> EMU_INLINE u32 sse(u32 a, u32 b, f32::Env& e) {
    switch (Op) {
        case 0x51: return f32::calculate<f32::SQRT>(0, b, e);
        case 0x52: return f32::reciprocal_root(b);
        case 0x53: return f32::reciprocal(b);
        case 0x58: return f32::calculate<f32::ADD>(a, b, e);
        case 0x59: return f32::calculate<f32::MUL>(a, b, e);
        case 0x5C: return f32::calculate<f32::SUB>(a, b, e);
        case 0x5D: return f32::calculate<f32::MIN>(a, b, e);
        case 0x5E: return f32::calculate<f32::DIV>(a, b, e);
        default: return f32::calculate<f32::MAX>(a, b, e);
    }
}
template <int Op, int Place> H(h_sse_packed) {
    sse_ready(c, i);
    const Xmm b = xmm_operand(c, i, Place);
    Xmm r = c.xmm[i->reg];
    f32::Env e = environment(c);
    for (int k = 0; k < 4; k++) r.d[k] = sse<Op>(r.d[k], b.d[k], e);
    finish(c, i, e);
    c.xmm[i->reg] = r;
    NEXT;
}
EMU_INLINE u32 scalar_operand(Cpu& c, const Insn* i, int place) { return place == INMEM ? c.read<u32>(i, i->seg, address(c, i)) : c.xmm[i->rm].d[0]; }
template <int Op, int Place> H(h_sse_scalar) {
    sse_ready(c, i);
    const u32 b = scalar_operand(c, i, Place);
    f32::Env e = environment(c);
    const u32 r = sse<Op>(c.xmm[i->reg].d[0], b, e);
    finish(c, i, e);
    c.xmm[i->reg].d[0] = r;
    NEXT;
}
EMU_INLINE u32 compare(u32 a, u32 b, u32 what, f32::Env& e) {
    const f32::Order o = f32::compare(a, b, (what & 3) == 0 || (what & 3) == 3, e);
    const bool yes = (what & 3) == 0 ? o == f32::EQUAL : (what & 3) == 1 ? o == f32::LESS : (what & 3) == 2 ? o == f32::LESS || o == f32::EQUAL : o == f32::UNORDERED;
    return yes != bool(what & 4) ? ~0u : 0;
}
template <int Place> H(h_cmpps) {
    sse_ready(c, i);
    const Xmm b = xmm_operand(c, i, Place);
    Xmm r = c.xmm[i->reg];
    f32::Env e;
    for (int k = 0; k < 4; k++) r.d[k] = compare(r.d[k], b.d[k], i->imm, e);
    finish(c, i, e);
    c.xmm[i->reg] = r;
    NEXT;
}
template <int Place> H(h_cmpss) {
    sse_ready(c, i);
    const u32 b = scalar_operand(c, i, Place);
    f32::Env e;
    const u32 r = compare(c.xmm[i->reg].d[0], b, i->imm, e);
    finish(c, i, e);
    c.xmm[i->reg].d[0] = r;
    NEXT;
}
template <bool Quiet, int Place> H(h_comiss) {
    sse_ready(c, i);
    const u32 b = scalar_operand(c, i, Place);
    f32::Env e;
    const f32::Order o = f32::compare(c.xmm[i->reg].d[0], b, Quiet, e);
    finish(c, i, e);
    c.f.set(o == f32::GREATER ? 0 : o == f32::LESS ? F_CF : o == f32::EQUAL ? F_ZF : F_CF | F_PF | F_ZF);
    NEXT;
}

// Moves
template <bool Aligned, int Place> H(h_movps_load) {
    sse_ready(c, i);
    c.xmm[i->reg] = Place == INREG ? c.xmm[i->rm] : c.read_wide<Xmm>(i, i->seg, Aligned ? aligned(c, i) : address(c, i));
    NEXT;
}
template <bool Aligned, int Place> H(h_movps_store) {
    sse_ready(c, i);
    if (Place == INREG) c.xmm[i->rm] = c.xmm[i->reg];
    else c.write_wide<Xmm>(i, i->seg, Aligned ? aligned(c, i) : address(c, i), c.xmm[i->reg]);
    NEXT;
}
template <int Place> H(h_movss_load) {  // from memory: the rest becomes 0
    sse_ready(c, i);
    if (Place == INREG) c.xmm[i->reg].d[0] = c.xmm[i->rm].d[0];
    else c.xmm[i->reg] = Xmm{{c.read<u32>(i, i->seg, address(c, i)), 0, 0, 0}};
    NEXT;
}
template <int Place> H(h_movss_store) {
    sse_ready(c, i);
    if (Place == INREG) c.xmm[i->rm].d[0] = c.xmm[i->reg].d[0];
    else c.write<u32>(i, i->seg, address(c, i), c.xmm[i->reg].d[0]);
    NEXT;
}
template <int Half> H(h_half_load) { sse_ready(c, i); c.xmm[i->reg].set_half(Half, c.read_wide<u64>(i, i->seg, address(c, i))); NEXT; }  // MOVLPS MOVHPS
template <int Half> H(h_half_store) { sse_ready(c, i); c.write_wide<u64>(i, i->seg, address(c, i), c.xmm[i->reg].half(Half)); NEXT; }
template <int Half> H(h_half_copy) { sse_ready(c, i); c.xmm[i->reg].set_half(Half, c.xmm[i->rm].half(!Half)); NEXT; }              // MOVHLPS MOVLHPS
H(h_movmskps) {
    sse_ready(c, i);
    const Xmm& v = c.xmm[i->rm];
    put<u32>(c, i->reg, v.d[0] >> 31 | v.d[1] >> 31 << 1 | v.d[2] >> 31 << 2 | v.d[3] >> 31 << 3);
    NEXT;
}

// Logic and order
template <int Op, int Place> H(h_sse_logic) {
    sse_ready(c, i);
    const Xmm b = xmm_operand(c, i, Place);
    Xmm& r = c.xmm[i->reg];
    for (int k = 0; k < 4; k++) r.d[k] = Op == 0x54 ? r.d[k] & b.d[k] : Op == 0x55 ? ~r.d[k] & b.d[k] : Op == 0x56 ? r.d[k] | b.d[k] : r.d[k] ^ b.d[k];
    NEXT;
}
template <bool High, int Place> H(h_unpckps) {
    sse_ready(c, i);
    const Xmm b = xmm_operand(c, i, Place), a = c.xmm[i->reg];
    constexpr int at = High ? 2 : 0;
    c.xmm[i->reg] = Xmm{{a.d[at], b.d[at], a.d[at + 1], b.d[at + 1]}};
    NEXT;
}
template <int Place> H(h_shufps) {
    sse_ready(c, i);
    const Xmm b = xmm_operand(c, i, Place), a = c.xmm[i->reg];
    c.xmm[i->reg] = Xmm{{a.d[i->imm & 3], a.d[i->imm >> 2 & 3], b.d[i->imm >> 4 & 3], b.d[i->imm >> 6 & 3]}};
    NEXT;
}

// Conversions
template <int Place> H(h_cvtpi2ps) {
    sse_ready(c, i);
    if (Place == INREG) {
        MMX_READY
        mmx_begin(c);  // also if an exception follows. But not for a memory operand
    }
    const u64 v = mm_operand(c, i, Place);
    f32::Env e = environment(c);
    const u32 lo = f32::from_integer(int32_t(v), e), hi = f32::from_integer(int32_t(v >> 32), e);
    finish(c, i, e);
    c.xmm[i->reg].d[0] = lo;
    c.xmm[i->reg].d[1] = hi;
    NEXT;
}
template <bool Cut, int Place> H(h_cvtps2pi) {
    sse_ready(c, i);
    MMX_READY
    const u64 v = Place == INMEM ? c.read_wide<u64>(i, i->seg, address(c, i)) : c.xmm[i->rm].half(0);
    mmx_begin(c);
    f32::Env e = environment(c);
    const int rounding = Cut ? f32::TO_ZERO : e.rounding;
    const u32 lo = u32(f32::to_integer(u32(v), rounding, e)), hi = u32(f32::to_integer(u32(v >> 32), rounding, e));
    finish(c, i, e);
    set_mm(c, i->reg, u64(hi) << 32 | lo);
    NEXT;
}
template <int Place> H(h_cvtsi2ss) {
    sse_ready(c, i);
    const u32 v = Place == INMEM ? c.read<u32>(i, i->seg, address(c, i)) : get<u32>(c, i->rm);
    f32::Env e = environment(c);
    const u32 r = f32::from_integer(int32_t(v), e);
    finish(c, i, e);
    c.xmm[i->reg].d[0] = r;
    NEXT;
}
template <bool Cut, int Place> H(h_cvtss2si) {
    sse_ready(c, i);
    const u32 v = scalar_operand(c, i, Place);
    f32::Env e = environment(c);
    const int32_t r = f32::to_integer(v, Cut ? f32::TO_ZERO : e.rounding, e);
    finish(c, i, e);
    put<u32>(c, i->reg, u32(r));
    NEXT;
}

// State
constexpr u32 kMxcsrBits = 0xFFBF;
H(h_ldmxcsr) {
    sse_ready(c, i);
    const u32 v = c.read<u32>(i, i->seg, address(c, i));
    if (v & ~kMxcsrBits) c.fault(i, EX_GP);
    c.mxcsr = v;
    NEXT;
}
H(h_stmxcsr) { sse_ready(c, i); c.write<u32>(i, i->seg, address(c, i), c.mxcsr); NEXT; }

EMU_INLINE void fx_ready(Cpu& c, const Insn* i) { if (c.cr0 & (CR0_EM | CR0_TS)) c.fault(i, EX_NM); }
H(h_fxsave) {  // without a look at errors that wait
    fx_ready(c, i);
    const u32 off = aligned(c, i);
    const Fpu& f = c.fpu;
    c.check_write(i, i->seg, off, 512);
    const auto put32 = [&](u32 at, u32 v) { c.write<u32>(i, i->seg, (off + at) & i->amask, v); };
    put32(0, f.control | u32(f.status_word()) << 16);
    put32(4, f.used | u32(f.opcode) << 16);
    put32(8, f.code_at);
    put32(12, f.code_sel);
    put32(16, f.data_at);
    put32(20, f.data_sel);
    put32(24, c.mxcsr);
    put32(28, kMxcsrBits);
    for (u32 n = 0; n < 8; n++) {
        const F80& a = f.reg[(f.top + n) & 7];
        put32(32 + n * 16, u32(a.m));
        put32(36 + n * 16, u32(a.m >> 32));
        put32(40 + n * 16, a.se);
        put32(44 + n * 16, 0);
    }
    if (c.cr4 & CR4_OSFXSR)
        for (u32 n = 0; n < 8; n++) for (u32 k = 0; k < 4; k++) put32(160 + n * 16 + k * 4, c.xmm[n].d[k]);
    NEXT;
}
H(h_fxrstor) {
    fx_ready(c, i);
    const u32 off = aligned(c, i);
    u32 v[72];
    for (u32 n = 0; n < 72; n++) v[n] = c.read<u32>(i, i->seg, (off + n * 4) & i->amask);
    if (c.cr4 & CR4_OSFXSR) {
        if (v[6] & ~kMxcsrBits) c.fault(i, EX_GP);
        c.mxcsr = v[6];
        std::memcpy(c.xmm, v + 40, sizeof c.xmm);
    }
    Fpu& f = c.fpu;
    f.control = u16((v[0] & 0x1F3F) | 0x40);
    f.set_status_word(u16(v[0] >> 16));
    f.used = u8(v[1]);
    f.opcode = v[1] >> 16 & 0x7FF;
    f.code_at = v[2];
    f.code_sel = u16(v[3]);
    f.data_at = v[4];
    f.data_sel = u16(v[5]);
    for (u32 n = 0; n < 8; n++) f.reg[(f.top + n) & 7] = {u64(v[9 + n * 4]) << 32 | v[8 + n * 4], u16(v[10 + n * 4])};
    NEXT;
}

// --- tables

using Places = std::array<Handler, 2>;
template <int Op> constexpr Places mmx_pair() { if constexpr (mmx_exists(Op)) return {h_mmx<Op, INREG>, h_mmx<Op, INMEM>}; else return {}; }
template <int... Op> constexpr std::array<Places, 256> mmx_table(std::integer_sequence<int, Op...>) { return {mmx_pair<Op>()...}; }
constexpr auto kMmx = mmx_table(std::make_integer_sequence<int, 256>());

#define BOTH(h, ...) {h<__VA_ARGS__, INREG>, h<__VA_ARGS__, INMEM>}
#define ARITHMETIC(op) case op: { static constexpr Handler t[2][2] = {BOTH(h_sse_packed, op), BOTH(h_sse_scalar, op)}; return t[scalar][place]; }
#define PAIR(packed, one) { static constexpr Handler t[2][2] = {packed, one}; return t[scalar][place]; }
#define ONLY_PACKED(...) { static constexpr Handler t[2] = __VA_ARGS__; return scalar ? nullptr : t[place]; }
Handler sse_handler(int op, bool scalar, int place) {
    switch (op) {
        ARITHMETIC(0x51) ARITHMETIC(0x52) ARITHMETIC(0x53) ARITHMETIC(0x58) ARITHMETIC(0x59) ARITHMETIC(0x5C) ARITHMETIC(0x5D) ARITHMETIC(0x5E) ARITHMETIC(0x5F)
#define LIST(...) {__VA_ARGS__}
        case 0x10: PAIR(LIST(h_movps_load<false, INREG>, h_movps_load<false, INMEM>), LIST(h_movss_load<INREG>, h_movss_load<INMEM>))
        case 0x11: PAIR(LIST(h_movps_store<false, INREG>, h_movps_store<false, INMEM>), LIST(h_movss_store<INREG>, h_movss_store<INMEM>))
        case 0x12: ONLY_PACKED({h_half_copy<0>, h_half_load<0>})
        case 0x13: ONLY_PACKED({nullptr, h_half_store<0>})
        case 0x14: ONLY_PACKED({h_unpckps<false, INREG>, h_unpckps<false, INMEM>})
        case 0x15: ONLY_PACKED({h_unpckps<true, INREG>, h_unpckps<true, INMEM>})
        case 0x16: ONLY_PACKED({h_half_copy<1>, h_half_load<1>})
        case 0x17: ONLY_PACKED({nullptr, h_half_store<1>})
        case 0x28: ONLY_PACKED({h_movps_load<true, INREG>, h_movps_load<true, INMEM>})
        case 0x29: ONLY_PACKED({h_movps_store<true, INREG>, h_movps_store<true, INMEM>})
        case 0x2A: PAIR(LIST(h_cvtpi2ps<INREG>, h_cvtpi2ps<INMEM>), LIST(h_cvtsi2ss<INREG>, h_cvtsi2ss<INMEM>))
        case 0x2B: ONLY_PACKED({nullptr, h_movps_store<true, INMEM>})
        case 0x2C: PAIR(LIST(h_cvtps2pi<true, INREG>, h_cvtps2pi<true, INMEM>), LIST(h_cvtss2si<true, INREG>, h_cvtss2si<true, INMEM>))
        case 0x2D: PAIR(LIST(h_cvtps2pi<false, INREG>, h_cvtps2pi<false, INMEM>), LIST(h_cvtss2si<false, INREG>, h_cvtss2si<false, INMEM>))
        case 0x2E: ONLY_PACKED({h_comiss<true, INREG>, h_comiss<true, INMEM>})
        case 0x2F: ONLY_PACKED({h_comiss<false, INREG>, h_comiss<false, INMEM>})
        case 0x50: ONLY_PACKED({h_movmskps, nullptr})
        case 0x54: ONLY_PACKED({h_sse_logic<0x54, INREG>, h_sse_logic<0x54, INMEM>})
        case 0x55: ONLY_PACKED({h_sse_logic<0x55, INREG>, h_sse_logic<0x55, INMEM>})
        case 0x56: ONLY_PACKED({h_sse_logic<0x56, INREG>, h_sse_logic<0x56, INMEM>})
        case 0x57: ONLY_PACKED({h_sse_logic<0x57, INREG>, h_sse_logic<0x57, INMEM>})
        case 0xC2: PAIR(LIST(h_cmpps<INREG>, h_cmpps<INMEM>), LIST(h_cmpss<INREG>, h_cmpss<INMEM>))
        case 0xC6: ONLY_PACKED({h_shufps<INREG>, h_shufps<INMEM>})
        default: return nullptr;
    }
}

}  // namespace

namespace ops {
Handler mmx(int op, int place) { return kMmx[size_t(op)][size_t(place)]; }
Handler mmx_shift(int op) {
    switch (op) {
        case 0xD1: return h_mmx_shift<0xD1>;
        case 0xD2: return h_mmx_shift<0xD2>;
        case 0xD3: return h_mmx_shift<0xD3>;
        case 0xE1: return h_mmx_shift<0xE1>;
        case 0xE2: return h_mmx_shift<0xE2>;
        case 0xF1: return h_mmx_shift<0xF1>;
        case 0xF2: return h_mmx_shift<0xF2>;
        case 0xF3: return h_mmx_shift<0xF3>;
        default: return nullptr;
    }
}
Handler sse(int op, bool scalar, int place) { return sse_handler(op, scalar, place); }
const Handler movd_to[2] = {h_movd_to<INREG>, h_movd_to<INMEM>}, movd_from[2] = {h_movd_from<INREG>, h_movd_from<INMEM>}, movq_store[2] = {h_mmx_copy, h_mmx_store};
const Handler pshufw[2] = {h_pshufw<INREG>, h_pshufw<INMEM>}, pinsrw[2] = {h_pinsrw<INREG>, h_pinsrw<INMEM>};
const Handler pextrw = h_pextrw, pmovmskb = h_pmovmskb, maskmovq = h_maskmovq, emms = h_emms;
const Handler fxsave = h_fxsave, fxrstor = h_fxrstor, ldmxcsr = h_ldmxcsr, stmxcsr = h_stmxcsr;
}  // namespace ops
}  // namespace emu
