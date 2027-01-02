#include "phone_microphone.h"

#include <algorithm>
#include <chrono>
#include <cmath>

using emu::SoundQueue;

static int64_t now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void PhoneMicrophone::allow(bool on) {
    allowed_ = on;
    if (!on) wake(Need::Close);
}

bool PhoneMicrophone::wanted() const { return last_ && now() - last_ < 1000; }

void PhoneMicrophone::listen(int16_t* to, size_t count) {
    const int64_t time = now();
    if (time - last_ > 300) queue_.forget();      // a new recording doesn't begin with the end of the last one
    last_ = time;
    if (const int hertz = tone_) {
        for (size_t n = 0; n < count; n++) {
            to[n] = int16_t(12000 * std::sin(6.283185307179586 * place_));
            place_ += double(hertz) / SoundQueue::kRate;
            place_ -= std::floor(place_);
        }
        return;
    }
    if (allowed_ && !open_) wake(Need::Open);
    queue_.pulling(true);                         // silence is no reason to stop
    int16_t pairs[2 * 256];
    while (count) {
        const size_t part = std::min<size_t>(count, 256);
        queue_.pull(pairs, part);
        for (size_t n = 0; n < part; n++) to[n] = pairs[2 * n];
        to += part;
        count -= part;
    }
}

void PhoneMicrophone::configure(AAudioStreamBuilder* b) {
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_INPUT);
    AAudioStreamBuilder_setChannelCount(b, 1);
    AAudioStreamBuilder_setSampleRate(b, SoundQueue::kRate);
    AAudioStreamBuilder_setInputPreset(b, AAUDIO_INPUT_PRESET_GENERIC);
}

bool PhoneMicrophone::data(int16_t* samples, size_t frames) {
    if (!allowed_ || !wanted()) return false;
    int16_t pairs[2 * 256];
    while (frames) {
        const size_t part = std::min<size_t>(frames, 256);
        for (size_t n = 0; n < part; n++) pairs[2 * n] = pairs[2 * n + 1] = samples[n];
        queue_.push(pairs, part);
        samples += part;
        frames -= part;
    }
    return true;
}
