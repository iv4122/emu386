// The collection of ready-to-boot systems. Each one is a folder:
//   machine.json   name, system, profile, memory, boot order
//   disk.img       the original hard disk, never changed
//   changes.emu    what the guest wrote since then. Deleting it resets the system
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace emu {

struct ImageInfo {
    std::string folder, name, system, profile = "win98", disk = "disk.img", boot = "cda";
    uint32_t ram_mb = 64;
    std::string disk_path() const { return folder + "/" + disk; }
    std::string changes_path() const { return folder + "/changes.emu"; }
};
bool load_image(const std::string& folder, ImageInfo& out, std::string& error);
bool save_image(const ImageInfo& info, std::string& error);        // writes machine.json
std::vector<ImageInfo> list_images(const std::string& root);       // sorted by folder name
bool reset_image(const ImageInfo& info, std::string& error);       // forgets all changes

}  // namespace emu
