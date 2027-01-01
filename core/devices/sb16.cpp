// See "Creative Sound Blaster Series Hardware Programming Guide"
#include <algorithm>
#include <cmath>

#include "../machine/machine.h"

namespace emu {
namespace {
constexpr uint64_t kPicoseconds = 1000ull * kSecond;  // in a second
}

Sb16::Sb16(Machine& m) : m_(m) {
    m.map_io(this, 0x220, 16);
    m.map_io(this, 0x330, 2);
    m.map_io(this, 0x388, 4);
    timer_.fire = [this] { next(); };
    m.clock.add(timer_);
}

void Sb16::reset() {
    reset_mixer();
    mixer_[0x80] = 2;     // interrupt 5
    mixer_[0x81] = 0x22;  // DMA 1 and 5
    pending_ = 0;
    line_ = 5;
    reset_dsp();
    replies_.clear();
    resetting_ = speaker_ = false;
    last_reply_ = test_ = 0;
    rate_ = 11025;
    block_ = 0;
    fm_.reset();
    fm_index_ = 0;
    fm_control_ = fm_flags_ = 0;
    fm_timer_[0] = fm_timer_[1] = 0;
    midi_waiting_ = midi_uart_ = false;
}

// --- interrupts

void Sb16::interrupt(uint8_t which, bool on) {
    pending_ = on ? pending_ | which : pending_ & uint8_t(~which);
    const uint8_t select = mixer_[0x80];
    const int line = select & 2 ? 5 : select & 4 ? 7 : select & 8 ? 10 : select & 1 ? 9 : 0;
    if (line != line_ && line_) m_.pic.set(line_, false);
    line_ = line;
    if (line_) m_.pic.set(line_, pending_ != 0);
}

// --- DSP

void Sb16::reset_dsp() {
    m_.clock.cancel(timer_);
    now_ = Transfer{};
    end_repeat_ = false;
    piece_.clear();
    before_[0] = before_[1] = 0;
    needed_ = have_ = 0;
    replies_.clear();
    interrupt(IRQ8 | IRQ16, false);
}

// Number of bytes that follow a command
static uint8_t parameters(uint8_t command) {
    if (command >= 0xB0 && command < 0xD0) return 3;
    switch (command) {
        case 0x10: case 0x38: case 0x40: case 0x04: case 0x08: case 0x0F: case 0xE0: case 0xE2: case 0xE4: case 0xF9: return 1;
        case 0x14: case 0x15: case 0x16: case 0x17: case 0x24: case 0x41: case 0x42: case 0x48: case 0x74: case 0x75: case 0x76: case 0x77: case 0x80:
        case 0x91: case 0x99: case 0x05: case 0x0E: return 2;
        default: return 0;
    }
}

void Sb16::dsp_write(uint8_t v) {
    if (!needed_) {
        command_ = v;
        needed_ = parameters(v);
        have_ = 0;
    } else {
        parameters_[have_++] = v;
        needed_--;
    }
    if (!needed_) execute();
}

void Sb16::direct(int16_t v) {
    now_ = Transfer{};
    m_.clock.cancel(timer_);
    piece_.assign(2, v);
    before_[0] = before_[1] = v;
    piece_start_ = piece_end_ = m_.clock.now_ps();
}

void Sb16::execute() {
    const uint32_t word = parameters_[0] | uint32_t(parameters_[1]) << 8;
    Transfer t;
    if (command_ >= 0xB0 && command_ < 0xD0) {  // 16 and 8 bits: command, mode, length
        t.wide = command_ < 0xC0;
        t.input = command_ & 8;
        t.repeat = command_ & 4;
        t.stereo = parameters_[0] & 0x20;
        t.is_signed = parameters_[0] & 0x10;
        return start(t, (parameters_[1] | uint32_t(parameters_[2]) << 8) + 1);
    }
    switch (command_) {
        case 0x08: reply(0xFF); break;  // the optional effects chip (ASP), which is not there
        case 0x0F: reply(parameters_[0] == 9 ? 0xF8 : 0xFF); break;
        case 0x10: direct(int16_t((parameters_[0] - 128) << 8)); break;
        case 0x14: case 0x15: case 0x91: start(t, word + 1); break;
        case 0x1C: case 0x90: t.repeat = true; start(t, block_ + 1); break;
        case 0x24: case 0x99: t.input = true; start(t, word + 1); break;
        case 0x2C: case 0x98: t.input = t.repeat = true; start(t, block_ + 1); break;
        case 0x16: case 0x17: case 0x74: case 0x75: case 0x76: case 0x77: case 0x1F: case 0x7D: case 0x7F:  // ADPCM. Odd: with a reference byte first
            t.packed = (command_ & 0xF0) == 0x10 ? 2 : (command_ & 7) >= 6 ? 3 : 4;
            t.repeat = (command_ & 0x0F) > 8;
            if (command_ & 1) { want_reference_ = true; step_ = 1; }
            start(t, (t.repeat ? block_ : word) + 1);
            break;
        case 0x20: reply(0x80); break;
        case 0x38: break;  // MIDI
        case 0x40: rate_ = std::clamp(1000000u / (256u - parameters_[0]), 1000u, 48000u); break;
        case 0x41: case 0x42: rate_ = std::clamp(parameters_[0] * 256u + parameters_[1], 1000u, 48000u); break;
        case 0x48: block_ = word; break;
        case 0x80: t.silence = true; start(t, word + 1); break;
        case 0xD0: if (!now_.wide) now_.paused = true; break;
        case 0xD5: if (now_.wide) now_.paused = true; break;
        case 0xD4: case 0xD6:
            if (now_.running && now_.paused && now_.wide == (command_ == 0xD6)) {
                now_.paused = false;
                if (!Clock::armed(timer_)) next();
            }
            break;
        case 0xD1: speaker_ = true; break;
        case 0xD3: speaker_ = false; break;
        case 0xD8: reply(speaker_ ? 0xFF : 0); break;
        case 0xD9: case 0xDA: if (now_.wide == (command_ == 0xD9)) end_repeat_ = true; break;
        case 0xE0: reply(uint8_t(~parameters_[0])); break;
        case 0xE1: reply(4); reply(5); break;
        case 0xE3: for (char c : std::string("COPYRIGHT (C) CREATIVE TECHNOLOGY LTD, 1992.")) reply(uint8_t(c)); reply(0); break;
        case 0xE4: test_ = parameters_[0]; break;
        case 0xE8: reply(test_); break;
        case 0xF2: interrupt(IRQ8, true); break;
        case 0xF3: interrupt(IRQ16, true); break;
        case 0xF8: reply(0); break;
        case 0xF9:  // the sound processor's own memory. The driver of Windows 98 only works with a card that has these values there
            reply(parameters_[0] == 0x0E ? 0xFF : parameters_[0] == 0x0F ? 0x07 : parameters_[0] == 0x37 ? 0x38 : 0);
            break;
        case 0xFB: reply(uint8_t(now_.running && !now_.wide) | uint8_t(now_.running && now_.wide) << 2); break;
    }
}

void Sb16::start(const Transfer& t, uint32_t units) {
    const bool going = now_.running && Clock::armed(timer_);
    now_ = t;
    now_.running = true;
    now_.length = now_.left = units;
    end_repeat_ = false;
    if (going) return;  // a program may start the next block a little before the end of this piece
    piece_.clear();
    piece_end_ = m_.clock.now_ps();
    next();
}

int Sb16::dma_channel() const {
    const uint8_t select = mixer_[0x81];
    if (now_.wide) for (int n : {5, 6, 7}) if (select >> n & 1) return n;
    for (int n : {0, 1, 3}) if (select >> n & 1) return n;
    return -1;
}

size_t Sb16::fetch(uint8_t* to, size_t bytes) {
    const int channel = dma_channel();
    size_t got = 0;
    while (channel >= 0 && got < bytes) {
        bool done;
        const size_t n = now_.input ? m_.dma.to_memory(channel, to + got, bytes - got, done) : m_.dma.from_memory(channel, to + got, bytes - got, done);
        if (!n) break;
        got += n;
    }
    return got;
}

// ADPCM: each code moves the sample by a multiple of a step, and large moves make the step larger
void Sb16::unpack(uint8_t v) {
    if (want_reference_) { reference_ = v; want_reference_ = false; return; }
    const int bits = now_.packed, largest = bits == 4 ? 8 : bits == 3 ? 16 : 32;
    for (int at = 8; at > 0; at -= bits) {
        const int code = (at >= bits ? v >> (at - bits) : v << (bits - at)) & ((1 << bits) - 1);
        const int sign = code >> (bits - 1), size = code & ((1 << (bits - 1)) - 1);
        const int move = (2 * size + 1) * step_ / 2;
        reference_ = uint8_t(std::clamp(reference_ + (sign ? -move : move), 0, 255));
        if (size >= (bits == 4 ? 5 : bits == 3 ? 3 : 1)) step_ = uint8_t(std::min(step_ * 2, largest));
        else if (size == 0) step_ = uint8_t(std::max(step_ / 2, 1));
        const int16_t s = int16_t((reference_ - 128) << 8);
        piece_.insert(piece_.end(), 2, s);
    }
}

void Sb16::next() {
    m_.audio.update();
    if (!now_.running) return;
    if (!piece_.empty()) { before_[0] = piece_[piece_.size() - 2]; before_[1] = piece_.back(); }
    if (!now_.left) {
        if (!now_.repeat || end_repeat_) now_.running = false;
        now_.left = now_.length;
        end_repeat_ = false;
        interrupt(now_.wide ? IRQ16 : IRQ8, true);
    }
    piece_.clear();
    if (!now_.running || now_.paused) return;  // the last level stays
    const uint32_t channels = now_.stereo ? 2 : 1, size = now_.wide ? 2 : 1;
    uint32_t units = std::max(rate_ / 1000, 1u) * channels;
    if (now_.packed) units = std::max(units * now_.packed / 8, 1u);
    units = std::min(units, now_.left);
    uint8_t data[4 * 64] = {};
    if (now_.input && !now_.is_signed && !now_.wide) std::fill(data, data + sizeof data, uint8_t(0x80));
    const uint32_t got = now_.silence ? units : uint32_t(fetch(data, units * size)) / size;
    now_.left -= got;
    if (now_.input || now_.silence) {
        piece_.assign(std::max(got / channels, 1u) * 2, 0);
    } else if (now_.packed) {
        for (uint32_t n = 0; n < got; n++) unpack(data[n]);
    } else {
        const auto at = [&](uint32_t n) {
            if (now_.wide) return int16_t((data[2 * n] | data[2 * n + 1] << 8) ^ (now_.is_signed ? 0 : 0x8000));
            return int16_t((data[n] ^ (now_.is_signed ? 0 : 0x80)) << 8);
        };
        for (uint32_t n = 0; n + channels <= got; n += channels) { piece_.push_back(at(n)); piece_.push_back(at(n + channels - 1)); }
    }
    if (!got) {  // the DMA controller is not ready: silence, and try again
        piece_start_ = m_.clock.now_ps();
        piece_end_ = piece_start_ + kPicoseconds / 2000;
        piece_.clear();
    } else {
        // Right after the piece before, without rounding errors that add up. Or now, if there was a pause
        if (piece_end_ + kPicoseconds / 10000 < m_.clock.now_ps()) piece_end_ = m_.clock.now_ps();
        piece_start_ = piece_end_;
        piece_end_ = piece_start_ + std::max<uint64_t>(piece_.size() / 2, 1) * kPicoseconds / rate_;
    }
    m_.clock.at(timer_, piece_end_ / 1000 + 1);
}

// --- mixer

void Sb16::reset_mixer() {
    m_.audio.update();
    const uint8_t irq = mixer_[0x80], dma = mixer_[0x81];
    std::fill(std::begin(mixer_), std::end(mixer_), uint8_t(0));
    mixer_[0x80] = irq;
    mixer_[0x81] = dma;
    // The manual says 24 of 31 for these. Creative's own programs raised them at every start, and many games rely on that.
    for (int n = 0x30; n <= 0x35; n++) mixer_[n] = 31 << 3;
    mixer_[0x3C] = 0x1F;
    mixer_[0x3D] = 0x15;
    mixer_[0x3E] = 0x0B;
    for (int n = 0x44; n <= 0x47; n++) mixer_[n] = 0x80;
    volumes();
}

void Sb16::volumes() {
    const auto gain = [&](int source, int side) {
        const auto level = [](int v) { return v ? std::exp2((v - 31) / 3.01) : 0.0; };  // steps of 2 dB
        return int32_t(std::lround(level(mixer_[0x30 + side] >> 3) * level(mixer_[source + side] >> 3) * (1 << (mixer_[0x41 + side] >> 6)) * 65536));
    };
    for (int side = 0; side < 2; side++) { voice_gain_[side] = gain(0x32, side); fm_gain_[side] = gain(0x34, side); }
}

// Registers of the Sound Blaster Pro: both sides in one byte. They lead to the same volumes.
static int old_register(uint8_t index) {
    switch (index) {
        case 0x22: return 0x30;
        case 0x04: return 0x32;
        case 0x26: return 0x34;
        case 0x28: return 0x36;
        case 0x2E: return 0x38;
        default: return 0;
    }
}

void Sb16::mixer_write(uint8_t v) {
    const uint8_t n = mixer_index_;
    if (n == 0) return reset_mixer();
    if (n == 0x82) return;
    m_.audio.update();
    if (const int both = old_register(n)) {
        mixer_[both] = uint8_t((v & 0xF0) | (v & 0x80) >> 4);
        mixer_[both + 1] = uint8_t((v & 0x0F) << 4 | (v & 8));
    } else if (n == 0x0A) {
        mixer_[0x3A] = uint8_t(v << 5);
    } else {
        mixer_[n] = v;
    }
    if (n == 0x80) interrupt(0, false);
    volumes();
}

uint8_t Sb16::mixer_read() const {
    const uint8_t n = mixer_index_;
    if (const int both = old_register(n)) return uint8_t((mixer_[both] & 0xF0) | mixer_[both + 1] >> 4);
    if (n == 0x0A) return mixer_[0x3A] >> 5;
    if (n == 0x82) return pending_;
    return mixer_[n];
}

// --- FM. Its timers do not interrupt, programs only look at the flags

void Sb16::fm_write(int bank, bool data, uint8_t v) {
    if (!data) { fm_index_ = uint16_t(bank << 8 | v); return; }
    m_.audio.update();
    const uint64_t now = m_.clock.now();
    const auto period = [&](int n) { return uint64_t(256 - fm_timer_[n]) * (n ? 16 : 4) * kSecond / Opl3::kRate; };
    if (fm_index_ == 2 || fm_index_ == 3) fm_timer_[fm_index_ - 2] = v;
    if (fm_index_ == 4) {
        fm_status();
        if (v & 0x80) { fm_flags_ = 0; return; }
        for (int n = 0; n < 2; n++) if (v >> n & 1 && !(fm_control_ >> n & 1)) fm_due_[n] = now + period(n);
        fm_control_ = v;
        return;
    }
    fm_.write(fm_index_, v);
}

uint8_t Sb16::fm_status() {
    const uint64_t now = m_.clock.now();
    for (int n = 0; n < 2; n++) {
        if (!(fm_control_ >> n & 1) || now < fm_due_[n]) continue;
        const uint64_t period = uint64_t(256 - fm_timer_[n]) * (n ? 16 : 4) * kSecond / Opl3::kRate;
        fm_due_[n] += (now - fm_due_[n]) / period * period + period;
        if (!(fm_control_ & (n ? 0x20 : 0x40))) fm_flags_ |= n ? 0x20 : 0x40;
    }
    return uint8_t(fm_flags_ | (fm_flags_ ? 0x80 : 0));
}

// --- sound

void Sb16::mix(uint64_t first, int count, int32_t* to) {
    if (!piece_.empty() || before_[0] || before_[1]) {
        const size_t frames = piece_.size() / 2;
        for (int n = 0; n < count; n++) {
            const uint64_t at = (first + uint64_t(n)) * 62500000 / 3;  // in ps
            // Straight lines between the samples. The output is one sample late, so that the next one is always known
            const uint64_t since = at > piece_start_ ? at - piece_start_ : 0;
            const uint64_t place = frames ? std::min<uint64_t>(since / 1000 * rate_ / 15259, uint64_t(frames) << 16) : 0;  // in 1/65536 samples
            const size_t k = size_t(place >> 16);
            const int32_t part = int32_t(place & 0xFFFF);
            for (size_t side = 0; side < 2; side++) {
                const int32_t a = k ? piece_[2 * (k - 1) + side] : before_[side], b = k < frames ? piece_[2 * k + side] : a;
                const int32_t v = a + int32_t((int64_t(b - a) * part) >> 16);
                to[2 * size_t(n) + side] += int32_t((int64_t(v) * voice_gain_[side]) >> 16);
            }
        }
    }
    for (int n = 0; n < count; n++) {
        const uint64_t place = (first + uint64_t(n)) * (Opl3::kRate / 12), whole = place / (Audio::kRate / 12);
        const int32_t part = int32_t(place % (Audio::kRate / 12));
        while (fm_made_ < whole + 1) {
            std::copy(std::begin(fm_last_[1]), std::end(fm_last_[1]), fm_last_[0]);
            fm_.sample(fm_last_[1][0], fm_last_[1][1]);
            fm_made_++;
        }
        for (size_t side = 0; side < 2; side++) {
            const int32_t a = fm_last_[0][side], b = fm_last_[1][side], v = a + (b - a) * part / int32_t(Audio::kRate / 12);
            if (v) to[2 * size_t(n) + side] += int32_t((int64_t(v) * fm_gain_[side]) >> 15);
        }
    }
}

// --- ports

uint32_t Sb16::io_read(uint16_t port, int) {
    switch (port) {
        case 0x220: case 0x222: case 0x228: case 0x388: case 0x38A: return fm_status();
        case 0x224: return mixer_index_;
        case 0x225: return mixer_read();
        case 0x22A:
            if (!replies_.empty()) { last_reply_ = replies_.front(); replies_.pop_front(); }
            return last_reply_;
        case 0x22C: return 0x7F;  // ready for a command
        case 0x22E: interrupt(IRQ8, false); return replies_.empty() ? 0x7F : 0xFF;
        case 0x22F: interrupt(IRQ16, false); return 0xFF;
        case 0x330:
            midi_waiting_ = false;
            interrupt(IRQ_MIDI, false);
            return midi_reply_;
        case 0x331: return midi_waiting_ ? 0x3F : 0xBF;
    }
    return 0xFF;
}

void Sb16::io_write(uint16_t port, uint32_t value, int) {
    const uint8_t v = uint8_t(value);
    switch (port) {
        case 0x220: case 0x388: case 0x228: fm_write(0, false, v); break;
        case 0x222: case 0x38A: fm_write(1, false, v); break;
        case 0x221: case 0x223: case 0x229: case 0x389: case 0x38B: fm_write(0, true, v); break;
        case 0x224: mixer_index_ = v; break;
        case 0x225: mixer_write(v); break;
        case 0x226:
            if (v & 1) {
                resetting_ = true;
            } else if (resetting_) {
                resetting_ = false;
                m_.audio.update();
                reset_dsp();
                reply(0xAA);
            }
            break;
        case 0x22C:
            m_.audio.update();
            dsp_write(v);
            break;
        case 0x331:
            if (v != 0xFF && v != 0x3F) break;
            if (midi_uart_ && v != 0xFF) break;
            midi_uart_ = v == 0x3F;
            midi_reply_ = 0xFE;
            midi_waiting_ = true;
            if (midi_uart_) interrupt(IRQ_MIDI, true);
            break;
    }
}

// --- save states

void Sb16::state(StateIo& s) {
    for (Transfer* t : {&now_}) s(t->running, t->paused, t->repeat, t->input, t->silence, t->wide, t->stereo, t->is_signed, t->packed, t->length, t->left);
    s(timer_.when, command_, needed_, have_, parameters_, resetting_, speaker_, last_reply_, test_, rate_, block_, end_repeat_);
    s.list(replies_, 64);
    s.list(piece_, 4096);
    s(piece_start_, piece_end_, before_, reference_, step_, want_reference_, pending_, line_, mixer_index_, mixer_);
    fm_.state(s);
    s(fm_index_, fm_made_, fm_last_, fm_timer_, fm_control_, fm_flags_, fm_due_, midi_reply_, midi_waiting_, midi_uart_);
    s.check(rate_ >= 1000 && rate_ <= 48000 && needed_ + have_ <= 3 && fm_index_ < 512 && piece_.size() % 2 == 0 && line_ >= 0 && line_ < 16 && step_ >= 1 &&
            (now_.packed == 0 || (now_.packed >= 2 && now_.packed <= 4)));
    if (s.loading) volumes();
}

}  // namespace emu
