// 82077AA floppy controller with two drives. Data moves through DMA channel 2.
#pragma once
#include <memory>
#include <vector>

#include "../disk/disk.h"
#include "../machine/clock.h"
#include "device.h"

namespace emu {

class Floppy : public IoDevice {
public:
    explicit Floppy(Machine& m);
    void reset();
    void state(StateIo& s);
    void set_disk(int drive, std::unique_ptr<Disk> disk);  // null: empty drive. Can be changed while running
    Disk* disk(int drive) const { return drive_[drive].disk.get(); }
    static int drive_type(const Disk* disk, int drive);    // as stored in CMOS: 2 = 1.2 MB, 4 = 1.44 MB, 5 = 2.88 MB, 0 = no drive
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;

private:
    struct Format { uint32_t cylinders = 0, heads = 0, sectors = 0; int rate = -1; };
    struct Drive { std::unique_ptr<Disk> disk; Format format; int type = 0; uint8_t cylinder = 0; bool changed = false; } drive_[2];
    static Format format_of(const Disk* disk);
    void soft_reset();
    void execute();
    void complete();
    void result(std::initializer_list<uint8_t> bytes, bool interrupt);
    void transfer_result(uint8_t st0, uint8_t st1, uint8_t st2, uint8_t c, uint8_t h, uint8_t r, uint8_t n);
    void transfer(int kind);
    Machine& m_;
    Timer timer_;
    uint8_t output_ = 0, rate_ = 2;
    std::vector<uint8_t> command_, result_;
    size_t result_at_ = 0;
    bool busy_ = false, irq_ = false;
    int sense_left_ = 0;          // after a reset: drives that still report
    int seek_drive_ = -1;         // finished seek not yet reported
    uint8_t seek_status_ = 0;
    uint8_t config_[3] = {0, 0x57, 0}, specify_[2] = {}, perpendicular_ = 0, eot_ = 0;
};

}  // namespace emu
