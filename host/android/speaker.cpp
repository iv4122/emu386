#include "speaker.h"

#include <android/log.h>
#include <pthread.h>
#include <utility>

using emu::SoundQueue;

Speaker::Speaker() : thread_([this] { loop(); }) {}

Speaker::~Speaker() {
    wake(Need::Quit);
    thread_.join();
}

void Speaker::wake(Need n) {
    {
        std::lock_guard lock(mutex_);
        if (need_ >= n) return;
        need_ = n;
    }
    changed_.notify_one();
}

// The sound system calls these two on threads of its own.
aaudio_data_callback_result_t Speaker::fill(AAudioStream*, void* self, void* out, int32_t frames) {
    auto* s = static_cast<Speaker*>(self);
    if (s->queue_.pull(static_cast<int16_t*>(out), size_t(frames))) return AAUDIO_CALLBACK_RESULT_CONTINUE;
    s->wake(Need::Close);
    return AAUDIO_CALLBACK_RESULT_STOP;
}
void Speaker::broken(AAudioStream*, void* self, aaudio_result_t) { static_cast<Speaker*>(self)->wake(Need::Reopen); }  // for example, headphones were plugged in

void Speaker::loop() {
    pthread_setname_np(pthread_self(), "speaker");
    for (;;) {
        Need need;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [this] { return need_ != Need::Nothing; });
            need = std::exchange(need_, Need::Nothing);
        }
        if (need != Need::Open || !stream_) close();
        if (need == Need::Quit) return;
        if (need == Need::Close || stream_) continue;
        if (open()) continue;
        close();
        std::unique_lock lock(mutex_);  // no sound at the moment. The next push() asks again
        changed_.wait_for(lock, std::chrono::seconds(1), [this] { return need_ == Need::Quit; });
    }
}

bool Speaker::open() {
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return false;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setSampleRate(b, SoundQueue::kRate);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setDataCallback(b, fill, this);
    AAudioStreamBuilder_setErrorCallback(b, broken, this);
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream_);
    AAudioStreamBuilder_delete(b);
    if (r == AAUDIO_OK) {
        AAudioStream_setBufferSizeInFrames(stream_, 3 * AAudioStream_getFramesPerBurst(stream_));
        queue_.pulling(true);
        r = AAudioStream_requestStart(stream_);
    }
    __android_log_print(ANDROID_LOG_INFO, "emu386", "sound: %s, %d frames at once", AAudio_convertResultToText(r), stream_ ? AAudioStream_getFramesPerBurst(stream_) : 0);
    return r == AAUDIO_OK;
}

void Speaker::close() {
    if (stream_) AAudioStream_close(stream_);
    stream_ = nullptr;
    queue_.pulling(false);
}
