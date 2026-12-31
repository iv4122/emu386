// Two 8237A DMA controllers. Channels 0-3 move bytes, 5-7 move words.
#pragma once
#include <cstddef>

#include "device.h"

namespace emu {

class Dma : public IoDevice {
public:
    explicit Dma(Machine& m);
    void reset();
    void state(StateIo& s);
    // Called by a device. Moves up to `size` bytes and returns how many; `done` tells that the count ran out.
    size_t to_memory(int channel, const uint8_t* data, size_t size, bool& done) { return move(channel, const_cast<uint8_t*>(data), size, true, done); }
    size_t from_memory(int channel, uint8_t* data, size_t size, bool& done) { return move(channel, data, size, false, done); }
    bool enabled(int channel) const { return !(chip_[channel >> 2].mask >> (channel & 3) & 1); }
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;

private:
    struct Channel { uint16_t base_address = 0, base_count = 0, address = 0, count = 0; uint8_t mode = 0; };
    struct Chip { Channel ch[4]; uint8_t mask = 0xF, status = 0, command = 0; bool high = false; } chip_[2];
    uint8_t page_[16] = {};
    size_t move(int channel, uint8_t* data, size_t size, bool to_memory, bool& done);
    Machine& m_;
};

}  // namespace emu
