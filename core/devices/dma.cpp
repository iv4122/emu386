#include "../machine/machine.h"

namespace emu {

Dma::Dma(Machine& m) : m_(m) {
    m.map_io(this, 0x00, 16);
    m.map_io(this, 0x81, 15);
    m.map_io(this, 0xC0, 32);
}

void Dma::reset() {
    chip_[0] = chip_[1] = Chip{};
    for (auto& p : page_) p = 0;
}

size_t Dma::move(int channel, uint8_t* data, size_t size, bool to_memory, bool& done) {
    Chip& chip = chip_[channel >> 2];
    Channel& c = chip.ch[channel & 3];
    static constexpr uint8_t kPage[8] = {7, 3, 1, 2, 15, 11, 9, 10};  // port 80h + n holds the upper address bits
    const bool words = channel >= 4;
    const size_t unit = words ? 2 : 1;
    size_t moved = 0;
    done = false;
    while (enabled(channel) && moved + unit <= size && !done) {
        const uint32_t page = page_[kPage[channel]];
        const uint32_t at = words ? (page & 0xFE) << 16 | uint32_t(c.address) << 1 : page << 16 | c.address;
        const int kind = c.mode >> 2 & 3;  // 0: verify, moves nothing
        if (to_memory && kind == 1) m_.cpu.dma_write(at, data + moved, unit);
        if (!to_memory && kind == 2) m_.dma_read(at, data + moved, unit);
        moved += unit;
        c.address = uint16_t(c.mode & 0x20 ? c.address - 1 : c.address + 1);
        if (c.count-- == 0) {
            done = true;
            chip.status |= uint8_t(1 << (channel & 3));
            if (c.mode & 0x10) { c.address = c.base_address; c.count = c.base_count; }
            else chip.mask |= uint8_t(1 << (channel & 3));
        }
    }
    return moved;
}

uint32_t Dma::io_read(uint16_t port, int) {
    if (port >= 0x80 && port < 0x90) return page_[port & 15];
    Chip& chip = chip_[port >= 0xC0];
    const int reg = port >= 0xC0 ? port >> 1 & 15 : port;
    if (reg < 8) {
        const Channel& c = chip.ch[reg >> 1];
        const uint16_t v = reg & 1 ? c.count : c.address;
        chip.high = !chip.high;
        return chip.high ? v & 0xFF : v >> 8;
    }
    if (reg == 8) { const uint8_t s = chip.status; chip.status &= 0xF0; return s; }
    return reg == 15 ? chip.mask | 0xF0u : 0;
}

void Dma::io_write(uint16_t port, uint32_t value, int) {
    const uint8_t v = uint8_t(value);
    if (port >= 0x80 && port < 0x90) { page_[port & 15] = v; return; }
    Chip& chip = chip_[port >= 0xC0];
    const int reg = port >= 0xC0 ? port >> 1 & 15 : port;
    if (reg < 8) {
        Channel& c = chip.ch[reg >> 1];
        uint16_t& base = reg & 1 ? c.base_count : c.base_address;
        base = chip.high ? uint16_t((base & 0xFF) | v << 8) : uint16_t((base & 0xFF00) | v);
        (reg & 1 ? c.count : c.address) = base;
        chip.high = !chip.high;
        return;
    }
    const uint8_t bit = uint8_t(1 << (v & 3));
    switch (reg) {
        case 8: chip.command = v; break;
        case 9: break;  // software request: nothing on a PC uses it
        case 10: chip.mask = v & 4 ? chip.mask | bit : chip.mask & uint8_t(~bit); break;
        case 11: chip.ch[v & 3].mode = v; break;
        case 12: chip.high = false; break;
        case 13: chip.mask = 0xF; chip.status = 0; chip.high = false; break;
        case 14: chip.mask = 0; break;
        case 15: chip.mask = v & 0xF; break;
    }
}

// --- save states

void Dma::state(StateIo& s) {
    for (Chip& c : chip_) {
        for (Channel& h : c.ch) s(h.base_address, h.base_count, h.address, h.count, h.mode);
        s(c.mask, c.status, c.command, c.high);
    }
    s(page_);
}

}  // namespace emu
