// What all USB devices have in common: the control endpoint 0 with the standard requests. The controller (uhci.h) hands over
// one packet after the other.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../util/state.h"

namespace emu {

class UsbDevice {
public:
    // Answers to a packet, instead of a number of bytes
    enum : int { kWait = -1 /* NAK: nothing yet, ask again */, kRefused = -2 /* STALL */, kSilent = -3 };

    virtual ~UsbDevice() = default;
    virtual const char* name() const = 0;

    void bus_reset();
    int setup(const uint8_t packet[8]);
    int in(int endpoint, uint8_t* data, int size);          // up to `size` bytes for the PC
    int out(int endpoint, const uint8_t* data, int size);   // a packet from the PC

    uint8_t address() const { return address_; }
    bool configured() const { return configuration_ != 0; }
    bool may_wake() const { return wakes_; }                // the PC wants to be woken up by this device
    std::function<void()> wake = [] {};                     // the controller's. Called when there is something new to tell
    virtual void frame() {}                                 // a millisecond has passed
    virtual void state(StateIo& s);

protected:
    struct Request {
        uint8_t type, request;
        uint16_t value, index, length;
        int code() const { return type << 8 | request; }
    };
    struct Identity {
        uint16_t product;                                   // vendor 1209h is shared by open-source projects
        const char *name, *serial;                          // null: no serial number
        uint8_t packet;                                     // largest one of endpoint 0
        uint8_t kind[3] = {};                               // class, subclass, protocol. 0: see the interfaces
    };
    UsbDevice(const Identity& identity, std::vector<uint8_t> configuration) : identity_(identity), descriptor_(std::move(configuration)) {}

    virtual void reset() = 0;                                                      // also when a configuration is chosen
    virtual bool answer(const Request& r, std::vector<uint8_t>& data) = 0;         // a request with data for the PC, or without data
    virtual bool accept(const Request& r, const std::vector<uint8_t>& data) { (void)r; (void)data; return false; }
    virtual int send(int endpoint, uint8_t* data, int size) = 0;
    virtual int receive(int endpoint, const uint8_t* data, int size) { (void)endpoint; (void)data; (void)size; return kRefused; }
    virtual void resumed(int endpoint) { (void)endpoint; }                         // the PC has ended a halt
    virtual bool choose(int interface, int setting) { (void)interface; return !setting; }  // an alternate setting
    virtual int chosen(int interface) const { (void)interface; return 0; }
    void halt(int endpoint) { halted_ |= bit(endpoint); }                          // refuse everything until the PC ends it. IN: 80h is added
    bool halted(int endpoint) const { return halted_ & bit(endpoint); }

    // For descriptors
    static std::vector<uint8_t> configuration(uint8_t attributes, const std::vector<uint8_t>& interface, uint8_t count = 1);

private:
    enum class Stage : uint8_t { Idle, ToPc, FromPc, Confirm, Refused };
    static uint32_t bit(int endpoint) { return 1u << ((endpoint & 15) | (endpoint & 0x80 ? 16 : 0)); }
    bool standard(const Request& r, std::vector<uint8_t>& data);
    bool describe(int kind, int number, std::vector<uint8_t>& data) const;

    const Identity identity_;
    const std::vector<uint8_t> descriptor_;  // of the one configuration
    uint8_t address_ = 0, new_address_ = 0, configuration_ = 0;
    bool wakes_ = false;
    uint32_t halted_ = 0;
    Stage stage_ = Stage::Idle;
    Request request_{};
    std::vector<uint8_t> data_;
    uint32_t at_ = 0;
};

}  // namespace emu
