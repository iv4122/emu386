// Tests of the disk images: the original never changes, and nothing written is lost when the program is killed.
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "disk/disk.h"
#include "machine/library.h"
#include "machine/machine.h"
#include "util/png.h"

using namespace emu;

namespace {

int failures = 0;
#define CHECK(x) do { if (!(x)) { failures++; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
using Bytes = std::vector<uint8_t>;
using Mode = Disk::Changes;

std::string folder, error;
Bytes contents(const std::string& path) { Bytes b; CHECK(read_file(path, b)); return b; }
Bytes contents(Disk& d) { Bytes b(size_t(d.size())); CHECK(d.read(0, b.data(), b.size())); return b; }

void random_writes(Disk& d, Bytes& model, std::mt19937& rng, int count) {
    for (int k = 0; k < count; k++) {
        const size_t size = 512 * (1 + rng() % (k % 8 ? 16 : 300)), at = rng() % (model.size() - size) / 512 * 512;
        Bytes data(size);
        for (auto& b : data) b = uint8_t(rng());
        CHECK(d.write(at, data.data(), size));
        std::copy(data.begin(), data.end(), model.begin() + long(at));
    }
}

void overlay() {
    const std::string base = folder + "/base.img", changes = folder + "/changes";
    std::mt19937 rng{1};
    Bytes original(3 * 1024 * 1024 + 512 * 5);  // not a whole number of clusters
    for (auto& b : original) b = uint8_t(rng());
    CHECK(write_file(base, original.data(), original.size()));
    Bytes model = original;
    {
        auto d = Disk::open(base, Mode::Keep, changes, error);
        CHECK(d && d->writable() && d->size() == original.size());
        random_writes(*d, model, rng, 60);
        CHECK(contents(*d) == model);
        CHECK(!d->write(d->size() - 512, model.data(), 1024) && !d->read(d->size(), model.data(), 512));
        CHECK(!Disk::open(base, Mode::Keep, changes, error) && error.find("in use") != std::string::npos);
        CHECK(!Disk::open(base, Mode::Temporary, changes, error));
    }
    CHECK(contents(base) == original);
    {   // still there after closing
        auto d = Disk::open(base, Mode::Keep, changes, error);
        CHECK(d && contents(*d) == model);
    }
    {   // a temporary session starts from the saved state and leaves no trace
        const Bytes saved = contents(changes);
        Bytes copy = model;
        {
            auto d = Disk::open(base, Mode::Temporary, changes, error, folder);
            CHECK(d && contents(*d) == copy);
            random_writes(*d, copy, rng, 60);
            CHECK(contents(*d) == copy);
        }
        CHECK(contents(changes) == saved);
    }
    {   // as a new image
        const std::string flat = folder + "/flat.img";
        auto d = Disk::open(base, Mode::Keep, changes, error);
        CHECK(d && d->save_as(flat, error) && contents(flat) == model);
        CHECK(!d->save_as(flat, error));  // never overwrites
    }
    CHECK(contents(base) == original);
    {   // read-only
        auto d = Disk::open(base, Mode::None, "", error);
        CHECK(d && !d->writable() && !d->write(0, model.data(), 512) && contents(*d) == original);
    }
    // Changes of another image are refused, and so is a file that is something else.
    const std::string other = folder + "/other.img";
    Bytes different = original;
    different[600]++;
    CHECK(write_file(other, different.data(), different.size()));
    CHECK(!Disk::open(other, Mode::Keep, changes, error) && error.find("different disk image") != std::string::npos);
    CHECK(!Disk::open(base, Mode::Keep, other, error));
    CHECK(contents(other) == different);
}

// A child writes numbered sectors and reports each finished write. It is killed at a random moment. Everything it
// reported must be on the disk, and the rest of the disk must be unchanged.
void killed() {
    const std::string base = folder + "/kill.img";
    constexpr uint32_t kSectors = 64 * 1024 * 1024 / 512;
    CHECK(create_empty_image(base, uint64_t(kSectors) * 512, error));
    int reported = 0;
    for (uint32_t round = 0; round < 25; round++) {
        const std::string changes = folder + "/kill-changes";
        int fd[2];
        CHECK(pipe(fd) == 0);
        const pid_t child = fork();
        if (child == 0) {
            auto d = Disk::open(base, Mode::Keep, changes, error);
            std::mt19937 rng{round};
            uint32_t sector[128];
            for (uint32_t n = 0; d; n++) {
                std::fill(sector, sector + 128, n + 1);
                const uint32_t at = rng() % kSectors;
                if (!d->write(uint64_t(at) * 512, sector, 512) || write(fd[1], &n, 4) != 4) break;
            }
            _exit(1);
        }
        close(fd[1]);
        uint32_t n, last = 0, count = 0;
        const uint32_t stop = 1 + round * 37;
        while (read(fd[0], &n, 4) == 4) {
            last = n;
            if (++count == stop) kill(child, SIGKILL);  // it goes on writing until the signal arrives
        }
        close(fd[0]);
        int status;
        waitpid(child, &status, 0);
        CHECK(WIFSIGNALED(status) && count >= stop);
        reported += int(count);

        auto d = Disk::open(base, Mode::Keep, changes, error);
        if (!d) { failures++; std::printf("FAIL after kill: %s\n", error.c_str()); return; }
        std::vector<uint32_t> want(kSectors);
        std::mt19937 rng{round};
        for (uint32_t k = 0; k <= last; k++) want[rng() % kSectors] = k + 1;
        const uint32_t unfinished = rng() % kSectors;  // this one may or may not have arrived
        const Bytes got = contents(*d);
        for (uint32_t s = 0; s < kSectors; s++) {
            uint32_t v[2];
            std::memcpy(&v[0], &got[size_t(s) * 512], 4);
            std::memcpy(&v[1], &got[size_t(s) * 512 + 508], 4);
            if ((v[0] != want[s] || v[1] != want[s]) && s != unfinished) { failures++; std::printf("FAIL round %u: sector %u is %u, want %u\n", round, s, v[0], want[s]); break; }
        }
        d.reset();
        unlink(changes.c_str());
    }
    std::printf("killed 25 times, %d finished writes checked\n", reported);
}

// Save states only fit the contents they were made with.
void stamps() {
    const std::string base = folder + "/stamp.img", changes = folder + "/stamp-changes";
    CHECK(create_empty_image(base, 1024 * 1024, error));
    const Bytes data(512, 7);
    uint64_t first, second;
    {
        auto d = Disk::open(base, Mode::Keep, changes, error);
        CHECK(d && d->id() == 0);
        first = d->stamp();
        CHECK(first && d->stamp() == first && d->id() == first);
    }
    {
        auto d = Disk::open(base, Mode::Keep, changes, error);
        CHECK(d && d->id() == first);
        CHECK(d->write(0, data.data(), 512) && d->id() == 0);
        second = d->stamp();
        CHECK(second && second != first);
        CHECK(d->write(512, data.data(), 512));
    }
    {
        auto d = Disk::open(base, Mode::Keep, changes, error);
        CHECK(d && d->id() == 0 && (second = d->stamp()));
    }
    {
        auto d = Disk::open(base, Mode::Temporary, changes, error, folder);
        CHECK(d && d->id() == second && d->stamp() == second);
        CHECK(d->write(0, data.data(), 512) && d->id() == 0 && d->stamp() == 0);
    }
    const auto a = Disk::open(base, Mode::None, "", error), b = Disk::open(base, Mode::None, "", error);
    CHECK(a && b && a->id() && a->id() == b->id() && a->stamp() == a->id());
}

// The phone loses power: what was flushed is there, what was not falls back to the original instead of becoming garbage.
void power_cut() {
    const std::string base = folder + "/power.img", changes = folder + "/power-changes", copy = folder + "/power-copy";
    CHECK(create_empty_image(base, 4 * 1024 * 1024, error));
    const Bytes data(512, 7), zeros(512);
    auto sector = [&](Disk& d, uint64_t cluster) { Bytes b(512); CHECK(d.read(cluster * Disk::kCluster, b.data(), 512)); return b; };
    auto d = Disk::open(base, Mode::Keep, changes, error);
    CHECK(d && d->write(0, data.data(), 512) && d->dirty() && d->flush() && !d->dirty());
    CHECK(d->write(Disk::kCluster, data.data(), 512) && d->dirty());
    Bytes file = contents(changes);
    CHECK(write_file(copy, file.data(), file.size()));
    {   // only the program was killed
        auto k = Disk::open(base, Mode::Keep, copy, error);
        CHECK(k && sector(*k, 0) == data && sector(*k, 1) == data && k->dirty());
    }
    file[32]++;  // Header::boot: from before a restart
    CHECK(write_file(copy, file.data(), file.size()));
    {
        auto t = Disk::open(base, Mode::Temporary, copy, error, folder);
        CHECK(t && sector(*t, 0) == data && sector(*t, 1) == zeros);
    }
    for (int k = 0; k < 2; k++) {
        auto r = Disk::open(base, Mode::Keep, copy, error);
        CHECK(r && sector(*r, 0) == data && sector(*r, 1) == zeros);
        CHECK(sector(*r, 2) == (k ? data : zeros));
        CHECK(r->write(2 * Disk::kCluster, data.data(), 512) && sector(*r, 1) == zeros);
    }
    CHECK(d->write(Disk::kCluster + 512, data.data(), 512) && sector(*d, 1) == data);
}

void library() {
    for (const char* name : {"b", "a"}) {
        ImageInfo i;
        i.folder = folder + "/" + name;
        i.name = std::string("System \"") + name + "\" \xC3\xA9";
        i.system = "freedos";
        i.ram_mb = 32;
        CHECK(system(("mkdir " + i.folder).c_str()) == 0 && create_empty_image(i.disk_path(), 1 << 20, error) && save_image(i, error));
    }
    auto all = list_images(folder);
    CHECK(all.size() == 2 && all[0].name == "System \"a\" \xC3\xA9" && all[0].ram_mb == 32 && all[0].boot == "cda" && all[1].folder == folder + "/b");
    if (all.empty()) return;
    const uint8_t sector[512] = {1, 2, 3};
    uint8_t back[512];
    {
        auto d = Disk::open(all[0].disk_path(), Mode::Keep, all[0].changes_path(), error);
        CHECK(d && d->write(0, sector, 512));
        CHECK(!reset_image(all[0], error));  // in use
    }
    CHECK(reset_image(all[0], error) && reset_image(all[0], error));
    auto d = Disk::open(all[0].disk_path(), Mode::Keep, all[0].changes_path(), error);
    CHECK(d && d->read(0, back, 512) && back[0] == 0);
    const std::string bad = "{\"disk\": \"../secret\"}";
    CHECK(write_file(all[1].folder + "/machine.json", bad.data(), bad.size()) && list_images(folder).size() == 1);
}

}  // namespace

// What a driver sees that looks for a second drive next to the first one
void missing_drive() {
    for (Profile profile : {Profile::Win98, Profile::Nt}) {
        const std::string path = folder + (profile == Profile::Nt ? "/nt.img" : "/98.img");
        CHECK(create_empty_image(path, 1 << 20, error));
        MachineConfig c;
        c.ram_mb = 4;
        c.profile = profile;
        c.bios.assign(0x10000, 0xF4);
        c.vga_bios.assign(0x8000, 0);
        CHECK((c.hard_disk[0] = Disk::open(path, Mode::Temporary, "", error, folder)) != nullptr);
        Machine m(std::move(c));
        auto in = [&](uint16_t port) { return m.io_read(port, 1) & 0xFF; };
        auto irq = [&] { m.io_write(0xA0, 0x0A, 1); return bool(m.io_read(0xA0, 1) & 0x40); };
        for (auto [at, v] : {std::pair<uint32_t, uint32_t>{0x04, 1}, {0x40, 0x80008000}}) {  // as the BIOS does: switch the controller on
            m.io_write(0xCF8, 0x80000900 | at, 4);
            m.io_write(0xCFC, v, 4);
        }
        m.io_write(0x3F6, 4, 1);  // reset
        m.io_write(0x3F6, 0, 1);
        CHECK(in(0x1F7) == 0x50);
        const bool refused = profile == Profile::Nt;
        m.io_write(0x1F6, 0xB0, 1);
        m.io_write(0x1F4, 0x55, 1);
        CHECK(in(0x1F7) == 0 && in(0x3F6) == 0 && in(0x1F4) == 0 && !irq());
        m.io_write(0x1F7, 0xA1, 1);
        CHECK(irq() == refused && in(0x3F6) == (refused ? 0x51u : 0u) && in(0x1F1) == (refused ? 4u : 0u));
        CHECK(in(0x1F7) == (refused ? 0x51u : 0u));
        m.io_write(0x1F6, 0xB0, 1);
        CHECK(in(0x1F7) == 0);
        m.io_write(0x1F6, 0xA0, 1);
        CHECK(in(0x1F7) == 0x50);
    }
}

int main() {
    char name[] = "/tmp/test_disk-XXXXXX";
    if (!mkdtemp(name)) return 2;
    folder = name;
    overlay();
    killed();
    stamps();
    power_cut();
    library();
    missing_drive();
    if (system(("rm -r " + folder).c_str()) != 0) return 2;
    std::printf(failures ? "%d checks failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
