// The graphics card: a standard VGA with 256 KB of memory, or a Cirrus Logic GD5446 with 4 MB, which is a VGA with many additions:
// modes with up to 24 bits per pixel, linear memory, a mouse pointer in hardware, and a blitter.
// vga.cpp has the VGA, cirrus.cpp the additions.
#pragma once
#include <string>
#include <vector>

#include "blitter.h"
#include "pci.h"

namespace emu {

enum class VideoCard : uint8_t { Vga, Cirrus };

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

// Everything the picture depends on, apart from the memory.
struct VgaRegisters {
    uint32_t memory_size_ = 0;
    uint8_t seq_[32] = {}, crtc_[128] = {}, gc_[64] = {}, attr_[32] = {}, dac_[768] = {};
    uint8_t attr_index_ = 0, dac_mask_ = 0xFF;
    uint8_t hidden_dac_ = 0;                // format of the pixels
    uint16_t pointer_x_ = 0, pointer_y_ = 0;
    uint8_t pointer_colors_[6] = {};        // background, foreground
};

// The picture. It can be copied, so that another thread can draw it while the guest goes on.
class VgaPicture : protected VgaRegisters {
public:
    void render(Frame& out, uint64_t now) const;  // `now`: guest time, for what blinks
    static uint64_t blink_phase(uint64_t now) { return now / (266 * 1000 * 1000); }
    bool text_mode() const { return !packed() && !(gc_[6] & 1); }
    TextScreen cells() const;  // empty in graphics modes
    void copy_to(VgaPicture& to) const;              // only the memory that matters for the picture
    bool same_memory(const VgaPicture& copy) const;  // has the visible memory stayed the same since copy_to()?

protected:
    // --- VGA
    uint32_t start_address() const { return uint32_t(crtc_[0x0C]) << 8 | crtc_[0x0D]; }
    uint32_t cell_mask() const { return packed_card() && crtc_[0x1B] & 2 ? 0x3FFFF : 0xFFFF; }  // size of a plane - 1. Cirrus cards can use 1 MB without packed pixels
    uint32_t cell_address(uint32_t counter) const;  // memory address counter -> address in each plane
    uint32_t color(int attribute_color) const;
    uint32_t palette(uint8_t index) const;
    int char_width() const { return seq_[1] & 1 ? 8 : 9; }
    int visible_lines() const { return (crtc_[0x12] | (crtc_[7] & 2) << 7 | (crtc_[7] & 0x40) << 3) + 1; }
    void render_vga(Frame& out, uint64_t now) const;
    // --- Cirrus
    bool packed_card() const { return memory_size_ > 256 * 1024; }
    bool packed() const { return seq_[7] & 1 && packed_card(); }  // whole pixels one after the other in memory, no planes
    int pixel_bytes() const;
    int packed_width() const;
    int packed_height() const { return visible_lines() * (crtc_[0x1A] & 1 ? 2 : 1); }       // twice for interlaced modes
    int packed_repeat() const { return ((crtc_[9] & 31) + 1) * (crtc_[9] & 0x80 ? 2 : 1); }  // how often a line is shown
    int split() const { return crtc_[0x18] | (crtc_[7] & 0x10) << 4 | (crtc_[9] & 0x40) << 3; }  // after this line, the picture goes on at address 0
    uint32_t packed_pitch() const { return (crtc_[0x13] | (crtc_[0x1B] & 0x10u) << 4) * 8u; }
    uint32_t packed_start() const { return (start_address() | (crtc_[0x1B] & 1u) << 16 | (crtc_[0x1B] & 0xCu) << 15 | (crtc_[0x1D] & 0x80u) << 12) * 4; }
    void visible(uint32_t& from, uint32_t& size) const;  // the part of the memory that matters
    void render_packed(Frame& out) const;
    void draw_pointer(Frame& out) const;
    const uint8_t* pointer_pattern() const;
    static uint32_t dac_color(const uint8_t* c) {  // 6 bits each -> 8 bits, red in the lowest byte
        auto wide = [](uint8_t v) { return uint32_t(v << 2 | v >> 4); };
        return wide(c[0]) | wide(c[1]) << 8 | wide(c[2]) << 16;
    }

    static constexpr uint32_t kSpare = Blitter::kLongest;  // the memory is longer than its size, so that a line may go past the end
    std::vector<uint8_t> memory_;        // plane p of address a is at a * 4 + p
    uint32_t origin_ = 0;                // a copy has only a part of the memory, which begins here
    std::vector<uint8_t> pointer_copy_;  // in a copy: the pattern of the mouse pointer
};

class Vga : public IoDevice, public PciDevice, public VgaPicture {
public:
    Vga(Machine& m, VideoCard card);
    void reset();
    void state(StateIo& s);
    void render(Frame& out) const;
    const VgaPicture& picture() const { return *this; }
    bool cirrus() const { return card_ == VideoCard::Cirrus; }
    std::string describe() const;  // the registers, for finding mistakes

    // Has the picture changed since the copy was made? The guest can write directly to the memory of the Cirrus card.
    bool changed_since(uint64_t version, const VgaPicture& copy);
    uint64_t version() const { return version_; }  // changes whenever the picture may have changed in any other way

    // --- memory. A000:0 to B000:FFFF, and the two areas that the PCI bus gives to a Cirrus card
    bool owns(uint32_t phys) const { return (phys >= 0xA0000 && phys < 0xC0000) || phys - linear_ < linear_size_ || phys - registers_ < registers_size_; }
    uint8_t* page(uint32_t phys, bool write);  // as Bus::page()
    uint32_t memory_read(uint32_t phys, int size);
    void memory_write(uint32_t phys, uint32_t value, int size);

    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    using PciDevice::changed;
    void changed(int at) override;  // the PCI bus has moved the card

private:
    static constexpr uint32_t kLinearSize = 32 << 20, kCirrusMemory = 4 << 20;
    bool window(uint32_t& at) const;    // false if the address is outside the memory window
    uint8_t read_byte(uint32_t at);
    void write_byte(uint32_t at, uint8_t v);
    uint8_t read_planes(uint32_t at);
    void write_planes(uint32_t at, uint8_t v);
    uint8_t status() const;
    uint64_t dot_clock() const;  // in kHz

    // --- Cirrus
    void reset_cirrus();
    void cirrus_state(StateIo& s);
    bool read_extension(uint16_t port, uint8_t& v);   // false: as in a standard VGA
    bool write_extension(uint16_t port, uint8_t v);
    uint8_t read_gc(int index) const;
    void write_gc(int index, uint8_t v);
    uint32_t bank(uint32_t at) const;                 // address in the window -> address in memory
    uint8_t read_packed(uint32_t at);
    void write_packed(uint32_t at, uint8_t v);
    uint32_t card_read(uint32_t phys, int size);      // in the two areas of the PCI bus
    void card_write(uint32_t phys, uint32_t value, int size);
    uint32_t read_blit_registers(uint32_t at, int size) const;
    void blit_registers(uint32_t at, uint32_t value, int size);
    bool register_window(uint32_t at) const { return (seq_[0x17] & 0x44) == 4 && at >= 0x18000 && at < 0x1C000; }
    bool registers_at_top() const { return (seq_[0x17] & 0x44) == 0x44; }
    bool feeds_blitter(bool second) const { return blitter_.waiting() && !(gc_[0x31] & 0x20) && second == bool(gc_[0x31] & 0x40); }  // writes to the memory
    void blitter_data(uint32_t value, int size);
    void blit();
    void settle();                                    // after a change of registers: may the processor still use the memory directly?
    void stop_direct(bool reads);

    Machine& m_;
    const VideoCard card_;
    uint64_t version_ = 0;
    uint8_t latch_[8] = {};
    uint8_t misc_ = 0, seq_index_ = 0, crtc_index_ = 0, gc_index_ = 0, feature_ = 0, dac_state_ = 0;
    uint16_t dac_read_ = 0, dac_write_ = 0;  // index * 3 + component
    bool attr_data_ = false;
    Blitter blitter_;
    bool queued_ = false;                    // the next rectangle waits until the blitter has finished this one
    uint8_t hidden_reads_ = 0;               // reads of 3C6h in a row: after four, the hidden register is there
    uint32_t linear_ = 0, linear_size_ = 0, registers_ = 0, registers_size_ = 0;
    uint32_t direct_ = 0;                    // state of the registers that direct access depends on, 0: none
    bool lent_[2] = {};                      // the processor may have addresses of the memory for reading, writing
};

}  // namespace emu
