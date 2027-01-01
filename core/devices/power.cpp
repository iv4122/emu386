#include <cstring>

#include "../machine/machine.h"

namespace emu {
namespace {
constexpr int kSlot = 1, kFunction = 3, kBytes = 64;
enum Register { STATUS = 0, ENABLE = 2, CONTROL = 4, COUNT = 8, GENERAL_STATUS = 0x0C, GENERAL_ENABLE = 0x0E };
constexpr uint64_t kHertz = 3579545, kHalf = 1ull << 23;  // a counter with 24 bits
}

PowerManagement::PowerManagement(Machine& m) : m_(m) {
    identify(0x8086, 0x7113, 0x068000, 3);
    set(0x3D, 1, 1);
    allow(0x40, 0xFFC0, 4);
    allow(0x80, 1, 1);
    m.pci.attach(kSlot, kFunction, this);
    m.map_io(this, kCommand, 2);
    timer_.fire = [this] { regs_[STATUS] |= TIMER; update_irq(); plan(); };
    m.clock.add(timer_);
}

void PowerManagement::reset() {
    set(0x04, 0, 2);
    set(0x06, 0x0280, 2);
    set(0x40, 1, 4);
    set(0x80, 0, 1);
    changed(0x80);
    std::memset(regs_, 0, sizeof regs_);
    command_ = 0;
    update_irq();
    plan();
}

void PowerManagement::changed(int at) {
    if (at != 0x80 && (at < 0x40 || at > 0x43)) return;
    const uint16_t base = reg[0x80] & 1 ? uint16_t(get32(0x40) & 0xFFC0) : 0;
    if (base == base_) return;
    if (base_) m_.map_io(nullptr, base_, kBytes);
    base_ = base;
    if (base_) m_.map_io(this, base_, kBytes);
}

uint64_t PowerManagement::ticks() const { return uint64_t(static_cast<unsigned __int128>(m_.clock.now_ps()) * kHertz / 1000000000000); }
void PowerManagement::plan() {
    const uint64_t at = (ticks() / kHalf + 1) * kHalf;
    m_.clock.at(timer_, uint64_t(static_cast<unsigned __int128>(at) * 1000000000 / kHertz) + 1);
}

void PowerManagement::update_irq() {
    const auto pair = [&](int at) { return uint16_t(regs_[at] | regs_[at + 1] << 8); };
    const bool event = pair(STATUS) & pair(ENABLE) & EVENTS, general = pair(GENERAL_STATUS) & pair(GENERAL_ENABLE);
    m_.pci.set_system_irq((event || general) && regs_[CONTROL] & FOR_ACPI);
}

void PowerManagement::press_button() {
    regs_[STATUS + 1] |= BUTTON >> 8;
    update_irq();
}

uint32_t PowerManagement::io_read(uint16_t port, int size) {
    if (port - kCommand < 2u) return port == kCommand ? command_ : 0;
    const int at = port - base_;
    uint32_t v = 0;
    const uint32_t count = uint32_t(ticks() & 0xFFFFFF);
    for (int n = 0; n < size && at + n < kBytes; n++) v |= uint32_t((at + n) >> 2 == COUNT >> 2 ? count >> 8 * (at + n & 3) & 0xFF : regs_[at + n]) << 8 * n;
    return v;
}

void PowerManagement::io_write(uint16_t port, uint32_t value, int size) {
    if (port - kCommand < 2u) {  // on a real PC the BIOS does this, in system management mode
        if (port != kCommand) return;
        command_ = uint8_t(value);
        if (command_ == kEnable) regs_[CONTROL] |= FOR_ACPI;
        if (command_ == kDisable) regs_[CONTROL] &= uint8_t(~FOR_ACPI);
        return update_irq();
    }
    const int first = port - base_;
    for (int n = 0; n < size && first + n < kBytes; n++) {
        const int at = first + n;
        const uint8_t v = uint8_t(value >> 8 * n);
        switch (at) {
            case STATUS: case STATUS + 1: case GENERAL_STATUS: case GENERAL_STATUS + 1: regs_[at] &= uint8_t(~v); break;  // a 1 clears
            case ENABLE: case ENABLE + 1: regs_[at] = v & uint8_t(EVENTS >> 8 * (at - ENABLE)); break;
            case CONTROL: regs_[at] = v & 3; break;
            case CONTROL + 1:
                regs_[at] = v & 0x1C;
                if (v & 0x20 && !(v & 0x1C)) m_.switch_off();  // the other kinds of sleep do not exist here
                break;
            case GENERAL_ENABLE: case GENERAL_ENABLE + 1: regs_[at] = v; break;
            default: break;
        }
    }
    update_irq();
}

void PowerManagement::state(StateIo& s) {
    s(reg, regs_, command_, timer_.when);
    if (!s.loading) return;
    changed(0x80);
    update_irq();
}

}  // namespace emu
