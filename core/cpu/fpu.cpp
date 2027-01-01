// x87 instructions. As everywhere in the CPU, all memory accesses come first and registers change only after them.
// Results that an unmasked exception prevents are not stored; that decision is made in one place, Op::raise().
#include "../util/state.h"
#include "cpu.h"

namespace emu {

using f80::Env;

void Fpu::init() {
    control = 0x37F;
    status = 0;
    top = used = 0;
    code_sel = data_sel = opcode = 0;
    code_at = data_at = 0;
    ignore_error = false;
}

void Fpu::state(StateIo& s) {
    for (F80& a : reg) s(a.m, a.se);
    s(control, status, top, used, code_sel, data_sel, opcode, code_at, data_at, ignore_error);
    s.check(top < 8);
}

uint16_t Fpu::tag_word() const {
    int v = 0;
    for (int n = 0; n < 8; n++) {
        const f80::Kind k = f80::kind(reg[n]);
        v |= (!(used >> n & 1) ? 3 : k == f80::ZERO ? 1 : k == f80::NORMAL ? 0 : 2) << (2 * n);
    }
    return uint16_t(v);
}
void Fpu::set_tag_word(uint16_t v) {
    used = 0;
    for (int n = 0; n < 8; n++)
        if ((v >> (2 * n) & 3) != 3) used |= uint8_t(1 << n);
}

bool Cpu::fpu_ready(const Insn* i) {
    if (EMU_LIKELY(!(fpu.status & Fpu::ERROR))) return true;
    if (cr0 & CR0_NE) fault(i, EX_MF);
    if (fpu.ignore_error) return true;
    coprocessor_error();
    return !(irq_line && eflags & F_IF);
}

namespace {

enum Arithmetic { ADD, MUL, COM, COMP, SUB, SUBR, DIV, DIVR };  // order of the opcodes

struct Op {
    Cpu& c;
    const Insn* i;
    Fpu& f;
    const uint32_t offset;  // of the memory operand
    Env e;

    Op(Cpu& cpu, const Insn* insn, uint32_t off) : c(cpu), i(insn), f(cpu.fpu), offset(off) {
        static constexpr int kPrecision[4] = {24, 64, 53, 64};
        e.precision = kPrecision[f.control >> 8 & 3];
        e.rounding = f.control >> 10 & 3;
        e.masked = f.control & 0x3F;
    }

    // --- registers
    int slot(int n) const { return (f.top + n) & 7; }
    bool empty(int n) const { return !(f.used >> slot(n) & 1); }
    F80& st(int n) { return f.reg[slot(n)]; }
    void set(int n, F80 v) { st(n) = v; f.used |= uint8_t(1 << slot(n)); }
    void pop() { f.used &= uint8_t(~(1 << f.top)); f.top = (f.top + 1) & 7; }
    void set_c1(bool on) { f.status = uint16_t((f.status & ~Fpu::C1) | (on ? Fpu::C1 : 0)); }
    void set_conditions(int bits) { f.status = uint16_t((f.status & ~(Fpu::C0 | Fpu::C1 | Fpu::C2 | Fpu::C3)) | bits); }

    // --- exceptions
    // Reports what happened. False: an unmasked exception keeps the result from being stored.
    // Overflow and underflow do that only for results that go to memory.
    bool raise(bool to_memory = false) {
        // A result for memory that is not written because it is too large or too small is not called inexact either.
        if (to_memory && e.raised & ~e.masked & (f80::OE | f80::UE)) e.raised &= ~f80::PE;
        f.status |= e.raised;
        set_c1(e.up && e.raised & f80::PE);
        f.update_error();
        return !(e.raised & ~e.masked & (f80::IE | f80::DE | f80::ZE | (to_memory ? f80::OE | f80::UE : 0)));
    }
    // An empty register was read, or a full one is about to be overwritten. True: go on with an indefinite value.
    bool stack_fault(bool overflow) {
        f.status |= uint16_t(f80::IE) | uint16_t(Fpu::STACK_FAULT);
        set_c1(overflow);
        f.update_error();
        return e.masked & f80::IE;
    }
    void push_anyway(F80 v) { f.top = (f.top - 1) & 7; set(0, v); }
    void push(F80 v) {  // the end of every load. A full stack comes before whatever is wrong with the value
        if (!empty(-1)) {
            if (stack_fault(true)) push_anyway(f80::kIndefinite);
        } else if (raise() || !(e.raised & f80::IE)) push_anyway(v);  // a denormal number is loaded in any case
    }
    bool missing(int a) {  // for instructions with one operand, which is also where the result goes
        if (!empty(a)) return false;
        if (stack_fault(false)) set(a, f80::kIndefinite);
        return true;
    }

    // --- memory
    uint32_t at(uint32_t n) const { return (offset + n) & i->amask; }
    uint16_t read16(uint32_t n = 0) { return c.read<uint16_t>(i, i->seg, at(n)); }
    uint32_t read32(uint32_t n = 0) { return c.read<uint32_t>(i, i->seg, at(n)); }
    uint64_t read64(uint32_t n = 0) { const uint32_t lo = read32(n); return uint64_t(read32(n + 4)) << 32 | lo; }
    F80 read80(uint32_t n = 0) { const uint64_t m = read64(n); return {m, read16(n + 8)}; }
    void check(uint32_t size) { c.check_write(i, i->seg, offset, size); }  // before a write in several parts
    void write16(uint32_t n, uint16_t v) { c.write<uint16_t>(i, i->seg, at(n), v); }
    void write32(uint32_t n, uint32_t v) { c.write<uint32_t>(i, i->seg, at(n), v); }
    void write64(uint32_t n, uint64_t v) { write32(n, uint32_t(v)); write32(n + 4, uint32_t(v >> 32)); }
    void store64(uint64_t v) {  // all of it or nothing
        if (EMU_LIKELY(offset <= i->amask - 7)) return c.write_wide<uint64_t>(i, i->seg, offset, v);
        check(8);
        write64(0, v);
    }
    void write80(uint32_t n, F80 v) { write64(n, v.m); write16(n + 8, v.se); }

    // --- groups of instructions
    F80 calculate(int op, F80 a, F80 b) {
        switch (op) {
            case ADD: return f80::add(a, b, false, e);
            case MUL: return f80::mul(a, b, e);
            case SUB: return f80::add(a, b, true, e);
            case SUBR: return f80::add(b, a, true, e);
            case DIV: return f80::div(a, b, e);
            default: return f80::div(b, a, e);
        }
    }
    // ST(to) = ST(to) op b
    void arithmetic(int op, int to, F80 b, bool b_missing, bool pop_after = false) {
        if (empty(to) || b_missing) {
            if (!stack_fault(false)) return;
            set(to, f80::kIndefinite);
        } else {
            const F80 v = calculate(op, st(to), b);
            if (!raise()) return;
            st(to) = v;
        }
        if (pop_after) pop();
    }
    static int conditions(f80::Order o) {
        return o == f80::GREATER ? 0 : o == f80::LESS ? Fpu::C0 : o == f80::EQUAL ? Fpu::C3 : Fpu::C0 | Fpu::C2 | Fpu::C3;
    }
    void compare(F80 b, bool b_missing, int pops, bool quiet = false) {
        if (empty(0) || b_missing) {
            const bool go_on = stack_fault(false);
            set_conditions(conditions(f80::UNORDERED));
            if (!go_on) return;
        } else {
            const f80::Order o = f80::compare(st(0), b, quiet, e);
            const bool go_on = raise();
            set_conditions(conditions(o));
            if (!go_on) return;
        }
        while (pops--) pop();
    }
    // FCOMI and so on: the result goes to the flags of the CPU. Measured: C1 changes only if a register is empty
    void compare_to_flags(int n, bool quiet, bool pop_after) {
        f80::Order o = f80::UNORDERED;
        bool go_on;
        if (empty(0) || empty(n)) go_on = stack_fault(false);
        else {
            o = f80::compare(st(0), st(n), quiet, e);
            const bool c1 = f.status & Fpu::C1;
            go_on = raise();
            set_c1(c1);
        }
        c.f.set(o == f80::GREATER ? 0 : o == f80::LESS ? F_CF : o == f80::EQUAL ? F_ZF : F_CF | F_PF | F_ZF);  // in any case
        if (go_on && pop_after) pop();
    }
    void move_if(int n, bool condition) {  // FCMOVcc
        if (empty(0) || empty(n)) {
            if (stack_fault(false)) set(0, f80::kIndefinite);
            return;
        }
        if (condition) st(0) = st(n);
    }
    void memory_operand(int op, F80 b) {
        if (op == COM || op == COMP) compare(b, false, op == COMP);
        else arithmetic(op, 0, b, false);
    }
    // For all stores to memory: `value` works out what to write, `write` writes it.
    template <class V, class W> void store(V indefinite, bool pop_after, V (*value)(F80, Env&), W write) {
        V v = indefinite;
        if (empty(0)) {
            if (e.masked & f80::IE) write(v);
            if (!stack_fault(false)) return;
        } else {
            v = value(st(0), e);
            const bool blocked = e.raised & ~e.masked & ~f80::PE;
            if (!blocked) write(v);
            if (!raise(true)) return;
        }
        if (pop_after) pop();
    }
    template <int Bits> void store_float(bool pop_after) {
        store<uint64_t>(Bits == 32 ? 0xFFC00000 : 0xFFF8000000000000, pop_after, [](F80 a, Env& env) { return f80::to_format(a, Bits, env); },
                        [&](uint64_t v) { if (Bits == 32) write32(0, uint32_t(v)); else store64(v); });
    }
    template <int Bits> void store_integer(bool pop_after) {
        store<int64_t>(int64_t(~0ull << (Bits - 1)), pop_after, [](F80 a, Env& env) { return f80::to_integer(a, Bits, env); }, [&](int64_t v) {
            if (Bits == 16) write16(0, uint16_t(v));
            else if (Bits == 32) write32(0, uint32_t(v));
            else store64(uint64_t(v));
        });
    }
    struct Decimal { uint8_t b[10]; };
    void store_decimal() {
        store<Decimal>({{0, 0, 0, 0, 0, 0, 0, 0xC0, 0xFF, 0xFF}}, true, [](F80 a, Env& env) { Decimal d; f80::to_decimal(a, d.b, env); return d; }, [&](Decimal d) {
            check(10);
            for (uint32_t n = 0; n < 10; n++) c.write<uint8_t>(i, i->seg, at(n), d.b[n]);
        });
    }

    // --- the state in memory. Its layout depends on the operand size and the processor mode
    void write_environment(bool wide) {
        const uint32_t step = wide ? 4 : 2, high = wide ? 0xFFFF0000 : 0;
        uint32_t v[7] = {f.control | high, f.status_word() | high, f.tag_word() | high, f.code_at, f.code_sel, f.data_at, f.data_sel | high};
        if (c.prot) {
            if (wide) v[4] |= uint32_t(f.opcode) << 16;
        } else {
            const uint32_t code = (uint32_t(f.code_sel) << 4) + f.code_at, data = (uint32_t(f.data_sel) << 4) + f.data_at;
            v[3] = (code & 0xFFFF) | high;
            v[4] = wide ? (code >> 16 << 12 & 0x0FFFF000) | f.opcode : (code >> 4 & 0xF000) | f.opcode;
            v[5] = (data & 0xFFFF) | high;
            v[6] = wide ? data >> 16 << 12 & 0x0FFFF000 : data >> 4 & 0xF000;
        }
        for (uint32_t n = 0; n < 7; n++) wide ? write32(n * step, v[n]) : write16(n * step, uint16_t(v[n]));
    }
    void set_control(uint16_t v) { f.control = (v & 0x1F3F) | 0x40; }
    void read_environment(bool wide) {
        uint32_t v[7];
        for (uint32_t n = 0; n < 7; n++) v[n] = wide ? read32(n * 4) : read16(n * 2);
        set_control(uint16_t(v[0]));
        f.set_tag_word(uint16_t(v[2]));
        f.set_status_word(uint16_t(v[1]));
        if (c.prot) {
            f.code_at = v[3];
            f.code_sel = uint16_t(v[4]);
            if (wide) f.opcode = v[4] >> 16 & 0x7FF;
            f.data_at = v[5];
            f.data_sel = uint16_t(v[6]);
        } else {
            f.opcode = v[4] & 0x7FF;
            f.code_at = (v[3] & 0xFFFF) | v[4] >> 12 << 16;
            f.data_at = (v[5] & 0xFFFF) | (v[6] >> 12 << 16);
            f.code_sel = f.data_sel = 0;
        }
    }

    bool memory();
    bool registers();
    void constant(int n);
    void function(int n);
};

// Instructions with a memory operand. False: undefined.
bool Op::memory() {
    const int op = int(i->imm >> 8), sub = i->imm >> 3 & 7;
    const bool wide = i->aux == 2;  // operand size, for the instructions that care
    switch (op << 3 | sub) {
        case 0x00 ... 0x07: { const uint32_t v = read32(); memory_operand(sub, f80::from_float(v, false, e)); return true; }
        case 0x10 ... 0x17: { const uint32_t v = read32(); memory_operand(sub, f80::from_integer(int32_t(v))); return true; }
        case 0x20 ... 0x27: { const uint64_t v = read64(); memory_operand(sub, f80::from_double(v, false, e)); return true; }
        case 0x30 ... 0x37: { const uint16_t v = read16(); memory_operand(sub, f80::from_integer(int16_t(v))); return true; }

        case 0x08: push(f80::from_float(read32(), true, e)); return true;
        case 0x0A: store_float<32>(false); return true;
        case 0x0B: store_float<32>(true); return true;
        case 0x0C: read_environment(wide); return true;
        case 0x0D: set_control(read16()); f.update_error(); return true;
        case 0x0E:
            check(wide ? 28 : 14);
            write_environment(wide);
            f.control |= 0x3F;
            f.update_error();
            return true;
        case 0x0F: write16(0, f.control); return true;

        case 0x18: push(f80::from_integer(int32_t(read32()))); return true;
        case 0x1A: store_integer<32>(false); return true;
        case 0x1B: store_integer<32>(true); return true;
        case 0x1D: push(read80()); return true;
        case 0x1F:
            check(10);
            if (empty(0)) {
                if (e.masked & f80::IE) write80(0, f80::kIndefinite);
                if (stack_fault(false)) pop();
            } else {
                write80(0, st(0));
                set_c1(false);
                pop();
            }
            return true;

        case 0x28: push(f80::from_double(read64(), true, e)); return true;
        case 0x2A: store_float<64>(false); return true;
        case 0x2B: store_float<64>(true); return true;
        case 0x2C: {
            const uint32_t size = wide ? 28 : 14;
            F80 regs[8];
            for (uint32_t n = 0; n < 8; n++) regs[n] = read80(size + 10 * n);
            read_environment(wide);
            for (int n = 0; n < 8; n++) st(n) = regs[n];
            return true;
        }
        case 0x2E: {
            const uint32_t size = wide ? 28 : 14;
            check(size + 80);
            write_environment(wide);
            for (int n = 0; n < 8; n++) write80(size + 10 * uint32_t(n), st(n));
            f.init();
            return true;
        }
        case 0x2F: write16(0, f.status_word()); return true;

        case 0x38: push(f80::from_integer(int16_t(read16()))); return true;
        case 0x3A: store_integer<16>(false); return true;
        case 0x3B: store_integer<16>(true); return true;
        case 0x3C: {
            uint8_t bcd[10];
            for (uint32_t n = 0; n < 10; n++) bcd[n] = c.read<uint8_t>(i, i->seg, at(n));
            push(f80::from_decimal(bcd));
            return true;
        }
        case 0x3D: push(f80::from_integer(int64_t(read64()))); return true;
        case 0x3E: store_decimal(); return true;
        case 0x3F: store_integer<64>(true); return true;
        default: return false;
    }
}

void Op::constant(int n) {
    // The last digits are for rounding down, to nearest and up.
    static constexpr struct { uint64_t m; uint16_t se; uint8_t nearest, up; } kConstants[7] = {
        {0x8000000000000000, 0x3FFF, 0, 0},  // 1
        {0xD49A784BCD1B8AFE, 0x4000, 0, 1},  // log2(10)
        {0xB8AA3B295C17F0BB, 0x3FFF, 1, 1},  // log2(e)
        {0xC90FDAA22168C234, 0x4000, 1, 1},  // pi
        {0x9A209A84FBCFF798, 0x3FFD, 1, 1},  // log10(2)
        {0xB17217F7D1CF79AB, 0x3FFE, 1, 1},  // ln(2)
        {0, 0, 0, 0},
    };
    const auto& k = kConstants[n];
    push({k.m + (e.rounding == f80::NEAREST ? k.nearest : e.rounding == f80::UP ? k.up : 0), k.se});
}

// D9F0-D9FF
void Op::function(int n) {
    enum { F2XM1, FYL2X, FPTAN, FPATAN, FXTRACT, FPREM1, FDECSTP, FINCSTP, FPREM, FYL2XP1, FSQRT, FSINCOS, FRNDINT, FSCALE, FSIN, FCOS };
    const bool with_st1 = n == FYL2X || n == FPATAN || n == FPREM1 || n == FPREM || n == FYL2XP1 || n == FSCALE;
    switch (n) {
        case FDECSTP: f.top = (f.top - 1) & 7; set_c1(false); return;
        case FINCSTP: f.top = (f.top + 1) & 7; set_c1(false); return;
        case FYL2X: case FPATAN: case FYL2XP1:
            if (empty(0) || empty(1)) {
                if (!stack_fault(false)) return;
                set(1, f80::kIndefinite);
            } else {
                const F80 v = n == FYL2X ? f80::y_log2(st(1), st(0), e) : n == FPATAN ? f80::atan2(st(1), st(0), e) : f80::y_log2_plus_1(st(1), st(0), e);
                if (!raise()) return;
                st(1) = v;
            }
            return pop();
        case FPTAN: case FXTRACT: case FSINCOS: {
            const bool no_room = !empty(-1);
            if (n != FXTRACT) f.status &= ~Fpu::C2;
            if (empty(0) || no_room) {
                const bool under = empty(0);
                if (!stack_fault(!under)) return;
                set(0, f80::kIndefinite);
                f.top = (f.top - 1) & 7;
                return set(0, f80::kIndefinite);
            }
            F80 a, b;
            bool in_range = true;
            if (n == FPTAN) {
                in_range = f80::tan(st(0), a, e);
                const f80::Kind k = f80::kind(a);
                b = k == f80::NOT_A_NUMBER ? a : f80::kOne;
            } else if (n == FSINCOS) in_range = f80::sin_cos(st(0), &a, &b, e);
            else { F80 exponent; b = f80::extract(st(0), exponent, e); a = exponent; }
            if (!in_range) { f.status |= Fpu::C2; return set_c1(false); }
            if (!raise()) return;
            st(0) = a;
            f.top = (f.top - 1) & 7;
            return set(0, b);
        }
        default: break;
    }
    if (n == FSIN || n == FCOS || n == FPREM || n == FPREM1) f.status &= ~Fpu::C2;
    if (empty(0) || (with_st1 && empty(1))) {
        if (stack_fault(false)) set(0, f80::kIndefinite);
        return;
    }
    F80 v;
    int quotient = 0;
    switch (n) {
        case F2XM1: v = f80::exp2_minus_1(st(0), e); break;
        case FPREM: case FPREM1: v = f80::remainder(st(0), st(1), n == FPREM1, quotient, e); break;
        case FSQRT: v = f80::sqrt(st(0), e); break;
        case FRNDINT: v = f80::round_to_integer(st(0), e); break;
        case FSCALE: v = f80::scale(st(0), st(1), e); break;
        default:
            if (!f80::sin_cos(st(0), n == FSIN ? &v : nullptr, n == FCOS ? &v : nullptr, e)) { f.status |= Fpu::C2; return set_c1(false); }
    }
    const bool store = raise();
    if (n == FPREM || n == FPREM1) {
        if (quotient == f80::kNoQuotient) set_c1(false);  // the others keep their old values
        else if (quotient == f80::kUnfinished) set_conditions(Fpu::C2);
        else set_conditions((quotient & 4 ? Fpu::C0 : 0) | (quotient & 2 ? Fpu::C3 : 0) | (quotient & 1 ? Fpu::C1 : 0));
    }
    if (store) st(0) = v;
}

// Instructions without a memory operand. False: undefined.
bool Op::registers() {
    const int op = int(i->imm >> 8), sub = i->imm >> 3 & 7, n = i->imm & 7;
    static constexpr int kReversed[8] = {ADD, MUL, COM, COMP, SUBR, SUB, DIVR, DIV};  // DC and DE swap the roles
    switch (op << 3 | sub) {
        case 0x02: case 0x22: compare(st(n), empty(n), 0); return true;
        case 0x03: case 0x23: case 0x32: compare(st(n), empty(n), 1); return true;
        case 0x00: case 0x01: case 0x04 ... 0x07: arithmetic(sub, 0, st(n), empty(n)); return true;
        case 0x20: case 0x21: case 0x24 ... 0x27: arithmetic(kReversed[sub], n, st(0), empty(0)); return true;
        case 0x30: case 0x31: case 0x34 ... 0x37: arithmetic(kReversed[sub], n, st(0), empty(0), true); return true;
        case 0x33: if (n != 1) return false; compare(st(1), empty(1), 2); return true;

        case 0x08: {
            const bool gone = empty(n);
            const F80 v = st(n);
            if (!gone) push(v);
            else if (stack_fault(false)) push_anyway(f80::kIndefinite);
            return true;
        }
        case 0x09: case 0x29: case 0x39: {  // FXCH
            const bool missing_a = empty(0), missing_b = empty(n);
            set_c1(false);
            if (missing_a || missing_b) {
                if (!stack_fault(false)) return true;
                if (missing_a) set(0, f80::kIndefinite);
                if (missing_b) set(n, f80::kIndefinite);
            }
            std::swap(st(0), st(n));
            return true;
        }
        case 0x0A: return n == 0;  // FNOP
        case 0x2A: case 0x2B: case 0x0B: case 0x3A: case 0x3B:  // FST FSTP
            if (empty(0) && (op << 3 | sub) == 0x0B) set_c1(false);  // this undocumented FSTP does not complain
            else if (empty(0)) {
                if (!stack_fault(false)) return true;
                set(n, f80::kIndefinite);
            } else {
                set(n, F80(st(0)));
                set_c1(false);
            }
            if ((op << 3 | sub) != 0x2A) pop();
            return true;
        case 0x0C:
            switch (n) {
                case 0: case 1:
                    if (missing(0)) return true;
                    st(0).se = n ? st(0).se & 0x7FFF : st(0).se ^ 0x8000;
                    set_c1(false);
                    return true;
                case 4: compare(f80::kZero, false, 0); return true;
                case 5: {  // FXAM
                    static constexpr int kClass[] = {Fpu::C3, Fpu::C3 | Fpu::C2, Fpu::C2, Fpu::C2 | Fpu::C0, Fpu::C0, 0};
                    set_conditions((empty(0) ? Fpu::C3 | Fpu::C0 : kClass[f80::kind(st(0))]) | (st(0).sign() ? Fpu::C1 : 0));
                    return true;
                }
                default: return false;
            }
        case 0x0D: if (n == 7) return false; constant(n); return true;
        case 0x0E: case 0x0F: function(i->imm & 15); return true;

        case 0x15: if (n != 1) return false; compare(st(1), empty(1), 2, true); return true;
        case 0x10 ... 0x13: case 0x18 ... 0x1B: case 0x1D: case 0x1E: case 0x3D: case 0x3E: {
            if (c.model < Model::PentiumIII) return false;
            if (sub >= 4) { compare_to_flags(n, sub == 5, op == 7); return true; }
            const bool yes = sub == 0 ? c.f.cf() : sub == 1 ? c.f.zf() : sub == 2 ? c.f.cf() || c.f.zf() : c.f.pf();
            move_if(n, yes != (op == 3));
            return true;
        }
        case 0x1C:
            switch (n) {
                case 0: case 1: case 4: return true;  // FENI FDISI FSETPM: from the 8087 and 287, do nothing
                case 2: f.status &= uint16_t(~(Fpu::EXCEPTIONS | Fpu::STACK_FAULT | Fpu::ERROR | Fpu::BUSY)); f.ignore_error = false; return true;
                case 3: f.init(); return true;
                default: return false;
            }
        case 0x28: case 0x38:  // FFREE, and FFREEP which also pops
            f.used &= uint8_t(~(1 << slot(n)));
            set_c1(false);
            if (op == 7) pop();
            return true;
        case 0x2C: compare(st(n), empty(n), 0, true); return true;
        case 0x2D: compare(st(n), empty(n), 1, true); return true;
        case 0x3C: if (n) return false; c.r[EAX] = (c.r[EAX] & 0xFFFF0000) | f.status_word(); return true;
        default: return false;
    }
}

}  // namespace

bool Cpu::fpu_execute(const Insn* i) {
    const bool mem = (i->imm & 0xC0) != 0xC0;
    const uint32_t group = (i->imm >> 8) << 3 | (i->imm >> 3 & 7);  // opcode and reg field
    enum { FLDENV = 0x0C, FLDCW, FNSTENV, FNSTCW, FRSTOR = 0x2C, FNSAVE = 0x2E, FNSTSW, FNCLEX_FNINIT = 0x1C, FNSTSW_AX = 0x3C };
    // Control instructions leave the pointers to the last instruction alone. Most of them also work while an error waits.
    const bool loads = mem && (group == FLDENV || group == FLDCW || group == FRSTOR);
    const bool control = loads || (mem ? group == FNSTENV || group == FNSTCW || group == FNSAVE || group == FNSTSW : group == FNCLEX_FNINIT || group == FNSTSW_AX);
    if ((!control || loads) && !fpu_ready(i)) return false;
    const auto reg = [&](uint8_t off) { return r[off / 4]; };
    const uint32_t offset = mem ? (reg(i->base) + (reg(i->index) << i->scale) + i->disp) & i->amask : 0;
    Op op(*this, i, offset);
    if (!(mem ? op.memory() : op.registers())) fault(i, EX_UD);
    if (!control) {
        fpu.code_at = eip + i->off;
        fpu.code_sel = seg[CS].sel;
        fpu.opcode = i->imm & 0x7FF;
        if (mem) {
            fpu.data_at = offset;
            fpu.data_sel = seg[i->seg].sel;
        }
    }
    return true;
}

}  // namespace emu
