// Unit checks for the M0 code. Exit code 0 means pass.
#include <cstdio>

#include "bench/minicpu.h"
#include "jit/jitmem_probe.h"

int main() {
    using namespace emu;
    int failed = 0;
    auto check = [&](bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); failed += !ok; };

    auto a = bench::run_rounds(bench::Mode::DecodeEachTime, 7);
    auto b = bench::run_rounds(bench::Mode::DecodedCache, 7);
    auto c = bench::run_rounds(bench::Mode::JitModel, 7);
    check(a.ok, "decode-each-time interpreter gives the right result");
    check(b.ok, "decoded-cache interpreter gives the right result");
    check(c.ok, "JIT model gives the right result");
    check(a.instructions == b.instructions, "both interpreters count the same instructions");
    std::printf("     instructions: %llu %llu, model %llu\n", (unsigned long long)a.instructions, (unsigned long long)b.instructions, (unsigned long long)c.instructions);
    check(a.instructions == c.instructions, "the JIT model counts the same instructions");

    bool any = false;
    for (auto& r : jit::probe_all()) {
        std::printf("     %-28s %s %s\n", r.method.c_str(), r.ok ? "works" : "refused", r.detail.c_str());
        any = any || r.ok;
    }
    check(any, "at least one executable memory method works");
    return failed != 0;
}
