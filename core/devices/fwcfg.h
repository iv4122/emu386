// The configuration channel SeaBIOS reads on emulated machines: numbered items and named files behind two ports.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "device.h"

namespace emu {

class FwCfg : public IoDevice {
public:
    explicit FwCfg(Machine& m);
    void reset() { selected_ = nullptr; at_ = 0; }
    void state(StateIo& s);
    void add_file(const std::string& name, std::vector<uint8_t> data);
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    bool wide(uint16_t port) const override { return port == 0x510; }

private:
    std::map<uint16_t, std::vector<uint8_t>> items_;
    std::vector<std::string> names_;
    const std::vector<uint8_t>* selected_ = nullptr;
    size_t at_ = 0;
};

}  // namespace emu
