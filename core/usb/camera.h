// USB camera: "USB Device Class Definition for Video Devices", revision 1.0. Windows XP SP3 has a driver for these on its CD.
// The pictures go over an isochronous endpoint, about 1 MB/s, which is all that USB 1.1 can do: so mostly as JPEGs.
#pragma once
#include <functional>

#include "../util/picture.h"
#include "device.h"

namespace emu {

class UsbCamera : public UsbDevice {
public:
    struct Mode { uint8_t format; int width, height; int fastest; };  // format 1 = JPEG, 2 = YUY2. fastest: pictures per second
    struct Wish { bool jpeg; int width, height, ms; uint32_t number; };  // ms: until the next picture. number: how many there were before
    // Gives the next picture, if there is a new one, see encode(). Asked every millisecond while the PC wants pictures, and only then
    using Source = std::function<bool(const Wish& wish, std::vector<uint8_t>& data)>;
    static std::vector<uint8_t> encode(const Wish& wish, Picture&& p, int quality = 60) { return wish.jpeg ? encode_jpeg(p, quality) : std::move(p.data); }
    static size_t most(const Wish& wish) { return size_t(wish.ms) * 1000; }  // bytes that reach the PC in time

    explicit UsbCamera(const Source& source);
    const char* name() const override { return "camera"; }
    const Mode* streaming() const { return setting_ ? &mode() : nullptr; }  // what the PC wants at the moment. Null: nothing
    uint32_t pictures() const { return pictures_; }
    void frame() override { time_++; }
    void state(StateIo& s) override;

private:
    void reset() override;
    bool answer(const Request& r, std::vector<uint8_t>& data) override;
    bool accept(const Request& r, const std::vector<uint8_t>& data) override;
    bool choose(int interface, int setting) override;
    int chosen(int interface) const override { return interface == 1 ? setting_ : 0; }
    int send(int endpoint, uint8_t* data, int size) override;

    struct Choice { uint8_t format = 1, frame = 1; uint32_t interval = 0; };  // the interval between two pictures in 100 ns
    static Choice normal(Choice c);
    static const Mode& mode_of(const Choice& c);
    const Mode& mode() const { return mode_of(chosen_); }
    std::vector<uint8_t> describe(const Choice& c) const;
    void next_picture();

    const Source& source_;
    Choice asked_, chosen_;
    uint8_t setting_ = 0;                // of the interface with the pictures: 0 = none, then larger and larger packets
    uint32_t time_ = 0, last_ = 0;       // ms
    bool odd_ = false;                   // changes with every picture
    std::vector<uint8_t> picture_;       // what is sent at the moment
    uint32_t at_ = 0, pictures_ = 0;
};

}  // namespace emu
