// What a Cirrus Logic GD5446 adds to the VGA. Names like SR7 or GR31 are those of its "Technical Reference Manual" (November 1996):
// SR: sequencer, seq_. CR: crtc_. GR: graphics controller, gc_. This is "revision B", with two areas on the PCI bus.
#include <algorithm>
#include <cstring>

#include "../machine/machine.h"

namespace emu {
namespace {

// Blitter registers in memory: the number of the graphics controller register at each address
constexpr uint8_t kBlitRegisters[0x20] = {
    0x00, 0x10, 0x12, 0x14, 0x01, 0x11, 0x13, 0x15, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
    0x28, 0x29, 0x2A, 0xFF, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0xFF, 0x32, 0x33, 0x34, 0x35, 0xFF, 0xFF,
};
constexpr uint32_t kStart = 0x40;  // GR31 is apart from the others

}  // namespace

void Vga::reset_cirrus() {
    static constexpr uint8_t kClocks[8] = {0x66, 0x5B, 0x45, 0x7E, 0x3B, 0x2F, 0x30, 0x33};  // 25.2, 28.3, 41.2 and 36.1 MHz
    std::memcpy(seq_ + 0x0B, kClocks, 4);
    std::memcpy(seq_ + 0x1B, kClocks + 4, 4);
    seq_[6] = 0x0F;
    seq_[0x0F] = 0x98;  // 4 MB of memory, 64 bits wide
    seq_[0x15] = 4;     // where its BIOS would note the same
    seq_[0x17] = 0x20;  // on the PCI bus
    seq_[0x1F] = 0x2D;  // memory clock
    gc_[0x18] = 0x0F;
    hidden_dac_ = hidden_reads_ = 0;
    pointer_x_ = pointer_y_ = 0;
    queued_ = false;
    blitter_.cancel();
    set(0x04, 0, 2);
    set(0x06, 0x0200, 2);
    set(0x10, 0, 4);
    set(0x14, 0, 4);
    changed(0x04);
    settle();
}

void Vga::changed(int at) {
    if (at > 0x07 && (at < 0x10 || at > 0x17)) return;
    const bool on = reg[4] & 2;
    linear_ = get32(0x10);
    registers_ = get32(0x14);
    linear_size_ = on && linear_ ? kLinearSize : 0;
    registers_size_ = on && registers_ ? 0x1000 : 0;
    lent_[0] = lent_[1] = false;
    m_.cpu.flush_tlb();
}

// --- ports

bool Vga::read_extension(uint16_t port, uint8_t& v) {
    if (port != 0x3C6) hidden_reads_ = 0;
    const bool color = misc_ & 1;
    switch (port) {
        case 0x3C4:
            v = seq_index_;
            if ((v & 0x1E) == 0x10) v = uint8_t((v & 0x1F) | (v & 1 ? pointer_y_ : pointer_x_) << 5);
            return true;
        case 0x3C5: {
            const int n = seq_index_ & 31;
            v = n == 0x10 ? uint8_t(pointer_x_ >> 3) : n == 0x11 ? uint8_t(pointer_y_ >> 3) : n == 8 ? uint8_t(seq_[8] | 0x84) : seq_[n];
            return true;
        }
        case 0x3C6:
            if (hidden_reads_ < 4) { hidden_reads_++; return false; }
            hidden_reads_ = 0;
            v = hidden_dac_;
            return true;
        case 0x3C9:
            if (!(seq_[0x12] & 2)) return false;
            v = 0;
            if (const int entry = dac_read_ / 3 & 15; entry == 0 || entry == 15) v = pointer_colors_[(entry ? 3 : 0) + dac_read_ % 3];
            dac_read_ = uint16_t((dac_read_ + 1) % 768);
            return true;
        case 0x3CF:
            v = read_gc(gc_index_);
            return true;
        case 0x3B5: case 0x3D5:
            if (color != (port == 0x3D5)) return false;
            switch (crtc_index_) {
                case 0x22: v = latch_[gc_[4] & 3]; return true;
                case 0x24: v = uint8_t(attr_data_ << 7); return true;
                case 0x25: v = 0; return true;
                case 0x26: v = attr_index_; return true;
                case 0x27: v = 0xB8; return true;  // which chip this is
            }
            v = crtc_[crtc_index_];
            return true;
    }
    return false;
}

bool Vga::write_extension(uint16_t port, uint8_t v) {
    const bool hidden = port == 0x3C6 && hidden_reads_ == 4, color = misc_ & 1;
    hidden_reads_ = 0;
    switch (port) {
        case 0x3C4: seq_index_ = v; return true;
        case 0x3C5: {
            const int n = seq_index_ & 31;
            if (n == 6) seq_[6] = (v & 0x17) == 0x12 ? 0x12 : 0x0F;  // older chips lock their additions with this. Programs use it to find the chip
            else if (n == 0x10) pointer_x_ = uint16_t(v << 3 | seq_index_ >> 5);
            else if (n == 0x11) pointer_y_ = uint16_t(v << 3 | seq_index_ >> 5);
            else if (n == 0x17) seq_[n] = uint8_t((v & 0xC7) | 0x20);
            else if (n != 0x18 && n != 0x19 && n != 0x1A) seq_[n] = v;
            return true;
        }
        case 0x3C6:
            if (hidden) hidden_dac_ = v;
            return hidden;
        case 0x3C9:
            if (!(seq_[0x12] & 2)) return false;
            if (const int entry = dac_write_ / 3 & 15; entry == 0 || entry == 15) pointer_colors_[(entry ? 3 : 0) + dac_write_ % 3] = v & 0x3F;
            dac_write_ = uint16_t((dac_write_ + 1) % 768);
            return true;
        case 0x3CE: gc_index_ = v & 0x3F; return true;
        case 0x3CF: write_gc(gc_index_, v); return true;
        case 0x3B4: case 0x3D4:
            if (color == (port == 0x3D4)) crtc_index_ = v & 0x7F;
            return true;
        case 0x3B5: case 0x3D5:
            if (color != (port == 0x3D5)) return true;
            if (crtc_index_ < 0x19) return false;
            if (crtc_index_ < 0x20 || crtc_index_ > 0x27) crtc_[crtc_index_] = v;
            return true;
    }
    return false;
}

uint8_t Vga::read_gc(int index) const {
    if (index != 0x31) return gc_[index];
    return uint8_t((gc_[0x31] & 0xE0) | queued_ << 4 | (blitter_.waiting() ? 3 : 0));
}

void Vga::write_gc(int index, uint8_t v) {
    switch (index) {
        case 0x0B:
            if (gc_[index] & 4 && !(v & 4)) { gc_[0] &= 15; gc_[1] &= 15; }
            gc_[index] = v;
            break;
        case 0x2A:
            gc_[index] = v & 0x3F;
            // The next rectangle is complete. In this mode it starts by itself, as soon as the blitter is free
            if (gc_[0x31] & 0x80) { if (blitter_.waiting()) queued_ = true; else blit(); }
            break;
        case 0x31:
            gc_[index] = v & 0xE0;
            if (v & 4) { blitter_.cancel(); queued_ = false; }
            else if (v & 2 && !blitter_.waiting()) blit();
            break;
        default: gc_[index] = v; break;
    }
}

// --- blitter

void Vga::blit() {
    const auto word = [&](int at) { return uint32_t(gc_[at] | gc_[at + 1] << 8); };
    Blit b;
    b.width = (word(0x20) & 0x1FFF) + 1;
    b.height = (word(0x22) & 0x7FF) + 1;
    b.to_pitch = word(0x24) & 0x1FFF;
    b.from_pitch = word(0x26) & 0x1FFF;
    b.to = word(0x28) | uint32_t(gc_[0x2A] & 0x3F) << 16;
    b.from = word(0x2C) | uint32_t(gc_[0x2E] & 0x3F) << 16;
    b.clip = gc_[0x2F];
    b.mode = gc_[0x30];
    b.rop = gc_[0x32];
    b.extra = gc_[0x33];
    static constexpr uint8_t kFore[4] = {1, 0x11, 0x13, 0x15}, kBack[4] = {0, 0x10, 0x12, 0x14};
    for (int n = 0; n < 4; n++) { b.fore[n] = gc_[kFore[n]]; b.back[n] = gc_[kBack[n]]; }
    b.key[0] = gc_[0x34];
    b.key[1] = gc_[0x35];
    blitter_.start(b);
    version_++;
}

void Vga::blitter_data(uint32_t value, int size) {
    blitter_.data(value, size);
    if (blitter_.waiting()) return;
    if (queued_) { queued_ = false; blit(); }
    settle();
}

void Vga::blit_registers(uint32_t at, uint32_t value, int size) {
    for (int n = 0; n < size; n++, at++, value >>= 8) {
        if (at == kStart) write_gc(0x31, uint8_t(value));
        else if (at < sizeof kBlitRegisters && kBlitRegisters[at] != 0xFF) write_gc(kBlitRegisters[at], uint8_t(value));
    }
    settle();
}
uint32_t Vga::read_blit_registers(uint32_t at, int size) const {
    uint32_t v = 0;
    for (int n = 0; n < size; n++, at++) {
        const int index = at == kStart ? 0x31 : at < sizeof kBlitRegisters ? kBlitRegisters[at] : 0xFF;
        v |= uint32_t(index == 0xFF ? 0xFF : read_gc(index)) << (8 * n);
    }
    return v;
}

// --- memory

// The window at A000:0 shows a part of the memory, or two halves of it two different parts.
uint32_t Vga::bank(uint32_t at) const {
    int which = 9;
    if (gc_[0x0B] & 1) {
        if (at & 0x8000) which = 10;
        at &= ~0x8000u;
    }
    return at + (uint32_t(gc_[which]) << (gc_[0x0B] & 0x20 ? 14 : 12));
}

// GRB has a mode where one byte stands for 8 pixels
uint8_t Vga::read_packed(uint32_t at) {
    if (gc_[0x0B] & 2) at <<= 3;
    else if ((gc_[0x0B] & 0x14) == 0x14) at <<= 4;
    at &= memory_size_ - 1;
    std::memcpy(latch_, &memory_[at & ~7u], 8);
    if (!(gc_[0x0B] & 8)) std::memcpy(latch_, &memory_[at & ~3u], 4);
    return memory_[at];
}

void Vga::write_packed(uint32_t at, uint8_t v) {
    const int mode = gc_[5] & 7;
    const bool wide = (gc_[0x0B] & 0x14) == 0x14;  // 16 bits per pixel
    if (gc_[0x0B] & 2) at <<= 3;
    else if (wide) at <<= 4;
    at &= memory_size_ - 1;
    if (gc_[0x0B] & 4 && mode >= 4 && mode <= 5) {  // every bit of `v` becomes a pixel
        for (int n = 0; n < 8; n++) {
            const bool on = v << n & 0x80;
            if (!(seq_[2] << n & 0x80) || (!on && mode == 4)) continue;
            if (wide) { memory_[at + uint32_t(n) * 2] = gc_[on]; memory_[at + uint32_t(n) * 2 + 1] = gc_[0x10 + on]; }
            else memory_[at + uint32_t(n)] = gc_[on];
        }
    } else if (mode == 1) {
        const int bytes = gc_[0x0B] & 8 ? 8 : 4;
        at &= ~uint32_t(bytes - 1);
        for (int n = 0; n < bytes; n++) if (seq_[2] >> (gc_[0x0B] & 4 ? n : n & 3) & 1) memory_[at + uint32_t(n)] = latch_[n];
    } else if (seq_[2] >> (at & 3) & 1) {
        memory_[at] = v;
    }
}

// The linear area: 4 MB as they are, twice more with the bytes of a word or double word in the other order, and 4 MB for
// video that are not done. Then the same once more, as a second entrance to the blitter.
uint32_t Vga::card_read(uint32_t phys, int size) {
    if (const uint32_t at = phys - registers_; at < registers_size_) {
        if (at >= 0x100) return at < 0x200 ? read_blit_registers(at & 0xFF, size) : ~0u;
        uint32_t v = 0;
        for (int n = 0; n < size; n++) v |= (at + uint32_t(n) < 0x20 ? io_read(uint16_t(0x3C0 + at + uint32_t(n)), 1) & 0xFF : 0xFF) << (8 * n);
        return v;
    }
    const uint32_t at = phys - linear_;
    if (at >= linear_size_) return ~0u;
    uint32_t v = 0;
    const uint32_t swap = at >> 22 & 3;
    for (uint32_t n = 0; n < uint32_t(size); n++) {
        const uint32_t byte = ((at + n) ^ (swap == 1 ? 1 : swap == 2 ? 3 : 0)) & (memory_size_ - 1);
        uint8_t b;
        if (registers_at_top() && byte >= memory_size_ - 0x100) b = uint8_t(read_blit_registers(byte & 0xFF, 1));
        else b = packed() && seq_[4] & 8 ? read_packed(byte) : read_planes(byte);
        v |= uint32_t(b) << (8 * n);
    }
    return v;
}

void Vga::card_write(uint32_t phys, uint32_t value, int size) {
    if (const uint32_t at = phys - registers_; at < registers_size_) {
        if (at >= 0x100) { if (at < 0x200) blit_registers(at & 0xFF, value, size); return; }
        for (int n = 0; n < size && at + uint32_t(n) < 0x20; n++) io_write(uint16_t(0x3C0 + at + uint32_t(n)), value >> (8 * n) & 0xFF, 1);
        return;
    }
    const uint32_t at = phys - linear_, swap = at >> 22 & 3;
    if (at >= linear_size_) return;
    if (registers_at_top() && (at & (memory_size_ - 1)) >= memory_size_ - 0x100) return blit_registers(at & 0xFF, value, size);
    const bool second = at >> 24;
    if (feeds_blitter(second)) {
        if (swap == 1 && size >= 2) value = (value & 0x00FF00FF) << 8 | (value >> 8 & 0x00FF00FF);
        if (swap == 2 && size == 4) value = __builtin_bswap32(value);
        return blitter_data(value, size);
    }
    if (second) return;  // no rectangle is waiting for it
    for (uint32_t n = 0; n < uint32_t(size); n++) {
        const uint32_t byte = ((at + n) ^ (swap == 1 ? 1 : swap == 2 ? 3 : 0)) & (memory_size_ - 1);
        if (packed() && seq_[4] & 8) write_packed(byte, uint8_t(value >> (8 * n)));
        else write_planes(byte, uint8_t(value >> (8 * n)));
    }
}

// --- direct access: while nothing special is switched on, the processor reads and writes the memory of the card like its own

void Vga::settle() {
    enum : uint32_t { PLAIN = 1, ALL_BYTES = 2, BLITTER = 4 };
    uint32_t now = 0;
    if (packed() && seq_[4] & 8 && !(gc_[5] & 7) && !(gc_[0x0B] & 0x1E))
        now = PLAIN | ((seq_[2] & 15) == 15 ? ALL_BYTES : 0) | (feeds_blitter(false) ? BLITTER : 0) | (seq_[0x17] & 0x44u) << 1 | (misc_ & 2u) << 3 |
              (gc_[0x0B] & 0x21u) | uint32_t(gc_[6] & 0x0C) << 22 | uint32_t(gc_[9]) << 8 | uint32_t(gc_[10]) << 16;
    if (now == direct_) return;
    const bool only_writes = !((now ^ direct_) & ~uint32_t(ALL_BYTES | BLITTER));
    direct_ = now;
    stop_direct(!only_writes);
    m_.cpu.forget_devices();
}

void Vga::stop_direct(bool reads) {
    if (!lent_[1] && !(reads && lent_[0])) return;
    m_.cpu.forget_memory(memory_.data(), memory_.size(), reads);
    lent_[1] = false;
    if (reads) lent_[0] = false;
}

uint8_t* Vga::page(uint32_t phys, bool write) {
    if (!(direct_ & 1) || (write && (direct_ & 6) != 2)) return nullptr;
    uint32_t at = phys - 0xA0000;
    if (at < 0x20000) {
        if (register_window(at) || !window(at)) return nullptr;
        at = bank(at) & (memory_size_ - 1);
    } else {
        at = phys - linear_;
        if (at >= memory_size_ || at >= linear_size_ || (registers_at_top() && at >= memory_size_ - 0x1000)) return nullptr;
    }
    lent_[write] = true;
    return &memory_[at];
}

bool Vga::changed_since(uint64_t version, const VgaPicture& copy) {
    if (version != version_) return true;
    if (!lent_[1]) return false;
    if (!same_memory(copy)) return true;
    stop_direct(false);  // the next write has to ask for a page again, so until then there is nothing to compare
    return false;
}

// --- picture

int VgaPicture::pixel_bytes() const {
    switch (seq_[7] >> 1 & 7) {
        case 0: return 1;
        case 2: return 3;
        case 4: return 4;
        default: return hidden_dac_ == 0x4A ? 1 : 2;  // 4A: a palette, and two pixels at a time
    }
}

int VgaPicture::packed_width() const {
    const int width = (crtc_[1] + 1) * 8 * (hidden_dac_ == 0x4A && (seq_[7] >> 1 & 7) == 3 ? 2 : 1);
    return std::min(width, int(kSpare) / 4);
}

void VgaPicture::visible(uint32_t& from, uint32_t& size) const {
    from = 0;
    size = (cell_mask() + 1) * 4;
    if (!packed()) return;
    from = packed_start() & (memory_size_ - 1);
    size = packed_pitch() * uint32_t((packed_height() - 1) / packed_repeat()) + uint32_t(packed_width() * pixel_bytes());
    if (from + size > memory_size_ || split() < visible_lines()) { from = 0; size = memory_size_; }
}

const uint8_t* VgaPicture::pointer_pattern() const {
    return pointer_copy_.empty() ? &memory_[memory_size_ - 0x4000 + (seq_[0x13] & (seq_[0x12] & 4 ? 0x3C : 0x3F)) * 0x100u] : pointer_copy_.data();
}

void VgaPicture::copy_to(VgaPicture& to) const {
    static_cast<VgaRegisters&>(to) = *this;
    uint32_t size;
    visible(to.origin_, size);
    const uint8_t* const first = &memory_[to.origin_];
    to.memory_.assign(first, first + size);
    to.pointer_copy_.clear();
    if (seq_[0x12] & 1) to.pointer_copy_.assign(pointer_pattern(), pointer_pattern() + 1024);
}

bool VgaPicture::same_memory(const VgaPicture& copy) const {
    uint32_t from, size;
    visible(from, size);
    return from == copy.origin_ && size == copy.memory_.size() && std::memcmp(&memory_[from], copy.memory_.data(), size) == 0 &&
           (!(seq_[0x12] & 1) || (!copy.pointer_copy_.empty() && std::memcmp(pointer_pattern(), copy.pointer_copy_.data(), 1024) == 0));
}

void VgaPicture::render_packed(Frame& out) const {
    const int width = out.width = packed_width(), height = out.height = packed_height(), bytes = pixel_bytes(), repeat = packed_repeat(), last = split();
    out.rgb.resize(size_t(width) * size_t(height) * 3);
    if (seq_[1] & 0x20 || !(attr_index_ & 0x20) || width < 64 || height < 64) return std::fill(out.rgb.begin(), out.rgb.end(), uint8_t(0));
    enum { PALETTE, RGB555, RGB565, RGB888, GRAY, RGB332 } format = PALETTE;
    if (bytes == 2) format = (hidden_dac_ & 0xC1) == 0x80 || (hidden_dac_ & 0xCF) == 0xC0 || (hidden_dac_ & 0xC0) == 0x80 ? RGB555 : RGB565;
    else if (bytes > 2) format = RGB888;
    else if ((hidden_dac_ & 0xCF) == 0xC8) format = GRAY;
    else if ((hidden_dac_ & 0xCF) == 0xC9) format = RGB332;
    uint32_t colors[256];
    if (format != RGB888)
        for (int n = 0; n < 256; n++)
            colors[n] = format == GRAY ? uint32_t(n) * 0x010101 : format == RGB332 ? uint32_t((n >> 5) * 255 / 7) | uint32_t((n >> 2 & 7) * 255 / 7) << 8 | uint32_t((n & 3) * 85) << 16 : palette(uint8_t(n));
    const auto five = [](uint32_t v) { return uint8_t(v << 3 | v >> 2); };
    const uint32_t start = packed_start(), pitch = packed_pitch();
    const size_t line = size_t(width) * 3;
    for (int y = 0; y < height; y++) {
        uint8_t* rgb = &out.rgb[size_t(y) * line];
        const bool second = y > last;  // the lower part of a split screen
        const int row = (second ? y - last - 1 : y) / repeat;
        if (repeat > 1 && y && y != last + 1 && row * repeat != (second ? y - last - 1 : y)) { std::memcpy(rgb, rgb - line, line); continue; }
        const uint8_t* p = memory_.data() + ((((second ? 0 : start) + uint32_t(row) * pitch) & (memory_size_ - 1)) - origin_);
        switch (format) {
            case RGB565:
                for (int x = 0; x < width; x++) {
                    const uint32_t v = uint32_t(p[2 * x] | p[2 * x + 1] << 8);
                    rgb[3 * x] = five(v >> 11);
                    rgb[3 * x + 1] = uint8_t((v >> 5 & 63) << 2 | (v >> 9 & 3));
                    rgb[3 * x + 2] = five(v & 31);
                }
                break;
            case RGB555:
                for (int x = 0; x < width; x++) {
                    const uint32_t v = uint32_t(p[2 * x] | p[2 * x + 1] << 8);
                    rgb[3 * x] = five(v >> 10 & 31);
                    rgb[3 * x + 1] = five(v >> 5 & 31);
                    rgb[3 * x + 2] = five(v & 31);
                    if (hidden_dac_ & 0x10 && v & 0x8000) for (int k = 0; k < 3; k++) rgb[3 * x + k] = uint8_t(colors[v & 0xFF] >> (8 * k));
                }
                break;
            case RGB888:
                for (int x = 0; x < width; x++) for (int k = 0; k < 3; k++) rgb[3 * x + k] = p[bytes * x + 2 - k];
                break;
            default:
                for (int x = 0; x < width; x++) {
                    const uint32_t c = colors[p[x]];
                    rgb[3 * x] = uint8_t(c);
                    rgb[3 * x + 1] = uint8_t(c >> 8);
                    rgb[3 * x + 2] = uint8_t(c >> 16);
                }
        }
    }
}

// Two bits per pixel: 0 transparent, 1 inverts, 2 background color, 3 foreground color.
void VgaPicture::draw_pointer(Frame& out) const {
    const int size = seq_[0x12] & 4 ? 64 : 32;
    const uint8_t* pattern = pointer_pattern();
    const uint32_t colors[2] = {dac_color(pointer_colors_), dac_color(pointer_colors_ + 3)};
    for (int y = 0; y < size && y + pointer_y_ < out.height; y++) {
        const uint8_t *first = pattern + (size == 64 ? y * 16 : y * 4), *second = first + (size == 64 ? 8 : 128);
        for (int x = 0; x < size && x + pointer_x_ < out.width; x++) {
            const bool a = first[x >> 3] << (x & 7) & 0x80, b = second[x >> 3] << (x & 7) & 0x80;
            if (!a && !b) continue;
            uint8_t* rgb = &out.rgb[(size_t(y + pointer_y_) * size_t(out.width) + size_t(x + pointer_x_)) * 3];
            for (int k = 0; k < 3; k++) rgb[k] = b ? uint8_t(colors[a] >> (8 * k)) : uint8_t(~rgb[k]);
        }
    }
}

// --- save states

void Vga::cirrus_state(StateIo& s) {
    s(reg, hidden_dac_, hidden_reads_, pointer_x_, pointer_y_, pointer_colors_, queued_);
    blitter_.state(s);
    if (!s.loading) return;
    changed(0x04);
    direct_ = 0;
    settle();
}

}  // namespace emu
