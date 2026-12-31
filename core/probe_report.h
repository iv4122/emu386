// Collects the M0 measurements as JSON text. Shared by the Android app and the desktop tool.
#pragma once
#include <string>

namespace emu {

std::string device_json();             // page size, CPU cores and features
std::string jitmem_json();             // executable memory methods
std::string bench_json(double seconds);  // speed of the three modes
int fastest_core();                    // core with the highest maximum clock, or -1
bool pin_to_core(int core);            // pins the calling thread

}  // namespace emu
