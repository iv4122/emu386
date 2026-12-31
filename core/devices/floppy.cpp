#include "../machine/machine.h"

#include <cstring>

namespace emu {
namespace {
constexpr uint64_t kStep = 1 * kMillisecond, kSectorTime = 500 * kMicrosecond;  // faster than a real drive
enum { VERIFY, WRITE, READ };
int command_length(uint8_t c) {
    switch (c & 0x1F) {
        case 0x02: case 0x05: case 0x06: case 0x09: case 0x0C: case 0x11: case 0x16: case 0x19: case 0x1D: return 9;
        case 0x03: case 0x0F: return 3;
        case 0x04: case 0x07: case 0x0A: case 0x12: return 2;
        case 0x0D: return 6;
        case 0x13: return 4;
        default: return 1;
    }
}
}

Floppy::Floppy(Machine& m) : m_(m) {
    m.map_io(this, 0x3F0, 6);
    m.map_io(this, 0x3F7, 1);
    timer_.fire = [this] { complete(); };
    m.clock.add(timer_);
    for (int n = 0; n < 2; n++) {
        drive_[n].type = drive_type(m.config.floppy[n].get(), n);
        set_disk(n, std::move(m.config.floppy[n]));
    }
}

Floppy::Format Floppy::format_of(const Disk* disk) {
    if (!disk) return {};
    switch (disk->size() / 1024) {
        case 160: return {40, 1, 8, 2};
        case 180: return {40, 1, 9, 2};
        case 320: return {40, 2, 8, 2};
        case 360: return {40, 2, 9, 2};
        case 720: return {80, 2, 9, 2};
        case 1200: return {80, 2, 15, 0};
        case 1440: return {80, 2, 18, 0};
        case 1680: return {80, 2, 21, 0};
        case 1722: return {82, 2, 21, 0};
        case 2880: return {80, 2, 36, 3};
        default: return {80, 2, uint32_t(disk->size() / 512 / 160), 0};
    }
}

int Floppy::drive_type(const Disk* disk, int drive) {
    if (!disk) return drive == 0 ? 4 : 0;
    const uint64_t kb = disk->size() / 1024;
    return kb == 2880 ? 5 : kb == 1200 || kb <= 360 ? 2 : 4;
}

void Floppy::set_disk(int n, std::unique_ptr<Disk> disk) {
    Drive& d = drive_[n];
    d.disk = std::move(disk);
    d.format = format_of(d.disk.get());
    if (d.type == 2 && d.format.cylinders == 40) d.format.rate = 1;  // the 1.2 MB drive turns faster
    d.changed = true;
}

void Floppy::reset() {
    output_ = 0;
    rate_ = 2;
    soft_reset();
}

void Floppy::soft_reset() {
    m_.clock.cancel(timer_);
    command_.clear();
    result_.clear();
    result_at_ = 0;
    busy_ = irq_ = false;
    sense_left_ = 0;
    seek_drive_ = -1;
    m_.pic.set(6, false);
}

void Floppy::result(std::initializer_list<uint8_t> bytes, bool interrupt) {
    result_ = bytes;
    result_at_ = 0;
    command_.clear();
    busy_ = false;
    if (interrupt) { irq_ = true; m_.pic.set(6, output_ & 8); }
}

uint32_t Floppy::io_read(uint16_t port, int) {
    switch (port & 7) {
        case 2: return output_;
        case 3: return 0x20;
        case 4: {
            if (!(output_ & 4)) return 0;
            if (busy_) return 0x10;
            if (!result_.empty()) return 0xD0;
            return command_.empty() ? 0x80 : 0x90;
        }
        case 5: {
            if (result_.empty()) return 0;
            if (irq_) { irq_ = false; m_.pic.set(6, false); }
            const uint8_t v = result_[result_at_++];
            if (result_at_ == result_.size()) { result_.clear(); result_at_ = 0; }
            return v;
        }
        case 7: {
            const int n = output_ & 3;
            const bool on = n < 2 && output_ >> (4 + n) & 1;
            return on && (!drive_[n].disk || drive_[n].changed) ? 0x80 : 0;
        }
        default: return 0xFF;
    }
}

void Floppy::io_write(uint16_t port, uint32_t value, int) {
    const uint8_t v = uint8_t(value);
    switch (port & 7) {
        case 2: {
            const uint8_t old = output_;
            output_ = v;
            if (!(v & 4)) soft_reset();
            else if (!(old & 4)) { busy_ = true; sense_left_ = -1; m_.clock.after(timer_, 50 * kMicrosecond); }
            else m_.pic.set(6, irq_ && v & 8);
            return;
        }
        case 4:
            rate_ = v & 3;
            if (v & 0x80) { soft_reset(); busy_ = true; sense_left_ = -1; m_.clock.after(timer_, 50 * kMicrosecond); }
            return;
        case 7: rate_ = v & 3; return;
        case 5:
            if (busy_ || !result_.empty() || !(output_ & 4)) return;
            command_.push_back(v);
            if (int(command_.size()) == command_length(command_[0])) execute();
            return;
    }
}

void Floppy::execute() {
    const std::vector<uint8_t>& c = command_;
    const int op = c[0] & 0x1F;
    auto quiet = [&] { command_.clear(); };
    switch (op) {
        case 0x03: specify_[0] = c[1]; specify_[1] = c[2]; quiet(); return;
        case 0x12: if (c[0] == 0x12) { perpendicular_ = c[1]; quiet(); return; } break;
        case 0x13: if (c[0] == 0x13) { std::memcpy(config_, c.data() + 1, 3); quiet(); return; } break;
        case 0x04: {  // SENSE DRIVE STATUS
            const int n = c[1] & 3;
            const bool there = n < 2 && drive_[n].type;
            const bool track0 = there && drive_[n].cylinder == 0, locked = there && drive_[n].disk && !drive_[n].disk->writable();
            result({uint8_t((c[1] & 7) | 0x28 | track0 << 4 | locked << 6)}, false);
            return;
        }
        case 0x08:  // SENSE INTERRUPT STATUS
            irq_ = false;
            m_.pic.set(6, false);
            if (sense_left_ > 0) {
                const int n = 4 - sense_left_--;
                result({uint8_t(0xC0 | n), n < 2 ? drive_[n].cylinder : uint8_t(0)}, false);
            } else if (seek_drive_ >= 0) {
                const uint8_t cylinder = seek_drive_ < 2 ? drive_[seek_drive_].cylinder : 0;
                seek_drive_ = -1;
                result({seek_status_, cylinder}, false);
            } else {
                result({0x80}, false);
            }
            return;
        case 0x07: case 0x0F: {  // RECALIBRATE, SEEK
            const int n = c[1] & 3, to = op == 7 ? 0 : c[2];
            const int from = n < 2 ? drive_[n].cylinder : 0;
            busy_ = true;
            m_.clock.after(timer_, kStep * uint64_t(1 + std::abs(to - from)));
            return;
        }
        case 0x05: case 0x06: case 0x09: case 0x0C: case 0x16: case 0x0D: case 0x0A: {
            const uint64_t sectors = op == 0x0A ? 1 : op == 0x0D ? c[3] : uint64_t(std::max(1, c[6] - c[4] + 1));
            busy_ = true;
            m_.clock.after(timer_, kSectorTime * sectors);
            return;
        }
        case 0x0E: result({drive_[0].cylinder, drive_[1].cylinder, 0, 0, specify_[0], specify_[1], eot_, perpendicular_, config_[1], config_[2]}, false); return;
        case 0x10: if (c[0] == 0x10) { result({0x90}, false); return; } break;               // VERSION: enhanced controller
        case 0x14: result({uint8_t(c[0] >> 7 << 4)}, false); return;                          // LOCK
        case 0x18: if (c[0] == 0x18) { result({0x41}, false); return; } break;               // PART ID: 82078
    }
    result({0x80}, false);  // invalid command
}

void Floppy::transfer_result(uint8_t st0, uint8_t st1, uint8_t st2, uint8_t c, uint8_t h, uint8_t r, uint8_t n) {
    result({st0, st1, st2, c, h, r, n}, true);
}

// The time the current command takes is over.
void Floppy::complete() {
    if (sense_left_ < 0) {  // end of a reset
        sense_left_ = 4;
        busy_ = false;
        irq_ = true;
        m_.pic.set(6, output_ & 8);
        return;
    }
    const std::vector<uint8_t> c = command_;
    const int op = c[0] & 0x1F, n = c[1] & 3;
    const uint8_t who = c[1] & 7;
    switch (op) {
        case 0x07: case 0x0F:
            if (n < 2 && drive_[n].type) {
                drive_[n].cylinder = op == 7 ? 0 : c[2];
                if (drive_[n].disk) drive_[n].changed = false;
                seek_status_ = uint8_t(0x20 | who);
            } else {
                seek_status_ = uint8_t((op == 7 ? 0x70 : 0x20) | who);  // no track 0 signal
            }
            seek_drive_ = n;
            command_.clear();
            busy_ = false;
            irq_ = true;
            m_.pic.set(6, output_ & 8);
            return;
        case 0x0A: {  // READ ID
            const bool ok = n < 2 && drive_[n].disk && drive_[n].format.rate == rate_ && drive_[n].cylinder < drive_[n].format.cylinders && (c[1] >> 2 & 1u) < drive_[n].format.heads;
            if (ok) transfer_result(who, 0, 0, drive_[n].cylinder, c[1] >> 2 & 1, 1, 2);
            else transfer_result(uint8_t(0x40 | who), 1, 0, 0, 0, 0, 0);
            return;
        }
        case 0x05: case 0x09: transfer(WRITE); return;
        case 0x16: transfer(VERIFY); return;
        case 0x06: case 0x0C: transfer(READ); return;
        case 0x0D: {  // FORMAT TRACK: the guest supplies the sector headers, the data area gets the filler byte
            Drive* d = n < 2 ? &drive_[n] : nullptr;
            const uint8_t head = c[1] >> 2 & 1;
            if (!d || !d->disk || d->format.rate != rate_ || c[3] > d->format.sectors) { transfer_result(uint8_t(0x40 | who), 1, 0, 0, 0, 0, 0); return; }
            std::vector<uint8_t> filler(512, c[5]);
            for (int k = 0; k < c[3]; k++) {
                uint8_t id[4];
                bool done;
                if (m_.dma.from_memory(2, id, 4, done) < 4) break;
                if (id[2] >= 1 && id[2] <= d->format.sectors)
                    d->disk->write((uint64_t(d->cylinder * d->format.heads + head) * d->format.sectors + id[2] - 1) * 512, filler.data(), 512);
                if (done) break;
            }
            transfer_result(who, 0, 0, d->cylinder, head, uint8_t(c[3] + 1), c[2]);
            return;
        }
    }
}

void Floppy::transfer(int kind) {
    const std::vector<uint8_t> c = command_;
    const int n = c[1] & 3;
    uint8_t cylinder = c[2], head = c[3], sector = c[4], st0 = c[1] & 3, st1 = 0, st2 = 0;
    const uint8_t size = c[5], last = c[6];
    const bool both_sides = c[0] & 0x80;
    eot_ = last;
    Drive* d = n < 2 ? &drive_[n] : nullptr;
    auto end = [&](uint8_t a, uint8_t b, uint8_t e) { transfer_result(uint8_t(st0 | a | head << 2), b, e, cylinder, head, sector, size); };
    if (!d || !d->disk || d->format.rate != rate_ || size != 2) { end(0x40, 1, 0); return; }
    if (kind == WRITE && !d->disk->writable()) { end(0x40, 2, 0); return; }
    if (cylinder != d->cylinder || cylinder >= d->format.cylinders || head >= d->format.heads) { end(0x40, 4, cylinder != d->cylinder ? 0x10 : 0); return; }
    for (;;) {
        if (!sector || sector > d->format.sectors) { st1 = 4; break; }
        const uint64_t at = (uint64_t(cylinder * d->format.heads + head) * d->format.sectors + sector - 1) * 512;
        uint8_t data[512] = {};
        bool done = false;
        size_t moved = 512;
        if (kind == WRITE) {
            moved = m_.dma.from_memory(2, data, 512, done);
            if (moved && !d->disk->write(at, data, 512)) { st1 = 0x20; st2 = 0x20; break; }
        } else {
            if (!d->disk->read(at, data, 512)) { st1 = 0x20; st2 = 0x20; break; }
            moved = m_.dma.to_memory(2, data, 512, done);
        }
        if (!moved) { st1 = 0x10; break; }  // the DMA controller did not take part: overrun
        // On to the next sector
        if (sector == last) {
            sector = 1;
            if (both_sides && head == 0 && d->format.heads == 2) head = 1;
            else {
                if (both_sides) head = 0;
                cylinder++;
                if (!done) st1 = 0x80;  // the end of the track came before the end of the transfer
                break;
            }
        } else {
            sector++;
        }
        if (done) break;
    }
    end(st1 ? 0x40 : 0, st1, st2);
}

// --- save states

void Floppy::state(StateIo& s) {
    for (Drive& d : drive_) s(d.type, d.cylinder, d.changed);
    s(output_, rate_, busy_, irq_, sense_left_, seek_drive_, seek_status_, config_, specify_, perpendicular_, eot_, timer_.when);
    s.list(command_);
    s.list(result_);
    uint32_t at = uint32_t(result_at_);
    s(at);
    s.check(at <= result_.size());
    result_at_ = at;
}

}  // namespace emu
