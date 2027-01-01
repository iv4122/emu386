// Creative Sound Blaster 16 (DSP 4.05, mixer CT1745) at 220h, interrupt 5, DMA 1 and 5, with FM synthesizer OPL3 at 388h
// and MIDI port at 330h. Nothing is connected to the MIDI port and the inputs, so recording gives silence.
#pragma once
#include <deque>
#include <vector>

#include "../machine/clock.h"
#include "device.h"
#include "opl3.h"

namespace emu {

class Sb16 : public IoDevice {
public:
    explicit Sb16(Machine& m);
    void reset();
    void state(StateIo& s);
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    void mix(uint64_t first, int count, int32_t* to);  // adds samples, see Audio

private:
    // --- DSP
    struct Transfer {                 // one command, for example "play 1000 samples again and again"
        bool running = false, paused = false, repeat = false, input = false, silence = false;
        bool wide = false, stereo = false, is_signed = false;  // 16 bits
        uint8_t packed = 0;           // ADPCM: 2, 3 or 4 bits per sample
        uint32_t length = 0, left = 0;  // units of the DMA: bytes or words
    };
    void reset_dsp();
    void dsp_write(uint8_t v);
    void execute();
    void start(const Transfer& t, uint32_t units);
    void next();                      // a piece of about 1 ms has been played
    size_t fetch(uint8_t* to, size_t bytes);
    void unpack(uint8_t v);
    void reply(uint8_t v) { replies_.push_back(v); }
    int dma_channel() const;
    void direct(int16_t v);

    // --- interrupts
    enum : uint8_t { IRQ8 = 1, IRQ16 = 2, IRQ_MIDI = 4 };
    void interrupt(uint8_t which, bool on);

    // --- mixer
    void reset_mixer();
    void mixer_write(uint8_t v);
    uint8_t mixer_read() const;
    void volumes();

    // --- FM
    void fm_write(int bank, bool data, uint8_t v);
    uint8_t fm_status();

    Machine& m_;
    Timer timer_;

    uint8_t command_ = 0, needed_ = 0, have_ = 0, parameters_[3] = {};
    bool resetting_ = false, speaker_ = false;
    std::deque<uint8_t> replies_;
    uint8_t last_reply_ = 0, test_ = 0;
    uint32_t rate_ = 11025, block_ = 0;
    Transfer now_;
    bool end_repeat_ = false;         // stop after this block
    std::vector<int16_t> piece_;      // left and right in turns
    uint64_t piece_start_ = 0, piece_end_ = 0;  // in ps
    int16_t before_[2] = {};          // the last sample of the piece before
    uint8_t reference_ = 0x80, step_ = 1;
    bool want_reference_ = false;

    uint8_t pending_ = 0;
    int line_ = 5;

    uint8_t mixer_index_ = 0, mixer_[256] = {};
    int32_t voice_gain_[2] = {}, fm_gain_[2] = {};  // 65536 = 1

    Opl3 fm_;
    uint16_t fm_index_ = 0;
    uint64_t fm_made_ = 0;            // samples of the FM chip
    int32_t fm_last_[2][2] = {};      // two samples in a row, to calculate what is between them
    uint8_t fm_timer_[2] = {}, fm_control_ = 0, fm_flags_ = 0;
    uint64_t fm_due_[2] = {};

    uint8_t midi_reply_ = 0;
    bool midi_waiting_ = false, midi_uart_ = false;
};

}  // namespace emu
