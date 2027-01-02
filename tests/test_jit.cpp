// Compiled code against the interpreter: random programs run on two machines, and after every stretch everything must be equal:
// registers, all flags, memory and the number of instructions. On processors without a compiler it compares the interpreter with itself.
// Some of the programs run with breakpoints in the debug registers, and some of these also against an interpreter that then runs one
// instruction at a time everywhere, not only in the pages with breakpoints.
//   test_jit [PROGRAMS [FIRST]]    with FIRST: only few, and shows the code of a program that fails, and where it goes wrong
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "cpu/cpu.h"

using namespace emu;

namespace {

constexpr uint32_t kRam = 0x40000, kGdt = 0x800, kIdt = 0x1000, kHandlers = 0x1800, kPages = 0x2000, kCode = 0x5F00, kCodeSize = 0x1100, kData = 0x10000, kStack = 0x30000,
                   kOther = 0x3A000;  // the code again, with other numbers in it, to be mapped in its place

struct Machine : Bus, Cpu {
    uint32_t reads = 0, written = 0, outside = 0;
    bool quiet = false;  // reading a port has no consequences, because they come after the instruction or after its block
    Machine() : Bus(kRam), Cpu(static_cast<Bus&>(*this), Model::PentiumIII) {}
    uint32_t io_read(uint16_t port, int) override {
        if (++reads % 64 == 0 && !quiet) set_irq(true);
        if (quiet) return (port * 0x9E3779B1u) ^ (reads * 0x01000193u);
        if (port == 0x84 && reads % 3 == 0) other_code(false);
        if (port == 0x85) set_irq(true);
        return (port * 0x9E3779B1u) ^ (reads * 0x01000193u);
    }
    void io_write(uint16_t port, uint32_t v, int size) override {
        written = written * 31 + port + (size == 4 ? v : v & ((1u << 8 * size) - 1));
        if (port == 0x80) flush_tlb();         // what the A20 gate does
        if (port == 0x81) flush_code();        // what the chipset does when it maps other memory
        if (port == 0x82 || port == 0x83) other_code(port == 0x83);
    }
    // REP with a count of some billions, mostly where there is no memory: that would take minutes, so it is interrupted
    void limit() { if (++outside % 5000 == 0) stop(); }
    uint32_t mmio_read(uint32_t phys, int) override { limit(); return phys * 0x9E3779B1u; }
    void mmio_write(uint32_t phys, uint32_t v, int size) override { limit(); written = written * 31 + phys + (size == 4 ? v : v & ((1u << 8 * size) - 1)); }
    void other_code(bool single_pages) {       // what a system does when it loads another program
        for (uint32_t page = 5; page < 7; page++) {
            uint32_t entry;
            std::memcpy(&entry, &ram()[kPages + 0x1000 + page * 4], 4);
            entry ^= (page ^ ((kOther >> 12) + page - 5)) << 12;
            std::memcpy(&ram()[kPages + 0x1000 + page * 4], &entry, 4);
            if (single_pages) flush_page(page << 12);
        }
        if (!single_pages) flush_tlb();
    }
    int irq_ack() override { written = written * 31 + eip * 8 + r[EDX]; irq_line = false; return 0x20; }  // both must be interrupted at the same place
};

enum Kind { FLAT, ABOVE, LIMITED, REAL, MIXED, KINDS };  // the segments; MIXED: 16-bit code with a 32-bit stack

class Program {
public:
    Program(std::mt19937& random, bool big) : rng(random), code32(big) {}
    std::vector<uint8_t> code;
    std::vector<size_t> starts;

    void make() {
        // Some routines to call, then the main part, which begins again at its end
        for (int n = 0; n < 4; n++) {
            routines.push_back(code.size());
            for (int k = 0, count = int(rng() % 8); k < count; k++) one(false);
            byte(0xC3);
        }
        main = code.size();
        for (int k = 0, count = 30 + int(rng() % 120); k < count; k++) one(true);
        jump_to(0xE9, main);
    }
    size_t main = 0;
    std::vector<size_t> numbers;  // places in the code that can be changed without making nonsense of it
    enum { NEVER, DATA_SEGMENT, CODE_SEGMENT } writable = NEVER;
    bool flat = false;            // ES can also have the smaller segment 6
    bool stack32 = false;         // the stack is 32 bits large and begins at 0
    bool unreal = false;          // real mode with large segments
    bool coprocessor = false;     // with many x87 instructions
    uint32_t limit = 0;           // last offset in the data segment, or the first one if it grows down

private:
    std::mt19937& rng;
    const bool code32;
    bool os32 = false, as32 = false;
    std::vector<size_t> routines;
    size_t crossing = 0;          // the number that is in two pages, if there is one

    uint32_t pick(std::initializer_list<uint32_t> v) { return v.begin()[rng() % v.size()]; }
    void byte(uint32_t b) { code.push_back(uint8_t(b)); }
    void number(uint32_t v, int bytes) { for (int k = 0; k < bytes; k++) byte(v >> 8 * k); }
    uint32_t value() {
        switch (rng() % 6) {
            case 0: return rng() % 8;
            case 1: return 0 - rng() % 8;
            case 2: return 1u << rng() % 32;
            case 3: return (1u << rng() % 32) - 1;
            default: return rng();
        }
    }
    void prefixes(bool memory = true) {
        os32 = code32;
        as32 = code32;
        if (rng() % 5 == 0) { byte(0x66); os32 = !os32; }
        if (memory && rng() % 16 == 0) { byte(0x67); as32 = !as32; }
        if (memory && rng() % 12 == 0) byte(pick({0x26, 0x36, 0x3E, 0x64, 0x65}));
    }
    int width(uint32_t op) const { return !(op & 1) ? 1 : os32 ? 4 : 2; }
    uint32_t place() {
        if (rng() % (limit > 0xFFFF ? 6 : 24) == 0) return base + limit - 4 + rng() % 7;
        if (rng() % 24 == 0) return kData + 0x5000 + (rng() % 2) * 0x1000 - 3 + rng() % 4;  // the next page may be missing
        return (rng() % 24 ? kData : rng() % 3 ? kData - 0x1000 : kCode) + rng() % (rng() % 3 ? 0x80 : 0x4000);
    }
    uint32_t reg() { const uint32_t r = rng() & 7; return r == ESP ? uint32_t(EAX) : r; }  // the stack pointer stays where it is
    void modrm(uint32_t r, bool memory_only = false) {
        if (!memory_only && rng() % 2) return byte(0xC0 | r << 3 | reg());
        if (as32) {
            switch (rng() % 5) {
                case 0: byte(r << 3 | 5); return number(offset(), 4);                                    // [number]
                case 1: byte(0x80 | r << 3 | pick({EBX, ESI, EDI, EBP})); return number(rng() % 0x100, 4);
                case 2: byte(0x40 | r << 3 | pick({EBX, ESI, EDI, EBP})); return byte(rng());
                case 3: byte(r << 3 | 4); return byte(rng() % 4 << 6 | pick({ECX, EDX, EAX, 4}) << 3 | pick({EBX, ESI, EDI}));
                default: byte(0x40 | r << 3 | 4); byte(4 << 3 | ESP); return byte(rng() & 0x7C);          // [esp+number]
            }
        }
        const uint32_t mode = rng() % 3, rm = rng() % 8;
        byte(mode << 6 | r << 3 | rm);
        if (mode == 2 || (mode == 0 && rm == 6)) number(mode ? rng() % 0x100 : offset() & 0x7FFF, 2);
        else if (mode == 1) byte(rng());
    }
    uint32_t offset() { return place() - base; }
    void jump_to(uint32_t op, size_t target) {  // E8, E9 or a two-byte Jcc, with the operand size of the code
        if (op > 0xFF) byte(0x0F);
        byte(op);
        const int n = code32 ? 4 : 2;
        number(uint32_t(target - (code.size() + size_t(n))), n);
    }
    void short_jump(uint32_t op) {  // backwards to an instruction that is not too far away, or forwards over the next one
        std::vector<size_t> near;
        for (size_t s : starts) if (s >= main && code.size() + 2 - s <= 100) near.push_back(s);
        byte(op);
        if (near.size() > 3 && rng() % 3 == 0) return byte(uint32_t(near[rng() % near.size()] - (code.size() + 1)));
        const size_t at = code.size();
        byte(0);
        for (int k = 0, count = 1 + int(rng() % 2); k < count; k++) one(false);
        if (code.size() - at - 1 < 128) code[at] = uint8_t(code.size() - at - 1);
    }

public:
    uint32_t base = 0;  // of the data segment

private:
    void one(bool jumps) {
        if (jumps) starts.push_back(code.size());
        if (const size_t at = 0x6000 - kCode; code.size() < at && code.size() + (code32 ? 5 : 3) > at) {  // across the end of the page
            byte(0xB8 + reg());
            crossing = code.size();
            for (int k = 0; k < (code32 ? 4 : 2); k++) numbers.push_back(code.size() + size_t(k));
            return number(value(), code32 ? 4 : 2);
        }
        if (rng() % 16 == 0) return special();
        if (rng() % 16 == 0) return newer();
        if (rng() % (coprocessor ? 3 : 48) == 0) return x87();
        const uint32_t what = rng() % (jumps ? 120 : 96);
        if (what < 24) {  // arithmetic
            prefixes();
            const uint32_t op = rng() % 8;
            switch (rng() % 4) {
                case 0: case 1: { const uint32_t form = rng() % 4; byte(op << 3 | form); return modrm(reg() & (form & 1 ? 7 : rng() & 7)); }
                case 2: { const uint32_t o = pick({0x80, 0x81, 0x83}); byte(o); modrm(op); numbers.push_back(code.size()); return number(value(), o == 0x81 ? width(1) : 1); }
                default: { const uint32_t o = rng() & 1; byte(op << 3 | 4 | o); numbers.push_back(code.size()); return number(value(), width(o)); }
            }
        }
        if (what < 36) {  // moves
            prefixes();
            const uint32_t op = pick({0x88, 0x89, 0x8A, 0x8B, 0x8B, 0xC6, 0xC7, 0xB0, 0xB8, 0xA1, 0xA3, 0x8C});
            switch (op) {
                case 0xC6: case 0xC7: byte(op); modrm(0); return number(value(), width(op));
                case 0xB0: byte(op + rng() % 8); numbers.push_back(code.size()); return byte(rng());
                case 0xB8: byte(op + reg()); return number(value(), width(1));
                case 0xA1: case 0xA3: byte(op - rng() % 2); return number(as32 ? offset() : offset() & 0x7FFF, as32 ? 4 : 2);
                case 0x8C: byte(op); return modrm(pick({0, 1, 2, 3}));
                default: byte(op); return modrm(reg());
            }
        }
        if (what < 44) {  // a pointer gets a good value again
            os32 = true;
            if (!code32) byte(0x66);
            byte(0xB8 + pick({EBX, ESI, EDI, EBP}));
            return number(offset() & (code32 ? ~0u : 0x7FFF), 4);
        }
        if (what < 50) {  // INC DEC NOT NEG MUL IMUL DIV TEST
            prefixes();
            if (rng() % 2) return byte(0x40 + (rng() & 8) + reg());
            if (rng() % 2) { byte(0xFE | (rng() & 1)); return modrm(rng() % 2); }
            const uint32_t op = 0xF6 | (rng() & 1), r = rng() % 16 ? 2 + rng() % 4 : rng() % 4 ? 7 : rng() % 8;
            if (r == 7 && rng() % 2) { byte(0x99); byte(0xF7); return modrm(7); }  // cdq; idiv
            byte(op);
            modrm(r);
            if (r < 2) number(value(), width(op));
            return;
        }
        if (what < 53) { prefixes(); const uint32_t op = pick({0x69, 0x6B, 0xAF}); if (op == 0xAF) byte(0x0F); byte(op); modrm(reg()); if (op != 0xAF) number(value(), op == 0x6B ? 1 : width(1)); return; }
        if (what < 60) { prefixes(); const uint32_t op = pick({0xC0, 0xC1, 0xD0, 0xD1, 0xD2, 0xD3}); byte(op); modrm(rng() % 3 ? 4 + rng() % 4 : rng() % 8); if (op < 0xD0) byte(rng() % 34); return; }
        if (what < 62) { prefixes(); byte(0x0F); const uint32_t op = pick({0xA4, 0xA5, 0xAC, 0xAD}); byte(op); modrm(reg()); if (!(op & 1)) byte(rng() % 34); return; }
        if (what < 65) { prefixes(); byte(0x0F); byte(pick({0xB6, 0xB7, 0xBE, 0xBF})); return modrm(reg()); }
        if (what < 67) { prefixes(); byte(0x8D); return modrm(reg(), true); }
        if (what < 69) { prefixes(); byte(rng() % 3 ? 0x86 + rng() % 2 : 0x84 + rng() % 2); return modrm(reg()); }
        if (what < 77) {  // stack
            prefixes(false);
            switch (rng() % 9) {
                case 0: case 1: case 2: return byte(0x50 + rng() % 8);
                case 3: case 4: return byte(0x58 + reg());
                case 5: byte(0x6A); return byte(rng());
                case 6: byte(0xFF); return modrm(6);
                case 7: byte(pick({0x06, 0x0E, 0x16, 0x1E})); return;
                default: byte(0x68); return number(value(), width(1));
            }
        }
        if (what < 79) { byte(0x0F); byte(0x90 + rng() % 16); as32 = code32; return modrm(0); }
        if (what < 81) { prefixes(false); return byte(pick({0x98, 0x99})); }
        if (what < 84) return byte(pick({0x90, 0xF5, 0xF8, 0xF9, 0xFC, 0xFC, 0xFD, 0xFA, 0xFB, 0x9E, 0x9F}));
        if (what < 86) { prefixes(false); byte(0x9C); if (rng() % 2) one(false); prefixes(false); return byte(0x9D); }
        if (what < 88) { byte(0x0F); return byte(0xC8 + reg()); }
        if (what < 90) { prefixes(false); const uint32_t op = pick({0xE4, 0xE5, 0xE6, 0xE7, 0xEC, 0xED, 0xEE, 0xEF}); byte(op); if (op < 0xE8) byte(rng() % 4 ? 0x40 + rng() % 64 : 0x80 + rng() % 4); return; }
        if (what < 93) {  // strings, with a small count
            if (!code32) byte(0x66);
            byte(0xB9);
            number(rng() % 40, 4);
            prefixes(false);
            if (rng() % 3) byte(rng() % 4 ? 0xF3 : 0xF2);
            return byte(pick({0xA4, 0xA5, 0xA6, 0xA7, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF}));
        }
        if (what < 94) { prefixes(); byte(0x0F); byte(pick({0xA3, 0xAB, 0xB3, 0xBB})); return byte(0xC0 | (rng() & 0x3F)); }
        if (what < 95) { byte(0x1E); return byte(rng() % 2 ? 0x07 : 0x1F); }  // push ds, pop es or ds
        if (what < 96) { if (rng() % 8) return byte(0x90); byte(0x0F); byte(0x01); as32 = code32; return modrm(7, true); }  // INVLPG
        if (what < 106) return short_jump(0x70 + rng() % 16);
        if (what < 109) return short_jump(pick({0xE0, 0xE1, 0xE2, 0xE3, 0xEB}));
        if (what < 115) return jump_to(0xE8, routines[rng() % routines.size()]);
        if (what < 118 && starts.size() > 2) {  // back, but mostly only three times, so that the program gets on
            if (rng() % 16 == 0) return jump_to(0x80 + rng() % 16 + 0x100, starts[rng() % starts.size()]);
            byte(0x80); byte(code32 ? 0x05 : 0x06); number(kData + 0x48 + rng() % 8 - base, code32 ? 4 : 2); byte(0x40);  // add byte [...], 40h
            return jump_to(0x185, starts[rng() % starts.size()]);
        }
        // call or jump through a register or memory
        const size_t target = routines[rng() % routines.size()];
        if (!code32) byte(0x66);
        byte(0xB8);
        number(uint32_t(target) + entry, 4);
        if (rng() % 2) { byte(0xFF); return byte(0xD0); }
        byte(0xA3);
        number(kData + 0x40 - base, code32 ? 4 : 2);
        byte(0xFF);
        byte(code32 ? 0x15 : 0x16);
        number(kData + 0x40 - base, code32 ? 4 : 2);
    }

    void newer() {  // less usual instructions, and those that came with later processors
        prefixes();
        switch (rng() % 10) {
            case 0: byte(0x0F); byte(pick({0xA3, 0xAB, 0xB3, 0xBB})); return modrm(reg());
            case 1: byte(0x0F); byte(0xBA); modrm(4 + rng() % 4); return byte(rng() % 40);
            case 2: byte(0x0F); byte(pick({0xBC, 0xBD})); return modrm(reg());
            case 3: case 4: byte(0x0F); byte(0x40 + rng() % 16); return modrm(reg());
            case 5: byte(0x0F); byte(0xB0 + rng() % 2); return modrm(reg());
            case 6: byte(0x0F); byte(0xC0 + rng() % 2); return modrm(reg());
            case 7: byte(0x8F); return modrm(0, rng() % 8);
            case 8: if (rng() % 2) byte(0x9E); else { byte(0x0F); byte(0xA5 + rng() % 2 * 8); return modrm(reg()); } return;
            default: byte(0xD3); return modrm(4 + rng() % 4, true);
        }
    }
    void x87() {
        if (!code32 && rng() % 12 == 0) {  // mov bx, the last bytes of 64 KB; FLD or FSTP with 8 bytes
            byte(0xBB); number(0xFFF6 + rng() % 10, 2); byte(0xDD); return byte(rng() % 2 ? 0x07 : 0x1F);
        }
        prefixes();
        switch (rng() % 16) {
            case 0: case 1: case 2: byte(pick({0xD8, 0xDA, 0xDC, 0xDE})); return modrm(rng() % 8, true);  // arithmetic with memory
            case 3: case 4: byte(pick({0xD9, 0xDB, 0xDD, 0xDF})); return modrm(0, true);                   // FLD, FILD
            case 5: case 6: byte(pick({0xD9, 0xDB, 0xDD, 0xDF})); return modrm(2 + rng() % 2, true);       // FST, FSTP, FIST, FISTP
            case 7: byte(0xDF); return modrm(pick({5, 7}), true);
            case 8: case 9: case 10: { const uint32_t op = pick({0xD8, 0xDC, 0xDE}); byte(op); return byte(0xC0 | (rng() & 0x3F)); }
            case 11: byte(0xD9); return byte(pick({0xC0, 0xC1, 0xC2, 0xC9, 0xCA, 0xE0, 0xE1, 0xE4, 0xE8, 0xEE, 0xFA, 0xD0}));
            case 12: byte(0xDD); return byte(0xD0 | (rng() & 0x1F));
            case 13: byte(rng() % 2 ? 0xDB : 0xDF); return byte(0xE8 | (rng() & 0xF));                     // FUCOMI, FCOMI
            case 14:
                byte(0xDF); byte(0xE0);                                                                   // FNSTSW AX, and what usually comes next
                if (rng() % 3 == 0) return byte(0x9E);
                if (rng() % 2) { byte(0xF6); byte(0xC4); return byte(pick({0x01, 0x05, 0x40, 0x41, 0x45})); }
                return;
            default:
                if (rng() % 4 == 0) { byte(0xD9); return modrm(5, true); }                                 // FLDCW
                if (rng() % 4 == 0) { byte(0xDB); return byte(rng() % 2 ? 0xE2 : 0xE3); }                  // FNCLEX, FNINIT
                if (rng() % 2) return byte(0x9B);
                byte(rng() % 2 ? 0xD9 : 0xDD);
                return modrm(7, true);                                                                    // FNSTCW, FNSTSW
        }
    }
    void fixed_place(uint32_t r, uint32_t at) { byte(r << 3 | (code32 ? 5 : 6)); number(at, code32 ? 4 : 2); }  // operands: r, [at]
    void move_segment(uint32_t op, uint32_t s, uint32_t at) { byte(op); fixed_place(s, at); }
    void segments() {
        uint32_t at = kData + 0x60 + rng() % 8 - base;
        const uint32_t to = pick({0, 0, 3, 4, 5});  // ES, sometimes DS, FS, GS
        switch (unreal && rng() % 4 == 0 ? 2 : rng() % 9) {
            case 8: byte(0x8C); byte(0xD0); byte(0x8E); byte(0xD0); if (rng() % 2) return; byte(0x16); return byte(0x17);  // mov ax, ss; mov ss, ax; push ss; pop ss
            case 0: byte(0x8C); byte(0xD8); byte(0x8E); return byte(0xC0 | to << 3);  // mov ax, ds; mov es, ax
            case 1: move_segment(0x8C, 3, at); return move_segment(0x8E, to, at);
            case 2:  // LES, LDS, LFS, LGS with a 16-bit offset
                if (unreal && rng() % 2) at = 0xFFFC + rng() % 4;  // the segment is at the beginning of the 64 KB then
                move_segment(0x8C, 3, unreal ? (at + 2) & 0xFFFF : at + 2);
                if (code32) byte(0x66);
                if (to == 0) byte(0xC4);
                else if (to == 3) byte(0xC5);
                else { byte(0x0F); byte(0xB0 | to); }
                return fixed_place(pick({EAX, ECX, EDX}), at);
            case 3: byte(0x1E); prefixes(false); byte(0x0F); return byte(rng() % 2 ? 0xA1 : 0xA9);  // push ds; pop fs or gs
            case 4: {
                const bool big = rng() % 2;
                if (big) byte(0x66);
                byte(0x60);
                for (int k = 0, n = int(rng() % 3); k < n; k++) one(false);
                if (big && !code32 && rng() % 2) { byte(0x89); byte(0xE5); byte(0xC6); byte(0x46); byte(0x0E); byte(rng()); }  // mov bp, sp; mov byte [bp+0Eh], ...: the upper half of ESP
                if (big) byte(0x66);
                return byte(0x61);
            }
            case 5: prefixes(); return byte(0xD7);                                     // XLAT
            case 6: byte(0x0F); byte(0x31); byte(0xB8 + pick({EAX, EDX})); return number(value(), code32 ? 4 : 2);  // RDTSC
            default:  // a call with 32 bits in any kind of code
                if (!code32) byte(0x66);
                byte(0xE8);
                number(uint32_t(routines[0] - (code.size() + 4)), 4);
                if (!code32) { byte(0x83); byte(0xC4); byte(2); }  // the routine returns with 16 bits
        }
    }
    void system() {
        switch (rng() % 16) {
            case 0: case 1: case 2: case 3: case 4:  // an interrupt has to wait until POPF or STI
                if (rng() % 2) byte(0x9C);
                else { byte(0x68); number(0x200 | (rng() & 0xCD5), code32 ? 4 : 2); }
                byte(0xFA);
                byte(0xE4);
                byte(0x85);
                for (int k = 0, n = int(rng() % 3); k < n; k++) one(false);
                if (rng() % 4 == 0) { byte(0xFB); byte(0x42); }  // sti; inc edx
                byte(0x9D);
                return byte(0x42);
            case 5: case 6: case 7: case 8: case 9:  // ES changes to and fro, and with it the situation in which the code after it runs
                if (writable == CODE_SEGMENT && !unreal && rng() % 4) return byte(0x90);
                if (rng() % 2) { byte(0xE8); number(uint32_t(routines[0] - (code.size() + (code32 ? 4 : 2))), code32 ? 4 : 2); byte(0x26); byte(0x8B); byte(0x07); }  // comes back into the other situation
                byte(0x8C); byte(0xC0);              // mov ax, es
                if (code32) byte(0x66);
                byte(0x35); number(writable == CODE_SEGMENT ? 0x1000 : flat ? 2 * 8 ^ 6 * 8 : 2 * 8 ^ 5 * 8, 2);
                byte(0x8E); byte(0xC0);              // mov es, ax
                if (rng() % 2) { byte(0x26); byte(0x8B); byte(0x07); }  // mov eax, es:[edi] or [bx]
                return;
            case 10:
                if (rng() % 4) return byte(0x90);
                byte(0x68); number(0x202, code32 ? 4 : 2);
                byte(0x68); number(0x302, code32 ? 4 : 2);
                byte(0x9D); return byte(0x9D);       // single steps, switched on and off again
            case 11:
                if (rng() % 8) return byte(0x90);
                byte(0xB8); number(32 * 8, code32 ? 4 : 2); byte(0x8E); return byte(0xC0);  // a good descriptor, but after the end of the table
            case 12: {  // PUSHA at the end of a page, and the next one may be read-only
                if (!stack32 || rng() % 4) return byte(0x90);
                const auto big = [&](uint32_t op) { if (!code32) byte(0x66); byte(op); };
                big(0x89); byte(0xE2);               // mov edx, esp
                big(0xBC); number(kData + 0x7000 + 16 + rng() % 4 * 4, 4);
                big(0x60);
                big(0x61);
                big(0x89); return byte(0xD4);        // mov esp, edx
            }
            default: byte(0xE4); return byte(0x84);  // sometimes other code in the same place
        }
    }
    void special() {  // what random choice would hardly ever make
        if (rng() % 3 == 0) return system();
        if (rng() % 2) return segments();
        switch (rng() % 5) {
            case 4: if (rng() % 2) { byte(0xE4); return byte(0x84); } byte(0xE6); return byte(0x82 + (rng() & 1));  // other code in the same place
            case 0: case 1:  // changes an instruction that exists already
                if (writable == NEVER || numbers.empty()) return byte(0x90);
                if (writable == CODE_SEGMENT) byte(0x2E);
                byte(0xC6);
                byte(code32 ? 0x05 : 0x06);
                number(uint32_t(crossing && rng() % 3 == 0 ? crossing + rng() % (code32 ? 4 : 2) : numbers[rng() % numbers.size()]) + (writable == CODE_SEGMENT ? entry : kCode - base), code32 ? 4 : 2);
                return byte(rng());
            case 2: {  // a shift by 0, which leaves the flags alone
                byte(0xB1);
                byte(rng() % 3 * 32);
                prefixes(false);
                byte(0x38 | (rng() & 3));
                byte(0xC0 | (rng() & 0x3F));
                byte(0xD3);
                byte(0xC0 | pick({4, 5, 7}) << 3 | pick({EAX, EDX, EBX}));
                byte(0x0F);
                byte(0x90 + rng() % 16);
                return byte(0xC0 | (rng() & 7));
            }
            default: {  // a comparison, a division or multiplication that fits, and then a look at the flags
                if (!code32) byte(0x66);
                byte(0xBA);
                number(rng() % 4, 4);
                if (!code32) byte(0x66);
                byte(0xBB);
                number(kData + 0x10 + rng() % 16, 4);
                byte(0x38 | (rng() & 3));
                byte(0xC0 | (rng() & 0x3F));
                if (!code32) byte(0x66);
                byte(0xF7);
                byte(0xC0 | pick({4, 6, 6}) << 3 | EBX);
                byte(0x0F);
                byte(0x90 + rng() % 16);
                return byte(0xC0 | (rng() & 7));
            }
        }
    }

public:
    uint32_t entry = 0;  // EIP of the first byte
};

void put32(std::vector<uint8_t>& ram, uint32_t at, uint32_t v) { std::memcpy(&ram[at], &v, 4); }
void descriptor(std::vector<uint8_t>& ram, int n, uint32_t base, uint32_t limit, uint32_t access, uint32_t flags) {
    put32(ram, kGdt + uint32_t(n) * 8, (base << 16) | (limit & 0xFFFF));
    put32(ram, kGdt + uint32_t(n) * 8 + 4, (base & 0xFF000000) | flags << 20 | (limit & 0xF0000) | access << 8 | (base >> 16 & 0xFF));
}

struct Cut { int stretch = -1; int64_t length = 0; } cut;  // ends a program early, to find the place where a difference begins
int failed_stretch = 0;
struct Count { uint64_t programs = 0, instructions = 0, faults = 0, restarts = 0, breaks = 0, steps = 0, given_up = 0; };

const char* different_fpu(const Fpu& a, const Fpu& b) {  // null: they are the same
    if (a.control != b.control) return "control word";
    if (a.status != b.status) return "status word";
    if (a.top != b.top || a.used != b.used) return "stack";
    if (a.code_at != b.code_at || a.code_sel != b.code_sel || a.opcode != b.opcode) return "address of the instruction";
    if (a.data_at != b.data_at || a.data_sel != b.data_sel) return "address of the operand";
    for (int k = 0; k < 8; k++) if (a.reg[k].m != b.reg[k].m || a.reg[k].se != b.reg[k].se) return "register";
    return nullptr;
}

// Breakpoints: none; the same way in both machines; or in `b` one instruction at a time. Then the elements of repeated instructions
// count, so the numbers of instructions are different, and `b` runs until it is where `a` is.
enum Breakpoints { NONE, BOTH, STEPS };

bool same_segments(const Cpu& a, const Cpu& b) {
    for (int s = 0; s < SEG_COUNT; s++) if (a.seg[s].sel != b.seg[s].sel || a.seg[s].base != b.seg[s].base || a.seg[s].limit != b.seg[s].limit || a.seg[s].access != b.seg[s].access) return false;
    return true;
}

bool run(uint32_t seed, Machine& a, Machine& b, Count& count, bool show, Breakpoints breakpoints) {
    std::mt19937 rng{seed};
    const Kind kind = Kind(seed % KINDS);
    const bool paging = kind != REAL && seed / KINDS % 2, code32 = kind != REAL && kind != MIXED;
    Program p(rng, code32);
    const uint32_t code_base = kind == FLAT || kind == ABOVE ? 0 : kCode, data_base = kind == FLAT || kind == ABOVE ? 0 : kind == LIMITED ? 0x8000 : kData;
    p.base = data_base;
    p.entry = kCode - code_base;
    p.limit = kind == ABOVE ? 0x10 : kind == LIMITED ? 0x2FF35 : 0xFFFF;
    p.writable = kind == FLAT || kind == ABOVE ? Program::DATA_SEGMENT : kind == REAL ? Program::CODE_SEGMENT : Program::NEVER;
    p.flat = kind == FLAT;
    p.stack32 = kind != REAL && kind != ABOVE;
    p.coprocessor = seed / 7 % 4 == 0;
    const bool unreal = p.unreal = kind == REAL && seed % 3 == 0;  // segments of 4 GB, which BIOSes like to use
    p.make();
    if (p.code.size() > kCodeSize) return true;
    const bool short_code = seed % 16 == 7;  // the code segment ends before the code does

    std::vector<uint8_t> ram(kRam);
    for (size_t k = kData; k < kRam; k++) ram[k] = uint8_t(rng());
    std::memcpy(&ram[kCode], p.code.data(), p.code.size());
    std::memcpy(&ram[kOther], &ram[kCode & ~0xFFFu], 0x2000);
    for (const size_t at : p.numbers) ram[kOther + (kCode & 0xFFF) + at] ^= 0x11;
    // Segments: 1 code, 2 data, 3 stack, 4 flat code for the handlers, 5 flat data
    descriptor(ram, 1, code_base, kind == FLAT || kind == ABOVE ? (short_code ? 5 : 0xFFFFF) : short_code ? 0x3F0 : 0xFFFF, 0x9B, code32 ? kind == LIMITED ? 4 : 12 : 0);
    descriptor(ram, 2, data_base, kind == FLAT || unreal ? 0xFFFFF : kind == ABOVE ? 0xF : kind == LIMITED ? 0x2FF35 : 0xFFFF, kind == ABOVE ? 0x97 : 0x93, kind == FLAT || kind == ABOVE || unreal ? 12 : 4);
    descriptor(ram, 3, kind == REAL ? kStack : 0, 0xFFFFF, 0x93, 12);
    descriptor(ram, 4, 0, 0xFFFFF, 0x9B, 12);
    descriptor(ram, 5, 0, 0xFFFFF, 0x93, 12);
    descriptor(ram, 6, 0x8000, 0x2FF35, 0x93, 4);
    descriptor(ram, 32, 0, 0xFFFFF, 0x93, 12);
    for (uint32_t v = 0; v < 256; v++) {  // interrupt 20h returns, everything else halts
        put32(ram, kIdt + v * 8, 4 * 8 << 16 | (v == 0x20 ? kHandlers : kHandlers + 8));
        put32(ram, kIdt + v * 8 + 4, 0x8E00);
        if (kind == REAL) put32(ram, v * 4, v == 0x20 ? kHandlers : kHandlers + 8);
    }
    ram[kHandlers] = 0xCF;
    ram[kHandlers + 8] = 0xF4;
    if (breakpoints != NONE && kind != REAL) {  // these load DR7 anew like Windows XP, and the first one lets the instruction run
        static constexpr uint8_t kBreak[] = {0x50, 0x0F, 0x21, 0xF8, 0x0F, 0x23, 0xF8, 0x58, 0x81, 0x4C, 0x24, 0x08, 0, 0, 1, 0, 0xCF}, kIrq[] = {0x50, 0x0F, 0x21, 0xF8, 0x0F, 0x23, 0xF8, 0x58, 0xCF};
        std::memcpy(&ram[kHandlers + 0x10], kBreak, sizeof kBreak);
        std::memcpy(&ram[kHandlers + 0x30], kIrq, sizeof kIrq);
        put32(ram, kIdt + 8, 4 * 8 << 16 | (kHandlers + 0x10));
        put32(ram, kIdt + 0x20 * 8, 4 * 8 << 16 | (kHandlers + 0x30));
    }
    if (paging) {  // the same addresses, but some pages are missing or read-only
        put32(ram, kPages, (kPages + 0x1000) | 0x67);
        for (uint32_t n = 0; n < 1024; n++) {
            uint32_t rights = 7;
            if (n >= kData >> 12 && n < (kStack >> 12)) rights = n % 16 == 5 ? 0 : n % 16 == 6 ? 5 : 7;
            if (breakpoints == STEPS) rights |= 0x20;  // "accessed": decoding looks a bit ahead, sometimes into the next page
            put32(ram, kPages + 0x1000 + n * 4, n << 12 | rights);
        }
    }
    uint32_t regs[8], dr[8] = {}, flags = 0, cr0 = 0;
    Fpu fpu;
    const auto new_registers = [&] {
        fpu.init();
        fpu.top = rng() & 7;
        fpu.used = uint8_t(rng() | rng());
        fpu.control = uint16_t(rng() % 4 ? 0x27F : 0x40 | (rng() % 4 ? 0x3F : rng() & 0x3F) | (rng() & 0xF00));
        for (F80& v : fpu.reg) v = rng() % 16 ? F80{uint64_t(rng()) << 32 | (rng() % 2 ? rng() : 0) | 1ull << 63, uint16_t((rng() & 0x8000) | (16383 - 40 + rng() % 80))} : F80{rng() % 2, uint16_t(rng())};
        fpu.update_error();
        cr0 = CR0_ET | (rng() % 8 ? CR0_NE : 0) | (rng() % 16 ? 0 : 1u << (1 + rng() % 3));
        for (auto& r : regs) r = rng();
        for (const int r : {EBX, ESI, EDI, EBP}) regs[r] = (kData + rng() % 0x4000 - data_base) & (code32 ? ~0u : 0x7FFF);
        if (!code32 && (unreal || seed % 2)) for (const int r : {EBX, ESI, EDI, EBP}) regs[r] |= (unreal || seed % 4 == 1 ? rng() % 3 : rng()) << 16;  // 16-bit addresses leave that out
        // Operands across the end of 64 KB. Only large segments let a program get there without a fault
        if (unreal) for (const int r : {EBX, ESI, EDI, EBP}) if (rng() % 4 == 0) regs[r] = (regs[r] & ~0xFFFFu) | (0xFFF0 + rng() % 16);
        regs[ESP] = kind == REAL ? (seed % 4 ? 0x8000 : 0x10) | rng() << 16 : kStack + 0x8000;
        flags = F_IF | (rng() & 0x8D5);
        if (breakpoints == NONE) return;
        for (int n = 0; n < 4; n++) {  // on code, sometimes where there is none, and seldom on data
            const bool data = rng() % 24 == 0;
            dr[n] = data ? kData + rng() % 0x4000 : rng() % 8 ? uint32_t(kCode + p.starts[rng() % p.starts.size()]) : rng() % 0x8000;
            dr[7] = (dr[7] & ~(0xF0000u << 4 * n | 3u << 2 * n)) | (data ? (rng() % 2 ? 0xDu : 0xFu) << (16 + 4 * n) : 0) | (rng() % 4) << 2 * n;
        }
        // Without any, `b` would run whole blocks. After STI they can begin one instruction later than those of `a`, and the two never meet
        if (breakpoints == STEPS && !(dr[7] & 0xFF)) dr[7] |= 2;
    };
    const auto start = [&](Machine& m, size_t at) {  // somewhere in the program, with good segments and pointers
        static const Insn none{};
        m.halted = false;
        m.fpu = fpu;
        if (kind == REAL) {
            if (unreal) {
                m.set_cr0(&none, CR0_PE | CR0_ET);
                for (const int s : {DS, ES, FS, GS}) m.load_seg(&none, s, 2 * 8);
                m.load_seg(&none, SS, 3 * 8);
            }
            m.set_cr0(&none, cr0);
            m.load_seg_real(CS, uint16_t(kCode >> 4));
            // Not always at the beginning of a page: then the end of 64 KB is inside of one
            for (const int s : {DS, ES, FS, GS}) m.load_seg_real(s, uint16_t((kData >> 4) + (p.coprocessor || (unreal && seed / 5 % 2) ? 8 : 0)));
            m.load_seg_real(SS, uint16_t(kStack >> 4));
        } else {
            m.set_cr0(&none, CR0_PE | CR0_WP | (paging ? CR0_PG : 0) | cr0);
            m.far_jump(&none, 8, kCode - code_base, 4, false);
            for (const int s : {DS, ES, FS, GS}) m.load_seg(&none, s, 2 * 8);
            m.load_seg(&none, SS, kind == ABOVE ? 2 * 8 : 3 * 8);
        }
        std::memcpy(m.r, regs, sizeof regs);
        m.eip = uint32_t(kCode - code_base + at);
        m.set_eflags(flags, ~0u);
        if (breakpoints != NONE) for (const int n : {0, 1, 2, 3, 6, 7}) m.set_dr(n, dr[n]);
    };
    const auto begin = [&](Machine& m, size_t at) {
        m.irq_line = false;
        m.halted = true;  // run() only takes notice of a stop() that the last program has left, maybe in one machine only
        m.run(1);
        m.reset();
        m.reads = m.written = m.outside = 0;
        m.ram() = ram;
        m.gdtr = {kGdt, 0xFF};
        m.idtr = kind == REAL ? TableReg{0, 0x3FF} : TableReg{kIdt, 0x7FF};
        static const Insn none{};
        if (paging) m.cr3 = kPages;
        if (kind != REAL) m.set_cr0(&none, CR0_PE | CR0_WP | (paging ? CR0_PG : 0) | CR0_ET);
        start(m, at);
    };
    // The program has ruined what start() needs: its tables, or it is in another mode or level
    const auto lost = [&](Machine& m) {
        const auto changed = [&](uint32_t from, uint32_t to) { return std::memcmp(&m.ram()[from], &ram[from], to - from) != 0; };
        if (m.shutdown || m.cpl || m.get_eflags() & F_VM || bool(m.cr0 & CR0_PE) != (kind != REAL) || m.gdtr.base != kGdt || changed(kGdt, kGdt + 0x200)) return true;
        if (!paging) return false;
        if (!(m.cr0 & CR0_PG) || m.cr3 != kPages) return true;
        for (uint32_t at = kPages; at < kPages + 0x2000; at += 4) {
            uint32_t now, before;
            std::memcpy(&now, &m.ram()[at], 4);
            std::memcpy(&before, &ram[at], 4);
            if ((now ^ before) & ~0x60u && at != kPages + 0x1000 + 5 * 4 && at != kPages + 0x1000 + 6 * 4) return true;  // without "accessed" and "written"
        }
        return false;
    };
    new_registers();
    for (Machine* m : {&a, &b}) {
        begin(*m, p.main);
    }
    count.programs++;
    for (int stretch = 0; stretch < 60; stretch++) {
        int64_t length = 1 + int64_t(rng() % (stretch % 3 == 0 ? 20 : stretch % 3 == 1 ? 300 : 1000));
        if (rng() % 8 == 0) { a.set_irq(true); b.set_irq(true); }
        if (stretch == cut.stretch) length = cut.length;
        const uint32_t from = b.eip;
        const uint64_t na = a.run(length);
        uint64_t nb = 0;
        bool cut_up = false;  // a repeated instruction ran in pieces. It may have billions of them, or overwrite itself: then the two can't meet any more
        if (breakpoints != STEPS) nb = b.run(length);
        else for (int k = 0; k < 400000 && !(a.eip == b.eip && !std::memcmp(a.r, b.r, 32) && a.written == b.written && a.reads == b.reads && a.halted == b.halted && a.get_eflags() == b.get_eflags() && a.dr[6] == b.dr[6] && same_segments(a, b) && !different_fpu(a.fpu, b.fpu) && a.ram() == b.ram()); k++) {
            const uint32_t eip = b.eip, left = b.r[ECX];
            b.run(1);
            cut_up |= b.eip == eip && b.r[ECX] != left;
            if (b.halted || b.shutdown) break;
        }
        if (breakpoints == STEPS) { nb = na; b.inhibit = a.inhibit; }  // it may still stand behind a MOV SS where the other one has passed by in a loop
        count.instructions += na;
        count.breaks += a.dr[6] & 15 ? 1 : 0;
        // The compiler may look at the page tables twice. That only shows if the program has made them point to where there is no memory
        const bool tables_outside = a.outside != b.outside && paging && lost(b);
        const bool same = na == nb && !std::memcmp(a.r, b.r, 32) && a.eip == b.eip && a.get_eflags() == b.get_eflags() && same_segments(a, b) &&
                          !different_fpu(a.fpu, b.fpu) && a.reads == b.reads && a.written == b.written && (a.outside == b.outside || tables_outside || breakpoints == STEPS) && a.halted == b.halted && a.shutdown == b.shutdown && a.cr2 == b.cr2 && a.dr[6] == b.dr[6] && a.dr[7] == b.dr[7] && a.ram() == b.ram();
        if (!same && cut_up) { count.given_up++; return true; }
        if (!same) {
            failed_stretch = stretch;
            if (cut.length) std::printf("  the first difference is in or after the code at %x. Length %lld. Everything that is different then:\n", from - p.entry, (long long)length);
            std::printf("FAIL program %u (segments %d, paging %d, breakpoints %d), stretch %d: %llu / %llu instructions\n", seed, kind, paging, breakpoints, stretch, (unsigned long long)na, (unsigned long long)nb);
            static const char* const kNames[] = {"EAX", "ECX", "EDX", "EBX", "ESP", "EBP", "ESI", "EDI"};
            for (int k = 0; k < 8; k++) if (a.r[k] != b.r[k]) std::printf("  %s %08x, right is %08x\n", kNames[k], a.r[k], b.r[k]);
            std::printf("  EIP %x / %x (code %x), EFLAGS %x / %x, CS %x / %x, halted %d / %d, ports %x / %x\n", a.eip, b.eip, a.eip - p.entry, a.get_eflags(), b.get_eflags(), a.seg[CS].sel, b.seg[CS].sel, a.halted, b.halted, a.written, b.written);
            if (const char* what = different_fpu(a.fpu, b.fpu)) std::printf("  x87: %s, control %x, status %x / %x\n", what, b.fpu.control, a.fpu.status_word(), b.fpu.status_word());
            std::printf("  DR0 %x DR1 %x DR2 %x DR3 %x DR6 %x / %x DR7 %x / %x\n", a.dr[0], a.dr[1], a.dr[2], a.dr[3], a.dr[6], b.dr[6], a.dr[7], b.dr[7]);
            static const char* const kSegments[] = {"ES", "CS", "SS", "DS", "FS", "GS"};
            for (int s = 0; s < SEG_COUNT; s++) if (const Segment &x = a.seg[s], &y = b.seg[s]; x.sel != y.sel || x.base != y.base || x.limit != y.limit || x.access != y.access)
                std::printf("  %s %04x base %x limit %x access %x, right is %04x base %x limit %x access %x\n", kSegments[s], x.sel, x.base, x.limit, x.access, y.sel, y.base, y.limit, y.access);
            std::printf("  port reads %u / %u, accesses outside %u / %u, CR2 %x / %x, DS %x / %x\n", a.reads, b.reads, a.outside, b.outside, a.cr2, b.cr2, a.seg[DS].base, b.seg[DS].base);
            for (size_t k = 0; k < kRam; k++) if (a.ram()[k] != b.ram()[k]) { std::printf("  memory %zx: %02x / %02x\n", k, a.ram()[k], b.ram()[k]); break; }
            if (show) { if (FILE* f = std::fopen("test_jit.bin", "wb")) { std::fwrite(p.code.data(), 1, p.code.size(), f); std::fclose(f); std::printf("  the code is in test_jit.bin: ndisasm -b %d, main part at %zx\n", code32 ? 32 : 16, p.main); } }
            return false;
        }
        if (stretch == cut.stretch) return true;
        if (!a.halted && !a.shutdown && !tables_outside && rng() % 4) continue;
        // After an exception, and now and then because of endless loops, it goes on somewhere else
        count.faults += a.halted;
        new_registers();
        const size_t at = p.starts[rng() % p.starts.size()];
        const bool again = lost(a) || lost(b);
        count.restarts += again;
        for (Machine* m : {&a, &b}) again ? begin(*m, at) : start(*m, at);
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const uint32_t programs = argc > 1 ? uint32_t(std::atoi(argv[1])) : 5000, first = argc > 2 ? uint32_t(std::atoi(argv[2])) : 1;
    Machine a, b;
    b.use_jit(0);
    Count count;
    uint64_t blocks = 0, links = 0;
    int bad = 0;
    for (uint32_t seed = first; seed < first + programs && bad < 5; seed++) {
        bool compiled = false;
        const auto test = [&] {
            compiled = a.use_jit(seed % 4 ? 1 : 2 + seed / 4 % 2);
            if (compiled) a.jit->mode = Jit::Mode(seed / 8 % 3);
            a.look_every = 0;
            a.always_step = a.quiet = b.always_step = b.quiet = false;
            if (!run(seed, a, b, count, argc > 2, seed % 6 == 5 ? BOTH : NONE)) return false;
            if (seed % 6 != 4) return true;
            a.quiet = b.quiet = b.always_step = true;
            count.steps++;
            return run(seed, a, b, count, argc > 2, STEPS);
        };
        if (!test()) {
            bad++;
            if (argc > 2) {
                cut.stretch = failed_stretch;
                for (cut.length = 1; cut.length < 1000 && test(); cut.length++) {}
                cut = {};
            }
        }
#if defined(__aarch64__)
        if (!compiled) { std::puts("FAIL: no compiler"); return 1; }
#endif
        if (compiled) { blocks = a.jit->blocks; links = a.jit->linked; }
    }
    if (count.given_up > 3 + count.steps / 500) { std::puts("FAIL: too many programs without a result"); bad++; }
    std::printf("%llu programs, %llu of them step by step (%llu without a result), %llu instructions, %llu exceptions, %llu breakpoints seen, %llu restarts, %llu compiled blocks, %llu links: %s\n", (unsigned long long)count.programs, (unsigned long long)count.steps, (unsigned long long)count.given_up, (unsigned long long)count.instructions,
                (unsigned long long)count.faults, (unsigned long long)count.breaks, (unsigned long long)count.restarts, (unsigned long long)blocks, (unsigned long long)links, bad ? "FAILED" : "all equal");
    return bad ? 1 : 0;
}
