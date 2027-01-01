#include "hid.h"

#include <algorithm>

namespace emu {
namespace {

constexpr size_t kMostWaiting = 64;
enum : int { HID = 0x21, REPORT = 0x22 };

// See "Device Class Definition for Human Interface Devices", appendix B and E
const std::vector<uint8_t> kTablet = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,                                      // a mouse
    0x09, 0x01, 0xA1, 0x00,                                                  //   a pointer
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02,  // three buttons
    0x75, 0x05, 0x95, 0x01, 0x81, 0x01,                                      //     nothing in the other five bits
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xFF, 0x7F, 0x35, 0x00, 0x46, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,  // place: X, Y
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x35, 0x00, 0x45, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,  // movement: wheel
    0xC0, 0xC0};
const std::vector<uint8_t> kKeyboard = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,                                      // a keyboard
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,  // Ctrl, Shift, Alt, Win
    0x75, 0x08, 0x95, 0x01, 0x81, 0x01,                                      //   nothing in one byte
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x75, 0x01, 0x95, 0x05, 0x91, 0x02, 0x75, 0x03, 0x95, 0x01, 0x91, 0x01,  // lights
    0x05, 0x07, 0x19, 0x00, 0x29, 0xFF, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x06, 0x81, 0x00,  // up to six keys
    0xC0};

std::vector<uint8_t> interface(bool boot, int protocol, size_t description, uint8_t packet) {
    return {9, 4, 0, 0, 1, 3, boot, uint8_t(boot ? protocol : 0), 0,
            9, HID, 0x10, 0x01, 0, 1, REPORT, uint8_t(description), uint8_t(description >> 8),
            7, 5, 0x81, 3, packet, 0, 4};  // asked every 4 ms
}

// From the scan codes 00 to 58 of a PC keyboard to the key numbers of USB
constexpr uint8_t kPlain[] = {
    0, 0x29, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2D, 0x2E, 0x2A, 0x2B,                 // Esc 1-0 - = Backspace Tab
    0x14, 0x1A, 0x08, 0x15, 0x17, 0x1C, 0x18, 0x0C, 0x12, 0x13, 0x2F, 0x30, 0x28, 0xE0, 0x04, 0x16,              // Q-P [ ] Enter Ctrl A S
    0x07, 0x09, 0x0A, 0x0B, 0x0D, 0x0E, 0x0F, 0x33, 0x34, 0x35, 0xE1, 0x31, 0x1D, 0x1B, 0x06, 0x19,              // D-L ; ' ` Shift \ Z-V
    0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0xE5, 0x55, 0xE2, 0x2C, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E,              // B-M , . / Shift * Alt Space Caps F1-F5
    0x3F, 0x40, 0x41, 0x42, 0x43, 0x53, 0x47, 0x5F, 0x60, 0x61, 0x56, 0x5C, 0x5D, 0x5E, 0x57, 0x59,              // F6-F10 Num Scroll 7-9 - 4-6 + 1
    0x5A, 0x5B, 0x62, 0x63, 0, 0, 0x64, 0x44, 0x45};                                                             // 2 3 0 . < F11 F12
struct Extended { uint8_t code, key; };
constexpr Extended kExtended[] = {  // after E0
    {0x1C, 0x58}, {0x1D, 0xE4}, {0x35, 0x54}, {0x37, 0x46}, {0x38, 0xE6}, {0x47, 0x4A}, {0x48, 0x52}, {0x49, 0x4B}, {0x4B, 0x50}, {0x4D, 0x4F}, {0x4F, 0x4D},
    {0x50, 0x51}, {0x51, 0x4E}, {0x52, 0x49}, {0x53, 0x4C}, {0x5B, 0xE3}, {0x5C, 0xE7}, {0x5D, 0x65}};
uint8_t key_number(uint16_t code) {
    if (code == 0xE11D) return 0x48;  // Pause
    if (code < sizeof kPlain) return kPlain[code];
    if (code >> 8 == 0xE0)
        for (const Extended& e : kExtended)
            if (e.code == (code & 0xFF)) return e.key;
    return 0;
}

}  // namespace

// --- what both have in common

UsbHid::UsbHid(const Identity& identity, bool boot, int protocol, std::vector<uint8_t> description, uint8_t size)
    : UsbDevice(identity, configuration(0x20, interface(boot, protocol, description.size(), size))), description_(std::move(description)), size_(size), boot_(boot) {}

void UsbHid::reset() {
    waiting_.clear();
    protocol_ = 1;
    idle_ = lights_ = 0;
    quiet_ = 0;
    unasked_ = 1000;
}

bool UsbHid::answer(const Request& r, std::vector<uint8_t>& d) {
    switch (r.code()) {
        case 0x8106:
            if (r.value >> 8 == REPORT) d = description_;
            else if (r.value >> 8 == HID) d = {9, HID, 0x10, 0x01, 0, 1, REPORT, uint8_t(description_.size()), uint8_t(description_.size() >> 8)};
            else return false;
            return true;
        case 0xA101: d.assign(now_.begin(), now_.begin() + size_); return r.value >> 8 == 1;  // GET_REPORT
        case 0xA102: d = {idle_}; return true;
        case 0xA103: d = {protocol_}; return boot_;
        case 0x210A: idle_ = uint8_t(r.value >> 8); quiet_ = 0; return true;
        case 0x210B: protocol_ = r.value & 1; return boot_;
        default: return false;
    }
}

bool UsbHid::accept(const Request& r, const std::vector<uint8_t>& d) {
    if (r.code() != 0x2109 || r.value >> 8 != 2) return false;  // SET_REPORT: the lights
    lights_ = d[0];
    return true;
}

int UsbHid::send(int endpoint, uint8_t* to, int size) {
    if (endpoint != 1) return kSilent;
    unasked_ = 0;
    if (waiting_.empty()) return kWait;
    const int n = std::min<int>(size, size_);
    std::copy_n(waiting_.front().begin(), n, to);
    waiting_.pop_front();
    quiet_ = 0;
    return n;
}

void UsbHid::tell(const Report& r) {
    now_ = r;
    if (!configured()) return;
    if (waiting_.size() == kMostWaiting) waiting_.pop_back();  // the last news are the important ones: nothing stays pressed
    waiting_.push_back(r);
    wake();
}

// The PC can ask for a repetition of the same news after some time. The BIOS does so for the keyboard.
void UsbHid::frame() {
    unasked_ += unasked_ < 1000;
    if (!idle_ || !configured()) return;
    if (++quiet_ < idle_ * 4u || !waiting_.empty()) return;
    quiet_ = 0;
    waiting_.push_back(now_);
}

void UsbHid::state(StateIo& s) {
    UsbDevice::state(s);
    uint32_t n = uint32_t(waiting_.size());
    s(n, protocol_, idle_, lights_, quiet_, unasked_);
    s.bytes(now_.data(), kReport);
    s.check(n <= kMostWaiting);
    if (s.loading) waiting_.resize(s.ok ? n : 0);
    for (Report& r : waiting_) s.bytes(r.data(), kReport);
}

// --- tablet

UsbTablet::UsbTablet() : UsbHid({0x0001, "Touch screen pointer", nullptr, 8}, false, 2, kTablet, 6) {}

void UsbTablet::point(int x, int y, int wheel, int buttons) {
    x = std::clamp(x, 0, kMax);
    y = std::clamp(y, 0, kMax);
    wheel = std::clamp(wheel, -127, 127);
    Report r = {now_[0], uint8_t(x), uint8_t(x >> 8), uint8_t(y), uint8_t(y >> 8), uint8_t(wheel)};
    if (wheel || !std::equal(r.begin(), r.begin() + 5, now_.begin())) {
        // Of several movements only the last one counts. But every change of a button is told, at its place.
        const size_t n = waiting_.size();
        if (n > 1 && !wheel && !waiting_[n - 1][5] && waiting_[n - 1][0] == r[0] && waiting_[n - 2][0] == r[0]) waiting_.pop_back();
        tell(r);
        now_[5] = 0;  // the wheel has only turned once
    }
    // A button changes after the movement: if both are in one report, Windows 98 presses the button at the old place.
    if (r[0] == (buttons & 7)) return;
    r[0] = uint8_t(buttons & 7);
    r[5] = 0;
    tell(r);
}

// --- keyboard

UsbKeyboard::UsbKeyboard() : UsbHid({0x0002, "Keyboard", nullptr, 8}, true, 1, kKeyboard, 8) {}

bool UsbKeyboard::key(uint16_t code, bool down) {
    const uint8_t k = key_number(code);
    const bool held = k >= 0xE0 ? modifiers_ >> (k & 7) & 1 : std::find(held_.begin(), held_.end(), k) != held_.end();
    if (!k || (!down && !held)) return false;
    if (k >= 0xE0) {
        const uint8_t m = uint8_t(1 << (k & 7));
        modifiers_ = uint8_t(down ? modifiers_ | m : modifiers_ & ~m);
    } else {
        held_.erase(std::remove(held_.begin(), held_.end(), k), held_.end());
        if (down) held_.push_back(k);
    }
    Report r{modifiers_};
    if (held_.size() > 6) std::fill(r.begin() + 2, r.end(), uint8_t(1));  // too many keys at once
    else std::copy(held_.begin(), held_.end(), r.begin() + 2);
    if (r != now_) tell(r);
    return true;
}

void UsbKeyboard::state(StateIo& s) {
    UsbHid::state(s);
    s.list(held_, 256);
    s(modifiers_);
}

}  // namespace emu
