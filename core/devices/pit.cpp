#include <algorithm>

#include "../machine/machine.h"

namespace emu {
namespace {
uint64_t ns_to_ticks(uint64_t ns) { return ns / kSecond * Pit::kHz + ns % kSecond * Pit::kHz / kSecond; }
uint64_t ticks_to_ns(uint64_t t) { return t / Pit::kHz * kSecond + (t % Pit::kHz * kSecond + Pit::kHz - 1) / Pit::kHz; }
uint32_t from_bcd(uint32_t v) { return (v & 0xF) + (v >> 4 & 0xF) * 10 + (v >> 8 & 0xF) * 100 + (v >> 12 & 0xF) * 1000; }
uint32_t to_bcd(uint32_t v) { return v % 10 | v / 10 % 10 << 4 | v / 100 % 10 << 8 | v / 1000 % 10 << 12; }
}

Pit::Pit(Machine& m) : m_(m) {
    m.map_io(this, 0x40, 4);
    m.map_io(this, 0x61, 1);
    irq_.fire = [this] {
        m_.pic.pulse(0);
        const Channel& c = ch_[0];
        if (c.mode == 2 || c.mode == 3) { next_tick_ += c.count; m_.clock.at(irq_, ticks_to_ns(next_tick_)); }
    };
    m.clock.add(irq_);
}

void Pit::reset() {
    for (auto& c : ch_) c = Channel{};
    ch_[2].gate = false;
    port61_ = 0;
    m_.clock.cancel(irq_);
}

uint64_t Pit::ticks() const { return ns_to_ticks(m_.clock.now()); }
uint64_t Pit::elapsed(const Channel& c) const { return c.gate ? ticks() - c.start : c.stopped_at; }

uint32_t Pit::value(const Channel& c) const {
    const uint64_t d = elapsed(c);
    const uint32_t wrap = c.bcd ? 10000 : 0x10000;
    uint32_t v;
    if (c.mode == 2) v = c.count - uint32_t(d % c.count);
    else if (c.mode == 3) v = (c.count & ~1u) - uint32_t(d % ((c.count + 1) / 2)) * 2;
    else v = uint32_t((c.count + wrap - d % wrap) % wrap);
    v %= wrap;
    return c.bcd ? to_bcd(v) : v;
}

bool Pit::output(const Channel& c) const {
    if (!c.loaded) return c.mode != 0;
    const uint64_t d = elapsed(c);
    switch (c.mode) {
        case 0: case 1: return d >= c.count;
        case 2: return !c.gate || d % c.count != c.count - 1;
        case 3: return !c.gate || d % c.count < (c.count + 1) / 2;
        default: return d != c.count;
    }
}

void Pit::load(int n, uint16_t v) {
    Channel& c = ch_[n];
    const uint32_t wrap = c.bcd ? 10000 : 0x10000;
    c.count = c.bcd ? from_bcd(v) : v;
    if (!c.count) c.count = wrap;
    if (c.mode == 1 || c.mode == 5) c.loaded = false;  // waits for the gate
    else c.loaded = true;
    c.start = ticks();
    c.stopped_at = 0;
    if (n == 0) schedule();
}

void Pit::schedule() {
    const Channel& c = ch_[0];
    m_.clock.cancel(irq_);
    if (!c.loaded) return;
    next_tick_ = c.start + c.count + (c.mode >= 4 ? 1 : 0);
    m_.clock.at(irq_, ticks_to_ns(next_tick_));
}

void Pit::set_gate(Channel& c, bool gate) {
    if (gate == c.gate) return;
    if (!gate) {
        c.stopped_at = elapsed(c);
        c.gate = false;
        return;
    }
    c.gate = true;
    const bool restart = c.mode != 0 && c.mode != 4;
    c.start = ticks() - (restart ? 0 : c.stopped_at);
    if (restart) c.loaded = true;
}

uint32_t Pit::io_read(uint16_t port, int) {
    if (port == 0x61) {
        const bool refresh = m_.clock.now() / 15085 & 1;
        return uint32_t((port61_ & 0x0F) | refresh << 4 | output(ch_[2]) << 5);
    }
    if (port == 0x43) return 0xFF;
    Channel& c = ch_[port & 3];
    if (c.status_latched) { c.status_latched = false; return c.status; }
    const uint16_t v = c.latched ? c.latch : uint16_t(value(c));
    bool high = c.access == 2;
    if (c.access == 3) { high = c.read_high; c.read_high = !c.read_high; }
    if (c.access != 3 || high) c.latched = false;
    return high ? v >> 8 : v & 0xFF;
}

void Pit::io_write(uint16_t port, uint32_t v, int) {
    if (port == 0x61 || port == 0x42 || (port == 0x43 && v >> 6 == 2)) m_.audio.update();
    if (port == 0x61) {
        port61_ = uint8_t(v & 0x0F);
        set_gate(ch_[2], v & 1);
        return;
    }
    if (port != 0x43) {
        Channel& c = ch_[port & 3];
        if (c.access == 1) load(port & 3, uint16_t(v));
        else if (c.access == 2) load(port & 3, uint16_t(v << 8));
        else if (!c.write_high) { c.low = uint8_t(v); c.write_high = true; }
        else { c.write_high = false; load(port & 3, uint16_t(v << 8 | c.low)); }
        return;
    }
    const int n = v >> 6 & 3;
    auto latch = [&](Channel& c) { if (!c.latched) { c.latch = uint16_t(value(c)); c.latched = true; } };
    if (n == 3) {  // read-back command
        for (int k = 0; k < 3; k++) {
            Channel& c = ch_[k];
            if (!(v >> (k + 1) & 1)) continue;
            if (!(v & 0x20)) latch(c);
            if (!(v & 0x10) && !c.status_latched) {
                c.status = uint8_t(output(c) << 7 | !c.loaded << 6 | c.access << 4 | c.mode << 1 | c.bcd);
                c.status_latched = true;
            }
        }
        return;
    }
    Channel& c = ch_[n];
    if (!(v >> 4 & 3)) { latch(c); return; }
    c.access = v >> 4 & 3;
    c.mode = v >> 1 & 7;
    if (c.mode > 5) c.mode &= 3;
    c.bcd = v & 1;
    c.loaded = c.latched = c.status_latched = c.read_high = c.write_high = false;
    if (n == 0) m_.clock.cancel(irq_);
}

// Channel 2 switches the speaker on and off. Each sample is the average level during its time, which also gives the right
// result for programs that play recorded sound with pulses of different length.
void Pit::speaker(uint64_t first, int count, int32_t* to) const {
    constexpr int32_t kLoud = 10000;
    if (!(port61_ & 2)) return;
    const Channel& c = ch_[2];
    const uint64_t period = uint64_t(c.count) << 8, high = uint64_t((c.count + 1) / 2) << 8, start = c.start << 8;  // 1/256 ticks
    const bool wave = c.loaded && c.gate && c.mode == 3, pulse = c.loaded && c.gate && c.mode <= 1;
    const auto high_until = [&](uint64_t at) {  // for how much time the output was high since the start
        const uint64_t since = at > start ? at - start : 0;
        if (wave) return since / period * high + std::min(since % period, high);
        return since > period ? since - period : 0;
    };
    const auto place = [](uint64_t n) { return n / Audio::kRate * (kHz << 8) + n % Audio::kRate * (kHz << 8) / Audio::kRate; };
    for (int n = 0; n < count; n++) {
        int32_t v = output(c) ? kLoud : 0;
        if (wave || pulse) {
            const uint64_t from = place(first + uint64_t(n)), until = place(first + uint64_t(n) + 1);
            v = int32_t((high_until(until) - high_until(from)) * uint64_t(kLoud) / (until - from));
        }
        to[2 * n] += v;
        to[2 * n + 1] += v;
    }
}

// --- save states

void Pit::state(StateIo& s) {
    for (Channel& c : ch_) {
        s(c.count, c.start, c.stopped_at, c.latch, c.status, c.mode, c.access, c.low, c.bcd, c.gate, c.loaded, c.latched, c.status_latched);
        s(c.read_high, c.write_high);
        s.check(c.count >= 1 && c.count <= 0x10000);
    }
    s(port61_, irq_.when, next_tick_);
}

}  // namespace emu
