// What each instruction does. See cpu.h for the rules handlers must follow.
#include "ops.h"

#include <type_traits>

namespace emu {
namespace {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
template <class T> using S = std::make_signed_t<T>;
template <class T> constexpr int kBits = int(sizeof(T)) * 8;
template <class T> using Wide = std::conditional_t<sizeof(T) == 1, u16, std::conditional_t<sizeof(T) == 2, u32, u64>>;

#define H(name) void name(Cpu& c, const Insn* i)
#define ALWAYS __attribute__((always_inline))
#define NEXT [[clang::musttail]] return i[1].fn(c, i + 1)
#define DISPATCH                                                               \
    do {                                                                       \
        if (const Insn* n_ = c.lookup(); EMU_LIKELY(n_ != nullptr)) {          \
            [[clang::musttail]] return n_->fn(c, n_);                          \
        }                                                                      \
        [[clang::musttail]] return dispatch(c, i);                             \
    } while (0)
// A handler that does not go to the next instruction must be the last of its block (`ends` in decode.cpp), otherwise
// run() counts instructions that never ran.
#define END_BLOCK do { c.eip = next_eip(c, i); DISPATCH; } while (0)  // for instructions after which run() may have work

// --- helpers

template <class T> EMU_INLINE T get(const Cpu& c, u8 off) {
    T v;
    std::memcpy(&v, reinterpret_cast<const char*>(c.r) + off, sizeof v);
    return v;
}
template <class T> EMU_INLINE void put(Cpu& c, u8 off, T v) { std::memcpy(reinterpret_cast<char*>(c.r) + off, &v, sizeof v); }
template <class T> EMU_INLINE T acc(const Cpu& c) { return T(c.r[EAX]); }
template <class T> EMU_INLINE void set_acc(Cpu& c, T v) { put<T>(c, EAX * 4, v); }

EMU_INLINE u32 address(const Cpu& c, const Insn* i) {
    return (get<u32>(c, i->base) + (get<u32>(c, i->index) << i->scale) + i->disp) & i->amask;
}
EMU_INLINE u32 next_eip(const Cpu& c, const Insn* i) { return c.eip + i->off + i->len; }
EMU_INLINE u32 merge(u32 old, u32 v, u32 mask) { return (old & ~mask) | (v & mask); }

template <class T> EMU_INLINE u32 sx(T v) { return u32(int32_t(S<T>(v))); }
template <class T> EMU_INLINE bool msb(T v) { return v >> (kBits<T> - 1) & 1; }
template <class T> EMU_INLINE T operand(Cpu& c, const Insn* i, int place) {
    return place == ops::INMEM ? c.read<T>(i, i->seg, address(c, i)) : get<T>(c, i->rm);
}

// Read-modify-write of memory. `f` returns the new value and may set flags.
template <class T, class F> EMU_INLINE void modify(Cpu& c, const Insn* i, u32 off, F f) {
    if (uint8_t* p = c.modify_ptr<T>(i->seg, off); EMU_LIKELY(p != nullptr)) {
        T v;
        std::memcpy(&v, p, sizeof v);
        v = f(v);
        std::memcpy(p, &v, sizeof v);
    } else {
        c.check_write(i, i->seg, off, sizeof(T));  // after this, neither access can fail
        c.write<T>(i, i->seg, off, f(c.read<T>(i, i->seg, off)));
    }
}
template <class T, class F> EMU_INLINE void modify_operand(Cpu& c, const Insn* i, int place, F f) {
    if (place == ops::INMEM) modify<T>(c, i, address(c, i), f);
    else put<T>(c, i->rm, f(get<T>(c, i->rm)));
}

template <class T> EMU_INLINE void push(Cpu& c, const Insn* i, T v) {
    u32 sp = (c.r[ESP] - u32(sizeof(T))) & c.sp_mask;
    c.write<T>(i, SS, sp, v);
    c.r[ESP] = merge(c.r[ESP], sp, c.sp_mask);
}
template <class T> EMU_INLINE T peek(Cpu& c, const Insn* i, u32 depth) {
    return c.read<T>(i, SS, (c.r[ESP] + depth) & c.sp_mask);
}
EMU_INLINE void drop(Cpu& c, u32 bytes) { c.r[ESP] = merge(c.r[ESP], c.r[ESP] + bytes, c.sp_mask); }

EMU_INLINE void check_target(Cpu& c, const Insn* i, u32 target) {
    if (EMU_UNLIKELY(target > c.cs_limit)) c.fault(i, EX_GP);
}

// --- flags

template <class T> EMU_INLINE void set_result(Flags& f, T r) { f.res = sx(r); f.ex = 0; }
template <class T> EMU_INLINE void set_logic(Flags& f, T r) { set_result(f, r); f.cv = f.cin = 0; }
template <class T> EMU_INLINE void set_add(Flags& f, T a, T b, T r) {
    set_result(f, r);
    f.cin = u32(a) ^ b ^ r;
    f.cv = ((u32(a) & b) | ((u32(a) | b) & ~u32(r))) << (32 - kBits<T>);
}
template <class T> EMU_INLINE void set_sub(Flags& f, T a, T b, T r) {
    set_result(f, r);
    f.cin = u32(a) ^ b ^ r;
    f.cv = ((~u32(a) & b) | (~(u32(a) ^ b) & r)) << (32 - kBits<T>);
}
EMU_INLINE void set_flag_bits(Flags& f, u32 mask, u32 value) { f.set((f.get() & ~mask) | value); }

template <int CC> EMU_INLINE bool cond(const Flags& f) {
    bool v;
    switch (CC >> 1) {
        case 0: v = f.of(); break;
        case 1: v = f.cf(); break;
        case 2: v = f.zf(); break;
        case 3: v = f.cf() || f.zf(); break;
        case 4: v = f.sf(); break;
        case 5: v = f.pf(); break;
        case 6: v = f.sf() != f.of(); break;
        default: v = f.zf() || f.sf() != f.of(); break;
    }
    return v != bool(CC & 1);
}

// --- arithmetic and logic

enum { ADD, OR, ADC, SBB, AND, SUB, XOR, CMP };

template <int Op, class T> EMU_INLINE T alu_op(Cpu& c, T a, T b) {
    T r;
    switch (Op) {
        case ADD: r = T(a + b); set_add(c.f, a, b, r); return r;
        case ADC: r = T(a + b + c.f.cf()); set_add(c.f, a, b, r); return r;
        case SBB: r = T(a - b - c.f.cf()); set_sub(c.f, a, b, r); return r;
        case SUB:
        case CMP: r = T(a - b); set_sub(c.f, a, b, r); return r;
        case OR: r = a | b; break;
        case AND: r = a & b; break;
        default: r = a ^ b; break;
    }
    set_logic(c.f, r);
    return r;
}

template <int Op, int Form, class T> H(h_alu) {
    using namespace ops;
    T b = Form == RI || Form == MI ? T(i->imm) : Form == RM ? c.read<T>(i, i->seg, address(c, i)) : get<T>(c, i->reg);
    if constexpr (Form == MR || Form == MI) {
        if constexpr (Op == CMP) alu_op<Op, T>(c, c.read<T>(i, i->seg, address(c, i)), b);
        else modify<T>(c, i, address(c, i), [&](T a) ALWAYS { return alu_op<Op, T>(c, a, b); });
    } else {
        const u8 dst = Form == RM ? i->reg : i->rm;
        T r = alu_op<Op, T>(c, get<T>(c, dst), b);
        if (Op != CMP) put<T>(c, dst, r);
    }
    NEXT;
}

template <int Form, class T> H(h_test) {
    using namespace ops;
    T a = Form == MR || Form == MI ? c.read<T>(i, i->seg, address(c, i)) : get<T>(c, i->rm);
    set_logic(c.f, T(a & (Form == RI || Form == MI ? T(i->imm) : get<T>(c, i->reg))));
    NEXT;
}

template <int Form, class T> H(h_mov) {
    using namespace ops;
    if constexpr (Form == RR) put<T>(c, i->rm, get<T>(c, i->reg));
    if constexpr (Form == RI) put<T>(c, i->rm, T(i->imm));
    if constexpr (Form == RM) put<T>(c, i->reg, c.read<T>(i, i->seg, address(c, i)));
    if constexpr (Form == MR) c.write<T>(i, i->seg, address(c, i), get<T>(c, i->reg));
    if constexpr (Form == MI) c.write<T>(i, i->seg, address(c, i), T(i->imm));
    NEXT;
}

enum { INC, DEC, NOT, NEG };
template <int Op, class T> EMU_INLINE T unary_op(Cpu& c, T a) {
    constexpr T top = T(T(1) << (kBits<T> - 1));
    if (Op == NOT) return T(~a);
    if (Op == NEG) { T r = T(0 - a); set_sub(c.f, T(0), a, r); return r; }
    T r = Op == INC ? T(a + 1) : T(a - 1);
    c.f.set_cf_of(c.f.cf(), Op == INC ? r == top : a == top);
    set_result(c.f, r);
    c.f.cin = u32(a) ^ 1 ^ r;
    return r;
}
template <int Op, int Place, class T> H(h_unary) {
    modify_operand<T>(c, i, Place, [&](T a) ALWAYS { return unary_op<Op, T>(c, a); });
    NEXT;
}

// Multiplication sets CF and OF; the other flags are undefined, they follow the low half here.
enum { MUL, IMUL, DIV, IDIV };
template <int Op, class T> EMU_INLINE void set_multiplied(Flags& f, Wide<T> r) {
    using W = Wide<T>;
    const bool over = Op == MUL ? T(r >> kBits<T>) != 0 : S<W>(r) != S<W>(S<T>(T(r)));
    set_result(f, T(r));
    f.cin = 0;
    f.set_cf_of(over, over);
}
template <int Op, int Place, class T> H(h_muldiv) {
    using W = Wide<T>;
    const T b = operand<T>(c, i, Place);
    T lo, hi;
    if constexpr (Op == MUL || Op == IMUL) {
        W r = Op == MUL ? W(W(acc<T>(c)) * b) : W(S<W>(S<T>(acc<T>(c))) * S<W>(S<T>(b)));
        lo = T(r);
        hi = T(r >> kBits<T>);
        set_multiplied<Op, T>(c.f, r);
    } else {
        const T high = sizeof(T) == 1 ? T(c.r[EAX] >> 8) : T(c.r[EDX]);
        const W a = W(W(high) << kBits<T> | acc<T>(c));
        if (b == 0) c.fault(i, EX_DE);
        if constexpr (Op == DIV) {
            if (high >= b) c.fault(i, EX_DE);
            lo = T(a / b);
            hi = T(a % b);
        } else {
            const bool neg_a = msb(a), neg_b = msb(b);
            const W ua = neg_a ? W(0 - a) : a, ub = neg_b ? W(T(0 - b)) : W(b);
            W q = W(ua / ub), m = W(ua % ub);
            if (q > W(T(T(1) << (kBits<T> - 1)) - (neg_a == neg_b))) {
                // The 386 misses some overflows: if the first subtraction leaves exactly 80h, the next shift loses
                // the carry and the result is -128. Seen on the real chip for 8 bits; wider forms are not known.
                if (sizeof(T) != 1 || c.model != Model::I386 || neg_a == neg_b || (ua >> 7) - ub != 0x80 || (ua & 0x7F) >= ub) c.fault(i, EX_DE);
                q = 0x80;
                m = ua & 0x7F;
            }
            lo = neg_a != neg_b ? T(0 - q) : T(q);
            hi = neg_a ? T(0 - m) : T(m);
        }
    }
    set_acc<T>(c, lo);
    put<T>(c, sizeof(T) == 1 ? 1 : EDX * 4, hi);
    NEXT;
}

template <class T> EMU_INLINE T imul_trunc(Cpu& c, T a, T b) {
    const int64_t r = int64_t(S<T>(a)) * S<T>(b);
    const bool over = r != S<T>(r);
    set_result(c.f, T(r));
    c.f.cin = 0;
    c.f.set_cf_of(over, over);
    return T(r);
}
template <int Place, class T> H(h_imul2) { put<T>(c, i->reg, imul_trunc<T>(c, get<T>(c, i->reg), operand<T>(c, i, Place))); NEXT; }
template <int Place, class T> H(h_imul3) { put<T>(c, i->reg, imul_trunc<T>(c, operand<T>(c, i, Place), T(i->imm))); NEXT; }

// --- shifts and rotates. The count is already limited to 0..31; 0 changes nothing.

enum { ROL, ROR, RCL, RCR, SHL, SHR, SAL, SAR };
template <int Op, class T> EMU_INLINE T shift_op(Cpu& c, T a, u32 n) {
    constexpr int bits = kBits<T>;
    if (n == 0) return a;
    T r;
    bool cf, of;
    if (Op == ROL || Op == ROR) {
        const u32 k = Op == ROL ? n % bits : (bits - n % bits) % bits;
        r = k ? T(a << k | a >> (bits - k)) : a;
        cf = Op == ROL ? r & 1 : msb(r);
        of = Op == ROL ? cf ^ msb(r) : cf ^ (r >> (bits - 2) & 1);
        c.f.set_cf_of(cf, of);
        return r;
    }
    if (Op == RCL || Op == RCR) {
        n %= bits + 1;
        cf = c.f.cf();
        r = a;
        if (n) {
            const u64 v = u64(cf) << bits | a;  // bits + 1 wide, CF on top
            const u32 k = Op == RCL ? n : bits + 1 - n;
            const u64 w = v << k | v >> (bits + 1 - k);
            r = T(w);
            cf = w >> bits & 1;
        }
        of = Op == RCL ? cf ^ msb(r) : msb(r) ^ (r >> (bits - 2) & 1);
        c.f.set_cf_of(cf, of);
        return r;
    }
    if (Op == SHL || Op == SAL) {
        const u64 x = u64(a) << n;
        r = T(x);
        cf = x >> bits & 1;
        if (sizeof(T) == 1 && n % 8 == 0) cf = a & 1;  // the 386 treats 16 and 24 like 8 here
        of = cf ^ msb(r);
    } else {
        const int64_t x = Op == SAR ? int64_t(S<T>(a)) : int64_t(a);
        r = T(x >> n);
        cf = x >> (n - 1) & 1;
        if (sizeof(T) == 1 && n % 8 == 0) cf = msb(a);
        of = msb(r) ^ (r >> (bits - 2) & 1);
    }
    set_result(c.f, r);
    c.f.cin = 0;
    c.f.set_cf_of(cf, of);
    return r;
}
template <int Op, int Place, class T, bool UseCl> H(h_shift) {
    const u32 n = (UseCl ? c.r[ECX] : i->imm) & 31;
    modify_operand<T>(c, i, Place, [&](T a) ALWAYS { return shift_op<Op, T>(c, a, n); });
    NEXT;
}

template <bool Right, int Place, class T, bool UseCl> H(h_shld) {
    constexpr int bits = kBits<T>;
    const u32 n = (UseCl ? c.r[ECX] : i->imm) & 31;
    const T b = get<T>(c, i->reg);
    modify_operand<T>(c, i, Place, [&](T a) ALWAYS {
        if (n == 0) return a;
        // 16-bit counts above 16 keep shifting in the source register.
        T r;
        bool cf;
        if (Right) {
            const u64 v = sizeof(T) == 2 ? u64(b) << 32 | u64(b) << 16 | a : u64(b) << 32 | a;
            r = T(v >> n);
            cf = v >> (n - 1) & 1;
        } else {
            const u64 v = sizeof(T) == 2 ? u64(a) << 32 | u64(b) << 16 | b : u64(a) << 32 | b;
            r = T(v << n >> 32);
            cf = v >> (32 + bits - n) & 1;
        }
        set_result(c.f, r);
        c.f.cin = 0;
        c.f.set_cf_of(cf, msb(a) != msb(r));
        return r;
    });
    NEXT;
}

// --- bits

enum { BT, BTS, BTR, BTC };
template <int Op, int Place, class T, bool Imm> H(h_bt) {
    constexpr u32 bits = kBits<T>;
    const T index = Imm ? T(i->imm) : get<T>(c, i->reg);
    const T bit = T(T(1) << (index & (bits - 1)));
    auto f = [&](T a) ALWAYS {
        c.f.set_cf_of(a & bit, c.f.of());
        return Op == BTS ? T(a | bit) : Op == BTR ? T(a & ~bit) : T(a ^ bit);
    };
    if constexpr (Place == ops::INMEM) {
        // A bit number from a register may reach outside the operand.
        const u32 reach = Imm ? 0 : u32(int32_t(S<T>(index)) >> (bits == 16 ? 4 : 5)) * u32(sizeof(T));
        const u32 off = (address(c, i) + reach) & i->amask;
        if constexpr (Op == BT) f(c.read<T>(i, i->seg, off));
        else modify<T>(c, i, off, f);
    } else {
        const T r = f(get<T>(c, i->rm));
        if (Op != BT) put<T>(c, i->rm, r);
    }
    NEXT;
}

template <bool Reverse, int Place, class T> H(h_bscan) {
    const T a = operand<T>(c, i, Place);
    set_flag_bits(c.f, F_ZF, a ? 0 : F_ZF);
    if (a) put<T>(c, i->reg, T(Reverse ? 31 - __builtin_clz(a) : __builtin_ctz(a)));
    NEXT;
}

template <int CC, int Place> H(h_setcc) {
    const u8 v = cond<CC>(c.f);
    if (Place == ops::INMEM) c.write<u8>(i, i->seg, address(c, i), v);
    else put<u8>(c, i->rm, v);
    NEXT;
}

// --- moving data

template <bool Signed, class From, int Place, class T> H(h_movx) {
    const From v = operand<From>(c, i, Place);
    put<T>(c, i->reg, Signed ? T(S<From>(v)) : T(v));
    NEXT;
}
template <class T> H(h_lea) { put<T>(c, i->reg, T(address(c, i))); NEXT; }
template <int Place, class T> H(h_xchg) {
    const T b = get<T>(c, i->reg);
    T old;
    modify_operand<T>(c, i, Place, [&](T a) ALWAYS { old = a; return b; });
    put<T>(c, i->reg, old);
    NEXT;
}
H(h_xlat) {
    set_acc<u8>(c, c.read<u8>(i, i->seg, (c.r[EBX] + acc<u8>(c)) & i->amask));
    NEXT;
}

template <class T> H(h_push_reg) { push<T>(c, i, get<T>(c, i->rm)); NEXT; }
template <class T> H(h_push_mem) { push<T>(c, i, c.read<T>(i, i->seg, address(c, i))); NEXT; }
template <class T> H(h_push_imm) { push<T>(c, i, T(i->imm)); NEXT; }
template <class T> H(h_push_seg) {  // the 32-bit form moves ESP by 4 but writes 2 bytes
    const u32 sp = (c.r[ESP] - u32(sizeof(T))) & c.sp_mask;
    c.write<u16>(i, SS, sp, c.seg[i->aux].sel);
    c.r[ESP] = merge(c.r[ESP], sp, c.sp_mask);
    NEXT;
}
template <class T> H(h_pop_reg) {
    const T v = peek<T>(c, i, 0);
    drop(c, sizeof(T));
    put<T>(c, i->rm, v);
    NEXT;
}
template <class T> H(h_pop_mem) {
    const T v = peek<T>(c, i, 0);
    const u32 sp = c.r[ESP];
    drop(c, sizeof(T));  // an address that uses ESP sees the new value
    const u32 off = address(c, i), after = c.r[ESP];
    c.r[ESP] = sp;
    c.write<T>(i, i->seg, off, v);
    c.r[ESP] = after;
    NEXT;
}
// STI and a load of SS keep interrupts away until the next instruction is done. If nothing is waiting, and if that instruction surely runs
// before run() has the next look, there is nothing to do.
EMU_INLINE void hold_interrupts(Cpu& c, Cpu::Inhibit what) {
    if (!c.irq_line && !c.event && c.budget > 1 && !(c.eflags & F_TF)) return;
    c.inhibit = what;
    c.event = 1;
}
template <class T, bool Stack> H(h_pop_seg) {
    const u32 sp = merge(c.r[ESP], c.r[ESP] + u32(sizeof(T)), c.sp_mask);
    c.load_seg(i, i->aux, peek<u16>(c, i, 0));
    c.r[ESP] = sp;
    if (Stack) {
        hold_interrupts(c, Cpu::TRAPS);
        END_BLOCK;
    }
    NEXT;
}
template <class T> H(h_pusha) {
    // The 386 writes the lowest address (EDI) first, which shows when a later write faults.
    const u32 sp = c.r[ESP] - 8 * u32(sizeof(T));
    for (int n = 0; n < 8; n++) c.write<T>(i, SS, (sp + u32(n) * u32(sizeof(T))) & c.sp_mask, T(c.r[7 - n]));
    c.r[ESP] = merge(c.r[ESP], sp, c.sp_mask);
    NEXT;
}
template <class T> H(h_popa) {
    // The one exception to the fault rule: the 386 keeps the registers it has already loaded. ESP stays, so a
    // repeat gives the same result.
    u32 old_sp = 0;
    for (int n = 0; n < 8; n++) {
        const T v = peek<T>(c, i, u32(n) * u32(sizeof(T)));
        if (n != 3) put<T>(c, u8((7 - n) * 4), v);
        else old_sp = v;
    }
    // With a 16-bit stack POPAD loads the upper half of ESP from the slot that is otherwise ignored.
    if (sizeof(T) == 4) c.r[ESP] = merge(old_sp, c.r[ESP], c.sp_mask);
    drop(c, 8 * sizeof(T));
    NEXT;
}
// In virtual 8086 mode these belong to the monitor program, unless it has given the I/O privilege away.
EMU_INLINE void v86_sensitive(Cpu& c, const Insn* i) { if (EMU_UNLIKELY(c.v86()) && c.iopl() < 3) c.fault(i, EX_GP); }
template <class T> H(h_pushf) {
    v86_sensitive(c, i);
    push<T>(c, i, T(c.get_eflags() & ~(F_RF | F_VM)));
    NEXT;
}
template <class T> H(h_popf) {
    v86_sensitive(c, i);
    const T v = peek<T>(c, i, 0);
    drop(c, sizeof(T));
    c.set_eflags(v, c.loadable_flags(sizeof(T)));
    END_BLOCK;
}
template <class T> H(h_enter) {
    const u32 m = c.sp_mask;
    u32 sp = (c.r[ESP] - u32(sizeof(T))) & m, bp = c.r[EBP];
    c.write<T>(i, SS, sp, T(bp));
    const u32 frame = merge(c.r[ESP], sp, m);
    for (u32 n = 1; n < i->imm2; n++) {
        bp = (bp - u32(sizeof(T))) & m;
        const T v = c.read<T>(i, SS, bp);
        sp = (sp - u32(sizeof(T))) & m;
        c.write<T>(i, SS, sp, v);
    }
    if (i->imm2) {
        sp = (sp - u32(sizeof(T))) & m;
        c.write<T>(i, SS, sp, T(frame));
    }
    sp = (sp - i->imm) & m;
    c.check_write(i, SS, sp, 1);  // the new stack pointer has to be usable
    put<T>(c, EBP * 4, T(frame));
    c.r[ESP] = merge(c.r[ESP], sp, m);
    NEXT;
}
template <class T> H(h_leave) {
    const u32 sp = c.r[EBP] & c.sp_mask;
    const T v = c.read<T>(i, SS, sp);
    c.r[ESP] = merge(c.r[ESP], sp + u32(sizeof(T)), c.sp_mask);
    put<T>(c, EBP * 4, v);
    NEXT;
}

template <int Place, class T> H(h_mov_rm_seg) {
    const u16 sel = c.seg[i->aux].sel;
    if (Place == ops::INMEM) c.write<u16>(i, i->seg, address(c, i), sel);
    else put<T>(c, i->rm, sel);
    NEXT;
}
template <int Place, bool Stack> H(h_mov_seg) {
    c.load_seg(i, i->aux, operand<u16>(c, i, Place));
    if (Stack) {
        hold_interrupts(c, Cpu::TRAPS);
        END_BLOCK;
    }
    NEXT;
}
template <class T> H(h_load_far) {
    const u32 off = address(c, i);
    const T v = c.read<T>(i, i->seg, off);
    const u16 sel = c.read<u16>(i, i->seg, (off + u32(sizeof(T))) & i->amask);
    c.load_seg(i, i->aux, sel);
    put<T>(c, i->reg, v);
    NEXT;
}

// --- jumps. disp: mask of the operand size. imm: target of relative jumps, counted from the start of the block

template <int CC> H(h_jcc) {
    if (cond<CC>(c.f)) {
        const u32 target = (c.eip + i->imm) & i->disp;
        check_target(c, i, target);
        c.eip = target;
    } else {
        c.eip = next_eip(c, i);
    }
    DISPATCH;
}
H(h_jmp_rel) {
    const u32 target = (c.eip + i->imm) & i->disp;
    check_target(c, i, target);
    c.eip = target;
    DISPATCH;
}
template <class T> H(h_call_rel) {
    const u32 target = (c.eip + i->imm) & i->disp;
    check_target(c, i, target);
    push<T>(c, i, T(next_eip(c, i)));
    c.eip = target;
    DISPATCH;
}
enum { LOOPNE, LOOPE, LOOP, JCXZ };
template <int Op> H(h_loop) {
    const u32 count = Op == JCXZ ? c.r[ECX] & i->amask : (c.r[ECX] - 1) & i->amask;
    bool taken = Op == JCXZ ? count == 0 : count != 0;
    if (Op == LOOPNE) taken = taken && !c.f.zf();
    if (Op == LOOPE) taken = taken && c.f.zf();
    u32 target = next_eip(c, i);
    if (taken) {
        target = (c.eip + i->imm) & i->disp;
        check_target(c, i, target);
    }
    if (Op != JCXZ) c.r[ECX] = merge(c.r[ECX], count, i->amask);
    c.eip = target;
    DISPATCH;
}
template <int Place, class T> H(h_jmp_ind) {
    const u32 target = operand<T>(c, i, Place);
    check_target(c, i, target);
    c.eip = target;
    DISPATCH;
}
template <int Place, class T> H(h_call_ind) {
    const u32 target = operand<T>(c, i, Place);
    check_target(c, i, target);
    push<T>(c, i, T(next_eip(c, i)));
    c.eip = target;
    DISPATCH;
}

EMU_INLINE void far_jump(Cpu& c, const Insn* i, u16 sel, u32 target) {  // real and virtual 8086 mode
    check_target(c, i, target);
    c.load_seg_real(CS, sel);
    c.eip = target;
}
template <class T> EMU_INLINE void far_call(Cpu& c, const Insn* i, u16 sel, u32 target) {
    const u32 sp = (c.r[ESP] - u32(sizeof(T))) & c.sp_mask, sp2 = (sp - u32(sizeof(T))) & c.sp_mask;
    c.write<T>(i, SS, sp, c.seg[CS].sel);
    c.write<T>(i, SS, sp2, T(next_eip(c, i)));
    far_jump(c, i, sel, target);
    c.r[ESP] = merge(c.r[ESP], sp2, c.sp_mask);
}
template <class T, bool Call> EMU_INLINE void far_transfer(Cpu& c, const Insn* i, u16 sel, u32 target) {
    if (c.prot) c.far_jump(i, sel, target, sizeof(T), Call);
    else if (Call) far_call<T>(c, i, sel, target);
    else far_jump(c, i, sel, target);
}
template <class T, bool Call> H(h_far_direct) {
    far_transfer<T, Call>(c, i, i->imm2, i->imm);
    DISPATCH;
}
template <class T, bool Call> H(h_far_mem) {
    const u32 off = address(c, i);
    const T target = c.read<T>(i, i->seg, off);
    const u16 sel = c.read<u16>(i, i->seg, (off + u32(sizeof(T))) & i->amask);
    far_transfer<T, Call>(c, i, sel, target);
    DISPATCH;
}
template <class T> H(h_ret_near) {
    const T target = peek<T>(c, i, 0);
    check_target(c, i, target);
    drop(c, u32(sizeof(T)) + i->imm);
    c.eip = target;
    DISPATCH;
}
template <class T> H(h_ret_far) {
    if (c.prot) {
        c.far_return(i, sizeof(T), i->imm, false);
        DISPATCH;
    }
    const T target = peek<T>(c, i, 0);
    const u16 sel = u16(peek<T>(c, i, sizeof(T)));
    far_jump(c, i, sel, target);
    drop(c, 2 * u32(sizeof(T)) + i->imm);
    DISPATCH;
}
template <class T> H(h_iret) {
    if (c.prot) {
        c.far_return(i, sizeof(T), 0, true);
        DISPATCH;
    }
    v86_sensitive(c, i);
    const T target = peek<T>(c, i, 0);
    const u16 sel = u16(peek<T>(c, i, sizeof(T)));
    const T flags = peek<T>(c, i, 2 * sizeof(T));
    far_jump(c, i, sel, target);
    drop(c, 3 * sizeof(T));
    c.set_eflags(flags, c.loadable_flags(sizeof(T)) | (sizeof(T) == 4 ? F_RF : 0));
    DISPATCH;
}
H(h_int) {
    if (i->aux) v86_sensitive(c, i);  // INT n, not INT3, INTO and INT1
    c.interrupt(int(i->imm), next_eip(c, i), i);
    DISPATCH;
}
H(h_into) {
    if (c.f.of()) { [[clang::musttail]] return h_int(c, i); }
    END_BLOCK;
}
template <class T> H(h_bound) {
    const u32 off = address(c, i);
    const S<T> v = S<T>(get<T>(c, i->reg)), lo = S<T>(c.read<T>(i, i->seg, off)), hi = S<T>(c.read<T>(i, i->seg, (off + u32(sizeof(T))) & i->amask));
    if (v < lo || v > hi) c.fault(i, EX_BR);
    NEXT;
}

// --- strings. Registers are updated after every element, so a fault or an interrupt can stop a repeated
// instruction in the middle and it resumes where it was.

template <class T> EMU_INLINE u32 stride(const Cpu& c) { return c.eflags & F_DF ? u32(-int32_t(sizeof(T))) : u32(sizeof(T)); }
EMU_INLINE void advance(Cpu& c, const Insn* i, int reg, u32 by) { c.r[reg] = merge(c.r[reg], c.r[reg] + by, i->amask); }

// Runs `one` until the count is used up, `one` returns false, or run() wants attention.
#define REPEAT(one)                                                             \
    while (c.r[ECX] & i->amask) {                                              \
        const bool go_on = one();                                              \
        advance(c, i, ECX, ~0u);                                               \
        if (!go_on) break;                                                     \
        if (EMU_UNLIKELY(c.event) && c.r[ECX] & i->amask) {                    \
            c.eip += i->off;                                                   \
            [[clang::musttail]] return dispatch(c, i);                         \
        }                                                                      \
    }

// How many elements from `off` on are in the same page of ordinary memory and inside of the segment, at most `count`. `p` gets their place.
template <class T> EMU_INLINE u32 stretch(const Cpu& c, const Insn* i, int s, u32 off, u32 count, bool write, u8*& p) {
    const Segment& sg = c.seg[s];
    const Window& w = write ? sg.writable : sg.readable;
    const u32 la = sg.base + off, page = la >> 12;
    const Tlb& t = (write ? c.tlb->write : c.tlb->read)[page % TlbSet::kSize];
    if (t.tag != page || uint64_t(off) - w.low > w.span) return 0;
    p = reinterpret_cast<u8*>(la + t.addend);
    uint64_t bytes = std::min<uint64_t>(0x1000 - (la & 0xFFF), w.span - (off - w.low) + 1);
    bytes = std::min(bytes, uint64_t(i->amask) - off + 1);
    return u32(std::min<uint64_t>(count, bytes / sizeof(T)));
}
// The same as many rounds of REPEAT, for as long as nothing can happen in between: in ordinary memory, upwards, without an event.
template <class T> EMU_NOINLINE void copy_stretch(Cpu& c, const Insn* i) {
    while (const u32 count = (c.r[ECX] & i->amask) - 1) {  // one is done but not counted yet
        u8 *from, *to;
        u32 n = stretch<T>(c, i, i->seg, c.r[ESI] & i->amask, count, false, from);
        if (n) n = stretch<T>(c, i, ES, c.r[EDI] & i->amask, n, true, to);
        const size_t bytes = n * sizeof(T);
        if (!n || size_t(to - from) < bytes) return;  // copying upwards into the source repeats a pattern: one by one
        std::memmove(to, from, bytes);
        advance(c, i, ECX, 0 - n);
        advance(c, i, ESI, u32(bytes));
        advance(c, i, EDI, u32(bytes));
    }
}
template <class T> EMU_NOINLINE void fill_stretch(Cpu& c, const Insn* i) {
    while (const u32 count = (c.r[ECX] & i->amask) - 1) {  // one is done but not counted yet
        u8* to;
        const u32 n = stretch<T>(c, i, ES, c.r[EDI] & i->amask, count, true, to);
        if (!n) return;
        const T v = acc<T>(c);
        for (u32 k = 0; k < n; k++) std::memcpy(to + k * sizeof(T), &v, sizeof v);
        advance(c, i, ECX, 0 - n);
        advance(c, i, EDI, n * u32(sizeof(T)));
    }
}

template <bool Rep, class T> H(h_movs) {
    const u32 d = stride<T>(c);
    auto one = [&]() ALWAYS {
        const T v = c.read<T>(i, i->seg, c.r[ESI] & i->amask);
        c.write<T>(i, ES, c.r[EDI] & i->amask, v);
        advance(c, i, ESI, d);
        advance(c, i, EDI, d);
        if (Rep && d == sizeof(T) && !c.event) copy_stretch<T>(c, i);
        return true;
    };
    if constexpr (Rep) { REPEAT(one) } else one();
    NEXT;
}
template <bool Rep, class T> H(h_stos) {
    const u32 d = stride<T>(c);
    auto one = [&]() ALWAYS {
        c.write<T>(i, ES, c.r[EDI] & i->amask, acc<T>(c));
        advance(c, i, EDI, d);
        if (Rep && d == sizeof(T) && !c.event) fill_stretch<T>(c, i);
        return true;
    };
    if constexpr (Rep) { REPEAT(one) } else one();
    NEXT;
}
template <bool Rep, class T> H(h_lods) {
    const u32 d = stride<T>(c);
    auto one = [&]() ALWAYS {
        set_acc<T>(c, c.read<T>(i, i->seg, c.r[ESI] & i->amask));
        advance(c, i, ESI, d);
        return true;
    };
    if constexpr (Rep) { REPEAT(one) } else one();
    NEXT;
}
template <class T> EMU_INLINE void check_port(Cpu& c, const Insn* i, u16 port) { if (EMU_UNLIKELY(c.io_mapped())) c.check_io(i, port, sizeof(T)); }
template <bool Rep, class T> H(h_ins) {
    const u32 d = stride<T>(c);
    check_port<T>(c, i, u16(c.r[EDX]));
    auto one = [&]() ALWAYS {
        const u32 off = c.r[EDI] & i->amask;
        if (!c.write_ptr<T>(ES, off)) c.check_write(i, ES, off, sizeof(T));  // reading a port cannot be undone
        c.write<T>(i, ES, off, T(c.bus().io_read(u16(c.r[EDX]), sizeof(T))));
        advance(c, i, EDI, d);
        if (Rep && d == sizeof(T) && !c.event) {
            u8* to;
            u32 n = stretch<T>(c, i, ES, c.r[EDI] & i->amask, (c.r[ECX] & i->amask) - 1, true, to);
            if (n && (n = c.bus().io_read_block(u16(c.r[EDX]), to, n, sizeof(T)))) {
                advance(c, i, ECX, 0 - n);
                advance(c, i, EDI, n * u32(sizeof(T)));
            }
        }
        return true;
    };
    if constexpr (Rep) { REPEAT(one) } else one();
    END_BLOCK;
}
template <bool Rep, class T> H(h_outs) {
    const u32 d = stride<T>(c);
    check_port<T>(c, i, u16(c.r[EDX]));
    auto one = [&]() ALWAYS {
        const T v = c.read<T>(i, i->seg, c.r[ESI] & i->amask);
        c.bus().io_write(u16(c.r[EDX]), v, sizeof(T));
        advance(c, i, ESI, d);
        if (Rep && d == sizeof(T) && !c.event) {
            u8* from;
            u32 n = stretch<T>(c, i, i->seg, c.r[ESI] & i->amask, (c.r[ECX] & i->amask) - 1, false, from);
            if (n && (n = c.bus().io_write_block(u16(c.r[EDX]), from, n, sizeof(T)))) {
                advance(c, i, ECX, 0 - n);
                advance(c, i, ESI, n * u32(sizeof(T)));
            }
        }
        return true;
    };
    if constexpr (Rep) { REPEAT(one) } else one();
    END_BLOCK;
}
template <int Rep, class T> H(h_cmps) {
    const u32 d = stride<T>(c);
    auto one = [&]() ALWAYS {
        const T a = c.read<T>(i, i->seg, c.r[ESI] & i->amask);
        const T b = c.read<T>(i, ES, c.r[EDI] & i->amask);
        alu_op<CMP, T>(c, a, b);
        advance(c, i, ESI, d);
        advance(c, i, EDI, d);
        return c.f.zf() == (Rep == ops::REP_E);
    };
    if constexpr (Rep != ops::REP_NONE) { REPEAT(one) } else one();
    NEXT;
}
template <int Rep, class T> H(h_scas) {
    const u32 d = stride<T>(c);
    auto one = [&]() ALWAYS {
        const T b = c.read<T>(i, ES, c.r[EDI] & i->amask);
        alu_op<CMP, T>(c, acc<T>(c), b);
        advance(c, i, EDI, d);
        return c.f.zf() == (Rep == ops::REP_E);
    };
    if constexpr (Rep != ops::REP_NONE) { REPEAT(one) } else one();
    NEXT;
}

// --- ports

template <class T, bool Dx> H(h_in) {
    const u16 port = Dx ? u16(c.r[EDX]) : u16(i->imm);
    check_port<T>(c, i, port);
    set_acc<T>(c, T(c.bus().io_read(port, sizeof(T))));
    NEXT;
}
template <class T, bool Dx> H(h_out) {
    const u16 port = Dx ? u16(c.r[EDX]) : u16(i->imm);
    check_port<T>(c, i, port);
    c.bus().io_write(port, acc<T>(c), sizeof(T));
    END_BLOCK;
}

// --- accumulator and flags

template <class T> H(h_cbw) { if (sizeof(T) == 2) set_acc<u16>(c, u16(int8_t(c.r[EAX]))); else c.r[EAX] = u32(int16_t(c.r[EAX])); NEXT; }
template <class T> H(h_cwd) { put<T>(c, EDX * 4, msb(acc<T>(c)) ? T(~T(0)) : T(0)); NEXT; }
H(h_lahf) { put<u8>(c, 1, u8(c.get_eflags())); NEXT; }
H(h_sahf) { set_flag_bits(c.f, F_CF | F_PF | F_AF | F_ZF | F_SF, get<u8>(c, 1) & (F_CF | F_PF | F_AF | F_ZF | F_SF)); NEXT; }
H(h_salc) { set_acc<u8>(c, c.f.cf() ? 0xFF : 0); NEXT; }

EMU_INLINE void set_decimal(Flags& f, u8 al, bool af, bool cf, bool of) {
    set_result(f, al);
    f.cin = af ? F_AF : 0;
    f.set_cf_of(cf, of);
}
template <bool Sub> H(h_daa) {
    const u8 old = acc<u8>(c);
    const bool old_cf = c.f.cf();
    u8 al = old;
    bool af = false, cf = false;
    if ((old & 0xF) > 9 || c.f.af()) {
        al = Sub ? u8(al - 6) : u8(al + 6);
        cf = old_cf || (Sub ? old < 6 : old > 0xF9);
        af = true;
    }
    if (old > 0x99 || old_cf) {
        al = Sub ? u8(al - 0x60) : u8(al + 0x60);
        cf = true;
    }
    set_decimal(c.f, al, af, cf, Sub ? msb(u8(old & ~al)) : msb(u8(al & ~old)));
    set_acc<u8>(c, al);
    NEXT;
}
template <bool Sub> H(h_aaa) {
    const bool adjust = (c.r[EAX] & 0xF) > 9 || c.f.af();
    u16 ax = u16(c.r[EAX]);
    if (adjust) ax = Sub ? u16(ax - 0x106) : u16(ax + 0x106);
    set_acc<u16>(c, ax & 0xFF0F);
    set_decimal(c.f, u8(ax & 0xF), adjust, adjust, false);
    NEXT;
}
H(h_aam) {
    const u8 al = acc<u8>(c), base = u8(i->imm);
    if (!base) {
        set_logic(c.f, u8(al >> 1));  // left over from the division the 386 has started
        c.fault(i, EX_DE);
    }
    set_acc<u16>(c, u16((al / base) << 8 | al % base));
    set_logic(c.f, u8(al % base));
    NEXT;
}
H(h_aad) {
    const u8 al = u8(c.r[EAX] + (c.r[EAX] >> 8 & 0xFF) * i->imm);
    set_acc<u16>(c, al);
    set_logic(c.f, al);
    NEXT;
}
H(h_clc) { c.f.set_cf_of(false, c.f.of()); NEXT; }
H(h_stc) { c.f.set_cf_of(true, c.f.of()); NEXT; }
H(h_cmc) { c.f.set_cf_of(!c.f.cf(), c.f.of()); NEXT; }
H(h_cld) { c.eflags &= ~F_DF; NEXT; }
H(h_std) { c.eflags |= F_DF; NEXT; }
EMU_INLINE void io_sensitive(Cpu& c, const Insn* i) { if (EMU_UNLIKELY(c.io_sensitive())) c.fault(i, EX_GP); }
H(h_cli) { io_sensitive(c, i); c.eflags &= ~F_IF; NEXT; }
H(h_sti) {
    io_sensitive(c, i);
    if (!(c.eflags & F_IF)) {
        c.eflags |= F_IF;
        hold_interrupts(c, Cpu::INTERRUPTS);
    }
    END_BLOCK;
}

// --- system

EMU_INLINE void privileged(Cpu& c, const Insn* i) { if (EMU_UNLIKELY(c.cpl != 0)) c.fault(i, EX_GP); }
H(h_nop) { NEXT; }
H(h_resync) {
    c.budget += c.block->count - (i - c.block->insns);  // the rest of the block did not run
    c.eip += i->off;
    DISPATCH;
}
H(h_hlt) { privileged(c, i); c.eip = next_eip(c, i); c.halted = true; }
H(h_wait) {
    if ((c.cr0 & (CR0_MP | CR0_TS)) == (CR0_MP | CR0_TS)) c.fault(i, EX_NM);
    if (EMU_UNLIKELY(!c.fpu_ready(i))) { [[clang::musttail]] return h_resync(c, i); }
    NEXT;
}
H(h_fpu) {
    if (EMU_UNLIKELY(c.cr0 & (CR0_EM | CR0_TS))) c.fault(i, EX_NM);
    if (EMU_UNLIKELY(!c.fpu_execute(i))) { [[clang::musttail]] return h_resync(c, i); }
    NEXT;
}
// Without a coprocessor its instructions do nothing, which is how software finds out.
template <int Place> H(h_esc) {
    if (c.cr0 & (CR0_EM | CR0_TS)) c.fault(i, EX_NM);
    if (Place == ops::INMEM) c.read<u8>(i, i->seg, address(c, i));
    NEXT;
}
H(h_clts) { privileged(c, i); c.cr0 &= ~CR0_TS; NEXT; }
template <bool Idt, class T> H(h_store_table) {
    const TableReg& t = Idt ? c.idtr : c.gdtr;
    const u32 off = address(c, i);
    c.write<u16>(i, i->seg, off, u16(t.limit));
    c.write<u32>(i, i->seg, (off + 2) & i->amask, t.base);
    NEXT;
}
template <bool Idt, class T> H(h_load_table) {
    privileged(c, i);
    const u32 off = address(c, i);
    const u32 limit = c.read<u16>(i, i->seg, off), base = c.read<u32>(i, i->seg, (off + 2) & i->amask);
    (Idt ? c.idtr : c.gdtr) = {sizeof(T) == 2 ? base & 0xFFFFFF : base, limit};
    NEXT;
}
template <int Place, class T> H(h_smsw) {  // a 32-bit register gets all of CR0
    if (Place == ops::INMEM) c.write<u16>(i, i->seg, address(c, i), u16(c.cr0));
    else put<T>(c, i->rm, T(c.cr0));
    NEXT;
}
template <int Place> H(h_lmsw) {  // can set PE but not clear it
    privileged(c, i);
    c.set_cr0(i, (c.cr0 & ~0xEu) | (operand<u16>(c, i, Place) & 0xF));
    END_BLOCK;
}
// SLDT STR LLDT LTR
template <int Place> H(h_task_reg) {
    if (i->aux < 2) {
        const u16 sel = i->aux ? c.tss_sel : c.ldt_sel;
        if (Place == ops::INMEM) c.write<u16>(i, i->seg, address(c, i), sel);
        else put<u16>(c, i->rm, sel);
    } else {
        privileged(c, i);
        const u16 sel = operand<u16>(c, i, Place);
        if (i->aux == 2) c.load_ldt(i, sel);
        else c.load_task(i, sel);
    }
    NEXT;
}
template <int What, int Place> H(h_verify) {  // VERR VERW: only ZF tells the answer
    Descriptor d;
    const bool yes = c.look(i, operand<u16>(c, i, Place), What == 0 ? Cpu::READ : Cpu::WRITE, d);
    set_flag_bits(c.f, F_ZF, yes ? F_ZF : 0);
    NEXT;
}
template <bool Limit, int Place, class T> H(h_look) {  // LAR LSL
    Descriptor d;
    const bool yes = c.look(i, operand<u16>(c, i, Place), Limit ? Cpu::LIMIT : Cpu::ACCESS, d);
    set_flag_bits(c.f, F_ZF, yes ? F_ZF : 0);
    if (yes) put<T>(c, i->reg, T(Limit ? d.limit() : d.hi & 0x00FFFF00));
    NEXT;
}
template <int Place> H(h_arpl) {  // writes only if something changes, so a read-only operand can be fine
    const u16 rpl = get<u16>(c, i->reg) & 3, a = operand<u16>(c, i, Place), b = u16((a & ~3) | rpl);
    const bool raised = (a & 3) < rpl;
    if (raised && Place == ops::INMEM) c.write<u16>(i, i->seg, address(c, i), b);
    if (raised && Place == ops::INREG) put<u16>(c, i->rm, b);
    set_flag_bits(c.f, F_ZF, raised ? F_ZF : 0);
    NEXT;
}

enum { CONTROL, DEBUG, TEST };
EMU_INLINE int debug_register(Cpu& c, const Insn* i) {
    if (c.dr[7] & 1u << 13) {  // the debugger protects its registers
        c.set_dr7(c.dr[7] & ~(1u << 13));
        c.dr[6] |= 1u << 13;
        c.fault(i, EX_DB);
    }
    if (i->aux != 4 && i->aux != 5) return i->aux;
    if (c.cr4 & CR4_DE) c.fault(i, EX_UD);
    return i->aux + 2;
}
H(h_mov_from_ctl) {
    privileged(c, i);
    u32 v;
    if (i->imm2 == DEBUG) v = c.dr[debug_register(c, i)];
    else if (i->imm2 == TEST) v = c.tr[i->aux];
    else v = i->aux == 0 ? c.cr0 : i->aux == 2 ? c.cr2 : i->aux == 3 ? c.cr3 : c.cr4;
    put<u32>(c, i->rm, v);
    NEXT;
}
H(h_mov_to_ctl) {
    privileged(c, i);
    const u32 v = get<u32>(c, i->rm);
    if (i->imm2 == DEBUG) {
        const int n = debug_register(c, i);
        if (n == 7) c.set_dr7(v);
        else c.dr[n] = n == 6 ? (v & 0xE00F) | 0xFFFF0FF0 : v;
    } else if (i->imm2 == TEST) c.tr[i->aux] = v;
    else if (i->aux == 0) c.set_cr0(i, v);
    else if (i->aux == 2) c.cr2 = v;
    else if (i->aux == 4) c.set_cr4(i, v);
    else {
        c.cr3 = v;
        c.flush_tlb();
    }
    END_BLOCK;
}

// --- added by the 486

template <int Place, class T> H(h_cmpxchg) {
    const T b = get<T>(c, i->reg);
    T old;
    modify_operand<T>(c, i, Place, [&](T a) ALWAYS {
        old = a;
        alu_op<CMP, T>(c, acc<T>(c), a);
        return c.f.zf() ? b : a;
    });
    if (!c.f.zf()) set_acc<T>(c, old);
    NEXT;
}
template <int Place, class T> H(h_xadd) {
    const T b = get<T>(c, i->reg);
    T old;
    modify_operand<T>(c, i, Place, [&](T a) ALWAYS { old = a; return alu_op<ADD, T>(c, a, b); });
    if (Place == ops::INMEM || i->reg != i->rm) put<T>(c, i->reg, old);
    NEXT;
}
H(h_cache) { privileged(c, i); NEXT; }  // INVD WBINVD: there is no cache to empty
H(h_invlpg) {
    privileged(c, i);
    c.flush_page(c.seg[i->seg].base + address(c, i));
    END_BLOCK;
}
H(h_bswap) { put<u32>(c, i->rm, __builtin_bswap32(get<u32>(c, i->rm))); NEXT; }

// --- added by the Pentium

H(h_cmpxchg8b) {
    const u32 off = address(c, i);
    c.check_write(i, i->seg, off, 8);
    const u32 lo = c.read<u32>(i, i->seg, off), hi = c.read<u32>(i, i->seg, (off + 4) & i->amask);
    const bool same = lo == c.r[EAX] && hi == c.r[EDX];
    c.write<u32>(i, i->seg, off, same ? c.r[EBX] : lo);
    c.write<u32>(i, i->seg, (off + 4) & i->amask, same ? c.r[ECX] : hi);
    if (!same) { c.r[EAX] = lo; c.r[EDX] = hi; }
    set_flag_bits(c.f, F_ZF, same ? F_ZF : 0);
    NEXT;
}
H(h_cpuid) {
    enum : u32 { FPU = 1, DE = 1 << 2, PSE = 1 << 3, TSC = 1 << 4, MSR = 1 << 5, MCE = 1 << 7, CX8 = 1 << 8 };
    const u32 leaf = c.r[EAX];
    c.r[EAX] = c.r[EBX] = c.r[ECX] = c.r[EDX] = 0;
    if (leaf == 0) {
        c.r[EAX] = 1;
        c.r[EBX] = 0x756E6547;  // GenuineIntel
        c.r[EDX] = 0x49656E69;
        c.r[ECX] = 0x6C65746E;
    } else if (leaf == 1) {
        c.r[EAX] = c.signature();
        c.r[EDX] = FPU | DE | PSE | TSC | MSR | MCE | CX8;
    }
    NEXT;
}
EMU_INLINE void put_pair(Cpu& c, u64 v) { c.r[EAX] = u32(v); c.r[EDX] = u32(v >> 32); }
H(h_rdtsc) {  // ends the block, because guest time only moves between blocks
    if (c.cr4 & CR4_TSD && c.cpl) c.fault(i, EX_GP);
    put_pair(c, c.tsc() + c.tsc_offset);
    END_BLOCK;
}
enum : u32 { MSR_MC_ADDRESS = 0, MSR_MC_TYPE = 1, MSR_TR12 = 0x0E, MSR_TSC = 0x10, MSR_EVENTS = 0x11, MSR_COUNTER0 = 0x12, MSR_COUNTER1 = 0x13 };
H(h_rdmsr) {
    privileged(c, i);
    switch (c.r[ECX]) {
        case MSR_MC_ADDRESS: case MSR_MC_TYPE: put_pair(c, 0); break;
        case MSR_TR12: put_pair(c, c.msr_tr12); break;
        case MSR_TSC: put_pair(c, c.tsc() + c.tsc_offset); break;
        case MSR_EVENTS: put_pair(c, c.msr_events); break;
        case MSR_COUNTER0: case MSR_COUNTER1: put_pair(c, c.counter[c.r[ECX] - MSR_COUNTER0]); break;
        default: c.fault(i, EX_GP);
    }
    END_BLOCK;
}
H(h_wrmsr) {
    privileged(c, i);
    const u64 v = u64(c.r[EDX]) << 32 | c.r[EAX];
    switch (c.r[ECX]) {
        case MSR_MC_ADDRESS: case MSR_MC_TYPE: break;
        case MSR_TR12: c.msr_tr12 = u32(v); break;
        case MSR_TSC: c.tsc_offset = v - c.tsc(); break;
        case MSR_EVENTS: c.msr_events = u32(v); break;
        case MSR_COUNTER0: case MSR_COUNTER1: c.counter[c.r[ECX] - MSR_COUNTER0] = v; break;
        default: c.fault(i, EX_GP);
    }
    END_BLOCK;
}

H(h_fault) {
    if (i->imm == EX_PF) c.page_fault(i, i->disp, i->imm2);
    c.fault(i, int(i->imm));
}

}  // namespace

Handler handler_fault() { return h_fault; }
Handler handler_resync() { return h_resync; }

// Compiled code remembers what made the flags and leaves the rest to this function. See pending:: in jit.h.
void resolve_flags(Cpu& c, u32 a, u32 b, u32 r, u32 kind) {
    namespace p = pending;
    const auto sized = [](u32 size, auto f) { if (size == 0) f(u8()); else if (size == 1) f(u16()); else f(u32()); };
    const u32 base = kind & p::BASE;
    if (base >= p::ADC) {
        c.f.set_cf_of((base - p::ADC) & 1, false);
        const u32 form = base - p::ADC;
        sized(form < 4 ? 2 : form < 8 ? 0 : 1, [&](auto t) {
            using T = decltype(t);
            if (form & 2) alu_op<SBB, T>(c, T(a), T(b));
            else alu_op<ADC, T>(c, T(a), T(b));
        });
    } else if (base == p::MUL_WIDE) {
        set_multiplied<MUL, u32>(c.f, u64(a) * b);
    } else if (base == p::IMUL_WIDE) {
        set_multiplied<IMUL, u32>(c.f, u64(int64_t(int32_t(a)) * int32_t(b)));
    } else if (base) {
        sized((base - 1) % 3, [&](auto t) {
            using T = decltype(t);
            switch (base - (base - 1) % 3) {
                case p::ADD: alu_op<ADD, T>(c, T(a), T(b)); break;
                case p::SUB: alu_op<SUB, T>(c, T(a), T(b)); break;
                case p::LOGIC: set_logic(c.f, T(a)); break;
                case p::SHL: shift_op<SHL, T>(c, T(a), b); break;
                case p::SHR: shift_op<SHR, T>(c, T(a), b); break;
                case p::SAR: shift_op<SAR, T>(c, T(a), b); break;
                default: if constexpr (sizeof(T) > 1) imul_trunc<T>(c, T(a), T(b)); break;
            }
        });
    }
    if (const u32 step = kind >> 8) {
        sized((step - 1) % 3, [&](auto t) {
            using T = decltype(t);
            if (step < (p::DEC >> 8)) unary_op<INC, T>(c, T(T(r) - 1));
            else unary_op<DEC, T>(c, T(T(r) + 1));
        });
    }
}

void dispatch(Cpu& c, const Insn*) {
    if (c.budget <= 0 || c.event) return;
    const Insn* n = c.find_block();
    [[clang::musttail]] return n->fn(c, n);
}

// --- tables

namespace ops {
#define T3(h, ...) {h<__VA_ARGS__, u8>, h<__VA_ARGS__, u16>, h<__VA_ARGS__, u32>}
#define T2(h, ...) {h<__VA_ARGS__, u16>, h<__VA_ARGS__, u32>}
#define W2(h) {h<u16>, h<u32>}

#define ALU(op) {T3(h_alu, op, RR), T3(h_alu, op, RM), T3(h_alu, op, MR), T3(h_alu, op, RI), T3(h_alu, op, MI)}
const Handler alu[8][FORMS][3] = {ALU(ADD), ALU(OR), ALU(ADC), ALU(SBB), ALU(AND), ALU(SUB), ALU(XOR), ALU(CMP)};
const Handler test[FORMS][3] = {T3(h_test, RR), {}, T3(h_test, MR), T3(h_test, RI), T3(h_test, MI)};
const Handler mov[FORMS][3] = {T3(h_mov, RR), T3(h_mov, RM), T3(h_mov, MR), T3(h_mov, RI), T3(h_mov, MI)};
#define PLACES(h, op) {T3(h, op, INREG), T3(h, op, INMEM)}
const Handler unary[4][2][3] = {PLACES(h_unary, INC), PLACES(h_unary, DEC), PLACES(h_unary, NOT), PLACES(h_unary, NEG)};
const Handler muldiv[4][2][3] = {PLACES(h_muldiv, MUL), PLACES(h_muldiv, IMUL), PLACES(h_muldiv, DIV), PLACES(h_muldiv, IDIV)};
const Handler imul2[2][2] = {T2(h_imul2, INREG), T2(h_imul2, INMEM)};
const Handler imul3[2][2] = {T2(h_imul3, INREG), T2(h_imul3, INMEM)};
#define SH1(op, p, cl) {h_shift<op, p, u8, cl>, h_shift<op, p, u16, cl>, h_shift<op, p, u32, cl>}
#define SH(op, cl) {SH1(op, INREG, cl), SH1(op, INMEM, cl)}
#define SHIFTS(cl) {SH(ROL, cl), SH(ROR, cl), SH(RCL, cl), SH(RCR, cl), SH(SHL, cl), SH(SHR, cl), SH(SAL, cl), SH(SAR, cl)}
const Handler shift_imm[8][2][3] = SHIFTS(false), shift_cl[8][2][3] = SHIFTS(true);
#define SHD(right, cl) {{h_shld<right, INREG, u16, cl>, h_shld<right, INREG, u32, cl>}, {h_shld<right, INMEM, u16, cl>, h_shld<right, INMEM, u32, cl>}}
const Handler shld_imm[2][2][2] = {SHD(false, false), SHD(true, false)}, shld_cl[2][2][2] = {SHD(false, true), SHD(true, true)};
#define MOVX(s, from) {T2(h_movx, s, from, INREG), T2(h_movx, s, from, INMEM)}
const Handler movx[2][2][2][2] = {{MOVX(false, u8), MOVX(false, u16)}, {MOVX(true, u8), MOVX(true, u16)}};
const Handler lea[2] = W2(h_lea);
const Handler xchg[2][3] = {T3(h_xchg, INREG), T3(h_xchg, INMEM)};
const Handler push_reg[2] = W2(h_push_reg), push_mem[2] = W2(h_push_mem), push_imm[2] = W2(h_push_imm), push_seg[2] = W2(h_push_seg);
const Handler pop_reg[2] = W2(h_pop_reg), pop_mem[2] = W2(h_pop_mem);
const Handler pop_seg[2] = {h_pop_seg<u16, false>, h_pop_seg<u32, false>}, pop_ss[2] = {h_pop_seg<u16, true>, h_pop_seg<u32, true>};
const Handler pusha[2] = W2(h_pusha), popa[2] = W2(h_popa), pushf[2] = W2(h_pushf), popf[2] = W2(h_popf), enter[2] = W2(h_enter), leave[2] = W2(h_leave);
const Handler mov_rm_seg[2][2] = {T2(h_mov_rm_seg, INREG), T2(h_mov_rm_seg, INMEM)};
const Handler mov_seg[2] = {h_mov_seg<INREG, false>, h_mov_seg<INMEM, false>}, mov_ss[2] = {h_mov_seg<INREG, true>, h_mov_seg<INMEM, true>};
const Handler load_far[2] = W2(h_load_far);
#define CC16(X) {X(0), X(1), X(2), X(3), X(4), X(5), X(6), X(7), X(8), X(9), X(10), X(11), X(12), X(13), X(14), X(15)}
#define JCC(n) h_jcc<n>
#define SETCC(n) {h_setcc<n, INREG>, h_setcc<n, INMEM>}
const Handler jcc[16] = CC16(JCC), setcc[16][2] = CC16(SETCC);
const Handler jmp_rel = h_jmp_rel, call_rel[2] = W2(h_call_rel), loop[4] = {h_loop<LOOPNE>, h_loop<LOOPE>, h_loop<LOOP>, h_loop<JCXZ>};
const Handler jmp_ind[2][2] = {T2(h_jmp_ind, INREG), T2(h_jmp_ind, INMEM)}, call_ind[2][2] = {T2(h_call_ind, INREG), T2(h_call_ind, INMEM)};
const Handler jmp_far[2] = {h_far_direct<u16, false>, h_far_direct<u32, false>}, call_far[2] = {h_far_direct<u16, true>, h_far_direct<u32, true>};
const Handler jmp_far_mem[2] = {h_far_mem<u16, false>, h_far_mem<u32, false>}, call_far_mem[2] = {h_far_mem<u16, true>, h_far_mem<u32, true>};
const Handler ret_near[2] = W2(h_ret_near), ret_far[2] = W2(h_ret_far), iret[2] = W2(h_iret);
const Handler int_n = h_int, into = h_into, bound[2] = W2(h_bound);
#define BITS1(op, p, im) {h_bt<op, p, u16, im>, h_bt<op, p, u32, im>}
#define BITS(im) {{BITS1(BT, INREG, im), BITS1(BT, INMEM, im)}, {BITS1(BTS, INREG, im), BITS1(BTS, INMEM, im)}, {BITS1(BTR, INREG, im), BITS1(BTR, INMEM, im)}, {BITS1(BTC, INREG, im), BITS1(BTC, INMEM, im)}}
const Handler bt_reg[4][2][2] = BITS(false), bt_imm[4][2][2] = BITS(true);
const Handler bscan[2][2][2] = {{T2(h_bscan, false, INREG), T2(h_bscan, false, INMEM)}, {T2(h_bscan, true, INREG), T2(h_bscan, true, INMEM)}};
const Handler movs[2][3] = {T3(h_movs, false), T3(h_movs, true)}, stos[2][3] = {T3(h_stos, false), T3(h_stos, true)};
const Handler lods[2][3] = {T3(h_lods, false), T3(h_lods, true)}, ins[2][3] = {T3(h_ins, false), T3(h_ins, true)}, outs[2][3] = {T3(h_outs, false), T3(h_outs, true)};
const Handler cmps[3][3] = {T3(h_cmps, REP_NONE), T3(h_cmps, REP_E), T3(h_cmps, REP_NE)}, scas[3][3] = {T3(h_scas, REP_NONE), T3(h_scas, REP_E), T3(h_scas, REP_NE)};
#define PORT(h, dx) {h<u8, dx>, h<u16, dx>, h<u32, dx>}
const Handler in_imm[3] = PORT(h_in, false), in_dx[3] = PORT(h_in, true), out_imm[3] = PORT(h_out, false), out_dx[3] = PORT(h_out, true);
const Handler xlat = h_xlat, cbw[2] = W2(h_cbw), cwd[2] = W2(h_cwd), lahf = h_lahf, sahf = h_sahf, salc = h_salc;
const Handler daa = h_daa<false>, das = h_daa<true>, aaa = h_aaa<false>, aas = h_aaa<true>, aam = h_aam, aad = h_aad;
const Handler clc = h_clc, stc = h_stc, cmc = h_cmc, cld = h_cld, std = h_std, cli = h_cli, sti = h_sti;
const Handler nop = h_nop, hlt = h_hlt, wait = h_wait, esc[2] = {h_esc<INREG>, h_esc<INMEM>}, clts = h_clts, fpu = h_fpu;
const Handler store_table[2][2] = {T2(h_store_table, false), T2(h_store_table, true)}, load_table[2][2] = {T2(h_load_table, false), T2(h_load_table, true)};
const Handler smsw[2][2] = {T2(h_smsw, INREG), T2(h_smsw, INMEM)}, lmsw[2] = {h_lmsw<INREG>, h_lmsw<INMEM>};
const Handler mov_from_ctl = h_mov_from_ctl, mov_to_ctl = h_mov_to_ctl;
const Handler task_reg[2] = {h_task_reg<INREG>, h_task_reg<INMEM>}, verify[2][2] = {{h_verify<0, INREG>, h_verify<0, INMEM>}, {h_verify<1, INREG>, h_verify<1, INMEM>}};
const Handler look[2][2][2] = {{T2(h_look, false, INREG), T2(h_look, false, INMEM)}, {T2(h_look, true, INREG), T2(h_look, true, INMEM)}}, arpl[2] = {h_arpl<INREG>, h_arpl<INMEM>};
const Handler cache = h_cache, invlpg = h_invlpg, cmpxchg8b = h_cmpxchg8b, cpuid = h_cpuid, rdtsc = h_rdtsc, rdmsr = h_rdmsr, wrmsr = h_wrmsr;
const Handler cmpxchg[2][3] = {T3(h_cmpxchg, INREG), T3(h_cmpxchg, INMEM)}, xadd[2][3] = {T3(h_xadd, INREG), T3(h_xadd, INMEM)}, bswap = h_bswap;
}  // namespace ops
}  // namespace emu
