// Standard VGA with 256 KB of memory.
#pragma once
#include <string>
#include <vector>

#include "device.h"

namespace emu {

struct Frame {
    int width = 0, height = 0;
    std::vector<uint8_t> rgb;  // 3 bytes per pixel
};

struct TextScreen {
    int columns = 0, rows = 0, cursor = -1;
    std::vector<uint16_t> cells;             // character, and attribute in the upper byte
    std::vector<std::string> lines() const;  // as UTF-8, without spaces at the end
    static std::string utf8(uint8_t c);
};

// Everything the picture depends on. It can be copied, so that another thread can draw it while the guest goes on.
class VgaPicture {
public:
    void render(Frame& out, uint64_t now) const;  // `now`: guest time, for what blinks
    static uint64_t blink_phase(uint64_t now) { return now / (266 * 1000 * 1000); }
    bool text_mode() const { return !(gc_[6] & 1); }
    TextScreen cells() const;  // empty in graphics modes

protected:
    uint32_t start_address() const { return uint32_t(crtc_[0x0C]) << 8 | crtc_[0x0D]; }
    uint32_t cell_address(uint32_t counter) const;  // memory address counter -> address in each plane
    uint32_t color(int attribute_color) const;
    uint32_t palette(uint8_t index) const;
    int char_width() const { return seq_[1] & 1 ? 8 : 9; }
    int visible_lines() const { return (crtc_[0x12] | (crtc_[7] & 2) << 7 | (crtc_[7] & 0x40) << 3) + 1; }

    std::vector<uint8_t> memory_ = std::vector<uint8_t>(256 * 1024);  // plane p of address a is at a * 4 + p
    uint8_t seq_[8] = {}, crtc_[32] = {}, gc_[16] = {}, attr_[32] = {}, dac_[768] = {};
    uint8_t attr_index_ = 0, dac_mask_ = 0xFF;
};

class Vga : public IoDevice, public VgaPicture {
public:
    explicit Vga(Machine& m);
    void reset();
    void state(StateIo& s);
    void render(Frame& out) const;
    const VgaPicture& picture() const { return *this; }
    uint64_t version() const { return version_; }  // changes whenever the picture may have changed

    // `at` counts from A0000
    uint32_t memory_read(uint32_t at, int size);
    void memory_write(uint32_t at, uint32_t value, int size);
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;

private:
    bool window(uint32_t& at) const;    // false if the address is outside the memory window
    uint8_t read_byte(uint32_t at);
    void write_byte(uint32_t at, uint8_t v);
    uint8_t status() const;

    Machine& m_;
    uint64_t version_ = 0;
    uint8_t latch_[4] = {};
    uint8_t misc_ = 0, seq_index_ = 0, crtc_index_ = 0, gc_index_ = 0, feature_ = 0, dac_state_ = 0;
    uint16_t dac_read_ = 0, dac_write_ = 0;  // index * 3 + component
    bool attr_data_ = false;
};

}  // namespace emu
