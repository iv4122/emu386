#include "../machine/machine.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace emu {
namespace {

// Code page 437, the characters of a PC's text screen
constexpr char16_t kLow[] = u" ☺☻♥♦♣♠•◘○◙♂♀♪♫☼►◄↕‼¶§▬↨↑↓→←∟↔▲▼";
constexpr char16_t kHigh[] =
    u"⌂ÇüéâäàåçêëèïîìÄÅÉæÆôöòûùÿÖÜ¢£¥₧ƒáíóúñÑªº¿⌐¬½¼¡«»░▒▓│┤╡╢╖╕╣║╗╝╜╛┐└┴┬├─┼╞╟╚╔╩╦╠═╬╧╨╤╥╙╘╒╓╫╪┘┌█▄▌▐▀αßΓπΣσµτΦΘΩδ∞φε∩≡±≥≤⌠⌡÷≈°∙·√ⁿ²■ ";
static_assert(sizeof kLow == 33 * 2 && sizeof kHigh == 130 * 2);
void add_utf8(std::string& s, uint8_t c) {
    const char16_t u = c < 32 ? kLow[c] : c < 127 ? char16_t(c) : kHigh[c - 127];
    if (u < 0x80) s += char(u);
    else if (u < 0x800) { s += char(0xC0 | u >> 6); s += char(0x80 | (u & 63)); }
    else { s += char(0xE0 | u >> 12); s += char(0x80 | (u >> 6 & 63)); s += char(0x80 | (u & 63)); }
}

uint8_t rotate_right(uint8_t v, int n) { return uint8_t(v >> n | v << (8 - n)); }

}  // namespace

Vga::Vga(Machine& m, VideoCard card) : m_(m), card_(card), blitter_(nullptr, kCirrusMemory) {
    m.map_io(this, 0x3B0, 0x30);
    memory_size_ = cirrus() ? kCirrusMemory : 256 * 1024;
    memory_.resize(memory_size_ + kSpare);
    blitter_.move_to(memory_.data());
    if (!cirrus()) return;
    identify(0x1013, 0x00B8, 0x030000, 0);
    allow(0x10, 0u - kLinearSize, 4);
    allow(0x14, 0xFFFFF000, 4);
    m.pci.attach(2, 0, this);
}

void Vga::reset() {
    misc_ = 0;
    std::memset(seq_, 0, sizeof seq_);
    std::memset(crtc_, 0, sizeof crtc_);
    std::memset(gc_, 0, sizeof gc_);
    std::memset(attr_, 0, sizeof attr_);
    seq_index_ = crtc_index_ = gc_index_ = attr_index_ = 0;
    dac_mask_ = 0xFF;
    attr_data_ = false;
    version_++;
    if (cirrus()) reset_cirrus();
}

// --- memory

bool Vga::window(uint32_t& at) const {
    if (!(misc_ & 2)) return false;
    switch (gc_[6] >> 2 & 3) {
        case 0: return true;
        case 1: return at < 0x10000;
        case 2: at -= 0x10000; return at < 0x8000;
        default: at -= 0x18000; return at < 0x8000;
    }
}

uint8_t Vga::read_byte(uint32_t at) {
    if (!window(at)) return 0xFF;
    if (!cirrus()) return read_planes(at);
    at = bank(at);
    return packed() && seq_[4] & 8 ? read_packed(at) : read_planes(at);
}
void Vga::write_byte(uint32_t at, uint8_t v) {
    if (!window(at)) return;
    if (!cirrus()) return write_planes(at, v);
    at = bank(at);
    if (packed() && seq_[4] & 8) write_packed(at, v);
    else write_planes(at, v);
}

uint8_t Vga::read_planes(uint32_t at) {
    int plane = gc_[4] & 3;
    if (seq_[4] & 8) { plane = at & 3; at &= ~3u; }                                            // 256 colors, 4 planes in a row
    else if (gc_[5] & 0x10) { plane = (plane & 2) | (at & 1); at = (at & ~1u) | (gc_[6] & 2 ? !(misc_ & 0x20) : 0); }  // odd and even planes
    std::memcpy(latch_, &memory_[(at & cell_mask()) * 4], 4);
    if (!(gc_[5] & 8)) return latch_[plane];
    uint8_t same = 0xFF;  // read mode 1: which pixels have the color to compare
    for (int p = 0; p < 4; p++)
        if (gc_[7] >> p & 1) same &= uint8_t(~(latch_[p] ^ (gc_[2] >> p & 1 ? 0xFF : 0)));
    return same;
}

void Vga::write_planes(uint32_t at, uint8_t v) {
    uint8_t planes = seq_[2] & 15;
    if (seq_[4] & 8) { planes &= uint8_t(1 << (at & 3)); at &= ~3u; }
    else if (!(seq_[4] & 4)) { planes &= at & 1 ? 0xA : 5; at = (at & ~1u) | (gc_[6] & 2 ? !(misc_ & 0x20) : 0); }
    uint8_t* cell = &memory_[(at & cell_mask()) * 4];
    const int mode = gc_[5] & 3;
    if (mode == 1) {
        for (int p = 0; p < 4; p++) if (planes >> p & 1) cell[p] = latch_[p];
        return;
    }
    const uint8_t turned = rotate_right(v, gc_[3] & 7);
    uint8_t mask = gc_[8];
    if (mode == 3) mask &= turned;
    for (int p = 0; p < 4; p++) {
        if (!(planes >> p & 1)) continue;
        uint8_t b;
        if (mode == 2) b = v >> p & 1 ? 0xFF : 0;
        else if (mode == 3 || gc_[1] >> p & 1) b = gc_[0] >> p & 1 ? 0xFF : 0;
        else b = turned;
        switch (gc_[3] >> 3 & 3) {
            case 1: b &= latch_[p]; break;
            case 2: b |= latch_[p]; break;
            case 3: b ^= latch_[p]; break;
        }
        cell[p] = uint8_t((b & mask) | (latch_[p] & ~mask));
    }
}

uint32_t Vga::memory_read(uint32_t phys, int size) {
    uint32_t v = 0;
    if (phys - 0xA0000 >= 0x20000) return card_read(phys, size);
    if (register_window(phys - 0xA0000)) return read_blit_registers(phys & 0xFF, size);
    for (int n = 0; n < size; n++) v |= uint32_t(read_byte(phys - 0xA0000 + uint32_t(n))) << (8 * n);
    return v;
}
void Vga::memory_write(uint32_t phys, uint32_t value, int size) {
    version_++;
    if (phys - 0xA0000 >= 0x20000) return card_write(phys, value, size);
    if (register_window(phys - 0xA0000)) return blit_registers(phys & 0xFF, value, size);
    if (feeds_blitter(false)) return blitter_data(value, size);
    for (int n = 0; n < size; n++) write_byte(phys - 0xA0000 + uint32_t(n), uint8_t(value >> (8 * n)));
}

// --- ports

uint64_t Vga::dot_clock() const {
    if (cirrus()) {
        const int n = misc_ >> 2 & 3, multiplier = seq_[0x0B + n] & 0x7F, divider = seq_[0x1B + n] >> 1;
        if (multiplier && divider) return uint64_t(14318 * multiplier / divider) >> (seq_[0x1B + n] & 1);
    }
    return misc_ & 4 ? 28322 : 25175;
}

// Input status 1: is the beam outside the picture, or in the vertical retrace?
uint8_t Vga::status() const {
    const uint64_t clock = dot_clock();
    const uint64_t dots = uint64_t(crtc_[0] + 5) * uint64_t(char_width()) * (seq_[1] & 8 ? 2 : 1);
    const uint64_t lines = uint64_t(crtc_[6] | (crtc_[7] & 1) << 8 | (crtc_[7] & 0x20) << 4) + 2;
    const uint64_t dot = m_.clock.now() * clock / 1000000 % (dots * lines);
    const uint64_t line = dot / dots, retrace = crtc_[0x10] | (crtc_[7] & 4) << 6 | (crtc_[7] & 0x80) << 2;
    const bool outside = line >= uint64_t(visible_lines()) || dot % dots * uint64_t(crtc_[0] + 5) / dots > crtc_[1];
    const bool vertical = line >= retrace && ((line - retrace) & 15) < 3 && line < retrace + 16;
    return uint8_t(outside | vertical << 3);
}

uint32_t Vga::io_read(uint16_t port, int) {
    const bool color = misc_ & 1;
    uint8_t value;
    if (cirrus() && read_extension(port, value)) return value;
    switch (port) {
        case 0x3C0: return attr_index_;
        case 0x3C1: return attr_[attr_index_ & 31];
        case 0x3C2: return 0x10;
        case 0x3C4: return seq_index_;
        case 0x3C5: return seq_[seq_index_ & 7];
        case 0x3C6: return dac_mask_;
        case 0x3C7: return dac_state_;
        case 0x3C8: return dac_write_ / 3;
        case 0x3C9: { const uint8_t v = dac_[dac_read_]; dac_read_ = uint16_t((dac_read_ + 1) % 768); return v; }
        case 0x3CA: return feature_;
        case 0x3CC: return misc_;
        case 0x3CE: return gc_index_;
        case 0x3CF: return gc_[gc_index_ & 15];
        case 0x3B4: case 0x3D4: return color == (port == 0x3D4) ? crtc_index_ : 0xFF;
        case 0x3B5: case 0x3D5: return color == (port == 0x3D5) ? crtc_[crtc_index_ & 31] : 0xFF;
        case 0x3BA: case 0x3DA:
            if (color != (port == 0x3DA)) return 0xFF;
            attr_data_ = false;
            return status();
        default: return 0xFF;
    }
}

void Vga::io_write(uint16_t port, uint32_t value, int) {
    const uint8_t v = uint8_t(value);
    const bool color = misc_ & 1;
    version_++;
    if (cirrus() && write_extension(port, v)) return settle();
    switch (port) {
        case 0x3C0:
            if (!attr_data_) attr_index_ = v & 0x3F;
            else if ((attr_index_ & 31) < 16) attr_[attr_index_ & 31] = v & 0x3F;
            else if ((attr_index_ & 31) < 21) attr_[attr_index_ & 31] = v;
            attr_data_ = !attr_data_;
            break;
        case 0x3C2: misc_ = v; break;
        case 0x3C4: seq_index_ = v & 7; break;
        case 0x3C5: seq_[seq_index_] = v; break;
        case 0x3C6: dac_mask_ = v; break;
        case 0x3C7: dac_read_ = uint16_t(v * 3); dac_state_ = 3; break;
        case 0x3C8: dac_write_ = uint16_t(v * 3); dac_state_ = 0; break;
        case 0x3C9: dac_[dac_write_] = v & 0x3F; dac_write_ = uint16_t((dac_write_ + 1) % 768); break;
        case 0x3BA: case 0x3DA: if (color == (port == 0x3DA)) feature_ = v; break;
        case 0x3CE: gc_index_ = v & 15; break;
        case 0x3CF: gc_[gc_index_] = v; break;
        case 0x3B4: case 0x3D4: if (color == (port == 0x3D4)) crtc_index_ = v & 31; break;
        case 0x3B5: case 0x3D5:
            if (color != (port == 0x3D5)) break;
            if (crtc_[0x11] & 0x80 && crtc_index_ < 8) {  // write protection of the timing registers
                if (crtc_index_ == 7) crtc_[7] = uint8_t((crtc_[7] & ~0x10) | (v & 0x10));
                break;
            }
            crtc_[crtc_index_] = v;
            break;
    }
    if (cirrus()) settle();
}

std::string Vga::describe() const {
    std::string out;
    char text[96];
    auto list = [&](const char* name, const uint8_t* v, int count) {
        for (int n = 0; n < count; n++) {
            if (n % 16 == 0) { std::snprintf(text, sizeof text, "%s%s%02X:", n ? "\n" : "", name, n); out += text; }
            std::snprintf(text, sizeof text, " %02X", v[n]);
            out += text;
        }
        out += '\n';
    };
    const bool more = cirrus();
    list("SR", seq_, more ? 32 : 8);
    list("CR", crtc_, more ? 48 : 32);
    list("GR", gc_, more ? 64 : 16);
    list("AR", attr_, 32);
    list("colors ", dac_, 64);
    std::snprintf(text, sizeof text, "misc %02X, attribute index %02X, DAC mask %02X, pixel format %02X", misc_, attr_index_, dac_mask_, hidden_dac_);
    out += text;
    std::snprintf(text, sizeof text, "\npointer %d,%d, areas at %08X and %08X, blitter %s\nmemory in use (KB):", pointer_x_, pointer_y_, linear_, registers_, blitter_.waiting() ? "waits" : "free");
    out += text;
    for (uint32_t at = 0, from = ~0u; at <= memory_size_; at += 16384) {
        const bool used = at < memory_size_ && std::any_of(&memory_[at], &memory_[at] + 16384, [](uint8_t b) { return b != 0; });
        if (used && from == ~0u) from = at;
        if (!used && from != ~0u) { out += " " + std::to_string(from / 1024) + "-" + std::to_string(at / 1024); from = ~0u; }
    }
    return out + "\n";
}

// --- picture

uint32_t VgaPicture::cell_address(uint32_t counter) const {
    if (crtc_[0x14] & 0x40) return (counter << 2 | (counter >> 14 & 3)) & 0xFFFF;
    if (crtc_[0x17] & 0x40) return counter & cell_mask();
    return (counter << 1 | (counter >> (crtc_[0x17] & 0x20 ? 15 : 13) & 1)) & 0xFFFF;
}

uint32_t VgaPicture::palette(uint8_t index) const {
    return dac_color(&dac_[(index & dac_mask_) * 3]);
}

uint32_t VgaPicture::color(int n) const {
    uint8_t c = attr_[n & attr_[0x12] & 15];
    if (attr_[0x10] & 0x80) c = uint8_t((c & 15) | (attr_[0x14] & 3) << 4);
    return palette(uint8_t((c & 0x3F) | (attr_[0x14] & 0xC) << 4));
}

void Vga::render(Frame& out) const { VgaPicture::render(out, m_.clock.now()); }

void VgaPicture::render(Frame& out, uint64_t now) const {
    if (packed()) render_packed(out);
    else render_vga(out, now);
    if (seq_[0x12] & 1 && !text_mode()) draw_pointer(out);
}

void VgaPicture::render_vga(Frame& out, uint64_t now) const {
    const bool text = text_mode(), wide256 = !text && gc_[5] & 0x40, cga = !text && !wide256 && gc_[5] & 0x20;
    const int columns = crtc_[1] + 1, cell = text ? char_width() : wide256 ? 4 : 8;
    const int width = columns * cell, height = visible_lines();
    out.width = width;
    out.height = height;
    out.rgb.assign(size_t(width) * size_t(height) * 3, 0);
    if (seq_[1] & 0x20 || !(attr_index_ & 0x20) || width < 64 || height < 64) return;  // switched off

    uint32_t colors[16];
    for (int n = 0; n < 16; n++) colors[n] = color(n);
    const int row_height = (crtc_[9] & 31) + 1, repeat = crtc_[9] & 0x80 ? 2 : 1;
    const int last = split();
    const uint32_t pitch = crtc_[0x13] * 2u;
    const uint64_t blink = blink_phase(now);
    const uint32_t cursor = uint32_t(crtc_[0x0E]) << 8 | crtc_[0x0F];
    const bool cursor_on = !(crtc_[0x0A] & 0x20) && blink & 1;
    auto font = [&](int n) { return uint32_t((n & 3) << 14 | (n & 4) << 11); };
    const uint32_t font_a = font((seq_[3] >> 2 & 3) | (seq_[3] >> 3 & 4)), font_b = font((seq_[3] & 3) | (seq_[3] >> 2 & 4));

    int pan = attr_[0x13] & 15, scan = crtc_[8] & 31;
    if (text && cell == 9) pan = pan >= 8 ? 0 : pan + 1;
    else if (wide256) pan = pan >> 1 & 3;
    else pan &= 7;
    uint32_t row = start_address() + (crtc_[8] >> 5 & 3);
    std::vector<uint32_t> line(size_t(width + 2 * cell));
    for (int y = 0; y < height; y++) {
        const uint32_t ra = uint32_t(scan / repeat);
        for (int x = 0; x <= columns; x++) {
            uint32_t* to = &line[size_t(x * cell)];
            uint32_t at = cell_address(row + uint32_t(x));
            if (!text) {
                if (!(crtc_[0x17] & 1)) at = (at & ~0x2000u) | (ra & 1) << 13;
                if (!(crtc_[0x17] & 2)) at = (at & ~0x4000u) | (ra & 2) << 13;
            }
            const uint8_t* p = &memory_[at * 4];
            if (text) {
                const uint8_t c = p[0], a = p[1];
                uint8_t bits = memory_[((a & 8 ? font_a : font_b) + c * 32u + (ra & 31)) * 4 + 2];
                int fore = a & 15, back = a >> 4;
                if (attr_[0x10] & 8) {
                    if (back & 8 && blink & 2) bits = 0;
                    back &= 7;
                }
                if (cursor_on && row + uint32_t(x) == cursor && ra >= (crtc_[0x0A] & 31u) && ra <= (crtc_[0x0B] & 31u)) bits = 0xFF;
                for (int k = 0; k < 8; k++) to[k] = colors[bits >> (7 - k) & 1 ? fore : back];
                if (cell == 9) to[8] = colors[(bits & 1 && attr_[0x10] & 4 && c >= 0xC0 && c < 0xE0) || (bits == 0xFF && row + uint32_t(x) == cursor) ? fore : back];
            } else if (wide256) {
                for (int k = 0; k < 4; k++) to[k] = palette(p[k]);
            } else if (cga) {
                for (int k = 0; k < 8; k++) to[k] = colors[(p[k >> 2] >> (6 - 2 * (k & 3)) & 3) | (p[2 + (k >> 2)] >> (6 - 2 * (k & 3)) & 3) << 2];
            } else {
                for (int k = 0; k < 8; k++) {
                    const int s = 7 - k;
                    to[k] = colors[(p[0] >> s & 1) | (p[1] >> s & 1) << 1 | (p[2] >> s & 1) << 2 | (p[3] >> s & 1) << 3];
                }
            }
        }
        uint8_t* rgb = &out.rgb[size_t(y) * size_t(width) * 3];
        for (int x = 0; x < width; x++) {
            const uint32_t c = line[size_t(x + pan)];
            *rgb++ = uint8_t(c);
            *rgb++ = uint8_t(c >> 8);
            *rgb++ = uint8_t(c >> 16);
        }
        if (y == last) {
            row = 0;
            scan = 0;
            if (attr_[0x10] & 0x20) pan = 0;
        } else if (++scan >= row_height * repeat) {
            scan = 0;
            row += pitch;
        }
    }
}

TextScreen VgaPicture::cells() const {
    TextScreen t;
    if (!text_mode() || seq_[1] & 0x20 || !crtc_[1]) return t;
    t.columns = crtc_[1] + 1;
    t.rows = visible_lines() / ((crtc_[9] & 31) + 1) / (crtc_[9] & 0x80 ? 2 : 1);
    t.cursor = int((uint32_t(crtc_[0x0E]) << 8 | crtc_[0x0F]) - start_address());
    for (int y = 0; y < t.rows; y++)
        for (int x = 0; x < t.columns; x++) {
            const uint8_t* p = &memory_[cell_address(start_address() + uint32_t(y) * crtc_[0x13] * 2 + uint32_t(x)) * 4];
            t.cells.push_back(uint16_t(p[0] | p[1] << 8));
        }
    return t;
}

std::vector<std::string> TextScreen::lines() const {
    std::vector<std::string> out;
    for (int y = 0; y < rows; y++) {
        std::string s;
        size_t length = 0;
        for (int x = 0; x < columns; x++) {
            const uint8_t c = uint8_t(cells[size_t(y * columns + x)]);
            add_utf8(s, c);
            if (c != 0 && c != 32 && c != 255) length = s.size();
        }
        s.resize(length);
        out.push_back(s);
    }
    return out;
}
std::string TextScreen::utf8(uint8_t c) { std::string s; add_utf8(s, c); return s; }

// --- save states

void Vga::state(StateIo& s) {
    if (s.loading && s.version < 2) {  // only a standard VGA
        s.check(!cirrus());
        if (!s.ok) return;
        uint8_t seq[8], crtc[32], gc[16], latch[4];
        s.bytes(memory_.data(), 256 * 1024);
        s(latch, misc_, seq, crtc, gc, attr_, dac_, seq_index_, crtc_index_, gc_index_, attr_index_, feature_, dac_mask_, dac_state_, dac_read_, dac_write_, attr_data_);
        std::memcpy(latch_, latch, sizeof latch);
        std::memcpy(seq_, seq, sizeof seq);
        std::memcpy(crtc_, crtc, sizeof crtc);
        std::memcpy(gc_, gc, sizeof gc);
    } else {
        uint32_t used = memory_size_;  // without the empty end
        while (!s.loading && used && !memory_[used - 1]) used--;
        s(used);
        s.check(used <= memory_size_);
        if (!s.ok) return;
        if (s.loading) std::fill(memory_.begin() + used, memory_.end(), uint8_t(0));
        s.bytes(memory_.data(), used);
        s(latch_, misc_, seq_, crtc_, gc_, attr_, dac_, seq_index_, crtc_index_, gc_index_, attr_index_, feature_, dac_mask_, dac_state_, dac_read_, dac_write_, attr_data_);
        if (cirrus()) cirrus_state(s);
    }
    const bool extended = cirrus();
    s.check((extended || seq_index_ < 8) && crtc_index_ < (extended ? 128 : 32) && gc_index_ < (extended ? 64 : 16) && dac_read_ < 768 && dac_write_ < 768);
    version_++;
}

}  // namespace emu
