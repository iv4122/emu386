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

int main() {
    char name[] = "/tmp/test_disk-XXXXXX";
    if (!mkdtemp(name)) return 2;
    folder = name;
    overlay();
    killed();
    library();
    if (system(("rm -r " + folder).c_str()) != 0) return 2;
    std::printf(failures ? "%d checks failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
