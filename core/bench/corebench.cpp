// Speed of the real CPU core on the M0 guest program.
#include <chrono>
#include <cstring>
#include <memory>

#include "cpu/cpu.h"
#include "minicpu.h"

namespace emu::bench {
namespace {
const uint8_t kGuest16[] = {
#include "bench_guest16.inc"
};
const uint8_t kGuest32[] = {
#include "bench_guest.inc"
};
constexpr uint32_t kCode = 0x4000, kRounds = 0x8000, kOut = 0x8004, kSrc = 0x10000, kStackTop = 0x9000;
double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
}  // namespace

Result run_core_rounds(uint32_t rounds, CoreMode mode) {
    Bus bus(4u << 20);
    auto cpu = std::make_unique<Cpu>(bus);
    Result res;
    if (cpu->use_jit(mode.jit ? Cpu::kCompileAfter : 0) != mode.jit) return res;
    uint8_t* ram = bus.ram().data();
    if (mode.flat32) std::memcpy(ram + kCode, kGuest32, sizeof kGuest32);
    else std::memcpy(ram + kCode, kGuest16, sizeof kGuest16);
    uint32_t x = 0x12345678;
    for (uint32_t i = 0; i < 1024; i++) {
        x = x * 1664525u + 1013904223u;
        std::memcpy(ram + kSrc + i * 4, &x, 4);
    }
    std::memcpy(ram + kRounds, &rounds, 4);
    for (int s = 0; s < SEG_COUNT; s++) {
        cpu->load_seg_real(s, 0);
        cpu->seg[s].limit = 0xFFFFFFFF;  // "unreal mode": the data lies above 64 KB
        if (mode.flat32) cpu->seg[s].access |= Segment::BIG | Segment::PAGES;
        cpu->seg[s].update();
    }
    if (mode.flat32) {
        cpu->cs_limit = cpu->sp_mask = 0xFFFFFFFF;
        cpu->big = true;
        cpu->cr0 |= CR0_PE;
    }
    cpu->update_mode();
    cpu->r[ESP] = kStackTop;
    cpu->eip = kCode;
    const double t0 = now();
    while (!cpu->halted) res.instructions += cpu->run(1 << 20);
    res.seconds = now() - t0;
    uint32_t out;
    std::memcpy(&out, ram + kOut, 4);
    res.ok = out == expected(rounds) && cpu->last_vector < 0;
    return res;
}

Result run_core_for(double seconds, CoreMode mode) {
    Result sum;
    sum.ok = true;
    uint32_t rounds = 64;
    while (sum.seconds < seconds) {
        const Result r = run_core_rounds(rounds, mode);
        sum.instructions += r.instructions;
        sum.seconds += r.seconds;
        sum.ok = sum.ok && r.ok;
        if (!r.ok) break;
        if (r.seconds < 0.05) rounds *= 2;
    }
    return sum;
}

}  // namespace emu::bench
