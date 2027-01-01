// USB stick: a disk image behind the "Bulk-Only Transport", which every system since Windows 2000 understands by itself.
#pragma once
#include <memory>

#include "../disk/disk.h"
#include "device.h"

namespace emu {

class UsbStick : public UsbDevice {
public:
    explicit UsbStick(std::unique_ptr<Disk> disk);
    const char* name() const override { return "stick"; }
    Disk* disk() const { return disk_.get(); }
    uint64_t sectors_read() const { return sectors_read_; }
    uint64_t sectors_written() const { return sectors_written_; }
    void state(StateIo& s) override;

private:
    static constexpr int kPacket = 64, kSector = 512;
    static constexpr int kIn = 0x81, kOut = 2;
    enum class Phase : uint8_t { Command, ToPc, FromPc, Result, Broken };
    enum : uint8_t { kGood = 0, kFailed = 1, kConfused = 2 };  // results

    void reset() override;
    bool answer(const Request& r, std::vector<uint8_t>& data) override;
    int send(int endpoint, uint8_t* data, int size) override;
    int receive(int endpoint, const uint8_t* data, int size) override;
    void resumed(int endpoint) override;

    void command(const uint8_t* block);
    void fail(uint8_t sense, uint8_t code);
    bool load();                                   // the next part of what the PC reads
    uint32_t sectors() const { return uint32_t(disk_->size() / kSector); }

    std::unique_ptr<Disk> disk_;
    Phase phase_ = Phase::Command;
    uint32_t tag_ = 0;
    uint32_t left_ = 0;                            // bytes the PC still expects to get or send
    uint32_t unused_ = 0;                          // bytes it has sent for nothing
    uint32_t sector_ = 0, count_ = 0;              // still to be read or written
    std::vector<uint8_t> buffer_;
    uint32_t at_ = 0;
    uint8_t result_ = 0, sense_ = 0, code_ = 0;    // why the last command failed
    bool to_pc_ = false, last_full_ = false;
    uint64_t sectors_read_ = 0, sectors_written_ = 0;
};

}  // namespace emu
