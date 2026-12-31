// Command-line version of the M0 measurements. Runs on the PC, under qemu-aarch64, or through adb shell.
#include <cstdio>
#include <cstdlib>

#include "probe_report.h"

int main(int argc, char** argv) {
    double seconds = argc > 1 ? std::atof(argv[1]) : 1.0;
    emu::pin_to_core(emu::fastest_core());
    std::printf("{\"device\":%s,\n\"jit_memory\":%s,\n\"mips\":%s}\n", emu::device_json().c_str(), emu::jitmem_json().c_str(), emu::bench_json(seconds).c_str());
}
