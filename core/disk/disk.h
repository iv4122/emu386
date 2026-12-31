// A disk image that is never written to. Changes go to a second file (or to a temporary one), so the original
// can always be restored by deleting the changes.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace emu {

class Disk {
public:
    enum class Changes { Keep, Temporary, None };  // None: read-only medium such as a CD

    // Keep: reads and writes the file `changes`, which may not exist yet.
    // Temporary: starts from the same state (`changes` may be empty), but new writes go to an unnamed file in `folder`.
    static std::unique_ptr<Disk> open(const std::string& base, Changes mode, const std::string& changes, std::string& error, const std::string& folder = "/tmp");
    ~Disk();
    Disk(const Disk&) = delete;

    uint64_t size() const { return size_; }
    bool writable() const { return changes_ >= 0; }
    bool read(uint64_t offset, void* data, size_t size);
    bool write(uint64_t offset, const void* data, size_t size);
    // Everything written so far survives a power cut. Can be called from another thread while the guest writes.
    // What was not flushed may be lost in a power cut, like the cache of a real disk, but it never turns into garbage.
    bool flush();
    bool dirty() const { return dirty_; }        // something was written since the last flush
    // For save states, which only fit the exact contents they were made with. stamp() flushes and gives the contents
    // a new number. id() returns it until the next write, then 0. Discs that cannot change always have a number.
    uint64_t stamp();
    uint64_t id() const { return id_; }
    uint64_t changed_bytes() const { return uint64_t(used_) * kCluster; }
    bool save_as(const std::string& path, std::string& error);  // original plus changes as a new image

    static constexpr uint32_t kCluster = 65536;

private:
    Disk() = default;
    static constexpr uint32_t kSaved = 1u << 31;  // table entry: the cluster is in the saved file, not in the temporary one
    uint64_t where(uint32_t entry) const { return data_ + uint64_t((entry & ~kSaved) - 1) * kCluster; }
    uint64_t fingerprint();
    bool drop_stamp();
    bool load_changes(int fd, const std::string& path, std::string& error);
    bool open_changes(const std::string& path, std::string& error);
    bool open_temporary(const std::string& saved, const std::string& folder, std::string& error);

    int base_ = -1, changes_ = -1, saved_ = -1;
    uint64_t size_ = 0;
    uint64_t data_ = 0;             // where the clusters start in the changes file
    std::vector<uint32_t> table_;   // for each cluster: 0 = unchanged, else 1 + its place in the changes file
    std::atomic<uint32_t> used_ = 0;
    std::atomic<bool> dirty_ = false;
    std::mutex flushing_;
    uint32_t flushed_ = 0;          // clusters up to this number are known to be on the storage
    uint64_t id_ = 0;
    bool keep_ = false;
};

// Creates an empty (sparse) image. Fails if the file exists.
bool create_empty_image(const std::string& path, uint64_t size, std::string& error);

}  // namespace emu
