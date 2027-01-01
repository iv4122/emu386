#pragma once
#include <cstdint>

#include "../util/state.h"

namespace emu {

class Machine;

class IoDevice {
public:
    virtual ~IoDevice() = default;
    // Accesses wider than a byte are split into bytes unless wide() says otherwise.
    virtual uint32_t io_read(uint16_t port, int size) = 0;
    virtual void io_write(uint16_t port, uint32_t value, int size) = 0;
    virtual bool wide(uint16_t port) const { (void)port; return false; }
    // See Bus
    virtual uint32_t io_read_block(uint16_t port, uint8_t* to, uint32_t count, int size) { (void)port; (void)to; (void)count; (void)size; return 0; }
    virtual uint32_t io_write_block(uint16_t port, const uint8_t* from, uint32_t count, int size) { (void)port; (void)from; (void)count; (void)size; return 0; }
};

}  // namespace emu
