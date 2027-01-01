// What the PC lets you hear: the speaker and the sound card, mixed into one stereo signal.
// The sound is made in guest time, so the same program always gives the same samples, no matter how fast this device is.
#pragma once
#include <cstdint>
#include <vector>

#include "../util/state.h"

namespace emu {

class Machine;

class Audio {
public:
    static constexpr uint32_t kRate = 48000;
    static constexpr int kBlock = 256;
    explicit Audio(Machine& m) : m_(m) {}
    void update();                            // up to the present. A device calls this before it changes what is heard
    void listen(bool on);
    void skip_to_now();                       // without making the sound
    std::vector<int16_t>& samples() { return samples_; }  // left and right in turns. Whoever listens has to take them away
    void state(StateIo& s) { s(done_); samples_.clear(); }

private:
    Machine& m_;
    uint64_t done_ = 0;                       // samples since power-on
    bool listening_ = false;
    int32_t before_[2] = {}, level_[2] = {};  // filter that takes constant levels out
    std::vector<int16_t> samples_;
};

}  // namespace emu
