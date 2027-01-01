// A small assembler for ARM64: only the instructions that the compiler (jit.cpp) needs.
// Plain C++ without any dependency on the processor, so the encodings are tested on the PC as well (tests/test_a64.cpp).
#pragma once
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

namespace emu::a64 {

// Register numbers. The instruction decides whether it is used with 32 bits (the default here) or 64 bits (the `x` functions).
enum Gpr : uint8_t {
    X0, X1, X2, X3, X4, X5, X6, X7, X8, X9, X10, X11, X12, X13, X14, X15, X16, X17, X18, X19, X20, X21, X22, X23, X24, X25,
    X26, X27, X28, X29, X30, ZR, SP = 31
};
// HS: carry set, LO: carry clear
enum Cond : uint8_t { EQ, NE, HS, LO, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };
inline Cond inverse(Cond c) { return Cond(c ^ 1); }
enum Shift : uint8_t { LSL, LSR, ASR, ROR };

// Can this number be written into AND, ORR, EOR or TST? If yes, `bits` gets the 13 bits N:immr:imms.
inline bool logical_immediate(uint64_t v, bool wide, uint32_t& bits) {
    if (!wide) v = (v & 0xFFFFFFFF) | v << 32;
    if (v == 0 || v == ~0ull) return false;
    int size = 64;  // the smallest piece that is repeated
    while (size > 2) {
        const int half = size / 2;
        const uint64_t mask = (1ull << half) - 1;
        if ((v & mask) != (v >> half & mask)) break;
        size = half;
    }
    const uint64_t mask = size == 64 ? ~0ull : (1ull << size) - 1;
    const uint64_t piece = v & mask;
    for (int r = 0; r < size; r++) {  // turned right by r, the ones must be at the bottom
        const uint64_t back = (piece << r | piece >> ((size - r) % 64)) & mask;
        const uint64_t turned = r ? back : piece;
        if (turned & (turned + 1)) continue;
        const int ones = __builtin_popcountll(turned);
        bits = uint32_t(size == 64) << 12 | uint32_t(r) << 6 | ((~uint32_t(size * 2 - 1) & 0x3F) | uint32_t(ones - 1));
        return true;
    }
    return false;
}

struct Label {
    int32_t at = -1;      // position in words, -1: not known yet
    int32_t waiting = -1; // the last instruction that waits for it, a number in Assembler::uses_
    bool used() const { return waiting >= 0; }
};

class Assembler {
public:
    // Two pieces of code can be written at the same time, for different places: what runs often, and what hardly ever runs
    std::vector<uint32_t> code, rare;
    int32_t code_begin = 0, rare_begin = 0;  // where they will be, in words
    bool in_rare = false;
    int32_t here() const { return in_rare ? rare_begin + int32_t(rare.size()) : code_begin + int32_t(code.size()); }
    void word(uint32_t w) { (in_rare ? rare : code).push_back(w); }

    // --- labels and jumps
    void clear(int32_t begin = 0, int32_t begin_rare = 0) {
        code.clear();
        rare.clear();
        uses_.clear();
        code_begin = begin;
        rare_begin = begin_rare;
        in_rare = false;
    }
    void bind(Label& l) {
        l.at = here();
        for (int32_t u = l.waiting; u >= 0; u = uses_[size_t(u)].before) patch(at(uses_[size_t(u)].place), l.at - uses_[size_t(u)].place);
        l.waiting = -1;
    }
    void b(Label& l) { jump(0x14000000, l); }
    void bl(Label& l) { jump(0x94000000, l); }
    void b(Cond c, Label& l) { jump(0x54000000 | c, l); }
    void cbz(Gpr t, Label& l) { jump(0x34000000 | t, l); }
    void cbnz(Gpr t, Label& l) { jump(0x35000000 | t, l); }
    void cbzx(Gpr t, Label& l) { jump(0xB4000000 | t, l); }
    void cbnzx(Gpr t, Label& l) { jump(0xB5000000 | t, l); }
    void tbz(Gpr t, int bit, Label& l) { jump(0x36000000 | bit_number(bit) | t, l); }
    void tbnz(Gpr t, int bit, Label& l) { jump(0x37000000 | bit_number(bit) | t, l); }
    void adr(Gpr d, Label& l) { jump(0x10000000 | d, l); }
    void ldr_literal(Gpr t, Label& l) { jump(0x18000000 | t, l); }
    void ldrx_literal(Gpr t, Label& l) { jump(0x58000000 | t, l); }
    void br(Gpr n) { word(0xD61F0000 | uint32_t(n) << 5); }
    void blr(Gpr n) { word(0xD63F0000 | uint32_t(n) << 5); }
    void ret() { word(0xD65F03C0); }
    // A jump to a place outside of this piece of code; `distance` in words
    static uint32_t encode_b(int64_t distance) { assert(distance >= -(1 << 25) && distance < 1 << 25); return 0x14000000 | (uint32_t(distance) & 0x3FFFFFF); }

    // --- arithmetic. Letter s: sets the flags. Letter x: 64 bits
    void add(Gpr d, Gpr n, Gpr m, int lsl = 0) { arith(0x0B000000, d, n, m, lsl); }
    void adds(Gpr d, Gpr n, Gpr m, int lsl = 0) { arith(0x2B000000, d, n, m, lsl); }
    void sub(Gpr d, Gpr n, Gpr m, int lsl = 0) { arith(0x4B000000, d, n, m, lsl); }
    void subs(Gpr d, Gpr n, Gpr m, int lsl = 0) { arith(0x6B000000, d, n, m, lsl); }
    void addx(Gpr d, Gpr n, Gpr m, int lsl = 0) { arith(0x8B000000, d, n, m, lsl); }
    void subx(Gpr d, Gpr n, Gpr m, int lsl = 0) { arith(0xCB000000, d, n, m, lsl); }
    void adcs(Gpr d, Gpr n, Gpr m) { three(0x3A000000, d, n, m); }
    void sbcs(Gpr d, Gpr n, Gpr m) { three(0x7A000000, d, n, m); }
    void cmp(Gpr n, Gpr m) { subs(ZR, n, m); }
    // Numbers that fit: 0..4095, also shifted by 12
    static bool fits_add(uint32_t v) { return v < 4096 || (!(v & 0xFFF) && v < 1u << 24); }
    void add_i(Gpr d, Gpr n, uint32_t v) { arith_i(0x11000000, d, n, v); }
    void adds_i(Gpr d, Gpr n, uint32_t v) { arith_i(0x31000000, d, n, v); }
    void sub_i(Gpr d, Gpr n, uint32_t v) { arith_i(0x51000000, d, n, v); }
    void subs_i(Gpr d, Gpr n, uint32_t v) { arith_i(0x71000000, d, n, v); }
    void addx_i(Gpr d, Gpr n, uint32_t v) { arith_i(0x91000000, d, n, v); }
    void subx_i(Gpr d, Gpr n, uint32_t v) { arith_i(0xD1000000, d, n, v); }
    void cmp_i(Gpr n, uint32_t v) { subs_i(ZR, n, v); }
    void mul(Gpr d, Gpr n, Gpr m) { three(0x1B007C00, d, n, m); }
    void smull(Gpr d, Gpr n, Gpr m) { three(0x9B207C00, d, n, m); }
    void umull(Gpr d, Gpr n, Gpr m) { three(0x9BA07C00, d, n, m); }
    void msubx(Gpr d, Gpr n, Gpr m, Gpr a) { three(0x9B008000 | uint32_t(a) << 10, d, n, m); }  // d = a - n * m
    void udivx(Gpr d, Gpr n, Gpr m) { three(0x9AC00800, d, n, m); }
    void sdivx(Gpr d, Gpr n, Gpr m) { three(0x9AC00C00, d, n, m); }

    // --- logic
    void and_(Gpr d, Gpr n, Gpr m, Shift s = LSL, int by = 0) { logic(0x0A000000, d, n, m, s, by); }
    void bic(Gpr d, Gpr n, Gpr m, Shift s = LSL, int by = 0) { logic(0x0A200000, d, n, m, s, by); }
    void orr(Gpr d, Gpr n, Gpr m, Shift s = LSL, int by = 0) { logic(0x2A000000, d, n, m, s, by); }
    void mvn(Gpr d, Gpr m) { logic(0x2A200000, d, ZR, m, LSL, 0); }
    void eor(Gpr d, Gpr n, Gpr m, Shift s = LSL, int by = 0) { logic(0x4A000000, d, n, m, s, by); }
    void ands(Gpr d, Gpr n, Gpr m, Shift s = LSL, int by = 0) { logic(0x6A000000, d, n, m, s, by); }
    void orrx(Gpr d, Gpr n, Gpr m, Shift s = LSL, int by = 0) { logic(0xAA000000, d, n, m, s, by); }
    void eorx(Gpr d, Gpr n, Gpr m, Shift s = LSL, int by = 0) { logic(0xCA000000, d, n, m, s, by); }
    void mov(Gpr d, Gpr m) { orr(d, ZR, m); }
    void movx(Gpr d, Gpr m) { orrx(d, ZR, m); }
    static bool fits_logic(uint32_t v) { uint32_t bits; return logical_immediate(v, false, bits); }
    void and_i(Gpr d, Gpr n, uint32_t v) { logic_i(0x12000000, d, n, v, false); }
    void orr_i(Gpr d, Gpr n, uint32_t v) { logic_i(0x32000000, d, n, v, false); }
    void eor_i(Gpr d, Gpr n, uint32_t v) { logic_i(0x52000000, d, n, v, false); }
    void ands_i(Gpr d, Gpr n, uint32_t v) { logic_i(0x72000000, d, n, v, false); }
    void orrx_i(Gpr d, Gpr n, uint64_t v) { logic_i(0xB2000000, d, n, v, true); }

    // Any 32-bit number, in one or two instructions
    void mov_i(Gpr d, uint32_t v) {
        uint32_t bits;
        if (!(v & 0xFFFF0000)) word(0x52800000 | v << 5 | d);
        else if (!(v & 0xFFFF)) word(0x52A00000 | (v >> 16) << 5 | d);
        else if (!(~v & 0xFFFF0000)) word(0x12800000 | (~v & 0xFFFF) << 5 | d);
        else if (!(~v & 0xFFFF)) word(0x12A00000 | (~v >> 16) << 5 | d);
        else if (logical_immediate(v, false, bits)) word(0x32000000 | bits << 10 | uint32_t(ZR) << 5 | d);
        else {
            word(0x52800000 | (v & 0xFFFF) << 5 | d);
            word(0x72A00000 | (v >> 16) << 5 | d);
        }
    }

    // --- bit fields and shifts
    void ubfx(Gpr d, Gpr n, int from, int count) { field(0x53000000, d, n, from, from + count - 1); }
    void sbfx(Gpr d, Gpr n, int from, int count) { field(0x13000000, d, n, from, from + count - 1); }
    void sbfxx(Gpr d, Gpr n, int from, int count) { word(0x93400000 | uint32_t(from) << 16 | uint32_t(from + count - 1) << 10 | uint32_t(n) << 5 | d); }
    void bfi(Gpr d, Gpr n, int to, int count) { field(0x33000000, d, n, (32 - to) & 31, count - 1); }
    void bfxil(Gpr d, Gpr n, int from, int count) { field(0x33000000, d, n, from, from + count - 1); }
    void lsl_i(Gpr d, Gpr n, int by) { field(0x53000000, d, n, (32 - by) & 31, 31 - by); }
    void lsr_i(Gpr d, Gpr n, int by) { field(0x53000000, d, n, by, 31); }
    void asr_i(Gpr d, Gpr n, int by) { field(0x13000000, d, n, by, 31); }
    void lsrx_i(Gpr d, Gpr n, int by) { word(0xD340FC00 | uint32_t(by) << 16 | uint32_t(n) << 5 | d); }
    void extr(Gpr d, Gpr n, Gpr m, int lsb) { word(0x13800000 | uint32_t(m) << 16 | uint32_t(lsb) << 10 | uint32_t(n) << 5 | d); }  // the 32 bits from `lsb` of n:m
    void ror_i(Gpr d, Gpr n, int by) { word(0x13800000 | uint32_t(n) << 16 | uint32_t(by) << 10 | uint32_t(n) << 5 | d); }
    void lsl(Gpr d, Gpr n, Gpr m) { three(0x1AC02000, d, n, m); }
    void lsr(Gpr d, Gpr n, Gpr m) { three(0x1AC02400, d, n, m); }
    void asr(Gpr d, Gpr n, Gpr m) { three(0x1AC02800, d, n, m); }
    void rev(Gpr d, Gpr n) { word(0x5AC00800 | uint32_t(n) << 5 | d); }
    void rbit(Gpr d, Gpr n) { word(0x5AC00000 | uint32_t(n) << 5 | d); }
    void clz(Gpr d, Gpr n) { word(0x5AC01000 | uint32_t(n) << 5 | d); }

    // --- conditions and flags
    void csel(Gpr d, Gpr n, Gpr m, Cond c) { three(0x1A800000 | uint32_t(c) << 12, d, n, m); }
    void cset(Gpr d, Cond c) { three(0x1A800400 | uint32_t(inverse(c)) << 12, d, ZR, ZR); }
    void msr_nzcv(Gpr t) { word(0xD51B4200 | t); }
    void mrs_nzcv(Gpr t) { word(0xD53B4200 | t); }

    // --- memory. size: 0 = 8 bits, 1 = 16, 2 = 32, 3 = 64. Smaller ones are extended with zeros
    void ldr(int size, Gpr t, Gpr n, uint32_t offset) { mem(0x39400000, size, t, n, offset); }
    void str(int size, Gpr t, Gpr n, uint32_t offset) { mem(0x39000000, size, t, n, offset); }
    void ldr_index(int size, Gpr t, Gpr n, Gpr m) { word(0x38604800 | uint32_t(size) << 30 | uint32_t(m) << 16 | uint32_t(n) << 5 | t); }  // [n + m], m has 32 bits
    void str_index(int size, Gpr t, Gpr n, Gpr m) { word(0x38204800 | uint32_t(size) << 30 | uint32_t(m) << 16 | uint32_t(n) << 5 | t); }
    void ldp(Gpr t, Gpr t2, Gpr n, int offset) { pair(0x29400000, 4, t, t2, n, offset); }
    void stp(Gpr t, Gpr t2, Gpr n, int offset) { pair(0x29000000, 4, t, t2, n, offset); }
    void ldpx(Gpr t, Gpr t2, Gpr n, int offset) { pair(0xA9400000, 8, t, t2, n, offset); }
    void stpx(Gpr t, Gpr t2, Gpr n, int offset) { pair(0xA9000000, 8, t, t2, n, offset); }

private:
    struct Use { int32_t place, before; };
    std::vector<Use> uses_;
    uint32_t& at(int32_t place) { return rare_begin && place >= rare_begin ? rare[size_t(place - rare_begin)] : code[size_t(place - code_begin)]; }
    static uint32_t bit_number(int bit) { return uint32_t(bit >> 5) << 31 | uint32_t(bit & 31) << 19; }
    void jump(uint32_t w, Label& l) {
        if (l.at >= 0) patch(w, l.at - here());
        else { uses_.push_back({here(), l.waiting}); l.waiting = int32_t(uses_.size()) - 1; }
        word(w);
    }
    static void patch(uint32_t& w, int32_t distance) {
        if ((w & 0x7C000000) == 0x14000000) w |= uint32_t(distance) & 0x3FFFFFF;                // B BL
        else if ((w & 0x7E000000) == 0x36000000) { assert(distance >= -8192 && distance < 8192); w |= (uint32_t(distance) & 0x3FFF) << 5; }  // TBZ TBNZ
        else if ((w & 0x9F000000) == 0x10000000) w |= (uint32_t(distance) & 0x7FFFF) << 5;      // ADR: distance is a whole number of words
        else { assert(distance >= -(1 << 18) && distance < 1 << 18); w |= (uint32_t(distance) & 0x7FFFF) << 5; }
    }
    void three(uint32_t op, Gpr d, Gpr n, Gpr m) { word(op | uint32_t(m) << 16 | uint32_t(n) << 5 | d); }
    void arith(uint32_t op, Gpr d, Gpr n, Gpr m, int lsl) { three(op | uint32_t(lsl) << 10, d, n, m); }
    void logic(uint32_t op, Gpr d, Gpr n, Gpr m, Shift s, int by) { three(op | uint32_t(s) << 22 | uint32_t(by) << 10, d, n, m); }
    void arith_i(uint32_t op, Gpr d, Gpr n, uint32_t v) {
        assert(fits_add(v));
        word(op | (v < 4096 ? v << 10 : 1u << 22 | (v >> 12) << 10) | uint32_t(n) << 5 | d);
    }
    void logic_i(uint32_t op, Gpr d, Gpr n, uint64_t v, bool wide) {
        uint32_t bits = 0;
        [[maybe_unused]] const bool fits = logical_immediate(v, wide, bits);
        assert(fits);
        word(op | bits << 10 | uint32_t(n) << 5 | d);
    }
    void field(uint32_t op, Gpr d, Gpr n, int immr, int imms) { word(op | uint32_t(immr) << 16 | uint32_t(imms) << 10 | uint32_t(n) << 5 | d); }
    void mem(uint32_t op, int size, Gpr t, Gpr n, uint32_t offset) {
        assert(!(offset & ((1u << size) - 1)) && offset >> size < 4096);
        word(op | uint32_t(size) << 30 | (offset >> size) << 10 | uint32_t(n) << 5 | t);
    }
    void pair(uint32_t op, int bytes, Gpr t, Gpr t2, Gpr n, int offset) {
        assert(offset % bytes == 0 && offset / bytes >= -64 && offset / bytes < 64);
        word(op | (uint32_t(offset / bytes) & 0x7F) << 15 | uint32_t(t2) << 10 | uint32_t(n) << 5 | t);
    }
};

}  // namespace emu::a64
