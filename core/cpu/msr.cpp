// Model-specific registers: RDMSR and WRMSR.
#include "cpu.h"

namespace emu {
namespace {

enum : uint32_t { MC_ADDRESS = 0, MC_TYPE = 1, TR12 = 0x0E, TSC = 0x10, EVENTS = 0x11, COUNTER0 = 0x12, COUNTER1 = 0x13 };

// The Pentium III. Almost all of them only keep what was written: nothing here has caches, performance counters or hardware errors.
struct Msr { uint32_t number; uint64_t initial, writable; };
constexpr uint64_t ALL = ~0ull;
enum Writing : uint64_t { IGNORED = 0, REFUSED = 1ull << 63 };  // instead of the bits that can be written
constexpr Msr kList[] = {
    {0x17, 1ull << 52, REFUSED},        // kind of socket: FC-PGA
    {0x1B, 0, IGNORED},                 // address of the local APIC, which is switched off
    {0x2A, 0x00080000, 0x1F},           // hardware configuration: 100 MHz bus, times 5
    {0x33, 0, ALL},                     // test control
    {0x79, 0, IGNORED},                 // microcode update. There is none to replace, and the version is the newest one already
    {0x88, 0, ALL}, {0x89, 0, ALL}, {0x8A, 0, ALL}, {0x8B, 8ull << 32, IGNORED},
    {0xC1, 0, ALL}, {0xC2, 0, ALL},     // performance counters
    {0xFE, 0x508, REFUSED},             // MTRRs: 8 ranges, fixed ranges, write combining
    {0x116, 0, ALL}, {0x118, 0, ALL}, {0x119, 1 << 21, 1 << 21}, {0x11A, 0, ALL}, {0x11B, 0, ALL}, {0x11E, 0x0134052B, ALL},  // second-level cache
    {0x174, 0, 0xFFFFFFFF}, {0x175, 0, 0xFFFFFFFF}, {0x176, 0, 0xFFFFFFFF},  // SYSENTER: CS ESP EIP
    {0x179, 0x105, REFUSED}, {0x17A, 0, IGNORED}, {0x17B, ALL, ALL},         // machine check: 5 banks
    {0x186, 0, ALL}, {0x187, 0, ALL},                                        // what the performance counters count
    {0x1D9, 0, 0xFF}, {0x1DB, 0, IGNORED}, {0x1DC, 0, IGNORED}, {0x1DD, 0, IGNORED}, {0x1DE, 0, IGNORED}, {0x1E0, 0, ALL},
    {0x200, 0, ALL}, {0x201, 0, ALL}, {0x202, 0, ALL}, {0x203, 0, ALL}, {0x204, 0, ALL}, {0x205, 0, ALL}, {0x206, 0, ALL}, {0x207, 0, ALL},
    {0x208, 0, ALL}, {0x209, 0, ALL}, {0x20A, 0, ALL}, {0x20B, 0, ALL}, {0x20C, 0, ALL}, {0x20D, 0, ALL}, {0x20E, 0, ALL}, {0x20F, 0, ALL},
    {0x250, 0, ALL}, {0x258, 0, ALL}, {0x259, 0, ALL},
    {0x268, 0, ALL}, {0x269, 0, ALL}, {0x26A, 0, ALL}, {0x26B, 0, ALL}, {0x26C, 0, ALL}, {0x26D, 0, ALL}, {0x26E, 0, ALL}, {0x26F, 0, ALL},
    {0x277, 0x0007040600070406, ALL},   // PAT
    {0x2FF, 0, 0xCFF},
    // Machine check banks: control, status, address, details
    {0x400, 0, ALL}, {0x401, 0, IGNORED}, {0x402, 0, IGNORED}, {0x403, 0, IGNORED}, {0x404, 0, ALL}, {0x405, 0, IGNORED}, {0x406, 0, IGNORED}, {0x407, 0, IGNORED},
    {0x408, 0, ALL}, {0x409, 0, IGNORED}, {0x40A, 0, IGNORED}, {0x40B, 0, IGNORED}, {0x40C, 0, ALL}, {0x40D, 0, IGNORED}, {0x40E, 0, IGNORED}, {0x40F, 0, IGNORED},
    {0x410, 0, ALL}, {0x411, 0, IGNORED}, {0x412, 0, IGNORED}, {0x413, 0, IGNORED},
};
constexpr int kCount = int(std::size(kList));
static_assert(kCount <= Cpu::kMsrs);
constexpr int find(uint32_t number) {
    for (int n = 0; n < kCount; n++) if (kList[n].number == number) return n;
    return -1;
}

}  // namespace

void Cpu::reset_msrs() { for (int n = 0; n < kCount; n++) msr[n] = model >= Model::PentiumIII ? kList[n].initial : 0; }
uint64_t Cpu::msr_value(uint32_t number) const { return msr[find(number)]; }

bool Cpu::read_msr(uint32_t number, uint64_t& value) {
    if (number == MC_ADDRESS || number == MC_TYPE) { value = 0; return true; }
    if (number == TSC) { value = tsc() + tsc_offset; return true; }
    if (model >= Model::PentiumIII) {
        const int n = find(number);
        if (n >= 0) value = msr[n];
        return n >= 0;
    }
    switch (number) {
        case TR12: value = msr_tr12; return true;
        case EVENTS: value = msr_events; return true;
        case COUNTER0: case COUNTER1: value = counter[number - COUNTER0]; return true;
        default: return false;
    }
}

bool Cpu::write_msr(uint32_t number, uint64_t value) {
    if (number == MC_ADDRESS || number == MC_TYPE) return true;
    if (number == TSC) { tsc_offset = (model >= Model::PentiumIII ? uint32_t(value) : value) - tsc(); return true; }  // the Pentium III clears the upper half
    if (model >= Model::PentiumIII) {
        const int n = find(number);
        if (n < 0 || kList[n].writable == REFUSED) return false;
        msr[n] = (msr[n] & ~kList[n].writable) | (value & kList[n].writable);
        return true;
    }
    switch (number) {
        case TR12: msr_tr12 = uint32_t(value); return true;
        case EVENTS: msr_events = uint32_t(value); return true;
        case COUNTER0: case COUNTER1: counter[number - COUNTER0] = value; return true;
        default: return false;
    }
}

}  // namespace emu
