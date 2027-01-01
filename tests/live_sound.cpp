// Is the sound whole while the guest is busy? Starts an image in real time, as the app does, with a loudspeaker that only counts.
//   live_sound IMAGE_FOLDER FIRMWARE_FOLDER [SECONDS [TRACE.csv]]
// Run it on the phone (tools/phone_cli.sh): Windows plays its start sound while it still loads the desktop. Changes nothing in the image.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <sys/resource.h>

#include "machine/library.h"
#include "machine/runner.h"
#include "machine/sound_queue.h"
#include "util/png.h"

using namespace emu;
using Time = std::chrono::steady_clock;

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::string error;
    ImageInfo info;
    MachineConfig c;
    const std::string firmware = argv[2];
    const double seconds = argc > 3 ? std::atof(argv[3]) : 20;
    if (!load_image(argv[1], info, error) || !read_file(firmware + "/" + bios_file(info.profile), c.bios) ||
        !read_file(firmware + (info.video == VideoCard::Cirrus ? "/vgabios-cirrus.bin" : "/vgabios.bin"), c.vga_bios) ||
        !(c.hard_disk[0] = Disk::open(info.disk_path(), Disk::Changes::Temporary, "", error, std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp"))) return std::printf("%s\n", error.c_str()), 1;
    c.ram_mb = info.ram_mb;
    c.video = info.video;
    c.sound = info.sound;
    FILE* trace = argc > 4 ? std::fopen(argv[4], "w") : nullptr;
    if (trace) std::fprintf(trace, "real_ms,sound_ms,reserve_ms,gaps,missing_ms,mips\n");

    SoundQueue queue;
    uint64_t made = 0;
    Runner::Options o;
    const auto start = Time::now();
    const auto now_ms = [&] { return std::chrono::duration<double, std::milli>(Time::now() - start).count(); };
    std::atomic<bool> wanted = false;
    Runner* runner = nullptr;
    o.thread_start = [] { setpriority(PRIO_PROCESS, 0, -8); };
    o.sound = [&](const int16_t* samples, size_t frames) {
        if (queue.push(samples, frames)) wanted = true;
        made += frames;
        if (trace && runner) std::fprintf(trace, "%.1f,%.1f,%u,%u,%u,%u\n", now_ms(), double(made) / 48, queue.reserve_ms(), queue.gaps(), queue.missing_ms(), runner->status().mips);
    };
    Runner r(std::make_unique<Machine>(std::move(c)), std::move(o));
    runner = &r;
    // A loudspeaker that takes 256 samples at a time, as the phone's does
    std::vector<int16_t> out(512);
    double next = 0, heard = 0, first = 0, look = 0, busy_until = 0, ready = 0;  // ready: then nothing to do for 1.5 s
    bool on = false;
    while (now_ms() < seconds * 1000) {
        if (now_ms() > look) {
            look = now_ms() + 50;
            if (r.status().busy > 12) busy_until = look;
            if (!ready && first > 0 && look - busy_until > 1500) ready = busy_until;
        }
        if (!on) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (!wanted.exchange(false)) continue;
            on = true;
            queue.pulling(true);
            next = now_ms() + 20;  // opening takes a moment
            if (first == 0) first = next;
        }
        std::this_thread::sleep_until(start + std::chrono::duration_cast<Time::duration>(std::chrono::duration<double, std::milli>(next)));
        on = queue.pull(out.data(), 256);
        next += 256 / 48.0;
        for (int16_t v : out)
            if (std::abs(v) > 4) { heard += 256 / 48.0; break; }
    }
    std::printf("first sound after %.1f s, %.1f s of sound, %u gaps, %u ms missing, ready after %.1f s\n", first / 1000, heard / 1000, queue.gaps(), queue.missing_ms(), ready / 1000);
    if (trace) std::fclose(trace);
    return 0;
}
