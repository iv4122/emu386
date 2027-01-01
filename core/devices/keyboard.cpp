#include "../machine/machine.h"

namespace emu {
namespace {

enum : uint8_t { M_KBD_IRQ = 1, M_AUX_IRQ = 2, M_SYSTEM = 4, M_KBD_OFF = 0x10, M_AUX_OFF = 0x20, M_TRANSLATE = 0x40 };
constexpr uint64_t kByteTime = 200 * kMicrosecond;  // about five times faster than a real PS/2 cable
constexpr uint8_t kAck = 0xFA;

// The controller turns scan code set 2 (what keyboards send) into set 1 (what PC software expects).
constexpr uint8_t kToSet1[0x88] = {
    0xFF, 0x43, 0x41, 0x3F, 0x3D, 0x3B, 0x3C, 0x58, 0x64, 0x44, 0x42, 0x40, 0x3E, 0x0F, 0x29, 0x59,
    0x65, 0x38, 0x2A, 0x70, 0x1D, 0x10, 0x02, 0x5A, 0x66, 0x71, 0x2C, 0x1F, 0x1E, 0x11, 0x03, 0x5B,
    0x67, 0x2E, 0x2D, 0x20, 0x12, 0x05, 0x04, 0x5C, 0x68, 0x39, 0x2F, 0x21, 0x14, 0x13, 0x06, 0x5D,
    0x69, 0x31, 0x30, 0x23, 0x22, 0x15, 0x07, 0x5E, 0x6A, 0x72, 0x32, 0x24, 0x16, 0x08, 0x09, 0x5F,
    0x6B, 0x33, 0x25, 0x17, 0x18, 0x0B, 0x0A, 0x60, 0x6C, 0x34, 0x35, 0x26, 0x27, 0x19, 0x0C, 0x61,
    0x6D, 0x73, 0x28, 0x74, 0x1A, 0x0D, 0x62, 0x6E, 0x3A, 0x36, 0x1C, 0x1B, 0x75, 0x2B, 0x63, 0x76,
    0x55, 0x56, 0x77, 0x78, 0x79, 0x7A, 0x0E, 0x7B, 0x7C, 0x4F, 0x7D, 0x4B, 0x47, 0x7E, 0x7F, 0x6F,
    0x52, 0x53, 0x50, 0x4C, 0x4D, 0x48, 0x01, 0x45, 0x57, 0x4E, 0x51, 0x4A, 0x37, 0x49, 0x46, 0x54,
    0x80, 0x81, 0x82, 0x41, 0x54, 0x85, 0x86, 0x87,
};
uint8_t to_set1(uint8_t v) { return v < sizeof kToSet1 ? kToSet1[v] : v; }
uint8_t to_set2(uint8_t set1) {
    if (set1 == 0x41) return 0x83;  // F7
    if (set1 == 0x54) return 0x84;  // SysRq
    for (int n = 1; n < 0x80; n++)
        if (kToSet1[n] == set1) return uint8_t(n);
    return 0;
}

}  // namespace

Keyboard::Keyboard(Machine& m) : m_(m) {
    m.map_io(this, 0x60, 1);
    m.map_io(this, 0x64, 1);
    timer_.fire = [this] { fill(); };
    repeat_timer_.fire = [this] { repeat(); };
    m.clock.add(timer_);
    m.clock.add(repeat_timer_);
}

void Keyboard::reset() {
    mode_ = M_KBD_IRQ | M_SYSTEM | M_TRANSLATE | M_AUX_OFF;
    output_port_ = 3;
    full_ = from_mouse_ = from_controller_ = last_was_command_ = break_prefix_ = false;
    waiting_ = kbd_command_ = aux_command_ = -1;
    answers_.clear();
    kbd_.clear();
    aux_.clear();
    scanning_ = true;
    set_ = 2;
    leds_ = 0;
    repeat_rate_ = 0x2B;
    held_ = 0;
    mouse_defaults();
    id_ = 0;
    m_.clock.cancel(timer_);
    m_.clock.cancel(repeat_timer_);
    update_irqs();
}

void Keyboard::update_irqs() {
    m_.pic.set(1, full_ && !from_mouse_ && !from_controller_ && mode_ & M_KBD_IRQ);
    m_.pic.set(12, full_ && from_mouse_ && mode_ & M_AUX_IRQ);
}

void Keyboard::fill() {
    if (full_) return;
    if (!answers_.empty()) {
        buffer_ = answers_.front();
        answers_.pop_front();
        from_controller_ = true;
        from_mouse_ = false;
    } else if (!kbd_.empty() && !(mode_ & M_KBD_OFF)) {
        uint8_t v = kbd_.front();
        kbd_.pop_front();
        if (mode_ & M_TRANSLATE) {
            if (v == 0xF0) {
                break_prefix_ = true;
                m_.clock.after(timer_, kByteTime);
                return;
            }
            v = to_set1(v) | (break_prefix_ ? 0x80 : 0);
            break_prefix_ = false;
        }
        buffer_ = v;
        from_controller_ = from_mouse_ = false;
    } else {
        if (aux_.empty() && reporting_ && !remote_ && !wrap_) {
            const bool wheel = id_ == 3 && wheel_;
            mouse_packet();
            // "And now nothing": if the last news of this mouse is about its wheel, Windows 98 loses the clicks of the USB tablet
            if (wheel) aux_.insert(aux_.end(), {uint8_t(8 | (buttons_ & 7)), 0, 0, 0});
        }
        if (aux_.empty() || mode_ & M_AUX_OFF) return;
        buffer_ = aux_.front();
        aux_.pop_front();
        from_mouse_ = true;
        from_controller_ = false;
    }
    full_ = true;
    update_irqs();
}

uint32_t Keyboard::io_read(uint16_t port, int) {
    if (port == 0x64) return uint32_t(full_ | (mode_ & M_SYSTEM) | last_was_command_ << 3 | 0x10 | (full_ && from_mouse_) << 5);
    if (full_) {
        full_ = false;
        update_irqs();
        m_.clock.after(timer_, answers_.empty() ? kByteTime : 10 * kMicrosecond);
    }
    return buffer_;
}

void Keyboard::io_write(uint16_t port, uint32_t value, int) {
    last_was_command_ = port == 0x64;
    if (port == 0x64) command(uint8_t(value));
    else data(uint8_t(value));
    if (!full_ && !Clock::armed(timer_)) m_.clock.after(timer_, answers_.empty() ? kByteTime : 10 * kMicrosecond);
}

void Keyboard::command(uint8_t v) {
    waiting_ = -1;
    switch (v) {
        case 0x20 ... 0x3F: answers_.push_back(v == 0x20 ? mode_ : ram_[v & 31]); break;
        case 0x60 ... 0x7F: case 0xD1: case 0xD2: case 0xD3: case 0xD4: waiting_ = v; break;
        case 0xA7: mode_ |= M_AUX_OFF; break;
        case 0xA8: mode_ &= uint8_t(~M_AUX_OFF); break;
        case 0xA9: case 0xAB: answers_.push_back(0); break;  // interface tests pass
        case 0xAA: answers_.push_back(0x55); break;
        case 0xAD: mode_ |= M_KBD_OFF; break;
        case 0xAE: mode_ &= uint8_t(~M_KBD_OFF); break;
        case 0xC0: answers_.push_back(0x80); break;  // keyboard not locked
        case 0xD0: answers_.push_back(uint8_t((output_port_ & 0xCF) | (full_ && !from_mouse_) << 4 | (full_ && from_mouse_) << 5)); break;
        case 0xDD: case 0xDF: output_port_ = uint8_t((output_port_ & ~2) | (v & 2)); m_.set_a20(0, v & 2); break;
        case 0xF0 ... 0xFF: if (!(v & 1)) m_.request_reset(); break;  // pulses output lines, line 0 is reset
    }
}

void Keyboard::data(uint8_t v) {
    const int c = waiting_;
    waiting_ = -1;
    if (c < 0) {
        mode_ &= uint8_t(~M_KBD_OFF);
        keyboard_byte(v);
    } else if (c == 0x60) {
        mode_ = v;
        update_irqs();
        if (!full_) m_.clock.after(timer_, 10 * kMicrosecond);  // something may have been held back
    } else if (c < 0x80) {
        ram_[c & 31] = v;
    } else if (c == 0xD1) {
        output_port_ = v;
        m_.set_a20(0, v & 2);
        if (!(v & 1)) m_.request_reset();
    } else if (c == 0xD2) {
        kbd_.push_front(v);
    } else if (c == 0xD3) {
        aux_.push_front(v);
    } else {
        mode_ &= uint8_t(~M_AUX_OFF);
        mouse_byte(v);
    }
}

// --- keyboard

void Keyboard::keyboard_byte(uint8_t v) {
    const int c = kbd_command_;
    kbd_command_ = -1;
    if (v < 0xED && c >= 0) {
        kbd_.push_back(kAck);
        if (c == 0xED) leds_ = v & 7;
        if (c == 0xF3) repeat_rate_ = v & 0x7F;
        if (c == 0xF0) {
            if (v == 0) kbd_.push_back(set_);
            else if (v <= 3) set_ = v;
        }
        return;
    }
    kbd_.clear();
    switch (v) {
        case 0xED: case 0xF0: case 0xF3: kbd_command_ = v; kbd_.push_back(kAck); break;
        case 0xEE: kbd_.push_back(0xEE); break;
        case 0xF2: kbd_.insert(kbd_.end(), {kAck, 0xAB, 0x83}); break;
        case 0xF4: scanning_ = true; kbd_.push_back(kAck); break;
        case 0xF5: case 0xF6: scanning_ = v == 0xF6; set_ = 2; leds_ = 0; repeat_rate_ = 0x2B; held_ = 0; kbd_.push_back(kAck); break;
        case 0xFF: scanning_ = true; set_ = 2; leds_ = 0; repeat_rate_ = 0x2B; held_ = 0; kbd_.insert(kbd_.end(), {kAck, 0xAA}); break;
        case 0xFE: kbd_.push_back(buffer_); break;
        case 0xF7 ... 0xFD: kbd_.push_back(kAck); break;
        default: kbd_.push_back(0xFE); break;
    }
}

void Keyboard::send_key(uint8_t code, bool extended, bool down) {
    if (set_ == 1) {
        if (extended) kbd_.push_back(0xE0);
        kbd_.push_back(uint8_t(to_set1(code) | (down ? 0 : 0x80)));
        return;
    }
    if (extended) kbd_.push_back(0xE0);
    if (!down) kbd_.push_back(0xF0);
    kbd_.push_back(code);
}

void Keyboard::key(uint16_t code, bool down) {
    if (down && code != 0xE11D) {
        held_ = code;
        m_.clock.after(repeat_timer_, ((repeat_rate_ >> 5) + 1) * 250 * kMillisecond);
    } else if (code == held_) {
        held_ = 0;
        m_.clock.cancel(repeat_timer_);
    }
    if (!scanning_ || kbd_.size() > 64) return;
    if (code == 0xE11D) {  // Pause sends everything at once
        if (down && set_ != 1) kbd_.insert(kbd_.end(), {0xE1, 0x14, 0x77, 0xE1, 0xF0, 0x14, 0xF0, 0x77});
        if (down && set_ == 1) kbd_.insert(kbd_.end(), {0xE1, 0x1D, 0x45, 0xE1, 0x9D, 0xC5});
    } else if (code == 0xE037) {  // Print Screen pretends that Shift is held
        if (down) send_key(0x12, true, true);
        send_key(0x7C, true, down);
        if (!down) send_key(0x12, true, false);
    } else {
        send_key(to_set2(uint8_t(code)), code >> 8 == 0xE0, down);
    }
    if (!full_ && !Clock::armed(timer_)) m_.clock.after(timer_, kByteTime);
}

void Keyboard::repeat() {
    if (!held_) return;
    const uint16_t code = held_;
    if (kbd_.empty()) key(code, true);  // not while the guest is still busy with the last one
    m_.clock.after(repeat_timer_, ((8 + (repeat_rate_ & 7)) << (repeat_rate_ >> 3 & 3)) * 4170 * kMicrosecond);
}

// --- mouse

void Keyboard::mouse_defaults() {
    rate_ = 100;
    resolution_ = 2;
    reporting_ = remote_ = scaling_ = wrap_ = false;
    dx_ = dy_ = wheel_ = 0;
}

void Keyboard::mouse_byte(uint8_t v) {
    if (wrap_ && v != 0xFF && v != 0xEC) { aux_.push_back(v); return; }
    const int c = aux_command_;
    aux_command_ = -1;
    aux_.clear();
    aux_.push_back(kAck);
    if (c == 0xE8) { resolution_ = v & 3; return; }
    if (c == 0xF3) {
        rate_ = v;
        rates_[0] = rates_[1];
        rates_[1] = rates_[2];
        rates_[2] = v;
        if (rates_[0] == 200 && rates_[1] == 100 && rates_[2] == 80) id_ = 3;  // the knock that turns on the wheel
        return;
    }
    switch (v) {
        case 0xE6: scaling_ = false; break;
        case 0xE7: scaling_ = true; break;
        case 0xE8: case 0xF3: aux_command_ = v; break;
        case 0xE9: aux_.insert(aux_.end(), {uint8_t(remote_ << 6 | reporting_ << 5 | scaling_ << 4 | (buttons_ & 1) << 2 | (buttons_ >> 2 & 1) << 1 | (buttons_ >> 1 & 1)), resolution_, rate_}); break;
        case 0xEA: remote_ = false; break;
        case 0xEB: mouse_packet(); break;
        case 0xEC: wrap_ = false; break;
        case 0xEE: wrap_ = true; break;
        case 0xF0: remote_ = true; break;
        case 0xF2: aux_.push_back(id_); break;
        case 0xF4: reporting_ = true; dx_ = dy_ = wheel_ = 0; break;
        case 0xF5: reporting_ = false; break;
        case 0xF6: mouse_defaults(); break;
        case 0xFF: mouse_defaults(); id_ = 0; aux_.insert(aux_.end(), {0xAA, 0x00}); break;
        default: aux_.back() = 0xFE; break;
    }
}

// Adds a movement packet to the queue. When reporting, only if something changed.
void Keyboard::mouse_packet() {
    if (aux_.empty() && !dx_ && !dy_ && !wheel_ && buttons_ == sent_buttons_) return;
    const int dx = std::clamp(dx_, -255, 255), dy = std::clamp(dy_, -255, 255), wheel = std::clamp(wheel_, -8, 7);
    dx_ -= dx;
    dy_ -= dy;
    wheel_ -= wheel;
    sent_buttons_ = buttons_;
    aux_.push_back(uint8_t((dy < 0) << 5 | (dx < 0) << 4 | 8 | (buttons_ & 7)));
    aux_.push_back(uint8_t(dx));
    aux_.push_back(uint8_t(dy));
    if (id_ == 3) aux_.push_back(uint8_t(-wheel));
}

void Keyboard::mouse(int dx, int dy, int wheel, int buttons) {
    dx_ += dx;
    dy_ += dy;
    wheel_ += wheel;
    buttons_ = buttons;
    if (reporting_ && !full_ && !Clock::armed(timer_)) m_.clock.after(timer_, kByteTime);
}

// --- save states

void Keyboard::state(StateIo& s) {
    s(mode_, output_port_, buffer_, full_, from_mouse_, from_controller_, last_was_command_, waiting_, ram_, break_prefix_);
    s.list(answers_);
    s.list(kbd_);
    s(kbd_command_, scanning_, set_, leds_, repeat_rate_, held_);
    s.list(aux_);
    s(aux_command_, rate_, resolution_, id_, rates_, reporting_, remote_, scaling_, wrap_, dx_, dy_, wheel_, buttons_, sent_buttons_);
    s(timer_.when, repeat_timer_.when);
}

}  // namespace emu
