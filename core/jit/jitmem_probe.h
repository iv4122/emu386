// M0 risk test: which ways of creating executable memory does this system allow?
#pragma once
#include <string>
#include <vector>

namespace emu::jit {

struct ProbeResult {
    std::string method;
    bool ok = false;
    std::string detail;     // failing step and error, or empty
    double patch_us = 0;    // time to change already executed code once, including any permission switch
};

// Each method writes a small function, runs it, changes it 1000 times and runs every version.
std::vector<ProbeResult> probe_all();

}  // namespace emu::jit
