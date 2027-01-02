#include "device.h"

#include <algorithm>

namespace emu {
namespace {
constexpr uint16_t kVendor = 0x1209;
enum : int { DEVICE = 1, CONFIGURATION = 2, STRING = 3 };  // kinds of descriptors
}

void UsbDevice::bus_reset() {
    address_ = new_address_ = configuration_ = 0;
    wakes_ = false;
    halted_ = 0;
    stage_ = Stage::Idle;
    data_.clear();
    at_ = 0;
    reset();
}

std::vector<uint8_t> UsbDevice::configuration(uint8_t attributes, const std::vector<uint8_t>& interface, uint8_t count) {
    const size_t size = 9 + interface.size();
    std::vector<uint8_t> c = {9, CONFIGURATION, uint8_t(size), uint8_t(size >> 8), count, 1, 0, uint8_t(0x80 | attributes), 50};  // 100 mA
    c.insert(c.end(), interface.begin(), interface.end());
    return c;
}

// --- control transfers: SETUP, then data in one direction, then an empty packet in the other one

int UsbDevice::setup(const uint8_t p[8]) {
    request_ = {p[0], p[1], uint16_t(p[2] | p[3] << 8), uint16_t(p[4] | p[5] << 8), uint16_t(p[6] | p[7] << 8)};
    data_.clear();
    at_ = 0;
    const bool to_pc = p[0] & 0x80;
    if (!to_pc && request_.length) { stage_ = Stage::FromPc; return 8; }
    const bool ok = (p[0] & 0x60 ? answer(request_, data_) : standard(request_, data_));
    if (data_.size() > request_.length) data_.resize(request_.length);
    stage_ = !ok ? Stage::Refused : to_pc ? Stage::ToPc : Stage::Confirm;
    return 8;
}

int UsbDevice::in(int endpoint, uint8_t* to, int size) {
    if (endpoint) return !configuration_ ? int(kSilent) : halted(endpoint | 0x80) ? int(kRefused) : send(endpoint, to, size);
    if (stage_ == Stage::ToPc) {
        const size_t n = std::min({size_t(size), size_t(identity_.packet), data_.size() - at_});
        std::copy_n(data_.begin() + at_, n, to);
        at_ += uint32_t(n);
        return int(n);
    }
    if (stage_ != Stage::Confirm) return kRefused;
    stage_ = Stage::Idle;
    if (request_.code() == 0x0005) address_ = new_address_;  // only now, after the PC was told
    return 0;
}

int UsbDevice::out(int endpoint, const uint8_t* from, int size) {
    if (endpoint) return !configuration_ ? int(kSilent) : halted(endpoint) ? int(kRefused) : receive(endpoint, from, size);
    if (stage_ == Stage::FromPc && data_.size() < request_.length) {
        data_.insert(data_.end(), from, from + std::min<size_t>(size_t(size), request_.length - data_.size()));
        if (data_.size() == request_.length) stage_ = (request_.type & 0x60) && accept(request_, data_) ? Stage::Confirm : Stage::Refused;
        // The refusal is the answer to the next packet. This one has arrived.
        return size;
    }
    if (stage_ != Stage::ToPc) return kRefused;
    stage_ = Stage::Idle;
    return size;
}

// --- standard requests

bool UsbDevice::describe(int kind, int number, std::vector<uint8_t>& d) const {
    if (kind == DEVICE) {
        d = {18, DEVICE, 0x10, 0x01, identity_.kind[0], identity_.kind[1], identity_.kind[2], identity_.packet, uint8_t(kVendor), uint8_t(kVendor >> 8), uint8_t(identity_.product), uint8_t(identity_.product >> 8),
             0x00, 0x01, 1, 2, uint8_t(identity_.serial ? 3 : 0), 1};
    } else if (kind == CONFIGURATION && number == 0) {
        d = descriptor_;
    } else if (kind == STRING && number == 0) {
        d = {4, STRING, 0x09, 0x04};  // English
    } else if (const char* const text[] = {"emu386", identity_.name, identity_.serial}; kind == STRING && number <= 3 && text[number - 1]) {
        d = {0, STRING};
        for (const char* c = text[number - 1]; *c; c++) { d.push_back(uint8_t(*c)); d.push_back(0); }
        d[0] = uint8_t(d.size());
    } else {
        return false;
    }
    return true;
}

bool UsbDevice::standard(const Request& r, std::vector<uint8_t>& d) {
    const int endpoint = r.index & 0x8F;
    switch (r.code()) {
        case 0x8000: d = {uint8_t(wakes_ ? 2 : 0), 0}; return true;                       // GET_STATUS
        case 0x8100: d = {0, 0}; return configured();
        case 0x8200: d = {uint8_t(halted(endpoint)), 0}; return true;
        case 0x0003: case 0x0001:                                                         // SET_FEATURE, CLEAR_FEATURE
            if (r.value != 1) return false;
            wakes_ = r.request == 3;
            return true;
        case 0x0203: if (r.value == 0) halt(endpoint); return r.value == 0;
        case 0x0201:
            if (r.value != 0) return false;
            halted_ &= ~bit(endpoint);
            resumed(endpoint);
            return true;
        case 0x0005: new_address_ = r.value & 0x7F; return true;                          // SET_ADDRESS
        case 0x8006: return describe(r.value >> 8, r.value & 0xFF, d);                    // GET_DESCRIPTOR
        case 0x8106: return answer(r, d);
        case 0x8008: d = {configuration_}; return true;                                   // GET_CONFIGURATION
        case 0x0009:                                                                      // SET_CONFIGURATION
            if (r.value > 1) return false;
            configuration_ = uint8_t(r.value);
            halted_ = 0;
            reset();
            return true;
        case 0x810A: d = {uint8_t(chosen(r.index))}; return configured();                                       // GET_INTERFACE
        case 0x010B: return configured() && choose(r.index, r.value);                                // SET_INTERFACE
        default: return false;
    }
}

void UsbDevice::state(StateIo& s) {
    s(address_, new_address_, configuration_, wakes_, halted_, stage_);
    s(request_.type, request_.request, request_.value, request_.index, request_.length, at_);
    s.list(data_);
    s.check(at_ <= data_.size());
}

}  // namespace emu
