// Turns machine code into Insn.
#include "ops.h"

#include <utility>

namespace emu {
namespace {

constexpr int kMaxLength = 15;

struct Decoder {
    Cpu& c;
    const uint32_t start;
    Insn& in;
    bool& ends;
    int& vector;       // not -1: decoding failed with this exception
    int n = 0;         // bytes used
    int os = c.big ? 2 : 1;  // operand size index: 1 = 16 bits, 2 = 32 bits
    int seg = -1;      // segment prefix
    int rep = 0;       // 0, 0xF2 or 0xF3
    bool lock = false, lock_ok = false, size_prefix = false;
    int mod = 0, reg = 0, rm = 0;

    void fail(int v) { if (vector < 0) vector = v; }

    uint8_t u8() {
        uint8_t b = 0;
        if (vector >= 0) return 0;
        if (const int problem = n >= 2 * kMaxLength ? EX_GP : c.fetch(start + uint32_t(n), b); problem >= 0) { fail(problem); return 0; }
        n++;
        return b;
    }
    uint16_t u16() { uint16_t v = u8(); return uint16_t(v | u8() << 8); }
    uint32_t u32() { uint32_t v = u16(); return v | uint32_t(u16()) << 16; }
    uint32_t s8() { return uint32_t(int32_t(int8_t(u8()))); }
    uint32_t imm(int size) { return size == 0 ? u8() : size == 1 ? u16() : u32(); }

    static uint8_t slot(int r, int size) { return uint8_t(size || r < 4 ? r * 4 : (r - 4) * 4 + 1); }
    bool mem() const { return mod != 3; }
    int data_seg(int normal) const { return seg >= 0 ? seg : normal; }

    void modrm() {
        const uint8_t b = u8();
        mod = b >> 6;
        reg = b >> 3 & 7;
        rm = b & 7;
        if (!mem()) return;
        int base = RZERO, index = RZERO, normal = DS;
        if (in.amask == 0xFFFF) {
            static constexpr uint8_t kBase[8] = {EBX, EBX, EBP, EBP, RZERO, RZERO, EBP, EBX};
            static constexpr uint8_t kIndex[8] = {ESI, EDI, ESI, EDI, ESI, EDI, RZERO, RZERO};
            base = kBase[rm];
            index = kIndex[rm];
            if (mod == 0 && rm == 6) { base = RZERO; in.disp = u16(); }
            if (base == EBP) normal = SS;
            if (mod == 1) in.disp = s8();
            if (mod == 2) in.disp = u16();
        } else {
            base = rm;
            if (rm == 4) {
                const uint8_t sib = u8();
                base = sib & 7;
                index = sib >> 3 & 7;
                in.scale = sib >> 6;
                if (base == 5 && mod == 0) { base = RZERO; in.disp = u32(); }
                if (base == ESP || base == EBP) normal = SS;
                if (index == 4) { index = base; base = RZERO; }  // no index: the scale applies to the base
            } else if (rm == 5 && mod == 0) {
                base = RZERO;
                in.disp = u32();
            }
            if (rm != 4 && base == EBP) normal = SS;
            if (mod == 1) in.disp = s8();
            if (mod == 2) in.disp = u32();
        }
        in.base = uint8_t(base * 4);
        in.index = uint8_t(index * 4);
        in.seg = uint8_t(data_seg(normal));
    }
    void regs(int size) { in.reg = slot(reg, size); in.rm = slot(rm, size); }
    void need_mem() { if (!mem()) fail(EX_UD); }
    void accumulator(int size) { in.rm = slot(EAX, size); }

    // op reg/mem, reg (or the other way round)
    void two(const Handler (&t)[ops::FORMS][3], int size, bool to_reg) {
        modrm();
        regs(size);
        if (mem()) in.fn = t[to_reg ? ops::RM : ops::MR][size];
        else {
            in.fn = t[ops::RR][size];
            if (to_reg) std::swap(in.reg, in.rm);
        }
    }
    void relative(uint32_t distance) {
        in.disp = os == 1 ? 0xFFFF : 0xFFFFFFFF;
        in.imm = in.off + uint32_t(n) + distance;
        ends = true;
    }
    void string(const Handler (&t)[2][3], int size) { in.fn = t[rep != 0][size]; in.seg = uint8_t(data_seg(DS)); }
    void string(const Handler (&t)[3][3], int size) {
        in.fn = t[rep == 0 ? ops::REP_NONE : rep == 0xF3 ? ops::REP_E : ops::REP_NE][size];
        in.seg = uint8_t(data_seg(DS));
    }
    void segment_load(const Handler& normal, const Handler& stack) {
        in.fn = in.aux == SS ? stack : normal;
        if (in.aux == SS) ends = true;
    }

    void run();
    void one_byte(uint8_t op);
    void two_byte(uint8_t op);
    bool newer(uint8_t op);
    void group_ff(int size);
};

void Decoder::run() {
    in.amask = c.big ? 0xFFFFFFFF : 0xFFFF;
    in.base = in.index = RZERO * 4;
    in.scale = 0;
    in.seg = DS;
    for (;;) {
        const uint8_t op = u8();
        if (vector >= 0) return;
        switch (op) {
            case 0x26: seg = ES; continue;
            case 0x2E: seg = CS; continue;
            case 0x36: seg = SS; continue;
            case 0x3E: seg = DS; continue;
            case 0x64: seg = FS; continue;
            case 0x65: seg = GS; continue;
            case 0x66: os = c.big ? 1 : 2; size_prefix = true; continue;
            case 0x67: in.amask = c.big ? 0xFFFF : 0xFFFFFFFF; continue;
            case 0xF0: lock = true; continue;
            case 0xF2: case 0xF3: rep = op; continue;
            case 0x0F: two_byte(u8()); break;
            default: one_byte(op); break;
        }
        break;
    }
    if (lock && !lock_ok) fail(EX_UD);  // comes before the length check
    if (n > kMaxLength) fail(EX_GP);
    in.len = uint8_t(n);
}

void Decoder::group_ff(int size) {
    modrm();
    regs(size);
    const int place = mem();
    switch (reg) {
        case 0: case 1: in.fn = ops::unary[reg][place][size]; lock_ok = place; return;
        case 2: case 3: case 4: case 5: case 6: break;
        default: return fail(EX_UD);
    }
    if (size == 0) return fail(EX_UD);
    if (reg == 6) { in.fn = (place ? ops::push_mem : ops::push_reg)[os - 1]; return; }
    ends = true;
    switch (reg) {
        case 2: in.fn = ops::call_ind[place][os - 1]; break;
        case 3: need_mem(); in.fn = ops::call_far_mem[os - 1]; break;
        case 4: in.fn = ops::jmp_ind[place][os - 1]; break;
        case 5: need_mem(); in.fn = ops::jmp_far_mem[os - 1]; break;
    }
}

void Decoder::one_byte(uint8_t op) {
    const int size = op & 1 ? os : 0;  // for the many opcodes whose lowest bit selects byte or word
    if (op < 0x40 && (op & 7) < 6) {
        const int k = op >> 3;
        if ((op & 7) < 4) {
            two(ops::alu[k], size, op & 2);
            lock_ok = mem() && !(op & 2) && k != 7;
        } else {
            accumulator(size);
            in.imm = imm(size);
            in.fn = ops::alu[k][ops::RI][size];
        }
        return;
    }
    switch (op) {
        case 0x06: case 0x0E: case 0x16: case 0x1E: in.aux = op >> 3; in.fn = ops::push_seg[os - 1]; return;
        case 0x07: case 0x17: case 0x1F: in.aux = op >> 3; segment_load(ops::pop_seg[os - 1], ops::pop_ss[os - 1]); return;
        case 0x27: in.fn = ops::daa; return;
        case 0x2F: in.fn = ops::das; return;
        case 0x37: in.fn = ops::aaa; return;
        case 0x3F: in.fn = ops::aas; return;
        case 0x40 ... 0x4F: in.rm = slot(op & 7, os); in.fn = ops::unary[op >> 3 & 1][ops::INREG][os]; return;
        case 0x50 ... 0x57: in.rm = slot(op & 7, os); in.fn = ops::push_reg[os - 1]; return;
        case 0x58 ... 0x5F: in.rm = slot(op & 7, os); in.fn = ops::pop_reg[os - 1]; return;
        case 0x60: in.fn = ops::pusha[os - 1]; return;
        case 0x61: in.fn = ops::popa[os - 1]; return;
        case 0x62: modrm(); need_mem(); regs(os); in.fn = ops::bound[os - 1]; return;
        case 0x68: in.imm = imm(os); in.fn = ops::push_imm[os - 1]; return;
        case 0x6A: in.imm = s8(); in.fn = ops::push_imm[os - 1]; return;
        case 0x69: case 0x6B:
            modrm();
            regs(os);
            in.imm = op == 0x69 ? imm(os) : s8();
            in.fn = ops::imul3[mem()][os - 1];
            return;
        case 0x6C: case 0x6D: string(ops::ins, size); ends = true; return;
        case 0x6E: case 0x6F: string(ops::outs, size); ends = true; return;
        case 0x70 ... 0x7F: { const uint32_t d = s8(); relative(d); in.fn = ops::jcc[op & 15]; return; }
        case 0x80 ... 0x83:
            modrm();
            regs(size);
            in.imm = op == 0x83 ? s8() : imm(size);
            in.fn = ops::alu[reg][mem() ? ops::MI : ops::RI][size];
            lock_ok = mem() && reg != 7;
            return;
        case 0x84: case 0x85: two(ops::test, size, false); return;
        case 0x86: case 0x87: modrm(); regs(size); in.fn = ops::xchg[mem()][size]; lock_ok = mem(); return;
        case 0x88 ... 0x8B: two(ops::mov, size, op & 2); return;
        case 0x8C:
            modrm();
            regs(os);
            if (reg >= SEG_COUNT) fail(EX_UD);
            in.aux = uint8_t(reg);
            in.fn = ops::mov_rm_seg[mem()][os - 1];
            return;
        case 0x8D: modrm(); need_mem(); regs(os); in.fn = ops::lea[os - 1]; return;
        case 0x8E:
            modrm();
            regs(1);
            if (reg >= SEG_COUNT || reg == CS) return fail(EX_UD);
            in.aux = uint8_t(reg);
            segment_load(ops::mov_seg[mem()], ops::mov_ss[mem()]);
            return;
        case 0x8F:
            modrm();
            regs(os);
            if (reg) fail(EX_UD);
            in.fn = (mem() ? ops::pop_mem : ops::pop_reg)[os - 1];
            return;
        case 0x90 ... 0x97: in.reg = slot(EAX, os); in.rm = slot(op & 7, os); in.fn = op == 0x90 ? ops::nop : ops::xchg[ops::INREG][os]; return;
        case 0x98: in.fn = ops::cbw[os - 1]; return;
        case 0x99: in.fn = ops::cwd[os - 1]; return;
        case 0x9A: case 0xEA:
            in.imm = imm(os);
            in.imm2 = u16();
            in.fn = (op == 0x9A ? ops::call_far : ops::jmp_far)[os - 1];
            ends = true;
            return;
        case 0x9B: in.fn = ops::wait; return;
        case 0x9C: in.fn = ops::pushf[os - 1]; return;
        case 0x9D: in.fn = ops::popf[os - 1]; ends = true; return;
        case 0x9E: in.fn = ops::sahf; return;
        case 0x9F: in.fn = ops::lahf; return;
        case 0xA0 ... 0xA3:
            in.disp = in.amask == 0xFFFF ? u16() : u32();
            in.seg = uint8_t(data_seg(DS));
            in.reg = slot(EAX, size);
            in.fn = ops::mov[op & 2 ? ops::MR : ops::RM][size];
            return;
        case 0xA4: case 0xA5: string(ops::movs, size); return;
        case 0xA6: case 0xA7: string(ops::cmps, size); return;
        case 0xA8: case 0xA9: accumulator(size); in.imm = imm(size); in.fn = ops::test[ops::RI][size]; return;
        case 0xAA: case 0xAB: string(ops::stos, size); return;
        case 0xAC: case 0xAD: string(ops::lods, size); return;
        case 0xAE: case 0xAF: string(ops::scas, size); return;
        case 0xB0 ... 0xB7: in.rm = slot(op & 7, 0); in.imm = u8(); in.fn = ops::mov[ops::RI][0]; return;
        case 0xB8 ... 0xBF: in.rm = slot(op & 7, os); in.imm = imm(os); in.fn = ops::mov[ops::RI][os]; return;
        case 0xC0: case 0xC1: case 0xD0: case 0xD1:
            modrm();
            regs(size);
            in.imm = op < 0xD0 ? u8() : 1;
            in.fn = ops::shift_imm[reg][mem()][size];
            return;
        case 0xD2: case 0xD3: modrm(); regs(size); in.fn = ops::shift_cl[reg][mem()][size]; return;
        case 0xC2: case 0xC3: in.imm = op == 0xC2 ? u16() : 0; in.fn = ops::ret_near[os - 1]; ends = true; return;
        case 0xCA: case 0xCB: in.imm = op == 0xCA ? u16() : 0; in.fn = ops::ret_far[os - 1]; ends = true; return;
        case 0xCF: in.fn = ops::iret[os - 1]; ends = true; return;
        case 0xC4: case 0xC5: modrm(); need_mem(); regs(os); in.aux = op == 0xC4 ? ES : DS; in.fn = ops::load_far[os - 1]; return;
        case 0xC6: case 0xC7:
            modrm();
            regs(size);
            if (reg) fail(EX_UD);
            in.imm = imm(size);
            in.fn = ops::mov[mem() ? ops::MI : ops::RI][size];
            return;
        case 0xC8: in.imm = u16(); in.imm2 = u8() & 31; in.fn = ops::enter[os - 1]; return;
        case 0xC9: in.fn = ops::leave[os - 1]; return;
        case 0xCC: in.imm = EX_BP; in.fn = ops::int_n; ends = true; return;
        case 0xCD: in.imm = u8(); in.aux = 1; in.fn = ops::int_n; ends = true; return;
        case 0xCE: in.imm = EX_OF; in.fn = ops::into; ends = true; return;
        case 0xD4: in.imm = u8(); in.fn = ops::aam; return;
        case 0xD5: in.imm = u8(); in.fn = ops::aad; return;
        case 0xD6: in.fn = ops::salc; return;
        case 0xD7: in.seg = uint8_t(data_seg(DS)); in.fn = ops::xlat; return;
        case 0xD8 ... 0xDF:
            modrm();
            in.imm = uint32_t(op & 7) << 8 | uint32_t(mod << 6 | reg << 3 | rm);
            in.aux = uint8_t(os);
            in.fn = c.model >= Model::Pentium ? ops::fpu : ops::esc[mem()];
            return;
        case 0xE0 ... 0xE3: { const uint32_t d = s8(); relative(d); in.fn = ops::loop[op & 3]; return; }
        case 0xE4: case 0xE5: in.imm = u8(); in.fn = ops::in_imm[size]; return;
        case 0xE6: case 0xE7: in.imm = u8(); in.fn = ops::out_imm[size]; ends = true; return;
        case 0xEC: case 0xED: in.fn = ops::in_dx[size]; return;
        case 0xEE: case 0xEF: in.fn = ops::out_dx[size]; ends = true; return;
        case 0xE8: { const uint32_t d = imm(os); relative(d); in.fn = ops::call_rel[os - 1]; return; }
        case 0xE9: { const uint32_t d = imm(os); relative(d); in.fn = ops::jmp_rel; return; }
        case 0xEB: { const uint32_t d = s8(); relative(d); in.fn = ops::jmp_rel; return; }
        case 0xF1: in.imm = EX_DB; in.fn = ops::int_n; ends = true; return;
        case 0xF4: in.fn = ops::hlt; ends = true; return;
        case 0xF5: in.fn = ops::cmc; return;
        case 0xF6: case 0xF7: {
            modrm();
            regs(size);
            const int place = mem();
            if (reg < 2) { in.imm = imm(size); in.fn = ops::test[place ? ops::MI : ops::RI][size]; }
            else if (reg < 4) { in.fn = ops::unary[reg][place][size]; lock_ok = place; }
            else in.fn = ops::muldiv[reg - 4][place][size];
            return;
        }
        case 0xF8: in.fn = ops::clc; return;
        case 0xF9: in.fn = ops::stc; return;
        case 0xFA: in.fn = ops::cli; return;
        case 0xFB: in.fn = ops::sti; ends = true; return;
        case 0xFC: in.fn = ops::cld; return;
        case 0xFD: in.fn = ops::std; return;
        case 0xFE: case 0xFF: group_ff(size); return;
        case 0x63: if (!c.prot) return fail(EX_UD); modrm(); regs(1); in.fn = ops::arpl[mem()]; return;
        default: fail(EX_UD); return;
    }
}

// What the Pentium III has in addition. False: nothing of that kind.
bool Decoder::newer(uint8_t op) {
    const auto registers = [&] { in.reg = uint8_t(reg); in.rm = uint8_t(rm); };  // of MMX or SSE: numbers, not places in Cpu::r
    const auto set = [&](Handler fn) { if (fn && !size_prefix && rep == 0) in.fn = fn; else fail(EX_UD); return true; };  // with a prefix, these belong to SSE2
    switch (op) {
        case 0x18 ... 0x1F: modrm(); in.fn = ops::nop; return true;  // PREFETCH, and the others are free for such hints
        case 0x33: in.fn = ops::rdpmc; return true;
        case 0x34: in.fn = ops::sysenter; ends = true; return true;
        case 0x35: in.fn = ops::sysexit; ends = true; return true;
        case 0x40 ... 0x4F: modrm(); regs(os); in.fn = ops::cmov[op & 15][mem()][os - 1]; return true;

        case 0x10 ... 0x17: case 0x28 ... 0x2F: case 0x50 ... 0x5F: case 0xC2: case 0xC6: {
            modrm();
            registers();
            const bool scalar = rep == 0xF3;
            if ((op >= 0x2C && op <= 0x2D && scalar) || op == 0x50) in.reg = slot(reg, 2);
            if (op == 0x2A && scalar) in.rm = slot(rm, 2);
            if (op >= 0xC2) in.imm = u8();
            const Handler fn = ops::sse(op, scalar, mem());
            if (!fn || size_prefix || rep == 0xF2) fail(EX_UD);
            in.fn = fn;
            return true;
        }
        case 0x77: return set(ops::emms);
        case 0x6E: modrm(); registers(); in.rm = slot(rm, 2); return set(ops::movd_to[mem()]);
        case 0x7E: modrm(); registers(); in.rm = slot(rm, 2); return set(ops::movd_from[mem()]);
        case 0x7F: modrm(); registers(); return set(ops::movq_store[mem()]);
        case 0x70: modrm(); registers(); in.imm = u8(); return set(ops::pshufw[mem()]);
        case 0x71 ... 0x73: {
            modrm();
            registers();
            in.imm = u8();
            const int shift = reg == 2 ? 0xD0 : reg == 4 && op != 0x73 ? 0xE0 : reg == 6 ? 0xF0 : 0;
            return set(mem() || !shift ? nullptr : ops::mmx_shift(shift + (op & 3)));
        }
        case 0xAE:
            modrm();
            if (!mem()) return set(reg == 7 ? ops::nop : nullptr);  // SFENCE
            return set(reg == 0 ? ops::fxsave : reg == 1 ? ops::fxrstor : reg == 2 ? ops::ldmxcsr : reg == 3 ? ops::stmxcsr : nullptr);
        case 0xC4: modrm(); registers(); in.rm = slot(rm, 2); in.imm = u8(); return set(ops::pinsrw[mem()]);
        case 0xC5: modrm(); registers(); in.reg = slot(reg, 2); in.imm = u8(); return set(mem() ? nullptr : ops::pextrw);
        case 0xD7: modrm(); registers(); in.reg = slot(reg, 2); return set(mem() ? nullptr : ops::pmovmskb);
        case 0xE7: modrm(); registers(); return set(mem() ? ops::movq_store[1] : nullptr);
        case 0xF7: modrm(); registers(); in.seg = uint8_t(data_seg(DS)); return set(mem() ? nullptr : ops::maskmovq);
        case 0x60 ... 0x6D: case 0x6F: case 0x74 ... 0x76: case 0xD0 ... 0xD6: case 0xD8 ... 0xE6: case 0xE8 ... 0xF6: case 0xF8 ... 0xFE:
            modrm();
            registers();
            return set(ops::mmx(op, mem()));
        default: return false;
    }
}

void Decoder::two_byte(uint8_t op) {
    if (c.model != Model::I386) {
        switch (op) {
            case 0x08: case 0x09: in.fn = ops::cache; return;
            case 0xB0: case 0xB1: case 0xC0: case 0xC1: {
                const int size = op & 1 ? os : 0;
                modrm();
                regs(size);
                in.fn = (op < 0xC0 ? ops::cmpxchg : ops::xadd)[mem()][size];
                lock_ok = mem();
                return;
            }
            case 0xC8 ... 0xCF: in.rm = slot(op & 7, 2); in.fn = ops::bswap; return;
        }
    }
    if (c.model >= Model::PentiumIII && newer(op)) return;
    if (c.model >= Model::Pentium) {
        switch (op) {
            case 0x30: in.fn = ops::wrmsr; ends = true; return;
            case 0x31: in.fn = ops::rdtsc; ends = true; return;
            case 0x32: in.fn = ops::rdmsr; ends = true; return;
            case 0xA2: in.fn = ops::cpuid; return;
            case 0xC7: modrm(); need_mem(); if (reg != 1) fail(EX_UD); in.fn = ops::cmpxchg8b; lock_ok = true; return;
        }
    }
    switch (op) {
        case 0x00:
        case 0x02: case 0x03:
            if (!c.prot) return fail(EX_UD);
            modrm();
            regs(op ? os : 1);
            in.aux = uint8_t(reg);
            if (op == 0 && reg < 4) { in.fn = ops::task_reg[mem()]; return; }
            if (op == 0 && reg > 5) return fail(EX_UD);
            in.fn = op == 0 ? ops::verify[reg & 1][mem()] : ops::look[op & 1][mem()][os - 1];
            return;
        case 0x01:
            modrm();
            regs(1);
            switch (reg) {
                case 0: case 1: need_mem(); in.fn = ops::store_table[reg][os - 1]; return;
                case 2: case 3: need_mem(); in.fn = ops::load_table[reg & 1][os - 1]; return;
                case 4: regs(os); in.fn = ops::smsw[mem()][os - 1]; return;
                case 6: in.fn = ops::lmsw[mem()]; ends = true; return;
                case 7: need_mem(); if (c.model == Model::I386) fail(EX_UD); in.fn = ops::invlpg; ends = true; return;
                default: fail(EX_UD); return;
            }
        case 0x06: in.fn = ops::clts; return;
        case 0x20 ... 0x24: case 0x26: {
            modrm();
            regs(2);
            in.aux = uint8_t(reg);
            in.imm2 = op & 4 ? 2 : op & 1;
            if (in.imm2 == 0 && reg != 0 && reg != 2 && reg != 3 && !(reg == 4 && c.model >= Model::Pentium)) fail(EX_UD);
            if (in.imm2 == 2 && (reg < (c.model == Model::I386 ? 6 : 3) || c.model >= Model::Pentium)) fail(EX_UD);
            in.fn = op & 2 ? ops::mov_to_ctl : ops::mov_from_ctl;
            ends = op & 2;
            return;
        }
        case 0x80 ... 0x8F: { const uint32_t d = imm(os); relative(d); in.fn = ops::jcc[op & 15]; return; }
        case 0x90 ... 0x9F: modrm(); regs(0); in.fn = ops::setcc[op & 15][mem()]; return;
        case 0xA0: case 0xA8: in.aux = op == 0xA0 ? FS : GS; in.fn = ops::push_seg[os - 1]; return;
        case 0xA1: case 0xA9: in.aux = op == 0xA1 ? FS : GS; in.fn = ops::pop_seg[os - 1]; return;
        case 0xA3: case 0xAB: case 0xB3: case 0xBB:
            modrm();
            regs(os);
            in.fn = ops::bt_reg[op >> 3 & 3][mem()][os - 1];
            lock_ok = mem() && op != 0xA3;
            return;
        case 0xBA:
            modrm();
            regs(os);
            in.imm = u8();
            if (reg < 4) return fail(EX_UD);
            in.fn = ops::bt_imm[reg & 3][mem()][os - 1];
            lock_ok = mem() && reg != 4;
            return;
        case 0xA4: case 0xAC: modrm(); regs(os); in.imm = u8(); in.fn = ops::shld_imm[op >> 3 & 1][mem()][os - 1]; return;
        case 0xA5: case 0xAD: modrm(); regs(os); in.fn = ops::shld_cl[op >> 3 & 1][mem()][os - 1]; return;
        case 0xAF: modrm(); regs(os); in.fn = ops::imul2[mem()][os - 1]; return;
        case 0xB2: case 0xB4: case 0xB5:
            modrm();
            need_mem();
            regs(os);
            in.aux = op == 0xB2 ? SS : op == 0xB4 ? FS : GS;
            in.fn = ops::load_far[os - 1];
            return;
        case 0xB6: case 0xB7: case 0xBE: case 0xBF:
            modrm();
            in.reg = slot(reg, os);
            in.rm = slot(rm, op & 1);
            in.fn = ops::movx[op >> 3 & 1][op & 1][mem()][os - 1];
            return;
        case 0xBC: case 0xBD: modrm(); regs(os); in.fn = ops::bscan[op & 1][mem()][os - 1]; return;
        default: fail(EX_UD); return;
    }
}

}  // namespace

bool decode(Cpu& c, uint32_t at, Insn& out, bool& ends, int& vector) {
    vector = -1;
    Decoder d{c, at, out, ends, vector};
    d.run();
    return vector < 0;
}

}  // namespace emu
