// Runs a test386.asm ROM. It reports its progress on port 190h: FFh = everything passed, HLT earlier = that test failed.
// run_test386 ROM MODEL(3 or 5) LAST(hex) RESULTS: stops successfully at test LAST. The results that the ROM prints on
// port E9h go to a file, to be compared with the reference.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "cpu/cpu.h"

using namespace emu;

namespace {
struct Machine : Bus, Cpu {
    int post = -1, last = 0xFF;
    bool ended = false;
    std::string text;
    explicit Machine(Model model) : Bus(4u << 20), Cpu(static_cast<Bus&>(*this), model) {}
    uint8_t* page(uint32_t phys, bool write) override {
        if (phys >= 0xE0000 && phys < 0x100000 && write) return nullptr;
        return phys < ram().size() ? ram().data() + phys : phys >= 0xFFFE0000 ? ram().data() + (phys & 0xFFFFF) : nullptr;
    }
    void io_write(uint16_t port, uint32_t v, int) override {
        if (port == 0xE9) text += char(v);
        if (port != 0x190) return;
        post = int(v & 0xFF);
        if (post == last) { ended = true; stop(); }
    }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) { std::puts("usage: run_test386 ROM MODEL LAST RESULTS"); return 2; }
    std::ifstream f(argv[1], std::ios::binary);
    const std::string rom((std::istreambuf_iterator<char>(f)), {});
    if (rom.size() != 0x20000) { std::puts("the ROM must have 128 KB"); return 2; }
    Machine m(std::atoi(argv[2]) == 3 ? Model::I386 : Model::Pentium);
    m.last = int(std::strtol(argv[3], nullptr, 16));
    std::memcpy(m.ram().data() + 0xE0000, rom.data(), rom.size());
    uint64_t n = 0;
    while (!m.ended && !m.halted && !m.shutdown && n < 2000000000) n += m.run(1000000);
    std::ofstream(argv[4], std::ios::binary) << m.text;
    std::printf("model %s: test %02X, %s after %llu instructions\n", argv[2], m.post, m.ended ? "passed" : "FAILED", (unsigned long long)n);
    if (!m.ended) std::printf("  at %04X:%08X, last exception %d, EAX %08X EBX %08X ECX %08X EDX %08X ESP %08X CR2 %08X\n", m.seg[CS].sel, m.eip, m.last_vector, m.r[EAX], m.r[EBX], m.r[ECX], m.r[EDX], m.r[ESP], m.cr2);
    return m.ended ? 0 : 1;
}
