#include "../machine/machine.h"

namespace emu {

Pic::Pic(Machine& m) : m_(m) {
    m.map_io(this, 0x20, 2);
    m.map_io(this, 0xA0, 2);
    m.map_io(this, 0x4D0, 2);
}

void Pic::reset() { chip_[0] = chip_[1] = Chip{}; }

// The set bit with the highest priority, -1 if none.
int Pic::Chip::first(uint8_t bits) const {
    for (int k = 1; k <= 8; k++)
        if (int n = (lowest + k) & 7; bits >> n & 1) return n;
    return -1;
}

int Pic::Chip::pending(bool master) const {
    const int n = first(requests & uint8_t(~mask));
    if (n < 0) return -1;
    uint8_t busy = in_service;
    if (special_mask) busy &= uint8_t(~mask);
    if (master && fully_nested_special) busy &= uint8_t(~4);  // the second chip may interrupt itself
    const int b = first(busy);
    if (b < 0) return n;
    return ((n - lowest - 1) & 7) < ((b - lowest - 1) & 7) ? n : -1;
}

void Pic::Chip::set(int n, bool level) {
    const uint8_t bit = uint8_t(1 << n);
    if (level_triggered & bit) requests = level ? requests | bit : requests & uint8_t(~bit);
    else if (level && !(lines & bit)) requests |= bit;  // an edge stays noted until it is served
    lines = level ? lines | bit : lines & uint8_t(~bit);
}

void Pic::Chip::ack(int n) {
    const uint8_t bit = uint8_t(1 << n);
    if (!(level_triggered & bit)) requests &= uint8_t(~bit);
    if (auto_eoi) { if (rotate_on_auto_eoi) lowest = uint8_t(n); }
    else in_service |= bit;
}

void Pic::update() {
    const bool second = chip_[1].pending(false) >= 0;
    if (!second) chip_[0].requests &= uint8_t(~4);  // the cascade input is not latched
    chip_[0].set(2, second);
    m_.cpu.set_irq(chip_[0].pending(true) >= 0);
}

void Pic::set(int irq, bool level) {
    chip_[irq >> 3].set(irq & 7, level);
    update();
}

int Pic::ack() {
    const int n = chip_[0].pending(true);
    int vector = chip_[0].base + 7;  // nothing there any more: spurious interrupt
    if (n >= 0) {
        chip_[0].ack(n);
        vector = chip_[0].base + n;
        if (n == 2) {
            const int k = chip_[1].pending(false);
            if (k >= 0) chip_[1].ack(k);
            vector = chip_[1].base + (k >= 0 ? k : 7);
        }
    }
    update();
    return vector;
}

void Pic::Chip::command(uint8_t v) {
    if (v & 0x10) {  // ICW1
        const Chip old = *this;
        *this = Chip{};
        lines = old.lines;
        level_triggered = old.level_triggered;
        requests = lines & level_triggered;
        init_step = 2;
        needs_icw4 = v & 1;
        single = v & 2;
    } else if (v & 8) {  // OCW3
        if (v & 0x40) special_mask = v & 0x20;
        if (v & 4) poll = true;
        if (v & 2) read_in_service = v & 1;
    } else {  // OCW2
        const int kind = v >> 5;
        const int n = kind & 2 ? v & 7 : first(in_service);  // 011, 110, 111 name an input
        switch (kind) {
            case 0: case 4: rotate_on_auto_eoi = kind == 4; break;
            case 1: case 3: if (n >= 0) in_service &= uint8_t(~(1 << n)); break;
            case 5: case 7: if (n >= 0) { in_service &= uint8_t(~(1 << n)); lowest = uint8_t(n); } break;
            case 6: lowest = uint8_t(n); break;
        }
    }
}

void Pic::Chip::data(uint8_t v) {
    switch (init_step) {
        case 0: mask = v; return;
        case 2: base = v & 0xF8; init_step = single ? (needs_icw4 ? 4 : 0) : 3; return;
        case 3: init_step = needs_icw4 ? 4 : 0; return;
        case 4: auto_eoi = v & 2; fully_nested_special = v & 0x10; init_step = 0; return;
    }
}

uint32_t Pic::io_read(uint16_t port, int) {
    if (port >= 0x4D0) return chip_[port & 1].level_triggered;
    Chip& c = chip_[port >> 7];
    if (c.poll) {
        c.poll = false;
        const int n = c.pending(&c == chip_);
        if (n < 0) return 0;
        c.ack(n);
        update();
        return uint32_t(0x80 | n);
    }
    if (port & 1) return c.mask;
    return c.read_in_service ? c.in_service : c.requests;
}

void Pic::io_write(uint16_t port, uint32_t value, int) {
    if (port >= 0x4D0) {
        // Timer, keyboard, cascade, clock and coprocessor are always edge-triggered.
        chip_[port & 1].level_triggered = uint8_t(value & (port & 1 ? 0xDE : 0xF8));
        return;
    }
    Chip& c = chip_[port >> 7];
    if (port & 1) c.data(uint8_t(value));
    else c.command(uint8_t(value));
    update();
}

// --- save states

void Pic::state(StateIo& s) {
    for (Chip& c : chip_) {
        s(c.requests, c.in_service, c.mask, c.lines, c.level_triggered, c.base, c.lowest, c.init_step, c.needs_icw4, c.single);
        s(c.auto_eoi, c.rotate_on_auto_eoi, c.special_mask, c.fully_nested_special, c.poll, c.read_in_service);
        s.check(c.lowest < 8);
    }
}

}  // namespace emu
