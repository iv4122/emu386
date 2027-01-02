#include <algorithm>
#include <cstring>

#include "../machine/machine.h"

namespace emu {
namespace {
constexpr uint8_t kAddress[6] = {0x02, 0x38, 0x36, 0x00, 0x00, 0x0F};
constexpr uint64_t kLook = 1 * kMillisecond, kRegular = 10 * kSecond;
}

Rtl8029::Rtl8029(Machine& m, Nat::Options options) : m_(m), nat_(options, [this](const uint8_t* f, size_t n) { return receive(f, n); }) {
    identify(0x10EC, 0x8029, 0x020000, 0);
    set(0x10, 1, 4);
    allow(0x10, 0xFFFFFFE0, 4);
    reg[0x3D] = 1;
    writable[0x3C] = 0xFF;
    m.pci.attach(kSlot, 0, this);
    for (int n = 0; n < 16; n++) names_[2 * n] = names_[2 * n + 1] = n < 6 ? kAddress[n] : n >= 14 ? 0x57 : 0;
    look_.fire = [this] {
        nat_.poll(m_.clock.now());
        wake();
    };
    transmitted_.fire = [this] { transmitted(); };
    regular_.fire = [this] {
        nat_.announce();
        m_.clock.after(regular_, kRegular);
    };
    m.clock.add(look_);
    m.clock.add(transmitted_);
    m.clock.add(regular_);
    if (m.config.profile == Profile::Nt) m.clock.at(regular_, kRegular);
}

void Rtl8029::reset() {
    set(0x04, 0, 2);
    set(0x10, 1, 4);
    changed(0x04);
    command_ = NO_DMA | STOP;
    status_ = RESET;
    mask_ = 0;
    nat_.reset();
    quiet_at_ = 0;
    m_.clock.cancel(transmitted_);
    update_irq();
}

void Rtl8029::changed(int at) {
    if (at > 0x07 && (at < 0x10 || at > 0x13)) return;
    const uint16_t ports = reg[4] & 1 ? uint16_t(get32(0x10) & 0xFFE0) : 0;
    if (ports == ports_) return;
    if (ports_) m_.map_io(nullptr, ports_, 32);
    ports_ = ports;
    if (ports_) m_.map_io(this, ports_, 32);
}

void Rtl8029::update_irq() { m_.pci.set_irq(kSlot, 0, status_ & mask_ & 0x7F); }

void Rtl8029::wake() {
    if (!nat_.busy() || Clock::armed(look_)) return;
    const uint64_t now = m_.clock.now();
    m_.clock.at(look_, quiet_at_ > now ? quiet_at_ : now + kLook);
}

// --- memory of the card: its address twice at 0000, 16 KB at 4000

uint8_t Rtl8029::memory_read(uint32_t at) const {
    if (at < sizeof names_) return names_[at];
    return at - kMemory < kMemorySize ? memory_[at - kMemory] : 0xFF;
}
void Rtl8029::memory_write(uint32_t at, uint8_t v) {
    if (at - kMemory < kMemorySize) memory_[at - kMemory] = v;
}

void Rtl8029::next_address() {
    if (!dma_left_) return;
    if (++dma_at_ == uint16_t(end_page_ << 8)) dma_at_ = uint16_t(first_page_ << 8);  // around the ring, like the chip
    if (--dma_left_) return;
    status_ |= DMA_DONE;
    update_irq();
}

// --- frames

void Rtl8029::transmit() {
    if (!Clock::armed(transmitted_)) m_.clock.after(transmitted_, cable_time(std::min<size_t>(transmit_size_, 2048)));
}

void Rtl8029::transmitted() {
    uint8_t frame[2048];
    const size_t size = std::min<size_t>(transmit_size_, sizeof frame);
    for (size_t n = 0; n < size; n++) frame[n] = memory_read(uint32_t(transmit_page_ << 8) + uint32_t(n));
    command_ &= uint8_t(~TRANSMIT);
    transmit_status_ = 1;
    if (!(transmit_mode_ & 6)) {  // not the test mode
        nat_.frame(frame, size, m_.clock.now());
        sent_++;
        wake();
    }
    status_ |= SENT;
    update_irq();
}

bool Rtl8029::for_me(const uint8_t* f) const {
    static constexpr uint8_t kAll[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    if (receive_mode_ & 0x10) return true;
    if (std::memcmp(f, kAll, 6) == 0) return receive_mode_ & 4;
    if (f[0] & 1) {  // group: the upper six bits of the checksum choose a bit
        uint32_t crc = ~0u;
        for (int n = 0; n < 6; n++)
            for (int bit = 0; bit < 8; bit++) crc = crc << 1 ^ ((crc >> 31 ^ (f[n] >> bit & 1)) ? 0x04C11DB7 : 0);
        return receive_mode_ & 8 && groups_[crc >> 29] >> (crc >> 26 & 7) & 1;
    }
    return std::memcmp(f, address_, 6) == 0;
}

bool Rtl8029::receive(const uint8_t* frame, size_t size) {
    if (command_ & STOP || receive_mode_ & 0x20 || size < 14 || !for_me(frame)) return true;  // lost
    if (m_.clock.now() < quiet_at_) return false;
    const int pages = end_page_ - first_page_;
    if (pages <= 0 || current_ < first_page_ || current_ >= end_page_) return true;
    const size_t length = std::max<size_t>(size, 60) + 4, needed = (4 + length + 255) / 256;
    int room = boundary_ - current_;
    if (room <= 0) room += pages;
    if (int(needed) >= room) return false;  // the network waits, which is better than losing it
    uint8_t next = uint8_t(current_ + needed);
    if (next >= end_page_) next = uint8_t(next - pages);
    receive_status_ = uint8_t(1 | (frame[0] & 1 ? 0x20 : 0));
    const uint8_t head[4] = {receive_status_, next, uint8_t(length), uint8_t(length >> 8)};
    uint32_t at = uint32_t(current_ << 8);
    for (size_t n = 0; n < 4 + length; n++) {
        memory_write(at, n < 4 ? head[n] : n - 4 < size ? frame[n - 4] : 0);
        if (++at == uint32_t(end_page_ << 8)) at = uint32_t(first_page_ << 8);
    }
    current_ = next;
    quiet_at_ = m_.clock.now() + cable_time(size);
    received_++;
    status_ |= RECEIVED;
    update_irq();
    return true;
}

// --- registers

void Rtl8029::command(uint8_t v) {
    if (v & STOP) status_ |= RESET;
    else if (v & START) status_ &= uint8_t(~RESET);
    command_ = uint8_t((v & ~TRANSMIT) | (command_ & TRANSMIT));
    if ((v & 0x38) == 0x18) {  // "send packet": reads the next received frame
        dma_at_ = uint16_t(boundary_ << 8);
        dma_left_ = uint16_t(memory_read(uint32_t(boundary_ << 8) + 2) | memory_read(uint32_t(boundary_ << 8) + 3) << 8);
    }
    if ((v & 0x38) == 8 && !dma_left_) { status_ |= DMA_DONE; update_irq(); }
    if (v & TRANSMIT && !(v & STOP)) transmit();
}

uint8_t Rtl8029::read_register(int n) {
    if (n == 0) return command_;
    const int page = command_ >> 6;
    if (page == 1) return n <= 6 ? address_[n - 1] : n == 7 ? current_ : groups_[n - 8];
    if (page == 2) {
        switch (n) {
            case 1: return first_page_;
            case 2: return end_page_;
            case 4: return transmit_page_;
            case 12: return uint8_t(receive_mode_ | 0xC0);
            case 13: return uint8_t(transmit_mode_ | 0xE0);
            case 14: return uint8_t(data_mode_ | 0x80);
            case 15: return mask_;
        }
        return 0xFF;
    }
    if (page == 3) return n == 5 ? 0 : n == 6 ? 1 : n == 14 ? 0x29 : n == 15 ? 0x80 : 0;
    switch (n) {
        case 3: return boundary_;
        case 4: return transmit_status_;
        case 7: return status_;
        case 8: return uint8_t(dma_at_);
        case 9: return uint8_t(dma_at_ >> 8);
        case 10: return 0x50;  // the mark of Realtek's chips
        case 11: return 0x43;
        case 12: return receive_status_;
    }
    return 0;
}

void Rtl8029::write_register(int n, uint8_t v) {
    if (n == 0) return command(v);
    const int page = command_ >> 6;
    if (page == 1) {
        if (n <= 6) address_[n - 1] = v;
        else if (n == 7) current_ = v;
        else groups_[n - 8] = v;
        return;
    }
    if (page) return;
    switch (n) {
        case 1: first_page_ = v; break;
        case 2: end_page_ = v; break;
        case 3: boundary_ = v; if (nat_.busy()) wake(); break;
        case 4: transmit_page_ = v; break;
        case 5: transmit_size_ = uint16_t((transmit_size_ & 0xFF00) | v); break;
        case 6: transmit_size_ = uint16_t((transmit_size_ & 0xFF) | v << 8); break;
        case 7: status_ &= uint8_t(~(v & 0x7F)); update_irq(); break;
        case 8: dma_at_ = uint16_t((dma_at_ & 0xFF00) | v); break;
        case 9: dma_at_ = uint16_t((dma_at_ & 0xFF) | v << 8); break;
        case 10: dma_left_ = uint16_t((dma_left_ & 0xFF00) | v); break;
        case 11: dma_left_ = uint16_t((dma_left_ & 0xFF) | v << 8); break;
        case 12: receive_mode_ = v & 0x3F; break;
        case 13: transmit_mode_ = v & 0x1F; break;
        case 14: data_mode_ = v & 0x7F; break;
        case 15: mask_ = v & 0x7F; update_irq(); break;
    }
}

uint32_t Rtl8029::io_read(uint16_t port, int size) {
    const int n = port & 31;
    if (n < 16) return read_register(n);
    if (n >= 24) {  // reading this port resets the chip
        command_ = NO_DMA | STOP;
        status_ |= RESET;
        return 0xFF;
    }
    uint32_t v = 0;
    for (int k = 0; k < size; k++) { v |= uint32_t(memory_read(dma_at_)) << (8 * k); next_address(); }
    if (size == 1 && data_mode_ & 1) next_address();  // the chip always moves a word then
    return v;
}

void Rtl8029::io_write(uint16_t port, uint32_t value, int size) {
    const int n = port & 31;
    if (n < 16) return write_register(n, uint8_t(value));
    if (n >= 24) return;
    for (int k = 0; k < size; k++) { memory_write(dma_at_, uint8_t(value >> (8 * k))); next_address(); }
    if (size == 1 && data_mode_ & 1) next_address();
}

// Connections are not a part of a save state: the guest notices that they are gone, as after a cable was unplugged.
void Rtl8029::state(StateIo& s) {
    s(reg, command_, status_, mask_, data_mode_, transmit_mode_, receive_mode_, first_page_, end_page_, boundary_, current_, transmit_page_);
    s(transmit_status_, receive_status_, address_, groups_, transmit_size_, dma_at_, dma_left_, look_.when, transmitted_.when, quiet_at_);
    s.bytes(memory_, sizeof memory_);
    if (m_.config.profile == Profile::Nt) s(regular_.when);
    if (s.loading) {
        changed(0x04);
        nat_.reset();
    }
}

}  // namespace emu
