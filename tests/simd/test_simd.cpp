// What a Pentium III has in addition (MMX, SSE, FCMOV, FCOMI, CMOV) with random and with special operands, on the emulator and on
// the real processor of this PC. The machine code is the same for both: load everything with FXRSTOR, the flags and EAX / the
// instruction, with its memory operand at [esi] / store everything. Exceptions are part of the test: unmasked ones, and operands that
// are not aligned. The first results also go into a checksum, so that builds for other processors (ARM64) are checked against the PC.
// test_simd [COUNT]: number of tests per instruction
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>
#if defined(__x86_64__)
#include <csignal>
#include <sys/mman.h>
#include <ucontext.h>
#include <xmmintrin.h>
#endif

#include "cpu/cpu.h"
#include "cpu/ops.h"

using namespace emu;

namespace {

constexpr int kFirst = 500;  // tests of each instruction that are part of the checksum
constexpr uint64_t kChecksum = 0x50565542B348202C;

struct alignas(16) Image {  // what FXSAVE writes, with two values of ours in the part that it leaves alone
    uint16_t control, status;
    uint8_t used, unused;
    uint8_t pointers[18];
    uint32_t mxcsr, mxcsr_mask;
    struct { uint64_t m; uint16_t se, rest[3]; } st[8];
    uint32_t xmm[8][4];
    uint8_t others[176];
    uint64_t eax, flags, end[4];
};
static_assert(sizeof(Image) == 512 && offsetof(Image, xmm) == 160 && offsetof(Image, eax) == 464);
struct alignas(16) Memory { uint8_t b[32]; };
struct Area { Image in, out; Memory mem; uint8_t code[256]; };  // the same for both

struct Instruction { std::string name; std::vector<uint8_t> bytes; enum Kind { INTEGER, FLOAT, X87 } kind; bool memory, at_edi = false; };
std::vector<uint8_t> code_for(const Instruction& insn, size_t& start, size_t& tail) {
    std::vector<uint8_t> c = {0x0F, 0xAE, 0x0F,                          // fxrstor [edi]
                              0xFF, 0xB7, 0xD8, 0x01, 0, 0, 0x9D,        // push [edi+472] / popf
                              0x8B, 0x87, 0xD0, 0x01, 0, 0};             // mov eax,[edi+464]
    if (insn.at_edi) c.insert(c.end(), {0x87, 0xF7});                    // xchg edi,esi
    start = c.size();
    c.insert(c.end(), insn.bytes.begin(), insn.bytes.end());
    tail = c.size();
    if (insn.at_edi) c.insert(c.end(), {0x87, 0xF7});
    c.insert(c.end(), {0x89, 0x82, 0xD0, 0x01, 0, 0,                     // mov [edx+464],eax
                       0x9C, 0x8F, 0x82, 0xD8, 0x01, 0, 0,               // pushf / pop [edx+472]
                       0x0F, 0xAE, 0x02});                               // fxsave [edx]
    return c;
}

struct Emulated : Bus, Cpu {
    enum : uint32_t { AREA = 0x8000, IDT = 0x2000, GDT = 0x3000, FAULT = 0x4000, ERROR = 0x4100, STACK = 0x7000 };
    Emulated() : Bus(1u << 20), Cpu(static_cast<Bus&>(*this), Model::PentiumIII) {
        cr0 = CR0_PE | CR0_ET | CR0_NE;
        cr4 = CR4_OSFXSR | CR4_OSXMMEXCPT;
        for (Segment& s : seg) { s.limit = ~0u; s.access |= Segment::BIG | Segment::PAGES; s.update(); s.base = 0; s.sel = 16; }
        cs_limit = ~0u;
        sp_mask = ~0u;
        big = true;
        seg[CS].sel = 8;
        const uint32_t gdt[6] = {0, 0, 0xFFFF, 0xCF9B00, 0xFFFF, 0xCF9300};
        std::memcpy(ram().data() + GDT, gdt, sizeof gdt);
        gdtr = {GDT, sizeof gdt - 1};
        idtr = {IDT, 0xFF};
        for (uint32_t v = 0; v < 32; v++) {
            const uint32_t gate[2] = {8 << 16 | (v == EX_GP ? ERROR : FAULT), 0x8E00};
            std::memcpy(ram().data() + IDT + v * 8, gate, 8);
        }
        update_mode();
    }
    uint8_t* at(uint32_t a) { return ram().data() + a; }
    void prepare(const std::vector<uint8_t>& c, size_t tail) {
        std::memcpy(at(AREA + offsetof(Area, code)), c.data(), c.size());
        at(AREA + offsetof(Area, code))[c.size()] = 0xF4;
        for (uint32_t from : {FAULT, ERROR}) {
            const uint8_t back[5] = {0x8D, 0x64, 0x24, uint8_t(from == ERROR ? 16 : 12), 0xE9};  // lea esp,[esp+12] / jmp
            const uint32_t distance = uint32_t(AREA + offsetof(Area, code) + tail) - (from + 9);
            std::memcpy(at(from), back, 5);
            std::memcpy(at(from + 5), &distance, 4);
        }
        flush_code();
    }
    int go(const Image& in, Memory& m, uint32_t shift, Image& out) {
        auto& a = *reinterpret_cast<Area*>(at(AREA));
        std::memcpy(static_cast<void*>(&a.in), &in, sizeof in);
        std::memcpy(static_cast<void*>(&a.mem), &m, sizeof m);
        r[EDI] = AREA; r[EDX] = AREA + offsetof(Area, out); r[ESI] = AREA + uint32_t(offsetof(Area, mem)) + shift; r[ESP] = STACK;
        eip = AREA + offsetof(Area, code);
        halted = false;
        last_vector = -1;
        run(50);
        std::memcpy(static_cast<void*>(&out), &a.out, sizeof out);
        std::memcpy(static_cast<void*>(&m), &a.mem, sizeof m);
        return halted && r[ESP] == STACK ? last_vector : 99;
    }
};

#if defined(__x86_64__)
thread_local struct { uintptr_t insn, tail; int vector; } t_native;
void on_signal(int, siginfo_t*, void* context) {
    greg_t* g = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    if (uintptr_t(g[REG_RIP]) != t_native.insn) { std::puts("FAIL unexpected signal"); std::_Exit(1); }
    t_native.vector = int(g[REG_TRAPNO]);
    g[REG_RIP] = greg_t(t_native.tail);
}
struct Native {
    Area* a;
    Native() {
        void* p = mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
        if (p == MAP_FAILED) { std::puts("no memory for native code"); std::exit(2); }
        a = static_cast<Area*>(p);
    }
    void prepare(const std::vector<uint8_t>& c, size_t start, size_t tail) {
        std::memcpy(a->code, c.data(), c.size());
        a->code[c.size()] = 0xC3;
        t_native.insn = reinterpret_cast<uintptr_t>(a->code + start);
        t_native.tail = reinterpret_cast<uintptr_t>(a->code + tail);
    }
    int go(const Image& in, Memory& m, uint32_t shift, Image& out) {
        a->in = in;
        a->mem = m;
        t_native.vector = -1;
        reinterpret_cast<void (*)(const Image*, void*, Image*)>(a->code)(&a->in, a->mem.b + shift, &a->out);
        __asm__ volatile("fninit");
        _mm_setcsr(0x1F80);
        out = a->out;
        m = a->mem;
        return t_native.vector;
    }
};
#endif

thread_local std::mt19937_64 rng;
uint64_t any() { return rng(); }
uint32_t below(uint32_t n) { return uint32_t(rng() % n); }

uint32_t number() {
    static constexpr uint32_t kSpecial[] = {0, 1, 0x7FFFFF, 0x400000, 0x800000, 0x800001, 0x7F7FFFFF, 0x7F800000, 0x7FC00000, 0x7FFFFFFF, 0x7FC00123, 0x7F800001, 0x7FBFFFFF,
                                            0x3F800000, 0x3F800001, 0x3F7FFFFF, 0x3F000000, 0x3FC00000, 0x40000000, 0x4F000000, 0x4EFFFFFF, 0x4F000001, 0x40200000, 0x34000000, 0x33800000};
    const uint32_t sign = uint32_t(any()) & 0x80000000;
    switch (below(8)) {
        case 0: case 1: return sign | kSpecial[below(sizeof kSpecial / sizeof *kSpecial)];
        case 2: return uint32_t(any());
        case 3: return sign | below(6) << 23 | (uint32_t(any()) & 0x7FFFFF);             // near the smallest
        case 4: return sign | (250 + below(5)) << 23 | (uint32_t(any()) & 0x7FFFFF);     // near the largest
        case 5: return sign | (127 + below(33)) << 23 | (uint32_t(any()) & 0x7FFFFF & ~0u << below(24));
        default: return sign | (110 + below(36)) << 23 | (uint32_t(any()) & 0x7FFFFF);
    }
}
F80 wide_number() {
    static constexpr F80 kSpecial[] = {{0, 0}, {0, 0x8000}, {1ull << 63, 0x3FFF}, {1ull << 63, 0x7FFF}, {1ull << 63, 0xFFFF}, {3ull << 62, 0x7FFF}, {0xC000000000000001, 0xFFFF},
                                       {0x8000000000000001, 0x7FFF}, {1, 0}, {1ull << 63, 0}, {0, 0x4000}, {0, 0x7FFF}};
    if (below(3) == 0) return kSpecial[below(sizeof kSpecial / sizeof *kSpecial)];
    return {any() | 1ull << 63, uint16_t((0x3FF0 + below(32)) | (any() & 1) << 15)};
}

std::string show(const Image& m, const Memory& mem) {
    char t[900];
    int n = std::snprintf(t, sizeof t, "mxcsr %04x cw %04x sw %04x used %02x eax %08x flags %03x\n      ", m.mxcsr, m.control, m.status, m.used, unsigned(m.eax), unsigned(m.flags & 0x8D5));
    for (int k = 0; k < 4; k++) n += std::snprintf(t + n, sizeof t - size_t(n), " st%d %04x:%016llx", k, m.st[k].se, (unsigned long long)m.st[k].m);
    n += std::snprintf(t + n, sizeof t - size_t(n), "\n      ");
    for (int k = 1; k < 4; k++) n += std::snprintf(t + n, sizeof t - size_t(n), " xmm%d %08x %08x %08x %08x", k, m.xmm[k][0], m.xmm[k][1], m.xmm[k][2], m.xmm[k][3]);
    n += std::snprintf(t + n, sizeof t - size_t(n), "\n       mem ");
    for (int k = 0; k < 32; k++) n += std::snprintf(t + n, sizeof t - size_t(n), "%02x", mem.b[k]);
    return t;
}
struct Result { uint64_t checksum = 0xCBF29CE484222325; int failures = 0, exceptions = 0; std::string text; };
void hash(uint64_t& sum, const void* p, size_t n) { for (size_t k = 0; k < n; k++) sum = (sum ^ static_cast<const uint8_t*>(p)[k]) * 0x100000001B3; }

Result test(const Instruction& insn, int count, Emulated& emulated, [[maybe_unused]] void* native) {
    Result result;
    size_t start, tail;
    const std::vector<uint8_t> code = code_for(insn, start, tail);
    emulated.prepare(code, tail);
#if defined(__x86_64__)
    static_cast<Native*>(native)->prepare(code, start, tail);
#endif
    uint64_t seed = 0;
    hash(seed, insn.bytes.data(), insn.bytes.size());
    rng.seed(seed);
    for (int t = 0; t < count; t++) {
        Image in{};
        in.control = uint16_t(0x40 | (below(3) ? 0x3F : below(64)) | below(4) << 10 | (below(2) ? 3 : below(4)) << 8);
        in.status = uint16_t((any() & 0x7F00) | (below(4) == 0 ? any() & 0x7F & (in.control | 0x40u) : 0));
        in.used = uint8_t(below(3) ? 0xFF : any());
        in.mxcsr = below(2) ? 0x1F80 : (uint32_t(any()) & 0xE03F) | (below(3) ? 0x1F80 : uint32_t(any()) & 0x1F80);
        for (auto& r : in.st) {
            const F80 a = insn.kind == Instruction::X87 ? wide_number() : F80{below(4) ? any() : below(70), uint16_t(any())};
            r.m = a.m;
            r.se = a.se;
        }
        for (auto& x : in.xmm) for (uint32_t& v : x) v = insn.kind == Instruction::FLOAT || below(2) ? number() : uint32_t(any());
        if (below(4) == 0) for (int n = 0; n < 4; n++) in.xmm[1][n] = in.xmm[2][n] ^ (below(2) ? below(3) : below(2) << 31);  // nearly equal operands
        in.eax = uint32_t(below(3) ? any() : below(3) ? (1u << below(32)) - 1 + below(3) : number());
        in.flags = (any() & 0x8D5) | 0x202;
        Memory mem;
        for (size_t n = 0; n < sizeof mem; n += 4) {
            const uint32_t v = insn.kind == Instruction::FLOAT || below(2) ? number() : uint32_t(any());
            std::memcpy(mem.b + n, &v, 4);
        }
        if (insn.kind == Instruction::INTEGER && below(4) == 0) { const uint64_t v = below(70); std::memcpy(mem.b, &v, 8); }
        uint32_t shift = insn.memory && below(8) == 0 ? below(16) : 0;
        if (insn.bytes.size() > 2 && insn.bytes[1] == 0xAE && insn.bytes[2] == 0x16) {  // LDMXCSR: a bit that the Pentium III does not have
            uint32_t v = uint32_t(any()) & 0xFFBF;
            if (below(8) == 0) v |= 1u << (16 + below(16));
            for (int n = 0; n < 8; n++) std::memcpy(mem.b + n * 4, &v, 4);
            shift &= 12;
        }
        Memory mine = mem, theirs = mem;
        Image got{}, want{};
        const auto finish = [](Image& m) {  // where the last x87 instruction was is not compared, the addresses differ
            m.unused = 0;
            std::memset(m.pointers, 0, sizeof m.pointers);
            std::memset(m.others, 0, sizeof m.others);
            std::memset(m.end, 0, sizeof m.end);
            m.mxcsr_mask = 0;
            m.flags &= 0x8D5;
        };
        const int vector = emulated.go(in, mine, shift, got);
        finish(got);
        result.exceptions += vector >= 0;
        if (t < kFirst) {
            hash(result.checksum, &got, sizeof got);
            hash(result.checksum, &mine, sizeof mine);
            hash(result.checksum, &vector, sizeof vector);
        }
        bool good = vector != 99;
        int expected = vector;
#if defined(__x86_64__)
        expected = static_cast<Native*>(native)->go(in, theirs, shift, want);
        finish(want);
        good = vector == expected && std::memcmp(&got, &want, sizeof got) == 0 && std::memcmp(&mine, &theirs, sizeof mine) == 0;
#endif
        if (!good && ++result.failures <= 2)
            result.text += "FAIL " + insn.name + ", exception " + std::to_string(vector) + ", expected " + std::to_string(expected) + "\n  in   " + show(in, mem) + "\n  got  " +
                           show(got, mine) + "\n  want " + show(want, theirs) + "\n";
    }
    if (result.failures > 2) result.text += "  ... " + std::to_string(result.failures) + " differences in " + insn.name + "\n";
    return result;
}

std::vector<Instruction> instructions() {
    std::vector<Instruction> list;
    using Kind = Instruction::Kind;
    // reg, rm: of the register form. A register that is EAX must be number 0
    const auto add = [&](Kind kind, std::vector<uint8_t> opcode, int reg, int rm, std::vector<int> numbers, bool registers = true, bool memory = true) {
        for (int mem = 0; mem < 2; mem++) {
            if (!(mem ? memory : registers)) continue;
            for (int imm : numbers) {
                Instruction insn;
                insn.bytes = opcode;
                insn.bytes.push_back(uint8_t(mem ? reg << 3 | 6 : 0xC0 | reg << 3 | rm));
                if (imm >= 0) insn.bytes.push_back(uint8_t(imm));
                for (uint8_t b : insn.bytes) { char t[8]; std::snprintf(t, sizeof t, "%02X ", b); insn.name += t; }
                insn.kind = kind;
                insn.memory = mem;
                list.push_back(insn);
            }
        }
    };
    const auto F = Kind::FLOAT, I = Kind::INTEGER;
    const std::vector<int> none = {-1}, orders = {0x00, 0x1B, 0xE4, 0xB1, 0x4E, 0xFF, 0x39}, compares = {0, 1, 2, 3, 4, 5, 6, 7}, counts = {0, 1, 7, 8, 15, 16, 31, 32, 63, 64, 255};
    for (int op : {0x51, 0x52, 0x53, 0x58, 0x59, 0x5C, 0x5D, 0x5E, 0x5F}) {
        add(F, {0x0F, uint8_t(op)}, 1, 2, none);
        add(F, {0xF3, 0x0F, uint8_t(op)}, 1, 2, none);
        add(F, {0x0F, uint8_t(op)}, 3, 3, none, true, false);
    }
    add(F, {0x0F, 0xC2}, 1, 2, compares);
    add(F, {0xF3, 0x0F, 0xC2}, 1, 2, compares);
    for (int op : {0x2E, 0x2F}) add(F, {0x0F, uint8_t(op)}, 1, 2, none);
    for (int op : {0x10, 0x11, 0x14, 0x15, 0x28, 0x29, 0x54, 0x55, 0x56, 0x57}) add(F, {0x0F, uint8_t(op)}, 1, 2, none);
    for (int op : {0x10, 0x11}) add(F, {0xF3, 0x0F, uint8_t(op)}, 1, 2, none);
    for (int op : {0x12, 0x16}) add(F, {0x0F, uint8_t(op)}, 1, 2, none);
    for (int op : {0x13, 0x17, 0x2B}) add(F, {0x0F, uint8_t(op)}, 1, 2, none, false);
    add(F, {0x0F, 0x50}, 0, 2, none, true, false);
    add(F, {0x0F, 0xC6}, 1, 2, orders);
    add(I, {0x0F, 0x2A}, 1, 2, none);
    add(I, {0xF3, 0x0F, 0x2A}, 1, 0, none);
    for (int op : {0x2C, 0x2D}) { add(F, {0x0F, uint8_t(op)}, 1, 2, none); add(F, {0xF3, 0x0F, uint8_t(op)}, 0, 2, none); }
    add(I, {0x0F, 0xAE}, 2, 0, none, false);
    add(I, {0x0F, 0xAE}, 3, 0, none, false);
    add(I, {0x0F, 0xAE}, 7, 0, none, true, false);

    for (int op = 0x60; op < 0x100; op++) {
        if (!ops::mmx(op, 0)) continue;
        add(I, {0x0F, uint8_t(op)}, 1, 2, none);
        add(I, {0x0F, uint8_t(op)}, 3, 3, none, true, false);
    }
    add(I, {0x0F, 0x70}, 1, 2, orders);
    for (int op : {0x71, 0x72, 0x73}) for (int which : {2, 4, 6}) if (op != 0x73 || which != 4) add(I, {0x0F, uint8_t(op)}, which, 2, counts, true, false);
    for (int op : {0x6E, 0x7E}) add(I, {0x0F, uint8_t(op)}, 1, 0, none);
    add(I, {0x0F, 0x7F}, 1, 2, none);
    add(I, {0x0F, 0xE7}, 1, 2, none, false);
    add(I, {0x0F, 0xC4}, 1, 0, {0, 1, 2, 3, 0xFE});
    add(I, {0x0F, 0xC5}, 0, 2, {0, 1, 2, 3, 0xFD}, true, false);
    add(I, {0x0F, 0xD7}, 0, 2, none, true, false);
    add(I, {0x0F, 0xF7}, 1, 2, none, true, false);
    list.back().at_edi = list.back().memory = true;
    list.push_back({"EMMS", {0x0F, 0x77}, I, false});

    for (int cc = 0; cc < 16; cc++) { add(I, {0x0F, uint8_t(0x40 + cc)}, 0, 4, none, false); add(I, {0x66, 0x0F, uint8_t(0x40 + cc)}, 0, 0, none, false); }
    for (int op : {0xDA, 0xDB, 0xDF})
        for (int m = 0xC0; m < 0xF8; m++) {
            const int sub = m >> 3 & 7;
            if (op == 0xDA ? sub < 4 : op == 0xDB ? sub < 4 || sub == 5 || sub == 6 : sub == 5 || sub == 6) add(Kind::X87, {uint8_t(op)}, sub, m & 7, none, true, false);
        }
    return list;
}

}  // namespace

int main(int argc, char** argv) {
    const int count = argc > 1 ? std::max(std::atoi(argv[1]), kFirst) : 20000;
    const std::vector<Instruction> list = instructions();
#if defined(__x86_64__)
    struct sigaction action{};
    action.sa_sigaction = on_signal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    for (int s : {SIGFPE, SIGSEGV, SIGILL}) sigaction(s, &action, nullptr);
#endif
    std::vector<Result> results(list.size());
    std::atomic<size_t> next = 0;
    auto work = [&] {
        auto emulated = std::make_unique<Emulated>();
        void* native = nullptr;
#if defined(__x86_64__)
        Native page;
        native = &page;
#endif
        for (size_t n; (n = next++) < list.size();) results[n] = test(list[n], count, *emulated, native);
    };
    std::vector<std::thread> threads;
    for (unsigned n = 0; n < std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u); n++) threads.emplace_back(work);
    for (auto& t : threads) t.join();

    uint64_t checksum = 0;
    int failures = 0;
    long long exceptions = 0;
    for (const Result& r : results) {
        hash(checksum, &r.checksum, 8);
        failures += r.failures;
        exceptions += r.exceptions;
        std::fputs(r.text.c_str(), stdout);
    }
    std::printf("simd: %zu instructions, %d tests each, %lld of them end with an exception, checksum %016llx\n", list.size(), count, exceptions, (unsigned long long)checksum);
    if (checksum != kChecksum) { std::printf("FAIL the checksum is not %016llx\n", (unsigned long long)kChecksum); failures++; }
    std::printf(failures ? "%d checks failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
