#include "camera.h"

#include <algorithm>

namespace emu {
namespace {
constexpr int kPackets[] = {0, 256, 512, 768, 1023};  // for each setting
constexpr int kHead = 2;                              // bytes in front of each part of a picture
constexpr UsbCamera::Mode kModes[] = {
    {1, 320, 240, 30}, {1, 640, 480, 30}, {1, 160, 120, 30},
    {2, 320, 240, 5}, {2, 160, 120, 15}, {2, 176, 144, 15}, {2, 640, 480, 1}};
constexpr uint32_t kSecond100ns = 10000000;
constexpr int kSpeeds[] = {30, 25, 20, 15, 10, 5, 1};  // pictures per second

int frames(int format) { return int(std::count_if(std::begin(kModes), std::end(kModes), [&](const auto& m) { return m.format == format; })); }

void put(std::vector<uint8_t>& d, uint32_t v, int bytes) { for (; bytes--; v >>= 8) d.push_back(uint8_t(v)); }

std::vector<uint8_t> interfaces() {
    enum : uint8_t { INTERFACE = 4, ENDPOINT = 5, GROUP = 11, CLASS = 0x24, VIDEO = 0x0E };
    std::vector<uint8_t> formats;
    for (int format : {1, 2}) {
        if (format == 1) formats.insert(formats.end(), {11, CLASS, 6, 1, uint8_t(frames(1)), 0, 1, 0, 0, 0, 0});
        else formats.insert(formats.end(), {27, CLASS, 4, 2, uint8_t(frames(2)), 'Y', 'U', 'Y', '2', 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71, 16, 1, 0, 0, 0, 0});
        uint8_t number = 0;
        for (const auto& m : kModes) {
            if (m.format != format) continue;
            const uint32_t bytes = uint32_t(m.width * m.height * 2);
            std::vector<uint8_t> intervals;
            for (int speed : kSpeeds) if (speed <= m.fastest) put(intervals, kSecond100ns / uint32_t(speed), 4);
            std::vector<uint8_t> d = {uint8_t(26 + intervals.size()), CLASS, uint8_t(format == 1 ? 7 : 5), ++number, 0};
            put(d, uint32_t(m.width), 2);
            put(d, uint32_t(m.height), 2);
            put(d, bytes * 8, 4);                                 // bits per second, at least and at most
            put(d, bytes * 8 * uint32_t(m.fastest), 4);
            put(d, bytes, 4);
            put(d, kSecond100ns / uint32_t(std::min(m.fastest, 15)), 4);
            d.push_back(uint8_t(intervals.size() / 4));
            d.insert(d.end(), intervals.begin(), intervals.end());
            formats.insert(formats.end(), d.begin(), d.end());
        }
        formats.insert(formats.end(), {6, CLASS, 13, 1, 1, 4});   // colors as in television
    }
    std::vector<uint8_t> d = {
        8, GROUP, 0, 2, VIDEO, 3, 0, 2,                           // both interfaces are one thing
        9, INTERFACE, 0, 0, 0, VIDEO, 1, 0, 2,                    // control
        13, CLASS, 1, 0x00, 0x01, 13 + 17 + 9, 0, 0x80, 0x8D, 0x5B, 0x00, 1, 1,  // 6 MHz
        17, CLASS, 2, 1, 0x01, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0,             // 1: a camera, without lens or other controls
        9, CLASS, 3, 2, 0x01, 0x01, 0, 1, 0,                      // 2: from there to USB
        9, INTERFACE, 1, 0, 0, VIDEO, 2, 0, 0,                    // pictures
        15, CLASS, 1, 2};
    put(d, uint32_t(15 + formats.size()), 2);
    d.insert(d.end(), {0x81, 0, 2, 1, 0, 0, 1, 0, 0});
    d.insert(d.end(), formats.begin(), formats.end());
    for (size_t n = 1; n < std::size(kPackets); n++)
        d.insert(d.end(), {9, INTERFACE, 1, uint8_t(n), 1, VIDEO, 2, 0, 0, 7, ENDPOINT, 0x81, 5, uint8_t(kPackets[n]), uint8_t(kPackets[n] >> 8), 1});
    return d;
}
}  // namespace

UsbCamera::UsbCamera(const Source& source) : UsbDevice({0x0004, "USB camera", nullptr, 64, {0xEF, 2, 1}}, configuration(0, interfaces(), 2)), source_(source) {}

void UsbCamera::reset() {
    asked_ = chosen_ = normal({});
    setting_ = 0;
    odd_ = false;
    picture_.clear();
    at_ = 0;
}

const UsbCamera::Mode& UsbCamera::mode_of(const Choice& c) {
    int n = 0;
    for (const Mode& m : kModes) if (m.format == c.format && ++n == c.frame) return m;
    return kModes[0];
}

// The nearest thing that this camera can do
UsbCamera::Choice UsbCamera::normal(Choice c) {
    c.format = std::clamp<uint8_t>(c.format, 1, 2);
    if (!c.frame || c.frame > frames(c.format)) c.frame = 1;
    const Mode& m = mode_of(c);
    if (!c.interval) c.interval = kSecond100ns / uint32_t(std::min(m.fastest, 15));
    c.interval = std::clamp(c.interval, kSecond100ns / uint32_t(m.fastest), kSecond100ns);
    return c;
}

// --- the PC and the camera agree on a format: the PC proposes one, looks at what the camera makes of it, and decides

std::vector<uint8_t> UsbCamera::describe(const Choice& c) const {
    const Mode& m = mode_of(c);
    std::vector<uint8_t> d = {1, 0, c.format, c.frame};
    put(d, c.interval, 4);
    d.insert(d.end(), 10, 0);
    put(d, uint32_t(m.width * m.height * 2), 4);
    put(d, uint32_t(kPackets[std::size(kPackets) - 1]), 4);
    return d;
}

bool UsbCamera::answer(const Request& r, std::vector<uint8_t>& d) {
    enum : uint8_t { CURRENT = 0x81, LEAST = 0x82, MOST = 0x83, STEP = 0x84, LENGTH = 0x85, ABILITIES = 0x86, FIRST = 0x87 };
    const int what = r.value >> 8;
    if (r.type != 0xA1 || r.index != 1 || (what != 1 && what != 2)) return false;  // all other controls are missing
    switch (r.request) {
        case CURRENT: case LEAST: case MOST: d = describe(what == 1 ? asked_ : chosen_); return true;
        case FIRST: d = describe(normal({})); return true;
        case LENGTH: d = {26, 0}; return true;
        case ABILITIES: d = {3}; return true;
        default: return false;
    }
}

bool UsbCamera::accept(const Request& r, const std::vector<uint8_t>& d) {
    const int what = r.value >> 8;
    if (r.code() != 0x2101 || r.index != 1 || (what != 1 && what != 2) || d.size() < 8) return false;
    (what == 1 ? asked_ : chosen_) = normal({d[2], d[3], uint32_t(d[4] | d[5] << 8 | d[6] << 16) | uint32_t(d[7]) << 24});
    return true;
}

bool UsbCamera::choose(int interface, int setting) {
    if (interface != 1) return interface == 0 && setting == 0;
    if (setting >= int(std::size(kPackets))) return false;
    setting_ = uint8_t(setting);
    picture_.clear();
    at_ = 0;
    last_ = time_ - 1000;
    return true;
}

// --- pictures

void UsbCamera::next_picture() {
    const Mode& m = mode();
    const uint32_t wait = chosen_.interval / 10000;
    if (time_ - last_ < wait) return;
    const Wish wish{m.format == 1, m.width, m.height, int(wait), pictures_};
    if (!source_) picture_ = encode(wish, {m.width, m.height, std::vector<uint8_t>(size_t(m.width * m.height) * 2, 128)});  // grey
    else if (!source_(wish, picture_)) return picture_.clear();
    last_ = time_ - last_ < 2 * wait ? last_ + wait : time_;  // a little late doesn't make the next one late too
    at_ = 0;
}

// The last part of a picture has a mark, and a bit that changes tells where the next one begins.
int UsbCamera::send(int endpoint, uint8_t* to, int size) {
    if (endpoint != 1 || !setting_) return kSilent;
    size = std::min(size, kPackets[setting_]);
    if (picture_.empty()) next_picture();
    if (picture_.empty() || size <= kHead) return 0;
    const uint32_t n = std::min(uint32_t(size - kHead), uint32_t(picture_.size()) - at_);
    std::copy_n(picture_.begin() + at_, n, to + kHead);
    at_ += n;
    const bool over = at_ == picture_.size();
    to[0] = kHead;
    to[1] = uint8_t(0x80 | (over ? 2 : 0) | (odd_ ? 1 : 0));
    if (over) {
        picture_.clear();
        at_ = 0;
        odd_ = !odd_;
        pictures_++;
    }
    return int(n) + kHead;
}

void UsbCamera::state(StateIo& s) {
    UsbDevice::state(s);
    for (Choice* c : {&asked_, &chosen_}) { s(c->format, c->frame, c->interval); *c = normal(*c); }
    s(setting_, time_, last_, odd_, at_, pictures_);
    s.list(picture_, 4 << 20);
    s.check(setting_ < std::size(kPackets) && (at_ < picture_.size() || (!at_ && picture_.empty())));
}

}  // namespace emu
