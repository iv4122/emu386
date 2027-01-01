#include "../machine/machine.h"

namespace emu {
namespace {
constexpr uint16_t kSignature = 0, kId = 1, kCpus = 5, kMaxCpus = 15, kDirectory = 0x19, kFirstFile = 0x20;
constexpr size_t kNameLength = 56;
}

FwCfg::FwCfg(Machine& m) {
    m.map_io(this, 0x510, 2);
    items_[kSignature] = {'Q', 'E', 'M', 'U'};
    items_[kId] = {1, 0, 0, 0};  // plain port access only
    items_[kCpus] = items_[kMaxCpus] = {1, 0};

    std::string order;
    for (char c : m.config.boot) {
        const std::string ide = "/pci@i0cf8/ide@1,1/drive@";
        if (c == 'c') order += ide + "0/disk@0\n" + ide + "0/disk@1\n";
        if (c == 'd') order += ide + "1/disk@0\n";
        if (c == 'a') order += "/pci@i0cf8/isa@1/fdc@03f0/floppy@0\n";
        if (c == 'u') order += "/pci@i0cf8/usb@1,2/storage@2/channel@0/disk@0,0\n";
    }
    order += "HALT\n";  // nothing else is tried
    std::vector<uint8_t> text(order.begin(), order.end());
    text.push_back(0);
    add_file("bootorder", text);
    add_file("etc/show-boot-menu", {0});
    // A card on the PCI bus gets its BIOS by its numbers. Then the BIOS knows where on the bus the card is, and can use the linear memory.
    add_file(m.config.video == VideoCard::Cirrus ? "pci1013,00b8.rom" : "vgaroms/vgabios.bin", m.config.vga_bios);
}

void FwCfg::add_file(const std::string& name, std::vector<uint8_t> data) {
    const uint16_t number = uint16_t(kFirstFile + names_.size());
    names_.push_back(name);
    items_[number] = std::move(data);
    // The directory: a count, then size, number and name of each file. Numbers are big-endian.
    std::vector<uint8_t>& d = items_[kDirectory];
    d.clear();
    auto big = [&](size_t v, int bytes) { while (bytes--) d.push_back(uint8_t(v >> (8 * bytes))); };
    big(names_.size(), 4);
    for (size_t n = 0; n < names_.size(); n++) {
        big(items_[uint16_t(kFirstFile + n)].size(), 4);
        big(kFirstFile + n, 2);
        big(0, 2);
        for (size_t k = 0; k < kNameLength; k++) d.push_back(k < names_[n].size() ? uint8_t(names_[n][k]) : 0);
    }
}

uint32_t FwCfg::io_read(uint16_t port, int) {
    if (port != 0x511) return 0;
    return selected_ && at_ < selected_->size() ? (*selected_)[at_++] : 0;
}

void FwCfg::io_write(uint16_t port, uint32_t value, int) {
    if (port != 0x510) return;
    const auto it = items_.find(uint16_t(value));
    selected_ = it == items_.end() ? nullptr : &it->second;
    at_ = 0;
}

// --- save states

void FwCfg::state(StateIo& s) {
    uint32_t number = ~0u;
    for (auto& [n, item] : items_)
        if (&item == selected_) number = n;
    uint64_t at = at_;
    s(number, at);
    if (!s.loading) return;
    io_write(0x510, number > 0xFFFF ? 0xFFFF : number, 2);
    at_ = size_t(at);
}

}  // namespace emu
