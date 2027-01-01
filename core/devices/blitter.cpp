#include "blitter.h"

#include <algorithm>
#include <cstring>

namespace emu {
namespace {

// Register GR32 -> table of results, see Blitter::truth_
uint8_t truth(uint8_t rop) {
    switch (rop) {
        case 0x00: return 0b0000;
        case 0x90: return 0b0001;
        case 0x50: return 0b0010;
        case 0xD0: return 0b0011;
        case 0x09: return 0b0100;
        case 0x0B: return 0b0101;
        case 0x59: return 0b0110;
        case 0xDA: return 0b0111;
        case 0x05: return 0b1000;
        case 0x95: return 0b1001;
        case 0x06: return 0b1010;
        case 0xD6: return 0b1011;
        case 0xAD: return 0b1101;
        case 0x6D: return 0b1110;
        case 0x0E: return 0b1111;
        default: return 0b1100;  // 0D: the source
    }
}
constexpr uint8_t kCopy = 0b1100;

}  // namespace

void Blitter::start(const Blit& b) {
    b_ = b;
    b_.width = std::min(b.width, kLongest);
    truth_ = truth(b.rop);
    line_ = have_ = 0;
    left_ = b.height;
    const uint32_t depth = b_.depth();
    if (b_.mode & Blit::EXPAND && b_.mode & Blit::PATTERN && b_.extra & Blit::SOLID)
        for (uint32_t n = 0; n < b_.width; n++) color_[n] = b_.fore[n % depth];
    if (b_.mode & Blit::FROM_SYSTEM) {  // the processor sends 32 bits at a time. Lines of bits may follow each other without a gap
        const bool bits = b_.mode & Blit::EXPAND;
        needed_ = bits ? (b_.width / depth + 7) / 8 : b_.width;
        if (!bits || b_.extra & Blit::DWORDS) needed_ = (needed_ + 3) & ~3u;
        if (!needed_) left_ = 0;
        return;
    }
    const uint32_t bytes = (b_.width / depth + 7) / 8;
    while (left_) {
        uint32_t from = b_.from + line_ * b_.from_pitch;
        if (b_.mode & Blit::EXPAND) from = b_.from + line_ * bytes;  // one after the other, without a pitch
        else if (b_.mode & Blit::BACKWARD) from = b_.from - line_ * b_.from_pitch - (b_.width - 1);
        line(memory_ + (from & mask_));
    }
}

void Blitter::data(uint32_t v, int bytes) {
    for (; bytes && left_; bytes--, v >>= 8) {
        input_[have_++] = uint8_t(v);
        if (have_ < needed_) continue;
        have_ = 0;
        line(input_);
    }
}

// Turns one bit per pixel into colors, and returns the number of bytes.
uint32_t Blitter::expand(const uint8_t* bits, uint32_t pixels) {
    const uint32_t depth = b_.depth();
    const uint8_t invert = b_.extra & Blit::INVERT ? 0xFF : 0, back = b_.mode & Blit::TRANSPARENT ? 0 : 0xFF;
    uint32_t fore_color, back_color;
    std::memcpy(&fore_color, b_.fore, 4);
    std::memcpy(&back_color, b_.back, 4);
    uint8_t *c = color_, *w = write_;
    for (uint32_t n = 0; n < pixels; n++) {
        const bool on = (bits[n >> 3] ^ invert) >> (7 - (n & 7)) & 1;
        const uint32_t color = on ? fore_color : back_color, write = on || back ? ~0u : 0;
        std::memcpy(c, &color, 4);  // more than a pixel, the next one covers it
        std::memcpy(w, &write, 4);
        c += depth;
        w += depth;
    }
    masked_ = !back;
    return pixels * depth;
}

// Draws the next line. `source` is its data: pixels or bits. For patterns it is not used.
void Blitter::line(const uint8_t* source) {
    const uint32_t depth = b_.depth(), y = line_++;
    left_--;
    uint32_t width = b_.width, to = b_.to + y * b_.to_pitch, skip = 0;
    if (b_.mode & Blit::BACKWARD) to = b_.to - y * b_.to_pitch - (width - 1);
    masked_ = false;
    if (b_.mode & Blit::PATTERN) {
        const uint32_t row = (b_.from + y) & 7;
        if (b_.mode & Blit::EXPAND) {
            if (b_.extra & Blit::SOLID) source = color_;
            else {
                uint8_t bits[kLongest / 8 + 1];
                std::memset(bits, memory_[(b_.from & mask_ & ~7u) + row], (width / depth + 7) / 8);
                width = expand(bits, width / depth);
                source = color_;
            }
        } else {
            const uint32_t pitch = depth == 1 ? 8 : depth == 2 ? 16 : 32, bytes = 8 * depth;
            const uint8_t* pattern = memory_ + (b_.from & mask_ & ~(pitch * 8 - 1)) + row * pitch;
            for (uint32_t n = 0; n < width; n += bytes) std::memcpy(color_ + n, pattern, bytes);
            source = color_;
        }
        skip = depth == 3 ? b_.clip & 31 : (b_.clip & 7) * depth;
    } else if (b_.mode & Blit::EXPAND) {
        width = expand(source, width / depth);
        source = color_;
        skip = depth == 3 ? b_.clip & 31 : (b_.clip & 7) * depth;
        if (b_.mode & Blit::FROM_SYSTEM) skip += (b_.clip >> 5 & 3) * 8 * depth;
    } else if (b_.mode & Blit::FROM_SYSTEM) {
        skip = b_.clip >> 5 & 3;
    }
    uint8_t* const at = memory_ + (to & mask_);
    if (source < at + width && at < source + width && (truth_ != kCopy || masked_)) {  // they overlap: no byte may change before it has been read
        std::memcpy(color_, source, width);
        source = color_;
    }
    if (!(b_.mode & Blit::EXPAND) && b_.mode & Blit::TRANSPARENT && depth <= 2) {  // results with the key color are left out
        if (skip >= width) return;
        std::memcpy(write_, at, width);
        combine(write_, source, nullptr, skip, width);
        for (uint32_t n = skip; n + depth <= width; n += depth)
            if (write_[n] != b_.key[0] || (depth == 2 && write_[n + 1] != b_.key[1])) std::memcpy(at + n, write_ + n, depth);
        return;
    }
    if (b_.extra & Blit::CLIP_BACKGROUND && b_.mode & Blit::EXPAND && !(b_.extra & Blit::SOLID) && skip) {  // the foreground is drawn there too
        const uint8_t invert = b_.extra & Blit::INVERT ? 0xFF : 0;
        uint8_t pattern = b_.mode & Blit::PATTERN ? memory_[(b_.from & mask_ & ~7u) + ((b_.from + y) & 7)] : 0;
        const uint8_t* bits = b_.mode & Blit::PATTERN ? nullptr : b_.mode & Blit::FROM_SYSTEM ? input_ : memory_ + ((b_.from + y * ((b_.width / depth + 7) / 8)) & mask_);
        if (!masked_) std::memset(write_, 0xFF, width);
        masked_ = true;
        for (uint32_t n = 0; n < std::min(skip, width); n++) {
            const uint32_t pixel = n / depth;
            if (!(((bits ? bits[pixel >> 3] : pattern) ^ invert) >> (7 - (pixel & 7)) & 1)) write_[n] = 0;
        }
        skip = 0;
    }
    if (skip < width) combine(at, source, masked_ ? write_ : nullptr, skip, width);
}

void Blitter::combine(uint8_t* to, const uint8_t* source, const uint8_t* mask, uint32_t from, uint32_t width) const {
    if (truth_ == kCopy && !mask) {
        std::memmove(to + from, source + from, width - from);
        return;
    }
    const auto all = [&](int bit) { return uint8_t(truth_ >> bit & 1 ? 0xFF : 0); };
    const uint8_t s1d1 = all(3), s1d0 = all(2), s0d1 = all(1), s0d0 = all(0);
    for (uint32_t n = from; n < width; n++) {
        const uint8_t s = source[n], d = to[n];
        const uint8_t v = uint8_t((s & ((d & s1d1) | (~d & s1d0))) | (~s & ((d & s0d1) | (~d & s0d0))));
        to[n] = mask ? uint8_t((v & mask[n]) | (d & ~mask[n])) : v;
    }
}

void Blitter::state(StateIo& s) {
    s(b_.to, b_.from, b_.width, b_.height, b_.to_pitch, b_.from_pitch, b_.mode, b_.rop, b_.extra, b_.clip, b_.fore, b_.back, b_.key);
    s(left_, line_, needed_, have_);
    s.check(b_.width <= kLongest && needed_ <= sizeof input_ && (!left_ || have_ < needed_));
    if (s.ok && left_) s.bytes(input_, have_);
    truth_ = truth(b_.rop);
}

}  // namespace emu
