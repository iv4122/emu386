#include "machine.h"

#include <cstring>

namespace emu {
namespace {
constexpr uint32_t kVideo = 0xA0000, kShadow = 0xC0000, kHigh = 0x100000;
constexpr uint32_t kRomWindow = 0x20000;  // the last 128 KB of the BIOS also appear at E0000-FFFFF
}

Machine::Machine(MachineConfig c)
    : Bus(c.ram_mb << 20), config(std::move(c)), cpu(*this), clock(cpu), audio(*this), pic(*this), pit(*this), dma(*this), rtc(*this),
      keyboard(*this), pci(*this), ide(*this), floppy(*this), vga(*this, config.video), fw_cfg(*this), misc(*this) {
    clock.set_speed(config.mips);
    config.bios.resize((config.bios.size() + 0xFFFF) & ~size_t(0xFFFF), 0xFF);
    if (config.profile == Profile::Nt) {
        power = std::make_unique<PowerManagement>(*this);
        add_acpi_tables();
    }
    if (config.sound == SoundCard::Sb16) sb16 = std::make_unique<Sb16>(*this);
    if (config.sound == SoundCard::Ac97) ac97 = std::make_unique<Ac97>(*this);
    if (config.network == NetworkCard::Rtl8029) network = std::make_unique<Rtl8029>(*this, config.nat);
    if (config.usb == UsbController::Uhci) usb = std::make_unique<Uhci>(*this, std::move(config.stick));
    map_io(&misc, 0x80, 1);
    map_io(&misc, 0x92, 1);
    map_io(&misc, 0xF0, 1);
    map_io(&misc, 0x402, 1);
    map_io(&misc, 0x8900, 2);
    reset();
}

void Machine::reset() {
    reset_wanted_ = false;
    misc.port92 = 0;
    a20_[0] = true;  // the keyboard controller starts with the gate open
    a20_[1] = false;
    pic.reset();
    pit.reset();
    dma.reset();
    rtc.reset();
    keyboard.reset();
    pci.reset();
    ide.reset();
    floppy.reset();
    vga.reset();
    fw_cfg.reset();
    if (power) power->reset();
    if (sb16) sb16->reset();
    if (ac97) ac97->reset();
    if (network) network->reset();
    if (usb) usb->reset();
    cpu.set_a20(true);
    cpu.irq_line = false;
    cpu.reset();
}

void Machine::run_for(uint64_t ns) {
    const uint64_t end = clock.now_ps() + ns * 1000;
    while (clock.now_ps() < end) {
        clock.run_due();
        if (reset_wanted_ || cpu.shutdown) {  // a shut-down CPU makes a PC reset
            resets_++;
            reset();
        }
        const uint64_t until = std::min(end, clock.next_ps());
        if (until > clock.now_ps()) clock.run_cpu(until);
        if (off_wanted_) {  // only here, because the CPU finishes its block of instructions first
            off_wanted_ = false;
            cpu.halted = true;
            cpu.eflags &= ~F_IF;
        }
        if (cpu.halted && !cpu.shutdown && !(cpu.irq_line && cpu.eflags & F_IF)) clock.skip_to(std::min(end, clock.next_ps()));
    }
    audio.update();
}

void Machine::key(uint16_t code, bool down) {
    UsbKeyboard* other = usb ? usb->keyboard() : nullptr;
    // A key goes up on the keyboard on which it went down
    if (other && (!down || usb->keyboard_ready()) && other->key(code, down)) return;
    keyboard.key(code, down);
}
void Machine::point(int x, int y, int wheel, int buttons) {
    if (!usb) return;
    // Windows 98 ignores the wheel of a tablet, but not that of the PS/2 mouse beside it
    const bool other = keyboard.has_wheel();
    usb->tablet().point(x, y, other ? 0 : wheel, buttons);
    if (other && wheel) keyboard.mouse(0, 0, wheel, 0);
}
bool Machine::typing() const { return usb && usb->keyboard_ready() ? usb->keyboard()->typing() : keyboard.typing(); }

// --- memory

void Machine::set_shadow(int block, bool read_ram, bool write_ram) {
    const uint32_t at = kShadow + uint32_t(block) * 0x4000;
    uint8_t* memory = ram().data() + at;
    uint8_t* rom = at >= kHigh - kRomWindow ? config.bios.data() + config.bios.size() - (kHigh - at) : nullptr;
    uint8_t* const read = read_ram ? memory : rom;
    uint8_t* const write = write_ram ? memory : nullptr;
    if (shadow_read_[size_t(block)] == read && shadow_write_[size_t(block)] == write) return;
    shadow_read_[size_t(block)] = read;
    shadow_write_[size_t(block)] = write;
    cpu.flush_tlb();
    cpu.flush_code();
}

void Machine::set_a20(int source, bool open) {
    a20_[source] = open;
    cpu.set_a20(a20_[0] || a20_[1]);
}

uint8_t* Machine::page(uint32_t phys, bool write) {
    if (phys < kVideo) return ram().data() + phys;
    if (phys < kHigh) {
        if (phys < kShadow) return vga.page(phys, write);
        uint8_t* block = (write ? shadow_write_ : shadow_read_)[(phys - kShadow) >> 14];
        return block ? block + (phys & 0x3FFF) : nullptr;
    }
    if (phys < ram().size()) return ram().data() + phys;
    const uint32_t below_top = 0u - phys;
    if (!write && below_top <= config.bios.size()) return config.bios.data() + config.bios.size() - below_top;
    return vga.page(phys, write);
}

uint32_t Machine::mmio_read(uint32_t phys, int size) {
    return vga.owns(phys) ? vga.memory_read(phys, size) : ~0u;
}

void Machine::mmio_write(uint32_t phys, uint32_t value, int size) {
    if (vga.owns(phys)) vga.memory_write(phys, value, size);
}

void Machine::dma_read(uint32_t phys, void* data, size_t size) {
    auto to = static_cast<uint8_t*>(data);
    while (size) {
        const size_t off = phys & 0xFFF, n = std::min(size, 0x1000 - off);
        if (const uint8_t* p = page(phys & ~0xFFFu, false)) std::memcpy(to, p + off, n);
        else std::memset(to, 0xFF, n);
        phys += uint32_t(n);
        to += n;
        size -= n;
    }
}

// --- ports

void Machine::map_io(IoDevice* device, uint16_t first, int count) {
    for (int n = 0; n < count; n++) ports_[uint16_t(first + n)] = device;
}

uint32_t Machine::io_read(uint16_t port, int size) {
    IoDevice* d = ports_[port];
    if (size == 1 || (d && d->wide(port))) return d ? d->io_read(port, size) : ~0u;
    uint32_t v = 0;
    for (int n = 0; n < size; n++) v |= (io_read(uint16_t(port + n), 1) & 0xFF) << (8 * n);
    return v;
}

void Machine::io_write(uint16_t port, uint32_t value, int size) {
    IoDevice* d = ports_[port];
    if (size == 1 || (d && d->wide(port))) {
        if (d) d->io_write(port, value, size);
        return;
    }
    for (int n = 0; n < size; n++) io_write(uint16_t(port + n), value >> (8 * n) & 0xFF, 1);
}

uint32_t Machine::Misc::io_read(uint16_t port, int) {
    return port == 0x92 ? port92 : port == 0x402 ? 0xE9 : port == 0xF0 ? 0xFF : post;
}

void Machine::Misc::io_write(uint16_t port, uint32_t value, int) {
    if (port == 0x402) {
        if (m.config.bios_log) m.config.bios_log(char(value));
    } else if (port == 0x92) {
        if (value & 1 && !(port92 & 1)) m.request_reset();
        port92 = uint8_t(value);
        m.set_a20(1, value & 2);
    } else if (port == 0x8900 || port == 0x8901) {  // power switch, used by our BIOS like the power register of a real chipset: bit 13 is "off"
        if (port == 0x8900 || !(value & 0x20)) return;
        m.switch_off();
    } else if (port == 0xF0) {  // the handler of interrupt 13 has seen the coprocessor error
        m.pic.set(13, false);
        m.cpu.fpu.ignore_error = true;
    } else {
        post = uint8_t(value);
    }
}

}  // namespace emu
