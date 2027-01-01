// Plays what a SoundQueue contains. The connection to Android's sound system only exists while there is something to hear.
#pragma once
#include <aaudio/AAudio.h>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "machine/sound_queue.h"

class Speaker {
public:
    Speaker();
    ~Speaker();
    void play(const int16_t* samples, size_t frames) { if (queue_.push(samples, frames)) wake(Need::Open); }
    const emu::SoundQueue& queue() const { return queue_; }

private:
    enum class Need { Nothing, Open, Close, Reopen, Quit };
    void wake(Need n);
    void loop();
    bool open();
    void close();
    static aaudio_data_callback_result_t fill(AAudioStream*, void* self, void* out, int32_t frames);
    static void broken(AAudioStream*, void* self, aaudio_result_t);

    emu::SoundQueue queue_;
    AAudioStream* stream_ = nullptr;  // only used by the thread below, because opening and closing takes time
    std::mutex mutex_;
    std::condition_variable changed_;
    Need need_ = Need::Nothing;
    std::thread thread_;
};
