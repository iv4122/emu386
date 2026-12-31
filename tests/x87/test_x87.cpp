// Every x87 instruction with random and with special operands, on the emulator and on the real processor of this PC.
// The machine code is the same for both: FRSTOR [edi] / the instruction, with its memory operand at [esi] / FNSAVE [edx].
// The first results also go into a checksum, so that builds for other processors (ARM64) are checked against the PC.
// test_x87 [COUNT]: number of tests per instruction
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
#include <sys/mman.h>
#endif

#include "cpu/cpu.h"

using namespace emu;

namespace {

constexpr int kFirst = 2000;  // tests of each instruction that are part of the checksum
constexpr uint64_t kChecksum = 0x1E49B38B5F0BF64C;

struct Image {  // what FNSAVE writes with 32-bit operands
    uint32_t control, status, tags, code_at, code_sel, data_at, data_sel;
    uint8_t reg[8][10];
    F80 st(int n) const { F80 a; std::memcpy(&a.m, reg[n], 8); std::memcpy(&a.se, reg[n] + 8, 2); return a; }
    void set(int n, F80 a) { std::memcpy(reg[n], &a.m, 8); std::memcpy(reg[n] + 8, &a.se, 2); }
};
static_assert(sizeof(Image) == 108);
struct Memory { uint8_t b[128]; };

struct Emulated : Bus, Cpu {
    enum : uint32_t { CODE = 0x1000, IN = 0x8000, MEM = 0x9000, OUT = 0xA000 };
    Emulated() : Bus(1u << 20), Cpu(static_cast<Bus&>(*this), Model::Pentium) {
        cr0 = CR0_PE | CR0_ET | CR0_NE;
        for (Segment& s : seg) { s.limit = ~0u; s.access |= Segment::BIG | Segment::PAGES; s.update(); s.base = 0; s.sel = 8; }
        cs_limit = ~0u;
        sp_mask = ~0u;
        big = true;
        update_mode();
    }
    void code(const std::vector<uint8_t>& c) { std::memcpy(ram().data() + CODE, c.data(), c.size()); flush_code(); }
    void go(const Image& in, Memory& m, Image& out) {
        std::memcpy(ram().data() + IN, &in, sizeof in);
        std::memcpy(ram().data() + MEM, &m, sizeof m);
        r[EDI] = IN; r[ESI] = MEM; r[EDX] = OUT;
        eip = CODE;
        halted = false;
        last_vector = -1;
        run(10);
        std::memcpy(&out, ram().data() + OUT, sizeof out);
        std::memcpy(&m, ram().data() + MEM, sizeof m);
    }
};

thread_local std::mt19937_64 rng;
uint64_t any() { return rng(); }
uint32_t below(uint32_t n) { return uint32_t(rng() % n); }

const F80 kSpecial[] = {
    {0, 0}, {0, 0x8000}, {1ull << 63, 0x3FFF}, {1ull << 63, 0xBFFF}, {1ull << 63, 0x4000}, {1ull << 63, 0x3FFE}, {3ull << 62, 0x3FFF},
    {1ull << 63, 0x7FFF}, {1ull << 63, 0xFFFF},                                       // infinite
    {3ull << 62, 0x7FFF}, {3ull << 62, 0xFFFF}, {0xC000000000000001, 0x7FFF}, {~0ull, 0xFFFF},  // quiet NaN
    {0x8000000000000001, 0x7FFF}, {0xBFFFFFFFFFFFFFFF, 0xFFFF}, {0x8000000000000400, 0x7FFF},   // signalling NaN
    {1, 0}, {0x7FFFFFFFFFFFFFFF, 0x8000}, {1ull << 63, 0}, {~0ull, 0x8000},           // denormal, with and without the leading 1
    {0x7FFFFFFFFFFFFFFF, 0x3FFF}, {0, 0x4000}, {0, 0x7FFF}, {0x7FFFFFFFFFFFFFFF, 0xFFFF},       // invalid encodings
    {~0ull, 0x7FFE}, {1ull << 63, 1}, {1ull << 63, 0x8001}, {~0ull, 0x3FFE}, {0x8000000000000001, 0x3FFF},
    {0xC90FDAA22168C235, 0x4000}, {0xC90FDAA22168C235, 0x3FFF}, {0xC90FDAA22168C234, 0x3FFE}, {1ull << 63, 0x403E}, {1ull << 63, 0xC03E}, {~0ull, 0x403D},
};
F80 number() {
    if (below(6) == 0) return kSpecial[below(sizeof kSpecial / sizeof *kSpecial)];
    F80 a;
    a.m = any();
    switch (below(6)) {  // often close to a rounding border
        case 0: a.m &= ~0ull << below(64); break;
        case 1: a.m |= ~0ull >> below(64); break;
        case 2: a.m = 1ull << below(64); break;
        case 3: a.m = (a.m & ~0ull << 11) | (below(3) + 0x3FF); break;
        case 4: a.m = (a.m & ~0ull << 40) | (0x7FFFFFFFFF + uint64_t(below(3))); break;
    }
    a.m |= 1ull << 63;
    const uint32_t e = below(20) == 0 ? below(0x7FFF) : below(12) == 0 ? below(80) : below(12) == 0 ? 0x7FFE - below(80) : 0x3FFF - 70 + below(140);
    a.se = uint16_t(e | (any() & 1) << 15);
    return a;
}
// An operand for the functions, inside the range for which they are defined.
F80 operand(int kind) {
    if (below(12) == 0) return kSpecial[below(9)];
    F80 a = number();
    const int top = kind == 0 ? 62 : kind == 1 ? -1 : -2;  // angles, F2XM1, FYL2XP1
    a.m |= 1ull << 63;
    a.se = uint16_t((a.se & 0x8000) | (0x3FFF + top - int(below(kind == 0 && below(2) ? 65 : 12)) - (below(20) == 0 ? int(below(80)) : 0)));
    return a;
}

struct Instruction { std::string name; std::vector<uint8_t> bytes; int function; };  // 0: exact, 1..: function with a small error
long long distance(F80 a, F80 b) {  // in units of the last place
    if (a.sign() != b.sign()) return 1ll << 40;
    const __int128 x = (__int128(a.exponent()) << 63) + int64_t(a.m & ~(1ull << 63)), y = (__int128(b.exponent()) << 63) + int64_t(b.m & ~(1ull << 63));
    const __int128 d = x > y ? x - y : y - x;
    return d > (1ll << 40) ? 1ll << 40 : (long long)d;
}
std::string show(const Image& m, const Memory& mem) {
    char t[600];
    int n = std::snprintf(t, sizeof t, "cw %04x sw %04x tw %04x", m.control & 0xFFFF, m.status & 0xFFFF, m.tags & 0xFFFF);
    for (int k = 0; k < 3; k++) n += std::snprintf(t + n, sizeof t - size_t(n), " st%d %04x:%016llx", k, m.st(k).se, (unsigned long long)m.st(k).m);
    n += std::snprintf(t + n, sizeof t - size_t(n), " mem ");
    for (int k = 0; k < 10; k++) n += std::snprintf(t + n, sizeof t - size_t(n), "%02x", mem.b[k]);
    return t;
}

struct Result {
    uint64_t checksum = 0xCBF29CE484222325;
    int failures = 0;
    long long error[3] = {}, same_direction = 0;  // functions: how far from the processor's result, and whether C1 is the same
    std::string text;
};
void hash(uint64_t& sum, const void* p, size_t n) { for (size_t k = 0; k < n; k++) sum = (sum ^ static_cast<const uint8_t*>(p)[k]) * 0x100000001B3; }

// Tests one instruction. `page`: memory for native code.
Result test(const Instruction& insn, int count, Emulated& emulated, uint8_t* page) {
    Result result;
    std::vector<uint8_t> code = {0xDD, 0x27};  // FRSTOR [edi]
    code.insert(code.end(), insn.bytes.begin(), insn.bytes.end());
    code.insert(code.end(), {0xDD, 0x32});     // FNSAVE [edx]
    code.push_back(0xF4);
    emulated.code(code);
    code.back() = 0xC3;
    if (page) std::memcpy(page, code.data(), code.size());
    rng.seed(uint64_t(insn.bytes[0]) << 8 | insn.bytes.back());
    const bool small = insn.bytes[0] == 0x66, with_memory = insn.bytes[small + 1] < 0xC0;
    const int op = insn.bytes[small] - 0xD8, sub = insn.bytes[small + 1] >> 3 & 7, f = insn.function - 1;
    for (int t = 0; t < count; t++) {
        Image in{};
        in.control = 0xFFFF0040 | (below(3) ? 0x3F : below(64)) | below(4) << 10 | (below(2) ? 3 : below(4)) << 8;
        in.status = uint32_t(any() & 0x7F00) | (below(4) == 0 ? uint32_t(any()) & 0x7F & (in.control | 0x40) : 0);
        for (int n = 0; n < 8; n++) if (below(16) == 0 || (n >= 5 && below(4))) in.tags |= 3u << (2 * ((n + (in.status >> 11)) & 7));
        for (int n = 0; n < 8; n++) in.set(n, number());
        if (below(5) == 0) { F80 a = in.st(0); a.se ^= uint16_t(below(2) << 15); a.m ^= below(3); in.set(1, a); }  // nearly equal operands
        if (f == 0) in.set(0, operand(1));
        if (f == 2 || f == 11 || f == 14 || f == 15) in.set(0, operand(0));
        if (f == 9) in.set(0, operand(2));
        Memory mem;
        for (auto& b : mem.b) b = uint8_t(any());
        if (with_memory) {
            const F80 a = below(4) ? number() : in.st(0);
            f80::Env e;
            if (op == 0 || (op == 1 && sub == 0)) { if (below(4)) { const uint32_t v = uint32_t(f80::to_format(a, 32, e)); std::memcpy(&mem, &v, 4); } }
            else if (op == 4 || (op == 5 && sub == 0)) { if (below(4)) { const uint64_t v = f80::to_format(a, 64, e); std::memcpy(&mem, &v, 8); } }
            else if (op == 3 && sub == 5) { std::memcpy(&mem, &a.m, 8); std::memcpy(mem.b + 8, &a.se, 2); }
            else if (op == 7 && sub == 4) { for (int n = 0; n < 9; n++) mem.b[n] = uint8_t(below(10) << 4 | below(10)); }
            else if (op == 1 && sub == 4) { if (below(2)) mem.b[0] |= 0x3F; std::memset(mem.b + 12, 0, 16); }
        }
        Memory mine = mem, theirs = mem;
        Image got{}, want{};
        // Where the last instruction and its operand were: not compared, the addresses differ.
        auto finish = [&](Image& image, Memory& m) {
            image.control &= 0xFFFF; image.status &= 0xFFFF; image.tags &= 0xFFFF;
            if (with_memory && sub == 6 && (op == 1 || op == 5)) small ? std::memset(m.b + 6, 0, 8) : std::memset(m.b + 12, 0, 16);
        };
        emulated.go(in, mine, got);
        finish(got, mine);
        if (t < kFirst) {
            hash(result.checksum, &got.control, 12);
            hash(result.checksum, got.reg, sizeof got.reg);
            hash(result.checksum, &mine, sizeof mine);
        }
        bool good = emulated.last_vector < 0;
        if (page && good) {
            reinterpret_cast<void (*)(const Image*, Memory*, Image*)>(page)(&in, &theirs, &want);
            finish(want, theirs);
            if (insn.function) {  // the processor itself may be wrong by one in the last place, which can also change UE and C1
                long long worst = 0;
                for (int n = 0; n < 8; n++) worst = std::max(worst, distance(got.st(n), want.st(n)));
                result.error[std::min(worst, 2ll)]++;
                result.same_direction += !((got.status ^ want.status) & 0x200);
                good = worst <= 1 && got.control == want.control && !((got.status ^ want.status) & (worst ? 0xFDEF : 0xFDFF)) && (worst || got.tags == want.tags);
            } else good = std::memcmp(&got, &want, 12) == 0 && std::memcmp(got.reg, want.reg, sizeof got.reg) == 0 && std::memcmp(&mine, &theirs, sizeof mine) == 0;
        }
        if (!good && ++result.failures <= 3)
            result.text += "FAIL " + insn.name + "\n  in   " + show(in, mem) + "\n  got  " + show(got, mine) + "\n  want " + show(want, theirs) + "\n";
    }
    if (result.failures > 3) result.text += "  ... " + std::to_string(result.failures) + " differences in " + insn.name + "\n";
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    const int count = argc > 1 ? std::max(std::atoi(argv[1]), kFirst) : 20000;
    std::vector<Instruction> list;
    char name[32];
    static const char* const kFunction[16] = {"F2XM1", "FYL2X", "FPTAN", "FPATAN", "", "", "", "", "", "FYL2XP1", "", "FSINCOS", "", "", "FSIN", "FCOS"};
    for (int op = 0; op < 8; op++) {
        for (int sub = 0; sub < 8; sub++) {
            const int g = op << 3 | sub;
            if (g == 0x09 || g == 0x19 || g == 0x1C || g == 0x1E || g == 0x29 || g == 0x2D || g == 0x39) continue;  // undefined on a Pentium
            std::snprintf(name, sizeof name, "%02X /%d memory", 0xD8 + op, sub);
            list.push_back({name, {uint8_t(0xD8 + op), uint8_t(sub << 3 | 6)}, 0});
        }
        if (op == 1 || op == 5) {  // the environment in its 16-bit form
            for (int sub : {4, 6}) {
                std::snprintf(name, sizeof name, "66 %02X /%d memory", 0xD8 + op, sub);
                list.push_back({name, {0x66, uint8_t(0xD8 + op), uint8_t(sub << 3 | 6)}, 0});
            }
        }
        for (int m = 0xC0; m < 0x100; m++) {
            const int g = op << 3 | (m >> 3 & 7), n = m & 7;
            // Not on a Pentium, or undefined there.
            if ((g == 0x0A && n) || (g == 0x0C && (n == 2 || n == 3 || n > 5)) || (g == 0x0D && n == 7)) continue;
            if ((op == 2 && m != 0xE9) || (op == 3 && (g != 0x1C || n > 4)) || g == 0x2E || g == 0x2F || (g == 0x33 && n != 1) || g >= 0x3C) continue;
            const int f = m & 15;
            const bool function = (g == 0x0E || g == 0x0F) && kFunction[f][0];
            std::snprintf(name, sizeof name, "%02X %02X%s%s", 0xD8 + op, m, function ? " " : "", function ? kFunction[f] : "");
            list.push_back({name, {uint8_t(0xD8 + op), uint8_t(m)}, function ? f + 1 : 0});
        }
    }

    std::vector<Result> results(list.size());
    std::atomic<size_t> next = 0;
    auto work = [&] {
        auto emulated = std::make_unique<Emulated>();
        uint8_t* page = nullptr;
#if defined(__x86_64__)
        void* p = mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { std::puts("no memory for native code"); std::exit(2); }
        page = static_cast<uint8_t*>(p);
#endif
        for (size_t n; (n = next++) < list.size();) results[n] = test(list[n], count, *emulated, page);
    };
    std::vector<std::thread> threads;
    for (unsigned n = 0; n < std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u); n++) threads.emplace_back(work);
    for (auto& t : threads) t.join();

    uint64_t checksum = 0;
    int failures = 0;
    for (size_t n = 0; n < list.size(); n++) {
        const Result& r = results[n];
        hash(checksum, &r.checksum, 8);
        failures += r.failures;
        std::fputs(r.text.c_str(), stdout);
#if defined(__x86_64__)
        if (list[n].function)
            std::printf("%-14s %5.1f%% identical to the processor, %4.1f%% differ by 1 in the last place, %lld by more; C1 is the same in %.1f%%\n", list[n].name.c_str(),
                        100.0 * double(r.error[0]) / count, 100.0 * double(r.error[1]) / count, r.error[2], 100.0 * double(r.same_direction) / count);
#endif
    }
    std::printf("x87: %zu instructions, %d tests each, checksum %016llx\n", list.size(), count, (unsigned long long)checksum);
    if (checksum != kChecksum) { std::printf("FAIL the checksum is not %016llx\n", (unsigned long long)kChecksum); failures++; }
    std::printf(failures ? "%d checks failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
