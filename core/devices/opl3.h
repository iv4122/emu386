// Yamaha YMF262 (OPL3), the FM synthesizer of Sound Blaster cards: 36 operators in 18 channels, stereo, rhythm mode.
// The registers of the older OPL2 and AdLib cards are a part of it.
#pragma once
#include <cstdint>

#include "../util/state.h"

namespace emu {

class Opl3 {
public:
    static constexpr uint32_t kRate = 49716;  // samples per second: 14.318 MHz / 288
    Opl3() { reset(); }
    void reset();
    void write(int index, uint8_t v);  // 000-0FF: first set of registers, 100-1FF: second
    void sample(int32_t& left, int32_t& right);
    bool silent() const { return !sounding_; }
    void state(StateIo& s);

private:
    enum Stage : uint8_t { OFF, ATTACK, DECAY, SUSTAIN, RELEASE };
    struct Operator {
        uint8_t flags = 0;                       // register 20: tremolo, vibrato, sustain, key scale rate, multiplier
        uint8_t scale_level = 0, level = 0;      // register 40
        uint8_t attack = 0, decay = 0, sustain = 0, release = 0;
        uint8_t wave = 0;
        uint8_t stage = OFF, keys = 0;           // keys: 1 = key of the channel, 2 = rhythm
        uint16_t volume = 511;                   // attenuation in steps of 0.1875 dB
        uint32_t phase = 0;                      // 10 bits, and 9 bits behind the point
        int16_t out = 0, before = 0;             // the last two samples
    };
    struct Channel {
        uint16_t frequency = 0;
        uint8_t block = 0, feedback = 0, output = 3;
        bool add = false;                        // connection: both operators are heard
    };

    Operator& op(int channel, int second) { return ops_[channel * 2 + second]; }
    void key(Operator& o, uint8_t which, bool on);
    void keys(int channel, bool on);
    void rhythm_keys();
    bool four(int channel) const;                // is it the first channel of a voice with four operators?
    void envelope(Operator& o, const Channel& c);
    void advance(Operator& o, const Channel& c);
    int run(Operator& o, const Channel& c, int modulation) { return run_at(o, c, int(o.phase >> 9) + modulation); }
    int run_at(Operator& o, const Channel& c, int position);
    void count();

    Operator ops_[36];
    Channel channels_[18];
    uint64_t samples_ = 0;
    uint32_t noise_ = 1;
    bool sounding_ = false;
    bool opl3_ = false, split_ = false, deep_tremolo_ = false, deep_vibrato_ = false;
    uint8_t rhythm_ = 0;                         // register BD, bits 5-0
    uint8_t fours_ = 0;                          // register 104
};

}  // namespace emu
