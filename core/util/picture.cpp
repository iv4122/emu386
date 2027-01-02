#include "picture.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace emu {

Picture test_picture(int width, int height, uint32_t number) {
    static constexpr uint8_t kBars[8][3] = {{235, 128, 128}, {210, 16, 146}, {170, 166, 16}, {145, 54, 34}, {106, 202, 222}, {81, 90, 240}, {41, 240, 110}, {16, 128, 128}};
    Picture p{width, height, std::vector<uint8_t>(size_t(width) * size_t(height) * 2)};
    const int side = height / 6, x0 = int(number * uint32_t(width / 40) % uint32_t(width - side)), y0 = height / 2 - side / 2;
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) {
            const uint8_t* const color = kBars[x * 8 / width];
            const bool square = x >= x0 && x < x0 + side && y >= y0 && y < y0 + side;
            uint8_t* to = &p.data[(size_t(y) * size_t(width) + size_t(x)) * 2];
            to[0] = square ? 250 : color[0];
            to[1] = square ? 128 : color[1 + (x & 1)];
        }
    return p;
}

namespace {
// Where the pixels of a line (or a column) of the result come from: two places for each of them, as offsets into the planes
struct Places { std::vector<std::array<int, 2>> y; std::vector<int> uv; };
Places places(int count, int part, int first, int size, bool back, int step, int uv_step) {
    Places p{std::vector<std::array<int, 2>>(size_t(count)), std::vector<int>(size_t(count))};
    const auto place = [&](int quarters) { const int at = first + quarters * part / (4 * count); return back ? size - 1 - at : at; };
    for (int n = 0; n < count; n++) {
        p.y[size_t(n)] = {place(4 * n + 1) * step, place(4 * n + 3) * step};
        p.uv[size_t(n)] = place(4 * n + 2) / 2 * uv_step;
    }
    return p;
}
std::array<uint8_t, 256> range(int middle, int from, int to) {  // from 0..255 to the smaller range of television
    std::array<uint8_t, 256> t{};
    for (int n = 0; n < 256; n++) t[size_t(n)] = uint8_t(middle + ((n - from) * to * 2 + (n < from ? -255 : 255)) / (2 * 255));
    return t;
}
}  // namespace

Picture fit(const Planes& from, int turn, int width, int height) {
    static const auto brightness = range(16, 0, 219), color = range(128, 128, 224);
    Picture p{width, height, std::vector<uint8_t>(size_t(width) * size_t(height) * 2)};
    const bool side = turn % 180 != 0;
    const int w = side ? from.height : from.width, h = side ? from.width : from.height;  // after turning
    const int part_w = std::min(w, h * width / height), part_h = std::min(h, w * height / width);
    // Along a line of the result, the place in the source goes along its line or its column, maybe backwards
    const Places along = places(width, part_w, (w - part_w) / 2, w, turn == 180 || turn == 90, side ? from.y_row : 1, side ? from.uv_row : from.uv_step);
    const Places down = places(height, part_h, (h - part_h) / 2, h, turn == 180 || turn == 270, side ? 1 : from.y_row, side ? from.uv_step : from.uv_row);
    uint8_t* to = p.data.data();
    for (size_t y = 0; y < size_t(height); y++) {
        const uint8_t *const line[2] = {from.y + down.y[y][0], from.y + down.y[y][1]}, *const colors[2] = {from.u + down.uv[y], from.v + down.uv[y]};
        for (size_t x = 0; x < size_t(width); x++, to += 2) {
            const auto [a, b] = along.y[x];
            to[0] = brightness[size_t(line[0][a] + line[0][b] + line[1][a] + line[1][b] + 2) / 4];
            to[1] = color[colors[x & 1][along.uv[x]]];
        }
    }
    return p;
}

// --- JPEG. The tables are the examples of the standard (ITU-T T.81, annex K), which nearly everybody uses

namespace {
constexpr uint8_t kZigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
constexpr uint8_t kSteps[2][64] = {
    {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
     18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99},
    {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
     99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99}};
// How many codes there are of each length, and what they mean. First the steps of brightness and color, then the rest
constexpr uint8_t kLengths[4][16] = {{0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0}, {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0},
                                     {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7D}, {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77}};
constexpr uint8_t kDc[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
constexpr uint8_t kAc[2][162] = {
    {0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1,
     0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37,
     0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A,
     0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3,
     0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3,
     0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA},
    {0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1,
     0x09, 0x23, 0x33, 0x52, 0xF0, 0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x35, 0x36,
     0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
     0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A,
     0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA,
     0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA}};
const uint8_t* meaning(int table) { return table < 2 ? kDc : kAc[table - 2]; }
int count(int table) { return table < 2 ? 12 : 162; }

struct Code { uint16_t bits; uint8_t length; };
std::array<std::array<Code, 256>, 4> make_codes() {
    std::array<std::array<Code, 256>, 4> all{};
    for (int t = 0; t < 4; t++) {
        uint16_t next = 0;
        for (int length = 1, n = 0; length <= 16; length++, next = uint16_t(next << 1))
            for (int k = 0; k < kLengths[t][length - 1]; k++) all[size_t(t)][meaning(t)[n++]] = {next++, uint8_t(length)};
    }
    return all;
}

struct Writer {
    std::vector<uint8_t>& out;
    uint32_t bits = 0;
    int have = 0;
    void put(uint32_t v, int length) {
        bits = bits << length | (v & ((1u << length) - 1));
        for (have += length; have >= 8; have -= 8) {
            const auto b = uint8_t(bits >> (have - 8));
            out.push_back(b);
            if (b == 0xFF) out.push_back(0);
        }
    }
    void put(Code c) { put(c.bits, c.length); }
};
int width_of(int v) { int n = 0; for (v = std::abs(v); v; v >>= 1) n++; return n; }

// Cosine transform of 8 by 8 values, first the rows, then the columns
void transform(float* d, const float (&wave)[8][8]) {  // wave[place][frequency]
    float half[64] = {};
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            for (int u = 0; u < 8; u++) half[8 * y + u] += d[8 * y + x] * wave[x][u];
    std::fill(d, d + 64, 0.f);
    for (int y = 0; y < 8; y++)
        for (int v = 0; v < 8; v++)
            for (int u = 0; u < 8; u++) d[8 * v + u] += half[8 * y + u] * wave[y][v];
}
}  // namespace

std::vector<uint8_t> encode_jpeg(const Picture& p, int quality) {
    static const auto codes = make_codes();
    const int scale = quality < 50 ? 5000 / std::max(quality, 1) : 200 - 2 * std::min(quality, 100);
    uint8_t steps[2][64];
    float part_of[2][64];  // 1 / step
    for (int t = 0; t < 2; t++)
        for (int n = 0; n < 64; n++) {
            steps[t][n] = uint8_t(std::clamp((kSteps[t][n] * scale + 50) / 100, 1, 255));
            part_of[t][n] = 1 / float(steps[t][n]);
        }
    float wave[8][8];
    for (int u = 0; u < 8; u++) for (int x = 0; x < 8; x++) wave[x][u] = float(std::cos((2 * x + 1) * u * 3.14159265358979 / 16) * (u ? 0.5 : std::sqrt(0.125)));

    std::vector<uint8_t> out = {0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
    for (int t = 0; t < 2; t++) {
        out.insert(out.end(), {0xFF, 0xDB, 0, 67, uint8_t(t)});
        for (int n : kZigzag) out.push_back(steps[t][n]);
    }
    out.insert(out.end(), {0xFF, 0xC0, 0, 17, 8, uint8_t(p.height >> 8), uint8_t(p.height), uint8_t(p.width >> 8), uint8_t(p.width), 3, 1, 0x21, 0, 2, 0x11, 1, 3, 0x11, 1});
    for (int t = 0; t < 4; t++) {
        out.insert(out.end(), {0xFF, 0xC4, 0, uint8_t(19 + count(t)), uint8_t((t >= 2 ? 0x10 : 0) | (t & 1))});
        out.insert(out.end(), kLengths[t], kLengths[t] + 16);
        out.insert(out.end(), meaning(t), meaning(t) + count(t));
    }
    out.insert(out.end(), {0xFF, 0xDA, 0, 12, 3, 1, 0, 2, 0x11, 3, 0x11, 0, 63, 0});

    Writer w{out};
    int before[3] = {};
    const auto block = [&](int part, const float (&from)[64]) {
        const int t = part ? 1 : 0;
        float d[64];
        std::copy(from, from + 64, d);
        transform(d, wave);
        int whole[64], v[64];
        for (int n = 0; n < 64; n++) whole[n] = int(d[n] * part_of[t][n] + 4096.5f) - 4096;  // the nearest one
        for (int n = 0; n < 64; n++) v[n] = whole[kZigzag[n]];
        const auto number = [&](int x, int length) { w.put(uint32_t(x < 0 ? x + (1 << length) - 1 : x), length); };
        const int change = v[0] - before[part], length = width_of(change);
        before[part] = v[0];
        w.put(codes[size_t(t)][size_t(length)]);
        if (length) number(change, length);
        int last = 63, zeros = 0;
        while (last && !v[last]) last--;
        for (int n = 1; n <= last; n++) {
            if (!v[n]) { zeros++; continue; }
            for (; zeros > 15; zeros -= 16) w.put(codes[size_t(2 + t)][0xF0]);
            const int size = width_of(v[n]);
            w.put(codes[size_t(2 + t)][size_t(zeros << 4 | size)]);
            number(v[n], size);
            zeros = 0;
        }
        if (last < 63) w.put(codes[size_t(2 + t)][0]);
    };
    const size_t row = size_t(p.width) * 2;
    for (int y = 0; y + 8 <= p.height; y += 8)
        for (int x = 0; x + 16 <= p.width; x += 16) {
            const uint8_t* const from = &p.data[size_t(y) * row + size_t(x) * 2];
            float part[4][64];  // two blocks of brightness side by side, U, V. From 16..235 to the full range that JPEG uses
            for (size_t j = 0; j < 8; j++)
                for (size_t i = 0; i < 8; i++) {
                    const uint8_t* const q = from + j * row + 4 * i;  // two pixels
                    part[i / 4][8 * j + 2 * (i % 4)] = float(q[0] - 16) * (255.f / 219) - 128;
                    part[i / 4][8 * j + 2 * (i % 4) + 1] = float(q[2] - 16) * (255.f / 219) - 128;
                    part[2][8 * j + i] = float(q[1] - 128) * (255.f / 224);
                    part[3][8 * j + i] = float(q[3] - 128) * (255.f / 224);
                }
            block(0, part[0]);
            block(0, part[1]);
            block(1, part[2]);
            block(2, part[3]);
        }
    w.put(0x7F, 7);  // fills the last byte
    out.insert(out.end(), {0xFF, 0xD9});
    return out;
}

}  // namespace emu
