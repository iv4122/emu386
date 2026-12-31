#include "png.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace emu {
namespace {

// Deflate with fixed codes. Only two distances are tried: the pixel to the left and the line above.
struct Deflate {
    std::vector<uint8_t>& out;
    uint32_t bits = 0;
    int count = 0;
    void put(uint32_t v, int n) {  // lowest bit first
        bits |= v << count;
        count += n;
        while (count >= 8) { out.push_back(uint8_t(bits)); bits >>= 8; count -= 8; }
    }
    void code(uint32_t v, int n) {  // Huffman codes go highest bit first
        uint32_t r = 0;
        for (int k = 0; k < n; k++) r |= (v >> k & 1) << (n - 1 - k);
        put(r, n);
    }
    void symbol(int s) {
        if (s < 144) code(uint32_t(0x30 + s), 8);
        else if (s < 256) code(uint32_t(0x190 + s - 144), 9);
        else if (s < 280) code(uint32_t(s - 256), 7);
        else code(uint32_t(0xC0 + s - 280), 8);
    }
    static int last_below(uint32_t v, const uint16_t* base, int n) { while (base[--n] > v) {} return n; }
    void match(uint32_t length, uint32_t distance) {
        static constexpr uint16_t kLength[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static constexpr uint8_t kLengthBits[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static constexpr uint16_t kDistance[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static constexpr uint8_t kDistanceBits[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        int k = last_below(length, kLength, 29);
        symbol(257 + k);
        put(length - kLength[k], kLengthBits[k]);
        k = last_below(distance, kDistance, 30);
        code(uint32_t(k), 5);
        put(distance - kDistance[k], kDistanceBits[k]);
    }
};

uint32_t crc(const uint8_t* p, size_t n) {
    uint32_t c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}
void big(std::vector<uint8_t>& v, uint32_t x) { for (int k = 24; k >= 0; k -= 8) v.push_back(uint8_t(x >> k)); }
void chunk(std::vector<uint8_t>& png, const char* name, const std::vector<uint8_t>& data) {
    big(png, uint32_t(data.size()));
    const size_t at = png.size();
    png.insert(png.end(), name, name + 4);
    png.insert(png.end(), data.begin(), data.end());
    big(png, crc(png.data() + at, png.size() - at));
}

}  // namespace

std::vector<uint8_t> encode_png(int width, int height, const uint8_t* rgb) {
    const size_t line = size_t(width) * 3 + 1;
    std::vector<uint8_t> raw(line * size_t(height));
    for (int y = 0; y < height; y++) std::memcpy(&raw[size_t(y) * line + 1], rgb + size_t(y) * (line - 1), line - 1);

    std::vector<uint8_t> z = {0x78, 0x01};
    Deflate d{z};
    d.put(3, 3);  // last block, fixed codes
    for (size_t at = 0; at < raw.size();) {
        size_t best = 0, from = 0;
        for (size_t distance : {size_t(3), line}) {
            if (distance > at || distance > 32768) continue;
            size_t n = 0;
            while (n < 258 && at + n < raw.size() && raw[at + n] == raw[at + n - distance]) n++;
            if (n > best) { best = n; from = distance; }
        }
        if (best >= 3) { d.match(uint32_t(best), uint32_t(from)); at += best; }
        else d.symbol(raw[at++]);
    }
    d.symbol(256);
    if (d.count) d.put(0, 8 - d.count);
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    big(z, b << 16 | a);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'}, head;
    big(head, uint32_t(width));
    big(head, uint32_t(height));
    head.insert(head.end(), {8, 2, 0, 0, 0});
    chunk(png, "IHDR", head);
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});
    return png;
}

bool write_file(const std::string& path, const void* data, size_t size) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(data, 1, size, f) == size;
    return std::fclose(f) == 0 && ok;
}

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

}  // namespace emu
