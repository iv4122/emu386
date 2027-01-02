// The microphone at the input of the sound card. Nothing is connected to it until connect(), and then recording gives silence.
// Nothing of it is in a saved state: a PC that goes on hears what is spoken then.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace emu {

class Microphone {
public:
    static constexpr uint32_t kRate = 48000;
    // Fills `to` with the next samples, kRate for a second of guest time. Only called while the guest records, on the machine's thread
    using Source = std::function<void(int16_t* to, size_t count)>;
    void connect(Source source) { source_ = std::move(source); rate_ = 0; }  // null: pull out the plug
    // The next samples for a card that records at `rate`, louder by `gain` / 65536 for each side. Left and right in turns
    void record(int16_t* to, size_t frames, uint32_t rate, const int32_t (&gain)[2]);
    int16_t now(uint64_t ns, const int32_t (&gain)[2]);  // what the left side hears at this moment, for a program that asks again and again

private:
    static constexpr size_t kPhases = 64;
    void tune(uint32_t rate);
    Source source_;
    uint32_t rate_ = 0;
    size_t width_ = 0;              // of the filter, which takes out what is too high for this rate
    std::vector<int32_t> filter_;   // for places between two samples, in 1/64
    std::vector<int16_t> heard_;
    uint64_t place_ = 0;            // of the next sample in heard_, in 1/rate
    uint64_t asked_ = 0;            // the last time that now() was called, and its answer
    int16_t latest_ = 0;
};

}  // namespace emu
