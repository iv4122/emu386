// MC146818 clock and its battery-backed memory (CMOS).
#pragma once
#include "../machine/clock.h"
#include "device.h"

namespace emu {

class Rtc : public IoDevice {
public:
    explicit Rtc(Machine& m);
    void reset();
    void state(StateIo& s);
    void set_cmos(int at, uint8_t v) { ram_[at] = v; }
    uint8_t cmos(int at) const { return ram_[at]; }
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;

private:
    uint8_t encode(int v) const;
    int decode(uint8_t v) const;
    uint64_t period() const;      // of the periodic interrupt in ns, 0 if off
    void load_time();             // clock -> registers
    void store_time();            // registers -> clock
    uint8_t flags(uint64_t from, uint64_t to);  // what happened in that time, as bits of register C
    void schedule();
    void raise();
    Machine& m_;
    uint8_t ram_[128] = {};
    uint8_t index_ = 0, pending_ = 0;
    int64_t offset_ = 0;          // seconds since 1970 when the guest clock is at 0
    uint64_t seen_ = 0;           // flags are worked out up to this time
    Timer timer_;
};

}  // namespace emu
