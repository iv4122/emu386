// Network card with a Realtek RTL8029AS: an NE2000 on the PCI bus, 10 Mbit/s. Behind it is the router in core/net/nat.h.
#pragma once
#include "../machine/clock.h"
#include "../net/nat.h"
#include "device.h"
#include "pci.h"

namespace emu {

class Rtl8029 : public IoDevice, public PciDevice {
public:
    Rtl8029(Machine& m, Nat::Options options);
    void reset();
    void state(StateIo& s);
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    bool wide(uint16_t port) const override { return (port & 0x18) == 0x10; }
    using PciDevice::changed;
    void changed(int at) override;
    bool busy() const { return nat_.busy(); }  // somebody waits for the real network
    uint64_t sent() const { return sent_; }
    uint64_t received() const { return received_; }

private:
    static constexpr int kSlot = 3;
    static constexpr uint32_t kMemory = 0x4000, kMemorySize = 0x4000;
    enum : uint8_t { STOP = 1, START = 2, TRANSMIT = 4, NO_DMA = 0x20 };                   // command register
    enum : uint8_t { RECEIVED = 1, SENT = 2, OVERFLOW_ = 0x10, DMA_DONE = 0x40, RESET = 0x80 };  // interrupt status

    bool receive(const uint8_t* frame, size_t size);  // false: no room now
    bool for_me(const uint8_t* frame) const;
    void command(uint8_t v);
    void transmit();
    void transmitted();
    uint8_t read_register(int n);
    void write_register(int n, uint8_t v);
    uint8_t memory_read(uint32_t at) const;
    void memory_write(uint32_t at, uint8_t v);
    void next_address();
    void update_irq();
    void wake();                                      // looks at the network soon, if there is something to expect
    static uint64_t cable_time(size_t size) { return (size + 24) * 800; }  // in ns, with the gap between two frames

    Machine& m_;
    Nat nat_;
    Timer look_, transmitted_, regular_;              // the last one: only in the newer PC, the older one stays as it was
    uint64_t quiet_at_ = 0;                           // when the frame on its way to us has arrived, in ns
    uint16_t ports_ = 0;                              // first port, 0: none
    uint8_t memory_[kMemorySize] = {}, names_[32] = {};
    uint8_t command_ = 0, status_ = 0, mask_ = 0, data_mode_ = 0, transmit_mode_ = 0, receive_mode_ = 0;
    uint8_t first_page_ = 0, end_page_ = 0, boundary_ = 0, current_ = 0, transmit_page_ = 0;
    uint8_t transmit_status_ = 0, receive_status_ = 0, address_[6] = {}, groups_[8] = {};
    uint16_t transmit_size_ = 0, dma_at_ = 0, dma_left_ = 0;
    uint64_t sent_ = 0, received_ = 0;                // frames
};

}  // namespace emu
