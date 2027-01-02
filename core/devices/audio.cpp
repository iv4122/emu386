#include <algorithm>

#include "../machine/machine.h"

namespace emu {

void Audio::listen(bool on) {
    listening_ = on;
    samples_.clear();
    for (int side : {0, 1}) before_[side] = level_[side] = 0;
}

void Piece::mix(uint64_t first, int count, int32_t* to, uint32_t rate, const int32_t (&gain)[2], int shift) const {
    if (samples.empty() && !before[0] && !before[1]) return;
    const size_t frames = samples.size() / 2;
    for (int n = 0; n < count; n++) {
        const uint64_t at = (first + uint64_t(n)) * 62500000 / 3;  // in ps
        // Straight lines between the samples. The output is one sample late, so that the next one is always known
        const uint64_t since = at > start ? at - start : 0;
        const uint64_t place = frames ? std::min<uint64_t>(since / 1000 * rate / 15259, uint64_t(frames) << 16) : 0;  // in 1/65536 samples
        const size_t k = size_t(place >> 16);
        const int32_t part = int32_t(place & 0xFFFF);
        for (size_t side = 0; side < 2; side++) {
            const int32_t a = k ? samples[2 * (k - 1) + side] : before[side], b = k < frames ? samples[2 * k + side] : a;
            const int32_t v = a + int32_t((int64_t(b - a) * part) >> 16);
            to[2 * size_t(n) + side] += int32_t((int64_t(v) * gain[side]) >> shift);
        }
    }
}

static uint64_t sample_at(uint64_t ns) { return ns * 6 / 125000; }  // 48 per ms

void Audio::skip_to_now() { done_ = sample_at(m_.clock.now()); }

void Audio::update() {
    const uint64_t now = sample_at(m_.clock.now());
    while (done_ < now) {
        const int count = int(std::min<uint64_t>(now - done_, kBlock));
        int32_t mixed[2 * kBlock] = {};
        m_.pit.speaker(done_, count, mixed);
        if (m_.sb16) m_.sb16->mix(done_, count, mixed);
        if (m_.ac97) m_.ac97->mix(done_, count, mixed);
        done_ += uint64_t(count);
        if (!listening_) continue;
        if (samples_.size() > 2 * kRate) samples_.clear();  // nobody has taken them for a second
        for (int n = 0; n < 2 * count; n++) {
            int32_t& level = level_[n & 1];
            level += (mixed[n] - before_[n & 1]) * 256;
            level -= level / 1024;
            before_[n & 1] = mixed[n];
            samples_.push_back(int16_t(std::clamp(level / 256, -32768, 32767)));
        }
    }
}

}  // namespace emu
