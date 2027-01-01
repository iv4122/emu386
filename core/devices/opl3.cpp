// The chip calculates with logarithms: a sine is a table of attenuations, volumes are added, and one more table turns the
// sum into a sample. Everything here is whole numbers, as in the chip.
#include "opl3.h"

#include <algorithm>
#include <cmath>

namespace emu {
namespace {

struct Tables {
    uint16_t sine[256];   // attenuation of the first quarter of a sine, 256 = 6 dB
    uint16_t power[256];  // 2^(1 - n / 256) as the 11 bits before the shift
    Tables() {
        for (int n = 0; n < 256; n++) {
            sine[n] = uint16_t(std::lround(-std::log2(std::sin((n + 0.5) * M_PI / 512)) * 256));
            power[n] = uint16_t(std::lround(std::exp2((255 - n) / 256.0) * 1024));
        }
    }
};
const Tables kTables;
constexpr uint16_t kSilent = 0x1000;

// Position in the wave (0-1023) -> attenuation; `negative`: the sample is below zero
uint32_t wave(int shape, uint32_t at, bool& negative) {
    at &= 1023;
    const auto sine = [](uint32_t a) { return uint32_t(kTables.sine[a & 256 ? ~a & 255 : a & 255]); };
    negative = false;
    switch (shape) {
        default: negative = at & 512; return sine(at);
        case 1: return at & 512 ? kSilent : sine(at);
        case 2: return sine(at);
        case 3: return at & 256 ? kSilent : sine(at);
        case 4: if (at & 512) return kSilent; negative = at & 256; return sine(at * 2);
        case 5: return at & 512 ? kSilent : sine(at * 2);
        case 6: negative = at & 512; return 0;
        case 7: negative = at & 512; return (negative ? ~at & 511 : at) << 3;
    }
}

constexpr uint8_t kMultiply[16] = {1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30};  // in halves
constexpr uint8_t kScale[16] = {0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64};  // higher notes are softer
constexpr uint8_t kScaleShift[4] = {8, 1, 2, 0};
// How much an envelope moves in each of 8 steps, for rates whose lowest two bits are 0-3
constexpr uint8_t kSteps[4][8] = {{0, 1, 0, 1, 0, 1, 0, 1}, {0, 1, 0, 1, 1, 1, 0, 1}, {0, 1, 1, 1, 0, 1, 1, 1}, {0, 1, 1, 1, 1, 1, 1, 1}};
constexpr uint8_t kFastSteps[4][4] = {{1, 1, 1, 1}, {1, 1, 1, 2}, {1, 2, 1, 2}, {1, 2, 2, 2}};

}  // namespace

void Opl3::reset() {
    for (Operator& o : ops_) o = Operator{};
    for (Channel& c : channels_) c = Channel{};
    samples_ = 0;
    noise_ = 1;
    sounding_ = opl3_ = split_ = deep_tremolo_ = deep_vibrato_ = false;
    rhythm_ = fours_ = 0;
}

// --- registers

bool Opl3::four(int channel) const {
    const int n = channel % 9;
    return opl3_ && n < 3 && fours_ >> (n + (channel >= 9 ? 3 : 0)) & 1;
}

void Opl3::key(Operator& o, uint8_t which, bool on) {
    if (on && !o.keys) {
        o.stage = ATTACK;
        o.phase = 0;
        sounding_ = true;
    } else if (!on && o.keys == which && o.stage != OFF) {
        o.stage = RELEASE;
    }
    o.keys = on ? o.keys | which : o.keys & uint8_t(~which);
}

void Opl3::keys(int channel, bool on) {
    if (channel % 9 >= 3 && channel % 9 < 6 && four(channel - 3)) return;  // belongs to the other channel
    for (int n = 0; n < 2; n++) key(op(channel, n), 1, on);
    if (four(channel)) for (int n = 0; n < 2; n++) key(op(channel + 3, n), 1, on);
}

void Opl3::rhythm_keys() {
    const uint8_t on = rhythm_ & 0x20 ? rhythm_ : 0;
    key(op(6, 0), 2, on & 16);  // bass drum
    key(op(6, 1), 2, on & 16);
    key(op(7, 0), 2, on & 1);   // hi-hat
    key(op(7, 1), 2, on & 8);   // snare drum
    key(op(8, 0), 2, on & 4);   // tom-tom
    key(op(8, 1), 2, on & 2);   // cymbal
}

void Opl3::write(int index, uint8_t v) {
    const int bank = index & 0x100, reg = index & 0xFF;
    if (reg >= 0x20 && (reg < 0xA0 || reg >= 0xE0)) {  // operators
        const int n = reg & 31;
        if (n % 8 >= 6 || n >= 24) return;
        Operator& o = op(n / 8 * 3 + n % 8 % 3 + (bank ? 9 : 0), n % 8 / 3);
        switch (reg >> 5) {
            case 1: o.flags = v; break;
            case 2: o.scale_level = v >> 6; o.level = v & 63; break;
            case 3: o.attack = v >> 4; o.decay = v & 15; break;
            case 4: o.sustain = v >> 4; o.release = v & 15; break;
            case 7: o.wave = v & (opl3_ ? 7 : 3); break;
        }
        return;
    }
    if (reg == 0xBD) {
        if (bank) return;
        deep_tremolo_ = v & 0x80;
        deep_vibrato_ = v & 0x40;
        rhythm_ = v & 0x3F;
        return rhythm_keys();
    }
    if (reg >= 0xA0 && reg < 0xD0) {
        if ((reg & 15) >= 9) return;
        const int channel = (reg & 15) + (bank ? 9 : 0);
        Channel& c = channels_[channel];
        if (reg < 0xB0) {
            c.frequency = uint16_t((c.frequency & 0x300) | v);
        } else if (reg < 0xC0) {
            c.frequency = uint16_t((c.frequency & 0xFF) | (v & 3) << 8);
            c.block = v >> 2 & 7;
        } else {
            c.add = v & 1;
            c.feedback = v >> 1 & 7;
            c.output = v >> 4 & 3;
            return;
        }
        // Operators 3 and 4 of a voice follow the first channel
        if (four(channel)) { channels_[channel + 3].frequency = c.frequency; channels_[channel + 3].block = c.block; }
        if (reg >= 0xB0) keys(channel, v & 0x20);
        return;
    }
    if (index == 0x08) split_ = v & 0x40;
    if (index == 0x104) fours_ = v & 63;
    if (index == 0x105) opl3_ = v & 1;
}

// --- sound

void Opl3::envelope(Operator& o, const Channel& c) {
    if (o.stage == OFF) return;
    uint8_t rate = 0;
    switch (o.stage) {
        case ATTACK: rate = o.attack; break;
        case DECAY: rate = o.decay; break;
        case SUSTAIN: rate = o.flags & 0x20 ? 0 : o.release; break;  // bit 5: holds the volume while the key is down
        case RELEASE: rate = o.release; break;
    }
    if (rate) {
        const int key_code = c.block << 1 | (c.frequency >> (split_ ? 8 : 9) & 1);
        const int fine = std::min(rate * 4 + (o.flags & 0x10 ? key_code : key_code >> 2), 63), coarse = fine >> 2;
        uint32_t step;
        if (coarse <= 12) {
            const int shift = 12 - coarse;
            step = samples_ & ((1u << shift) - 1) ? 0 : kSteps[fine & 3][samples_ >> shift & 7];
        } else {
            step = coarse == 15 ? 4 : uint32_t(kFastSteps[fine & 3][samples_ & 3]) << (coarse - 13);
        }
        if (o.stage == ATTACK) {
            if (coarse == 15) o.volume = 0;
            else if (step) o.volume = uint16_t(o.volume - (((o.volume + 1) * step + 7) >> 3));
        } else {
            o.volume = uint16_t(std::min<uint32_t>(o.volume + step, 511));
        }
    }
    const uint32_t floor = o.sustain == 15 ? 496 : o.sustain * 16u;
    if (o.stage == ATTACK && o.volume == 0) o.stage = DECAY;
    else if (o.stage == DECAY && o.volume >= floor) o.stage = SUSTAIN;
    else if (o.stage == RELEASE && o.volume >= 511) { o.stage = OFF; o.out = o.before = 0; }
}

void Opl3::advance(Operator& o, const Channel& c) {
    uint32_t frequency = c.frequency;
    if (o.flags & 0x40) {  // vibrato: a slow triangle of 8 steps
        const int at = int(samples_ >> 10 & 7);
        int range = c.frequency >> 7 & 7;
        if (!(at & 3)) range = 0;
        else if (at & 1) range >>= 1;
        if (!deep_vibrato_) range >>= 1;
        frequency = uint32_t(int(frequency) + (at & 4 ? -range : range));
    }
    o.phase = (o.phase + (((frequency << c.block) >> 1) * kMultiply[o.flags & 15] >> 1)) & 0x7FFFF;
}

int Opl3::run_at(Operator& o, const Channel& c, int position) {
    o.before = o.out;
    if (o.stage == OFF) return o.out = 0;
    int volume = o.volume + (o.level << 2);
    if (o.scale_level) volume += std::max(0, (kScale[c.frequency >> 6] << 2) - ((8 - c.block) << 5)) >> kScaleShift[o.scale_level];
    if (o.flags & 0x80) {  // tremolo: a triangle of 3.7 Hz
        const int at = int(samples_ / 64 % 210);
        volume += (at < 105 ? at : 210 - at) >> (deep_tremolo_ ? 2 : 4);
    }
    bool negative;
    const uint32_t down = wave(o.wave, uint32_t(position), negative) + uint32_t(std::min(volume, 511) << 3);
    const int level = down >= 13 * 256 ? 0 : (kTables.power[down & 255] << 1) >> (down >> 8);
    return o.out = int16_t(negative ? -level : level);
}

void Opl3::count() {
    samples_++;
    noise_ = noise_ >> 1 | ((noise_ >> 14 ^ noise_) & 1) << 22;
}

void Opl3::sample(int32_t& left, int32_t& right) {
    left = right = 0;
    if (!sounding_) return count();
    bool any = false;
    const auto heard = [&](const Channel& c, int v) {
        if (!opl3_ || c.output & 1) left += v;
        if (!opl3_ || c.output & 2) right += v;
    };
    const auto feedback = [](const Operator& o, const Channel& c) { return c.feedback ? (o.out + o.before) >> (9 - c.feedback) : 0; };
    for (int n = 0; n < 18; n++) {
        Channel& c = channels_[n];
        Operator &a = op(n, 0), &b = op(n, 1);
        if (n >= 6 && n < 9 && rhythm_ & 0x20) {
            if (n == 6) {  // bass drum: only the second operator is heard
                const int first = run(a, c, feedback(a, c));
                heard(c, 2 * run(b, c, c.add ? 0 : first));
            } else if (n == 7) {
                // Hi-hat, snare drum and cymbal mix bits of two phases and noise
                const Channel& d = channels_[8];
                const uint32_t hat = a.phase >> 9, cymbal = op(8, 1).phase >> 9;
                const uint32_t mixed = ((hat >> 2 ^ hat >> 7) | (hat >> 3 ^ cymbal >> 5) | (cymbal >> 3 ^ cymbal >> 5)) & 1, noise = noise_ & 1;
                heard(c, 2 * run_at(a, c, int(mixed << 9 | (mixed ^ noise ? 0xD0 : 0x34))));
                heard(c, 2 * run_at(b, c, int((hat >> 8 & 1) << 9 | ((hat >> 8 & 1) ^ noise) << 8)));
                heard(d, 2 * run(op(8, 0), d, 0));
                heard(d, 2 * run_at(op(8, 1), d, int(mixed << 9 | 0x80)));
            }
        } else if (n % 9 >= 3 && n % 9 < 6 && four(n - 3)) {
            // done with the first channel
        } else if (four(n)) {
            Channel& d = channels_[n + 3];
            Operator &e = op(n + 3, 0), &f = op(n + 3, 1);
            const int one = run(a, c, feedback(a, c));
            if (!c.add && !d.add) heard(c, run(f, d, run(e, d, run(b, c, one))));                         // 1 > 2 > 3 > 4
            else if (c.add && !d.add) { heard(c, one); heard(c, run(f, d, run(e, d, run(b, c, 0)))); }    // 1, 2 > 3 > 4
            else if (!c.add) { heard(c, run(b, c, one)); heard(c, run(f, d, run(e, d, 0))); }             // 1 > 2, 3 > 4
            else { heard(c, one); heard(c, run(e, d, run(b, c, 0))); heard(c, run(f, d, 0)); }            // 1, 2 > 3, 4
        } else if (a.stage != OFF || b.stage != OFF) {
            const int first = run(a, c, feedback(a, c));
            const int second = run(b, c, c.add ? 0 : first);
            heard(c, c.add ? first + second : second);
        }
        for (Operator* o : {&a, &b}) {
            const bool needed = rhythm_ & 0x20 && (n == 7 || n == 8);  // others mix its phase in
            if (o->stage == OFF && !needed) continue;
            advance(*o, c);
            if (o->stage == OFF) continue;
            envelope(*o, c);
            any = true;
        }
    }
    sounding_ = any;
    count();
}

void Opl3::state(StateIo& s) {
    for (Operator& o : ops_) s(o.flags, o.scale_level, o.level, o.attack, o.decay, o.sustain, o.release, o.wave, o.stage, o.keys, o.volume, o.phase, o.out, o.before);
    for (Channel& c : channels_) s(c.frequency, c.block, c.feedback, c.output, c.add);
    s(samples_, noise_, sounding_, opl3_, split_, deep_tremolo_, deep_vibrato_, rhythm_, fours_);
    for (const Operator& o : ops_) s.check(o.scale_level < 4 && o.wave < 8 && o.stage <= RELEASE && o.volume < 512 && o.level < 64);
    for (const Channel& c : channels_) s.check(c.frequency < 1024 && c.block < 8 && c.feedback < 8);
}

}  // namespace emu
