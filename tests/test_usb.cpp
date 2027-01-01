// Plays a guest against the USB controller: it builds the lists of packets in memory as a driver does, looks for the devices,
// reads the tablet and the keyboard, and reads and writes the stick, with all the mistakes a guest can make.
// test_usb [RANDOM_PACKETS]
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <unistd.h>

#include "machine/library.h"
#include "machine/machine.h"
#include "util/png.h"

using namespace emu;
using Bytes = std::vector<uint8_t>;

namespace {

int failed = 0;
std::string error, folder;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok   " : "FAIL ", what.c_str());
    failed += !ok;
}

constexpr uint32_t kSectors = 4096;
uint8_t pattern(uint64_t at) { return uint8_t((at * 2654435761u) >> 15 ^ at >> 9); }

std::unique_ptr<Disk> stick_image(const std::string& name, Disk::Changes mode = Disk::Changes::Temporary) {
    const std::string path = folder + "/" + name;
    Bytes all(kSectors * 512);
    for (size_t n = 0; n < all.size(); n++) all[n] = pattern(n);
    write_file(path, all.data(), all.size());
    auto d = Disk::open(path, mode, mode == Disk::Changes::Keep ? path + ".changes" : "", error, folder);
    if (!d) { std::printf("FAIL  %s\n", error.c_str()); exit(1); }
    return d;
}

std::unique_ptr<Machine> pc(std::unique_ptr<Disk> stick) {
    MachineConfig c;
    c.ram_mb = 4;
    c.mips = 10;
    c.usb = UsbController::Uhci;
    c.stick = std::move(stick);
    c.bios.assign(0x10000, 0xF4);
    c.bios[0xFFF0] = 0xEB;  // jmp $
    c.bios[0xFFF1] = 0xFE;
    c.vga_bios.assign(0x8000, 0);
    return std::make_unique<Machine>(std::move(c));
}

// --- a small driver

enum : uint8_t { SETUP = 0x2D, IN = 0x69, OUT = 0xE1 };
constexpr uint32_t kActive = 1u << 23, kStalled = 1u << 22, kNak = 1u << 19, kTimeout = 1u << 18, kInterrupt = 1u << 24, kShort = 1u << 29, kThree = 3u << 27;
constexpr uint32_t kList = 0x100000, kQueue = 0x101000, kPackets = 0x102000, kData = 0x110000;  // in memory

struct Driver {
    Machine& m;
    uint32_t base = 0xC000;
    int irqs = 0;

    explicit Driver(Machine& machine, bool start = true) : m(machine) {
        m.run_for(kMillisecond);  // lets the CPU leave the first instruction
        if (start) begin();
    }
    uint32_t config(int at, int size) { m.io_write(0xCF8, 0x80000A00u | uint32_t(at & ~3), 4); return m.io_read(uint16_t(0xCFC + (at & 3)), size); }
    void config(int at, uint32_t v, int size) { m.io_write(0xCF8, 0x80000A00u | uint32_t(at & ~3), 4); m.io_write(uint16_t(0xCFC + (at & 3)), v, size); }
    uint32_t get(int at, int size = 2) { return m.io_read(uint16_t(base + uint32_t(at)), size); }
    void set(int at, uint32_t v, int size = 2) { m.io_write(uint16_t(base + uint32_t(at)), v, size); }
    void wait(int ms) { m.run_for(uint64_t(ms) * kMillisecond); }

    void put32(uint32_t at, uint32_t v) { m.cpu.dma_write(at, &v, 4); }
    uint32_t get32(uint32_t at) { uint32_t v; m.dma_read(at, &v, 4); return v; }
    void empty_list() { for (uint32_t n = 0; n < 1024; n++) put32(kList + 4 * n, kQueue | 2); put32(kQueue, 1); put32(kQueue + 4, 1); }

    void begin() {
        config(0x20, base, 4);
        config(0x04, 5, 2);
        set(0, 4); wait(11); set(0, 0);
        empty_list();
        set(8, kList, 4);
        set(4, 0xF);
        set(0, 0xC1);
    }
    // Resets the device at a socket, as every system does
    void wake_up(int socket) {
        set(0x10 + 2 * socket, 0x200); wait(11);
        set(0x10 + 2 * socket, 0); wait(1);
        set(0x10 + 2 * socket, 0xE); wait(11);
    }

    struct Packet { uint8_t pid; int size; uint32_t data; bool toggle = false; uint32_t flags = 0; };
    // Puts the packets into one queue and waits for its end. The result is the number of packets that are done.
    uint32_t status[64] = {};
    int run(int address, int endpoint, const std::vector<Packet>& packets, int ms = 20) {
        for (size_t n = 0; n < packets.size(); n++) {
            const Packet& p = packets[n];
            const uint32_t at = kPackets + uint32_t(n) * 16;
            put32(at, n + 1 < packets.size() ? (at + 16) | 4 : 1);
            put32(at + 4, kActive | kThree | 0x7FF | p.flags);
            put32(at + 8, uint32_t(p.size - 1) << 21 | uint32_t(p.toggle) << 19 | uint32_t(endpoint) << 15 | uint32_t(address) << 8 | p.pid);
            put32(at + 12, p.data);
        }
        put32(kQueue + 4, kPackets);
        for (int n = 0; n < ms; n++) {
            wait(1);
            const uint32_t element = get32(kQueue + 4);
            if (element & 1 || !(get32(element + 4) & kActive)) break;
        }
        put32(kQueue + 4, 1);
        int done = 0;
        for (size_t n = 0; n < packets.size(); n++) {
            status[n] = get32(kPackets + uint32_t(n) * 16 + 4);
            done += !(status[n] & (kActive | kStalled));
        }
        return done;
    }
    static int length(uint32_t status) { return int(status + 1) & 0x7FF; }

    // A control transfer. -1: refused, -2: no answer
    int control(int address, uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint16_t size, void* data = nullptr, int packet = 8) {
        const uint8_t setup[8] = {type, request, uint8_t(value), uint8_t(value >> 8), uint8_t(index), uint8_t(index >> 8), uint8_t(size), uint8_t(size >> 8)};
        m.cpu.dma_write(kData, setup, 8);
        const bool to_pc = type & 0x80;
        if (!to_pc && size) m.cpu.dma_write(kData + 64, data, size);
        if (run(address, 0, {{SETUP, 8, kData}}) != 1) return -2;
        int got = 0;
        bool toggle = true;
        while (got < size) {
            const int part = std::min(packet, size - got);
            if (run(address, 0, {{to_pc ? IN : OUT, part, kData + 64 + uint32_t(got), toggle}}) != 1) return -1;
            const int n = length(status[0]);
            got += n;
            toggle = !toggle;
            if (n < part) break;
        }
        if (run(address, 0, {{to_pc ? OUT : IN, 0, 0, true}}) != 1) return -1;
        if (to_pc && data) m.dma_read(kData + 64, data, size_t(got));
        return got;
    }
    Bytes describe(int address, int kind, int number = 0, int size = 255, bool interface = false) {
        Bytes d(static_cast<size_t>(size));
        const int n = control(address, interface ? 0x81 : 0x80, 6, uint16_t(kind << 8 | number), 0, uint16_t(size), d.data(), 8);
        d.resize(size_t(std::max(n, 0)));
        return d;
    }
    std::string text(int address, int number) {
        const Bytes d = describe(address, 3, number);
        std::string s;
        for (size_t n = 2; n + 1 < d.size(); n += 2) s += char(d[n]);
        return s;
    }

    // --- stick
    int stick = 3;
    struct Result { int code = -1; uint32_t rest = 0; Bytes data; bool refused = false; };  // code -1: no answer, -2: a wrong one
    int packet = 64;
    Result command(const Bytes& block, uint32_t size, bool to_pc, const Bytes& data = {}, int real = -1) {
        static uint32_t tag = 77;
        Bytes c = {'U', 'S', 'B', 'C'};
        tag++;
        for (uint32_t v : {tag, size}) for (int n = 0; n < 32; n += 8) c.push_back(uint8_t(v >> n));
        c.insert(c.end(), {uint8_t(to_pc ? 0x80 : 0), 0, uint8_t(block.size())});
        c.insert(c.end(), block.begin(), block.end());
        c.resize(31);
        m.cpu.dma_write(kData, c.data(), 31);
        Result r;
        if (run(stick, 2, {{OUT, 31, kData}}) != 1) return r;
        const uint32_t all = real < 0 ? size : uint32_t(real);
        for (uint32_t at = 0; at < all;) {  // up to 32 packets at once, as drivers do
            std::vector<Packet> list;
            const uint32_t from = at;
            for (; at < all && list.size() < 32; at += uint32_t(packet)) {
                const int part = int(std::min(uint32_t(packet), all - at));
                if (!to_pc) m.cpu.dma_write(kData + at - from, &data[at], size_t(part));
                list.push_back({to_pc ? IN : OUT, part, kData + at - from, bool(list.size() & 1), to_pc ? kShort : 0});
            }
            const int done = run(stick, to_pc ? 1 : 2, list, 200);
            bool end = false;
            for (int n = 0; n < done; n++) {
                const int k = length(status[n]);
                if (to_pc) {
                    const size_t old = r.data.size();
                    r.data.resize(old + size_t(k));
                    m.dma_read(list[size_t(n)].data, &r.data[old], size_t(k));
                }
                end |= k < list[size_t(n)].size;
            }
            if (done < int(list.size())) {
                if (!(status[done] & kStalled) && !end) return r;
                if (status[done] & kStalled) { r.refused = true; control(stick, 2, 1, 0, to_pc ? 0x81 : 2, 0, nullptr, 64); }
                end = true;
            }
            if (end) break;
        }
        for (int again = 0; again < 2; again++) {
            if (run(stick, 1, {{IN, 13, kData + 0x8000}}) == 1) {
                uint8_t s[13];
                m.dma_read(kData + 0x8000, s, 13);
                uint32_t t;
                std::memcpy(&t, s + 4, 4);
                std::memcpy(&r.rest, s + 8, 4);
                r.code = length(status[0]) == 13 && std::memcmp(s, "USBS", 4) == 0 && t == tag ? s[12] : -2;
                return r;
            }
            if (!(status[0] & kStalled)) return r;
            r.refused = true;
            control(stick, 2, 1, 0, 0x81, 0, nullptr, 64);
        }
        return r;
    }
    static Bytes block(uint8_t op, uint32_t sector, uint32_t count) { return {op, 0, uint8_t(sector >> 24), uint8_t(sector >> 16), uint8_t(sector >> 8), uint8_t(sector), 0, uint8_t(count >> 8), uint8_t(count), 0}; }
    Result read(uint32_t sector, uint32_t count) { return command(block(0x28, sector, count), count * 512, true); }
    Result write(uint32_t sector, const Bytes& d) { return command(block(0x2A, sector, uint32_t(d.size() / 512)), uint32_t(d.size()), false, d); }
    int sense() { const Result r = command({3, 0, 0, 0, 18, 0}, 18, true); return r.code == 0 && r.data.size() == 18 ? r.data[2] << 8 | r.data[12] : -1; }
    void set_up_stick(int address = 3) {
        wake_up(1);
        control(0, 0, 5, uint16_t(address), 0, 0, nullptr, 64);
        stick = address;
        control(stick, 0, 9, 1, 0, 0, nullptr, 64);
    }
    Bytes report(int address, int size, int ms = 20) {  // empty: nothing new
        if (run(address, 1, {{IN, size, kData}}, ms) != 1) return {};
        Bytes d(static_cast<size_t>(length(status[0])));
        m.dma_read(kData, d.data(), d.size());
        return d;
    }
};
std::string hex(const Bytes& d) {
    std::string s;
    char t[4];
    for (uint8_t b : d) { std::snprintf(t, sizeof t, "%02x ", b); s += t; }
    return s;
}
bool good(const Driver::Result& r, uint64_t from) {
    for (size_t n = 0; n < r.data.size(); n++) if (r.data[n] != pattern(from + n)) return false;
    return r.code == 0 && !r.data.empty();
}

// --- the tests

void controller() {
    auto m = pc(nullptr);
    Driver d(*m, false);
    check(d.config(0, 4) == 0x70208086 && d.config(8, 4) == 0x0C030001, "controller: a PIIX3 with revision 1, as Windows 98 wants it");
    d.config(0x20, 0xFFFFFFFF, 4);
    check(d.config(0x20, 4) == 0xFFFFFFE1, "controller: its ports can be put anywhere");
    d.begin();
    check(d.get(0) == 0xC1 && !(d.get(2) & 0x20), "controller: runs");
    const uint32_t a = d.get(6);
    d.wait(100);
    check(std::abs(int(d.get(6) - a & 0x7FF) - 100) <= 1, "controller: 1000 lists in a second");
    check((d.get(0x10) & 0x3F7) == 0x93 && (d.get(0x12) & 0x3F7) == 0x80, "sockets: the tablet is there, the second one is empty");
    d.wake_up(0);
    check((d.get(0x10) & 0x1F) == 0x15, "sockets: working after a reset");
    d.set(0, 0); d.wait(2);
    check(d.get(2) & 0x20, "controller: stops");
    d.set(0, 1);
    d.put32(kPackets, 1); d.put32(kPackets + 4, kActive | kThree); d.put32(kPackets + 8, 0x55); d.put32(kQueue + 4, kPackets);
    d.wait(3);
    check((d.get(2) & 0x30) == 0x30 && !(d.get(0) & 1), "controller: an impossible packet stops it");
    d.set(2, 0x3F);
    d.put32(kQueue + 4, 1);
    d.set(0, 2); d.wait(1);
    check(d.get(0) == 0 && d.get(4) == 0, "controller: reset");
}

void tablet() {
    auto m = pc(nullptr);
    Driver d(*m);
    check(!m->usb->pointer_ready(), "tablet: not in use before the guest asks it");
    d.wake_up(0);
    Bytes b = d.describe(0, 1, 0, 8);
    check(b.size() == 8 && b[0] == 18 && b[7] == 8, "tablet: the first 8 bytes of its description");
    check(d.control(0, 0, 5, 2, 0, 0) == 0, "tablet: gets the address 2");
    check(d.describe(0, 1).empty() && d.status[0] & kTimeout, "tablet: does not answer at the old address");
    b = d.describe(2, 1);
    check(b.size() == 18 && b[8] == 0x09 && b[9] == 0x12 && b[10] == 1, "tablet: description " + hex(b));
    check(d.text(2, 1) == "emu386" && d.text(2, 2) == "Touch screen pointer", "tablet: names");
    b = d.describe(2, 2);
    check(b.size() == 34 && b[2] == 34 && b[14] == 3 && b[15] == 0, "tablet: configuration");
    const int size = b.size() == 34 ? b[25] | b[26] << 8 : 0;
    b = d.describe(2, 0x22, 0, 255, true);
    check(int(b.size()) == size && size > 50, "tablet: what its reports mean");
    check(d.describe(2, 7).empty() && d.status[0] & kStalled, "tablet: refuses what it does not know");
    check(d.describe(2, 1).size() == 18, "tablet: and answers again after that");
    check(d.report(2, 8).empty() && d.status[0] & kTimeout, "tablet: silent before it is configured");
    check(d.control(2, 0, 9, 1, 0, 0) == 0, "tablet: configured");
    check(d.report(2, 8).empty() && (d.status[0] & (kNak | kActive)) == (kNak | kActive), "tablet: nothing new");
    check(m->usb->pointer_ready(), "tablet: in use");

    UsbTablet& t = m->usb->tablet();
    t.point(0x1234, 0x7FFF, 0, 0);
    check(hex(d.report(2, 8)) == "00 34 12 ff 7f 00 ", "tablet: place");
    t.point(0x1234, 0x7FFF, 0, 0);
    check(d.report(2, 8).empty(), "tablet: the same place is no news");
    for (int n = 0; n < 50; n++) t.point(n, 2 * n, 0, 0);
    check(d.report(2, 8).size() == 6 && hex(d.report(2, 8)) == "00 31 00 62 00 00 " && d.report(2, 8).empty(), "tablet: of many movements only the last one counts");
    t.point(100, 100, 0, 1); t.point(100, 100, 0, 0); t.point(100, 100, 0, 1); t.point(100, 100, 0, 0);
    std::string all;
    for (Bytes r; !(r = d.report(2, 8)).empty();) all += hex({r[0], r[1]});
    check(all == "00 64 01 64 00 64 01 64 00 64 ", "tablet: the pointer moves first, then every click is told");
    t.point(100, 100, -3, 0); t.point(100, 100, 2, 0);
    check(hex(d.report(2, 8)) == "00 64 00 64 00 fd " && hex(d.report(2, 8)) == "00 64 00 64 00 02 " && d.report(2, 8).empty(), "tablet: wheel");
    t.point(-5, 99999, 0, 0xFF);
    check(hex(d.report(2, 8)) == "00 00 00 ff 7f 00 " && hex(d.report(2, 8)) == "07 00 00 ff 7f 00 ", "tablet: stays inside the screen");
    for (int n = 0; n < 200; n++) t.point(5, 5, 0, n & 1);
    t.point(5, 5, 0, 0);
    Bytes last;
    for (Bytes r; !(r = d.report(2, 8)).empty();) last = r;
    check(!last.empty() && last[0] == 0, "tablet: no button stays down when nobody listens for a while");
    d.wait(1500);
    check(!m->usb->pointer_ready(), "tablet: no longer in use when nobody asks");

    // Every pixel of the usual screens, as Windows calculates it
    bool exact = true;
    for (auto [w, h] : {std::pair{640, 480}, {800, 600}, {1024, 768}, {1280, 1024}, {1600, 1200}})
        for (int n : {w, h}) for (int p = 0; p < n; p++) exact &= pointer_place(p, n) * n / 0x8000 == p && pointer_place(p, n) * n / 0x7FFF == p;
    check(exact, "tablet: every pixel can be reached");

    // Sleep: a touch wakes the PC
    d.control(2, 0, 3, 1, 0, 0);
    d.set(0, 0xD8 & ~1); d.set(0, 0x19); d.set(2, 0x3F);
    d.wait(5);
    t.point(7, 7, 0, 0);
    check(d.get(2) & 4 && d.get(0) & 0x10, "tablet: wakes a sleeping PC");
}

void keyboard() {
    auto m = pc(nullptr);
    Driver d(*m);
    m->usb->plug_keyboard();
    d.wait(1);
    check(d.get(0x12) & 2, "keyboard: plugging it in is news");
    d.wake_up(1);
    d.control(0, 0, 5, 9, 0, 0);
    const Bytes b = d.describe(9, 2);
    check(b.size() == 34 && b[14] == 3 && b[15] == 1 && b[16] == 1, "keyboard: fit for a BIOS");
    d.control(9, 0, 9, 1, 0, 0);
    m->key(0x1E, true); m->key(0x1E, false);
    check(d.report(9, 8).empty(), "keyboard: before it is in use, the PS/2 keyboard gets the keys");
    m->key(0x2A, true); m->key(0x1E, true);
    check(hex(d.report(9, 8)) == "02 00 00 00 00 00 00 00 " && hex(d.report(9, 8)) == "02 00 04 00 00 00 00 00 ", "keyboard: Shift and A");
    m->key(0xE01D, true); m->key(0x1E, false); m->key(0x2A, false); m->key(0xE01D, false);
    check(hex(d.report(9, 8)) == "12 00 04 00 00 00 00 00 " && hex(d.report(9, 8)) == "12 00 00 00 00 00 00 00 " && hex(d.report(9, 8)) == "10 00 00 00 00 00 00 00 " && hex(d.report(9, 8)) == "00 00 00 00 00 00 00 00 ", "keyboard: in the right order");
    for (uint16_t k = 0x10; k < 0x17; k++) m->key(k, true);
    Bytes last;
    for (Bytes r; !(r = d.report(9, 8)).empty();) last = r;
    check(hex(last) == "00 00 01 01 01 01 01 01 ", "keyboard: seven keys are too many");
    for (uint16_t k = 0x10; k < 0x17; k++) m->key(k, false);
    for (Bytes r; !(r = d.report(9, 8)).empty();) last = r;
    check(hex(last) == "00 00 00 00 00 00 00 00 ", "keyboard: all keys are up again");
    uint8_t lights = 5;
    check(d.control(9, 0x21, 9, 0x200, 0, 1, &lights) == 1 && m->usb->keyboard()->lights() == 5, "keyboard: lights");
    check(d.control(9, 0x21, 10, 0x0500, 0, 0) == 0, "keyboard: repetition every 20 ms");
    int n = 0;
    for (int k = 0; k < 10; k++) { n += !d.report(9, 8, 1).empty(); d.wait(19); }
    check(n >= 8 && n <= 10, "keyboard: repeats its news " + std::to_string(n) + " times");
    d.control(9, 0x21, 10, 0, 0, 0);
    m->usb->plug_stick(stick_image("key.img"));
    d.wait(1);
    check(!(d.get(0x12) & 1), "sockets: first the keyboard is gone");
    d.wait(1100);
    check((d.get(0x12) & 3) == 3, "sockets: a second later the stick is there");
    m->usb->plug_stick(nullptr);
    d.wait(5);
    check(!(d.get(0x12) & 1) && !m->usb->stick_disk(), "sockets: empty again");
}

void stick() {
    auto m = pc(stick_image("stick.img"));
    Driver d(*m);
    d.set_up_stick();
    check(d.text(3, 3) == "454D55333836", "stick: serial number");
    uint8_t units = 9;
    check(d.control(3, 0xA1, 0xFE, 0, 0, 1, &units, 64) == 1 && units == 0, "stick: one unit");
    auto r = d.command({0x12, 0, 0, 0, 36, 0}, 36, true);
    check(r.code == 0 && r.data.size() == 36 && r.data[1] == 0x80 && std::memcmp(&r.data[8], "emu386  USB stick       1.0 ", 28) == 0, "stick: who it is");
    r = d.command({0x25}, 8, true);
    check(r.code == 0 && hex(r.data) == "00 00 0f ff 00 00 02 00 ", "stick: size");
    r = d.command({0x23, 0, 0, 0, 0, 0, 0, 0, 252, 0}, 252, true);
    check(r.code == 0 && r.data.size() == 12 && r.rest == 240, "stick: a short answer, and how much is missing");
    check(d.command({0}, 0, false).code == 0, "stick: ready");
    check(good(d.read(0, 1), 0) && good(d.read(5, 3), 5 * 512) && good(d.read(kSectors - 1, 1), (kSectors - 1) * 512ull), "stick: reads sectors");
    r = d.read(100, 200);
    check(good(r, 100 * 512) && r.data.size() == 200 * 512 && !r.rest, "stick: reads 200 sectors at once");

    Bytes data(130 * 512);
    for (size_t n = 0; n < data.size(); n++) data[n] = uint8_t(n * 7 + n / 512);
    r = d.write(1000, data);
    check(r.code == 0 && !r.rest, "stick: writes 130 sectors");
    check(d.read(1000, 130).data == data && good(d.read(999, 1), 999 * 512) && good(d.read(1130, 1), 1130 * 512), "stick: they are there, and nothing else has changed");
    check(m->usb->stick()->sectors_written() == 130, "stick: counts");

    // Mistakes of the guest
    r = d.read(kSectors - 1, 2);
    check(r.code == 1 && r.data.empty() && r.refused && r.rest == 1024 && d.sense() == 0x0521, "stick: nothing behind the end");
    r = d.read(0xFFFFFFFF, 1);
    check(r.code == 1 && d.sense() == 0x0521, "stick: nor far behind it");
    r = d.write(kSectors, Bytes(512));
    check(r.code == 1 && r.rest == 512 && d.sense() == 0x0521, "stick: nor can that be written");
    check(d.command({0xEE}, 0, false).code == 1 && d.sense() == 0x0520 && d.sense() == 0, "stick: an unknown command, and the reason is told once");
    r = d.command(d.block(0x28, 7, 1), 1024, true);
    check(r.code == 0 && r.data.size() == 512 && r.rest == 512, "stick: the guest expects more than it asked for");
    r = d.command(d.block(0x28, 7, 2), 512, true);
    check(r.code == 2, "stick: the guest expects less than it asked for");
    r = d.command(d.block(0x28, 7, 1), 0, false);
    check(r.code == 2, "stick: the guest expects nothing but asks for something");
    r = d.command(d.block(0x28, 7, 1), 512, false, Bytes(512));
    check(r.code == 2, "stick: the guest reads, but wants to send");
    check(good(d.read(7, 1), 7 * 512), "stick: still fine after that");
    Bytes wrong(31, 'x');
    m->cpu.dma_write(kData, wrong.data(), 31);
    check(d.run(3, 2, {{OUT, 31, kData}}) == 0 && d.status[0] & kStalled, "stick: refuses nonsense");
    d.control(3, 2, 1, 0, 2, 0, nullptr, 64);
    check(d.run(3, 2, {{OUT, 31, kData}}) == 0, "stick: and everything after it");
    check(d.control(3, 0x21, 0xFF, 0, 0, 0, nullptr, 64) == 0, "stick: until its reset");
    d.control(3, 2, 1, 0, 2, 0, nullptr, 64);
    d.control(3, 2, 1, 0, 0x81, 0, nullptr, 64);
    check(good(d.read(9, 1), 9 * 512), "stick: then it works again");

    // How fast: real USB 1.1 carries about 1 MB in a second
    const uint64_t from = m->clock.now();
    for (int n = 0; n < 8; n++) d.read(0, 128);
    const double ms = double(m->clock.now() - from) / 1e6;
    std::printf("      512 KB in %.0f ms\n", ms);
    check(ms < 1000, "stick: speed");

    auto locked = pc(stick_image("locked.img", Disk::Changes::None));
    Driver l(*locked);
    l.set_up_stick();
    r = l.write(3, Bytes(512, 1));
    check(r.code == 1 && l.sense() == 0x0727 && good(l.read(3, 1), 3 * 512), "stick: write protection");
    r = l.command({0x1A, 0, 0x3F, 0, 192, 0}, 192, true);
    check(r.code == 0 && r.data.size() == 4 && r.data[2] == 0x80, "stick: says that it is protected");
}

// Interrupts, and the order of the work
void lists() {
    auto m = pc(stick_image("lists.img"));
    Driver d(*m);
    d.set_up_stick();
    auto line = [&] { return bool(d.get(2) & 0x1F); };
    d.set(2, 0x3F);
    d.control(3, 0, 9, 1, 0, 0, nullptr, 64);
    check(!line(), "lists: no news without a mark");
    uint8_t setup[8] = {0x80, 6, 0, 1, 0, 0, 18, 0};
    m->cpu.dma_write(kData, setup, 8);
    d.run(3, 0, {{SETUP, 8, kData}, {IN, 64, kData + 64, true, kShort}, {OUT, 0, 0, true, kInterrupt}});
    check((d.get(2) & 3) == 1 && Driver::length(d.status[1]) == 18 && d.status[2] & kActive, "lists: a short packet ends the queue and is told");
    d.set(2, 1);
    d.run(3, 0, {{OUT, 0, 0, true, kInterrupt}});
    check((d.get(2) & 3) == 1, "lists: the mark at the last packet");
    d.set(2, 1);
    d.run(55, 1, {{IN, 8, kData}}, 30);
    check(d.status[0] & kStalled && d.get(2) & 2, "lists: nobody at this address, after three tries");
    d.set(2, 3);
    // Two queues that point to each other: this must end
    d.put32(kQueue, (kQueue + 16) | 2); d.put32(kQueue + 16, kQueue | 2); d.put32(kQueue + 20, 1);
    d.wait(50);
    check(d.get(0) & 1, "lists: a ring of queues ends");
    check(good(d.read(1, 8), 512), "lists: and the work in it is done");
    d.empty_list();
    // Packets outside of a queue, like those for sound, pointing to themselves
    d.put32(kPackets + 0x800, (kPackets + 0x800)); d.put32(kPackets + 0x804, 0);
    for (uint32_t n = 0; n < 1024; n++) d.put32(kList + 4 * n, kPackets + 0x800);
    d.wait(50);
    check(d.get(0) & 1, "lists: a packet that points to itself ends");
    d.empty_list();
    // Interrupt line: 10 of 11 (PIRQD) as the bridge says
    m->io_write(0xCF8, 0x80000860, 4);
    m->io_write(0xCFF, 11, 1);
    auto pending = [&] { m->io_write(0xA0, 0x0A, 1); return bool(m->io_read(0xA0, 1) & 8); };
    d.set(2, 0x3F); d.set(4, 0);
    d.run(55, 1, {{IN, 8, kData}}, 30);
    const bool before = pending();
    d.set(4, 0xF);
    check(!before && pending(), "interrupt: only if the guest wants it");
    d.set(2, 0x3F);
    m->pic.set(11, false);
}

// The state after each step of a transfer, continued in a new machine
void states() {
    const std::string file = folder + "/usb.state";
    auto disk = stick_image("state.img", Disk::Changes::Keep);
    auto m = pc(std::move(disk));
    Driver first(*m);
    first.set_up_stick();
    first.wake_up(0);
    first.control(0, 0, 5, 2, 0, 0);
    first.control(2, 0, 9, 1, 0, 0);
    first.report(2, 8);
    m->usb->tablet().point(50, 60, 0, 1);
    Bytes c = {'U', 'S', 'B', 'C', 1, 2, 3, 4, 0, 16, 0, 0, 0x80, 0, 10};
    const Bytes b = Driver::block(0x28, 40, 8);
    c.insert(c.end(), b.begin(), b.end());
    c.resize(31);
    m->cpu.dma_write(kData, c.data(), 31);
    first.run(3, 2, {{OUT, 31, kData}});
    first.run(3, 1, {{IN, 64, kData}});
    check(m->save_state(file, "", error), "state: saved in the middle of a transfer " + error);
    const uint64_t number = m->fingerprint();
    m.reset();
    auto open = [&] { auto d = Disk::open(folder + "/state.img", Disk::Changes::Keep, folder + "/state.img.changes", error); return d; };
    m = pc(open());
    check(m->load_state(file, error) && m->fingerprint() == number, "state: the same after loading " + error);
    Driver d(*m, false);
    std::vector<Driver::Packet> rest;
    for (int n = 1; n < 32; n++) rest.push_back({IN, 64, kData + uint32_t(n) * 64});
    Bytes data(31 * 64);
    bool ok = d.run(3, 1, rest, 50) == 31;
    m->dma_read(kData + 64, data.data(), data.size());
    for (size_t n = 0; n < data.size(); n++) ok &= data[n] == pattern(40 * 512 + 64 + n);
    check(ok, "state: the transfer goes on");
    check(hex(d.report(2, 8)) == "00 32 00 3c 00 00 " && hex(d.report(2, 8)) == "01 32 00 3c 00 00 " && m->usb->pointer_ready(), "state: the touch is not lost");
    m.reset();
    m = pc(nullptr);
    check(!m->load_state(file, error), "state: not without the stick: " + error);

    Bytes good_file;
    read_file(file, good_file);
    std::mt19937 random(3);
    const char name[] = "USB \1\0\0";
    const size_t section = size_t(std::search(good_file.begin(), good_file.end(), name, name + 8) - good_file.begin());
    uint64_t size = 0;
    if (section + 16 < good_file.size()) std::memcpy(&size, &good_file[section + 8], 8);
    check(size > 300 && section + 16 + size < good_file.size(), "state: section of " + std::to_string(size) + " bytes");
    int loaded = 0;
    for (int n = 0; n < 300; n++) {  // damaged files: an error or any state, but no crash
        Bytes bad = good_file;
        // Most of the section is the data of the transfer
        const size_t at = section + 16 + (n & 1 ? random() % size : random() % 2 ? 256 + random() % 60 : size - 1 - random() % 90);
        bad[at] = uint8_t(random() % 2 ? random() : 0xFF);
        write_file(file, bad.data(), bad.size());
        m.reset();
        m = pc(open());
        if (!m->load_state(file, error)) continue;
        loaded++;
        Driver e(*m, false);
        e.run(3, 1, {{IN, 64, kData}, {IN, 64, kData}}, 3);
        e.run(2, 1, {{IN, 8, kData}}, 3);
        e.run(3, 2, {{OUT, 64, kData}}, 3);
        m->usb->tablet().point(1, 2, 3, 4);
    }
    std::printf("      %d of 300 damaged states were loaded\n", loaded);
}

// Anything can come from a guest. Nothing may break, and after a reset everything works.
void nonsense(int count) {
    auto m = pc(stick_image("random.img"));
    Driver d(*m);
    std::mt19937 random(1);
    auto pick = [&](std::initializer_list<uint32_t> l) { return *(l.begin() + random() % l.size()); };
    d.set_up_stick();
    d.wake_up(0);
    d.control(0, 0, 5, 2, 0, 0);
    d.control(2, 0, 9, 1, 0, 0);
    for (int n = 0; n < count; n++) {
        Bytes data(64);
        for (uint8_t& b : data) b = uint8_t(random() % 4 ? random() % 12 : random());
        if (random() % 3 == 0) {  // nearly a command
            std::memcpy(&data[0], "USBC", 4);
            const uint32_t size = pick({0, 1, 13, 36, 512, 513, 4096, 0xFFFFFFFF});
            std::memcpy(&data[8], &size, 4);
            data[15] = uint8_t(pick({0, 3, 0x12, 0x1A, 0x23, 0x25, 0x28, 0x2A, 0x08, 0x0A, 0xA8, 0xAA, 0x5A, 0x1B}));
        }
        m->cpu.dma_write(kData, data.data(), 64);
        std::vector<Driver::Packet> list;
        for (uint32_t k = 1 + random() % 4; k; k--) list.push_back({uint8_t(pick({SETUP, IN, OUT, IN, OUT})), int(pick({0, 1, 8, 8, 13, 31, 31, 64, 64, 512, 1280})), kData + uint32_t(random() % 3) * 64, bool(random() & 1), uint32_t(random()) & (kInterrupt | kShort)});
        d.run(int(pick({0, 2, 3, 3, 3, 4})), int(pick({0, 0, 1, 1, 2, 2, 3, 15})), list, 3);
        if (random() % 50 == 0) m->usb->tablet().point(int(random() % 40000) - 2000, int(random() % 40000), int(random() % 9) - 4, int(random() % 8));
        if (random() % 200 == 0) { const uint16_t v = uint16_t(random()); d.set(int(random() % 32) & ~1, v); }
        if (random() % 100 == 0) { d.begin(); d.set_up_stick(); d.wake_up(0); d.control(0, 0, 5, 2, 0, 0); d.control(2, 0, 9, 1, 0, 0); }
        if (random() % 1500 == 0) { m->usb->plug_stick(nullptr); d.wait(5); m->usb->plug_stick(stick_image("random.img")); d.wait(1005); }
    }
    d.begin();
    d.set_up_stick();
    auto r = d.command({0x25}, 8, true);
    check(r.code == 0 && hex(r.data) == "00 00 0f ff 00 00 02 00 ", "nonsense: the stick still works after " + std::to_string(count) + " random lists");
}

}  // namespace

int main(int argc, char** argv) {
    char name[] = "/tmp/emu386-usb-XXXXXX";
    folder = mkdtemp(name);
    controller();
    tablet();
    keyboard();
    stick();
    lists();
    states();
    nonsense(argc > 1 ? std::atoi(argv[1]) : 20000);
    if (system(("rm -rf " + folder).c_str())) return 1;
    std::printf(failed ? "%d FAILED\n" : "all tests passed\n", failed);
    return failed != 0;
}
