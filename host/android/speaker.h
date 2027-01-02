// Plays what a SoundQueue contains.
#pragma once
#include "machine/sound_queue.h"
#include "sound_stream.h"

class Speaker final : public SoundStream {
public:
    Speaker() : SoundStream("speaker") {}
    ~Speaker() override { quit(); }
    void play(const int16_t* samples, size_t frames) { if (queue_.push(samples, frames)) wake(Need::Open); }
    const emu::SoundQueue& queue() const { return queue_; }

private:
    void configure(AAudioStreamBuilder* b) override {
        AAudioStreamBuilder_setChannelCount(b, 2);
        AAudioStreamBuilder_setSampleRate(b, emu::SoundQueue::kRate);
        AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    }
    void active(bool on) override { queue_.pulling(on); }
    bool data(int16_t* samples, size_t frames) override { return queue_.pull(samples, frames); }

    emu::SoundQueue queue_;
};
