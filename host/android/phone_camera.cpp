#include "phone_camera.h"

#include <algorithm>
#include <chrono>

using emu::UsbCamera;

static int64_t now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool PhoneCamera::wanted() const { return last_ && now() - last_ < 1000; }

bool PhoneCamera::give(const UsbCamera::Wish& wish, std::vector<uint8_t>& data) {
    const int64_t time = now();
    std::lock_guard lock(mutex_);
    if (time - last_ > 1000) { data_.clear(); given_ = time; }  // it begins
    last_ = time;
    if (wish.jpeg != wish_.jpeg || wish.width != wish_.width || wish.height != wish_.height) data_.clear();
    wish_ = wish;
    if (!data_.empty()) {
        data.swap(data_);
        data_.clear();
    } else if (time - given_ > std::max(500, 2 * wish.ms)) {    // the camera is still starting, or can't be used: grey
        data = UsbCamera::encode(wish, {wish.width, wish.height, std::vector<uint8_t>(size_t(wish.width * wish.height) * 2, 128)});
    } else return false;
    given_ = time;
    return true;
}

void PhoneCamera::picture(const emu::Planes& planes, int turn) {
    UsbCamera::Wish wish;
    int quality;
    {
        std::lock_guard lock(mutex_);
        if (!wanted() || !wish_.width || now() - given_ + 40 < wish_.ms) return;  // a later one is in time, too
        wish = wish_;
        quality = quality_;
    }
    auto data = UsbCamera::encode(wish, emu::fit(planes, turn, wish.width, wish.height), quality);
    std::lock_guard lock(mutex_);
    if (wish.jpeg) {
        if (data.size() > UsbCamera::most(wish) * 9 / 10) quality_ = std::max(quality - 10, 20);
        else if (data.size() < UsbCamera::most(wish) * 6 / 10) quality_ = std::min(quality + 2, 80);
    }
    if (wish.jpeg == wish_.jpeg && wish.width == wish_.width && wish.height == wish_.height) data_.swap(data);
}

void PhoneCamera::closed() {
    std::lock_guard lock(mutex_);
    data_.clear();
}
