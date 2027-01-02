#include "microphone.h"

#include <algorithm>
#include <cmath>

namespace emu {

// A sine cardinal with a soft end (Hann window): up to 8 of its waves to each side
void Microphone::tune(uint32_t rate) {
    rate_ = rate;
    const double cut = 0.92 * std::min(1.0, double(rate) / kRate), half = 8 / cut, pi = std::acos(-1.0);
    width_ = size_t(std::ceil(half)) * 2;
    filter_.assign(width_ * kPhases, 0);
    for (size_t phase = 0; phase < kPhases; phase++) {
        const auto value = [&](size_t n) {
            const double x = double(n) - double(width_ / 2 - 1) - double(phase) / kPhases;
            if (std::abs(x) >= half) return 0.0;
            return (x == 0 ? 1 : std::sin(pi * cut * x) / (pi * cut * x)) * (1 + std::cos(pi * x / half)) / 2;
        };
        double sum = 0;
        for (size_t n = 0; n < width_; n++) sum += value(n);
        for (size_t n = 0; n < width_; n++) filter_[phase * width_ + n] = int32_t(std::lround(value(n) / sum * 65536));
    }
    heard_.assign(width_, 0);
    place_ = 0;
}

void Microphone::record(int16_t* to, size_t frames, uint32_t rate, const int32_t (&gain)[2]) {
    if (!source_ || !rate) return std::fill(to, to + 2 * frames, int16_t(0));
    if (rate != rate_) tune(rate);
    const size_t have = heard_.size(), needed = size_t((place_ + frames * uint64_t(kRate)) / rate) + width_;
    if (needed > have) {
        heard_.resize(needed);
        source_(heard_.data() + have, needed - have);
    }
    for (size_t n = 0; n < frames; n++, place_ += kRate) {
        const int16_t* from = &heard_[size_t(place_ / rate)];
        const int32_t* f = &filter_[size_t(place_ % rate * kPhases / rate) * width_];
        int64_t sum = 0;
        for (size_t k = 0; k < width_; k++) sum += int64_t(from[k]) * f[k];
        for (size_t side = 0; side < 2; side++) to[2 * n + side] = int16_t(std::clamp<int64_t>((sum >> 16) * gain[side] >> 16, -32768, 32767));
    }
    const uint64_t over = place_ / rate;
    heard_.erase(heard_.begin(), heard_.begin() + ptrdiff_t(over));
    place_ -= over * rate;
}

int16_t Microphone::now(uint64_t ns, const int32_t (&gain)[2]) {
    int16_t part[2 * 48] = {};
    const uint64_t before = asked_ * 6 / 125000, samples = ns * 6 / 125000;  // 48 per ms
    asked_ = ns;
    for (uint64_t left = std::min<uint64_t>(samples - std::min(before, samples), kRate / 10); left;) {
        const size_t n = size_t(std::min<uint64_t>(left, 48));
        record(part, n, kRate, gain);
        latest_ = part[2 * n - 2];
        left -= n;
    }
    return source_ ? latest_ : int16_t(0);
}

}  // namespace emu
