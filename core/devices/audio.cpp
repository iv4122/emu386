#include <algorithm>

#include "../machine/machine.h"

namespace emu {

void Audio::listen(bool on) {
    listening_ = on;
    samples_.clear();
    for (int side : {0, 1}) before_[side] = level_[side] = 0;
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
