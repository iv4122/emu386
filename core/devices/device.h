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
};

}  // namespace emu
