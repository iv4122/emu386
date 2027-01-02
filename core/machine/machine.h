// The PC: memory map, port dispatch and main loop around the CPU and the devices.
#pragma once
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../devices/ac97.h"
#include "../devices/audio.h"
#include "../devices/dma.h"
#include "../devices/floppy.h"
#include "../devices/fwcfg.h"
#include "../devices/ide.h"
#include "../devices/keyboard.h"
#include "../devices/microphone.h"
#include "../devices/pci.h"
#include "../devices/pic.h"
#include "../devices/pit.h"
#include "../devices/power.h"
#include "../devices/rtc.h"
#include "../devices/rtl8029.h"
#include "../devices/sb16.h"
#include "../devices/vga.h"
#include "../disk/disk.h"
#include "../usb/uhci.h"
#include "clock.h"

namespace emu {

// Win98: a PC from 1998 without ACPI, with a Pentium at 200 MHz. It never changes, because Windows 98 would look for new hardware.
// Nt: for Windows 2000 and XP. ACPI, and a Pentium III at 500 MHz.
enum class Profile : uint8_t { Win98, Nt };
enum class SoundCard : uint8_t { None, Sb16, Ac97 };
enum class NetworkCard : uint8_t { None, Rtl8029 };
enum class UsbController : uint8_t { None, Uhci };

struct MachineConfig {
    Profile profile = Profile::Win98;
    uint32_t ram_mb = 64;
    std::string boot = "cda";  // boot order: c = hard disk, d = CD, a = floppy, u = USB stick
    std::unique_ptr<Disk> hard_disk[2], cd, floppy[2], stick;
    std::vector<uint8_t> bios, vga_bios;
    int64_t start_time = 928281600;  // clock at power-on, seconds since 1970 in local time (2 June 1999)
    uint32_t mips = 100;             // guest speed that the guest clock is based on
    VideoCard video = VideoCard::Vga;
    SoundCard sound = SoundCard::None;
    NetworkCard network = NetworkCard::None;
    UsbController usb = UsbController::None;  // needed for the stick
    Nat::Options nat;
    std::function<void(char)> bios_log;
};

class Machine : public Bus {
public:
    explicit Machine(MachineConfig config);

    void run_for(uint64_t ns);  // guest time
    void request_reset() { reset_wanted_ = true; cpu.stop(); }
    // The guest has switched itself off: halted with interrupts off, so nothing can wake it up again. The power switch
    // (port 8900h) leaves the CPU in this state too.
    void switch_off() { off_wanted_ = true; cpu.stop(); }  // what the power switch does
    bool stopped() const { return cpu.halted && !(cpu.eflags & F_IF); }
    uint64_t resets() const { return resets_; }

    // --- save states (state.cpp). Only between two calls of run_for().
    // The state belongs to the contents the disks have now: after the guest's next write it can't be loaded any more.
    // `note` is for the program around the machine, for example which CD was in the drive.
    bool save_state(const std::string& path, const std::string& note, std::string& error);
    // For a new machine with the same memory size and disks. After a failure the machine must not be used.
    bool load_state(const std::string& path, std::string& error);
    static bool state_note(const std::string& path, std::string& note, std::string& error);
    uint64_t fingerprint();  // equal if two machines are in the same state, apart from their disks
    std::array<Disk*, 6> media();  // two hard disks, CD, two floppies, USB stick. Null: none

    // From the user, see Keyboard. They go to the USB devices, if the guest uses these
    void key(uint16_t code, bool down);
    void point(int x, int y, int wheel, int buttons);  // the finger, see UsbTablet::point
    bool typing() const;           // the guest has not fetched all key codes yet

    void set_shadow(int block, bool read_ram, bool write_ram);  // 16 KB blocks from C0000
    void set_a20(int source, bool open);                        // opened by either the keyboard controller or port 92h
    void dma_read(uint32_t phys, void* data, size_t size);      // a device reads memory

    // Bus
    uint8_t* page(uint32_t phys, bool write) override;
    bool keeps_code(uint32_t phys) override { return !vga.owns(phys); }
    uint32_t mmio_read(uint32_t phys, int size) override;
    void mmio_write(uint32_t phys, uint32_t value, int size) override;
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    uint32_t io_read_block(uint16_t port, uint8_t* to, uint32_t count, int size) override { return ports_[port] ? ports_[port]->io_read_block(port, to, count, size) : 0; }
    uint32_t io_write_block(uint16_t port, const uint8_t* from, uint32_t count, int size) override { return ports_[port] ? ports_[port]->io_write_block(port, from, count, size) : 0; }
    void map_io(IoDevice* device, uint16_t first, int count);

    MachineConfig config;

private:
    struct SystemCpu : Cpu {
        Machine& m;
        const uint64_t cycle;  // in picoseconds
        SystemCpu(Machine& machine)
            : Cpu(machine, machine.config.profile == Profile::Nt ? Model::PentiumIII : Model::Pentium), m(machine), cycle(machine.config.profile == Profile::Nt ? 2000 : 5000) {}
        int irq_ack() override { return m.pic.ack(); }
        uint64_t tsc() override { return m.clock.now_ps() / cycle; }
        void coprocessor_error() override { m.pic.set(13, true); }
    };
    struct Misc : IoDevice {  // POST code, port 92h, coprocessor error, power switch, and the BIOS log
        Machine& m;
        uint8_t port92 = 0, post = 0;
        explicit Misc(Machine& machine) : m(machine) {}
        uint32_t io_read(uint16_t port, int size) override;
        void io_write(uint16_t port, uint32_t value, int size) override;
    };
    void reset();
    void add_acpi_tables();  // acpi.cpp
    template <class F> void sections(F&& each);
    std::vector<IoDevice*> ports_ = std::vector<IoDevice*>(0x10000, nullptr);
    std::array<uint8_t*, 16> shadow_read_{}, shadow_write_{};
    bool a20_[2] = {};
    bool reset_wanted_ = false, off_wanted_ = false;
    uint64_t resets_ = 0;

public:
    SystemCpu cpu;
    Clock clock;
    Audio audio;
    Microphone microphone;
    Pic pic;
    Pit pit;
    Dma dma;
    Rtc rtc;
    Keyboard keyboard;
    Pci pci;
    Ide ide;
    Floppy floppy;
    Vga vga;
    FwCfg fw_cfg;
    Misc misc;
    std::unique_ptr<PowerManagement> power;  // null: none
    std::unique_ptr<Sb16> sb16;
    std::unique_ptr<Ac97> ac97;
    std::unique_ptr<Rtl8029> network;
    std::unique_ptr<Uhci> usb;
};

}  // namespace emu
