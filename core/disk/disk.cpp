#include "disk.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <random>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace emu {
namespace {

// Layout of the changes file: Header, table of 32-bit entries from kTable on, then the changed clusters.
struct Header {
    char magic[8];
    uint32_t version, cluster;
    uint64_t base_size, base_fingerprint;
    uint64_t boot;     // the phone or PC has not restarted since the last use if this is still the same
    uint64_t stamp;    // number of these contents, 0 after a write
    uint32_t flushed;  // clusters up to this number were on the storage for sure
};
constexpr char kMagic[8] = {'E', 'M', 'U', 'C', 'H', 'N', 'G', '1'};
constexpr uint32_t kVersion = 2;
constexpr uint64_t kTable = 4096;

bool read_all(int fd, uint64_t at, void* data, size_t size) {
    auto p = static_cast<uint8_t*>(data);
    while (size) {
        const ssize_t n = pread(fd, p, size, off_t(at));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return false;
        if (n == 0) { std::memset(p, 0, size); return true; }  // past the end reads as zeros
        p += n;
        at += uint64_t(n);
        size -= size_t(n);
    }
    return true;
}
bool write_all(int fd, uint64_t at, const void* data, size_t size) {
    auto p = static_cast<const uint8_t*>(data);
    while (size) {
        const ssize_t n = pwrite(fd, p, size, off_t(at));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        at += uint64_t(n);
        size -= size_t(n);
    }
    return true;
}
std::string problem(const std::string& path) { return path + ": " + std::strerror(errno); }

uint64_t hash(const void* data, size_t size, uint64_t h = 0xCBF29CE484222325) {
    for (size_t n = 0; n < size; n++) h = (h ^ static_cast<const uint8_t*>(data)[n]) * 0x100000001B3;
    return h;
}
// Different after every restart of the phone or PC. 0 if unknown.
uint64_t boot_number() {
    static const uint64_t number = [] {
        char id[64] = {};
        const int fd = ::open("/proc/sys/kernel/random/boot_id", O_RDONLY | O_CLOEXEC);
        const ssize_t n = fd >= 0 ? ::read(fd, id, sizeof id) : 0;
        if (fd >= 0) close(fd);
        return n > 0 ? hash(id, size_t(n)) | 1 : 0;
    }();
    return number;
}

}  // namespace

std::unique_ptr<Disk> Disk::open(const std::string& base, Changes mode, const std::string& changes, std::string& error, const std::string& folder) {
    std::unique_ptr<Disk> d(new Disk);
    d->base_ = ::open(base.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat st{};
    if (d->base_ < 0 || fstat(d->base_, &st) != 0) { error = problem(base); return nullptr; }
    if (!S_ISREG(st.st_mode) || st.st_size < 512) { error = base + ": not a disk image"; return nullptr; }
    d->size_ = uint64_t(st.st_size) & ~511ull;
    if (mode == Changes::None) {
        d->id_ = d->fingerprint() | 1;
        return d;
    }
    const size_t clusters = size_t((d->size_ + kCluster - 1) / kCluster);
    d->table_.assign(clusters, 0);
    d->data_ = (kTable + clusters * 4 + kCluster - 1) / kCluster * kCluster;
    if (!(mode == Changes::Keep ? d->open_changes(changes, error) : d->open_temporary(changes, folder, error))) return nullptr;
    return d;
}

Disk::~Disk() {
    if (keep_ && dirty_) flush();
    if (changes_ >= 0) close(changes_);
    if (saved_ >= 0) close(saved_);
    if (base_ >= 0) close(base_);
}

// Notices when a changes file is used with the wrong image. It samples the image, so it does not notice every edit.
uint64_t Disk::fingerprint() {
    uint64_t h = 0xCBF29CE484222325;
    uint8_t sector[512];
    for (uint64_t n = 0; n < 512; n++) {
        const uint64_t at = n < 128 ? n * 512 : size_ / 512 * n / 512 * 512;
        if (at + 512 > size_ || !read_all(base_, at, sector, sizeof sector)) continue;
        h = hash(sector, sizeof sector, h);
    }
    return h;
}

bool Disk::load_changes(int fd, const std::string& path, std::string& error) {
    Header h{};
    struct stat st{};
    if (fstat(fd, &st) != 0) { error = problem(path); return false; }
    if (!read_all(fd, 0, &h, sizeof h) || std::memcmp(h.magic, kMagic, sizeof kMagic) != 0 || h.version != kVersion || h.cluster != kCluster) {
        error = path + ": not a changes file of this emulator";
        return false;
    }
    if (h.base_size != size_ || h.base_fingerprint != fingerprint()) { error = path + ": belongs to a different disk image"; return false; }
    if (!read_all(fd, kTable, table_.data(), table_.size() * 4)) { error = problem(path); return false; }
    // After a restart nobody knows whether clusters that were not flushed really reached the storage. They are dropped,
    // so that the original contents count again.
    const bool restarted = h.boot != boot_number() || !h.boot;
    uint32_t used = 0;
    for (uint32_t& e : table_) {
        if (restarted && e > h.flushed) e = 0;
        if (e && (e & kSaved || where(e) + kCluster > uint64_t(st.st_size))) { error = path + ": damaged"; return false; }
        used = std::max(used, e);
    }
    used_ = used;
    flushed_ = std::min(used, h.flushed);
    id_ = h.stamp;
    return true;
}

bool Disk::open_changes(const std::string& path, std::string& error) {
    changes_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (changes_ < 0) { error = problem(path); return false; }
    if (flock(changes_, LOCK_EX | LOCK_NB) != 0) { error = path + ": this image is already in use"; return false; }
    struct stat st{};
    if (fstat(changes_, &st) != 0) { error = problem(path); return false; }
    keep_ = true;
    if (st.st_size != 0) {
        if (!load_changes(changes_, path, error)) { keep_ = false; return false; }
        dirty_ = used_ != flushed_;  // after a kill
        uint64_t last = 0;
        const uint64_t boot = boot_number();
        if (read_all(changes_, offsetof(Header, boot), &last, sizeof last) && last == boot && boot) return true;
        // Without the dropped clusters. The table first: if this is interrupted, the next start does it again.
        if (write_all(changes_, kTable, table_.data(), table_.size() * 4) && fdatasync(changes_) == 0 &&
            write_all(changes_, offsetof(Header, boot), &boot, sizeof boot)) return true;
        error = problem(path);
        return false;
    }
    Header h{};
    std::memcpy(h.magic, kMagic, sizeof kMagic);
    h.version = kVersion;
    h.boot = boot_number();
    h.cluster = kCluster;
    h.base_size = size_;
    h.base_fingerprint = fingerprint();
    // The size first: a file that has a header is complete.
    if (ftruncate(changes_, off_t(data_)) == 0 && write_all(changes_, 0, &h, sizeof h)) return true;
    error = problem(path);
    return false;
}

bool Disk::open_temporary(const std::string& saved, const std::string& folder, std::string& error) {
    if (!saved.empty()) {
        saved_ = ::open(saved.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat st{};
        if (saved_ < 0 ? errno != ENOENT : fstat(saved_, &st) != 0) { error = problem(saved); return false; }
        if (saved_ >= 0 && flock(saved_, LOCK_SH | LOCK_NB) != 0) { error = saved + ": this image is already in use"; return false; }
        if (saved_ >= 0 && st.st_size != 0 && !load_changes(saved_, saved, error)) return false;
        for (uint32_t& e : table_)
            if (e) e |= kSaved;
        // Without changes of its own it has the contents, and so the number, of the saved ones.
        if (!used_ && !id_) id_ = fingerprint() | 1;
        used_ = 0;
    } else id_ = fingerprint() | 1;
    std::string name = folder + "/changes-XXXXXX";
    changes_ = mkstemp(name.data());
    if (changes_ < 0) { error = problem(name); return false; }
    unlink(name.c_str());  // disappears when it is closed
    return true;
}

bool Disk::read(uint64_t offset, void* data, size_t size) {
    if (offset > size_ || size > size_ - offset) return false;
    auto p = static_cast<uint8_t*>(data);
    while (size) {
        const uint32_t in = uint32_t(offset % kCluster);
        const size_t n = std::min(size, size_t(kCluster - in));
        const uint32_t e = table_.empty() ? 0 : table_[size_t(offset / kCluster)];
        if (!(e ? read_all(e & kSaved ? saved_ : changes_, where(e) + in, p, n) : read_all(base_, offset, p, n))) return false;
        p += n;
        offset += n;
        size -= n;
    }
    return true;
}

bool Disk::write(uint64_t offset, const void* data, size_t size) {
    if (changes_ < 0 || offset > size_ || size > size_ - offset) return false;
    if (id_ && !drop_stamp()) return false;
    dirty_ = true;
    auto p = static_cast<const uint8_t*>(data);
    while (size) {
        const uint32_t in = uint32_t(offset % kCluster);
        const size_t n = std::min(size, size_t(kCluster - in)), cluster = size_t(offset / kCluster);
        if (uint32_t e = table_[cluster]; e && !(e & kSaved)) {
            if (!write_all(changes_, where(e) + in, p, n)) return false;
        } else {
            // First change here: copy the whole cluster, then enter it in the table. If the program is killed in
            // between, the old contents still count.
            std::vector<uint8_t> copy(kCluster);
            if (!(e ? read_all(saved_, where(e), copy.data(), kCluster) : read_all(base_, offset - in, copy.data(), kCluster))) return false;
            std::memcpy(copy.data() + in, p, n);
            e = used_ + 1;
            if (!write_all(changes_, where(e), copy.data(), kCluster) || !write_all(changes_, kTable + cluster * 4, &e, 4)) return false;
            used_ = table_[cluster] = e;
        }
        p += n;
        offset += n;
        size -= n;
    }
    return true;
}

bool Disk::flush() {
    if (!keep_) return true;
    std::lock_guard lock(flushing_);
    dirty_ = false;
    const uint32_t used = used_;
    if (fdatasync(changes_) == 0) {
        if (used == flushed_) return true;
        // Now the storage has these clusters, and only now the header may say so.
        if (write_all(changes_, offsetof(Header, flushed), &used, sizeof used) && fdatasync(changes_) == 0) {
            flushed_ = used;
            return true;
        }
    }
    dirty_ = true;
    return false;
}

uint64_t Disk::stamp() {
    if (id_ || !keep_) return id_;
    if (!flush()) return 0;
    std::random_device random;
    const uint64_t id = (uint64_t(random()) << 32 | random()) | 1;
    if (!write_all(changes_, offsetof(Header, stamp), &id, sizeof id) || fdatasync(changes_) != 0) return 0;
    return id_ = id;
}

// Before the first write after stamp(). It has to reach the storage before the write does, or a save state could later
// be used with contents that don't fit.
bool Disk::drop_stamp() {
    const uint64_t none = 0;
    if (keep_ && !(write_all(changes_, offsetof(Header, stamp), &none, sizeof none) && fdatasync(changes_) == 0)) return false;
    id_ = 0;
    return true;
}

bool Disk::save_as(const std::string& path, std::string& error) {
    if (!create_empty_image(path, size_, error)) return false;
    const int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
    std::vector<uint8_t> buf(kCluster);
    bool ok = fd >= 0;
    uint64_t data = 0;  // up to here the original has nothing but a hole
    for (uint64_t at = 0; ok && at < size_; at += kCluster) {
        const size_t n = size_t(std::min<uint64_t>(kCluster, size_ - at));
        if (table_.empty() || !table_[size_t(at / kCluster)]) {
            if (at >= data) {
                const off_t next = lseek(base_, off_t(at), SEEK_DATA);
                data = next >= 0 ? uint64_t(next) : errno == ENXIO ? size_ : at;  // ENXIO: only a hole until the end
            }
            if (at + n <= data) continue;
        }
        ok = read(at, buf.data(), n);
        const bool empty = !buf[0] && !std::memcmp(buf.data(), buf.data() + 1, n - 1);
        if (ok && !empty) ok = write_all(fd, at, buf.data(), n);
    }
    ok = ok && fsync(fd) == 0;
    if (!ok) error = problem(path);
    if (fd >= 0) close(fd);
    if (!ok) unlink(path.c_str());
    return ok;
}

bool create_empty_image(const std::string& path, uint64_t size, std::string& error) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    const bool ok = fd >= 0 && ftruncate(fd, off_t(size)) == 0;
    if (!ok) error = problem(path);
    if (fd >= 0) close(fd);
    return ok;
}

}  // namespace emu
