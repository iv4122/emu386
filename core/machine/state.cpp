// Save states: the whole machine in one file, except for the disks. A state is tied to the exact contents of the disks
// it was made with (Disk::stamp), because continuing with other contents would destroy the guest's file system.
//
//   "EMUSTATE", version, then sections: name (4 letters), version, length, data
//   CONF: memory size, cards, media. NOTE: text of the app. BIOS: the ROM that was running. One section per device.
//   RAM : runs of pages that are not empty: first page, count, contents. A count of 0 ends the list
#include <cerrno>
#include <cstdio>
#include <memory>
#include <unistd.h>

#include "machine.h"

namespace emu {
namespace {

constexpr char kMagic[8] = {'E', 'M', 'U', 'S', 'T', 'A', 'T', 'E'};
constexpr uint32_t kVersion = 4;  // 2 to 4: sections that older files do not have
constexpr uint32_t kConfVersion = 4;  // 2: cards. 3: USB, and the stick is one of the media. 4: profile
constexpr size_t kPage = 4096;

struct SectionHead { char name[4]; uint32_t version; uint64_t size; };
using File = std::unique_ptr<FILE, int (*)(FILE*)>;

bool put(FILE* f, const void* p, size_t n) { return fwrite(p, 1, n, f) == n; }
bool get(FILE* f, void* p, size_t n) { return fread(p, 1, n, f) == n; }
bool put(FILE* f, const char* name, uint32_t version, const std::vector<uint8_t>& data) {
    SectionHead h{{name[0], name[1], name[2], name[3]}, version, data.size()};
    return put(f, &h, sizeof h) && put(f, data.data(), data.size());
}
bool empty(const uint8_t* page) {
    uint64_t w[8], any = 0;
    for (size_t at = 0; at < kPage; at += sizeof w) {
        std::memcpy(w, page + at, sizeof w);
        for (uint64_t v : w) any |= v;
    }
    return !any;
}
// Reads the next section, which must be this one.
bool get(FILE* f, const char* name, uint32_t newest, std::unique_ptr<StateIo>& out, std::string& error) {
    SectionHead h;
    if (!get(f, &h, sizeof h) || std::memcmp(h.name, name, 4) != 0 || h.size > 160u << 20) { error = "the saved state is damaged"; return false; }
    if (h.version > newest) { error = "the saved state comes from a newer version of the emulator"; return false; }
    std::vector<uint8_t> data(size_t(h.size));
    if (!get(f, data.data(), data.size())) { error = "the saved state is damaged"; return false; }
    out = std::make_unique<StateIo>(std::move(data), h.version);
    return true;
}
bool open_state(const std::string& path, File& f, std::string& error, uint32_t* file_version = nullptr) {
    f.reset(fopen(path.c_str(), "rbe"));
    if (!f) { error = path + ": " + std::strerror(errno); return false; }
    setvbuf(f.get(), nullptr, _IOFBF, 1 << 16);  // before the first read: Android would forget what it has read ahead
    char magic[8];
    uint32_t version;
    if (!get(f.get(), magic, sizeof magic) || std::memcmp(magic, kMagic, sizeof magic) != 0 || !get(f.get(), &version, sizeof version)) {
        error = path + ": not a saved state";
        return false;
    }
    if (file_version) *file_version = version;
    if (version > kVersion) { error = "the saved state comes from a newer version of the emulator"; return false; }
    return true;
}
void text(StateIo& s, std::string& t) { s.list(t); }

}  // namespace

// Every device, with the version of its section. A device that gets new fields increases its version and looks at
// StateIo::version when it reads an older one. A new device needs the version of the file that has it first.
template <class F> void Machine::sections(F&& each) {
    each("CPU ", 4, [this](StateIo& s) { cpu.state(s); });
    each("CLCK", 1, [this](StateIo& s) { clock.state(s); });
    each("PC  ", 1, [this](StateIo& s) { s(misc.port92, misc.post, a20_, reset_wanted_, resets_); });
    each("PIC ", 1, [this](StateIo& s) { pic.state(s); });
    each("PIT ", 1, [this](StateIo& s) { pit.state(s); });
    each("DMA ", 1, [this](StateIo& s) { dma.state(s); });
    each("RTC ", 1, [this](StateIo& s) { rtc.state(s); });
    each("KBD ", 1, [this](StateIo& s) { keyboard.state(s); });
    each("PCI ", 1, [this](StateIo& s) { pci.state(s); });
    each("IDE ", 1, [this](StateIo& s) { ide.state(s); });
    each("FLOP", 1, [this](StateIo& s) { floppy.state(s); });
    each("VGA ", 2, [this](StateIo& s) { vga.state(s); });
    each("FWCF", 1, [this](StateIo& s) { fw_cfg.state(s); });
    each("SND ", 1, [this](StateIo& s) {
        audio.state(s);
        if (sb16) sb16->state(s);
        if (ac97) ac97->state(s);
    }, 2);
    each("NET ", 1, [this](StateIo& s) { if (network) network->state(s); }, 2);
    each("USB ", 1, [this](StateIo& s) { if (usb) usb->state(s); }, 3);
    each("PWR ", 1, [this](StateIo& s) { if (power) power->state(s); }, 4);
}

std::array<Disk*, 6> Machine::media() {
    return {config.hard_disk[0].get(), config.hard_disk[1].get(), ide.cd(), floppy.disk(0), floppy.disk(1), usb ? usb->stick_disk() : nullptr};
}

uint64_t Machine::fingerprint() {
    uint64_t h = 0xCBF29CE484222325;
    auto add = [&](const std::vector<uint8_t>& v) { for (uint8_t b : v) h = (h ^ b) * 0x100000001B3; };
    sections([&](const char*, uint32_t, auto&& device, uint32_t = 1) { StateIo s; device(s); add(s.data); });
    add(ram());
    return h;
}

bool Machine::save_state(const std::string& path, const std::string& note, std::string& error) {
    // The old state no longer fits once the disks get their new numbers.
    unlink(path.c_str());
    StateIo conf;
    uint32_t mb = config.ram_mb;
    conf(mb);
    conf(config.video, config.sound, config.network, config.usb, config.profile);
    for (Disk* d : media()) {
        uint64_t size = d ? d->size() : 0, id = d ? d->stamp() : 0;
        if (d && !id) { error = "a disk has changes that are not kept"; return false; }
        conf(size, id);
    }
    StateIo note_text, bios;
    std::string t = note;
    text(note_text, t);
    bios.list(config.bios);

    const std::string temporary = path + ".new";
    File f(fopen(temporary.c_str(), "wbe"), fclose);
    bool ok = f && put(f.get(), kMagic, sizeof kMagic) && put(f.get(), &kVersion, sizeof kVersion) && put(f.get(), "CONF", kConfVersion, conf.data) &&
              put(f.get(), "NOTE", 1, note_text.data) && put(f.get(), "BIOS", 1, bios.data);
    sections([&](const char* name, uint32_t version, auto&& device, uint32_t = 1) {
        StateIo s;
        device(s);
        ok = ok && put(f.get(), name, version, s.data);
    });
    const std::vector<uint8_t>& memory = ram();
    const uint32_t pages = uint32_t(memory.size() / kPage);
    SectionHead h{{'R', 'A', 'M', ' '}, 1, 0};  // the length is not needed: it is the last section
    ok = ok && put(f.get(), &h, sizeof h);
    for (uint32_t first = 0; ok && first < pages;) {
        if (empty(&memory[first * kPage])) { first++; continue; }
        uint32_t run[2] = {first, 1};
        while (first + run[1] < pages && !empty(&memory[(first + run[1]) * kPage])) run[1]++;
        ok = put(f.get(), run, sizeof run) && put(f.get(), &memory[first * kPage], run[1] * kPage);
        first += run[1];
    }
    const uint32_t end[2] = {pages, 0};
    ok = ok && put(f.get(), end, sizeof end) && fflush(f.get()) == 0 && fsync(fileno(f.get())) == 0;
    if (f && fclose(f.release()) != 0) ok = false;
    if (ok && rename(temporary.c_str(), path.c_str()) == 0) return true;
    error = path + ": " + std::strerror(errno);
    unlink(temporary.c_str());
    return false;
}

bool Machine::state_note(const std::string& path, std::string& note, std::string& error) {
    File f(nullptr, fclose);
    std::unique_ptr<StateIo> s;
    if (!open_state(path, f, error) || !get(f.get(), "CONF", kConfVersion, s, error) || !get(f.get(), "NOTE", 1, s, error)) return false;
    text(*s, note);
    return true;
}

bool Machine::load_state(const std::string& path, std::string& error) {
    File f(nullptr, fclose);
    std::unique_ptr<StateIo> s;
    uint32_t file_version = 0;
    if (!open_state(path, f, error, &file_version)) return false;

    if (!get(f.get(), "CONF", kConfVersion, s, error)) return false;
    uint32_t mb = 0;
    (*s)(mb);
    if (mb != config.ram_mb) { error = "the saved state needs " + std::to_string(mb) + " MB of memory"; return false; }
    VideoCard video = VideoCard::Vga;
    SoundCard sound = SoundCard::None;
    NetworkCard card = NetworkCard::None;
    UsbController controller = UsbController::None;
    Profile profile = Profile::Win98;
    if (s->version >= 2) (*s)(video, sound, card);
    if (s->version >= 3) (*s)(controller);
    if (s->version >= 4) (*s)(profile);
    if (video != config.video || sound != config.sound || card != config.network || controller != config.usb || profile != config.profile) { error = "the saved state needs the cards the PC had then"; return false; }
    static const char* const kNames[] = {"the hard disk", "the second hard disk", "the CD", "the floppy disk", "the second floppy disk", "the USB stick"};
    int n = 0;
    for (Disk* d : media()) {
        uint64_t size = 0, id = 0;
        if (n < 5 || s->version >= 3) (*s)(size, id);
        if (size != (d ? d->size() : 0) || id != (d ? d->id() : 0)) { error = std::string(kNames[n]) + " is not the same as when the state was saved"; return false; }
        n++;
    }
    if (!get(f.get(), "NOTE", 1, s, error) || !get(f.get(), "BIOS", 1, s, error)) return false;
    std::vector<uint8_t> bios;
    s->list(bios, 4 << 20);
    if (!s->finished() || bios.size() != config.bios.size()) { error = "the saved state needs another BIOS"; return false; }
    std::copy(bios.begin(), bios.end(), config.bios.begin());  // in place: the memory map points there

    bool ok = true;
    sections([&](const char* name, uint32_t version, auto&& device, uint32_t since = 1) {
        if (since > file_version) return;
        if (!ok || !(ok = get(f.get(), name, version, s, error))) return;
        device(*s);
        if (!s->finished()) { ok = false; error = std::string("the saved state is damaged (") + name + ")"; }
    });
    if (!ok) return false;
    if (file_version < 2) audio.skip_to_now();
    clock.loaded();
    cpu.set_a20(a20_[0] || a20_[1]);

    std::vector<uint8_t>& memory = ram();
    std::fill(memory.begin(), memory.end(), uint8_t(0));
    SectionHead h;
    if (!get(f.get(), &h, sizeof h) || std::memcmp(h.name, "RAM ", 4) != 0) { error = "the saved state is damaged"; return false; }
    for (uint32_t run[2];;) {
        if (!get(f.get(), run, sizeof run) || uint64_t(run[0]) + run[1] > memory.size() / kPage ||
            (run[1] && !get(f.get(), &memory[run[0] * kPage], run[1] * kPage))) { error = "the saved state is damaged"; return false; }
        if (!run[1]) break;
    }
    cpu.flush_code();
    cpu.flush_tlb();
    return true;
}

}  // namespace emu
