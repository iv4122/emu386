// The collection of ready-to-boot systems. Each one is a folder:
//   machine.json   name, system, profile, memory, boot order, cards. Without the cards it is an image
//                  from before there was a choice: with a VGA, and nothing else
//   disk.img       the original hard disk, never changed
//   changes.emu    what the guest wrote since then. Deleting it resets the system
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "machine.h"

namespace emu {

// The cards to choose from, with their names in machine.json
template <class T> struct CardName { T card; const char* name; };
constexpr CardName<Profile> kProfiles[] = {{Profile::Win98, "win98"}, {Profile::Nt, "nt"}};
constexpr CardName<VideoCard> kVideoCards[] = {{VideoCard::Vga, "vga"}, {VideoCard::Cirrus, "cirrus"}};
constexpr CardName<SoundCard> kSoundCards[] = {{SoundCard::None, "none"}, {SoundCard::Sb16, "sb16"}, {SoundCard::Ac97, "ac97"}};
constexpr CardName<NetworkCard> kNetworkCards[] = {{NetworkCard::None, "none"}, {NetworkCard::Rtl8029, "rtl8029"}};
constexpr CardName<UsbController> kUsbControllers[] = {{UsbController::None, "none"}, {UsbController::Uhci, "uhci"}};
template <class T, size_t N> bool find_card(const CardName<T> (&all)[N], const std::string& name, T& out) {
    for (const auto& c : all) if (name == c.name) { out = c.card; return true; }
    return false;
}
template <class T, size_t N> const char* card_name(const CardName<T> (&all)[N], T card) {
    for (const auto& c : all) if (card == c.card) return c.name;
    return "";
}
inline const char* bios_file(Profile profile) { return profile == Profile::Nt ? "bios-nt.bin" : "bios.bin"; }
inline const char* vga_bios_file(VideoCard card) { return card == VideoCard::Cirrus ? "vgabios-cirrus.bin" : "vgabios.bin"; }

struct ImageInfo {
    std::string folder, name, system, disk = "disk.img", boot = "cda";
    Profile profile = Profile::Win98;
    uint32_t ram_mb = 64;
    VideoCard video = VideoCard::Vga;
    SoundCard sound = SoundCard::None;
    NetworkCard network = NetworkCard::None;
    UsbController usb = UsbController::None;
    std::string disk_path() const { return folder + "/" + disk; }
    std::string changes_path() const { return folder + "/changes.emu"; }
};
bool load_image(const std::string& folder, ImageInfo& out, std::string& error);
bool save_image(const ImageInfo& info, std::string& error);        // writes machine.json
std::vector<ImageInfo> list_images(const std::string& root);       // sorted by folder name
bool reset_image(const ImageInfo& info, std::string& error);       // forgets all changes

}  // namespace emu
