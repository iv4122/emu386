// Power management function of the PIIX4 chip: the registers that ACPI needs. Only in PCs with the `nt` profile.
#pragma once
#include "../machine/clock.h"
#include "pci.h"

namespace emu {

class PowerManagement : public IoDevice, public PciDevice {
public:
    explicit PowerManagement(Machine& m);
    void reset();
    void state(StateIo& s);
    void press_button();  // the power button of the PC: asks the system to shut down
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    bool wide(uint16_t) const override { return true; }
    void changed(int at) override;

    enum : uint16_t { kPorts = 0x0600, kCommand = 0xB2 };  // where the BIOS puts the registers, as the ACPI tables say; command port
    enum : uint8_t { kEnable = 0xF1, kDisable = 0xF0 };    // commands that hand the registers over to the system and back

private:
    enum : uint16_t { TIMER = 1, GLOBAL = 1 << 5, BUTTON = 1 << 8, CLOCK = 1 << 10, EVENTS = TIMER | GLOBAL | BUTTON | CLOCK };  // status and enable register
    enum : uint8_t { FOR_ACPI = 1 };                       // control register: events make an interrupt for the system
    uint64_t ticks() const;
    void plan();                                           // the next change of the highest bit of the timer
    void update_irq();
    Machine& m_;
    Timer timer_;
    uint8_t regs_[64] = {};
    uint16_t base_ = 0;
    uint8_t command_ = 0;
};

}  // namespace emu
