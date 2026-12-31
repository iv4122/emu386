// Two 8259A interrupt controllers, the second connected to input 2 of the first.
#pragma once
#include "device.h"

namespace emu {

class Pic : public IoDevice {
public:
    explicit Pic(Machine& m);
    void reset();
    void state(StateIo& s);
    void set(int irq, bool level);
    void pulse(int irq) { set(irq, true); set(irq, false); }
    int ack();  // the CPU accepts an interrupt: returns its vector
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;

private:
    struct Chip {
        uint8_t requests = 0, in_service = 0, mask = 0, lines = 0;
        uint8_t level_triggered = 0;   // ELCR register
        uint8_t base = 0;              // first vector
        uint8_t lowest = 7;            // input with the lowest priority
        uint8_t init_step = 0;
        bool needs_icw4 = false, single = false, auto_eoi = false, rotate_on_auto_eoi = false;
        bool special_mask = false, fully_nested_special = false, poll = false, read_in_service = false;
        int first(uint8_t bits) const;
        int pending(bool master) const;
        void set(int n, bool level);
        void ack(int n);
        void command(uint8_t v);
        void data(uint8_t v);
    } chip_[2];
    void update();
    Machine& m_;
};

}  // namespace emu
