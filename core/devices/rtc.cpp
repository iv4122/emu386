#include "../machine/machine.h"

namespace emu {
namespace {
enum { SECONDS, SECONDS_ALARM, MINUTES, MINUTES_ALARM, HOURS, HOURS_ALARM, WEEKDAY, DAY, MONTH, YEAR, REG_A, REG_B, REG_C, REG_D, CENTURY = 0x32 };
enum : uint8_t { B_24H = 2, B_BINARY = 4, B_UPDATE = 0x10, B_ALARM = 0x20, B_PERIODIC = 0x40, B_SET = 0x80, C_IRQ = 0x80 };

int64_t days_from_civil(int64_t y, int m, int d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
void civil_from_days(int64_t z, int& year, int& month, int& day) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    day = int(doy - (153 * mp + 2) / 5 + 1);
    month = int(mp < 10 ? mp + 3 : mp - 9);
    year = int(yoe + era * 400 + (month <= 2));
}
}

Rtc::Rtc(Machine& m) : m_(m), offset_(m.config.start_time) {
    m.map_io(this, 0x70, 2);
    ram_[REG_A] = 0x26;
    ram_[REG_B] = B_24H;
    ram_[REG_D] = 0x80;
    timer_.fire = [this] {
        raise();
        schedule();
    };
    m.clock.add(timer_);

    // What a BIOS setup program would have stored
    const uint32_t ram_kb = m.config.ram_mb * 1024, extended = std::min(ram_kb - 1024, 0xFFFFu);
    auto word = [&](int at, uint32_t v) { ram_[at] = uint8_t(v); ram_[at + 1] = uint8_t(v >> 8); };
    word(0x15, 640);
    word(0x17, extended);
    word(0x30, extended);
    if (ram_kb > 16384) word(0x34, (ram_kb - 16384) / 64);
    int hard_disks = 0, floppies = 0;
    for (int n = 0; n < 2; n++) {
        if (m.config.hard_disk[n]) { hard_disks |= 0xF << (4 - 4 * n); ram_[0x19 + n] = 47; }
        const int type = Floppy::drive_type(m.config.floppy[n].get(), n);
        if (type) { ram_[0x10] |= uint8_t(type << (4 - 4 * n)); floppies++; }
    }
    ram_[0x12] = uint8_t(hard_disks);
    ram_[0x14] = uint8_t(4 | (floppies ? 1 | (floppies - 1) << 6 : 0));  // PS/2 mouse, floppy drives
    uint32_t sum = 0;
    for (int n = 0x10; n < 0x2E; n++) sum += ram_[n];
    ram_[0x2E] = uint8_t(sum >> 8);
    ram_[0x2F] = uint8_t(sum);
}

void Rtc::reset() {
    ram_[REG_B] &= uint8_t(~(B_PERIODIC | B_ALARM | B_UPDATE));
    pending_ = 0;
    index_ = 0;
    m_.pic.set(8, false);
    m_.clock.cancel(timer_);
}

uint8_t Rtc::encode(int v) const { return uint8_t(ram_[REG_B] & B_BINARY ? v : v / 10 << 4 | v % 10); }
int Rtc::decode(uint8_t v) const { return ram_[REG_B] & B_BINARY ? v : (v >> 4) * 10 + (v & 15); }

uint64_t Rtc::period() const {
    int rate = ram_[REG_A] & 15;
    if (!rate) return 0;
    if (rate < 3) rate += 7;
    return kSecond * (1ull << (rate - 1)) / 32768;
}

void Rtc::load_time() {
    const int64_t t = offset_ + int64_t(m_.clock.now() / kSecond), days = t / 86400;
    const int in_day = int(t % 86400);
    int year, month, day;
    civil_from_days(days, year, month, day);
    ram_[SECONDS] = encode(in_day % 60);
    ram_[MINUTES] = encode(in_day / 60 % 60);
    const int hour = in_day / 3600;
    ram_[HOURS] = ram_[REG_B] & B_24H ? encode(hour) : uint8_t(encode((hour + 11) % 12 + 1) | (hour >= 12 ? 0x80 : 0));
    ram_[WEEKDAY] = encode(int((days + 4) % 7) + 1);
    ram_[DAY] = encode(day);
    ram_[MONTH] = encode(month);
    ram_[YEAR] = encode(year % 100);
    ram_[CENTURY] = uint8_t(year / 100 / 10 << 4 | year / 100 % 10);
}

void Rtc::store_time() {
    int hour = decode(ram_[HOURS] & 0x7F);
    if (!(ram_[REG_B] & B_24H)) hour = hour % 12 + (ram_[HOURS] & 0x80 ? 12 : 0);
    const int century = (ram_[CENTURY] >> 4) * 10 + (ram_[CENTURY] & 15);
    const int64_t days = days_from_civil(century * 100 + decode(ram_[YEAR]), decode(ram_[MONTH]), decode(ram_[DAY]));
    offset_ = days * 86400 + hour * 3600 + decode(ram_[MINUTES]) * 60 + decode(ram_[SECONDS]) - int64_t(m_.clock.now() / kSecond);
}

uint8_t Rtc::flags(uint64_t from, uint64_t to) {
    uint8_t f = 0;
    if (const uint64_t p = period(); p && to / p != from / p) f |= B_PERIODIC;
    if (ram_[REG_B] & B_SET) return f;
    uint64_t first = from / kSecond + 1;
    const uint64_t last = to / kSecond;
    if (first > last) return f;
    f |= B_UPDATE;
    auto matches = [&](int reg, int value) {
        const uint8_t a = ram_[reg];
        if ((a & 0xC0) == 0xC0) return true;  // any value
        if (reg == HOURS_ALARM && !(ram_[REG_B] & B_24H)) return decode(a & 0x7F) % 12 + (a & 0x80 ? 12 : 0) == value;
        return decode(a) == value;
    };
    if (last - first > 86400) first = last - 86400;
    for (uint64_t s = first; s <= last && !(f & B_ALARM); s++) {
        const int in_day = int((offset_ + int64_t(s)) % 86400);
        if (matches(SECONDS_ALARM, in_day % 60) && matches(MINUTES_ALARM, in_day / 60 % 60) && matches(HOURS_ALARM, in_day / 3600)) f |= B_ALARM;
    }
    return f;
}

void Rtc::raise() {
    const uint64_t now = m_.clock.now();
    pending_ |= flags(seen_, now);
    seen_ = now;
    if (pending_ & ram_[REG_B] & (B_PERIODIC | B_ALARM | B_UPDATE)) {
        pending_ |= C_IRQ;
        m_.pic.set(8, true);
    }
}

void Rtc::schedule() {
    const uint8_t b = ram_[REG_B];
    const uint64_t now = m_.clock.now();
    uint64_t next = Timer::kNever;
    if (const uint64_t p = period(); b & B_PERIODIC && p) next = (now / p + 1) * p;
    if (b & (B_ALARM | B_UPDATE) && !(b & B_SET)) next = std::min(next, (now / kSecond + 1) * kSecond);
    m_.clock.cancel(timer_);
    if (next != Timer::kNever) m_.clock.at(timer_, next);
}

uint32_t Rtc::io_read(uint16_t port, int) {
    if (!(port & 1)) return 0xFF;
    const uint8_t b = ram_[REG_B];
    switch (index_) {
        case REG_A: {
            const bool updating = !(b & B_SET) && m_.clock.now() % kSecond >= kSecond - 2228 * kMicrosecond;
            return ram_[REG_A] | (updating ? 0x80u : 0);
        }
        case REG_C: {
            const uint64_t now = m_.clock.now();
            const uint8_t v = pending_ | flags(seen_, now);
            seen_ = now;
            pending_ = 0;
            m_.pic.set(8, false);
            return v;
        }
        case SECONDS: case MINUTES: case HOURS: case WEEKDAY: case DAY: case MONTH: case YEAR: case CENTURY:
            if (!(b & B_SET)) load_time();
            break;
    }
    return ram_[index_];
}

void Rtc::io_write(uint16_t port, uint32_t value, int) {
    const uint8_t v = uint8_t(value);
    if (!(port & 1)) { index_ = v & 0x7F; return; }  // bit 7 blocks NMI, which nothing here raises
    switch (index_) {
        case REG_A: ram_[REG_A] = v & 0x7F; schedule(); return;
        case REG_B: {
            const uint8_t old = ram_[REG_B];
            if (v & B_SET && !(old & B_SET)) load_time();
            ram_[REG_B] = v;
            if (old & B_SET && !(v & B_SET)) store_time();
            raise();
            schedule();
            return;
        }
        case REG_C: case REG_D: return;
        case SECONDS: case MINUTES: case HOURS: case WEEKDAY: case DAY: case MONTH: case YEAR: case CENTURY:
            if (ram_[REG_B] & B_SET) { ram_[index_] = v; return; }
            load_time();
            ram_[index_] = v;
            store_time();
            return;
        default: ram_[index_] = v;
    }
}

// --- save states

void Rtc::state(StateIo& s) {
    s(ram_, index_, pending_, offset_, seen_, timer_.when);
    s.check(index_ < sizeof ram_);
}

}  // namespace emu
