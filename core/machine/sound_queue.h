// Between the machine, which makes sound in its own time, and the loudspeaker, which needs it in real time. Keeps a small
// reserve, and plays up to 1% faster or slower to hold it: the two clocks are never exactly equal.
// push() belongs to the machine's thread, pull() to the thread of the loudspeaker. Neither ever waits.
// Another one of them brings the sound of the phone's microphone to the machine, with the two sides exchanged.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace emu {

class SoundQueue {
public:
    static constexpr uint32_t kRate = 48000;
    // Left and right in turns. True: there is something to hear, but nobody pulls. Please start to.
    bool push(const int16_t* samples, size_t frames);
    // Always fills `out`. False: it has been silent for some seconds, and pulling can end until push() asks for it.
    bool pull(int16_t* out, size_t frames);
    void pulling(bool on) { pulling_ = on; }
    void forget() { read_ = written_.load(); playing_ = in_gap_ = false; }  // what has not been pulled yet. On the thread that pulls

    uint32_t gaps() const { return gaps_; }        // how often there was nothing left to play
    uint32_t missing_ms() const { return uint32_t(missing_ * 1000 / kRate); }  // how long all gaps together were
    uint32_t reserve_ms() const { return uint32_t((written_ - read_) * 1000 / kRate); }

private:
    static constexpr uint32_t kSize = 1 << 15;     // 0.7 s
    static constexpr uint32_t kFewest = kRate * 40 / 1000, kMost = kRate * 150 / 1000, kTooMuch = kRate * 120 / 1000;
    static constexpr uint32_t kSilentEnd = 4 * kRate;
    int16_t ring_[kSize][2] = {};
    std::atomic<uint64_t> written_ = 0, read_ = 0, loud_until_ = 0;
    std::atomic<bool> pulling_ = false;
    std::atomic<uint32_t> gaps_ = 0;
    std::atomic<uint64_t> missing_ = 0;
    // Only for pull():
    bool playing_ = false;
    double part_ = 0, average_ = 0;                // position between two samples; reserve of the last moments
    float last_[2] = {}, rest_[2] = {};            // what was played last; a jump that is fading away, instead of a click
    uint32_t wanted_ = kFewest, silent_ = 0, good_ = 0;
    bool in_gap_ = false;
};

}  // namespace emu
