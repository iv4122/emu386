// The part of a Cirrus Logic GD5446 that copies and fills rectangles by itself. A rectangle that only needs the memory of the card
// is finished at once. If the processor delivers the source, lines are drawn as soon as their data is there.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../util/state.h"

namespace emu {

struct Blit {
    // Names of the bits as in the manual: registers GR30 (mode), GR33 (extra), GR2F (clip)
    enum : uint8_t { BACKWARD = 1, FROM_SYSTEM = 4, TRANSPARENT = 8, DEPTH = 0x30, PATTERN = 0x40, EXPAND = 0x80 };
    enum : uint8_t { DWORDS = 1, INVERT = 2, SOLID = 4, CLIP_BACKGROUND = 8 };
    uint32_t to = 0, from = 0;
    uint32_t width = 0, height = 0;  // in bytes, and in lines
    uint32_t to_pitch = 0, from_pitch = 0;
    uint8_t mode = 0, rop = 0, extra = 0, clip = 0;
    uint8_t fore[4] = {}, back[4] = {}, key[2] = {};
    uint32_t depth() const { return ((mode & DEPTH) >> 4) + 1u; }  // bytes per pixel
};

class Blitter {
public:
    static constexpr uint32_t kLongest = 8192;  // bytes in a line
    // `memory` needs kLongest more bytes than `size`, a power of two: lines may begin right before the end.
    Blitter(uint8_t* memory, uint32_t size) : memory_(memory), mask_(size - 1) {}
    void move_to(uint8_t* memory) { memory_ = memory; }

    void start(const Blit& b);
    void cancel() { left_ = 0; }
    bool waiting() const { return left_ != 0; }  // for data from the processor
    void data(uint32_t v, int bytes);
    void state(StateIo& s);

private:
    void line(const uint8_t* source);
    void combine(uint8_t* to, const uint8_t* source, const uint8_t* mask, uint32_t from, uint32_t width) const;
    uint32_t expand(const uint8_t* bits, uint32_t pixels);

    uint8_t* memory_;
    uint32_t mask_;
    Blit b_;
    uint32_t left_ = 0, line_ = 0;        // lines to do, and the current one
    uint32_t needed_ = 0, have_ = 0;      // bytes of source data for a line
    uint8_t truth_ = 0;                   // the raster operation as a table: bit 3 is the result for source 1 and destination 1, then 10, 01, 00
    bool masked_ = false;
    uint8_t input_[kLongest + 8] = {}, color_[kLongest + 32] = {}, write_[kLongest + 32] = {};
};

}  // namespace emu
