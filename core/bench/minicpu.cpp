#include "minicpu.h"

#include <chrono>
#include <cstring>
#include <memory>
#include <vector>

namespace emu::bench {
namespace {

const uint8_t kGuest[] = {
#include "bench_guest.inc"
};

constexpr uint32_t kRamSize = 4u << 20;
constexpr uint32_t kCode = 0x4000, kRounds = 0x8000, kOut = 0x8004, kSrc = 0x10000, kDst = 0x20000;
constexpr uint32_t kPageDir = 0x1000, kPageTab = 0x2000, kStackTop = 0x9000;

#define LIKELY(x) __builtin_expect(!!(x), 1)
#define NOINLINE __attribute__((noinline))
#define INLINE inline __attribute__((always_inline))

enum Op : uint8_t {
    MOV_R_RM, MOV_RM_R, MOV_R_IMM, ADD_R_RM, ADD_RM_R, ADD_RM_IMM, XOR_R_RM, XOR_RM_R, SUB_R_RM, SUB_RM_R,
    CMP_RM_R, CMP_R_RM, TEST_RM_IMM, SHL_RM_IMM, INC_R, DEC_R, PUSH_R, POP_R, CALL, RET, JZ, JNZ, JB, MOVZX_B, LEA,
    HLT, BAD, OP_COUNT
};

struct Insn {
    uint32_t tag = ~0u;  // guest address, for the decoded cache
    uint8_t op = BAD, reg = 0, rm = 0, mem = 0;
    uint8_t base = 8, index = 8, scale = 0, len = 0;  // register 8 always reads as zero
    uint32_t disp = 0, imm = 0;
};

enum FlagKind : uint8_t { F_LOGIC, F_ADD, F_SUB, F_KEEPCF };

struct Tlb { uint32_t tag; uintptr_t addend; };

struct Cpu {
    uint32_t r[9] = {};
    uint32_t eip = 0;
    uint32_t fres = 0, fa = 0, fb = 0;  // lazy flags: remember the last operation, compute flags on demand
    uint8_t fkind = F_LOGIC, fcf = 0;
    uint64_t count = 0;
    Tlb rd[256], wr[256];
    std::vector<uint8_t> ram = std::vector<uint8_t>(kRamSize);
    std::vector<Insn> cache = std::vector<Insn>(4096);

    Cpu() {
        for (auto& t : rd) t = {~0u, 0};
        for (auto& t : wr) t = {~0u, 0};
        uint32_t pde = kPageTab | 7;
        std::memcpy(&ram[kPageDir], &pde, 4);
        for (uint32_t i = 0; i < 1024; i++) {
            uint32_t pte = (i << 12) | 7;
            std::memcpy(&ram[kPageTab + i * 4], &pte, 4);
        }
        std::memcpy(&ram[kCode], kGuest, sizeof kGuest);
        uint32_t x = 0x12345678;
        for (uint32_t i = 0; i < 1024; i++) {
            x = x * 1664525u + 1013904223u;
            std::memcpy(&ram[kSrc + i * 4], &x, 4);
        }
    }

    NOINLINE uint8_t* walk(uint32_t la, bool write) {
        uint32_t pde, pte;
        std::memcpy(&pde, &ram[kPageDir + (la >> 22) * 4], 4);
        if (!(pde & 1)) __builtin_trap();
        std::memcpy(&pte, &ram[(pde & ~0xFFFu) + ((la >> 12) & 1023) * 4], 4);
        if (!(pte & 1)) __builtin_trap();
        uint8_t* host = &ram[(pte & ~0xFFFu) & (kRamSize - 1)];
        (write ? wr : rd)[(la >> 12) & 255] = {la & ~0xFFFu, reinterpret_cast<uintptr_t>(host) - (la & ~0xFFFu)};
        return host + (la & 0xFFF);
    }
    NOINLINE uint32_t load32_slow(uint32_t la) {
        uint32_t v = 0;
        if (!(la & 3)) { std::memcpy(&v, walk(la, false), 4); return v; }
        for (int i = 0; i < 4; i++) v |= uint32_t(*walk(la + i, false)) << (8 * i);
        return v;
    }
    NOINLINE void store32_slow(uint32_t la, uint32_t v) {
        if (!(la & 3)) { std::memcpy(walk(la, true), &v, 4); return; }
        for (int i = 0; i < 4; i++) *walk(la + i, true) = uint8_t(v >> (8 * i));
    }
    INLINE uint32_t load32(uint32_t la) {
        const Tlb& t = rd[(la >> 12) & 255];
        if (LIKELY(t.tag == (la & 0xFFFFF003u))) { uint32_t v; std::memcpy(&v, reinterpret_cast<void*>(la + t.addend), 4); return v; }
        return load32_slow(la);
    }
    INLINE uint8_t load8(uint32_t la) {
        const Tlb& t = rd[(la >> 12) & 255];
        if (LIKELY(t.tag == (la & 0xFFFFF000u))) return *reinterpret_cast<uint8_t*>(la + t.addend);
        return *walk(la, false);
    }
    INLINE void store32(uint32_t la, uint32_t v) {
        const Tlb& t = wr[(la >> 12) & 255];
        if (LIKELY(t.tag == (la & 0xFFFFF003u))) { std::memcpy(reinterpret_cast<void*>(la + t.addend), &v, 4); return; }
        store32_slow(la, v);
    }

    INLINE bool cf() const {
        switch (fkind) {
            case F_ADD: return fres < fa;
            case F_SUB: return fa < fb;
            case F_KEEPCF: return fcf;
            default: return false;
        }
    }
    INLINE void flags(uint8_t kind, uint32_t res, uint32_t a, uint32_t b) { fkind = kind; fres = res; fa = a; fb = b; }

    INLINE uint8_t fetch8(uint32_t la) { return load8(la); }
    uint32_t fetch32(uint32_t la) { return fetch8(la) | fetch8(la + 1) << 8 | fetch8(la + 2) << 16 | uint32_t(fetch8(la + 3)) << 24; }

    INLINE uint32_t modrm(Insn& i, uint32_t p) {
        uint8_t m = fetch8(p++);
        uint8_t mod = m >> 6;
        i.reg = (m >> 3) & 7;
        i.rm = m & 7;
        if (mod == 3) return p;
        i.mem = 1;
        i.base = i.rm;
        if (i.rm == 4) {
            uint8_t s = fetch8(p++);
            i.base = s & 7;
            i.index = ((s >> 3) & 7) == 4 ? 8 : (s >> 3) & 7;
            i.scale = s >> 6;
        }
        if (i.base == 5 && mod == 0) { i.base = 8; i.disp = fetch32(p); p += 4; }
        else if (mod == 1) i.disp = uint32_t(int8_t(fetch8(p++)));
        else if (mod == 2) { i.disp = fetch32(p); p += 4; }
        return p;
    }

    INLINE Insn decode(uint32_t at) {
        Insn i;
        i.tag = at;
        uint32_t p = at;
        uint8_t b = fetch8(p++);
        switch (b) {
            case 0x8B: i.op = MOV_R_RM; p = modrm(i, p); break;
            case 0x89: i.op = MOV_RM_R; p = modrm(i, p); break;
            case 0x03: i.op = ADD_R_RM; p = modrm(i, p); break;
            case 0x01: i.op = ADD_RM_R; p = modrm(i, p); break;
            case 0x33: i.op = XOR_R_RM; p = modrm(i, p); break;
            case 0x31: i.op = XOR_RM_R; p = modrm(i, p); break;
            case 0x2B: i.op = SUB_R_RM; p = modrm(i, p); break;
            case 0x29: i.op = SUB_RM_R; p = modrm(i, p); break;
            case 0x39: i.op = CMP_RM_R; p = modrm(i, p); break;
            case 0x3B: i.op = CMP_R_RM; p = modrm(i, p); break;
            case 0x8D: i.op = LEA; p = modrm(i, p); break;
            case 0xA1: i.op = MOV_R_RM; i.reg = 0; i.mem = 1; i.disp = fetch32(p); p += 4; break;
            case 0xA3: i.op = MOV_RM_R; i.reg = 0; i.mem = 1; i.disp = fetch32(p); p += 4; break;
            case 0x05: i.op = ADD_RM_IMM; i.rm = 0; i.imm = fetch32(p); p += 4; break;
            case 0xA9: i.op = TEST_RM_IMM; i.rm = 0; i.imm = fetch32(p); p += 4; break;
            case 0x81: case 0x83:
                p = modrm(i, p);
                i.op = i.reg == 0 ? ADD_RM_IMM : BAD;
                if (b == 0x83) i.imm = uint32_t(int8_t(fetch8(p++)));
                else { i.imm = fetch32(p); p += 4; }
                break;
            case 0xC1: p = modrm(i, p); i.op = i.reg == 4 ? SHL_RM_IMM : BAD; i.imm = fetch8(p++) & 31; break;
            case 0x74: i.op = JZ; i.imm = uint32_t(int8_t(fetch8(p++))); break;
            case 0x75: i.op = JNZ; i.imm = uint32_t(int8_t(fetch8(p++))); break;
            case 0x72: i.op = JB; i.imm = uint32_t(int8_t(fetch8(p++))); break;
            case 0xE8: i.op = CALL; i.imm = fetch32(p); p += 4; break;
            case 0xC3: i.op = RET; break;
            case 0xF4: i.op = HLT; break;
            case 0x0F: i.op = fetch8(p++) == 0xB6 ? MOVZX_B : BAD; p = modrm(i, p); break;
            default:
                i.rm = i.reg = b & 7;
                if (b >= 0x40 && b < 0x48) i.op = INC_R;
                else if (b >= 0x48 && b < 0x50) i.op = DEC_R;
                else if (b >= 0x50 && b < 0x58) i.op = PUSH_R;
                else if (b >= 0x58 && b < 0x60) i.op = POP_R;
                else if (b >= 0xB8 && b < 0xC0) { i.op = MOV_R_IMM; i.imm = fetch32(p); p += 4; }
        }
        i.len = uint8_t(p - at);
        return i;
    }

    INLINE uint32_t ea(const Insn& i) const { return r[i.base] + (r[i.index] << i.scale) + i.disp; }
    INLINE uint32_t get(const Insn& i) { return i.mem ? load32(ea(i)) : r[i.rm]; }
    INLINE void put(const Insn& i, uint32_t v) { if (i.mem) store32(ea(i), v); else r[i.rm] = v; }

    template <bool Cached>
    NOINLINE bool run() {
        static const void* const label[OP_COUNT] = {
            &&MOV_R_RM_, &&MOV_RM_R_, &&MOV_R_IMM_, &&ADD_R_RM_, &&ADD_RM_R_, &&ADD_RM_IMM_, &&XOR_R_RM_, &&XOR_RM_R_,
            &&SUB_R_RM_, &&SUB_RM_R_, &&CMP_RM_R_, &&CMP_R_RM_, &&TEST_RM_IMM_, &&SHL_RM_IMM_, &&INC_R_, &&DEC_R_,
            &&PUSH_R_, &&POP_R_, &&CALL_, &&RET_, &&JZ_, &&JNZ_, &&JB_, &&MOVZX_B_, &&LEA_, &&HLT_, &&BAD_};
        Insn tmp;
        const Insn* i;
        uint32_t a, b, v;
#define NEXT()                                                                    \
    do {                                                                          \
        if (Cached) {                                                             \
            Insn& c = cache[eip & 4095];                                          \
            if (!LIKELY(c.tag == eip)) c = decode(eip);                           \
            i = &c;                                                               \
        } else {                                                                  \
            tmp = decode(eip);                                                    \
            i = &tmp;                                                             \
        }                                                                         \
        eip += i->len;                                                            \
        count++;                                                                  \
        goto* label[i->op];                                                       \
    } while (0)
        NEXT();
    MOV_R_RM_: r[i->reg] = get(*i); NEXT();
    MOV_RM_R_: put(*i, r[i->reg]); NEXT();
    MOV_R_IMM_: r[i->rm] = i->imm; NEXT();
    ADD_R_RM_: a = r[i->reg]; b = get(*i); v = a + b; r[i->reg] = v; flags(F_ADD, v, a, b); NEXT();
    ADD_RM_R_: a = get(*i); b = r[i->reg]; v = a + b; put(*i, v); flags(F_ADD, v, a, b); NEXT();
    ADD_RM_IMM_: a = get(*i); b = i->imm; v = a + b; put(*i, v); flags(F_ADD, v, a, b); NEXT();
    XOR_R_RM_: v = r[i->reg] ^ get(*i); r[i->reg] = v; flags(F_LOGIC, v, 0, 0); NEXT();
    XOR_RM_R_: v = get(*i) ^ r[i->reg]; put(*i, v); flags(F_LOGIC, v, 0, 0); NEXT();
    SUB_R_RM_: a = r[i->reg]; b = get(*i); v = a - b; r[i->reg] = v; flags(F_SUB, v, a, b); NEXT();
    SUB_RM_R_: a = get(*i); b = r[i->reg]; v = a - b; put(*i, v); flags(F_SUB, v, a, b); NEXT();
    CMP_RM_R_: a = get(*i); b = r[i->reg]; flags(F_SUB, a - b, a, b); NEXT();
    CMP_R_RM_: a = r[i->reg]; b = get(*i); flags(F_SUB, a - b, a, b); NEXT();
    TEST_RM_IMM_: flags(F_LOGIC, get(*i) & i->imm, 0, 0); NEXT();
    SHL_RM_IMM_:
        a = get(*i); v = a << i->imm; put(*i, v);
        if (i->imm) { fcf = uint8_t(a >> (32 - i->imm)) & 1; fkind = F_KEEPCF; fres = v; }
        NEXT();
    INC_R_: fcf = cf(); fkind = F_KEEPCF; fres = ++r[i->rm]; NEXT();
    DEC_R_: fcf = cf(); fkind = F_KEEPCF; fres = --r[i->rm]; NEXT();
    PUSH_R_: v = r[i->rm]; store32(r[4] - 4, v); r[4] -= 4; NEXT();
    POP_R_: v = load32(r[4]); r[4] += 4; r[i->rm] = v; NEXT();
    CALL_: store32(r[4] - 4, eip); r[4] -= 4; eip += i->imm; NEXT();
    RET_: eip = load32(r[4]); r[4] += 4; NEXT();
    JZ_: if (fres == 0) eip += i->imm; NEXT();
    JNZ_: if (fres != 0) eip += i->imm; NEXT();
    JB_: if (cf()) eip += i->imm; NEXT();
    MOVZX_B_: r[i->reg] = i->mem ? load8(ea(*i)) : (r[i->rm & 3] >> ((i->rm & 4) * 2)) & 0xFF; NEXT();
    LEA_: r[i->reg] = ea(*i); NEXT();
    HLT_: return true;
    BAD_: return false;
#undef NEXT
    }

    // What a good JIT could reach: the same operations as native code, memory still through the TLB.
    NOINLINE uint32_t jit_model(uint32_t rounds) {
        uint32_t eax = 0, ebx = rounds, ecx, edx, esi, edi, esp = kStackTop;
        uint64_t n = 2;
        do {
            esi = kSrc; edi = kDst; ecx = 1024; n += 5;
            do {
                edx = load32(esi); eax += edx; edx ^= eax; store32(edi + 4, edx); edx <<= 3; eax -= edx;
                if (eax & 1) { eax += 0x1234567; n++; }
                store32(esp -= 4, ecx);
                store32(esp -= 4, kCode);
                edx = load8(esi + 1); eax = eax + edx * 4 + 7;
                if (!(eax < edx)) { eax++; n++; }
                (void)load32(esp); esp += 4;
                ecx = load32(esp); esp += 4;
                esi += 4; edi += 4; n += 20;
            } while (--ecx);
        } while (--ebx);
        count = n + 2;
        return eax;
    }
};

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

}  // namespace

// The guest program written in plain C++, to check that the interpreter got it right.
uint32_t expected(uint32_t rounds) {
    uint32_t src[1024], x = 0x12345678, eax = 0;
    for (auto& s : src) s = x = x * 1664525u + 1013904223u;
    while (rounds--)
        for (uint32_t s : src) {
            eax += s;
            eax -= (s ^ eax) << 3;
            if (eax & 1) eax += 0x1234567;
            uint32_t b = (s >> 8) & 0xFF;
            eax += b * 4 + 7;
            if (eax >= b) eax++;
        }
    return eax;
}

Result run_rounds(Mode mode, uint32_t rounds) {
    auto cpu = std::make_unique<Cpu>();
    std::memcpy(&cpu->ram[kRounds], &rounds, 4);
    cpu->r[4] = kStackTop;
    cpu->eip = kCode;
    uint32_t out = 0;
    bool ok = true;
    double t0 = now();
    if (mode == Mode::JitModel) out = cpu->jit_model(rounds);
    else {
        ok = mode == Mode::DecodedCache ? cpu->run<true>() : cpu->run<false>();
        std::memcpy(&out, &cpu->ram[kOut], 4);
    }
    Result res;
    res.seconds = now() - t0;
    res.instructions = cpu->count;
    res.ok = ok && out == expected(rounds);
    return res;
}

Result run_for(Mode mode, double seconds) {
    Result sum;
    sum.ok = true;
    uint32_t rounds = 64;
    while (sum.seconds < seconds) {
        Result r = run_rounds(mode, rounds);
        sum.instructions += r.instructions;
        sum.seconds += r.seconds;
        sum.ok = sum.ok && r.ok;
        if (!r.ok) break;
        if (r.seconds < 0.05) rounds *= 2;
    }
    return sum;
}

}  // namespace emu::bench
