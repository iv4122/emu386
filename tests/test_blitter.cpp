// Draws random rectangles with the blitter of the Cirrus card, and compares the memory with a slow and simple version of the same,
// written pixel by pixel from the manual (CL-GD5446 Technical Reference Manual, chapters 5 and 9.4).
// Before that, it looks for the registers of the blitter in all places where a driver may use them.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "devices/blitter.h"
#include "machine/machine.h"

using namespace emu;

namespace {

constexpr uint32_t kSize = 1 << 18, kAll = kSize + Blitter::kLongest;
std::mt19937 rng(1);
uint32_t random_below(uint32_t n) { return uint32_t(rng() % n); }
bool chance(uint32_t percent) { return random_below(100) < percent; }

// Table 9-11: results for source and destination 11, 10, 01, 00
struct Operation { uint8_t code; const char* results; };
constexpr Operation kOperations[16] = {
    {0x00, "0000"}, {0x90, "0001"}, {0x50, "0010"}, {0xD0, "0011"}, {0x09, "0100"}, {0x0B, "0101"}, {0x59, "0110"}, {0xDA, "0111"},
    {0x05, "1000"}, {0x95, "1001"}, {0x06, "1010"}, {0xD6, "1011"}, {0x0D, "1100"}, {0xAD, "1101"}, {0x6D, "1110"}, {0x0E, "1111"},
};
uint8_t operate(const Operation& o, uint8_t source, uint8_t old) {
    uint8_t out = 0;
    for (int bit = 0; bit < 8; bit++) {
        const int column = (source >> bit & 1 ? 0 : 2) + (old >> bit & 1 ? 0 : 1);
        out = uint8_t(out | (o.results[column] - '0') << bit);
    }
    return out;
}

// What the memory must look like afterwards. `data`: what the processor sends
void draw_slowly(std::vector<uint8_t>& memory, const Blit& b, const Operation& o, const std::vector<uint8_t>& data) {
    const std::vector<uint8_t> before = memory;
    const uint32_t depth = b.depth(), pixels = b.width / depth;
    const bool expand = b.mode & 0x80, pattern = b.mode & 0x40, system = b.mode & 4, transparent = b.mode & 8, backward = b.mode & 1;
    const bool solid = b.extra & 4, invert = b.extra & 2, background_only = b.extra & 8;
    uint32_t bits_per_line = expand ? (pixels + 7) / 8 : b.width;
    if (system && (!expand || b.extra & 1)) bits_per_line = (bits_per_line + 3) / 4 * 4;
    uint32_t left_out = 0;  // bytes at the beginning of each line
    if (expand || pattern) left_out = depth == 3 ? b.clip & 31 : (b.clip & 7) * depth;
    if (system) left_out += (b.clip >> 5 & 3) * (expand ? 8 * depth : 1);
    for (uint32_t y = 0; y < b.height; y++) {
        for (uint32_t x = 0; x < (expand ? pixels * depth : b.width); x++) {
            const uint32_t pixel = x / depth, part = x % depth;
            uint8_t source;
            bool on = true;
            if (expand) {
                uint8_t bits;
                if (solid) bits = 0xFF;
                else if (pattern) bits = before[(b.from & ~7u) + ((b.from + y) & 7)];
                else if (system) bits = data[y * bits_per_line + pixel / 8];
                else bits = before[b.from + y * bits_per_line + pixel / 8];
                on = bits & 0x80 >> pixel % 8;
                if (invert && !solid) on = !on;
                source = on ? b.fore[part] : b.back[part];
            } else if (pattern) {
                const uint32_t line = depth == 3 ? 32 : 8 * depth;
                source = before[b.from / (8 * line) * (8 * line) + ((b.from + y) & 7) * line + pixel % 8 * depth + part];
            } else if (system) {
                source = data[y * bits_per_line + x];
            } else {
                source = before[backward ? b.from - y * b.from_pitch - (b.width - 1 - x) : b.from + y * b.from_pitch + x];
            }
            const uint32_t at = backward ? b.to - y * b.to_pitch - (b.width - 1 - x) : b.to + y * b.to_pitch + x;
            if (x < left_out && !(background_only && expand && !solid && on)) continue;
            if (expand && transparent && !on && !solid) continue;
            const uint8_t result = operate(o, source, before[at]);
            if (!expand && transparent && depth <= 2) {  // a whole pixel is left out if its result is the key
                const uint32_t first = x - part;
                bool key = true;
                for (uint32_t k = 0; k < depth; k++) {
                    uint8_t other;
                    if (pattern) other = before[b.from / (64 * depth) * (64 * depth) + ((b.from + y) & 7) * 8 * depth + pixel % 8 * depth + k];
                    else if (system) other = data[y * bits_per_line + first + k];
                    else other = before[b.from + y * b.from_pitch + first + k];
                    key &= operate(o, other, before[at - part + k]) == b.key[k];
                }
                if (key) continue;
            }
            memory[at] = result;
        }
    }
}

struct Counter { int plain = 0, backward = 0, expand = 0, pattern = 0, system = 0, transparent = 0, clipped = 0, overlapping = 0, saved = 0; };

bool one(int number, std::vector<uint8_t>& memory, Counter& count) {
    Blit b;
    static constexpr uint8_t kDepths[4] = {0x00, 0x10, 0x20, 0x30};
    b.mode = kDepths[random_below(4)];
    const uint32_t depth = b.depth();
    const Operation& o = kOperations[chance(40) ? 12 : random_below(16)];
    b.rop = o.code;
    b.width = (1 + random_below(chance(80) ? 70 : 600)) * depth;
    b.height = 1 + random_below(40);
    b.to_pitch = b.width + random_below(200);
    b.from_pitch = b.width + random_below(200);
    for (int n = 0; n < 4; n++) { b.fore[n] = uint8_t(rng()); b.back[n] = uint8_t(rng()); }
    for (uint8_t& k : b.key) k = uint8_t(random_below(3));
    // Target in the first half of the memory, source in the second
    const uint32_t half = kSize / 2, target = b.to_pitch * b.height, from = b.from_pitch * b.height;
    if (target >= half || from >= half) return true;
    b.to = random_below(half - target);
    b.from = half + random_below(half - from);
    const int kind = int(random_below(6));
    if (kind == 1) {
        b.mode |= Blit::EXPAND;
    } else if (kind == 2) {
        b.mode |= Blit::PATTERN;
        b.from = half + random_below(half - 256);
    } else if (kind == 3) {
        b.mode |= Blit::PATTERN | Blit::EXPAND;
        if (chance(30)) b.extra |= Blit::SOLID;
    } else if (kind == 4) {
        b.mode |= Blit::FROM_SYSTEM;
    } else if (kind == 5) {
        b.mode |= Blit::FROM_SYSTEM | Blit::EXPAND;
        if (chance(50)) b.extra |= Blit::DWORDS;
    } else {  // memory to memory. Half of them move an area by a little, in the right direction
        if (chance(50)) {
            b.from_pitch = b.to_pitch;
            b.from = random_below(half - target);
            const int move = int(random_below(2 * b.width)) - int(b.width) + (int(random_below(7)) - 3) * int(b.to_pitch);
            b.to = uint32_t(std::min(std::max(int(b.from) + move, 0), int(half - target)));
            count.overlapping++;
            if (b.to > b.from) {
                b.mode |= Blit::BACKWARD;
                b.to += (b.height - 1) * b.to_pitch + b.width - 1;
                b.from += (b.height - 1) * b.to_pitch + b.width - 1;
            }
        } else if (chance(30)) {
            b.mode |= Blit::BACKWARD;
            b.to += target - 1;
            b.from += from - 1;
        }
    }
    const bool expand = b.mode & Blit::EXPAND;
    if (!(b.mode & Blit::BACKWARD) && !(b.extra & Blit::SOLID) && (expand || depth <= 2) && chance(40)) b.mode |= Blit::TRANSPARENT;
    if (expand && !(b.extra & Blit::SOLID) && chance(25)) b.extra |= Blit::INVERT;
    if ((expand || b.mode & Blit::PATTERN) && chance(40)) {
        b.clip = uint8_t(random_below(8));
        if (depth == 3) b.clip = uint8_t(random_below(24));
        if (expand && !(b.extra & Blit::SOLID) && chance(30)) b.extra |= Blit::CLIP_BACKGROUND;
    }
    if (b.mode & Blit::FROM_SYSTEM && (!expand || b.extra & Blit::DWORDS) && !(b.extra & Blit::CLIP_BACKGROUND) && chance(30))
        b.clip |= uint8_t(random_below(4) / (expand || depth == 1 ? 1 : 4) << 5);
    count.plain += !(b.mode & 0xC5);
    count.backward += b.mode & 1;
    count.expand += expand;
    count.pattern += bool(b.mode & 0x40);
    count.transparent += bool(b.mode & 8);
    count.clipped += b.clip != 0;

    std::vector<uint8_t> data;
    if (b.mode & Blit::FROM_SYSTEM) {
        uint32_t line = expand ? (b.width / depth + 7) / 8 : b.width;
        if (!expand || b.extra & Blit::DWORDS) line = (line + 3) & ~3u;
        data.resize((line * b.height + 3) & ~3u);
        for (uint8_t& d : data) d = uint8_t(chance(50) ? random_below(3) : rng());
        count.system++;
    }
    std::vector<uint8_t> wanted = memory;
    draw_slowly(wanted, b, o, data);

    Blitter first(memory.data(), kSize), second(memory.data(), kSize);
    Blitter* blitter = &first;
    blitter->start(b);
    for (size_t n = 0; n < data.size(); n += 4) {
        uint32_t v;
        std::memcpy(&v, &data[n], 4);
        if (!blitter->waiting()) { std::printf("blit %d: finished after %zu of %zu bytes\n", number, n, data.size()); return false; }
        blitter->data(v, 4);
        if (blitter == &first && chance(1)) {  // the PC is saved and goes on from there
            StateIo out;
            first.state(out);
            StateIo in(out.data, 1);
            second.state(in);
            if (!in.finished()) { std::printf("blit %d: the state was refused\n", number); return false; }
            blitter = &second;
            count.saved++;
        }
    }
    if (blitter->waiting()) { std::printf("blit %d: waits for more than %zu bytes\n", number, data.size()); return false; }
    if (memory == wanted) return true;
    size_t at = 0, wrong = 0;
    for (size_t n = memory.size(); n-- > 0;) if (memory[n] != wanted[n]) { at = n; wrong++; }
    std::printf("blit %d: %zu bytes are wrong, the first at %zu: %02X instead of %02X\n  mode %02X, operation %02X, extra %02X, clip %02X, to %u, from %u, %ux%u bytes, pitch %u and %u\n", number, wrong,
                at, memory[at], wanted[at], b.mode, b.rop, b.extra, b.clip, b.to, b.from, b.width, b.height, b.to_pitch, b.from_pitch);
    return false;
}

}  // namespace

// The registers of the blitter are at the ports, at B800:0 (the driver of Windows 2000), at the end of the memory (the one of
// Windows 98), and in an area of their own. All of them must show the same.
int registers() {
    MachineConfig c;
    c.ram_mb = 4;
    c.video = VideoCard::Cirrus;
    c.bios.assign(0x10000, 0xF4);
    c.vga_bios.assign(0x8000, 0);
    Machine m(std::move(c));
    auto pci = [&](uint32_t slot, uint32_t at) { m.io_write(0xCF8, 0x80000000u | slot << 11 | at, 4); };
    uint32_t slot = 0;
    for (; slot < 32; slot++) if (pci(slot, 0); (m.io_read(0xCFC, 4) & 0xFFFF) == 0x1013) break;
    pci(slot, 0x10); m.io_write(0xCFC, 0xE0000000, 4);
    pci(slot, 0x14); m.io_write(0xCFC, 0xE8000000, 4);
    pci(slot, 0x04); m.io_write(0xCFC, 3, 2);
    auto set = [&](uint16_t port, int index, int value) { m.io_write(port, uint32_t(index | value << 8), 2); };
    auto gc = [&](int index) { m.io_write(0x3CE, uint32_t(index), 1); return m.io_read(0x3CF, 1) & 0xFF; };
    set(0x3C4, 0x06, 0x12);
    struct Place { const char* name; uint32_t at; int sr17; };
    int bad = 0;
    for (const Place& p : {Place{"B800:0", 0xB8000, 0x24}, Place{"at the end of the memory", 0xE03FFF00, 0x64}, Place{"in their own area", 0xE8000100, 0x20}}) {
        set(0x3C4, 0x17, p.sr17);
        const uint32_t width = 0x0123 + uint32_t(p.sr17), source = 0x2A5A5A & ~uint32_t(p.sr17);
        m.vga.memory_write(p.at + 0x08, width, 2);
        m.vga.memory_write(p.at + 0x14, source, 4);
        bool ok = m.vga.memory_read(p.at + 0x08, 2) == width && (m.vga.memory_read(p.at + 0x14, 4) & 0xFFFFFF) == source;
        ok &= (gc(0x20) | gc(0x21) << 8) == width && (gc(0x2C) | gc(0x2D) << 8 | gc(0x2E) << 16) == source;
        ok &= !(m.vga.memory_read(p.at + 0x40, 1) & 1) && !(gc(0x31) & 1);  // drivers wait for this
        std::printf("%s registers %s\n", ok ? "ok   " : "FAIL ", p.name);
        bad += !ok;
    }
    return bad;
}

int main(int argc, char** argv) {
    const int blits = argc > 1 ? std::atoi(argv[1]) : 20000;
    std::vector<uint8_t> memory(kAll);
    for (uint8_t& b : memory) b = uint8_t(chance(50) ? random_below(3) : rng());
    Counter c;
    const int lost = registers();
    int bad = 0;
    for (int n = 0; n < blits && bad < 5; n++) {
        if (n % 64 == 0) for (uint8_t& b : memory) b = uint8_t(chance(50) ? random_below(3) : rng());
        bad += !one(n, memory, c);
    }
    std::printf("%d blits: %d plain, %d backward, %d overlapping, %d with colors for bits, %d patterns, %d from the processor (%d saved halfway), %d transparent, %d clipped: %s\n", blits,
                c.plain, c.backward, c.overlapping, c.expand, c.pattern, c.system, c.saved, c.transparent, c.clipped, bad ? "FAILED" : "all equal");
    return bad || lost;
}
