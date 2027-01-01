#include "library.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

#include "../util/json.h"
#include "../util/png.h"

namespace emu {

bool load_image(const std::string& folder, ImageInfo& out, std::string& error) {
    const std::string path = folder + "/machine.json";
    std::vector<uint8_t> text;
    if (!read_file(path, text)) { error = path + ": " + std::strerror(errno); return false; }
    Json j;
    if (!Json::parse(std::string(text.begin(), text.end()), j, error)) { error = path + ": " + error; return false; }
    out = ImageInfo{};
    out.folder = folder;
    out.name = j.get("name", folder);
    out.system = j.get("system", "");
    out.disk = j.get("disk", out.disk);
    out.boot = j.get("boot", out.boot);
    const double ram = j.get("ram_mb", 64.0);
    const std::string profile = j.get("profile", "win98"), video = j.get("video", "vga"), sound = j.get("sound", "none"), network = j.get("network", "none"), usb = j.get("usb", "none");
    if (!find_card(kProfiles, profile, out.profile)) { error = path + ": unknown machine profile " + profile; return false; }
    if (!(ram >= 2 && ram <= 1024)) { error = path + ": ram_mb must be 2 to 1024"; return false; }
    if (out.disk.empty() || out.disk.find('/') != std::string::npos) { error = path + ": disk must be a file in the same folder"; return false; }
    if (!find_card(kVideoCards, video, out.video)) { error = path + ": unknown graphics card " + video; return false; }
    if (!find_card(kSoundCards, sound, out.sound)) { error = path + ": unknown sound card " + sound; return false; }
    if (!find_card(kNetworkCards, network, out.network)) { error = path + ": unknown network card " + network; return false; }
    if (!find_card(kUsbControllers, usb, out.usb)) { error = path + ": unknown USB controller " + usb; return false; }
    out.ram_mb = uint32_t(ram);
    return true;
}

bool save_image(const ImageInfo& i, std::string& error) {
    const std::string text = "{\n  \"name\": " + json_quote(i.name) + ",\n  \"system\": " + json_quote(i.system) + ",\n  \"profile\": " + json_quote(card_name(kProfiles, i.profile)) +
                             ",\n  \"disk\": " + json_quote(i.disk) + ",\n  \"boot\": " + json_quote(i.boot) + ",\n  \"ram_mb\": " + std::to_string(i.ram_mb) +
                             ",\n  \"video\": \"" + card_name(kVideoCards, i.video) + "\",\n  \"sound\": \"" + card_name(kSoundCards, i.sound) + "\",\n  \"network\": \"" + card_name(kNetworkCards, i.network) + "\",\n  \"usb\": \"" + card_name(kUsbControllers, i.usb) + "\"\n}\n";
    if (write_file(i.folder + "/machine.json", text.data(), text.size())) return true;
    error = i.folder + "/machine.json: " + std::strerror(errno);
    return false;
}

std::vector<ImageInfo> list_images(const std::string& root) {
    std::vector<ImageInfo> found;
    DIR* d = opendir(root.c_str());
    if (!d) return found;
    while (const dirent* e = readdir(d)) {
        ImageInfo i;
        std::string error;
        if (e->d_name[0] != '.' && load_image(root + "/" + e->d_name, i, error)) found.push_back(i);
    }
    closedir(d);
    std::sort(found.begin(), found.end(), [](const ImageInfo& a, const ImageInfo& b) { return a.folder < b.folder; });
    return found;
}

bool reset_image(const ImageInfo& i, std::string& error) {
    const int fd = open(i.changes_path().c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT || (error = i.changes_path() + ": " + std::strerror(errno), false);
    bool ok = flock(fd, LOCK_EX | LOCK_NB) == 0;
    if (!ok) error = i.folder + ": this image is in use";
    else if (unlink(i.changes_path().c_str()) != 0) { ok = false; error = i.changes_path() + ": " + std::strerror(errno); }
    close(fd);
    return ok;
}

}  // namespace emu
