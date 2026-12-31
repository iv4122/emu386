// Runs the SingleStepTests/80386 suite (recorded on a real 386EX) against the CPU core.
//
//   run_sst386 DIR [-t THREADS] [-n EVERY_NTH_TEST] [-s] [-v FAILURES_SHOWN_PER_FILE] [FILE...]
//
// DIR is the suite (with v1_ex_real_mode and revocation_list.txt inside). FILE is a name such as 66C1.4.
// -s also compares the flags Intel calls undefined. Exit code 0 means every test that was run has passed.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "cpu/cpu.h"

namespace {

using emu::Cpu;
constexpr int kRegs = 20;
constexpr const char* kNames[kRegs] = {"cr0", "cr3", "eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp",
                                       "cs", "ds", "es", "fs", "gs", "ss", "eip", "eflags", "dr6", "dr7"};
constexpr int kGpr[8] = {emu::EAX, emu::EBX, emu::ECX, emu::EDX, emu::ESI, emu::EDI, emu::EBP, emu::ESP};
constexpr int kSeg[6] = {emu::CS, emu::DS, emu::ES, emu::FS, emu::GS, emu::SS};
enum { R_CR0, R_CR3, R_GPR, R_SEG = 10, R_EIP = 16, R_EFLAGS, R_DR6, R_DR7 };
constexpr uint32_t kFlagBits = 0x3FFFF;  // the 386 has flags up to bit 17; the recording shows ones above

struct Span {
    const uint8_t* p = nullptr;
    size_t n = 0;
    uint32_t u32(size_t at) const { uint32_t v = 0; if (at + 4 <= n) std::memcpy(&v, p + at, 4); return v; }
};
// Calls f(type, payload) for every chunk.
template <class F> void chunks(Span s, F f) {
    for (size_t at = 0; at + 8 <= s.n;) {
        const size_t len = std::min<size_t>(s.u32(at + 4), s.n - at - 8);
        f(std::string(reinterpret_cast<const char*>(s.p + at), 4), Span{s.p + at + 8, len});
        at += 8 + len;
    }
}
struct Regs {
    uint32_t v[kRegs] = {}, present = 0;
    void load(Span s) {
        present = s.u32(0);
        size_t at = 4;
        for (int i = 0; i < 32; i++)
            if (present >> i & 1) { if (i < kRegs) v[i] = s.u32(at); at += 4; }
    }
};
struct State { Regs regs, mask; Span ram; };
struct Test {
    uint32_t index = 0;
    std::string name, bytes, hash;
    State in, out;
    bool exception = false;
    uint32_t flag_address = 0, length = 0;  // length without the HLT
};

struct Options { int every = 1, verbose = 0; bool strict = false; };

// Nothing is connected to the ports, but the 386EX has a 16-bit register of its own at 22h.
class TestBus : public emu::Bus {
public:
    using Bus::Bus;
    uint32_t io_read(uint16_t port, int size) override {
        uint32_t v = 0;
        for (int k = 0; k < size; k++) v |= (uint16_t(port + k) == 0x22 ? 0x7Fu : uint16_t(port + k) == 0x23 ? 0x42u : 0xFFu) << (8 * k);
        return v;
    }
};

// Undefined flags for the opcodes whose files carry no mask (the suite lists them in 80386.csv).
uint32_t extra_mask(const std::string& op) {
    const std::string two = op.substr(0, 4);
    if (two == "0FA3" || two == "0FAB" || two == "0FB3" || two == "0FBB" || two == "0FBA") return 0xFFFFF72B;
    if (two == "0FA4" || two == "0FA5" || two == "0FAC" || two == "0FAD") return 0xFFFFF7EF;
    if (two == "0FAF") return 0xFFFFFF2B;
    if (two == "0FBC" || two == "0FBD") return 0xFFFFF76A;
    return ~0u;
}

std::string hex(uint32_t v) { char b[12]; std::snprintf(b, sizeof b, "%x", v); return b; }

class Runner {
public:
    explicit Runner(const Options& o) : opt_(o), bus_(16u << 20), cpu_(bus_) { cpu_.log_writes = true; }

    // Returns an empty string, or what was wrong.
    std::string run(const Test& t, uint32_t flag_mask, bool is_hlt) {
        std::vector<uint8_t>& ram = bus_.ram();
        const uint32_t limit = uint32_t(ram.size());
        auto each = [&](Span s, auto f) {
            for (uint32_t k = 0, n = s.u32(0); k < n; k++) f(s.u32(4 + 5 * k) % limit, s.p[8 + 5 * k]);
        };
        cpu_.reset();
        cpu_.write_log.clear();
        each(t.in.ram, [&](uint32_t a, uint8_t v) { ram[a] = v; });
        const uint32_t* r = t.in.regs.v;
        for (int k = 0; k < 8; k++) cpu_.r[kGpr[k]] = r[R_GPR + k];
        for (int k = 0; k < 6; k++) cpu_.load_seg_real(kSeg[k], uint16_t(r[R_SEG + k]));
        cpu_.eip = r[R_EIP];
        cpu_.cr0 = r[R_CR0];
        cpu_.cr3 = r[R_CR3];
        cpu_.set_eflags(r[R_EFLAGS], kFlagBits);
        cpu_.dr[6] = r[R_DR6];
        cpu_.dr[7] = r[R_DR7];
        cpu_.last_vector = -1;
        const uint32_t start = cpu_.seg[emu::CS].base + cpu_.eip;
        cpu_.step();
        // A jump to itself or into itself runs the instruction's own bytes.
        for (int k = 0; k < 100 && !cpu_.halted && cpu_.seg[emu::CS].base + cpu_.eip - start < t.length; k++) cpu_.step();
        // The HLT that follows may already lie outside the segment.
        if (!cpu_.halted && cpu_.eip > cpu_.cs_limit) cpu_.step();

        std::string bad;
        // The instruction is followed by HLT, also at the target of a jump or an exception.
        if (!is_hlt || cpu_.last_vector >= 0) cpu_.eip++;
        uint32_t now[kRegs];
        now[R_CR0] = cpu_.cr0; now[R_CR3] = cpu_.cr3;
        for (int k = 0; k < 8; k++) now[R_GPR + k] = cpu_.r[kGpr[k]];
        for (int k = 0; k < 6; k++) now[R_SEG + k] = cpu_.seg[kSeg[k]].sel;
        now[R_EIP] = cpu_.eip; now[R_EFLAGS] = cpu_.get_eflags(); now[R_DR6] = cpu_.dr[6]; now[R_DR7] = cpu_.dr[7];
        for (int k = 0; k < kRegs; k++) {
            uint32_t want = t.out.regs.present >> k & 1 ? t.out.regs.v[k] : t.in.regs.v[k];
            uint32_t mask = k == R_EFLAGS ? kFlagBits & flag_mask : k >= R_SEG && k < R_EIP ? 0xFFFF : ~0u;
            if (t.out.mask.present >> k & 1 && !opt_.strict) mask &= t.out.mask.v[k];
            if ((now[k] ^ want) & mask) bad += std::string(" ") + kNames[k] + "=" + hex(now[k] & mask) + " want " + hex(want & mask);
        }
        if (t.exception != (cpu_.last_vector >= 0)) bad += t.exception ? " no exception" : " exception " + std::to_string(cpu_.last_vector);
        // Every byte in the final state must match, and nothing else may have changed.
        each(t.out.ram, [&](uint32_t a, uint8_t want) {
            uint8_t mask = 0xFF;
            if (t.exception && a == t.flag_address) mask = uint8_t(flag_mask);
            if (t.exception && a == t.flag_address + 1) mask = uint8_t(flag_mask >> 8);
            if ((ram[a] ^ want) & mask) bad += " [" + hex(a) + "]=" + hex(ram[a]) + " want " + hex(want);
            ram[a] = 0;
        });
        each(t.in.ram, [&](uint32_t a, uint8_t was) {
            if (ram[a] && ram[a] != was && std::find(cpu_.write_log.begin(), cpu_.write_log.end(), a) != cpu_.write_log.end())
                bad += " [" + hex(a) + "] changed to " + hex(ram[a]);
            ram[a] = 0;
        });
        for (uint32_t a : cpu_.write_log) {
            if (ram[a]) bad += " [" + hex(a) + "] written: " + hex(ram[a]);
            ram[a] = 0;
        }
        return bad;
    }

private:
    Options opt_;
    TestBus bus_;
    Cpu cpu_;
};

struct Result { std::string file; uint32_t run = 0, failed = 0, revoked = 0, exceptions = 0; std::string log; bool broken = false; };

std::vector<uint8_t> unzip(const std::string& path) {
    std::vector<uint8_t> out;
    FILE* f = popen(("gzip -dc '" + path + "'").c_str(), "r");
    if (!f) return out;
    for (size_t got = 1; got;) {
        const size_t at = out.size();
        out.resize(at + (1u << 20));
        got = fread(out.data() + at, 1, 1u << 20, f);
        out.resize(at + got);
    }
    if (pclose(f)) out.clear();
    return out;
}

Result run_file(Runner& runner, const std::string& dir, const std::string& name, const std::set<std::string>& revoked, const Options& opt) {
    Result res;
    res.file = name;
    const std::vector<uint8_t> data = unzip(dir + "/" + name + ".MOO.gz");
    std::string op = name;
    while (op.size() > 2 && (op.compare(0, 2, "66") == 0 || op.compare(0, 2, "67") == 0)) op = op.substr(2);
    uint32_t mask = ~0u, declared = 0, seen = 0;
    bool has_mask = false;
    chunks(Span{data.data(), data.size()}, [&](const std::string& type, Span body) {
        if (type == "MOO ") declared = body.u32(4);
        if (type == "RM32") {
            Regs m;
            m.load(body);
            if (m.present >> R_EFLAGS & 1) { mask = m.v[R_EFLAGS]; has_mask = true; }
        }
        if (type != "TEST") return;
        seen++;
        Test t;
        t.index = body.u32(0);
        if (t.index % uint32_t(opt.every)) return;
        auto state = [](State& s, Span b) {
            chunks(b, [&](const std::string& k, Span c) {
                if (k == "RG32") s.regs.load(c);
                if (k == "RM32") s.mask.load(c);
                if (k == "RAM ") s.ram = c;
            });
        };
        chunks(Span{body.p + 4, body.n - 4}, [&](const std::string& k, Span c) {
            if (k == "NAME") t.name.assign(reinterpret_cast<const char*>(c.p + 4), c.n - 4);
            if (k == "BYTS") t.length = uint32_t(c.n) - 5;
            if (k == "BYTS") for (size_t n = 4; n < c.n; n++) t.bytes += (c.p[n] < 16 ? "0" : "") + hex(c.p[n]) + " ";
            if (k == "INIT") state(t.in, c);
            if (k == "FINA") state(t.out, c);
            if (k == "EXCP") { t.exception = true; Span s{c.p + 1, c.n - 1}; t.flag_address = s.u32(0); }
            if (k == "HASH") for (size_t n = 0; n < c.n; n++) t.hash += (c.p[n] < 16 ? "0" : "") + hex(c.p[n]);
        });
        if (revoked.count(t.hash)) { res.revoked++; return; }
        const uint32_t flag_mask = opt.strict ? ~0u : has_mask ? mask : extra_mask(op);
        const std::string bad = runner.run(t, flag_mask, op == "F4");
        res.run++;
        res.exceptions += t.exception;
        if (!bad.empty() && int(res.failed++) < opt.verbose) {
            res.log += "  " + name + " #" + std::to_string(t.index) + " " + t.name + " [" + t.bytes + "] exc=" + (t.exception ? "yes" : "no") + ":" + bad + "\n    in:";
            for (int k = R_GPR; k <= R_EFLAGS; k++) res.log += std::string(" ") + kNames[k] + "=" + hex(t.in.regs.v[k]);
            res.log += "\n";
        }
    });
    res.broken = seen == 0 || seen != declared;
    return res;
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    int threads = int(std::max(1u, std::thread::hardware_concurrency()));
    std::string root;
    std::vector<std::string> files;
    for (int k = 1; k < argc; k++) {
        const std::string a = argv[k];
        if (a == "-s") opt.strict = true;
        else if (a == "-t" && k + 1 < argc) threads = std::max(1, std::atoi(argv[++k]));
        else if (a == "-n" && k + 1 < argc) opt.every = std::max(1, std::atoi(argv[++k]));
        else if (a == "-v" && k + 1 < argc) opt.verbose = std::atoi(argv[++k]);
        else if (root.empty()) root = a;
        else files.push_back(a);
    }
    const std::string dir = root + "/v1_ex_real_mode";
    std::error_code ec;
    std::vector<std::pair<uintmax_t, std::string>> work;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        std::string n = e.path().filename().string();
        if (n.size() < 8 || n.substr(n.size() - 7) != ".MOO.gz") continue;
        n.resize(n.size() - 7);
        if (files.empty() || std::find(files.begin(), files.end(), n) != files.end()) work.push_back({e.file_size(), n});
    }
    if (work.empty()) { std::fprintf(stderr, "no tests in %s\n", dir.c_str()); return 2; }
    std::sort(work.rbegin(), work.rend());
    std::set<std::string> revoked;
    std::ifstream list(root + "/revocation_list.txt");
    for (std::string line; std::getline(list, line);) {
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
        if (line.size() == 40) revoked.insert(line);
    }

    std::atomic<size_t> next{0};
    std::mutex lock;
    std::vector<Result> results;
    std::vector<std::thread> pool;
    for (int n = 0; n < threads; n++)
        pool.emplace_back([&] {
            Runner runner(opt);
            for (size_t k; (k = next++) < work.size();) {
                Result r = run_file(runner, dir, work[k].second, revoked, opt);
                std::lock_guard<std::mutex> g(lock);
                results.push_back(std::move(r));
            }
        });
    for (auto& t : pool) t.join();

    std::sort(results.begin(), results.end(), [](const Result& a, const Result& b) { return a.file < b.file; });
    uint64_t run = 0, failed = 0, skipped = 0, exceptions = 0, bad_files = 0, broken = 0;
    for (const Result& r : results) {
        run += r.run; failed += r.failed; skipped += r.revoked; exceptions += r.exceptions;
        if (r.broken) { broken++; std::printf("CANNOT READ %s\n", r.file.c_str()); }
        if (r.failed) { bad_files++; std::printf("FAIL %-10s %u of %u\n%s", r.file.c_str(), r.failed, r.run, r.log.c_str()); }
    }
    std::printf("%zu files, %llu tests (%llu with an exception): %llu failed in %llu files, %llu revoked, %llu files unreadable\n", results.size(),
                (unsigned long long)run, (unsigned long long)exceptions, (unsigned long long)failed, (unsigned long long)bad_files,
                (unsigned long long)skipped, (unsigned long long)broken);
    return failed || broken ? 1 : 0;
}
