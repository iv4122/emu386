// M0 speed test: a small but honest slice of an x86 interpreter.
//
// It decodes and runs real 32-bit x86 machine code (tests/guest/bench.asm) with lazy flags,
// paging and a software TLB, so its speed predicts the real interpreter of M1-M6.
// It is a measuring tool only and is not used by the emulator.
#pragma once
#include <cstdint>

namespace emu::bench {

enum class Mode {
    DecodeEachTime,  // decode every instruction every time it runs
    DecodedCache,    // keep decoded instructions, as M1 is planned to do
    JitModel,        // same work as compiled code, memory still through the TLB: upper limit for M7
};

struct Result {
    uint64_t instructions = 0;
    double seconds = 0;
    bool ok = false;  // the guest program produced the right answer
    double mips() const { return seconds > 0 ? instructions / seconds / 1e6 : 0; }
};

// Runs the guest program with a fixed amount of work.
Result run_rounds(Mode mode, uint32_t rounds);

// Repeats the guest program until about `seconds` have passed.
Result run_for(Mode mode, double seconds);

// The answer the guest program must give, worked out in plain C++.
uint32_t expected(uint32_t rounds);

// The same program on the real CPU core (core/cpu): as 16-bit code with size prefixes, or as 32-bit code in flat segments, which is
// what Windows programs look like. With or without the compiler.
struct CoreMode { bool flat32 = false, jit = false; };
Result run_core_rounds(uint32_t rounds, CoreMode mode = {});
Result run_core_for(double seconds, CoreMode mode = {});

}  // namespace emu::bench
