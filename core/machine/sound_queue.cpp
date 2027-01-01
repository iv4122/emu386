#include "sound_queue.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace emu {

bool SoundQueue::push(const int16_t* samples, size_t frames) {
    bool loud = false;
    for (size_t n = 0; n < 2 * frames && !loud; n++) loud = std::abs(samples[n]) > 4;
    const bool pulling = pulling_;
    if (!loud && !pulling) return false;
    const uint64_t at = written_;
    frames = std::min<size_t>(frames, kSize - 1 - size_t(at - read_));
    for (size_t n = 0; n < frames; n++)
        for (int side : {0, 1}) ring_[(at + n) % kSize][side] = samples[2 * n + size_t(side)];
    if (loud) loud_until_ = at + frames;
    written_ = at + frames;
    return loud && !pulling;
}

bool SoundQueue::pull(int16_t* out, size_t frames) {
    const uint64_t written = written_;
    const auto wanted = uint32_t(wanted_ + frames);  // these are played at once
    uint64_t read = read_;
    const auto jump = [&](uint64_t to) {  // goes on from another place, and the difference fades away
        read = to;
        part_ = 0;
        for (int side : {0, 1}) rest_[side] = last_[side] - float(ring_[read % kSize][side]);
    };
    if (!playing_ && written - read >= wanted) {
        playing_ = true;
        in_gap_ = false;
        average_ = double(written - read);
        jump(read);
    }
    if (playing_ && written - read > wanted + kTooMuch) {
        jump(written - wanted);
        average_ = wanted;
    }
    average_ += (double(written - read) - average_) * std::min(1.0, double(frames) / (kRate / 2));
    const double step = 1 + std::clamp((average_ - wanted) / kRate * 0.5, -0.01, 0.01);
    for (size_t n = 0; n < frames; n++) {
        if (playing_ && read + 1 >= written) {  // nothing left
            playing_ = false;
            in_gap_ = loud_until_ + kRate / 10 > read;  // nobody hears it otherwise
            gaps_ += in_gap_;
            good_ = 0;
            wanted_ = std::min(wanted_ + wanted_ / 4, kMost);
            for (int side : {0, 1}) rest_[side] = last_[side];
        }
        missing_ += in_gap_;
        for (int side : {0, 1}) {
            float v = 0;
            if (playing_) {
                const float a = ring_[read % kSize][side], b = ring_[(read + 1) % kSize][side];
                v = a + (b - a) * float(part_);
            }
            last_[side] = v + rest_[side];
            rest_[side] *= 0.98f;
            out[2 * n + size_t(side)] = int16_t(std::clamp(std::lround(last_[side]), -32768l, 32767l));
        }
        if (playing_) {
            part_ += step;
            const uint32_t whole = uint32_t(part_);
            read += whole;
            part_ -= whole;
        }
    }
    if (playing_ && (good_ += uint32_t(frames)) > 20 * kRate) {  // all went well for some time: try with less delay
        good_ = 0;
        wanted_ = std::max(wanted_ - wanted_ / 10, kFewest);
    }
    read_ = read;
    silent_ = playing_ && read < loud_until_ ? 0 : silent_ + uint32_t(frames);
    if (silent_ < kSilentEnd) return true;
    silent_ = 0;
    playing_ = in_gap_ = false;
    pulling_ = false;
    return false;
}

}  // namespace emu
