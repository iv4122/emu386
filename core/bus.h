// Physical memory and I/O ports, as the CPU sees them. The machine (M2) derives from this.
#pragma once
#include <cstdint>
#include <vector>

namespace emu {

class Bus {
public:
    explicit Bus(uint32_t ram_size) : ram_(ram_size) {}
    virtual ~Bus() = default;

    // Host address of a 4 KB page if the CPU may access it directly, or null if it needs mmio_read/write.
    // `phys` is page aligned.
    virtual uint8_t* page(uint32_t phys, bool write) {
        (void)write;
        return phys < ram_.size() ? ram_.data() + phys : nullptr;
    }
    virtual uint32_t mmio_read(uint32_t phys, int size) { (void)phys; (void)size; return ~0u; }
    virtual void mmio_write(uint32_t phys, uint32_t value, int size) { (void)phys; (void)value; (void)size; }

    // Unconnected ports read as all ones.
    virtual uint32_t io_read(uint16_t port, int size) { (void)port; (void)size; return ~0u; }
    virtual void io_write(uint16_t port, uint32_t value, int size) { (void)port; (void)value; (void)size; }

    std::vector<uint8_t>& ram() { return ram_; }

private:
    std::vector<uint8_t> ram_;
};

}  // namespace emu
