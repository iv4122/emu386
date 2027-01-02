// The emulator on the PC, without a window: a terminal view, and commands for automatic runs.
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#include <map>
#include <sys/stat.h>
#include <termios.h>
#include <thread>
#include <unistd.h>

#include "machine/library.h"
#include "machine/machine.h"
#include "util/png.h"

using namespace emu;

namespace {

const char* const kUsage = R"(Usage:
  emu386 IMAGE [options]         start a system: a folder with machine.json, or a plain .img file
  emu386 [options]               start without a hard disk
  emu386 list FOLDER             show the systems in a folder
  emu386 new IMAGE MEGABYTES [NAME [SYSTEM]]   make a folder with an empty hard disk
  emu386 reset IMAGE             forget everything the guest changed
  emu386 save IMAGE NEW.img      write original plus changes as a new disk image

Options:
  --hdb FILE  --cd FILE  --fda FILE  --fdb FILE   more drives (original files are never changed)
  --stick FILE      a disk image in the second USB socket
  --camera test     a USB camera in the second socket, which shows a test picture
  --boot ORDER      c = hard disk, d = CD, a = floppy, u = USB stick, for example "dc"
  --ram MB          memory
  --profile NAME    win98: Pentium, without ACPI. nt: Pentium III with ACPI, for Windows 2000 and XP
  --mips N          guest speed in million instructions per second (default 100)
  --state FILE      continue from a saved state. Memory size and disks must be the same as before
  --temporary       start from the current state, but throw new changes to the hard disk away at the end
  --changes FILE    where changes to a plain .img file are kept (default: thrown away)
  --video CARD      vga: standard VGA. cirrus: Cirrus Logic GD5446, up to 1280x1024 and 16 million colors
  --sound CARD      none, sb16: Sound Blaster 16, or ac97: the sound of an Intel chipset, for Windows 2000 and XP
  --network CARD    none, or rtl8029: NE2000 compatible card, with the Internet connection of this PC behind it
  --usb CONTROLLER  none, or uhci: USB 1.1 with a tablet, which brings the pointer to a place on the screen
  --no-internet     the network has a router, but nothing behind it. Every run is the same then
  --local           for tests: 10.0.2.2 in the network leads to this PC itself
  --wav FILE        write everything that can be heard into a sound file
  --microphone FILE a sound file (48000 Hz, 16 bits) is heard by the microphone, again and again, while the guest records
  --firmware DIR    folder with bios.bin, bios-nt.bin, vgabios.bin and vgabios-cirrus.bin
  --bios-log        show the messages of the BIOS
  --now             with --commands: the PC's clock starts with the present time, not always with the same one
  --date YYYY-MM-DD the PC's clock starts at midnight of this day. Windows XP doesn't like to find itself in the past
  --jit N           compile blocks of instructions that have run N times into machine code of this processor (ARM64 only);
                    0: never, only interpret
  --commands        read commands from the standard input instead of showing the screen. "help" lists them
)";

const char* const kCommands = R"(  run SECONDS            let guest time pass
  wait SECONDS TEXT      until TEXT is on the screen, fails after SECONDS of guest time
  gone SECONDS TEXT      until TEXT is no longer on the screen
  type TEXT              \n is Enter, \t is Tab, \e is Esc, \\ is \
  off SECONDS            until the guest has switched itself off, fails after SECONDS of guest time
  idle SECONDS           until the guest has had almost nothing to do for 3 seconds, fails after SECONDS of guest time
  key NAME [SECONDS]     for example enter, f8, down, ctrl+alt+delete. Held down for SECONDS
  mouse DX DY [BUTTONS [WHEEL]]  move the mouse right and down. BUTTONS is held from now on: 1 left, 2 right, 4 middle. WHEEL: up is positive
  touch X Y [BUTTONS [WHEEL]]    the same with the USB tablet, to this pixel of the screen. Fails if the guest has no driver for it
  text                   print the screen
  shot FILE.png          save a picture
  fda FILE, cd FILE      change the medium ("none" = empty)
  stick FILE             change what is in the second USB socket ("none" = empty, "keyboard" = a USB keyboard, "camera")
  power                  press the power button, which asks a system with ACPI to shut down
  state FILE             save the state of the machine, to go on from there later (--state)
  status                 guest time, disk activity, CPU state
  registers              the numbers in the registers of the processor
  memory ADDRESS COUNT   show guest memory, numbers in hex
  video                  show the registers of the graphics card
  usb                    show what is connected
  quit
)";

// --- keys

const std::map<std::string, uint16_t> kKeys = {
    {"esc", 0x01}, {"backspace", 0x0E}, {"tab", 0x0F}, {"enter", 0x1C}, {"ctrl", 0x1D}, {"shift", 0x2A}, {"alt", 0x38}, {"space", 0x39},
    {"capslock", 0x3A}, {"f1", 0x3B}, {"f2", 0x3C}, {"f3", 0x3D}, {"f4", 0x3E}, {"f5", 0x3F}, {"f6", 0x40}, {"f7", 0x41}, {"f8", 0x42},
    {"f9", 0x43}, {"f10", 0x44}, {"f11", 0x57}, {"f12", 0x58}, {"numlock", 0x45}, {"scrolllock", 0x46}, {"up", 0xE048}, {"down", 0xE050},
    {"left", 0xE04B}, {"right", 0xE04D}, {"home", 0xE047}, {"end", 0xE04F}, {"pageup", 0xE049}, {"pagedown", 0xE051}, {"insert", 0xE052},
    {"delete", 0xE053}, {"win", 0xE05B}, {"print", 0xE037}, {"pause", 0xE11D},
};

// Key and Shift state for a character on a US keyboard
bool find_character(char c, uint16_t& code, bool& shift) {
    static const char* const kPlain = "\0\x1B" "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    static const char* const kShift = "\0\x1B" "!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    for (int n = 1; n < 58; n++) {
        if (n == 0x37) continue;  // * of the number pad
        if (c && (kPlain[n] == c || kShift[n] == c)) { code = uint16_t(n); shift = kPlain[n] != c; return true; }
    }
    return false;
}

// The left side of a sound file
bool read_sound(const std::string& path, std::vector<int16_t>& to) {
    std::vector<uint8_t> file;
    if (!read_file(path, file) || file.size() < 44 || std::memcmp(file.data(), "RIFF", 4) || std::memcmp(&file[8], "WAVE", 4)) return false;
    const auto number = [&](size_t at, size_t bytes) { uint32_t v = 0; std::memcpy(&v, &file[at], bytes); return v; };
    size_t channels = 0;
    for (size_t at = 12; at + 8 <= file.size();) {
        const size_t size = number(at + 4, 4), data = at + 8;
        if (!std::memcmp(&file[at], "fmt ", 4) && data + 16 <= file.size()) {
            channels = number(data + 2, 2);
            if (number(data, 2) != 1 || number(data + 4, 4) != Microphone::kRate || number(data + 14, 2) != 16) return false;
        } else if (!std::memcmp(&file[at], "data", 4) && channels) {
            for (size_t n = data; n + 2 * channels <= std::min(file.size(), data + size); n += 2 * channels) to.push_back(int16_t(number(n, 2)));
            return !to.empty();
        }
        at = data + size + size % 2;
    }
    return false;
}

// --- one running machine

struct Session {
    std::unique_ptr<Machine> machine;
    bool failed = false;

    Machine& m() { return *machine; }
    double host_seconds = 0;  // spent emulating
    FILE* wav = nullptr;
    uint32_t wav_bytes = 0;
    bool open_wav(const std::string& path) {
        wav = std::fopen(path.c_str(), "wb");
        if (!wav) return false;
        wav_head();
        m().audio.listen(true);
        return true;
    }
    void wav_head() {  // 16 bits, stereo
        const uint32_t rate = Audio::kRate;
        const struct { char riff[4]; uint32_t size; char wave[8]; uint32_t length; uint16_t format, channels; uint32_t rate, per_second; uint16_t frame, bits; char data[4]; uint32_t bytes; } head = {
            {'R', 'I', 'F', 'F'}, 36 + wav_bytes, {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}, 16, 1, 2, rate, rate * 4, 4, 16, {'d', 'a', 't', 'a'}, wav_bytes};
        static_assert(sizeof head == 44);
        std::rewind(wav);
        std::fwrite(&head, sizeof head, 1, wav);
    }
    ~Session() {
        if (!wav) return;
        wav_head();
        std::fclose(wav);
    }
    void run(uint64_t ns) {
        const auto t = std::chrono::steady_clock::now();
        if (!wav && !m().network) {
            m().run_for(ns);
        } else {
            for (uint64_t left = ns; left;) {
                const uint64_t part = std::min(left, (wav ? 100 : 5) * kMillisecond);
                const auto begin = std::chrono::steady_clock::now();
                m().run_for(part);
                left -= part;
                if (m().network && m().network->busy()) std::this_thread::sleep_until(begin + std::chrono::nanoseconds(part));  // not faster than real servers
                if (!wav) continue;
                std::vector<int16_t>& samples = m().audio.samples();
                wav_bytes += uint32_t(std::fwrite(samples.data(), 1, samples.size() * 2, wav));
                samples.clear();
            }
        }
        host_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
    }
    void press(const std::vector<uint16_t>& codes, double seconds = 0) {
        for (uint16_t c : codes) m().key(c, true);
        run(uint64_t(seconds * 1e9));
        settle();
        for (auto it = codes.rbegin(); it != codes.rend(); ++it) m().key(*it, false);
        settle();
    }
    void settle() {  // lets the guest fetch the key codes
        for (int n = 0; n < 200; n++) {
            run(10 * kMillisecond);
            if (!m().typing()) break;
        }
        run(10 * kMillisecond);
    }
    void type(char c) {
        uint16_t code;
        bool shift;
        if (!find_character(c, code, shift)) return;
        if (shift) press({0x2A, code});
        else press({code});
    }
    bool on_screen(const std::string& text) {
        for (const std::string& line : m().vga.cells().lines())
            if (line.find(text) != std::string::npos) return true;
        return false;
    }
    bool wait(double seconds, const std::string& text, bool there) {
        const uint64_t end = m().clock.now() + uint64_t(seconds * 1e9);
        while (on_screen(text) != there) {
            if (m().clock.now() >= end) return false;
            run(50 * kMillisecond);
        }
        return true;
    }
    bool wait_off(double seconds) {
        const uint64_t end = m().clock.now() + uint64_t(seconds * 1e9);
        while (!m().stopped() && m().clock.now() < end) run(50 * kMillisecond);
        return m().stopped();
    }
    bool wait_idle(double seconds) {
        const uint64_t end = m().clock.now() + uint64_t(seconds * 1e9);
        for (int quiet = 0; quiet < 6;) {
            if (m().clock.now() >= end || m().stopped()) return false;
            const uint64_t before = m().clock.instructions(), time = m().clock.now();
            run(500 * kMillisecond);
            const double busy = double(m().clock.instructions() - before) * 1000 / m().clock.speed() / double(m().clock.now() - time);
            quiet = busy < 0.1 ? quiet + 1 : 0;
        }
        return true;
    }
    void print_screen() {
        const auto lines = m().vga.cells().lines();
        if (lines.empty()) { std::puts("(graphics mode)"); return; }
        size_t last = lines.size();
        while (last && lines[last - 1].empty()) last--;
        for (size_t n = 0; n < last; n++) std::printf("|%s\n", lines[n].c_str());
    }
};

std::string temporary_folder() {
    const char* t = std::getenv("TMPDIR");
    return t && *t ? t : "/tmp";
}
std::unique_ptr<Disk> open_medium(const std::string& path, bool cd, std::string& error) {
    return Disk::open(path, cd ? Disk::Changes::None : Disk::Changes::Temporary, "", error, temporary_folder());
}

// Returns false to quit.
bool run_command(Session& s, const std::string& line) {
    std::string verb, rest;
    const size_t space = line.find(' ');
    verb = line.substr(0, space);
    if (space != std::string::npos) rest = line.substr(space + 1);
    auto seconds = [&]() {
        char* end;
        const double v = std::strtod(rest.c_str(), &end);
        rest = *end == ' ' ? end + 1 : end;
        return v;
    };
    auto result = [&](bool ok, const std::string& why) {
        if (!ok) { s.failed = true; std::printf("FAILED: %s\n", why.c_str()); }
    };
    if (verb.empty() || verb[0] == '#') return true;
    if (verb == "quit") return false;
    if (verb == "help") std::fputs(kCommands, stdout);
    else if (verb == "run") s.run(uint64_t(seconds() * 1e9));
    else if (verb == "wait" || verb == "gone") {
        const double t = seconds();
        const bool ok = s.wait(t, rest, verb == "wait");
        result(ok, line);
        if (!ok) s.print_screen();
    } else if (verb == "off" || verb == "idle") {
        const bool ok = verb == "off" ? s.wait_off(seconds()) : s.wait_idle(seconds());
        result(ok, line);
        if (!ok) s.print_screen();
    } else if (verb == "type") {
        for (size_t n = 0; n < rest.size(); n++) {
            char c = rest[n];
            if (c == '\\' && n + 1 < rest.size()) { c = rest[++n]; c = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'e' ? '\x1B' : c; }
            s.type(c);
        }
    } else if (verb == "key") {
        std::vector<uint16_t> codes;
        double seconds = 0;
        if (const size_t space = rest.find(' '); space != std::string::npos) {
            seconds = std::atof(rest.c_str() + space);
            rest.resize(space);
        }
        for (size_t at = 0; at <= rest.size();) {
            const size_t plus = std::min(rest.find('+', at + 1), rest.size());
            const std::string name = rest.substr(at, plus - at);
            uint16_t code;
            bool shift;
            if (const auto it = kKeys.find(name); it != kKeys.end()) codes.push_back(it->second);
            else if (name.size() == 1 && find_character(name[0], code, shift)) codes.push_back(code);
            else { result(false, "unknown key " + name); return true; }
            at = plus + 1;
        }
        s.press(codes, seconds);
    } else if (verb == "mouse") {
        int dx = 0, dy = 0, buttons = 0, wheel = 0;
        const int n = std::sscanf(rest.c_str(), "%d %d %d %d", &dx, &dy, &buttons, &wheel);
        if (n >= 2) s.m().keyboard.mouse(dx, -dy, -wheel, buttons);
        result(n >= 2, rest);
    } else if (verb == "touch") {
        int x = 0, y = 0, buttons = 0, wheel = 0;
        const int n = std::sscanf(rest.c_str(), "%d %d %d %d", &x, &y, &buttons, &wheel);
        Frame f;
        s.m().vga.render(f);
        const bool ok = n >= 2 && s.m().usb && s.m().usb->pointer_ready();
        if (ok) s.m().point(pointer_place(x, f.width), pointer_place(y, f.height), wheel, buttons);
        result(ok, line);
    } else if (verb == "usb") {
        std::fputs(s.m().usb ? s.m().usb->describe().c_str() : "no USB\n", stdout);
    } else if (verb == "stick") {
        std::string error = "no USB";
        std::unique_ptr<Disk> d;
        const bool ok = s.m().usb && (rest == "none" || rest == "keyboard" || rest == "camera" || (d = open_medium(rest, false, error)));
        result(ok, error);
        if (ok && rest == "keyboard") s.m().usb->plug_keyboard();
        else if (ok && rest == "camera") s.m().usb->plug_camera();
        else if (ok) s.m().usb->plug_stick(std::move(d));
    } else if (verb == "power") {
        if (s.m().power) s.m().power->press_button();
        result(s.m().power != nullptr, "only PCs with the profile nt have such a button");
    } else if (verb == "state") {
        std::string error;
        const bool ok = s.m().save_state(rest, "", error);
        result(ok, ok ? rest : error);
    } else if (verb == "text") s.print_screen();
    else if (verb == "shot") {
        Frame f;
        s.m().vga.render(f);
        const auto png = encode_png(f.width, f.height, f.rgb.data());
        result(write_file(rest, png.data(), png.size()), rest);
    } else if (verb == "fda" || verb == "cd") {
        std::string error;
        std::unique_ptr<Disk> d;
        if (rest != "none") d = open_medium(rest, verb == "cd", error);
        result(rest == "none" || d, error);
        if (rest == "none" || d) { if (verb == "cd") s.m().ide.set_cd(std::move(d)); else s.m().floppy.set_disk(0, std::move(d)); }
    } else if (verb == "status") {
        const Cpu& c = s.m().cpu;
        std::printf("guest time %.2f s, %llu sectors read, %llu written, %llu resets, CS:EIP %04X:%08X SS:ESP %04X:%08X EFLAGS %08X CR0 %08X%s\n", double(s.m().clock.now()) / 1e9,
                    (unsigned long long)s.m().ide.sectors_read(), (unsigned long long)s.m().ide.sectors_written(), (unsigned long long)s.m().resets(),
                    c.seg[CS].sel, c.eip, c.seg[SS].sel, c.r[ESP], c.get_eflags(), c.cr0, c.halted ? " halted" : "");
        const double millions = double(s.m().clock.instructions()) / 1e6;
        std::printf("%.0f million instructions in %.2f s of real time = %.0f million/s\n", millions, s.host_seconds, millions / std::max(s.host_seconds, 1e-9));
        if (const Jit* j = c.jit.get())
            std::printf("compiled: %llu blocks (%llu written out) with %llu instructions, %llu of them left to the interpreter, %.1f MB in use, all forgotten %llu times\n", (unsigned long long)j->blocks, (unsigned long long)j->wide_blocks,
                        (unsigned long long)j->instructions, (unsigned long long)j->left_to_handlers, double(j->used()) / 1e6, (unsigned long long)j->flushes);
    } else if (verb == "registers") {
        const Cpu& c = s.m().cpu;
        static const char* const kNames[] = {"EAX", "ECX", "EDX", "EBX", "ESP", "EBP", "ESI", "EDI"};
        for (int n = 0; n < 8; n++) std::printf("%s %08X ", kNames[n], c.r[n]);
        std::printf("\nCS:EIP %04X:%08X EFLAGS %08X CR0 %08X CR2 %08X CR3 %08X CR4 %08X\nDR0 %08X DR1 %08X DR2 %08X DR3 %08X DR6 %08X DR7 %08X\n", c.seg[CS].sel, c.eip, c.get_eflags(), c.cr0, c.cr2, c.cr3, c.cr4,
                    c.dr[0], c.dr[1], c.dr[2], c.dr[3], c.dr[6], c.dr[7]);
    } else if (verb == "video") {
        std::fputs(s.m().vga.describe().c_str(), stdout);
    } else if (verb == "memory") {
        char* end;
        uint32_t at = uint32_t(std::strtoul(rest.c_str(), &end, 16));
        std::vector<uint8_t> data(std::min(std::strtoul(end, nullptr, 16), 0x10000ul));
        s.m().dma_read(at, data.data(), data.size());
        for (size_t n = 0; n < data.size(); n++) {
            if (n % 16 == 0) std::printf("%s%08X:", n ? "\n" : "", uint32_t(at + n));
            std::printf(" %02X", data[n]);
        }
        std::puts("");
    } else {
        result(false, "unknown command " + verb);
    }
    return true;
}

// --- terminal view

void draw(const TextScreen& t, std::string& previous) {
    static constexpr int kAnsi[8] = {0, 4, 2, 6, 1, 5, 3, 7};
    std::string out = "\x1B[H";
    if (!t.columns) out += "\x1B[0m(graphics mode)\x1B[J";
    for (int y = 0; y < t.rows; y++) {
        int last = -1;
        for (int x = 0; x < t.columns; x++) {
            const uint16_t cell = t.cells[size_t(y * t.columns + x)];
            if (const int a = cell >> 8; a != last) {
                out += "\x1B[" + std::to_string((a & 8 ? 90 : 30) + kAnsi[a & 7]) + ";" + std::to_string(40 + kAnsi[a >> 4 & 7]) + "m";
                last = a;
            }
            out += TextScreen::utf8(uint8_t(cell));
        }
        out += "\x1B[0m\x1B[K\r\n";
    }
    if (t.columns && t.cursor >= 0 && t.cursor < t.columns * t.rows)
        out += "\x1B[" + std::to_string(t.cursor / t.columns + 1) + ";" + std::to_string(t.cursor % t.columns + 1) + "H";
    if (out == previous) return;
    previous = out;
    std::fwrite(out.data(), 1, out.size(), stdout);
    std::fflush(stdout);
}

void terminal(Session& s) {
    termios old{}, raw{};
    tcgetattr(0, &old);
    raw = old;
    cfmakeraw(&raw);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &raw);
    std::fputs("\x1B]0;emu386 - Ctrl+] quits\x07\x1B[2J", stdout);
    std::string shown;
    const auto begin = std::chrono::steady_clock::now();
    const uint64_t guest_begin = s.m().clock.now();
    uint64_t lost = 0;
    for (bool on = true; on && !s.m().stopped();) {
        char in[64];
        const ssize_t n = read(0, in, sizeof in);
        for (ssize_t k = 0; k < n; k++) {
            static const std::map<std::string, const char*> kSequences = {
                {"[A", "up"}, {"[B", "down"}, {"[C", "right"}, {"[D", "left"}, {"[H", "home"}, {"[F", "end"}, {"[5~", "pageup"}, {"[6~", "pagedown"},
                {"[2~", "insert"}, {"[3~", "delete"}, {"OP", "f1"}, {"OQ", "f2"}, {"OR", "f3"}, {"OS", "f4"}, {"[15~", "f5"}, {"[17~", "f6"},
                {"[18~", "f7"}, {"[19~", "f8"}, {"[20~", "f9"}, {"[21~", "f10"}, {"[23~", "f11"}, {"[24~", "f12"}};
            const char c = in[k];
            if (c == 0x1D) { on = false; break; }
            if (c == 0x1B && k + 1 < n) {
                bool found = false;
                for (const auto& [text, name] : kSequences)
                    if (std::string(in + k + 1, size_t(n - k - 1)).compare(0, text.size(), text) == 0) { s.press({kKeys.at(name)}); k += ssize_t(text.size()); found = true; break; }
                if (found) continue;
            }
            if (c == '\r') s.type('\n');
            else if (c == 0x7F) s.type('\b');
            else if (c > 0 && c < 27 && c != '\t') { uint16_t code; bool shift; find_character(char('a' + c - 1), code, shift); s.press({0x1D, code}); }
            else s.type(c);
        }
        s.run(20 * kMillisecond);
        draw(s.m().vga.cells(), shown);
        const uint64_t wall = uint64_t(std::chrono::nanoseconds(std::chrono::steady_clock::now() - begin).count()), guest = s.m().clock.now() - guest_begin + lost;
        if (guest > wall) std::this_thread::sleep_for(std::chrono::nanoseconds(guest - wall));
        else if (wall - guest > 200 * kMillisecond) lost += wall - guest;  // this PC is too slow: do not try to catch up
    }
    tcsetattr(0, TCSANOW, &old);
    std::puts("\x1B[0m\x1B[2J\x1B[H");
}

bool is_folder(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
int fail(const std::string& why) {
    std::fprintf(stderr, "emu386: %s\n", why.c_str());
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    std::string error;
    if (args.empty() || args[0] == "--help" || args[0] == "help") { std::fputs(kUsage, stdout); return 0; }
    ImageInfo info;
    if (args[0] == "list" && args.size() == 2) {
        for (const ImageInfo& i : list_images(args[1]))
            std::printf("%-32s %-24s %-10s %4u MB  %s\n", i.folder.c_str(), i.name.c_str(), i.system.c_str(), i.ram_mb, access(i.changes_path().c_str(), F_OK) == 0 ? "changed" : "clean");
        return 0;
    }
    if (args[0] == "new" && args.size() >= 3) {
        info.folder = args[1];
        info.name = args.size() > 3 ? args[3] : args[1];
        info.system = args.size() > 4 ? args[4] : "";
        if (info.system.rfind("win2", 0) == 0 || info.system.rfind("winxp", 0) == 0) {
            info.profile = Profile::Nt;
            info.ram_mb = 512;
        } else if (info.system.rfind("win", 0) == 0) info.ram_mb = 128;
        info.video = VideoCard::Cirrus;
        info.sound = info.profile == Profile::Nt ? SoundCard::Ac97 : SoundCard::Sb16;
        info.usb = UsbController::Uhci;
        const long mb = std::atol(args[2].c_str());
        if (mb < 1 || mb > 130000) return fail("the size must be 1 to 130000 MB");
        if (mkdir(info.folder.c_str(), 0755) != 0) return fail(info.folder + ": " + std::strerror(errno));
        return create_empty_image(info.disk_path(), uint64_t(mb) << 20, error) && save_image(info, error) ? 0 : fail(error);
    }
    if (args[0] == "reset" && args.size() == 2) return load_image(args[1], info, error) && reset_image(info, error) ? 0 : fail(error);
    if (args[0] == "save" && args.size() == 3) {
        if (!load_image(args[1], info, error)) return fail(error);
        const auto d = Disk::open(info.disk_path(), Disk::Changes::Keep, info.changes_path(), error);
        return d && d->save_as(args[2], error) ? 0 : fail(error);
    }

    MachineConfig config;
    std::map<std::string, std::string> options;
    std::string image, firmware = "firmware";
    bool temporary = false, bios_log = false, commands = false, present = false;
    for (size_t n = 0; n < args.size(); n++) {
        const std::string& a = args[n];
        if (a == "--temporary") temporary = true;
        else if (a == "--bios-log") bios_log = true;
        else if (a == "--commands") commands = true;
        else if (a == "--now") present = true;
        else if (a == "--local") config.nat.local = true;
        else if (a == "--no-internet") config.nat.closed = true;
        else if (a.rfind("--", 0) == 0) {
            static const char* const kKnown[] = {"--hdb", "--cd", "--fda", "--fdb", "--boot", "--ram", "--mips", "--jit", "--changes", "--firmware", "--state", "--video", "--sound", "--wav", "--microphone", "--network", "--usb", "--stick", "--camera", "--profile", "--date"};
            bool known = false;
            for (const char* k : kKnown) known |= a == k;
            if (!known || n + 1 == args.size()) return fail("bad option " + a + ", see --help");
            options[a.substr(2)] = args[++n];
        } else if (image.empty()) image = a;
        else return fail("more than one image: " + a);
    }
    if (!image.empty()) {
        std::string disk = image, changes = options["changes"];
        if (is_folder(image)) {
            if (!load_image(image, info, error)) return fail(error);
            config.profile = info.profile;
            config.boot = info.boot;
            config.ram_mb = info.ram_mb;
            config.video = info.video;
            config.sound = info.sound;
            config.network = info.network;
            config.usb = info.usb;
            disk = info.disk_path();
            changes = info.changes_path();
        }
        if (changes.empty()) temporary = true;
        config.hard_disk[0] = Disk::open(disk, temporary ? Disk::Changes::Temporary : Disk::Changes::Keep, changes, error, temporary_folder());
        if (!config.hard_disk[0]) return fail(error);
    }
    auto medium = [&](const char* name, std::unique_ptr<Disk>& to, bool cd) {
        if (options[name].empty()) return true;
        to = open_medium(options[name], cd, error);
        return to != nullptr;
    };
    if (!medium("hdb", config.hard_disk[1], false) || !medium("cd", config.cd, true) || !medium("fda", config.floppy[0], false) || !medium("fdb", config.floppy[1], false) || !medium("stick", config.stick, false)) return fail(error);
    if (!options["boot"].empty()) config.boot = options["boot"];
    if (config.boot.find_first_not_of("cdau") != std::string::npos) return fail("--boot takes the letters c, d, a and u");
    if (!options["ram"].empty()) config.ram_mb = uint32_t(std::atoi(options["ram"].c_str()));
    if (config.ram_mb < 2 || config.ram_mb > 1024) return fail("--ram must be 2 to 1024");
    if (!options["mips"].empty()) config.mips = uint32_t(std::atoi(options["mips"].c_str()));
    if (config.mips < 1 || config.mips > 2000) return fail("--mips must be 1 to 2000");
    if (!options["profile"].empty() && !find_card(kProfiles, options["profile"], config.profile)) return fail("--profile must be win98 or nt");
    if (!options["video"].empty() && !find_card(kVideoCards, options["video"], config.video)) return fail("--video must be vga or cirrus");
    if (!options["sound"].empty() && !find_card(kSoundCards, options["sound"], config.sound)) return fail("--sound must be none, sb16 or ac97");
    if (!options["network"].empty() && !find_card(kNetworkCards, options["network"], config.network)) return fail("--network must be none or rtl8029");
    if (!options["usb"].empty() && !find_card(kUsbControllers, options["usb"], config.usb)) return fail("--usb must be none or uhci");
    if (config.stick && config.usb == UsbController::None) return fail("--stick needs --usb uhci");
    if (!options["camera"].empty() && (options["camera"] != "test" || config.usb == UsbController::None || config.stick)) return fail("--camera test needs --usb uhci and no stick");
    if (!options["jit"].empty()) setenv("EMU386_JIT", options["jit"].c_str(), 1);
    if (!options["firmware"].empty()) firmware = options["firmware"];
    if (!read_file(firmware + "/" + bios_file(config.profile), config.bios) || !read_file(firmware + "/" + vga_bios_file(config.video), config.vga_bios)) return fail("no " + std::string(bios_file(config.profile)) + " and " + std::string(vga_bios_file(config.video)) + " in " + firmware);
    if (bios_log) config.bios_log = [](char c) { std::fputc(c, stderr); };
    if (!commands || present) {  // a person is using it, so show the real time
        const time_t now = time(nullptr);
        tm local{};
        localtime_r(&now, &local);
        config.start_time = int64_t(now) + local.tm_gmtoff;
    }
    if (!options["date"].empty()) {
        tm day{};
        const char* const end = strptime(options["date"].c_str(), "%Y-%m-%d", &day);
        if (!end || *end) return fail("--date must look like 2008-06-02");
        config.start_time = int64_t(timegm(&day));
    }

    Session s;
    s.machine = std::make_unique<Machine>(std::move(config));
    if (s.m().usb) s.m().usb->camera_source = [](const UsbCamera::Wish& w, std::vector<uint8_t>& data) { data = UsbCamera::encode(w, test_picture(w.width, w.height, w.number)); return true; };
    if (!options["camera"].empty()) s.m().usb->plug_camera();
    if (!options["state"].empty() && !s.m().load_state(options["state"], error)) return fail(error);
    if (!options["wav"].empty() && !s.open_wav(options["wav"])) return fail(options["wav"] + ": " + std::strerror(errno));
    if (!options["microphone"].empty()) {
        std::vector<int16_t> sound;
        if (!read_sound(options["microphone"], sound)) return fail("--microphone needs a .wav file with 48000 Hz and 16 bits");
        s.m().microphone.connect([sound = std::move(sound), at = size_t(0)](int16_t* to, size_t count) mutable {
            for (size_t n = 0; n < count; n++, at = (at + 1) % sound.size()) to[n] = sound[at];
        });
    }
    if (commands) {
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        for (std::string line; std::getline(std::cin, line);) {
            if (!run_command(s, line)) break;
            std::puts("ok");
        }
    } else {
        terminal(s);
        if (s.m().stopped()) std::puts("The guest switched itself off.");
    }
    return s.failed ? 1 : 0;
}
