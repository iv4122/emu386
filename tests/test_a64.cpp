// Prints instructions of our ARM64 assembler, one per line: machine code and text. tests/a64.sh compares them with the GNU assembler.
#include "jit/a64.h"

#include <cstdio>
#include <string>

using namespace emu::a64;

int main() {
    Assembler a;
    int from = 0;
    const auto line = [&](const std::string& text) {  // for the instruction that was just written
        std::printf("%08x %s\n", a.code[size_t(from)], text.c_str());
        from = a.here();
    };
#define T(call, text) do { a.call; line(text); } while (0)
    T(add(X1, X2, X3), "add w1, w2, w3");            T(add(X1, X2, X27, 2), "add w1, w2, w27, lsl #2");
    T(adds(X6, X6, X7, 24), "adds w6, w6, w7, lsl #24"); T(sub(X0, ZR, X20), "sub w0, wzr, w20");
    T(subs(ZR, X9, X10), "subs wzr, w9, w10");       T(subs(X6, ZR, X4, 16), "subs w6, wzr, w4, lsl #16");
    T(addx(X1, X28, X1, 4), "add x1, x28, x1, lsl #4"); T(subx(X1, X20, X1), "sub x1, x20, x1");
    T(adcs(X20, X21, X5), "adcs w20, w21, w5");      T(sbcs(X20, X21, X5), "sbcs w20, w21, w5");
    T(add_i(X3, X0, 3), "add w3, w0, #3");           T(add_i(X3, X0, 0x123000), "add w3, w0, #0x123, lsl #12");
    T(adds_i(ZR, X0, 4095), "adds wzr, w0, #4095");  T(sub_i(X0, X24, 4), "sub w0, w24, #4");
    T(subs_i(X8, X4, 1), "subs w8, w4, #1");         T(addx_i(SP, SP, 112), "add sp, sp, #112");
    T(subx_i(X15, X15, 32), "sub x15, x15, #32");    T(mul(X6, X4, X5), "mul w6, w4, w5");
    T(smull(X4, X20, X5), "smull x4, w20, w5");      T(umull(X4, X20, X5), "umull x4, w20, w5");
    T(msubx(X4, X6, X5, X4), "msub x4, x6, x5, x4"); T(udivx(X6, X4, X5), "udiv x6, x4, x5");
    T(sdivx(X6, X4, X5), "sdiv x6, x4, x5");
    T(and_(X1, X2, X3), "and w1, w2, w3");           T(bic(X1, X2, X3), "bic w1, w2, w3");
    T(orr(X4, X4, X5, LSL, 30), "orr w4, w4, w5, lsl #30"); T(mvn(X8, X20), "mvn w8, w20");
    T(eor(X1, X1, X3, LSR, 12), "eor w1, w1, w3, lsr #12"); T(ands(ZR, X7, X7), "ands wzr, w7, w7");
    T(orrx(X4, X20, X22, LSL, 32), "orr x4, x20, x22, lsl #32"); T(eorx(X1, X1, X3), "eor x1, x1, x3");
    T(mov(X9, X20), "mov w9, w20");                  T(movx(X0, X19), "mov x0, x19");
    T(orrx_i(X15, X15, 1ull << 63), "orr x15, x15, #0x8000000000000000");
    T(ands_i(X9, X20, 0xFF), "ands w9, w20, #0xff"); T(orr_i(X4, X4, 0x400), "orr w4, w4, #0x400"); T(eor_i(X4, X5, 0xFFFF0000), "eor w4, w5, #0xffff0000");
    T(ubfx(X1, X0, 12, 8), "ubfx w1, w0, #12, #8");  T(sbfx(X5, X20, 8, 8), "sbfx w5, w20, #8, #8"); T(sbfxx(X15, X15, 0, 63), "sbfx x15, x15, #0, #63");
    T(bfi(X20, X4, 0, 16), "bfi w20, w4, #0, #16");  T(bfi(X20, X4, 8, 8), "bfi w20, w4, #8, #8");   T(bfxil(X3, X13, 0, 12), "bfxil w3, w13, #0, #12");
    T(lsl_i(X7, X8, 24), "lsl w7, w8, #24");         T(lsl_i(X7, X8, 31), "lsl w7, w8, #31");         T(lsr_i(X5, X5, 31), "lsr w5, w5, #31");
    T(asr_i(X22, X20, 31), "asr w22, w20, #31");     T(lsrx_i(X3, X1, 32), "lsr x3, x1, #32");       T(ror_i(X3, X4, 7), "ror w3, w4, #7");
    T(lsl(X20, X20, X21), "lsl w20, w20, w21");      T(lsr(X20, X20, X21), "lsr w20, w20, w21");      T(asr(X20, X20, X21), "asr w20, w20, w21");
    T(rbit(X20, X21), "rbit w20, w21");              T(clz(X4, X5), "clz w4, w5");
    T(rev(X20, X21), "rev w20, w21");                T(csel(X1, X2, X3, LT), "csel w1, w2, w3, lt");  T(msr_nzcv(X4), "msr nzcv, x4");  T(mrs_nzcv(X5), "mrs x5, nzcv");  T(extr(X1, X2, X23, 7), "extr w1, w2, w23, #7");
    T(br(X16), "br x16");                            T(blr(X2), "blr x2");                            T(ret(), "ret");
    T(ldp(X20, X21, X19, 8), "ldp w20, w21, [x19, #8]"); T(stp(X2, X4, X19, 80), "stp w2, w4, [x19, #80]");
    T(ldpx(X1, X3, X19, 400), "ldp x1, x3, [x19, #400]"); T(stpx(X19, X20, SP, 16), "stp x19, x20, [sp, #16]"); T(ldpx(X29, X30, SP, -16), "ldp x29, x30, [sp, #-16]");
    static const char* const kLoad[] = {"ldrb w", "ldrh w", "ldr w", "ldr x"}, * const kStore[] = {"strb w", "strh w", "str w", "str x"};
    for (int size = 0; size < 4; size++) {
        const std::string n = std::to_string(8 << size);
        T(ldr(size, X4, X19, 8u << size), kLoad[size] + std::string("4, [x19, #") + n + "]");
        T(str(size, X4, X19, 8u << size), kStore[size] + std::string("4, [x19, #") + n + "]");
        T(ldr_index(size, X4, X2, X20), kLoad[size] + std::string("4, [x2, w20, uxtw]"));
        T(str_index(size, ZR, X2, X0), kStore[size] + std::string("zr, [x2, w0, uxtw]"));
    }
    static const char* const kCond[] = {"eq", "ne", "hs", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le"};
    for (int c = 0; c < 14; c++) T(cset(X8, Cond(c)), std::string("cset w8, ") + kCond[c]);

    // Jumps forwards (the place is known later) and backwards
    struct Jump { void (*make)(Assembler&, Label&); const char* text; };
    static const Jump kJumps[] = {
        {[](Assembler& x, Label& l) { x.b(l); }, "b "}, {[](Assembler& x, Label& l) { x.bl(l); }, "bl "}, {[](Assembler& x, Label& l) { x.b(LS, l); }, "b.ls "},
        {[](Assembler& x, Label& l) { x.cbz(X1, l); }, "cbz w1, "}, {[](Assembler& x, Label& l) { x.cbnz(X1, l); }, "cbnz w1, "},
        {[](Assembler& x, Label& l) { x.cbzx(X1, l); }, "cbz x1, "}, {[](Assembler& x, Label& l) { x.cbnzx(X1, l); }, "cbnz x1, "},
        {[](Assembler& x, Label& l) { x.tbz(X1, 63, l); }, "tbz x1, #63, "}, {[](Assembler& x, Label& l) { x.tbnz(X1, 5, l); }, "tbnz w1, #5, "},
        {[](Assembler& x, Label& l) { x.adr(X3, l); }, "adr x3, "}, {[](Assembler& x, Label& l) { x.ldr_literal(X4, l); }, "ldr w4, "},
        {[](Assembler& x, Label& l) { x.ldrx_literal(X16, l); }, "ldr x16, "},
    };
    for (const Jump& j : kJumps) {
        for (const int distance : {3, 1000, -3, -1000}) {
            Assembler b;
            Label l;
            if (distance < 0) { b.bind(l); b.code.resize(size_t(-distance)); }
            const size_t at = b.code.size();
            j.make(b, l);
            if (distance > 0) { b.code.resize(at + size_t(distance)); b.bind(l); }
            std::printf("%08x %s. %+d\n", b.code[at], j.text, distance * 4);
        }
    }
    // Every number that logical instructions can hold: a run of ones, turned around, in pieces of 2 to 32 bits
    for (int size = 2; size <= 32; size *= 2)
        for (int ones = 1; ones < size; ones++)
            for (int turn = 0; turn < size; turn++) {
                uint64_t piece = (1ull << ones) - 1, v = 0;
                piece = (piece >> turn | piece << (size - turn)) & ((1ull << size) - 1);
                for (int at = 0; at < 32; at += size) v |= piece << at;
                if (!Assembler::fits_logic(uint32_t(v))) { std::printf("fits_logic is wrong for %08x\n", uint32_t(v)); return 1; }
                char text[64];
                std::snprintf(text, sizeof text, "and w1, w2, #0x%x", uint32_t(v));
                T(and_i(X1, X2, uint32_t(v)), text);
            }
    for (const uint32_t v : {0u, ~0u, 5u, 0x12345678u, 0x00FF00FEu, 0x80000003u | 0x100})
        if (Assembler::fits_logic(v)) { std::printf("fits_logic is wrong for %08x\n", v); return 1; }
    // mov_i: what the one or two instructions make
    for (const uint32_t v : {0u, 1u, 0xFFFFu, 0x10000u, 0xFFFF0000u, ~0u, 0xFFFF1234u, 0x1234FFFFu, 0x12345678u, 0x00FF00FFu, 0x80000000u, 0xFFFFFFFEu}) {
        a.code.clear();
        a.mov_i(X5, v);
        char text[64];
        if (a.code.size() == 1) std::snprintf(text, sizeof text, "mov w5, #0x%x", v);
        else { std::printf("%08x movk w5, #0x%x, lsl #16\n", a.code[1], v >> 16); std::snprintf(text, sizeof text, "movz w5, #0x%x", v & 0xFFFF); }
        std::printf("%08x %s\n", a.code[0], text);
    }
    return 0;
}
