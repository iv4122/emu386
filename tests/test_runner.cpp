// The machine in real time on its own thread: does the guest's clock keep up, do keys, pictures, pause, media and save
// states work from another thread? test_runner IMAGE_FOLDER FIRMWARE_FOLDER
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

#include "machine/library.h"
#include "machine/runner.h"
#include "util/png.h"

using namespace emu;
using Clock_ = std::chrono::steady_clock;

namespace {
int failures = 0;
std::string error;
#define CHECK(x) do { if (!(x)) { failures++; std::printf("FAIL line %d: %s %s\n", __LINE__, #x, error.c_str()); } } while (0)

double seconds_since(Clock_::time_point t) { return std::chrono::duration<double>(Clock_::now() - t).count(); }

struct View {
    Runner& r;
    VgaPicture picture;
    uint64_t time = 0, number = 0;
    int pictures = 0;
    bool shows(const std::string& text) {
        pictures += r.picture(picture, time, number);
        for (const std::string& l : picture.cells().lines())
            if (l.find(text) != std::string::npos) return true;
        return false;
    }
    bool wait(const std::string& text, double seconds) {
        for (const auto start = Clock_::now(); seconds_since(start) < seconds;) {
            if (shows(text)) return true;
            usleep(16000);
        }
        return false;
    }
};
void press(Runner& r, uint16_t code, int ms = 30) {
    r.key(code, true);
    usleep(useconds_t(ms) * 1000);
    r.key(code, false);
    usleep(30000);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    char folder[] = "/tmp/test_runner-XXXXXX";
    if (!mkdtemp(folder)) return 2;
    const std::string dir = folder, firmware = argv[2];
    ImageInfo info;
    CHECK(load_image(argv[1], info, error));
    auto config = [&] {
        MachineConfig c;
        CHECK(read_file(firmware + "/bios.bin", c.bios) && read_file(firmware + "/vgabios.bin", c.vga_bios));
        c.ram_mb = info.ram_mb;
        c.hard_disk[0] = Disk::open(info.disk_path(), Disk::Changes::Keep, dir + "/changes", error);
        CHECK(c.hard_disk[0]);
        return c;
    };
    CHECK(create_empty_image(dir + "/a.img", 1474560, error));
    const std::string state = dir + "/state";
    {
        Runner r(std::make_unique<Machine>(config()), {});
        View v{r, {}};
        CHECK(v.wait("Load FreeDOS (normal)", 60));
        press(r, 0x1C);
        CHECK(v.wait("C:\\>", 90));
        sleep(1);

        // Keys faster than fingers: Ctrl, here Shift, goes up a little later than the program says, and nothing overtakes it
        const auto typing = Clock_::now();
        for (uint16_t code : {0x12, 0x2E, 0x23, 0x18, 0x39}) r.key(code, true), r.key(code, false);  // echo XYZ
        for (uint16_t code : {0x2D, 0x15, 0x2C}) r.key(0x2A, true), r.key(code, true), r.key(0x2A, false), r.key(code, false);
        r.key(0x1C, true), r.key(0x1C, false);
        CHECK(v.wait("echo XYZ", 5) && seconds_since(typing) > 0.04);
        // A pause doesn't leave any key waiting: it would be missing in a saved state. (The prompt shows that Enter has arrived too.)
        for (uint16_t code : {0x12, 0x2E, 0x23, 0x18, 0x39, 0x1E, 0x30, 0x2E}) r.key(code, true), r.key(code, false);  // echo abc
        r.key(0x2A, true), r.key(0x20, true), r.key(0x2A, false), r.key(0x20, false), r.key(0x12, true), r.key(0x12, false);  // De
        r.pause(true);
        std::string screen;
        for (const std::string& l : r.call([](Machine& m) { for (int n = 0; n < 250; n++) m.run_for(4 * kMillisecond); return m.vga.cells().lines(); })) screen += l + "\n";
        CHECK(screen.find("C:\\>echo abcDe") != std::string::npos);
        r.pause(false);
        press(r, 0x1C);

        // The guest's clock against ours, while the guest is idle
        const auto start = Clock_::now();
        const uint64_t from = r.call([](Machine& m) { return m.clock.now(); });
        sleep(1);
        const double guest = double(r.call([](Machine& m) { return m.clock.now(); }) - from) / 1e9, real = seconds_since(start);
        std::printf("%.2f s of guest time in %.2f s, %d pictures so far, %u million instructions/s\n", guest, real, v.pictures, r.status().mips);
        CHECK(guest > 0.9 * real && guest < 1.05 * real);
        CHECK(v.pictures > 10 && r.status().busy < 50 && !r.status().off);

        // A held key repeats
        press(r, 0x1E, 1200);
        CHECK(v.wait("aaaaa", 5));

        r.pause(true);
        usleep(100000);
        v.shows("");
        View second{r, {}};  // a second screen gets the newest picture too, not an older one
        CHECK(second.shows("aaaaa") && second.number == v.number && second.time == v.time);
        CHECK(second.picture.cells().lines() == v.picture.cells().lines());
        const uint64_t at = r.call([](Machine& m) { return m.clock.now(); });
        usleep(200000);
        CHECK(r.status().paused && r.call([](Machine& m) { return m.clock.now(); }) == at);
        r.set_floppy(0, Disk::open(dir + "/a.img", Disk::Changes::None, "", error));
        CHECK(r.call([](Machine& m) { return m.floppy.disk(0) != nullptr; }));
        r.set_floppy(0, nullptr);
        CHECK(r.call([&](Machine& m) { std::string e; return m.save_state(state, "", e); }));
    }
    {   // goes on from there in a new machine
        auto m = std::make_unique<Machine>(config());
        CHECK(m->load_state(state, error));
        Runner r(std::move(m), {});
        View v{r, {}};
        CHECK(v.wait("aaaaa", 5));
        press(r, 0x01);  // Esc gives up the line
        for (uint16_t k : {0x23, 0x1E, 0x26, 0x14, 0x1C}) press(r, k);  // halt
        const auto start = Clock_::now();
        while (!r.status().off && seconds_since(start) < 20) usleep(20000);
        CHECK(r.status().off);
    }
    if (system(("rm -r " + dir).c_str()) != 0) return 2;
    std::printf(failures ? "%d checks failed\n" : "runner: all passed\n", failures);
    return failures ? 1 : 0;
}
