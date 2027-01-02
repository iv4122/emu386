#include "../machine/machine.h"

#include <cstring>

namespace emu {
namespace {

enum : uint8_t { BUSY = 0x80, READY = 0x40, FAULT = 0x20, SEEK_DONE = 0x10, DRQ = 8, ERR = 1 };
enum : uint8_t { E_ABORT = 4, E_NOT_FOUND = 0x10 };
constexpr uint8_t kIdle = READY | SEEK_DONE;
constexpr uint8_t kRefused = READY | SEEK_DONE | ERR;
constexpr uint16_t kPorts[2] = {0x1F0, 0x170}, kControl[2] = {0x3F6, 0x376};
constexpr int kIrq[2] = {14, 15};
constexpr uint32_t kMaxMultiple = 16;
constexpr size_t kCdSector = 2048;

// A disk that answers at once breaks software that expects the interrupt later (the Windows 2000 installer).
constexpr uint64_t kSeek = 100 * kMicrosecond, kPerSector = 5 * kMicrosecond, kCdSeek = 500 * kMicrosecond;

void put16(uint8_t* p, int word, uint32_t v) { p[word * 2] = uint8_t(v); p[word * 2 + 1] = uint8_t(v >> 8); }
void put_text(uint8_t* p, int word, int length, const char* text) {  // bytes swapped in each word
    for (int n = 0; n < length; n++) {
        const char c = *text ? *text++ : ' ';
        p[(word * 2 + n) ^ 1] = uint8_t(c);
    }
}
uint32_t big32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void put_big32(uint8_t* p, uint32_t v) { for (int n = 0; n < 4; n++) p[n] = uint8_t(v >> (24 - 8 * n)); }
void put_msf(uint8_t* p, uint32_t lba) {
    lba += 150;
    p[0] = 0;
    p[1] = uint8_t(lba / 75 / 60);
    p[2] = uint8_t(lba / 75 % 60);
    p[3] = uint8_t(lba % 75);
}

}  // namespace

Ide::Ide(Machine& m) : m_(m) {
    identify(0x8086, 0x7010, 0x010180, 0);
    allow(0x20, 0xFFFFFFF0, 4);  // SeaBIOS works out the size from all 32 bits
    allow(0x40, 0xFFFFFFFF, 4);
    m.pci.attach(1, 1, this);
    for (int n = 0; n < 2; n++) {
        ch_[n].buffer.resize(256 * 1024);
        ch_[n].timer.fire = [this, n] { event(n); };
        m.clock.add(ch_[n].timer);
        if (Disk* d = m.config.hard_disk[n].get()) {
            Drive& drive = ch_[0].drive[n];
            drive.kind = Kind::Disk;
            drive.disk = d;
            drive.cylinders = uint32_t(std::min<uint64_t>(d->size() / 512 / (16 * 63), 16383));
        }
    }
    ch_[1].drive[0].kind = Kind::Cd;
    set_cd(std::move(m.config.cd));
}

void Ide::set_cd(std::unique_ptr<Disk> disc) {
    disc_ = std::move(disc);
    ch_[1].drive[0].disk = disc_.get();
    ch_[1].drive[0].changed = true;
}

void Ide::reset() {
    set(0x04, 0, 2);
    set(0x06, 0x0280, 2);
    set(0x20, 1, 4);
    set(0x40, 0, 4);
    for (int n = 0; n < 2; n++) {
        Channel& c = ch_[n];
        c.control = c.control_select = 0;
        c.bm_command = c.bm_status = 0;
        c.bm_table = 0;
        c.phase = Phase::Idle;
        m_.clock.cancel(c.timer);
        for (Drive& d : c.drive) {
            d.multiple = 0;
            d.heads = 16;
            d.sectors = 63;
            signature(d);
        }
        c.interrupt = false;
        raise(n, false);
    }
    map();
}

void Ide::changed(int at) {
    if (at == 4 || (at >= 0x20 && at < 0x24) || (at >= 0x40 && at < 0x44)) map();
}

void Ide::map() {
    const bool on = reg[4] & 1;
    for (int n = 0; n < 2; n++) {
        IoDevice* d = on && reg[0x41 + 2 * n] & 0x80 ? this : nullptr;
        m_.map_io(d, kPorts[n], 8);
        m_.map_io(d, kControl[n], 1);
    }
    if (bm_base_) m_.map_io(nullptr, bm_base_, 16);
    bm_base_ = on ? get16(0x20) & 0xFFF0 : 0;
    if (bm_base_) m_.map_io(this, bm_base_, 16);
}

bool Ide::wide(uint16_t port) const { return port == 0x1F0 || port == 0x170 || (bm_base_ && (port & 0xFFF0) == bm_base_); }

bool Ide::refuses() const { return m_.config.profile == Profile::Nt; }

void Ide::raise(int n, bool on) {
    Channel& c = ch_[n];
    c.interrupt = on;
    if (on && !(c.control & 2)) c.bm_status |= 4;
    m_.pic.set(kIrq[n], c.interrupt && !(c.control & 2));
}

void Ide::signature(Drive& d) {
    const bool cd = d.kind == Kind::Cd;
    d.count = d.lba[0] = 1;
    d.lba[1] = cd ? 0x14 : 0;
    d.lba[2] = cd ? 0xEB : 0;
    d.select = 0;
    d.error = 1;
    d.status = d.kind == Kind::Disk ? kIdle : 0;
}

void Ide::finish(int n, uint8_t error) {
    Channel& c = ch_[n];
    Drive& d = c.selected();
    c.phase = Phase::Idle;
    d.error = error;
    d.status = uint8_t(kIdle | (error ? ERR : 0));
    raise(n);
}

void Ide::start(int n, Phase phase, uint64_t delay) {
    Channel& c = ch_[n];
    c.phase = phase;
    c.selected().status = uint8_t(BUSY | SEEK_DONE);
    m_.clock.after(c.timer, delay);
}

// --- registers

uint32_t Ide::io_read(uint16_t port, int size) {
    if (bm_base_ && (port & 0xFFF0) == bm_base_) {
        const Channel& c = ch_[port >> 3 & 1];
        uint32_t v = 0;
        for (int k = 0; k < size; k++) {
            const int r = (port & 7) + k;
            const uint32_t b = r == 0 ? c.bm_command : r == 2 ? c.bm_status : r >= 4 && r < 8 ? c.bm_table >> (8 * (r - 4)) & 0xFF : 0;
            v |= b << (8 * k);
        }
        return v;
    }
    const int n = port & 0x80 ? 0 : 1;
    Channel& c = ch_[n];
    Drive& d = c.selected();
    const bool alternate = port == kControl[n];
    if (d.kind == Kind::None) {  // the other drive answers for a missing one
        if (c.drive[!c.control_select].kind == Kind::None) return port & 7 && !alternate ? 0x7F : ~0u;
        if (d.status != kRefused || !refuses()) return 0;
        if (alternate || (port & 7) == 7) { if (!alternate) raise(n, false); return kRefused; }
        return (port & 7) == 1 ? E_ABORT : 0;
    }
    if (alternate) return d.status;
    switch (port & 7) {
        case 0: return data_read(n, size);
        case 1: return d.error;
        case 2: return d.count;
        case 3: case 4: case 5: return d.lba[(port & 7) - 3];
        case 6: return d.select | 0xA0;
        default: raise(n, false); return d.status;
    }
}

void Ide::io_write(uint16_t port, uint32_t value, int size) {
    const uint8_t v = uint8_t(value);
    if (bm_base_ && (port & 0xFFF0) == bm_base_) {
        const int n = port >> 3 & 1;
        Channel& c = ch_[n];
        for (int k = 0; k < size; k++) {
            const uint8_t b = uint8_t(value >> (8 * k));
            switch ((port & 7) + k) {
                case 0: {
                    const bool begins = b & 1 && !(c.bm_command & 1);
                    c.bm_command = b & 9;
                    if (begins) { c.bm_status |= 1; start_dma(n); }
                    if (!(b & 1)) c.bm_status &= uint8_t(~1);
                    break;
                }
                case 2: c.bm_status = uint8_t((c.bm_status & ~0x60 & ~(b & 6)) | (b & 0x60)); break;
                case 4: case 5: case 6: case 7: {
                    const int shift = 8 * ((port & 7) + k - 4);
                    c.bm_table = (c.bm_table & ~(0xFFu << shift)) | uint32_t(b) << shift;
                    c.bm_table &= ~3u;
                    break;
                }
            }
        }
        return;
    }
    const int n = port & 0x80 ? 0 : 1;
    Channel& c = ch_[n];
    if (port == kControl[n]) {
        const uint8_t old = c.control;
        c.control = v;
        if (v & 4 && !(old & 4)) {
            m_.clock.cancel(c.timer);
            c.phase = Phase::Idle;
            for (Drive& d : c.drive) d.status = BUSY;
            c.interrupt = false;
        }
        if (!(v & 4) && old & 4) {
            c.control_select = 0;
            for (Drive& d : c.drive) signature(d);
        }
        m_.pic.set(kIrq[n], c.interrupt && !(v & 2));
        return;
    }
    if ((port & 7) == 0) { data_write(n, value, size); return; }
    if ((port & 7) == 7) { command(n, v); return; }
    if ((port & 7) == 6) {
        c.control_select = v >> 4 & 1;
        if (Drive& d = c.selected(); d.kind == Kind::None && refuses()) d.status = 0;
    }
    if (c.selected().status & BUSY) return;
    for (Drive& d : c.drive) {  // both drives listen
        switch (port & 7) {
            case 1: d.feature = v; break;
            case 2: d.count = v; break;
            case 3: case 4: case 5: d.lba[(port & 7) - 3] = v; break;
            case 6: d.select = v; break;
        }
    }
}

bool Ide::address(const Drive& d, uint64_t& sector) const {
    if (d.select & 0x40) sector = uint64_t(d.select & 15) << 24 | uint32_t(d.lba[2]) << 16 | uint32_t(d.lba[1]) << 8 | d.lba[0];
    else {
        const uint32_t head = d.select & 15, cylinder = uint32_t(d.lba[2]) << 8 | d.lba[1];
        if (!d.lba[0] || d.lba[0] > d.sectors || head >= d.heads) return false;
        sector = (uint64_t(cylinder) * d.heads + head) * d.sectors + d.lba[0] - 1;
    }
    return sector < d.disk->size() / 512;
}

void Ide::set_address(Drive& d, uint64_t sector) {
    if (d.select & 0x40) {
        for (int k = 0; k < 3; k++) d.lba[k] = uint8_t(sector >> (8 * k));
        d.select = uint8_t((d.select & 0xF0) | (sector >> 24 & 15));
    } else {
        const uint32_t track = uint32_t(sector / d.sectors), cylinder = track / d.heads;
        d.lba[0] = uint8_t(sector % d.sectors + 1);
        d.lba[1] = uint8_t(cylinder);
        d.lba[2] = uint8_t(cylinder >> 8);
        d.select = uint8_t((d.select & 0xF0) | track % d.heads);
    }
}

void Ide::command(int n, uint8_t v) {
    Channel& c = ch_[n];
    Drive& d = c.selected();
    if (d.kind == Kind::None) {
        if (refuses() && v != 0x90 && c.drive[!c.control_select].kind != Kind::None) { d.status = kRefused; raise(n, true); }
        return;
    }
    raise(n, false);
    if (d.kind == Kind::Cd && v == 0x08) {  // DEVICE RESET works even while busy
        m_.clock.cancel(c.timer);
        c.phase = Phase::Idle;
        signature(d);
        return;
    }
    if (d.status & (BUSY | DRQ)) return;
    d.error = 0;
    const bool disk = d.kind == Kind::Disk;
    if (v == 0x90) {  // diagnostics: both drives answer
        for (Drive& x : c.drive) signature(x);
        c.control_select = 0;
        raise(n);
        return;
    }
    if (!disk) {
        switch (v) {
            case 0xA0:
                c.phase = Phase::Packet;
                c.at = 0;
                c.end = c.total = 12;
                c.packet_limit = uint32_t(d.lba[1]) | uint32_t(d.lba[2]) << 8;
                if (!c.packet_limit) c.packet_limit = 0xFFFE;
                d.count = 1;  // "send me the command"
                d.status = kIdle | DRQ;
                return;
            case 0xA1: identify_cd(n); return;
            case 0xEF: case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE5: case 0xE6: case 0x00:
                if (v == 0xEF && d.feature == 3 && d.count & 0x60) d.dma_mode = d.count;
                finish(n);
                return;
            case 0x20: case 0x21: case 0xEC: signature(d); [[fallthrough]];
            default: finish(n, E_ABORT); return;
        }
    }
    switch (v) {
        case 0x10 ... 0x1F: d.lba[1] = d.lba[2] = 0; finish(n); return;     // RECALIBRATE
        case 0x70 ... 0x7F: finish(n); return;                              // SEEK
        case 0x20: case 0x21: case 0x30: case 0x31: case 0x32: case 0x33:   // READ / WRITE SECTORS
        case 0xC4: case 0xC5:                                               // READ / WRITE MULTIPLE
        case 0xC8: case 0xC9: case 0xCA: case 0xCB:                         // READ / WRITE DMA
        case 0x40: case 0x41: {                                             // VERIFY
            if ((v == 0xC4 || v == 0xC5) && !d.multiple) { finish(n, E_ABORT); return; }
            c.left = d.count ? d.count : 256;
            c.block = v == 0xC4 || v == 0xC5 ? d.multiple : 1;
            if (!address(d, c.sector)) { finish(n, E_NOT_FOUND); return; }
            if (v < 0x20 + 2 || v == 0xC4) start(n, Phase::Reading, kSeek + kPerSector * std::min(c.block, c.left));
            else if (v == 0x40 || v == 0x41) finish(n);
            else if (v >= 0xC8) {
                c.phase = v < 0xCA ? Phase::DmaRead : Phase::DmaWrite;
                d.status = kIdle | DRQ;
                if (c.bm_status & 1) start_dma(n);
            } else {
                c.phase = Phase::Writing;
                c.at = 0;
                c.end = std::min(c.block, c.left) * 512;
                d.status = kIdle | DRQ;
            }
            return;
        }
        case 0x91:  // INITIALIZE DEVICE PARAMETERS
            d.heads = (d.select & 15) + 1u;
            d.sectors = std::max<uint32_t>(d.count, 1);
            d.cylinders = uint32_t(std::min<uint64_t>(d.disk->size() / 512 / (d.heads * d.sectors), 16383));
            finish(n);
            return;
        case 0xC6:  // SET MULTIPLE MODE
            if (d.count > kMaxMultiple || d.count & (d.count - 1)) { finish(n, E_ABORT); return; }
            d.multiple = d.count;
            finish(n);
            return;
        case 0xE7: case 0xEA: finish(n, d.disk->flush() ? 0 : E_ABORT); return;  // FLUSH CACHE
        case 0xEC: identify_disk(n); return;
        case 0xEF:  // SET FEATURES
            switch (d.feature) {
                case 0x03: if (d.count & 0x60) d.dma_mode = d.count; finish(n); return;
                case 0x02: case 0x82: case 0x55: case 0xAA: case 0x66: case 0xCC: finish(n); return;
                default: finish(n, E_ABORT); return;
            }
        case 0xE5: case 0x98: d.count = 0xFF; finish(n); return;  // CHECK POWER MODE: active
        case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0x94: case 0x95: case 0x96: case 0x97: finish(n); return;
        case 0xF8: set_address(d, d.disk->size() / 512 - 1); finish(n); return;  // READ NATIVE MAX ADDRESS
        default: finish(n, E_ABORT); return;
    }
}

// --- sectors through the data port

void Ide::next_read_block(int n) {
    Channel& c = ch_[n];
    Drive& d = c.selected();
    const uint32_t count = std::min(c.block, c.left);
    if (c.sector + count > d.disk->size() / 512 || !d.disk->read(c.sector * 512, c.buffer.data(), count * 512)) {
        set_address(d, c.sector);
        finish(n, E_NOT_FOUND);
        return;
    }
    read_ += count;
    c.sector += count;
    c.left -= count;
    c.at = 0;
    c.end = count * 512;
    set_address(d, c.sector - 1);
    d.count = uint8_t(c.left);
    d.status = kIdle | DRQ;
    raise(n);
}

void Ide::event(int n) {
    Channel& c = ch_[n];
    Drive& d = c.selected();
    switch (c.phase) {
        case Phase::Reading: next_read_block(n); break;
        case Phase::Writing: {
            const uint32_t count = uint32_t(c.end / 512);
            if (c.sector + count > d.disk->size() / 512 || !d.disk->write(c.sector * 512, c.buffer.data(), c.end)) { finish(n, E_NOT_FOUND); break; }
            written_ += count;
            c.sector += count;
            c.left -= count;
            set_address(d, c.sector - 1);
            d.count = uint8_t(c.left);
            if (!c.left) { finish(n); break; }
            c.at = 0;
            c.end = std::min(c.block, c.left) * 512;
            d.status = kIdle | DRQ;
            raise(n);
            break;
        }
        case Phase::DmaRead: case Phase::DmaWrite: {
            const bool reading = c.phase == Phase::DmaRead;
            const size_t bytes = size_t(c.left) * 512;
            c.total = bytes;
            bool ok = c.sector + c.left <= d.disk->size() / 512;
            if (reading) ok = ok && d.disk->read(c.sector * 512, c.buffer.data(), bytes) && dma(n, true);
            else ok = ok && dma(n, false) && d.disk->write(c.sector * 512, c.buffer.data(), bytes);
            (reading ? read_ : written_) += c.left;
            if (ok) { set_address(d, c.sector + c.left - 1); d.count = 0; }
            finish(n, ok ? 0 : E_ABORT);
            break;
        }
        case Phase::Packet: packet(n); break;
        case Phase::PacketData: packet_chunk(n); break;
        case Phase::DmaPacket:
            if (dma(n, true)) packet_finish(n);
            else packet_fail(n, 4, 8);
            break;
        case Phase::Idle: break;
    }
}

uint32_t Ide::data_read(int n, int size) {
    Channel& c = ch_[n];
    if (!(c.selected().status & DRQ) || (c.phase != Phase::Reading && c.phase != Phase::PacketData)) return 0;
    uint32_t v = 0;
    const size_t k = std::min(size_t(size), c.end - c.at);
    std::memcpy(&v, c.buffer.data() + c.at, k);
    c.at += k;
    if (c.at >= c.end) data_done(n);
    return v;
}

void Ide::data_write(int n, uint32_t value, int size) {
    Channel& c = ch_[n];
    if (!(c.selected().status & DRQ) || (c.phase != Phase::Writing && c.phase != Phase::Packet)) return;
    const size_t k = std::min(size_t(size), c.end - c.at);
    std::memcpy(c.buffer.data() + c.at, &value, k);
    c.at += k;
    if (c.at >= c.end) data_done(n);
}

// Where the next `count` elements are, without the last one of the block, which has consequences.
uint8_t* Ide::data_block(uint16_t port, bool write, uint32_t& count, int size) {
    const int n = port & 0x80 ? 0 : 1;
    Channel& c = ch_[n];
    if ((bm_base_ && (port & 0xFFF0) == bm_base_) || port == kControl[n] || port & 7 || c.selected().kind == Kind::None || !(c.selected().status & DRQ)) return nullptr;
    if (write ? c.phase != Phase::Writing : c.phase != Phase::Reading && c.phase != Phase::PacketData) return nullptr;
    const size_t elements = (c.end - c.at) / size_t(size);
    if (elements < 2) return nullptr;
    count = uint32_t(std::min<size_t>(count, elements - 1));
    uint8_t* const p = c.buffer.data() + c.at;
    c.at += count * size_t(size);
    return p;
}
uint32_t Ide::io_read_block(uint16_t port, uint8_t* to, uint32_t count, int size) {
    const uint8_t* const p = data_block(port, false, count, size);
    if (!p) return 0;
    std::memcpy(to, p, count * size_t(size));
    return count;
}
uint32_t Ide::io_write_block(uint16_t port, const uint8_t* from, uint32_t count, int size) {
    uint8_t* const p = data_block(port, true, count, size);
    if (!p) return 0;
    std::memcpy(p, from, count * size_t(size));
    return count;
}

// The guest has moved the whole block.
void Ide::data_done(int n) {
    Channel& c = ch_[n];
    Drive& d = c.selected();
    switch (c.phase) {
        case Phase::Reading:
            if (c.left) start(n, Phase::Reading, kPerSector * std::min(c.block, c.left));
            else { c.phase = Phase::Idle; d.status = kIdle; }
            break;
        case Phase::Writing: start(n, Phase::Writing, kPerSector * (c.end / 512) + kSeek / 4); break;
        case Phase::Packet: start(n, Phase::Packet, 20 * kMicrosecond); break;
        case Phase::PacketData:
            if (c.end < c.total) start(n, Phase::PacketData, 20 * kMicrosecond);
            else packet_finish(n);
            break;
        default: break;
    }
}

// --- bus-master DMA

void Ide::start_dma(int n) {
    Channel& c = ch_[n];
    if (c.phase == Phase::DmaRead || c.phase == Phase::DmaWrite) start(n, c.phase, kSeek + kPerSector * c.left);
    else if (c.phase == Phase::DmaPacket) start(n, c.phase, kCdSeek + kPerSector * (c.total / 512));
}

// Moves c.total bytes between the buffer and the memory areas listed in the guest's table.
bool Ide::dma(int n, bool to_memory) {
    Channel& c = ch_[n];
    size_t done = 0;
    uint32_t entry = c.bm_table;
    bool last = false;
    while (done < c.total && !last) {
        uint32_t area[2];
        m_.dma_read(entry, area, 8);
        entry += 8;
        last = area[1] >> 31;
        const size_t length = area[1] & 0xFFFE ? area[1] & 0xFFFE : 0x10000, k = std::min(length, c.total - done);
        if (to_memory) m_.cpu.dma_write(area[0] & ~1u, c.buffer.data() + done, k);
        else m_.dma_read(area[0] & ~1u, c.buffer.data() + done, k);
        done += k;
        if (done == c.total && k == length && last) c.bm_status &= uint8_t(~1);
    }
    if (last) c.bm_status &= uint8_t(~1);
    if (done < c.total) c.bm_status |= 2;
    return done == c.total;
}

// --- IDENTIFY

void Ide::identify_disk(int n) {
    Channel& c = ch_[n];
    const Drive& d = c.selected();
    uint8_t* p = c.buffer.data();
    std::memset(p, 0, 512);
    const uint64_t sectors = d.disk->size() / 512;
    const uint32_t lba = uint32_t(std::min<uint64_t>(sectors, 0x0FFFFFFF));
    const uint32_t cylinders = uint32_t(std::min<uint64_t>(sectors / (16 * 63), 16383)), chs = d.cylinders * d.heads * d.sectors;
    put16(p, 0, 0x0040);
    put16(p, 1, cylinders);
    put16(p, 3, 16);
    put16(p, 6, 63);
    put_text(p, 10, 20, n * 2 + c.control_select ? "EMU00002" : "EMU00001");
    put_text(p, 23, 8, "1.0");
    put_text(p, 27, 40, "EMU386 HARDDISK");
    put16(p, 47, 0x8000 | kMaxMultiple);
    put16(p, 48, 1);
    put16(p, 49, 0x0B00);  // LBA, DMA, IORDY
    put16(p, 51, 0x0200);
    put16(p, 53, 7);
    put16(p, 54, d.cylinders);
    put16(p, 55, d.heads);
    put16(p, 56, d.sectors);
    put16(p, 57, chs);
    put16(p, 58, chs >> 16);
    if (d.multiple) put16(p, 59, 0x100u | d.multiple);
    put16(p, 60, lba);
    put16(p, 61, lba >> 16);
    put16(p, 63, 7u | (d.dma_mode >> 4 == 2 ? 0x100u << (d.dma_mode & 7) : 0));
    put16(p, 64, 3);
    for (int w = 65; w <= 68; w++) put16(p, w, 120);
    put16(p, 80, 0x001E);
    put16(p, 82, 0x4000);
    put16(p, 83, 0x4000);
    put16(p, 84, 0x4000);
    put16(p, 85, 0x4000);
    put16(p, 87, 0x4000);
    put16(p, 88, 7u | (d.dma_mode >> 4 == 4 ? 0x100u << (d.dma_mode & 7) : 0));
    c.at = 0;
    c.end = 512;
    c.left = 0;
    c.phase = Phase::Reading;
    c.selected().status = kIdle | DRQ;
    raise(n);
}

void Ide::identify_cd(int n) {
    Channel& c = ch_[n];
    const Drive& d = c.selected();
    uint8_t* p = c.buffer.data();
    std::memset(p, 0, 512);
    put16(p, 0, 0x8580);  // removable CD drive, 12-byte commands
    put_text(p, 10, 20, "EMU00003");
    put_text(p, 23, 8, "1.0");
    put_text(p, 27, 40, "EMU386 CD-ROM");
    put16(p, 48, 1);
    put16(p, 49, 0x0B00);
    put16(p, 53, 6);
    put16(p, 63, 7u | (d.dma_mode >> 4 == 2 ? 0x100u << (d.dma_mode & 7) : 0));
    put16(p, 64, 3);
    for (int w = 65; w <= 68; w++) put16(p, w, 120);
    put16(p, 80, 0x001E);
    put16(p, 88, 7u | (d.dma_mode >> 4 == 4 ? 0x100u << (d.dma_mode & 7) : 0));
    c.at = 0;
    c.end = 512;
    c.left = 0;
    c.phase = Phase::Reading;
    c.selected().status = kIdle | DRQ;
    raise(n);
}

// --- CD commands

void Ide::packet_finish(int n) {
    Drive& d = ch_[n].selected();
    d.count = 3;  // "command complete"
    finish(n);
    d.sense = d.sense_code = 0;
}

void Ide::packet_fail(int n, uint8_t sense, uint8_t code) {
    Drive& d = ch_[n].selected();
    d.count = 3;
    finish(n, uint8_t(sense << 4 | E_ABORT));
    d.sense = sense;
    d.sense_code = code;
}

// The reply is in the buffer, c.total bytes long; the guest asked for at most `limit`.
void Ide::packet_reply(int n, size_t limit) {
    Channel& c = ch_[n];
    c.total = std::min(c.total, limit);
    if (!c.total) { packet_finish(n); return; }
    c.end = 0;
    if (c.selected().feature & 1) {
        c.phase = Phase::DmaPacket;
        c.selected().status = kIdle | DRQ;
        if (c.bm_status & 1) start_dma(n);
        return;
    }
    packet_chunk(n);
}

void Ide::packet_chunk(int n) {
    Channel& c = ch_[n];
    Drive& d = c.selected();
    c.phase = Phase::PacketData;
    c.at = c.end;
    size_t size = std::min<size_t>(c.total - c.at, c.packet_limit);
    if (size < c.total - c.at) size &= ~size_t(1);
    c.end = c.at + size;
    d.lba[1] = uint8_t(size);
    d.lba[2] = uint8_t(size >> 8);
    d.count = 2;  // "data for you"
    d.status = kIdle | DRQ;
    raise(n);
}

void Ide::packet(int n) {
    Channel& c = ch_[n];
    Drive& d = c.selected();
    uint8_t cmd[12];
    std::memcpy(cmd, c.buffer.data(), 12);
    uint8_t* p = c.buffer.data();
    const uint32_t blocks = d.disk ? uint32_t(d.disk->size() / kCdSector) : 0;
    const uint32_t limit16 = uint32_t(cmd[7]) << 8 | cmd[8];

    if (d.changed && cmd[0] != 0x12 && cmd[0] != 0x03) {
        d.changed = false;
        if (d.disk) { packet_fail(n, 6, 0x28); return; }  // unit attention: medium may have changed
    }
    auto needs_disc = [&] { if (!d.disk) packet_fail(n, 2, 0x3A); return d.disk != nullptr; };
    auto reply = [&](size_t size, size_t limit) { c.total = size; packet_reply(n, limit); };
    switch (cmd[0]) {
        case 0x00: if (needs_disc()) packet_finish(n); return;             // TEST UNIT READY
        case 0x03: {                                                       // REQUEST SENSE
            std::memset(p, 0, 18);
            p[0] = 0x70;
            p[2] = d.sense;
            p[7] = 10;
            p[12] = d.sense_code;
            d.sense = d.sense_code = 0;
            reply(18, cmd[4]);
            return;
        }
        case 0x12:                                                         // INQUIRY
            std::memset(p, 0, 36);
            p[0] = 5;
            p[1] = 0x80;
            p[3] = 0x21;
            p[4] = 31;
            std::memcpy(p + 8, "EMU386  CD-ROM          1.0 ", 28);
            reply(36, cmd[4]);
            return;
        case 0x1B:                                                         // START STOP UNIT
        case 0x1E: case 0xBB: packet_finish(n); return;                    // PREVENT REMOVAL, SET SPEED
        case 0x2B: if (needs_disc()) packet_finish(n); return;             // SEEK
        case 0x25:                                                         // READ CAPACITY
            if (!needs_disc()) return;
            put_big32(p, blocks - 1);
            put_big32(p + 4, kCdSector);
            reply(8, 8);
            return;
        case 0x28: case 0xA8: case 0xBE: {                                 // READ(10), READ(12), READ CD
            if (!needs_disc()) return;
            const uint32_t from = big32(cmd + 2);
            const uint32_t count = cmd[0] == 0x28 ? limit16 : cmd[0] == 0xA8 ? big32(cmd + 6) : big32(cmd + 5) & 0xFFFFFF;
            if (cmd[0] == 0xBE && (cmd[9] & 0xF8) != 0x10) {
                if (!(cmd[9] & 0xF8)) { packet_finish(n); return; }
                packet_fail(n, 5, 0x24);
                return;
            }
            if (!count) { packet_finish(n); return; }
            if (from >= blocks || count > blocks - from) { packet_fail(n, 5, 0x21); return; }
            c.total = size_t(count) * kCdSector;
            if (c.total > c.buffer.size()) c.buffer.resize(c.total);
            if (!d.disk->read(uint64_t(from) * kCdSector, c.buffer.data(), c.total)) { packet_fail(n, 3, 0x11); return; }
            read_ += c.total / 512;
            packet_reply(n, c.total);
            return;
        }
        case 0x43: {                                                       // READ TOC
            if (!needs_disc()) return;
            const bool msf = cmd[1] & 2;
            const int format = cmd[2] & 15 ? cmd[2] & 15 : cmd[9] >> 6;
            auto where = [&](uint8_t* q, uint32_t lba) { if (msf) put_msf(q, lba); else put_big32(q, lba); };
            std::memset(p, 0, 64);
            size_t size;
            if (format == 0) {
                if (cmd[6] > 1 && cmd[6] != 0xAA) { packet_fail(n, 5, 0x24); return; }
                p[2] = p[3] = 1;
                size = 4;
                if (cmd[6] <= 1) { p[size + 1] = 0x14; p[size + 2] = 1; where(p + size + 4, 0); size += 8; }
                p[size + 1] = 0x14;
                p[size + 2] = 0xAA;
                where(p + size + 4, blocks);
                size += 8;
            } else if (format == 1) {
                p[2] = p[3] = 1;
                p[5] = 0x14;
                p[6] = 1;
                where(p + 8, 0);
                size = 12;
            } else {
                packet_fail(n, 5, 0x24);
                return;
            }
            p[1] = uint8_t(size - 2);
            reply(size, limit16);
            return;
        }
        case 0x42: {                                                       // READ SUB-CHANNEL
            if (!needs_disc()) return;
            std::memset(p, 0, 16);
            p[1] = 0x15;  // no audio playing
            if (cmd[2] & 0x40 && cmd[3] == 1) { p[3] = 12; p[4] = 1; p[5] = 0x14; p[6] = p[7] = 1; }
            reply(p[3] ? 16 : 4, limit16);
            return;
        }
        case 0x1A: case 0x5A: {                                            // MODE SENSE(6) and (10)
            const int header = cmd[0] == 0x1A ? 4 : 8, code = cmd[2] & 0x3F;
            std::memset(p, 0, 64);
            size_t size = size_t(header);
            if (code == 1 || code == 0x3F) { p[size] = 1; p[size + 1] = 6; p[size + 3] = 5; size += 8; }
            if (code == 0x2A || code == 0x3F) {
                uint8_t* q = p + size;
                q[0] = 0x2A;
                q[1] = 18;
                q[2] = 3;                      // reads CD-R and CD-RW
                q[4] = 0x70;
                q[6] = 0x29;                   // tray that can be locked
                q[8] = q[14] = 0x15;           // speed: 5400 KB/s
                q[9] = q[15] = 0x18;
                q[13] = 0x80;
                size += 20;
            }
            if (size == size_t(header)) { packet_fail(n, 5, 0x24); return; }
            if (header == 4) { p[0] = uint8_t(size - 1); p[1] = d.disk ? 1 : 0x70; }
            else { p[1] = uint8_t(size - 2); p[2] = d.disk ? 1 : 0x70; }
            reply(size, header == 4 ? cmd[4] : limit16);
            return;
        }
        case 0x4A:                                                         // GET EVENT STATUS
            std::memset(p, 0, 8);
            p[1] = 6;
            p[2] = 4;
            p[3] = 0x10;
            p[5] = d.disk ? 2 : 0;
            reply(8, limit16);
            return;
        case 0xBD:                                                         // MECHANISM STATUS
            std::memset(p, 0, 8);
            p[5] = 1;
            reply(8, uint32_t(cmd[8]) << 8 | cmd[9]);
            return;
        default: packet_fail(n, 5, 0x20); return;                          // unknown command
    }
}

// --- save states

void Ide::state(StateIo& s) {
    s(reg, read_, written_);
    for (Channel& c : ch_) {
        for (Drive& d : c.drive) {
            Kind kind = d.kind;
            s(kind);
            s.check(kind == d.kind);
            s(d.feature, d.count, d.lba, d.select, d.status, d.error, d.multiple, d.dma_mode, d.cylinders, d.heads, d.sectors, d.sense, d.sense_code, d.changed);
        }
        s(c.control, c.interrupt, c.phase, c.sector, c.left, c.block, c.packet_limit, c.bm_command, c.bm_status, c.bm_table, c.control_select, c.timer.when);
        uint32_t at = uint32_t(c.at), end = uint32_t(c.end), total = uint32_t(c.total);
        s(at, end, total);
        const size_t used = std::max(end, total);  // `total` is not used by every kind of transfer
        s.check(at <= end && used <= 64u << 20 && c.control_select < 2 && c.phase <= Phase::DmaPacket);
        if (!s.ok) return;
        if (c.buffer.size() < used) c.buffer.resize(used);
        c.at = at;
        c.end = end;
        c.total = total;
        s.bytes(c.buffer.data(), used);
    }
    if (s.loading) map();
}

}  // namespace emu
