// See "Intel 82801AA (ICH) I/O Controller Hub", chapter 13, and "Audio Codec '97", revision 2.1
#include <algorithm>
#include <cmath>
#include <cstring>

#include "../machine/machine.h"

namespace emu {
namespace {
enum Controller { LIST = 0, CURRENT = 4, LAST = 5, STATUS = 6, LEFT = 8, NEXT = 0x0A, CONTROL = 0x0B, GLOBAL_CONTROL = 0x2C, GLOBAL_STATUS = 0x30, IN_USE = 0x34 };
enum Codec { CAPABILITIES = 0x00, MASTER = 0x02, MICROPHONE_VOLUME = 0x0E, WAVE = 0x18, RECORD_FROM = 0x1A, RECORD_GAIN = 0x1C, POWER = 0x26, EXTRAS = 0x28, EXTRAS_ON = 0x2A, OUTPUT_RATE = 0x2C, INPUT_RATE = 0x32, MAKER = 0x7C };
constexpr int kCodecBytes = 256, kControllerBytes = 64;
constexpr uint64_t kPicoseconds = 1000ull * kSecond;

// Volumes and switches that exist, their bits and what they are after a reset
constexpr struct { uint8_t at; uint16_t bits, first; } kVolumes[] = {
    {MASTER, 0x9F1F, 0x8000}, {0x06, 0x801F, 0x8000}, {0x0A, 0x801E, 0x0000}, {0x0C, 0x801F, 0x8008}, {MICROPHONE_VOLUME, 0x805F, 0x8008}, {0x10, 0x9F1F, 0x8808}, {0x12, 0x9F1F, 0x8808},
    {0x14, 0x9F1F, 0x8808}, {0x16, 0x9F1F, 0x8808}, {WAVE, 0x9F1F, 0x8808}, {RECORD_FROM, 0x0707, 0x0000}, {RECORD_GAIN, 0x8F0F, 0x8000}, {0x20, 0x8380, 0x0000}};
}  // namespace

Ac97::Ac97(Machine& m) : m_(m) {
    identify(0x8086, 0x2415, 0x040100, 2);
    set(0x10, 1, 4);
    set(0x14, 1, 4);
    allow(0x10, 0xFFFFFF00, 4);  // not 0xFF00 as in the original: SeaBIOS could not find out the size
    allow(0x14, 0xFFFFFFC0, 4);
    allow(0x04, 0x0005, 2);
    reg[0x3D] = 1;
    m.pci.attach(kSlot, 0, this);
    for (int n = 0; n < ENGINES; n++) {
        engines_[n].timer.fire = [this, n] { step(n); };
        m.clock.add(engines_[n].timer);
    }
}

void Ac97::reset() {
    set(0x04, 0, 2);
    set(0x06, 0x0280, 2);
    set(0x10, 1, 4);
    set(0x14, 1, 4);
    changed(0x04);
    control_ = 0;
    busy_ = failed_ = false;
    for (Engine& e : engines_) { e.control = 0; restart(e); }
    piece_ = Piece{};
    reset_codec();
    update_irq();
}

void Ac97::changed(int at) {
    if (at > 0x07 && (at < 0x10 || at > 0x17)) return;
    const auto move = [&](uint16_t& now, int base, int mask, int count) {
        const uint16_t ports = reg[4] & 1 ? uint16_t(get32(base) & uint32_t(mask)) : 0;
        if (ports == now) return;
        if (now) m_.map_io(nullptr, now, count);
        now = ports;
        if (now) m_.map_io(this, now, count);
    };
    move(codec_ports_, 0x10, 0xFF00, kCodecBytes);
    move(controller_ports_, 0x14, 0xFFC0, kControllerBytes);
}

// --- buffers

void Ac97::restart(Engine& e) {
    m_.clock.cancel(e.timer);
    e.list = e.address = 0;
    e.current = e.last = e.next = 0;
    e.status = HALTED;
    e.control &= LAST_INTERRUPT | MISSED_INTERRUPT | BUFFER_INTERRUPT;
    e.left = 0;
    e.tell = false;
}

void Ac97::advance(Engine& e) {
    for (int n = 0; n < 32; n++) {  // empty buffers are over at once
        e.current = e.next;
        e.next = (e.next + 1) & 31;
        uint32_t entry[2];
        m_.dma_read(e.list + 8u * e.current, entry, sizeof entry);
        e.address = entry[0] & ~1u;
        e.left = uint16_t(entry[1]);
        e.tell = entry[1] >> 31;
        if (e.left) return;
        finish(e);
        if (e.status & HALTED) return;
    }
}

void Ac97::finish(Engine& e) {
    if (e.tell) e.status |= BUFFER_DONE;
    if (e.current == e.last) e.status |= LAST_DONE | AT_LAST | HALTED;
}

uint32_t Ac97::rate(int which) const { return which == MICROPHONE ? 48000 : codec_[(which == INPUT ? INPUT_RATE : OUTPUT_RATE) / 2]; }

void Ac97::step(int which) {
    Engine& e = engines_[which];
    if (which == OUTPUT) { m_.audio.update(); piece_.over(); }
    if (!(e.control & RUN) || e.status & HALTED) return;
    if (!e.left) {
        finish(e);
        if (!(e.status & HALTED)) advance(e);
        update_irq();
        if (e.status & HALTED) return;
    }
    const uint32_t hertz = rate(which), samples = std::min<uint32_t>(hertz / 1000 * 2, e.left);
    const uint32_t frames = samples ? (samples + 1) / 2 : hertz / 1000;  // nothing: all buffers are empty
    uint8_t data[4 * 48] = {};
    if (reg[4] & 4) {  // the system lets the card use the memory
        if (which == OUTPUT) {
            m_.dma_read(e.address, data, samples * 2);
        } else {
            if (which == INPUT) {
                int16_t heard[2 * 48];
                m_.microphone.record(heard, frames, hertz, input_gain_);
                for (uint32_t n = 0; n < 2 * frames; n++) { data[2 * n] = uint8_t(heard[n]); data[2 * n + 1] = uint8_t(heard[n] >> 8); }
            }
            m_.cpu.dma_write(e.address, data, samples * 2);
        }
    }
    e.address += samples * 2;
    e.left = uint16_t(e.left - samples);
    // Right after the part before, without rounding errors that add up. Or now, if there was a pause
    const uint64_t now = m_.clock.now_ps(), start = e.due + kPicoseconds / 10000 < now ? now : e.due;
    e.due = start + frames * kPicoseconds / hertz;
    if (which == OUTPUT) {
        for (uint32_t n = 0; n < 2 * frames; n++) piece_.samples.push_back(int16_t(data[2 * n] | data[2 * n + 1] << 8));
        piece_.start = start;
        piece_.end = e.due;
    }
    m_.clock.at(e.timer, e.due / 1000 + 1);
}

void Ac97::update_irq() {
    bool on = false;
    for (const Engine& e : engines_)
        on |= (e.status & LAST_DONE && e.control & LAST_INTERRUPT) || (e.status & BUFFER_DONE && e.control & BUFFER_INTERRUPT) || (e.status & MISSED && e.control & MISSED_INTERRUPT);
    m_.pci.set_irq(kSlot, 0, on);
}

// --- registers of the controller

uint8_t Ac97::controller_read(int at) {
    const auto byte = [at](uint32_t v) { return uint8_t(v >> 8 * (at & 3)); };
    if (at < 16 * ENGINES && (at & 15) < 12) {
        const Engine& e = engines_[at >> 4];
        switch (at & 15) {
            case LIST: case LIST + 1: case LIST + 2: case LIST + 3: return byte(e.list);
            case CURRENT: return e.current;
            case LAST: return e.last;
            case STATUS: return e.status;
            case LEFT: case LEFT + 1: return byte(e.left);
            case NEXT: return e.next;
            case CONTROL: return e.control;
            default: return 0;
        }
    }
    if (at >> 2 == GLOBAL_CONTROL >> 2) return byte(control_);
    if (at >> 2 == GLOBAL_STATUS >> 2) {
        uint32_t v = uint32_t(linked()) << 8 | uint32_t(failed_) << 15;
        for (int n = 0; n < ENGINES; n++) if (engines_[n].status & (LAST_DONE | BUFFER_DONE | MISSED)) v |= 1u << (5 + n);
        return byte(v);
    }
    if (at != IN_USE) return 0;
    const uint8_t was = busy_;  // the first one who looks may use the codec
    busy_ = true;
    return was;
}

void Ac97::controller_write(int at, uint8_t v) {
    if (at < 16 * ENGINES && (at & 15) < 12) {
        Engine& e = engines_[at >> 4];
        switch (at & 15) {
            case LIST: case LIST + 1: case LIST + 2: case LIST + 3: {
                const int shift = 8 * (at & 3);
                e.list = ((e.list & ~(0xFFu << shift)) | uint32_t(v) << shift) & ~7u;
                break;
            }
            case LAST:
                e.last = v & 31;
                // More buffers after the last one was over: go on
                if (e.status & AT_LAST && e.last != e.current) {
                    e.status &= uint8_t(~AT_LAST);
                    if (e.control & RUN) {
                        e.status &= uint8_t(~HALTED);
                        advance(e);
                        if (!(e.status & HALTED)) step(at >> 4);
                        update_irq();
                    }
                }
                break;
            case STATUS: e.status &= uint8_t(~(v & (LAST_DONE | BUFFER_DONE | MISSED))); update_irq(); break;  // a 1 clears
            case CONTROL:
                if (v & RESET && !(v & RUN)) {
                    if (at >> 4 == OUTPUT) { m_.audio.update(); piece_.over(); }
                    restart(e);
                    e.control = v & (LAST_INTERRUPT | MISSED_INTERRUPT | BUFFER_INTERRUPT);
                } else {
                    const bool on = v & RUN && !(e.control & RUN);
                    e.control = v & 0x1D;
                    if (!(v & RUN)) {
                        e.status |= HALTED;
                    } else if (on && !(e.status & AT_LAST)) {
                        e.status &= uint8_t(~HALTED);
                        if (!e.left) advance(e);
                        if (!(e.status & HALTED) && !Clock::armed(e.timer)) step(at >> 4);
                    }
                }
                update_irq();
                break;
            default: break;
        }
    } else if (at >> 2 == GLOBAL_CONTROL >> 2) {
        const int shift = 8 * (at & 3);
        control_ = (control_ & ~(0xFFu << shift)) | (uint32_t(v) << shift & 0x0000003Bu);  // bit 2, a warm reset, is over at once
        if (at == GLOBAL_CONTROL && !(v & 2)) reset_codec();
    } else if (at == GLOBAL_STATUS + 1 && v & 0x80) {
        failed_ = false;
    } else if (at == IN_USE && v & 1) {
        busy_ = false;
    }
}

// --- codec

void Ac97::reset_codec() {
    m_.audio.update();
    std::memset(codec_, 0, sizeof codec_);
    for (const auto& v : kVolumes) codec_[v.at / 2] = v.first;
    codec_[POWER / 2] = 0x000F;
    codec_[EXTRAS / 2] = 0x0001;  // other sample rates than 48000
    codec_[OUTPUT_RATE / 2] = codec_[INPUT_RATE / 2] = 48000;
    codec_[MAKER / 2] = 0x8384;   // SigmaTel STAC9700
    codec_[MAKER / 2 + 1] = 0x7600;
    volumes();
}

uint16_t Ac97::codec_read(int at) const { return at < 0x80 ? codec_[at / 2] : 0; }

void Ac97::codec_write(int at, uint16_t v) {
    if (at >= 0x80) return;
    uint16_t& to = codec_[at / 2];
    for (const auto& known : kVolumes) {
        if (known.at != at) continue;
        // A volume with one more bit than there are steps: as quiet as possible
        if (at == MASTER || at == 0x06) v = uint16_t((v & 0x2000 ? v | 0x1F00 : v) | (v & 0x20 ? 0x1F : 0));
        m_.audio.update();
        to = v & known.bits;
        return volumes();
    }
    switch (at) {
        case CAPABILITIES: reset_codec(); break;
        case POWER:  // what is switched off is not ready
            m_.audio.update();
            to = uint16_t((v & 0xFF00) | (0x0F & ~(v >> 8)));
            volumes();
            break;
        case EXTRAS_ON:
            m_.audio.update();
            to = v & 1;
            if (!to) codec_[OUTPUT_RATE / 2] = codec_[INPUT_RATE / 2] = 48000;
            break;
        case OUTPUT_RATE: case INPUT_RATE:
            if (!(codec_[EXTRAS_ON / 2] & 1)) break;
            m_.audio.update();
            to = std::clamp<uint16_t>(v, 8000, 48000);
            break;
        default: break;
    }
}

void Ac97::volumes() {
    const uint16_t master = codec_[MASTER / 2], wave = codec_[WAVE / 2];
    const bool on = !((master | wave) & 0x8000) && (codec_[POWER / 2] & 0x0E) == 0x0E;
    const uint16_t from = codec_[RECORD_FROM / 2], record = codec_[RECORD_GAIN / 2];
    const int boost = codec_[MICROPHONE_VOLUME / 2] & 0x40 ? 20 : 0;  // dB, not for the line input. The volume there is only for hearing oneself
    const bool listens = !(record & 0x8000) && (codec_[POWER / 2] & 0x0D) == 0x0D;
    for (int side = 0; side < 2; side++) {
        const int input = from >> (side ? 0 : 8) & 7;
        input_gain_[side] = listens && (input == 0 || input == 4) ? int32_t(std::lround(std::pow(10, ((input ? 0 : boost) + 1.5 * (record >> (side ? 0 : 8) & 15)) / 20) * 65536)) : 0;
        const int shift = side ? 0 : 8, steps = (master >> shift & 31) + (wave >> shift & 31) - 8;  // of 1.5 dB, the loudest is +12
        gain_[side] = on ? int32_t(std::lround(std::pow(10, -1.5 * steps / 20) * 65536)) : 0;
    }
}

void Ac97::mix(uint64_t first, int count, int32_t* to) {
    if (linked()) piece_.mix(first, count, to, rate(OUTPUT), gain_, 16);
}

// --- ports

uint32_t Ac97::io_read(uint16_t port, int size) {
    uint32_t v = 0;
    if (const int at = port - codec_ports_; codec_ports_ && at >= 0 && at < kCodecBytes) {
        busy_ = false;
        if (!linked()) { failed_ = true; return ~0u; }
        for (int n = 0; n < size; n++) v |= uint32_t(codec_read((at + n) & ~1) >> 8 * ((at + n) & 1) & 0xFF) << 8 * n;
        return v;
    }
    const int at = port - controller_ports_;
    for (int n = 0; n < size; n++) v |= uint32_t(at + n < kControllerBytes ? controller_read(at + n) : 0xFF) << 8 * n;
    return v;
}

void Ac97::io_write(uint16_t port, uint32_t value, int size) {
    if (const int at = port - codec_ports_; codec_ports_ && at >= 0 && at < kCodecBytes) {
        busy_ = false;
        if (!linked()) return;
        if (size == 1) return codec_write(at & ~1, uint16_t(at & 1 ? (codec_read(at & ~1) & 0xFF) | value << 8 : (codec_read(at) & 0xFF00) | (value & 0xFF)));
        for (int n = 0; n < size; n += 2) codec_write((at + n) & ~1, uint16_t(value >> 8 * n));
        return;
    }
    const int at = port - controller_ports_;
    for (int n = 0; n < size && at + n < kControllerBytes; n++) controller_write(at + n, uint8_t(value >> 8 * n));
}

// --- save states

void Ac97::state(StateIo& s) {
    s(reg);
    for (Engine& e : engines_) {
        s(e.list, e.current, e.last, e.next, e.status, e.control, e.address, e.left, e.tell, e.due, e.timer.when);
        s.check(e.current < 32 && e.last < 32 && e.next < 32);
    }
    s(control_, busy_, failed_, codec_);
    piece_.state(s);
    for (int at : {OUTPUT_RATE, INPUT_RATE}) s.check(codec_[at / 2] >= 8000 && codec_[at / 2] <= 48000);
    if (!s.loading) return;
    changed(0x04);
    volumes();
    update_irq();
}

}  // namespace emu
