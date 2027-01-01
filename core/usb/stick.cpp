#include "stick.h"

#include <algorithm>
#include <cstring>

namespace emu {
namespace {
constexpr uint32_t kPart = 64;  // sectors read at once
constexpr int kCommandSize = 31, kResultSize = 13;
enum : uint8_t { kNotReady = 2, kMediumError = 3, kIllegal = 5, kProtected = 7 };
uint32_t big(const uint8_t* p, int n) {
    uint32_t v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}
void put_big(std::vector<uint8_t>& d, uint32_t v) { for (int n = 24; n >= 0; n -= 8) d.push_back(uint8_t(v >> n)); }
}

UsbStick::UsbStick(std::unique_ptr<Disk> disk)
    : UsbDevice({0x0003, "USB stick", "454D55333836", kPacket}, configuration(0, {9, 4, 0, 0, 2, 8, 6, 0x50, 0, 7, 5, kIn, 2, kPacket, 0, 0, 7, 5, kOut, 2, kPacket, 0, 0})), disk_(std::move(disk)) {}

void UsbStick::reset() {
    phase_ = Phase::Command;
    buffer_.clear();
    left_ = count_ = at_ = 0;
    sense_ = code_ = 0;
}

bool UsbStick::answer(const Request& r, std::vector<uint8_t>& d) {
    if (r.code() == 0xA1FE) { d = {0}; return true; }  // one unit
    if (r.code() != 0x21FF) return false;
    reset();                                           // "Bulk-Only Mass Storage Reset". The halts stay until the PC ends them
    return true;
}

// After an unusable command only a reset helps.
void UsbStick::resumed(int endpoint) {
    if (phase_ == Phase::Broken) halt(endpoint);
}

// --- command, data, result

int UsbStick::receive(int endpoint, const uint8_t* d, int size) {
    if (endpoint != kOut) return kSilent;
    if (phase_ == Phase::Command) {
        if (size != kCommandSize || std::memcmp(d, "USBC", 4) != 0) {
            phase_ = Phase::Broken;
            halt(kIn);
            halt(kOut);
            return kRefused;
        }
        std::memcpy(&tag_, d + 4, 4);
        std::memcpy(&left_, d + 8, 4);
        to_pc_ = d[12] & 0x80;
        buffer_.clear();
        at_ = count_ = 0;
        result_ = kGood;
        last_full_ = true;
        unused_ = 0;
        if (d[13] & 0x0F) fail(kIllegal, 0x25);  // there is only unit 0
        else command(d + 15);
        phase_ = !left_ ? Phase::Result : to_pc_ ? Phase::ToPc : Phase::FromPc;
        if (!left_ && (count_ || !buffer_.empty())) result_ = kConfused;
        return size;
    }
    if (phase_ != Phase::FromPc) { halt(kOut); return kRefused; }
    left_ -= std::min(left_, uint32_t(size));
    if (!count_) unused_ += uint32_t(size);  // too much, or the command has failed
    if (count_) {
        buffer_.insert(buffer_.end(), d, d + size);
        const uint32_t n = std::min(uint32_t(buffer_.size()) / kSector, count_);
        if (n && (n == count_ || n >= kPart || !left_)) {
            if (!disk_->write(uint64_t(sector_) * kSector, buffer_.data(), size_t(n) * kSector)) { fail(kMediumError, 0x0C); count_ = n; }
            sector_ += n;
            count_ -= n;
            sectors_written_ += n;
            buffer_.erase(buffer_.begin(), buffer_.begin() + n * kSector);
        }
    }
    if (!left_) {
        if (count_ && result_ == kGood) result_ = kConfused;  // less data than the command says
        phase_ = Phase::Result;
    }
    return size;
}

bool UsbStick::load() {
    const uint32_t n = std::min(count_, kPart);
    buffer_.resize(size_t(n) * kSector);
    at_ = 0;
    if (!disk_->read(uint64_t(sector_) * kSector, buffer_.data(), buffer_.size())) {
        buffer_.clear();
        count_ = 0;
        fail(kMediumError, 0x11);
        return false;
    }
    sector_ += n;
    count_ -= n;
    sectors_read_ += n;
    return true;
}

int UsbStick::send(int endpoint, uint8_t* to, int size) {
    if (endpoint != (kIn & 15)) return kSilent;
    if (phase_ == Phase::ToPc) {
        if (at_ == buffer_.size() && count_) load();
        if (at_ < buffer_.size()) {
            const uint32_t n = std::min({uint32_t(size), uint32_t(kPacket), uint32_t(buffer_.size()) - at_, left_});
            std::memcpy(to, &buffer_[at_], n);
            at_ += n;
            left_ -= n;
            last_full_ = n == uint32_t(kPacket);
            if (!left_) {
                if ((at_ < buffer_.size() || count_) && result_ == kGood) result_ = kConfused;  // the PC wants less than the command says
                phase_ = Phase::Result;
            }
            return int(n);
        }
        phase_ = Phase::Result;
        if (last_full_) { halt(kIn); return kRefused; }  // less than the PC expects. After a short packet it knows that already
    }
    if (phase_ != Phase::Result) { if (phase_ == Phase::Broken) { halt(kIn); return kRefused; } return kWait; }
    uint8_t r[kResultSize] = {'U', 'S', 'B', 'S'};
    std::memcpy(r + 4, &tag_, 4);
    const uint32_t rest = left_ + unused_;
    std::memcpy(r + 8, &rest, 4);
    r[12] = result_;
    phase_ = Phase::Command;
    buffer_.clear();
    at_ = count_ = 0;
    const int n = std::min(size, kResultSize);
    std::memcpy(to, r, size_t(n));
    return n;
}

// --- SCSI commands

void UsbStick::fail(uint8_t sense, uint8_t code) {
    sense_ = sense;
    code_ = code;
    result_ = kFailed;
}

void UsbStick::command(const uint8_t* c) {
    const uint8_t op = c[0];
    auto data = [&](std::vector<uint8_t> d, uint32_t most) {
        buffer_ = std::move(d);
        if (buffer_.size() > most) buffer_.resize(most);
        if (!to_pc_ && left_) { buffer_.clear(); result_ = kConfused; }
    };
    auto transfer = [&](bool write, uint32_t sector, uint32_t count) {
        if (sector > sectors() || count > sectors() - sector) { fail(kIllegal, 0x21); return; }
        if (write && !disk_->writable()) { fail(kProtected, 0x27); return; }
        if (left_ && to_pc_ == write) { result_ = kConfused; return; }
        sector_ = sector;
        count_ = count;
    };
    switch (op) {
        case 0x00: break;                                                        // TEST UNIT READY
        case 0x03: data({0x70, 0, sense_, 0, 0, 0, 0, 10, 0, 0, 0, 0, code_, 0, 0, 0, 0, 0}, c[4]); sense_ = code_ = 0; return;  // REQUEST SENSE
        case 0x12: {                                                             // INQUIRY: removable disk
            if (c[1] & 3) { fail(kIllegal, 0x24); return; }
            std::vector<uint8_t> d = {0, 0x80, 2, 2, 31, 0, 0, 0};
            for (const char* t = "emu386  USB stick       1.0 "; *t; t++) d.push_back(uint8_t(*t));
            data(d, big(c + 3, 2));
            break;
        }
        case 0x1A: case 0x5A: {                                                  // MODE SENSE
            const uint8_t locked = disk_->writable() ? 0 : 0x80;
            if (op == 0x1A) data({3, 0, locked, 0}, c[4]);
            else data({0, 6, 0, locked, 0, 0, 0, 0}, big(c + 7, 2));
            break;
        }
        case 0x1B: case 0x1E: case 0x2F: case 0x35: break;                       // START STOP, PREVENT REMOVAL, VERIFY, SYNCHRONIZE CACHE
        case 0x23: {                                                             // READ FORMAT CAPACITIES
            std::vector<uint8_t> d = {0, 0, 0, 8};
            put_big(d, sectors());
            put_big(d, 2u << 24 | kSector);                                      // 2: formatted
            data(d, big(c + 7, 2));
            break;
        }
        case 0x25: {                                                             // READ CAPACITY
            std::vector<uint8_t> d;
            put_big(d, sectors() - 1);
            put_big(d, kSector);
            data(d, 8);
            break;
        }
        case 0x28: case 0x2A: transfer(op == 0x2A, big(c + 2, 4), big(c + 7, 2)); break;
        case 0xA8: case 0xAA: transfer(op == 0xAA, big(c + 2, 4), big(c + 6, 4)); break;
        case 0x08: case 0x0A: transfer(op == 0x0A, big(c + 1, 3) & 0x1FFFFF, c[4] ? c[4] : 256); break;
        default: fail(kIllegal, 0x20); return;
    }
    if (result_ == kGood) sense_ = code_ = 0;
}

void UsbStick::state(StateIo& s) {
    UsbDevice::state(s);
    s(phase_, tag_, left_, unused_, sector_, count_, at_, result_, sense_, code_, to_pc_, last_full_, sectors_read_, sectors_written_);
    s.list(buffer_);
    s.check(at_ <= buffer_.size() && uint64_t(sector_) + count_ <= sectors());
}

}  // namespace emu
