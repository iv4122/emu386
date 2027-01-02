// Pictures of a camera: 2 bytes for each pixel, Y U Y V for two of them side by side ("YUY2"), and the same as a JPEG.
#pragma once
#include <cstdint>
#include <vector>

namespace emu {

struct Picture {
    int width = 0, height = 0;                 // even numbers
    std::vector<uint8_t> data;                 // 2 * width * height. Brightness from 16 to 235, colors from 16 to 240, as in television
};

// Colored bars, and a white square that is one step further with every number. For tests, instead of a camera
Picture test_picture(int width, int height, uint32_t number);

// What a phone's camera gives: brightness, and U and V for every 2 by 2 pixels, all from 0 to 255. `step`: bytes from one value of
// U to the next one, `row`: from one line to the next one
struct Planes {
    int width = 0, height = 0;
    const uint8_t *y = nullptr, *u = nullptr, *v = nullptr;
    int y_row = 0, uv_row = 0, uv_step = 1;
};
// Turns it clockwise by 0, 90, 180 or 270 degrees and takes the largest part from the middle that has the right shape
Picture fit(const Planes& from, int turn, int width, int height);

// Baseline JPEG with 4:2:2 colors and the usual tables. Quality 1 to 100. Width a multiple of 16, height of 8
std::vector<uint8_t> encode_jpeg(const Picture& p, int quality);

}  // namespace emu
