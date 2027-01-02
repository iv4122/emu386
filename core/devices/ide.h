// PIIX3 IDE controller: two channels with hard disks and CD drives, through ports or bus-master DMA.
#pragma once
#include <vector>

#include "../disk/disk.h"
#include "../machine/clock.h"
#include "pci.h"

namespace emu {

class Ide : public IoDevice, public PciDevice {
public:
    explicit Ide(Machine& m);
    void reset();
    void state(StateIo& s);
    void set_cd(std::unique_ptr<Disk> disc);  // null: no disc. Can be changed while running
    Disk* cd() const { return disc_.get(); }
    uint64_t sectors_read() const { return read_; }
    uint64_t sectors_written() const { return written_; }

    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    bool wide(uint16_t port) const override;
    uint32_t io_read_block(uint16_t port, uint8_t* to, uint32_t count, int size) override;
    uint32_t io_write_block(uint16_t port, const uint8_t* from, uint32_t count, int size) override;
    void changed(int at) override;

private:
    enum class Kind : uint8_t { None, Disk, Cd };
    // What the data in the channel's buffer is for
    enum class Phase : uint8_t { Idle, Reading, Writing, Packet, PacketData, DmaRead, DmaWrite, DmaPacket };
    struct Drive {
        Kind kind = Kind::None;
        Disk* disk = nullptr;
        uint8_t feature = 0, count = 0, lba[3] = {}, select = 0, status = 0, error = 0;
        uint8_t multiple = 0, dma_mode = 0x22;    // selected mode: 2x = multiword DMA x, 4x = Ultra DMA x
        uint32_t cylinders = 0, heads = 16, sectors = 63;
        uint8_t sense = 0, sense_code = 0;        // CD: why the last command failed
        bool changed = false;
    };
    struct Channel {
        Drive drive[2];
        uint8_t control = 0;
        bool interrupt = false;
        Phase phase = Phase::Idle;
        uint64_t sector = 0;                      // next one to move
        uint32_t left = 0;                        // sectors still to move
        uint32_t block = 1;                       // sectors per interrupt
        std::vector<uint8_t> buffer;
        size_t at = 0, end = 0, total = 0;        // the guest may access [at, end) of `total` bytes
        uint32_t packet_limit = 0;                // CD: bytes per interrupt
        uint8_t bm_command = 0, bm_status = 0;
        uint32_t bm_table = 0;
        Timer timer;
        Drive& selected() { return drive[control_select]; }
        uint8_t control_select = 0;
    };
    // Commands for a drive that isn't there. Nobody answers them, and Windows 2000 then waits 3 seconds at every start, for each of the
    // two cables. In the newer PC they are refused at once. The older one stays as it was.
    bool refuses() const;
    void command(int n, uint8_t v);
    void event(int n);                            // the delay of the current phase is over
    void signature(Drive& d);
    void raise(int n, bool on = true);
    void finish(int n, uint8_t error = 0);
    void start(int n, Phase phase, uint64_t delay);
    bool address(const Drive& d, uint64_t& sector) const;
    void set_address(Drive& d, uint64_t sector);
    void next_read_block(int n);
    void data_done(int n);
    void identify_disk(int n);
    void identify_cd(int n);
    void packet(int n);
    void packet_reply(int n, size_t limit);
    void packet_chunk(int n);
    void packet_fail(int n, uint8_t sense, uint8_t code);
    void packet_finish(int n);
    void start_dma(int n);
    bool dma(int n, bool to_memory);
    uint32_t data_read(int n, int size);
    void data_write(int n, uint32_t value, int size);
    uint8_t* data_block(uint16_t port, bool write, uint32_t& count, int size);
    void map();
    Machine& m_;
    Channel ch_[2];
    std::unique_ptr<Disk> disc_;
    uint16_t bm_base_ = 0;
    uint64_t read_ = 0, written_ = 0;
};

}  // namespace emu
