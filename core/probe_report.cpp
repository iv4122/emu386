#include "probe_report.h"

#include <cstdio>
#include <fstream>
#include <sched.h>
#include <sstream>
#include <sys/auxv.h>
#include <unistd.h>
#include <vector>

#include "bench/minicpu.h"
#include "jit/jitmem_probe.h"

namespace emu {
namespace {

std::string quote(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) o += c;
    }
    return o + "\"";
}

long max_khz(int core) {
    std::ifstream f("/sys/devices/system/cpu/cpu" + std::to_string(core) + "/cpufreq/cpuinfo_max_freq");
    long v = -1;
    return f >> v ? v : -1;
}

const char* part_name(unsigned part) {
    switch (part) {
        case 0xd03: return "Cortex-A53";
        case 0xd05: return "Cortex-A55";
        case 0xd0a: return "Cortex-A75";
        case 0xd0b: return "Cortex-A76";
        case 0xd41: return "Cortex-A78";
        default: return "";
    }
}

std::vector<unsigned> cpu_parts() {
    std::vector<unsigned> parts;
    std::ifstream f("/proc/cpuinfo");
    for (std::string line; std::getline(f, line);)
        if (line.rfind("CPU part", 0) == 0) parts.push_back(unsigned(std::stoul(line.substr(line.find(':') + 1), nullptr, 16)));
    return parts;
}

}  // namespace

int fastest_core() {
    int best = -1;
    long best_khz = 0;
    for (int c = 0; c < int(sysconf(_SC_NPROCESSORS_CONF)); c++)
        if (long k = max_khz(c); k > best_khz) { best_khz = k; best = c; }
    return best;
}

bool pin_to_core(int core) {
    if (core < 0) return false;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    return sched_setaffinity(0, sizeof set, &set) == 0;
}

std::string device_json() {
    std::ostringstream o;
    o << "{\"page_size\":" << sysconf(_SC_PAGESIZE) << ",\"cores\":[";
    auto parts = cpu_parts();
    int n = int(sysconf(_SC_NPROCESSORS_CONF));
    for (int c = 0; c < n; c++) {
        unsigned part = c < int(parts.size()) ? parts[size_t(c)] : 0;
        char hex[8];
        std::snprintf(hex, sizeof hex, "%x", part);
        o << (c ? "," : "") << "{\"core\":" << c << ",\"max_khz\":" << max_khz(c) << ",\"part\":\"" << hex
          << "\",\"name\":" << quote(part_name(part)) << "}";
    }
    o << "],\"fastest_core\":" << fastest_core();
#if defined(__aarch64__)
    unsigned long hw = getauxval(AT_HWCAP), hw2 = getauxval(AT_HWCAP2);
    struct { const char* name; unsigned bit; } caps[] = {{"aes", 3}, {"crc32", 7}, {"atomics", 8}, {"fphp", 9}, {"asimdhp", 10},
        {"jscvt", 13}, {"fcma", 14}, {"lrcpc", 15}, {"asimddp", 20}, {"flagm", 27}};
    o << ",\"features\":{";
    bool first = true;
    for (auto& c : caps) { o << (first ? "" : ",") << quote(c.name) << ":" << ((hw >> c.bit & 1) ? "true" : "false"); first = false; }
    o << ",\"flagm2\":" << ((hw2 >> 7 & 1) ? "true" : "false") << ",\"bti\":" << ((hw2 >> 17 & 1) ? "true" : "false") << "}";
#endif
    o << "}";
    return o.str();
}

std::string jitmem_json() {
    std::ostringstream o;
    o << "[";
    bool first = true;
    for (auto& r : jit::probe_all()) {
        o << (first ? "" : ",") << "{\"method\":" << quote(r.method) << ",\"ok\":" << (r.ok ? "true" : "false")
          << ",\"patch_us\":" << r.patch_us << ",\"detail\":" << quote(r.detail) << "}";
        first = false;
    }
    o << "]";
    return o.str();
}

std::string bench_json(double seconds) {
    using bench::Mode;
    struct { const char* key; Mode mode; } modes[] = {{"decode_each_time", Mode::DecodeEachTime}, {"decoded_cache", Mode::DecodedCache}, {"jit_model", Mode::JitModel}};
    std::ostringstream o;
    o << "{";
    bool ok = true;
    for (auto& m : modes) {
        auto r = bench::run_for(m.mode, seconds);
        ok = ok && r.ok;
        o << "\"" << m.key << "\":" << r.mips() << ",";
    }
    for (const bool flat32 : {false, true}) {
        for (const bool jit : {false, true}) {
            const auto real = bench::run_core_for(seconds, {flat32, jit});
            if (jit && !real.instructions) continue;  // only on ARM64
            ok = ok && real.ok;
            o << "\"cpu_core_" << (flat32 ? "32" : "16") << (jit ? "_compiled" : "") << "\":" << real.mips() << ",";
        }
    }
    o << "\"core\":" << sched_getcpu() << ",\"ok\":" << (ok ? "true" : "false") << "}";
    return o.str();
}

}  // namespace emu
