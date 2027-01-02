// Tests of how the CPU runs code: decoded blocks, self-modifying code, interrupts, tracing.
// What single instructions do is checked by tests/sst386.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "bench/minicpu.h"
#include "cpu/cpu.h"
#include "cpu/fpu_fast.h"

using namespace emu;

namespace {

int failures = 0;
#define CHECK(x) do { if (!(x)) { failures++; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
#define EQUAL(a, b) do { const long long a_ = (long long)(a), b_ = (long long)(b); if (a_ != b_) { failures++; std::printf("FAIL line %d: %s = %llx, want %llx\n", __LINE__, #a, a_, b_); } } while (0)

struct TestBus : Bus {
    using Bus::Bus;
    std::function<uint32_t(uint16_t)> on_read;
    std::function<void(uint16_t, uint32_t)> on_write;
    uint32_t io_read(uint16_t port, int size) override { return on_read ? on_read(port) : Bus::io_read(port, size); }
    void io_write(uint16_t port, uint32_t value, int size) override { if (on_write) on_write(port, value); else Bus::io_write(port, value, size); }
};

struct Machine : TestBus, Cpu {
    int vector = 0x20, acks = 0;
    explicit Machine(uint32_t ram = 2u << 20, Model model = Model::I386) : TestBus(ram), Cpu(static_cast<Bus&>(*this), model) {}
    int irq_ack() override { acks++; irq_line = false; return vector; }

    void put(uint32_t at, std::initializer_list<int> bytes) { for (int b : bytes) ram()[at++] = uint8_t(b); }
    uint16_t word(uint32_t at) { return uint16_t(ram()[at] | ram()[at + 1] << 8); }
    void handler(int v, uint16_t seg_, uint16_t off) { put(uint32_t(v) * 4, {off & 0xFF, off >> 8, seg_ & 0xFF, seg_ >> 8}); }
    void start(uint16_t cs, uint16_t ip, uint16_t sp = 0x8000) {
        for (int s = 0; s < SEG_COUNT; s++) load_seg_real(s, cs);
        eip = ip;
        r[ESP] = sp;
    }
};

// Code at 1000:0000 in all of these; address 10000h.
void directed() {
    {   // An instruction changes the next one, which is already decoded.
        Machine m;
        m.put(0x10000, {0xC6, 0x06, 0x06, 0x00, 0x42,   // mov byte [6],42h   changes the operand of the next line
                        0xB0, 0x11,                     // mov al,11h
                        0xF4});
        m.start(0x1000, 0);
        EQUAL(m.run(100), 3);
        EQUAL(m.r[EAX] & 0xFF, 0x42);
        CHECK(m.halted);
    }
    {   // A loop patches a routine it has already called.
        Machine m;
        m.put(0x10000, {0xB9, 0x05, 0x00,               // mov cx,5
                        0xE8, 0x0A, 0x00,               // l: call 10h
                        0xFE, 0x06, 0x11, 0x00,         // inc byte [11h]
                        0xE2, 0xF7,                     // loop l
                        0xF4});
        m.put(0x10010, {0x04, 0x01, 0xC3});             // add al,1 / ret
        m.start(0x1000, 0);
        m.run(1000);
        CHECK(m.halted);
        EQUAL(m.r[EAX] & 0xFF, 1 + 2 + 3 + 4 + 5);
    }
    {   // An instruction lies across a page border and its second half changes.
        Machine m;
        m.put(0x10FFE, {0xB8, 0x34, 0x12, 0xC3});       // mov ax,1234h / ret
        m.put(0x10000, {0xE8, 0xFB, 0x0F,               // call 0FFEh
                        0x89, 0xC3,                     // mov bx,ax
                        0xC6, 0x06, 0x00, 0x10, 0x99,   // mov byte [1000h],99h
                        0xE8, 0xF1, 0x0F,               // call 0FFEh
                        0xF4});
        m.start(0x1000, 0);
        m.run(100);
        CHECK(m.halted);
        EQUAL(m.r[EBX] & 0xFFFF, 0x1234);
        EQUAL(m.r[EAX] & 0xFFFF, 0x9934);
    }
    {   // HLT waits for an interrupt and goes on after it. STI delays the interrupt by one instruction.
        Machine m;
        m.handler(0x20, 0x1000, 0x100);
        m.put(0x10000, {0xFB, 0xF4, 0x43, 0xF4});       // sti / hlt / inc bx / hlt
        m.put(0x10100, {0x40, 0xCF});                   // inc ax / iret
        m.start(0x1000, 0);
        m.set_irq(true);
        m.run(1);
        EQUAL(m.acks, 0);
        m.run(100);
        CHECK(m.halted);
        EQUAL(m.acks, 1);
        EQUAL(m.r[EAX], 1);
        EQUAL(m.r[EBX], 1);
        EQUAL(m.eip, 4);
        CHECK(m.eflags & F_IF);
    }
    {   // No interrupt between MOV SS and the next instruction.
        Machine m;
        m.handler(0x20, 0x1000, 0x100);
        m.put(0x10000, {0x8E, 0xD0,                     // mov ss,ax
                        0xBC, 0x00, 0x40,               // mov sp,4000h
                        0xF4});
        m.put(0x10100, {0xF4});
        m.start(0x1000, 0);
        m.r[EAX] = 0x1800;
        m.eflags |= F_IF;
        m.run(1);
        m.set_irq(true);
        m.run(100);
        EQUAL(m.acks, 1);
        EQUAL(m.seg[SS].sel, 0x1800);
        EQUAL(m.r[ESP], 0x3FFA);
        EQUAL(m.word(0x18000 + 0x3FFA), 5);             // it came right after MOV SP
    }
    {   // An interrupt stops REP INSB after 10 bytes; the instruction then finishes.
        Machine m;
        int reads = 0;
        m.on_read = [&](uint16_t) { if (++reads == 10) m.set_irq(true); return uint32_t(reads); };
        m.handler(0x20, 0x1000, 0x100);
        m.put(0x10000, {0xF3, 0x6C, 0xF4});             // rep insb / hlt
        m.put(0x10100, {0x89, 0xCB, 0xCF});             // mov bx,cx / iret
        m.start(0x1000, 0);
        m.r[ECX] = 25;
        m.r[EDI] = 0x200;
        m.eflags |= F_IF;
        m.run(1000);
        CHECK(m.halted);
        EQUAL(m.acks, 1);
        EQUAL(m.r[EBX], 15);
        EQUAL(m.r[ECX], 0);
        EQUAL(reads, 25);
        for (int k = 0; k < 25; k++) EQUAL(m.ram()[size_t(0x10200 + k)], k + 1);
    }
    {   // Tracing: one trap after every instruction, none for INT itself, and the handler runs untraced.
        Machine m;
        m.handler(1, 0x1000, 0x100);
        m.handler(0x30, 0x1000, 0x110);
        m.put(0x10000, {0x9D,                           // popf   sets TF
                        0x41, 0x41,                     // inc cx (twice)
                        0xCD, 0x30,                     // int 30h
                        0x41, 0x9C, 0x58,               // inc cx / pushf / pop ax
                        0xF4});
        m.put(0x10100, {0x43, 0xCF});                   // inc bx / iret
        m.put(0x10110, {0x42, 0xCF});                   // inc dx / iret
        m.start(0x1000, 0, 0x7FFE);
        m.put(0x17FFE, {0x02, 0x01});
        m.r[EDX] = 0;
        for (int k = 0; k < 100 && m.eip != 8; k++) m.run(1);
        EQUAL(m.eip, 8);
        EQUAL(m.r[ECX], 3);
        EQUAL(m.r[EDX], 1);
        EQUAL(m.r[EBX], 5);                             // inc, inc, inc, pushf, pop
        CHECK(m.r[EAX] & F_TF);
    }
    {   // Tracing: no trap between MOV SS and the next instruction, so that programs can change SS and SP safely.
        // STI delays interrupts only, not the trap. Early 8088 chips had this wrong, and test programs look for it.
        Machine m;
        m.handler(1, 0x1000, 0x100);
        m.put(0x10000, {0x9D,                           // popf   sets TF
                        0x8E, 0xD0,                     // mov ss,ax      no trap
                        0xBC, 0x00, 0x70,               // mov sp,7000h   trap 1
                        0xFB,                           // sti            trap 2
                        0x50, 0x17,                     // push ax (3) / pop ss   no trap
                        0x41,                           // inc cx         trap 4
                        0xF4});
        m.put(0x10100, {0x43,                           // inc bx
                        0x55, 0x89, 0xE5, 0xD1, 0xE2, 0x03, 0x56, 0x02, 0x5D,  // push bp / mov bp,sp / shl dx,1 / add dx,[bp+2] / pop bp
                        0xCF});                         // iret
        m.start(0x1000, 0, 0x7FFE);
        m.put(0x17FFE, {0x02, 0x01});
        m.r[EAX] = 0x1000;
        m.r[EDX] = 0;
        for (int k = 0; k < 200 && m.eip != 10; k++) m.run(1);
        EQUAL(m.eip, 10);
        EQUAL(m.r[EBX], 4);
        EQUAL(m.r[EDX] & 0xFFFF, ((6 * 2 + 7) * 2 + 8) * 2 + 10);  // the four places where a trap came
    }
    {   // No room for the exception frame: the processor stops.
        Machine m;
        m.put(0x10000, {0x0F, 0x0B});
        m.start(0x1000, 0, 1);
        m.run(100);
        CHECK(m.shutdown && m.halted);
    }
    {   // System instructions, which the single-step suite leaves out.
        Machine m;
        m.put(0x10000, {0x0F, 0x01, 0x16, 0x00, 0x02,         // lgdt [200h]          24-bit base
                        0x66, 0x0F, 0x01, 0x1E, 0x00, 0x02,   // lidt [200h] (32-bit) 32-bit base
                        0x0F, 0x01, 0x06, 0x10, 0x02,         // sgdt [210h]
                        0x0F, 0x01, 0x0E, 0x18, 0x02,         // sidt [218h]
                        0x0F, 0x01, 0xE3,                     // smsw bx
                        0x0F, 0x20, 0xC1,                     // mov ecx,cr0
                        0x0F, 0x23, 0xF9,                     // mov dr7,ecx
                        0x0F, 0x21, 0xFA,                     // mov edx,dr7
                        0x0F, 0x22, 0xD9,                     // mov cr3,ecx
                        0xF4});
        m.put(0x10200, {0x34, 0x12, 0x78, 0x56, 0x01, 0x9A}); // limit 1234h, base 9A015678h
        m.start(0x1000, 0);
        m.cr0 = CR0_ET | CR0_TS;
        m.run(100);
        CHECK(m.halted);
        EQUAL(m.last_vector, -1);
        EQUAL(m.gdtr.base, 0x015678);
        EQUAL(m.gdtr.limit, 0x1234);
        EQUAL(m.idtr.base, 0x9A015678);
        EQUAL(m.word(0x10210), 0x1234);
        EQUAL(m.word(0x10214), 0x0001);
        EQUAL(m.word(0x1021C), 0x9A01);
        EQUAL(m.r[EBX] & 0xFFFF, CR0_ET | CR0_TS);
        EQUAL(m.r[EDX], CR0_ET | CR0_TS | 0x400);             // one bit of DR7 is always on
        EQUAL(m.cr3, CR0_ET | CR0_TS);
    }
    {   // LMSW changes only the low four bits of CR0. TR6 and TR7 keep their value.
        Machine m;
        m.put(0x10000, {0x0F, 0x01, 0xF0,                     // lmsw ax
                        0x0F, 0x26, 0xF3,                     // mov tr6,ebx
                        0x0F, 0x24, 0xF1,                     // mov ecx,tr6
                        0xF4});
        m.start(0x1000, 0);
        m.cr0 = CR0_ET | CR0_TS;
        m.r[EAX] = 0xFFF6;                                    // MP and EM on, TS off
        m.r[EBX] = 0x12345678;
        m.run(100);
        CHECK(m.halted);
        EQUAL(m.cr0, CR0_ET | CR0_MP | CR0_EM);
        EQUAL(m.r[ECX], 0x12345678);
    }
    {   // LIDT moves the interrupt table in real mode too; a vector outside the table gives a double fault.
        Machine m;
        m.put(0x15000 + 0x20 * 4, {0x00, 0x01, 0x00, 0x10});  // vector 20h
        m.put(0x15000 + 8 * 4, {0x00, 0x03, 0x00, 0x10});     // vector 8
        m.idtr = {0x15000, 0x20 * 4 + 3};
        m.put(0x10000, {0xCD, 0x20, 0xCD, 0x21});             // int 20h / int 21h
        m.put(0x10100, {0x40, 0xCF});                         // inc ax / iret
        m.put(0x10300, {0xF4});
        m.start(0x1000, 0);
        m.run(100);
        EQUAL(m.r[EAX], 1);
        EQUAL(m.last_vector, EX_DF);
        EQUAL(m.eip, 0x301);
        CHECK(m.halted && !m.shutdown);
    }
    {   // Not allowed: MOV CS, MOV from CR1, protected-mode instructions, 486 instructions.
        for (auto code : std::initializer_list<std::initializer_list<int>>{{0x8E, 0xC8}, {0x0F, 0x20, 0xC8}, {0x63, 0xC0}, {0x0F, 0x00, 0xC0},
                                                                           {0x0F, 0xC1, 0xC0}, {0x0F, 0xA2}, {0x0F, 0x01, 0x38}, {0xF0, 0x90}}) {
            Machine m;
            m.handler(EX_UD, 0x1000, 0x100);
            m.put(0x10000, code);
            m.put(0x10100, {0xF4});
            m.start(0x1000, 0);
            m.run(10);
            EQUAL(m.last_vector, EX_UD);
            EQUAL(m.word(0x17FFA), 0);                        // address of the faulting instruction
        }
    }
    {   // run() returns near the requested number of instructions and continues where it was.
        Machine m;
        m.put(0x10000, {0x40, 0xEB, 0xFD});             // l: inc ax / jmp l
        m.start(0x1000, 0);
        uint64_t n = 0;
        for (int k = 0; k < 100; k++) n += m.run(7);
        CHECK(n >= 700 && n < 1000);
        EQUAL(m.r[EAX], (n + 1) / 2);
    }
}

void models() {
    // POPF can set AC only from the 486 on, and ID only if there is CPUID. This is how programs recognise the processor.
    for (Model model : {Model::I386, Model::I486, Model::Pentium}) {
        Machine m(2u << 20, model);
        m.put(0x10000, {0x66, 0x68, 0x00, 0x00, 0x24, 0x00,   // push dword 240000h
                        0x66, 0x9D, 0x66, 0x9C, 0x66, 0x58,   // popfd / pushfd / pop eax
                        0xF4});
        m.start(0x1000, 0);
        m.run(100);
        EQUAL(m.r[EAX] & 0x240000, model == Model::Pentium ? 0x240000 : model == Model::I486 ? 0x40000 : 0);
    }
    {   // The Pentium names itself, and refuses model-specific registers that it doesn't have.
        Machine m(2u << 20, Model::Pentium);
        m.put(0x10000, {0x66, 0x31, 0xC0, 0x0F, 0xA2,         // xor eax,eax / cpuid
                        0x66, 0x89, 0xC6, 0x66, 0x89, 0xCF,   // mov esi,eax / mov edi,ecx
                        0x66, 0x53, 0x66, 0x52,               // push ebx / push edx
                        0x66, 0x31, 0xC0, 0x40, 0x0F, 0xA2,   // xor eax,eax / inc ax / cpuid
                        0xF4});
        m.start(0x1000, 0);
        m.run(100);
        EQUAL(m.r[ESI], 1);
        EQUAL(m.r[EDI], 0x6C65746E);                          // "ntel"
        CHECK(std::memcmp(m.ram().data() + 0x17FF8, "ineIGenu", 8) == 0);
        EQUAL(m.r[EAX], 0x52C);
        EQUAL(m.r[EDX], 0x1BD);                               // FPU VME- DE PSE TSC MSR- PAE- MCE CX8
    }
    {
        Machine m(2u << 20, Model::Pentium);
        m.handler(EX_GP, 0x1000, 0x100);
        m.put(0x10000, {0x66, 0xB9, 0x78, 0x56, 0x34, 0x12, 0x0F, 0x32, 0xF4});  // mov ecx,12345678h / rdmsr
        m.put(0x10100, {0xF4});
        m.start(0x1000, 0);
        m.run(100);
        EQUAL(m.last_vector, EX_GP);
    }
    // BSWAP, INVD, WBINVD, INVLPG, CMPXCHG and XADD exist on the 486, CPUID and RDTSC do not yet.
    const std::pair<std::vector<int>, bool> kCodes[] = {{{0x0F, 0xC8}, true}, {{0x0F, 0x08}, true}, {{0x0F, 0x09}, true}, {{0x0F, 0x01, 0x38}, true},
                                                                  {{0x0F, 0xB1, 0xC0}, true}, {{0x0F, 0xC1, 0xC0}, true}, {{0x0F, 0xA2}, false}, {{0x0F, 0x31}, false}};
    for (const auto& [code, exists] : kCodes) {
        Machine m(2u << 20, Model::I486);
        m.handler(EX_UD, 0x1000, 0x100);
        for (uint32_t k = 0; k < 8; k++) m.put(0x10000 + k, {0xF4});
        for (size_t k = 0; k < code.size(); k++) m.put(uint32_t(0x10000 + k), {code[k]});
        m.put(0x10100, {0xF4});
        m.start(0x1000, 0);
        m.run(10);
        CHECK(m.halted);
        EQUAL(m.last_vector, exists ? -1 : EX_UD);
    }
}

// The quick check of offsets must never allow more than the exact rule, and it must not miss the usual cases.
void segments() {
    std::mt19937 random(3);
    auto edge = [&] { const uint32_t near[] = {0, 0xFFF, 0x1000, 0xFFFF, 0x10000, 0xFFFFF, 0xFFFFFFFF}; return near[random() % 7] + random() % 9 - 4; };
    int wrong = 0, quick = 0;
    for (int n = 0; n < 3000000; n++) {
        Segment s;
        s.limit = edge();
        s.access = uint16_t((random() & 0x40FF) | (random() % 8 ? Segment::NORMAL : 0));
        s.update();
        const uint32_t off = random() % 2 ? edge() : s.limit + random() % 9 - 4, size = 1u << random() % 3;
        const bool code = s.access & Segment::CODE, down = !code && s.access & Segment::DOWN;
        const uint64_t last = uint64_t(off) + size - 1;
        const bool inside = s.access & Segment::NORMAL && (down ? off > s.limit && last <= (s.access & Segment::BIG ? 0xFFFFFFFFu : 0xFFFFu) : last <= s.limit);
        const bool read = inside && (!code || s.access & Segment::READABLE), write = inside && !code && s.access & Segment::WRITABLE;
        wrong += (s.readable.has(off, size) && !read) + (s.writable.has(off, size) && !write);
        quick += s.readable.has(off, size);
        if (s.limit >= 3 && s.limit < 0xFFF0) wrong += s.readable.has(off, size) != read || s.writable.has(off, size) != write;
    }
    EQUAL(wrong, 0);
    CHECK(quick > 500000);
}

// Random reads and writes at any address, also unaligned ones and ones that go on in the next page, compared with a plain
// array. Neighbouring pages lie far apart in physical memory, and there are more of them than the TLB has entries.
// `wide`: with the tables for large physical addresses, as a Pentium III has them, and global pages.
void memory(bool wide) {
    constexpr uint32_t kBase = 0x400000, kPages = 600, kFirst = 0x400;  // linear address, number, first physical page
    Machine m(8u << 20, wide ? Model::PentiumIII : Model::Pentium);
    std::mt19937 random(7);
    std::vector<uint32_t> place(kPages);
    for (uint32_t n = 0; n < kPages; n++) place[n] = kFirst + n;
    std::shuffle(place.begin(), place.end(), random);
    std::vector<uint8_t> want(kPages * 4096);
    auto entry = [&](uint32_t at, uint32_t v) { std::memcpy(&m.ram()[at], &v, 4); };
    if (wide) {  // two page tables, and a directory for them
        m.cr4 = CR4_PAE | CR4_PGE;
        entry(0x1000, 0x2001);
        entry(0x2000 + (kBase >> 21) * 8, 0x3007);
        entry(0x2008 + (kBase >> 21) * 8, 0x4007);
    } else entry(0x1000 + (kBase >> 22) * 4, 0x2007);  // one page table, everything present, writable, for all levels
    for (uint32_t n = 0; n < kPages; n++) {
        if (wide) entry(0x3000 + n * 8, place[n] << 12 | (n % 3 ? 7 : 0x107));
        else entry(0x2000 + n * 4, place[n] << 12 | 7);
        for (uint32_t k = 0; k < 4096; k++) m.ram()[(place[n] << 12) + k] = want[n * 4096 + k] = uint8_t(random());
    }
    m.cr3 = 0x1000;
    m.set_cr0(nullptr, CR0_PE | CR0_PG | CR0_AM);
    m.seg[DS].base = kBase;
    m.seg[DS].limit = ~0u;
    m.seg[DS].access |= Segment::BIG;
    m.seg[DS].update();
    auto check = [&](auto type, uint32_t at) {
        using T = decltype(type);
        if constexpr (sizeof(T) > 4) {
            T v, now;
            for (size_t k = 0; k < sizeof v; k += 4) { const uint32_t part = uint32_t(random()); std::memcpy(reinterpret_cast<char*>(&v) + k, &part, 4); }
            if (at + sizeof v > want.size()) return true;
            if (random() % 3 == 0) { m.write_wide<T>(nullptr, DS, at, v); std::memcpy(&want[at], &v, sizeof v); }
            now = m.read_wide<T>(nullptr, DS, at);
            return std::memcmp(&now, &want[at], sizeof now) == 0;
        } else {
        T v = T(random()), now;
        std::memcpy(&now, &want[at], sizeof now);
        if (random() % 3) return m.read<T>(nullptr, DS, at) == now;
        m.write<T>(nullptr, DS, at, v);
        std::memcpy(&want[at], &v, sizeof v);
        return m.read<T>(nullptr, DS, at) == v;
        }
    };
    int wrong = 0;
    for (int n = 0; n < 2000000; n++) {
        const uint32_t page = random() % 3 ? random() % 4 * 256 % kPages + random() % 2 : random() % (kPages - 1);  // often ones that share an entry
        const uint32_t at = page * 4096 + (random() % 2 ? 4080 + random() % 20 : random() % 4096);
        if (n % 1000 == 0) { m.cpl = n % 2000 ? 3 : 0; m.update_mode(); }
        if (n % 50000 == 0) m.flush_tlb();
        if (wide && n % 7000 == 0) m.set_cr3(nullptr, m.cr3);
        if (wide && n % 5 == 0) { wrong += !(n % 2 ? check(uint64_t(), at) : check(Xmm(), at)); continue; }
        wrong += !(n % 3 == 0 ? check(uint8_t(), at) : n % 3 == 1 ? check(uint16_t(), at) : check(uint32_t(), at));
    }
    EQUAL(wrong, 0);
    for (uint32_t n = 0; n < kPages; n++) wrong += std::memcmp(&m.ram()[place[n] << 12], &want[n * 4096], 4096) != 0;
    EQUAL(wrong, 0);
    // While a program has asked for alignment checks, nothing may be remembered: only the slow path does them.
    m.cpl = 3;
    m.update_mode();
    m.set_eflags(F_AC, F_AC);
    for (uint32_t n = 0; n < kPages; n++) { m.read<uint32_t>(nullptr, DS, n * 4096); m.write<uint32_t>(nullptr, DS, n * 4096, 0); }
    for (const Tlb* side : {m.tlb->read, m.tlb->write})
        for (uint32_t n = 0; n < TlbSet::kSize; n++) wrong += side[n].tag != Tlb::kEmpty;
    EQUAL(wrong, 0);
    m.set_eflags(0, F_AC);
    m.read<uint32_t>(nullptr, DS, 0);
    CHECK(m.tlb->read[kBase >> 12 & (TlbSet::kSize - 1)].has(kBase + 1, 4));
    CHECK(!m.tlb->read[kBase >> 12 & (TlbSet::kSize - 1)].has(kBase + 4093, 4));
}

void pentium3() {
    const auto machine = [] { return std::make_unique<Machine>(4u << 20, Model::PentiumIII); };
    const auto run_real = [](Machine& m, const std::vector<int>& code) {
        for (int v = 0; v < 20; v++) m.handler(v, 0x1000, 0x100);
        m.put(0x10100, {0xF4});
        std::copy(code.begin(), code.end(), m.ram().begin() + 0x10000);
        m.flush_code();
        m.last_vector = -1;
        m.halted = false;
        m.start(0x1000, 0);
        m.run(200);
        CHECK(m.halted);
        return m.last_vector;
    };
    {   // The name, and the instructions that it promises
        auto m = machine();
        EQUAL(run_real(*m, {0x66, 0xB8, 1, 0, 0, 0, 0x0F, 0xA2, 0xF4}), -1);  // mov eax,1 / cpuid
        EQUAL(m->r[EAX], 0x686);
        EQUAL(m->r[EBX], 2);
        EQUAL(m->r[EDX], 0x0381F9FD);
        EQUAL(run_real(*m, {0x66, 0xB8, 2, 0, 0, 0, 0x0F, 0xA2, 0xF4}), -1);
        EQUAL(m->r[EDX], 0x0C040882);
        // Instructions of later processors do not exist, and SSE only after the system has switched it on
        m->cr4 = CR4_OSFXSR;
        const std::pair<std::vector<int>, int> cases[] = {
            {{0x0F, 0x58, 0xC1, 0xF4}, -1}, {{0x66, 0x0F, 0x58, 0xC1, 0xF4}, EX_UD}, {{0xF2, 0x0F, 0x58, 0xC1, 0xF4}, EX_UD}, {{0xF3, 0x0F, 0x58, 0xC1, 0xF4}, -1},
            {{0xF3, 0x0F, 0x54, 0xC1, 0xF4}, EX_UD}, {{0x0F, 0x13, 0xC1, 0xF4}, EX_UD}, {{0x0F, 0xD4, 0xC1, 0xF4}, EX_UD}, {{0x0F, 0xF4, 0xC1, 0xF4}, EX_UD}, {{0x0F, 0xFB, 0xC1, 0xF4}, EX_UD},
            {{0x66, 0x0F, 0x6F, 0xC1, 0xF4}, EX_UD}, {{0xF3, 0x0F, 0x6F, 0xC1, 0xF4}, EX_UD}, {{0x0F, 0xC3, 0x07, 0xF4}, EX_UD}, {{0x0F, 0xE7, 0xC1, 0xF4}, EX_UD}, {{0x0F, 0xD7, 0x07, 0xF4}, EX_UD},
            {{0x0F, 0xAE, 0xE8, 0xF4}, EX_UD}, {{0x0F, 0xAE, 0xF0, 0xF4}, EX_UD}, {{0x0F, 0xAE, 0xF8, 0xF4}, -1}, {{0x0F, 0x71, 0xC8, 0x01, 0xF4}, EX_UD}, {{0x0F, 0x73, 0xE0, 0x01, 0xF4}, EX_UD},
            {{0x0F, 0x18, 0x07, 0xF4}, -1}, {{0x0F, 0x1F, 0x40, 0x00, 0xF4}, -1}, {{0x0F, 0x0B, 0xF4}, EX_UD}, {{0xF0, 0x0F, 0x58, 0xC1, 0xF4}, EX_UD}, {{0xDB, 0xF8, 0xF4}, EX_UD},
            {{0x0F, 0x38, 0xC1, 0xF4}, EX_UD}, {{0x0F, 0x26, 0xC0, 0xF4}, EX_UD}};
        for (const auto& [code, vector] : cases) EQUAL(run_real(*m, code), vector);
        m->cr4 = 0;
        EQUAL(run_real(*m, {0x0F, 0x58, 0xC1, 0xF4}), EX_UD);
        EQUAL(run_real(*m, {0x0F, 0xFC, 0xC1, 0xF4}), -1);  // MMX does not need it
        m->cr4 = CR4_OSFXSR;
        m->cr0 |= CR0_TS;
        EQUAL(run_real(*m, {0x0F, 0x58, 0xC1, 0xF4}), EX_NM);
        EQUAL(run_real(*m, {0x0F, 0xFC, 0xC1, 0xF4}), EX_NM);
        EQUAL(run_real(*m, {0x0F, 0xAE, 0x07, 0xF4}), EX_NM);  // fxsave
        m->cr0 = (m->cr0 & ~CR0_TS) | CR0_EM;
        EQUAL(run_real(*m, {0x0F, 0x58, 0xC1, 0xF4}), EX_UD);
        EQUAL(run_real(*m, {0x0F, 0xFC, 0xC1, 0xF4}), EX_UD);
        Machine old(2u << 20, Model::Pentium);
        EQUAL(run_real(old, {0x0F, 0xFC, 0xC1, 0xF4}), EX_UD);
        EQUAL(run_real(old, {0x0F, 0x44, 0xC1, 0xF4}), EX_UD);
        EQUAL(run_real(old, {0xDB, 0xE8, 0xF4}), EX_UD);
    }
    {   // Model-specific registers: kept, fixed, unknown
        auto m = machine();
        const auto access = [&](uint32_t n, bool write) {
            return run_real(*m, {0x66, 0xB9, int(n & 0xFF), int(n >> 8), 0, 0, 0x66, 0xB8, 0x06, 0, 0, 0, 0x66, 0x31, 0xD2, 0x0F, write ? 0x30 : 0x32, 0xF4});  // mov ecx,n / mov eax,6 / xor edx,edx
        };
        EQUAL(access(0x2FF, true), -1);
        EQUAL(access(0x2FF, false), -1);
        EQUAL(m->r[EAX], 6 & 0xCFF);
        EQUAL(access(0xFE, true), EX_GP);
        EQUAL(access(0xFE, false), -1);
        EQUAL(m->r[EAX], 0x508);
        EQUAL(access(0x12, false), EX_GP);  // of the Pentium
        EQUAL(access(0x277, false), -1);
        EQUAL(m->r[EDX], 0x00070406);
        EQUAL(run_real(*m, {0x66, 0xB8, 0x01, 0, 0, 0, 0x0F, 0x22, 0xE0, 0xF4}), EX_GP);  // CR4.VME does not exist
        EQUAL(run_real(*m, {0x66, 0xB8, 0x10, 0x06, 0, 0, 0x0F, 0x22, 0xE0, 0xF4}), -1);
        EQUAL(m->cr4, CR4_PSE | CR4_OSFXSR | CR4_OSXMMEXCPT);
        EQUAL(run_real(*m, {0x66, 0xB9, 1, 0, 0, 0, 0x0F, 0x33, 0xF4}), -1);  // rdpmc
        EQUAL(run_real(*m, {0x66, 0xB9, 2, 0, 0, 0, 0x0F, 0x33, 0xF4}), EX_GP);
        EQUAL(run_real(*m, {0x0F, 0x34, 0xF4}), EX_GP);                       // sysenter in real mode
    }
    for (const bool wide : {false, true}) {  // Global pages, for data and code, and 4 MB or 2 MB pages
        auto m = machine();
        const auto entry = [&](uint32_t at, uint32_t v) { std::memcpy(&m->ram()[at], &v, 4); };
        const uint32_t size = wide ? 8 : 4, first = 0x400000 >> 12 & (wide ? 511 : 1023);
        const auto map = [&](uint32_t n, uint32_t frame, bool global) { entry(0x3000 + (first + n) * size, frame << 12 | 7 | (global ? 0x100 : 0)); };
        if (wide) entry(0x1000, 0x2001);
        entry(0x2000, 0x87);                                     // the first 4 MB at their own place
        if (wide) entry(0x2008, 0x200087);
        entry(0x2000 + (wide ? 2 : 1) * size, 0x3007);
        for (uint32_t n = 0; n < 3; n++) { m->put(0x200000 + n * 0x1000, {0xB8, int(n), 0, 0, 0, 0xF4}); }  // mov eax,n / hlt
        map(0, 0x200, true);
        map(1, 0x200, false);
        m->cr3 = wide ? 0x1000 : 0x2000;
        m->cr4 = CR4_PSE | CR4_PGE | (wide ? CR4_PAE : 0);
        m->set_cr0(nullptr, CR0_PE | CR0_PG);
        for (Segment& s : m->seg) { s.base = 0; s.limit = ~0u; s.access |= Segment::BIG | Segment::PAGES; s.update(); }
        m->cs_limit = m->sp_mask = ~0u;
        m->big = true;
        m->update_mode();
        const auto code_at = [&](uint32_t la) { m->halted = false; m->eip = la; m->run(10); CHECK(m->halted); return m->r[EAX]; };
        const auto both = [&](uint32_t n) { const uint32_t la = 0x400000 + n * 0x1000, v = code_at(la); EQUAL(m->read<uint8_t>(nullptr, DS, la + 1), v); return v; };
        EQUAL(both(0), 0);
        EQUAL(both(1), 0);
        EQUAL(m->read<uint8_t>(nullptr, DS, 0x202001), 2);      // through the large page
        map(0, 0x201, true);
        map(1, 0x201, false);
        m->set_cr3(nullptr, m->cr3);
        EQUAL(both(0), 0);                                       // still the old one
        EQUAL(both(1), 1);
        m->flush_page(0x400000);
        EQUAL(both(0), 1);
        map(0, 0x202, true);
        m->set_cr3(nullptr, m->cr3);
        EQUAL(both(0), 1);
        m->set_cr4(nullptr, m->cr4 & ~CR4_PGE);                  // this forgets them
        EQUAL(both(0), 2);
        map(0, 0x200, true);
        m->set_cr3(nullptr, m->cr3);                             // and now the bit has no meaning
        EQUAL(both(0), 0);
        if (wide) {                                              // an address above 4 GB is a wrong entry
            entry(0x3004 + first * size, 1);
            m->set_cr3(nullptr, m->cr3);
            m->idtr.limit = 0;
            m->put(0x10000, {0xA0, 0, 0, 0x40, 0, 0xF4});        // mov al,[400000h]
            m->eip = 0x10000;
            m->halted = false;
            m->run(10);
            CHECK(m->shutdown);
            EQUAL(m->cr2, 0x400000);
        }
    }
    {   // SYSENTER and SYSEXIT
        auto m = machine();
        m->set_cr0(nullptr, CR0_PE);
        m->put(0x10000, {0x0F, 0x34, 0xF4});                     // sysenter
        m->put(0x10100, {0x89, 0xE0, 0xBA, 0, 0x02, 0x01, 0, 0xB9, 0x34, 0x12, 0, 0, 0x0F, 0x35});  // mov eax,esp / mov edx,10200h / mov ecx,1234h / sysexit
        m->put(0x10200, {0x43, 0xF4});                           // inc ebx / hlt: not allowed here
        for (const auto& [n, v] : {std::pair<uint32_t, uint32_t>{0x174, 0x23}, {0x175, 0x7000}, {0x176, 0x10100}}) CHECK(m->write_msr(n, v));
        for (Segment& s : m->seg) { s.base = 0; s.limit = ~0u; s.access |= Segment::BIG | Segment::PAGES; s.update(); }
        m->cs_limit = ~0u;
        m->big = true;
        m->set_cpl(3);
        m->set_eflags(F_IF, F_IF);
        m->eip = 0x10000;
        m->run(1);
        EQUAL(m->seg[CS].sel, 0x20);
        EQUAL(m->seg[SS].sel, 0x28);
        EQUAL(m->cpl, 0);
        EQUAL(m->eflags & F_IF, 0);
        m->run(4);
        EQUAL(m->r[EAX], 0x7000);
        EQUAL(m->cpl, 3);
        EQUAL(m->seg[CS].sel, 0x33);
        EQUAL(m->seg[SS].sel, 0x3B);
        EQUAL(m->r[ESP], 0x1234);
        m->run(1);
        EQUAL(m->r[EBX], 1);
        EQUAL(m->eip, 0x10201);
    }
}

// tests/pmode/*.asm print the results of protected-mode cases. The expected text comes from Bochs.
// The quick x87 instructions for compiled code against the exact ones, which tests/x87 compares with a real processor
// A breakpoint on the first instruction of its own handler calls the handler for ever. A real PC hangs then, but run() must come back,
// otherwise nobody can switch the PC off any more.
void endless_breakpoint() {
    Machine m;
    m.handler(1, 0x1000, 0);
    m.put(0x10000, {0xCF});  // iret
    m.start(0x1000, 0);
    m.set_dr(0, 0x10000);
    m.set_dr(7, 2);
    EQUAL(m.run(1000), 1000);
    CHECK(m.dr[6] & 1 && m.eip == 0);
}

void fast_fpu_instructions() {
    Machine a(1u << 20, Model::PentiumIII), b(1u << 20, Model::PentiumIII);
    std::mt19937_64 rng{1};
    const auto number = [&]() -> F80 {
        const auto pattern = [&](uint64_t v) -> uint64_t {  // long rows of zeros and ones are where rounding goes wrong
            switch (rng() % 8) {
                case 0: return v & ~0ull << rng() % 64;
                case 1: return v | ~(~0ull << rng() % 64);
                case 2: return (v & ~0ull << 11) | (rng() % 2 ? 0x400 : 0x3FF + rng() % 3);  // one half of the last place of a double
                case 3: return (v & ~0ull << 40) | (rng() % 2 ? 1ull << 39 : (1ull << 39) - 1 + rng() % 3);
                default: return v;
            }
        };
        const uint16_t sign = uint16_t(rng() % 2 << 15);
        if (rng() % 16 == 0) return {0, sign};
        if (rng() % 32 == 0) return {rng(), uint16_t(rng())};
        const int away = rng() % 4 ? int(rng() % 12) - 6 : rng() % 4 ? int(rng() % 140) - 70 : int(rng() % 2300) - 1150;
        return {pattern(rng()) | 1ull << 63, uint16_t(sign | (16383 + away))};
    };
    uint64_t done = 0, left = 0;
    for (uint32_t code = 0; code < 0x800; code++) {
        Insn i{};
        i.imm = code;
        i.seg = DS;
        i.base = i.index = RZERO * 4;
        i.disp = 0x1000;
        i.amask = ~0u;
        i.off = 3;
        const FastFpu fast = fast_fpu(i);
        if (!fast.fn) continue;
        const bool memory = (code & 0xC0) != 0xC0;
        if (memory && code & 0xC7) continue;  // only one kind of address
        uint64_t here = 0;
        for (int n = 0; n < (memory ? 20000 : 3000); n++) {
            a.fpu.init();
            a.fpu.top = rng() & 7;
            a.fpu.used = uint8_t(rng() % 4 ? rng() | rng() | rng() : rng());
            if (rng() % 2) a.fpu.used &= uint8_t(~(1 << ((a.fpu.top - 1) & 7)));
            for (F80& v : a.fpu.reg) v = number();
            if (rng() % 16 == 0) a.fpu.reg[rng() & 7] = a.fpu.reg[a.fpu.top];
            a.fpu.control = uint16_t(0x40 | (rng() % 4 ? 0x3F : rng() & 0x3F) | (rng() % 3 ? 2 : rng() & 3) << 8 | (rng() % 2 ? 0 : rng() & 3) << 10);
            a.fpu.status = uint16_t(rng() & 0x4700) | uint16_t(rng() % 4 ? 0 : rng() & 0x7F);
            a.fpu.update_error();
            a.cr0 = CR0_ET | CR0_NE | (rng() % 64 ? 0 : 1u << (1 + rng() % 3));
            a.eip = uint32_t(rng());
            a.f.set(uint32_t(rng()) & 0x8D5);
            uint64_t v = rng();
            const F80 near = number();
            const uint64_t sign = near.se >> 15, exp = near.exponent() - 16383u;
            if (fast.size == 2 && !(code & 0x200) && rng() % 8) v = sign << 31 | ((exp + 127) & 0xFF) << 23 | (near.m << 1 >> 41);
            else if (fast.size == 3 && (code & 0x700) < 0x600 && rng() % 8) v = sign << 63 | ((exp + 1023) & 0x7FF) << 52 | near.m << 1 >> 12;
            else if (fast.size && rng() % 4 == 0) v = uint64_t(int64_t(v) >> rng() % 64);
            if (fast.size && rng() % 16 == 0) v = rng() % 2 ? 0 : 1ull << ((8 << fast.size) - 1);
            std::memcpy(&a.ram()[0x1000], &v, 8);
            std::memcpy(&b.ram()[0x1000], &v, 8);
            b.fpu = a.fpu;
            b.cr0 = a.cr0;
            b.eip = a.eip;
            b.f = a.f;
            const Fpu before = a.fpu;
            const auto same = [](const Fpu& x, const Fpu& y) {
                bool ok = x.control == y.control && x.status == y.status && x.top == y.top && x.used == y.used && x.code_sel == y.code_sel && x.data_sel == y.data_sel && x.opcode == y.opcode && x.code_at == y.code_at && x.data_at == y.data_at;
                for (int k = 0; k < 8; k++) ok = ok && x.reg[k].m == y.reg[k].m && x.reg[k].se == y.reg[k].se;
                return ok;
            };
            bool ok;
            if (fast.fn(a, fast.info, &a.ram()[0x1000], 0x1000 + a.seg[DS].base, a.eip + i.off)) {
                left++;
                ok = same(a.fpu, before) && !std::memcmp(&a.ram()[0x1000], &v, 8) && a.get_eflags() == b.get_eflags();
            } else {
                here++;
                if (b.cr0 & (CR0_EM | CR0_TS)) ok = false;
                else {
                    b.fpu_execute(&i);
                    ok = same(a.fpu, b.fpu) && !std::memcmp(&a.ram()[0x1000], &b.ram()[0x1000], 8) && a.get_eflags() == b.get_eflags();
                }
            }
            if (!ok) {
                failures++;
                std::printf("FAIL quick x87 instruction %03x, test %d, control %x\n", code, n, before.control);
                break;
            }
        }
        done += here;
        if (!here) { failures++; std::printf("FAIL quick x87 instruction %03x never does anything\n", code); }
    }
    std::printf("quick x87 instructions: %llu done, %llu left to the others\n", (unsigned long long)done, (unsigned long long)left);
}

bool show_output = false;
void protected_mode(const std::string& program, const std::string& expected) {
    std::ifstream p(program, std::ios::binary), e(expected);
    const std::string code((std::istreambuf_iterator<char>(p)), {}), want((std::istreambuf_iterator<char>(e)), {});
    CHECK(code.size() > 1000 && (show_output || want.size() > 1000));
    for (bool single : {false, true}) {  // in blocks, and one freshly decoded instruction at a time
        Machine m(2u << 20, Model::Pentium);
        std::string got;
        bool end = false;
        m.on_write = [&](uint16_t port, uint32_t v) {
            if (port != 0xE9) return;
            got += char(v);
            if (v == '#') { end = true; m.stop(); }
        };
        std::copy(code.begin(), code.end(), m.ram().begin() + 0x10100);
        m.start(0x1000, 0x100, 0xFFFE);
        for (int n = 0; n < 1000000 && !end && !m.shutdown; n++) {
            if (!single) { m.run(1000); continue; }
            m.flush_code();
            m.step();
        }
        if (show_output) { std::fputs(got.c_str(), stdout); return; }
        CHECK(end);
        std::istringstream a(got), b(want);
        for (std::string x, y; std::getline(b, y);) {
            if (y[0] == '#') break;
            if (!std::getline(a, x)) x.clear();
            if (x != y) { failures++; std::printf("FAIL protected mode%s\n  got  %s\n  want %s\n", single ? ", single steps" : "", x.c_str(), y.c_str()); }
        }
    }
}

// Runs the same random program twice, in blocks and one freshly decoded instruction at a time.
// The results must agree, including code that overwrites itself, faults, tracing and interrupts.
struct Snapshot {
    uint32_t v[8 + 8];
    explicit Snapshot(const Machine& m) {
        std::memcpy(v, m.r, 32);
        for (int s = 0; s < SEG_COUNT; s++) v[8 + s] = m.seg[s].sel;
        v[14] = m.eip;
        v[15] = m.get_eflags();
    }
    bool operator==(const Snapshot& o) const { return std::memcmp(v, o.v, sizeof v) == 0; }
};

bool verbose = false;
std::string describe(Machine& m) {
    char text[200];
    const uint32_t at = m.seg[CS].base + m.eip;
    int n = std::snprintf(text, sizeof text, "%04x:%04x sp=%04x fl=%05x ev=%d inh=%d cx=%x di=%x si=%x:", m.seg[CS].sel, m.eip, m.r[ESP], m.get_eflags(), m.event, m.inhibit, m.r[ECX], m.r[EDI], m.r[ESI]);
    for (uint32_t k = 0; k < 10; k++) n += std::snprintf(text + n, sizeof text - size_t(n), " %02x", m.ram()[(at + k) % m.ram().size()]);
    return text;
}

std::vector<uint8_t> random_program(std::mt19937& rng, size_t size) {
    // First bytes of common instructions. Everything else appears too, just less often.
    static const uint8_t kCommon[] = {0x00, 0x01, 0x02, 0x03, 0x29, 0x31, 0x39, 0x3B, 0x40, 0x43, 0x4A, 0x4F, 0x50, 0x53, 0x59, 0x5F, 0x72, 0x74, 0x75, 0x7C,
                                      0x80, 0x81, 0x83, 0x85, 0x87, 0x88, 0x89, 0x8A, 0x8B, 0x8D, 0xA4, 0xA5, 0xAA, 0xAB, 0xAC, 0xB0, 0xB8, 0xBB, 0xBE, 0xBF,
                                      0xC1, 0xC6, 0xC7, 0xD1, 0xE2, 0xEB, 0xF3, 0xF7, 0xFE, 0xFF, 0x66, 0x67, 0x0F};
    std::vector<uint8_t> p(size);
    for (size_t k = 0; k < size; k++) {
        const uint32_t x = rng();
        p[k] = x & 1 ? kCommon[(x >> 8) % sizeof kCommon] : uint8_t(x >> 16);
    }
    return p;
}

void guest_program() {
    for (const bool flat32 : {false, true}) {
        for (const bool jit : {false, true}) {
            const auto r = bench::run_core_rounds(7, {flat32, jit});
            if (jit && !r.instructions) continue;  // not for this processor
            CHECK(r.ok);
            EQUAL(r.instructions, bench::run_rounds(bench::Mode::DecodedCache, 7).instructions);
        }
    }
}

void random_programs(int seeds, int first, Model model) {
    // Small memory, because it is compared often. Addresses above it read as FFh, so that path is used as well.
    constexpr uint32_t kRam = 0x30000;
    Machine a(kRam, model), b(kRam, model);
    b.use_jit(0);
    uint64_t total = 0, exceptions = 0, interrupts = 0;
    for (int seed = first; seed < first + seeds; seed++) {
        std::mt19937 rng{uint32_t(seed)};
        std::vector<uint8_t> image = random_program(rng, kRam);
        for (int v = 0; v < 256; v++) {  // handlers anywhere near the program
            const uint32_t at = rng();
            const uint8_t e[4] = {uint8_t(at), uint8_t(at >> 8 & 0x3F), 0x00, 0x10};
            std::memcpy(&image[size_t(v) * 4], e, 4);
        }
        for (Machine* m : {&a, &b}) {
            m->reset();
            m->irq_line = false;
            m->cr4 = model == Model::PentiumIII ? CR4_OSFXSR | CR4_OSXMMEXCPT : 0;
            std::memcpy(m->ram().data(), image.data(), image.size());
        }
        uint32_t regs[8];
        for (auto& x : regs) x = rng() & (rng() & 1 ? 0xFFFF : 0x3FFF);
        for (Machine* m : {&a, &b}) {
            m->start(0x1000, 0x1000);
            for (int k = 0; k < 8; k++) if (k != ESP) m->r[k] = regs[k];
        }
        uint64_t done_a = 0, done_b = 0;
        std::vector<std::string> trace;
        for (int chunk = 0; chunk < 60 && !a.shutdown; chunk++) {
            if (a.halted) a.halted = b.halted = false;
            if (rng() % 8 == 0) { a.vector = b.vector = int(rng() & 0xFF); a.set_irq(true); b.set_irq(true); }
            const int before = a.acks;
            a.last_vector = -1;
            const uint32_t length = 1 + rng() % 150;
            if (verbose) trace.push_back("blocks " + std::to_string(done_a) + " " + describe(a));
            done_a += a.run(length);
            exceptions += a.last_vector >= 0;
            interrupts += uint64_t(a.acks - before);
            // An interrupt without room for its frame shuts the CPU down before it counts an instruction.
            while ((done_b < done_a || a.shutdown) && !b.halted) {
                if (verbose) trace.push_back("single " + std::to_string(done_b) + " " + describe(b));
                b.flush_code();
                done_b += b.step();
            }
            if (done_a != done_b || !(Snapshot(a) == Snapshot(b)) || a.halted != b.halted || a.shutdown != b.shutdown || a.ram() != b.ram() || std::memcmp(a.xmm, b.xmm, sizeof a.xmm) != 0 || a.mxcsr != b.mxcsr ||
                std::memcmp(a.fpu.reg, b.fpu.reg, sizeof a.fpu.reg) != 0) {
                failures++;
                std::printf("FAIL random program %d, after %llu / %llu instructions\n", seed, (unsigned long long)done_a, (unsigned long long)done_b);
                const Snapshot x(a), y(b);
                for (int k = 0; k < 16; k++) if (x.v[k] != y.v[k]) std::printf("  state %d: %x / %x\n", k, x.v[k], y.v[k]);
                for (size_t k = trace.size() > 24 ? trace.size() - 24 : 0; k < trace.size(); k++) std::printf("  %s\n", trace[k].c_str());
                for (size_t k = 0; k < a.ram().size(); k++) if (a.ram()[k] != b.ram()[k]) { std::printf("  first difference in memory: %zx\n", k); break; }
                break;
            }
        }
        total += done_a;
        if (failures > 5) return;
    }
    std::printf("random programs: %d, %llu instructions, %llu chunks ended in or after an exception, %llu interrupts\n", seeds,
                (unsigned long long)total, (unsigned long long)exceptions, (unsigned long long)interrupts);
}

}  // namespace

int main(int argc, char** argv) {
    // test_cpu PMODE.COM EXPECTED.TXT LEVELS.COM EXPECTED2.TXT [PROGRAMS [FIRST]]: with FIRST, shows the last instructions
    // before a difference. test_cpu PROGRAM.COM: shows what one of the protected-mode programs prints
    if (argc == 2) { show_output = true; protected_mode(argv[1], ""); return 0; }
    if (argc < 5) { std::puts("usage: test_cpu PMODE.COM EXPECTED.TXT LEVELS.COM EXPECTED2.TXT [PROGRAMS [FIRST]] | PROGRAM.COM"); return 2; }
    verbose = argc > 6;
    directed();
    models();
    segments();
    memory(false);
    memory(true);
    pentium3();
    endless_breakpoint();
    fast_fpu_instructions();
    protected_mode(argv[1], argv[2]);
    protected_mode(argv[3], argv[4]);
    guest_program();
    const int programs = argc > 5 ? std::atoi(argv[5]) : 1500, first = verbose ? std::atoi(argv[6]) : 1;
    random_programs(programs, first, Model::I386);
    random_programs(programs, first, Model::PentiumIII);
    std::printf(failures ? "%d checks failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
