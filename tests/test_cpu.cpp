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
void memory() {
    constexpr uint32_t kBase = 0x400000, kPages = 600, kFirst = 0x400;  // linear address, number, first physical page
    Machine m(8u << 20, Model::Pentium);
    std::mt19937 random(7);
    std::vector<uint32_t> place(kPages);
    for (uint32_t n = 0; n < kPages; n++) place[n] = kFirst + n;
    std::shuffle(place.begin(), place.end(), random);
    std::vector<uint8_t> want(kPages * 4096);
    auto entry = [&](uint32_t at, uint32_t v) { std::memcpy(&m.ram()[at], &v, 4); };
    entry(0x1000 + (kBase >> 22) * 4, 0x2007);  // one page table, everything present, writable, for all levels
    for (uint32_t n = 0; n < kPages; n++) {
        entry(0x2000 + n * 4, place[n] << 12 | 7);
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
        T v = T(random()), now;
        std::memcpy(&now, &want[at], sizeof now);
        if (random() % 3) return m.read<T>(nullptr, DS, at) == now;
        m.write<T>(nullptr, DS, at, v);
        std::memcpy(&want[at], &v, sizeof v);
        return m.read<T>(nullptr, DS, at) == v;
    };
    int wrong = 0;
    for (int n = 0; n < 2000000; n++) {
        const uint32_t page = random() % 3 ? random() % 4 * 256 % kPages + random() % 2 : random() % (kPages - 1);  // often ones that share an entry
        const uint32_t at = page * 4096 + (random() % 2 ? 4092 + random() % 8 : random() % 4096);
        if (n % 1000 == 0) { m.cpl = n % 2000 ? 3 : 0; m.update_mode(); }
        if (n % 50000 == 0) m.flush_tlb();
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

// tests/pmode/*.asm print the results of protected-mode cases. The expected text comes from Bochs.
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

void random_programs(int seeds, int first) {
    // Small memory, because it is compared often. Addresses above it read as FFh, so that path is used as well.
    constexpr uint32_t kRam = 0x30000;
    Machine a(kRam), b(kRam);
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
            if (done_a != done_b || !(Snapshot(a) == Snapshot(b)) || a.halted != b.halted || a.shutdown != b.shutdown || a.ram() != b.ram()) {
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
    memory();
    protected_mode(argv[1], argv[2]);
    protected_mode(argv[3], argv[4]);
    guest_program();
    random_programs(argc > 5 ? std::atoi(argv[5]) : 1500, verbose ? std::atoi(argv[6]) : 1);
    std::printf(failures ? "%d checks failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
