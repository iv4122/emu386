// 8254 timer with its three channels, and port 61h (speaker gate, refresh bit).
#pragma once
#include "../machine/clock.h"
#include "device.h"

namespace emu {

class Pit : public IoDevice {
public:
    static constexpr uint64_t kHz = 1193182;
    explicit Pit(Machine& m);
    void reset();
    void state(StateIo& s);
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    void speaker(uint64_t first, int count, int32_t* to) const;  // adds samples, see Audio

private:
    struct Channel {
        uint32_t count = 0x10000;     // programmed value, 1 to 65536
        uint64_t start = 0;           // tick at which counting began
        uint64_t stopped_at = 0;      // ticks counted when the gate went low
        uint16_t latch = 0;
        uint8_t status = 0, mode = 3, access = 3, low = 0;
        bool bcd = false, gate = true, loaded = false;
        bool latched = false, status_latched = false, read_high = false, write_high = false;
    } ch_[3];
    uint64_t ticks() const;
    uint64_t elapsed(const Channel& c) const;
    uint32_t value(const Channel& c) const;
    bool output(const Channel& c) const;
    void load(int n, uint16_t v);
    void set_gate(Channel& c, bool gate);
    void schedule();
    Machine& m_;
    uint8_t port61_ = 0;
    Timer irq_;
    uint64_t next_tick_ = 0;
};

}  // namespace emu
