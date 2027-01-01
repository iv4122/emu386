// The ACPI tables of a PC with the `nt` profile. The BIOS puts them into memory: it gets the tables, and a list of what depends on
// where they are. The hardware that they describe is in devices/power.cpp, the list of devices in dsdt.asl.
#include <cstring>

#include "machine.h"

namespace emu {
namespace {

constexpr uint8_t kDevices[] = {
#include "dsdt.inc"
};
const char* const kTables = "etc/acpi/tables";
const char* const kPointer = "etc/acpi/rsdp";

struct Bytes {
    std::vector<uint8_t> b;
    void put(size_t at, uint32_t v, int size) { for (int n = 0; n < size; n++) b[at + size_t(n)] = uint8_t(v >> 8 * n); }
    void text(size_t at, const char* t, size_t size) { for (size_t n = 0; n < size; n++) b[at + n] = uint8_t(*t ? *t++ : 0); }
    size_t add(size_t size, size_t align) { const size_t at = (b.size() + align - 1) / align * align; b.resize(at + size); return at; }
    size_t table(const char* name, size_t size, uint8_t revision) {
        const size_t at = add(size, 16);
        text(at, name, 4);
        put(at + 4, uint32_t(size), 4);
        put(at + 8, revision, 1);
        text(at + 10, "EMU386", 6);
        text(at + 16, "EMU386NT", 8);
        put(at + 24, 1, 4);
        text(at + 28, "E386", 4);
        put(at + 32, 1, 4);
        return at;
    }
};

// The list for the BIOS: entries of 128 bytes
struct Script : Bytes {
    size_t entry(uint32_t command, const char* file) {
        const size_t at = add(128, 1);
        put(at, command, 4);
        text(at + 4, file, 56);
        return at;
    }
    void place(const char* file, uint32_t align, bool low) {  // low: below 1 MB, where systems look for it
        const size_t at = entry(1, file);
        put(at + 60, align, 4);
        put(at + 64, low ? 2 : 1, 1);
    }
    void pointer(const char* file, size_t offset) {  // what is there is a position in the tables, and becomes an address
        const size_t at = entry(2, file);
        text(at + 60, kTables, 56);
        put(at + 116, uint32_t(offset), 4);
        put(at + 120, 4, 1);
    }
    void checksum(const char* file, size_t offset, size_t start, size_t length) {
        const size_t at = entry(3, file);
        put(at + 60, uint32_t(offset), 4);
        put(at + 64, uint32_t(start), 4);
        put(at + 68, uint32_t(length), 4);
    }
};

}  // namespace

void Machine::add_acpi_tables() {
    Bytes t;
    const size_t shared = t.add(64, 64);  // FACS
    t.text(shared, "FACS", 4);
    t.put(shared + 4, 64, 4);
    const size_t devices = t.add(sizeof kDevices, 16);
    std::memcpy(&t.b[devices], kDevices, sizeof kDevices);

    constexpr uint32_t kPorts = PowerManagement::kPorts;
    const size_t fixed = t.table("FACP", 116, 1);
    const auto field = [&](size_t at, uint32_t v, int size) { t.put(fixed + at, v, size); };
    field(36, uint32_t(shared), 4);
    field(40, uint32_t(devices), 4);
    field(46, 9, 2);                             // the interrupt
    field(48, PowerManagement::kCommand, 4);
    field(52, PowerManagement::kEnable, 1);
    field(53, PowerManagement::kDisable, 1);
    field(56, kPorts, 4);                        // events: 4 bytes
    field(64, kPorts + 4, 4);                    // control: 2
    field(76, kPorts + 8, 4);                    // timer: 4
    field(80, kPorts + 0x0C, 4);                 // general events: 4
    field(88, 0x04000204, 4);
    field(92, 4, 1);
    field(96, 0x0FFF0FFF, 4);                    // no C2 and C3
    field(108, 0x32, 1);                         // the century, in the memory of the clock
    field(112, 1 | 1 << 2 | 1 << 5 | 1 << 6, 4);  // WBINVD and HLT work, no sleep button, the clock can't wake the PC

    const size_t root = t.table("RSDT", 40, 1);
    t.put(root + 36, uint32_t(fixed), 4);

    Bytes p;
    p.add(20, 1);
    p.text(0, "RSD PTR ", 8);
    p.text(9, "EMU386", 6);
    p.put(16, uint32_t(root), 4);

    Script s;
    s.place(kTables, 64, false);
    s.place(kPointer, 16, true);
    for (size_t at : {fixed + 36, fixed + 40, root + 36}) s.pointer(kTables, at);
    s.pointer(kPointer, 16);
    s.checksum(kTables, fixed + 9, fixed, 116);
    s.checksum(kTables, root + 9, root, 40);
    s.checksum(kPointer, 8, 0, 20);

    fw_cfg.add_file(kTables, t.b);
    fw_cfg.add_file(kPointer, p.b);
    fw_cfg.add_file("etc/table-loader", s.b);
}

}  // namespace emu
