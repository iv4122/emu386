// The phone's microphone. It is only open while the user allows it and the PC records, and closes a second after the last recording.
// Nothing is kept: what the PC does not fetch within a fraction of a second is forgotten.
#pragma once
#include <atomic>

#include "machine/sound_queue.h"
#include "sound_stream.h"

class PhoneMicrophone final : public SoundStream {
public:
    PhoneMicrophone() : SoundStream("microphone") {}
    ~PhoneMicrophone() override { quit(); }
    void allow(bool on);                          // off: closes at once
    void listen(int16_t* to, size_t count);       // the next samples, 48000 in a second. On the machine's thread
    void tone(int hertz) { tone_ = hertz; }       // for tests: this tone instead of the microphone, which stays closed. 0: as usual
    bool open() const { return open_; }
    bool wanted() const;                          // the PC records at the moment

private:
    bool allowed() const override { return allowed_; }
    void configure(AAudioStreamBuilder* b) override;
    void active(bool on) override { open_ = on; }
    bool data(int16_t* samples, size_t frames) override;

    emu::SoundQueue queue_;
    std::atomic<bool> allowed_ = false, open_ = false;
    std::atomic<int> tone_ = 0;
    std::atomic<int64_t> last_ = 0;               // when the PC listened, in ms
    double place_ = 0;                            // within the test tone
};
