// Save states: a session that is saved, closed and continued in a new machine must end exactly like one that was never
// interrupted. test_state IMAGE_FOLDER FIRMWARE_FOLDER [POINTS [new]]     new: with the Cirrus, sound and network
// cards, the USB tablet and a USB stick
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "machine/library.h"
#include "machine/machine.h"
#include "util/png.h"

using namespace emu;

namespace {

int failures = 0;
#define CHECK(x) do { if (!(x)) { failures++; std::printf("FAIL line %d: %s %s\n", __LINE__, #x, error.c_str()); } } while (0)

std::string error, folder, image, firmware;
bool new_cards = false;

// Starts FreeDOS, writes to the hard disk and the floppy, plays with the mouse and changes the video mode.
struct Event { uint32_t ms; const char* text; };
constexpr Event kEvents[] = {
    {2500, "\n"}, {9000, "copy autoexec.bat x.txt\n"}, {9600, "copy /b fdauto.bat+fdconfig.sys+kernel.sys a:\\y.bin\n"}, {11500, "dir a:\n"},
    {12000, "copy a:\\y.bin z.bin\n"}, {12700, "copy z.bin d:\\\n"}, {13500, "mode co40\n"}, {14000, "echo done > done.txt\n"}, {14500, "del x.txt\n"},
};
constexpr uint32_t kEnd = 16000, kStep = 10;

std::unique_ptr<Disk> open_disk(const std::string& base, const std::string& changes) {
    auto d = Disk::open(base, Disk::Changes::Keep, changes, error);
    if (!d) { std::printf("FAIL: %s\n", error.c_str()); exit(1); }
    return d;
}
std::unique_ptr<Machine> machine(const std::string& changes, uint32_t ram = 0, bool cards = new_cards) {
    MachineConfig c;
    ImageInfo info;
    if (cards) { c.video = VideoCard::Cirrus; c.sound = SoundCard::Sb16; c.network = NetworkCard::Rtl8029; c.usb = UsbController::Uhci; }
    if (!load_image(image, info, error) || !read_file(firmware + "/bios.bin", c.bios) || !read_file(firmware + "/" + vga_bios_file(c.video), c.vga_bios)) {
        std::printf("FAIL: %s\n", error.c_str());
        exit(1);
    }
    c.ram_mb = ram ? ram : info.ram_mb;
    c.mips = 25;
    c.hard_disk[0] = open_disk(info.disk_path(), changes + ".hd");
    c.floppy[0] = open_disk(folder + "/floppy.img", changes + ".fd");
    if (cards) c.stick = open_disk(folder + "/stick.img", changes + ".us");
    return std::make_unique<Machine>(std::move(c));
}

uint16_t scan_code(char c) {
    static const char kKeys[] = "\0\x1B" "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    for (uint16_t n = 1; n < 58; n++)
        if (kKeys[n] == c) return n;
    return 0;
}
// One step of 10 ms, with the input that belongs to it. A key goes down in one step and up in the next.
void step(Machine& m, uint32_t ms) {
    for (const Event& e : kEvents) {
        const uint32_t at = ms - e.ms, n = at / (2 * kStep);
        if (ms < e.ms || n >= std::strlen(e.text) || (!new_cards && std::strstr(e.text, "d:"))) continue;  // d: is the stick
        char c = e.text[n];
        const bool shift = std::strchr("+:>", c) && c, down = at / kStep % 2 == 0;
        c = c == '+' ? '=' : c == ':' ? ';' : c == '>' ? '.' : c;
        if (shift && down) m.keyboard.key(0x2A, true);
        m.keyboard.key(scan_code(c), down);
        if (shift && !down) m.keyboard.key(0x2A, false);
    }
    if (ms % 700 < 100) m.keyboard.mouse(int(ms % 7) - 3, 2, 0, ms % 700 < 50);
    m.run_for(kStep * kMillisecond);
}
void copy(const std::string& from, const std::string& to) {
    std::vector<uint8_t> b;
    CHECK(read_file(from, b) && write_file(to, b.data(), b.size()));
}
// The changes of all disks at the moment of a saved state
void copy_disks(const std::string& from, const std::string& to) {
    for (const char* e : {".hd", ".fd", ".us"}) if (new_cards || e[1] != 'u') copy(from + e, to + e);
}
bool on_screen(Machine& m, const char* text) {
    for (const std::string& l : m.vga.cells().lines())
        if (l.find(text) != std::string::npos) return true;
    return false;
}
uint64_t contents(Machine& m) {
    uint64_t h = 1;
    std::vector<uint8_t> b(1 << 20);
    for (Disk* d : m.media()) {
        if (!d) continue;
        for (uint64_t at = 0; at < d->size(); at += b.size()) {
            const size_t n = size_t(std::min<uint64_t>(b.size(), d->size() - at));
            CHECK(d->read(at, b.data(), n));
            uint64_t w;
            for (size_t k = 0; k + 8 <= n; k += 8) { std::memcpy(&w, &b[k], 8); h = (h ^ w) * 0x9E3779B97F4A7C15; h ^= h >> 32; }
        }
    }
    return h;
}
struct End { uint64_t state, disks; };

// The error cases, with the state in `path` and copies of its disks
void refused(const std::string& path) {
    copy_disks(path, path + "-w");
    { auto m = machine(path + "-w", 32); CHECK(!m->load_state(path, error) && error.find("64 MB") != std::string::npos); }
    { auto m = machine(path + "-w", 0, !new_cards); CHECK(!m->load_state(path, error) && error.find("cards") != std::string::npos); }
    {   // the guest wrote something after the state was saved
        auto m = machine(path + "-w");
        uint8_t sector[512] = {};
        CHECK(m->media()[0]->read(0, sector, 512) && m->media()[0]->write(0, sector, 512));
        CHECK(!m->load_state(path, error) && error.find("hard disk") != std::string::npos);
    }
    { auto m = machine(path + "-w"); CHECK(!m->load_state(path, error)); }
    std::vector<uint8_t> b;
    CHECK(read_file(path, b));
    for (size_t size : {size_t(0), size_t(7), size_t(500), b.size() / 2, b.size() - 1}) {  // cut off
        CHECK(write_file(path + "-cut", b.data(), size));
        copy_disks(path, path + "-w");
        CHECK(!machine(path + "-w")->load_state(path + "-cut", error));
    }
    b[0x200000 % b.size()] ^= 0;  // unchanged: must work
    copy_disks(path, path + "-w");
    CHECK(write_file(path + "-cut", b.data(), b.size()) && machine(path + "-w")->load_state(path + "-cut", error));
}

int run(int points) {
    CHECK(create_empty_image(folder + "/floppy.img", 1474560, error));
    // A local copy, because the project can be on a slow drive
    if (system(("mkdir " + folder + "/image && cp --sparse=always " + image + "/disk.img " + image + "/machine.json " + folder + "/image").c_str()) != 0) return 1;
    image = folder + "/image";
    if (system(("mformat -i " + folder + "/floppy.img -f 1440 ::").c_str()) != 0) return 1;
    // The stick: one partition of 8 MB from sector 63 on
    CHECK(create_empty_image(folder + "/stick.img", 16384 * 512, error));
    if (system(("mformat -i " + folder + "/stick.img@@32256 -T 16321 -h 16 -s 63 -H 63 ::").c_str()) != 0) return 1;
    if (auto stick = open_disk(folder + "/stick.img", folder + "/stick.new"); stick) {
        uint8_t sector[512] = {};
        const uint8_t entry[16] = {0, 1, 1, 0, 4, 15, 63, 16, 63, 0, 0, 0, 0xC1, 0x3F, 0, 0};
        std::memcpy(sector + 446, entry, 16);
        sector[510] = 0x55;
        sector[511] = 0xAA;
        CHECK(stick->write(0, sector, 512) && stick->save_as(folder + "/stick2.img", error));
    }
    CHECK(std::rename((folder + "/stick2.img").c_str(), (folder + "/stick.img").c_str()) == 0);

    // Without interruption. On the way, states are saved and the disks of that moment copied.
    auto m = machine(folder + "/main");
    const uint32_t every = kEnd / kStep / uint32_t(points) * kStep;
    std::vector<uint32_t> saved;
    for (uint32_t ms = 0; ms < kEnd; ms += kStep) {
        if (ms % every == every / 2 / kStep * kStep) {
            const std::string path = folder + "/" + std::to_string(ms);
            CHECK(m->save_state(path, "note " + std::to_string(ms), error));
            copy_disks(folder + "/main", path);
            saved.push_back(ms);
        }
        step(*m, ms);
    }
    CHECK(on_screen(*m, "del x.txt"));
    if (new_cards) CHECK(m->usb->stick()->sectors_written() > 50);
    CHECK(saved.size() >= size_t(points));
    const End want{m->fingerprint(), contents(*m)};
    m.reset();

    // From each state to the end, in a new process each time, several at once
    int status, running = 0;
    for (uint32_t from : saved) {
        if (running == 8) { wait(&status); running--; failures += status != 0; }
        std::fflush(stdout);
        if (fork() == 0) {
            const std::string path = folder + "/" + std::to_string(from);
            if (from == saved[saved.size() / 2]) refused(path);
            std::string note;
            CHECK(Machine::state_note(path, note, error) && note == "note " + std::to_string(from));
            auto c = machine(path);
            CHECK(c->load_state(path, error));
            for (uint32_t ms = from; ms < kEnd; ms += kStep) step(*c, ms);
            if (c->fingerprint() != want.state) { failures++; std::printf("FAIL: saved at %u ms, different state at the end\n", from); }
            if (contents(*c) != want.disks) { failures++; std::printf("FAIL: saved at %u ms, different disks at the end\n", from); }
            std::fflush(stdout);
            c.reset();
            _exit(failures ? 1 : 0);
        }
        running++;
    }
    while (running--) { wait(&status); failures += status != 0; }
    std::printf(failures ? "%d failed\n" : "continued from %d saved states, always with the same end\n", failures ? failures : int(saved.size()));
    return failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    image = argv[1];
    firmware = argv[2];
    new_cards = argc > 4;
    char name[] = "/tmp/test_state-XXXXXX";
    if (!mkdtemp(name)) return 2;
    folder = name;
    const int rc = run(argc > 3 ? std::atoi(argv[3]) : 40);
    if (system(("rm -r " + folder).c_str()) != 0) return 2;
    return rc;
}
