// USB 1.1 controller of the PIIX3 (UHCI) with its two sockets. In the first one is always the tablet, the second one is free.
// Every millisecond the controller works through a list that the guest keeps in memory: "Universal Host Controller Interface
// Design Guide", revision 1.1.
#pragma once
#include <memory>

#include "../devices/device.h"
#include "../devices/pci.h"
#include "../machine/clock.h"
#include "camera.h"
#include "hid.h"
#include "stick.h"

namespace emu {

class Uhci : public IoDevice, public PciDevice {
public:
    Uhci(Machine& m, std::unique_ptr<Disk> stick);
    void reset();
    void state(StateIo& s);

    // The second socket. What was in it is pulled out first, and the guest gets a second to notice that.
    void plug_stick(std::unique_ptr<Disk> disk);  // null: leave the socket empty
    void plug_keyboard();
    void plug_camera();
    void use_camera(bool on) { if (on && !plugged()) plug_camera(); else if (!on && camera()) plug_stick(nullptr); }
    UsbCamera::Source camera_source;              // where a camera gets its pictures from. Null: they are grey
    UsbStick* stick() const { return dynamic_cast<UsbStick*>(plugged()); }
    UsbKeyboard* keyboard() const { return dynamic_cast<UsbKeyboard*>(plugged()); }
    UsbCamera* camera() const { return dynamic_cast<UsbCamera*>(plugged()); }
    Disk* stick_disk() const { return stick() ? stick()->disk() : nullptr; }

    // The guest has a driver for the tablet or the keyboard and asks it for news. If not, the PS/2 devices have to do.
    bool pointer_ready() const { return running() && ports_[0].enabled() && tablet_->in_use(); }
    bool keyboard_ready() const { return running() && ports_[1].enabled() && keyboard() && keyboard()->in_use(); }
    UsbTablet& tablet() { return *tablet_; }
    std::string describe() const;

    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    bool wide(uint16_t) const override { return true; }
    using PciDevice::changed;
    void changed(int at) override;

private:
    static constexpr int kSlot = 1, kFunction = 2, kPin = 3;
    enum : uint16_t { RUN = 1, RESET = 2, RESET_ALL = 4, SUSPEND_ALL = 8, RESUME_ALL = 0x10 };                        // command
    enum : uint16_t { DONE = 1, FAILED = 2, RESUMED = 4, BROKEN = 0x10, HALTED = 0x20 };                              // status
    enum : uint16_t { THERE = 1, CHANGED = 2, ENABLED = 4, ENABLE_CHANGED = 8, WOKEN = 0x40, ALWAYS = 0x80, PORT_RESET = 0x200, SUSPENDED = 0x1000 };
    struct Port {
        std::unique_ptr<UsbDevice> device;
        bool seen = false;       // the guest sees it: not in the second after the last one was pulled out
        uint16_t status = ALWAYS;
        bool enabled() const { return (status & (ENABLED | SUSPENDED)) == ENABLED; }
    };
    enum class Next : uint8_t { Advance, Stay, Again };

    bool running() const { return command_ & RUN && !(command_ & (SUSPEND_ALL | RESET_ALL)); }
    UsbDevice* plugged() const { return ports_[1].device.get(); }
    void plug(std::unique_ptr<UsbDevice> device);
    void connect(Port& p);
    void restart();              // the registers, and everything is plugged in anew
    void woken(Port& p);
    void write16(int at, uint16_t value, uint16_t mask);
    uint16_t read16(int at) const;
    void update_irq();
    void schedule();
    void frame();
    void work();                 // the list of this millisecond
    bool transfer(uint32_t at, uint32_t& next, bool queue, int& left);
    UsbDevice* find(int address) const;

    Machine& m_;
    Timer timer_, plug_timer_;
    uint16_t ports_base_ = 0;
    Port ports_[2];
    UsbTablet* tablet_;
    uint64_t pulled_at_ = 0;     // ns

    uint16_t command_ = 0, status_ = HALTED, interrupts_ = 0, frame_ = 0;
    uint32_t list_ = 0;
    uint8_t length_ = 0x40;
    bool finished_ = false, short_ = false;  // why DONE is set: a packet with a mark has ended, or one was shorter than expected
};

}  // namespace emu
