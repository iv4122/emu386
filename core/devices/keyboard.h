// 8042 keyboard controller with a PS/2 keyboard and a PS/2 wheel mouse.
#pragma once
#include <deque>

#include "../machine/clock.h"
#include "device.h"

namespace emu {

class Keyboard : public IoDevice {
public:
    explicit Keyboard(Machine& m);
    void reset();
    void state(StateIo& s);

    // From the user. Keys are named by their scan code set 1 value, extended ones as 0xE0xx, Pause as 0xE11D.
    // A key that is held down repeats by itself, as on a real keyboard.
    void key(uint16_t code, bool down);
    void mouse(int dx, int dy, int wheel, int buttons);  // dy and wheel grow upwards. Buttons: 1 left, 2 right, 4 middle
    bool has_wheel() const { return id_ == 3 && reporting_; }  // the guest has turned it on
    bool typing() const { return !kbd_.empty(); }        // the guest has not fetched all key codes yet

    uint32_t io_read(uint16_t port, int size) override;
    void io_write(uint16_t port, uint32_t value, int size) override;

private:
    void command(uint8_t v);
    void data(uint8_t v);
    void keyboard_byte(uint8_t v);
    void mouse_byte(uint8_t v);
    void mouse_defaults();
    void mouse_packet();
    void fill();          // moves the next waiting byte into the output buffer
    void update_irqs();
    void send_key(uint8_t set2, bool extended, bool down);
    void repeat();
    Machine& m_;
    Timer timer_, repeat_timer_;

    // Controller
    uint8_t mode_ = 0, output_port_ = 0, buffer_ = 0;
    bool full_ = false, from_mouse_ = false, from_controller_ = false, last_was_command_ = false;
    int waiting_ = -1;            // command that expects a data byte
    std::deque<uint8_t> answers_; // from the controller itself
    uint8_t ram_[32] = {};
    bool break_prefix_ = false;   // translation: F0 was seen

    // Keyboard
    std::deque<uint8_t> kbd_;
    int kbd_command_ = -1;
    bool scanning_ = true;
    uint8_t set_ = 2, leds_ = 0, repeat_rate_ = 0x2B;
    uint16_t held_ = 0;           // the key that repeats

    // Mouse
    std::deque<uint8_t> aux_;
    int aux_command_ = -1;
    uint8_t rate_ = 100, resolution_ = 2, id_ = 0, rates_[3] = {};
    bool reporting_ = false, remote_ = false, scaling_ = false, wrap_ = false;
    int dx_ = 0, dy_ = 0, wheel_ = 0, buttons_ = 0, sent_buttons_ = 0;
};

}  // namespace emu
