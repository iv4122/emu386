#include "sound_stream.h"

#include <android/log.h>
#include <chrono>
#include <pthread.h>
#include <utility>

void SoundStream::quit() {
    wake(Need::Quit);
    thread_.join();
}

void SoundStream::wake(Need n) {
    {
        std::lock_guard lock(mutex_);
        if (need_ >= n) return;
        need_ = n;
    }
    changed_.notify_one();
}

void SoundStream::loop() {
    pthread_setname_np(pthread_self(), name_);
    for (;;) {
        Need need;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [this] { return need_ != Need::Nothing; });
            need = std::exchange(need_, Need::Nothing);
        }
        if (need != Need::Open || !stream_) close();
        if (need == Need::Quit) return;
        if (need == Need::Close || stream_ || !allowed()) continue;
        if (open()) continue;
        close();
        std::unique_lock lock(mutex_);  // it does not work at the moment. Whoever needs it asks again
        changed_.wait_for(lock, std::chrono::seconds(1), [this] { return need_ == Need::Quit; });
    }
}

bool SoundStream::open() {
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return false;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    configure(b);
    // The sound system calls these two on threads of its own.
    AAudioStreamBuilder_setDataCallback(b, [](AAudioStream*, void* self, void* samples, int32_t frames) -> aaudio_data_callback_result_t {
        auto* s = static_cast<SoundStream*>(self);
        if (s->data(static_cast<int16_t*>(samples), size_t(frames))) return AAUDIO_CALLBACK_RESULT_CONTINUE;
        s->wake(Need::Close);
        return AAUDIO_CALLBACK_RESULT_STOP;
    }, this);
    AAudioStreamBuilder_setErrorCallback(b, [](AAudioStream*, void* self, aaudio_result_t) { static_cast<SoundStream*>(self)->wake(Need::Reopen); }, this);  // for example, headphones were plugged in
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream_);
    AAudioStreamBuilder_delete(b);
    if (r == AAUDIO_OK) {
        if (AAudioStream_getDirection(stream_) == AAUDIO_DIRECTION_OUTPUT) AAudioStream_setBufferSizeInFrames(stream_, 3 * AAudioStream_getFramesPerBurst(stream_));
        active(true);
        r = AAudioStream_requestStart(stream_);
    }
    __android_log_print(ANDROID_LOG_INFO, "emu386", "%s: %s, %d frames at once", name_, AAudio_convertResultToText(r), stream_ ? AAudioStream_getFramesPerBurst(stream_) : 0);
    return r == AAUDIO_OK;
}

void SoundStream::close() {
    if (stream_) AAudioStream_close(stream_);
    stream_ = nullptr;
    active(false);
}
