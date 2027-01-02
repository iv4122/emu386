// A connection to Android's sound system, for the loudspeaker or the microphone. It only exists while it is needed.
#pragma once
#include <aaudio/AAudio.h>
#include <condition_variable>
#include <mutex>
#include <thread>

class SoundStream {
public:
    explicit SoundStream(const char* name) : name_(name), thread_([this] { loop(); }) {}
    virtual ~SoundStream() = default;
    SoundStream(const SoundStream&) = delete;

protected:
    enum class Need { Nothing, Open, Close, Reopen, Quit };
    void wake(Need n);
    void quit();                                            // every destructor has to call this first
    virtual bool allowed() const { return true; }           // asked just before it opens
    virtual void configure(AAudioStreamBuilder* b) = 0;
    virtual void active(bool on) = 0;                       // before it starts, and after it has ended
    virtual bool data(int16_t* samples, size_t frames) = 0; // on a thread of the sound system. False: not needed any more

private:
    void loop();
    bool open();
    void close();
    const char* const name_;
    AAudioStream* stream_ = nullptr;  // only used by the thread below, because opening and closing takes time
    std::mutex mutex_;
    std::condition_variable changed_;
    Need need_ = Need::Nothing;
    std::thread thread_;
};
