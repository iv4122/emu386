// Sound of the Intel 82801AA chipset: an AC'97 controller, and a codec with one stereo output. Windows 2000 and XP have drivers for it.
// It can record: the phone's microphone is connected to the microphone input and to the line input, where Windows 2000 listens if
// nobody tells it otherwise. Nothing is connected to the other inputs.
#pragma once
#include "../machine/clock.h"
#include "audio.h"
#include "device.h"
#include "pci.h"

namespace emu {

class Ac97 : public IoDevice, public PciDevice {
public:
    explicit Ac97(Machine& m);
    void reset();
    void state(StateIo& s);
    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;
    bool wide(uint16_t) const override { return true; }
    void changed(int at) override;
    void mix(uint64_t first, int count, int32_t* to);  // adds samples, see Audio

private:
    static constexpr int kSlot = 5;
    enum : int { INPUT, OUTPUT, MICROPHONE, ENGINES };
    enum : uint8_t { HALTED = 1, AT_LAST = 2, LAST_DONE = 4, BUFFER_DONE = 8, MISSED = 16 };                            // status
    enum : uint8_t { RUN = 1, RESET = 2, LAST_INTERRUPT = 4, MISSED_INTERRUPT = 8, BUFFER_INTERRUPT = 16 };            // control
    struct Engine {              // plays or records a ring of up to 32 buffers, without the processor
        uint32_t list = 0;       // where the buffers are described: address, length, what to do at the end
        uint8_t current = 0, last = 0, next = 0, status = HALTED, control = 0;
        uint32_t address = 0;    // within the current buffer
        uint16_t left = 0;       // samples of 16 bits
        bool tell = false;       // interrupt at the end of this buffer
        uint64_t due = 0;        // in ps: when what has been fetched is over
        Timer timer;
    };
    void restart(Engine& e);
    void advance(Engine& e);     // next buffer, if there is one
    void finish(Engine& e);      // a buffer is over
    void step(int which);        // about 1 ms has been played or recorded
    uint32_t rate(int which) const;
    void update_irq();

    uint8_t controller_read(int at);
    void controller_write(int at, uint8_t v);
    void reset_codec();
    uint16_t codec_read(int at) const;
    void codec_write(int at, uint16_t v);
    void volumes();

    bool linked() const { return control_ & 2 && !(control_ & 8); }  // the codec is not being reset, and not switched off
    Machine& m_;
    Engine engines_[ENGINES];
    uint16_t codec_ports_ = 0, controller_ports_ = 0;  // 0: none
    uint32_t control_ = 0;
    bool busy_ = false, failed_ = false;               // somebody uses the codec. A codec without a link did not answer
    uint16_t codec_[64] = {};
    Piece piece_;
    int32_t gain_[2] = {}, input_gain_[2] = {};  // 65536 = 1
};

}  // namespace emu
