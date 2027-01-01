#include "../machine/machine.h"

#include <cstring>

namespace emu {

void PciDevice::identify(uint16_t vendor, uint16_t device, uint32_t class_code, uint8_t revision) {
    set(0x00, vendor, 2);
    set(0x02, device, 2);
    set(0x08, revision, 1);
    set(0x09, class_code, 3);
    // SeaBIOS recognises an emulated machine by these subsystem numbers.
    set(0x2C, 0x1AF4, 2);
    set(0x2E, 0x1100, 2);
    allow(0x04, 0x0107, 2);
    allow(0x3C, 0xFF, 1);
}

// --- host bridge: decides what the area C0000-FFFFF contains

Pci::HostBridge::HostBridge(Machine& machine) : m(machine) {
    identify(0x8086, 0x1237, 0x060000, 2);
    std::memset(writable + 0x50, 0xFF, 0x30);
}

void Pci::HostBridge::reset() {
    set(0x04, 0x0006, 2);
    set(0x06, 0x0280, 2);
    std::memset(reg + 0x50, 0, 0x30);
    set(0x72, 0x02, 1);
    for (int at = 0x59; at <= 0x5F; at++) changed(at);
}

void Pci::HostBridge::changed(int at) {
    if (at < 0x59 || at > 0x5F) return;
    auto shadow = [&](int block, int bits) { m.set_shadow(block, bits & 1, bits & 2); };
    if (at == 0x59) for (int n = 12; n < 16; n++) shadow(n, reg[at] >> 4);
    else {
        shadow((at - 0x5A) * 2, reg[at]);
        shadow((at - 0x5A) * 2 + 1, reg[at] >> 4);
    }
}

// --- ISA bridge: decides which interrupts the four PCI interrupt lines become

Pci::IsaBridge::IsaBridge(Pci& p) : bus(p) {
    identify(0x8086, 0x7000, 0x060100, 0);
    set(0x0E, 0x80, 1);  // has more functions
    std::memset(writable + 0x40, 0xFF, 0x70);
}

void Pci::IsaBridge::reset() {
    set(0x04, 0x0007, 2);
    set(0x06, 0x0200, 2);
    std::memset(reg + 0x40, 0, 0x70);
    set(0x4C, 0x4D, 1);
    set(0x4E, 0x03, 1);
    set(0x60, 0x80808080, 4);  // not connected
}

// --- bus

Pci::Pci(Machine& m) : m_(m), host_(m), isa_(*this) {
    m.map_io(this, 0xCF8, 8);
    attach(0, 0, &host_);
    attach(1, 0, &isa_);
}

void Pci::reset() {
    address_ = 0;
    reset_control_ = 0;
    std::memset(lines_, 0, sizeof lines_);
    system_irq_ = false;
    host_.reset();
    isa_.reset();
    route();
}

void Pci::set_irq(int slot, int pin, bool level) {
    uint32_t& line = lines_[(slot + pin - 1) & 3];
    line = level ? line | 1u << slot : line & ~(1u << slot);
    route();
}

void Pci::route() {
    uint16_t wanted = system_irq_ ? 1 << 9 : 0;
    for (int n = 0; n < 4; n++)
        if (const uint8_t to = isa_.reg[0x60 + n]; lines_[n] && to < 16) wanted |= uint16_t(1 << to);
    for (int irq = 0; irq < 16; irq++)
        if ((wanted ^ raised_) >> irq & 1) m_.pic.set(irq, wanted >> irq & 1);
    raised_ = wanted;
}

uint32_t Pci::io_read(uint16_t port, int size) {
    if (port < 0xCFC) return size == 4 ? address_ : port == 0xCF9 ? reset_control_ : 0xFF;
    const PciDevice* d = address_ >> 31 && !(address_ >> 16 & 0xFF) ? devices_[address_ >> 8 & 0xFF] : nullptr;
    return d ? d->reg[(address_ & 0xFC) + (port & 3)] : 0xFF;
}

void Pci::io_write(uint16_t port, uint32_t value, int size) {
    if (port < 0xCFC) {
        if (size == 4) address_ = value & 0x80FFFFFC;
        else if (port == 0xCF9 || (port == 0xCF8 && size == 2)) {
            const uint8_t v = uint8_t(port == 0xCF9 ? value : value >> 8), old = reset_control_;
            reset_control_ = v & 6;
            if (v & 4 && !(old & 4)) m_.request_reset();
        }
        return;
    }
    PciDevice* d = address_ >> 31 && !(address_ >> 16 & 0xFF) ? devices_[address_ >> 8 & 0xFF] : nullptr;
    if (!d) return;
    const int at = int(address_ & 0xFC) + (port & 3);
    const uint8_t v = uint8_t((d->reg[at] & ~d->writable[at]) | (value & d->writable[at]));
    if (v == d->reg[at]) return;
    d->reg[at] = v;
    d->changed(at);
}

// --- save states

void Pci::state(StateIo& s) {
    s(host_.reg, isa_.reg, address_, reset_control_, lines_, raised_);
    if (s.loading)
        for (int at = 0x59; at <= 0x5F; at++) host_.changed(at);
}

}  // namespace emu
