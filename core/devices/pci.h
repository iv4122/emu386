// PCI bus 0 with the i440FX host bridge and the PIIX3 bridge to the ISA devices.
#pragma once
#include <cstdint>

#include "device.h"

namespace emu {

class PciDevice {
public:
    virtual ~PciDevice() = default;
    uint8_t reg[256] = {};
    uint8_t writable[256] = {};  // which bits the guest can change
    uint16_t get16(int at) const { return uint16_t(reg[at] | reg[at + 1] << 8); }
    uint32_t get32(int at) const { return get16(at) | uint32_t(get16(at + 2)) << 16; }
    virtual void changed(int at) { (void)at; }

protected:
    void identify(uint16_t vendor, uint16_t device, uint32_t class_code, uint8_t revision);
    void set(int at, uint32_t v, int size) { for (int n = 0; n < size; n++) reg[at + n] = uint8_t(v >> (8 * n)); }
    void allow(int at, uint32_t bits, int size) { for (int n = 0; n < size; n++) writable[at + n] = uint8_t(bits >> (8 * n)); }
};

class Pci : public IoDevice {
public:
    explicit Pci(Machine& m);
    void reset();
    void state(StateIo& s);
    void attach(int slot, int function, PciDevice* d) { devices_[slot * 8 + function] = d; }
    void set_irq(int slot, int pin, bool level);  // pin 0 = INTA#
    void set_system_irq(bool level) { system_irq_ = level; route(); }  // ACPI: always interrupt 9, which cards on the bus may use too
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    bool wide(uint16_t port) const override { return port == 0xCF8; }

private:
    struct HostBridge : PciDevice {
        Machine& m;
        explicit HostBridge(Machine& machine);
        void reset();
        void changed(int at) override;
    };
    struct IsaBridge : PciDevice {
        Pci& bus;
        explicit IsaBridge(Pci& p);
        void reset();
        void changed(int) override { bus.route(); }
    };
    void route();
    Machine& m_;
    HostBridge host_;
    IsaBridge isa_;
    PciDevice* devices_[256] = {};
    uint32_t address_ = 0;
    uint8_t reset_control_ = 0;
    uint32_t lines_[4] = {};     // one bit per slot for each of the four interrupt lines
    uint16_t raised_ = 0;        // interrupts currently raised at the PIC
    bool system_irq_ = false;    // belongs to the state of the power management
};

}  // namespace emu
