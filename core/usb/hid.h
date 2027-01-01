// USB tablet and keyboard. The tablet says where the finger is on the screen, a mouse only how far it has moved. So the pointer
// of the guest is exactly where the finger is. Every Windows since 98 has the drivers.
#pragma once
#include <algorithm>
#include <array>
#include <deque>

#include "device.h"

namespace emu {

class UsbHid : public UsbDevice {
public:
    void frame() override;
    void state(StateIo& s) override;
    bool in_use() const { return configured() && unasked_ < 1000; }  // the guest looks at it

protected:
    UsbHid(const Identity& identity, bool boot, int protocol, std::vector<uint8_t> description, uint8_t size);
    static constexpr int kReport = 8;  // largest size
    using Report = std::array<uint8_t, kReport>;
    void reset() override;
    bool answer(const Request& r, std::vector<uint8_t>& data) override;
    bool accept(const Request& r, const std::vector<uint8_t>& data) override;
    int send(int endpoint, uint8_t* data, int size) override;
    void tell(const Report& r);

    const std::vector<uint8_t> description_;
    const uint8_t size_;            // of a report
    const bool boot_;               // has the simple protocol for the BIOS
    std::deque<Report> waiting_;    // not fetched yet
    Report now_{};
    uint8_t protocol_ = 1, idle_ = 0, lights_ = 0;
    uint32_t quiet_ = 0;            // ms since the last report
    uint32_t unasked_ = 1000;       // ms since the guest asked for news
};

class UsbTablet : public UsbHid {
public:
    UsbTablet();
    const char* name() const override { return "tablet"; }
    static constexpr int kMax = 0x7FFF;
    void point(int x, int y, int wheel, int buttons);   // 0 to kMax from the left and the top. Buttons: 1 left, 2 right, 4 middle. Wheel: up is positive
};

class UsbKeyboard : public UsbHid {
public:
    UsbKeyboard();
    const char* name() const override { return "keyboard"; }
    bool key(uint16_t code, bool down);  // codes as in Keyboard::key. False: it does not have this key, or the key was not down
    bool typing() const { return !waiting_.empty(); }
    uint8_t lights() const { return lights_; }  // 1 Num Lock, 2 Caps Lock, 4 Scroll Lock
    void state(StateIo& s) override;

private:
    void reset() override { UsbHid::reset(); held_.clear(); modifiers_ = 0; }
    std::deque<uint8_t> held_;      // in the order they were pressed
    uint8_t modifiers_ = 0;
};

// Where the middle of a pixel is for the tablet
constexpr int pointer_place(int pixel, int pixels) { return int(((2 * int64_t(pixel) + 1) * UsbTablet::kMax) / (2 * std::max(pixels, 1))); }

}  // namespace emu
