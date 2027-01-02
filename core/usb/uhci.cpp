#include "uhci.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../machine/machine.h"

namespace emu {
namespace {
constexpr int kFrameBytes = 1500;      // what the cable carries in a millisecond
constexpr int kPacketCost = 20;        // bytes around the data: addresses, checksums, pauses
constexpr uint64_t kUnplugged = 1 * kSecond;
constexpr uint32_t kEnd = 1, kQueue = 2, kDepthFirst = 4;  // in a link
// Status of a packet in memory
constexpr uint32_t kLength = 0x7FF, kTimeout = 1u << 18, kNak = 1u << 19, kStalled = 1u << 22, kActive = 1u << 23, kInterrupt = 1u << 24, kSteady = 1u << 25,
                   kErrors = 3u << 27, kOneError = 1u << 27, kTellShort = 1u << 29;
enum : uint8_t { PID_SETUP = 0x2D, PID_IN = 0x69, PID_OUT = 0xE1 };
}

Uhci::Uhci(Machine& m, std::unique_ptr<Disk> stick) : m_(m) {
    identify(0x8086, 0x7020, 0x0C0300, 1);  // Windows 98 refuses revision 0, which had mistakes
    set(0x20, 1, 4);
    allow(0x20, 0xFFFFFFE0, 4);
    allow(0x04, 0x0105, 2);
    reg[0x3D] = kPin + 1;
    set(0x60, 0x10, 1);              // USB 1.0, as in the original
    allow(0xC0, 0x20BF, 2);
    m.pci.attach(kSlot, kFunction, this);
    auto tablet = std::make_unique<UsbTablet>();
    tablet_ = tablet.get();
    ports_[0].device = std::move(tablet);
    ports_[0].seen = true;
    if (stick) plug(std::make_unique<UsbStick>(std::move(stick)));
    for (Port& p : ports_) if (p.device) p.device->wake = [this, &p] { woken(p); };
    timer_.fire = [this] { frame(); };
    plug_timer_.fire = [this] {
        ports_[1].seen = ports_[1].device != nullptr;
        connect(ports_[1]);
    };
    m.clock.add(timer_);
    m.clock.add(plug_timer_);
}

void Uhci::reset() {
    set(0x04, 0, 2);
    set(0x20, 1, 4);
    set(0xC0, 0x2000, 2);
    changed(0x04);
    for (Port& p : ports_) if (p.device) p.device->bus_reset();
    restart();
}

void Uhci::restart() {
    command_ = interrupts_ = frame_ = 0;
    status_ = HALTED;
    list_ = 0;
    length_ = 0x40;
    finished_ = short_ = false;
    for (Port& p : ports_) {
        p.status = uint16_t(ALWAYS | (p.status & ENABLED ? ENABLE_CHANGED : 0));
        connect(p);
    }
    m_.clock.cancel(timer_);
    update_irq();
}

void Uhci::changed(int at) {
    if (at >= 0xC0 && at <= 0xC1) { update_irq(); return; }
    if (at > 0x07 && (at < 0x20 || at > 0x23)) return;
    const uint16_t base = reg[4] & 1 ? uint16_t(get32(0x20) & 0xFFE0) : 0;
    if (base == ports_base_) return;
    if (ports_base_) m_.map_io(nullptr, ports_base_, 32);
    ports_base_ = base;
    if (ports_base_) m_.map_io(this, ports_base_, 32);
}

void Uhci::update_irq() {
    const bool on = (status_ & DONE && ((finished_ && interrupts_ & 4) || (short_ && interrupts_ & 8))) || (status_ & FAILED && interrupts_ & 1) ||
                    (status_ & RESUMED && interrupts_ & 2) || status_ & BROKEN;
    reg[0xC1] = uint8_t((reg[0xC1] & ~0x10) | (on ? 0x10 : 0));
    // Bit 13 here should stop interrupts. But SeaBIOS clears it, and Windows 98 relies on it being set. So it does nothing.
    m_.pci.set_irq(kSlot, kPin, on);
}

// --- sockets

void Uhci::connect(Port& p) {
    const bool there = p.device && p.seen;
    if (there == bool(p.status & THERE)) return;
    p.status = uint16_t((p.status & ~(THERE | 0x30)) | CHANGED | (there ? THERE | 0x10 : 0));
    if (!there && p.status & ENABLED) p.status = uint16_t((p.status & ~ENABLED) | ENABLE_CHANGED);
    woken(p);
}

// Something happens at a socket that sleeps: this wakes the PC, if it wants that.
void Uhci::woken(Port& p) {
    const bool sleeping = command_ & SUSPEND_ALL || p.status & SUSPENDED;
    if (!sleeping || (p.status & ENABLED && p.device && !p.device->may_wake())) return;
    if (p.status & SUSPENDED) p.status |= WOKEN;
    if (command_ & SUSPEND_ALL) command_ |= RESUME_ALL;
    status_ |= RESUMED;
    update_irq();
}

void Uhci::plug(std::unique_ptr<UsbDevice> device) {
    Port& p = ports_[1];
    if (p.device) {
        p.device.reset();
        p.seen = false;
        pulled_at_ = m_.clock.now() + 1;
        connect(p);
    }
    if (!device) return;
    p.device = std::move(device);
    p.device->bus_reset();
    p.device->wake = [this, &p] { woken(p); };
    if (const uint64_t at = pulled_at_ + kUnplugged; pulled_at_ && at > m_.clock.now()) {
        m_.clock.at(plug_timer_, at);
    } else {
        p.seen = true;
        connect(p);
    }
}
void Uhci::plug_stick(std::unique_ptr<Disk> disk) { plug(disk ? std::make_unique<UsbStick>(std::move(disk)) : nullptr); }
void Uhci::plug_keyboard() { plug(std::make_unique<UsbKeyboard>()); }
void Uhci::plug_camera() { plug(std::make_unique<UsbCamera>(camera_source)); }

UsbDevice* Uhci::find(int address) const {
    for (const Port& p : ports_)
        if (p.seen && p.device && p.enabled() && p.device->address() == address) return p.device.get();
    return nullptr;
}

std::string Uhci::describe() const {
    std::string out = std::string("controller ") + (running() ? "runs" : command_ & RUN ? "sleeps" : "stopped");
    char registers[120];
    std::snprintf(registers, sizeof registers, ", command %04X, status %04X, interrupts %04X, list %08X, legacy %04X, sockets %04X %04X\n", command_, status_, interrupts_, list_, get16(0xC0), ports_[0].status, ports_[1].status);
    out += registers;
    for (int n = 0; n < 2; n++) {
        const Port& p = ports_[n];
        out += "socket " + std::to_string(n + 1) + ": ";
        if (!p.device) out += "empty";
        else out += std::string(p.device->name()) + (!p.seen ? ", not seen yet" : p.status & SUSPENDED ? ", sleeps" : p.device->configured() ? ", in use" : p.device->address() ? ", found" : ", not in use") +
                    ", address " + std::to_string(p.device->address());
        if (const auto* s = dynamic_cast<const UsbStick*>(p.device.get())) out += ", " + std::to_string(s->sectors_read()) + " sectors read, " + std::to_string(s->sectors_written()) + " written";
        if (const auto* c = dynamic_cast<const UsbCamera*>(p.device.get())) {
            const auto* mode = c->streaming();
            out += mode ? ", sends " + std::to_string(mode->width) + "x" + std::to_string(mode->height) + (mode->format == 1 ? " JPEG" : " YUY2") : ", off";
            out += ", " + std::to_string(c->pictures()) + " pictures sent";
        }
        out += "\n";
    }
    return out;
}

// --- registers

uint16_t Uhci::read16(int at) const {
    switch (at) {
        case 0x00: return command_;
        case 0x02: return status_;
        case 0x04: return interrupts_;
        case 0x06: return frame_;
        case 0x08: return uint16_t(list_);
        case 0x0A: return uint16_t(list_ >> 16);
        case 0x0C: return length_;
        case 0x10: case 0x12: return ports_[(at - 0x10) / 2].status;
        default: return 0;
    }
}

uint32_t Uhci::io_read(uint16_t port, int size) {
    const int at = port & 31;
    uint32_t v = read16(at & ~1);
    if (size == 4) v |= uint32_t(read16((at & ~1) + 2)) << 16;
    return size == 1 ? v >> (8 * (at & 1)) & 0xFF : v;
}

void Uhci::io_write(uint16_t port, uint32_t value, int size) {
    const int at = port & 31;
    if (size == 1) {
        const int shift = 8 * (at & 1);
        write16(at & ~1, uint16_t(value << shift), uint16_t(0xFF << shift));
        return;
    }
    write16(at & ~1, uint16_t(value), 0xFFFF);
    if (size == 4) write16((at & ~1) + 2, uint16_t(value >> 16), 0xFFFF);
}

void Uhci::write16(int at, uint16_t value, uint16_t mask) {
    auto mix = [&](uint16_t old) { return uint16_t((old & ~mask) | (value & mask)); };
    value &= mask;
    switch (at) {
        case 0x00: {
            const uint16_t v = mix(command_) & 0xFF, old = command_;
            if (v & RESET) { restart(); return; }
            if (v & RESET_ALL) {
                if (old & RESET_ALL) return;
                for (Port& p : ports_) if (p.device) p.device->bus_reset();
                restart();
                command_ = RESET_ALL;
                return;
            }
            command_ = v;
            if (v & RUN) status_ &= uint16_t(~HALTED);
            else status_ |= HALTED;
            schedule();
            break;
        }
        case 0x02:
            status_ &= uint16_t(~(value & 0x1F));
            if (!(status_ & DONE)) finished_ = short_ = false;
            break;
        case 0x04: interrupts_ = mix(interrupts_) & 0x0F; break;
        case 0x06: if (!(command_ & RUN)) frame_ = mix(frame_) & 0x7FF; break;
        case 0x08: list_ = (list_ & 0xFFFF0000) | (mix(uint16_t(list_)) & 0xF000); break;
        case 0x0A: list_ = (list_ & 0xFFFF) | uint32_t(mix(uint16_t(list_ >> 16))) << 16; break;
        case 0x0C: length_ = uint8_t(mix(length_)); break;
        case 0x10: case 0x12: {
            Port& p = ports_[(at - 0x10) / 2];
            const uint16_t old = p.status, kWritable = ENABLED | WOKEN | PORT_RESET | SUSPENDED;
            uint16_t v = uint16_t((old & ~kWritable) | (mix(old) & kWritable));
            v &= uint16_t(~(value & (CHANGED | ENABLE_CHANGED)));
            if (v & PORT_RESET) {
                v &= uint16_t(~(ENABLED | SUSPENDED | WOKEN));
                if (!(old & PORT_RESET) && p.device) p.device->bus_reset();
            }
            if (!(v & THERE)) v &= uint16_t(~ENABLED);
            p.status = v;
            break;
        }
        default: break;
    }
    update_irq();
}

// --- the work of a millisecond

void Uhci::schedule() {
    if (!running()) m_.clock.cancel(timer_);
    else if (!Clock::armed(timer_)) m_.clock.after(timer_, kMillisecond);
}

void Uhci::frame() {
    m_.clock.at(timer_, m_.clock.now() + kMillisecond);
    for (Port& p : ports_) if (p.seen && p.device && p.enabled()) p.device->frame();
    if (reg[4] & 4) work();
    frame_ = (frame_ + 1) & 0x7FF;
    if (status_ & BROKEN) {
        command_ &= uint16_t(~RUN);
        status_ |= HALTED;
        m_.clock.cancel(timer_);
    }
    update_irq();
}

// A list of packets and queues. The last queue often points back to an earlier one, so that the rest of the time is used:
// then this goes round until nothing more happens or the millisecond is full.
void Uhci::work() {
    uint32_t link, queue[2];
    m_.dma_read(list_ + 4 * (frame_ & 0x3FF), &link, 4);
    uint32_t seen[128];
    int count = 0, left = kFrameBytes;
    while (!(link & kEnd) && left > 0 && !(status_ & BROKEN)) {
        const uint32_t at = link & ~15u;
        if (!(link & kQueue)) {
            left -= 2;
            transfer(at, link, false, left);
            continue;
        }
        if (std::find(seen, seen + count, at) != seen + count || count == 128) return;  // once around, and nothing has happened
        seen[count++] = at;
        m_.dma_read(at, queue, 8);
        link = queue[0];
        for (uint32_t element = queue[1]; !(element & kEnd) && left > 0;) {
            if (element & kQueue) { link = element; break; }
            uint32_t next;
            if (!transfer(element & ~15u, next, true, left)) break;
            count = 0;
            element = next;
            m_.cpu.dma_write(at + 4, &element, 4);
            if (!(next & kDepthFirst)) break;
        }
    }
}

// Carries one packet. True: it is done, the queue goes on with the next one.
bool Uhci::transfer(uint32_t at, uint32_t& next, bool queue, int& left) {
    uint32_t packet[4];  // link, status, token, address of the data
    m_.dma_read(at, packet, sizeof packet);
    next = packet[0];
    uint32_t& status = packet[1];
    if (!(status & kActive)) return false;
    const int pid = packet[2] & 0xFF, address = packet[2] >> 8 & 0x7F, endpoint = packet[2] >> 15 & 15, size = int((packet[2] >> 21) + 1) & 0x7FF;
    if (size > 1280 || (pid != PID_IN && pid != PID_OUT && pid != PID_SETUP)) {
        status_ |= BROKEN;
        return false;
    }
    uint8_t data[1280];
    int n = UsbDevice::kSilent;
    if (UsbDevice* d = find(address)) {
        if (pid == PID_IN) n = d->in(endpoint, data, size);
        else {
            m_.dma_read(packet[3], data, size_t(size));
            if (pid == PID_OUT) n = d->out(endpoint, data, size);
            else if (size == 8 && !endpoint) n = d->setup(data);
        }
    }
    left -= kPacketCost + std::max(n, 0);

    bool go_on = false;
    status &= ~(kLength | kNak);
    if (n >= 0) {
        if (pid == PID_IN && n) m_.cpu.dma_write(packet[3], data, size_t(n));
        status = (status & ~kActive) | (uint32_t(n - 1) & kLength);
        go_on = true;
        if (status & kInterrupt) finished_ = true;
        if (pid == PID_IN && n < size && queue && status & kTellShort) {
            short_ = true;
            go_on = false;
        }
        if (finished_ || short_) status_ |= DONE;
    } else {
        status |= kLength;
        if (n == UsbDevice::kWait && !(status & kSteady)) {
            status |= kNak;
        } else {
            if (n == UsbDevice::kRefused) status = (status & ~kActive) | kStalled;
            else {
                status |= kTimeout;
                const uint32_t errors = status & kErrors;
                if (status & kSteady) status &= ~kActive;
                else if (errors) {
                    status -= kOneError;
                    if (errors == kOneError) status = (status & ~kActive) | kStalled;
                }
            }
            if (!(status & kActive)) {
                status_ |= FAILED;
                if (status & kInterrupt) { finished_ = true; status_ |= DONE; }
            }
        }
    }
    m_.cpu.dma_write(at + 4, &status, 4);
    return go_on;
}

// --- save states

void Uhci::state(StateIo& s) {
    s(reg, command_, status_, interrupts_, frame_, list_, length_, finished_, short_, timer_.when, plug_timer_.when, pulled_at_);
    enum class Kind : uint8_t { None, Stick, Keyboard, Camera } kind = stick() ? Kind::Stick : keyboard() ? Kind::Keyboard : camera() ? Kind::Camera : Kind::None;
    s(kind);
    if (s.loading) {
        if (kind == Kind::Stick) s.check(stick());  // the disk is given by the program around the machine
        else if (kind == Kind::Keyboard) { if (!keyboard()) plug_keyboard(); }
        else if (kind == Kind::Camera) { if (!camera()) plug_camera(); }
        else if (kind == Kind::None) { s.check(!stick()); ports_[1].device.reset(); }
        else s.check(false);
        if (!s.ok) return;
        changed(0x04);
    }
    for (Port& p : ports_) {
        s(p.seen, p.status);
        if (p.device) p.device->state(s);
    }
}

}  // namespace emu
