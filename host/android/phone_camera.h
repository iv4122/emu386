// The phone's camera as the camera of the PC. The app opens it only while wanted() says so, and hands each picture to picture().
// Nothing is kept: the PC gets the newest picture, and older ones are forgotten.
#pragma once
#include <atomic>
#include <mutex>

#include "usb/camera.h"

class PhoneCamera {
public:
    bool give(const emu::UsbCamera::Wish& wish, std::vector<uint8_t>& data);  // for UsbCamera::Source, on the machine's thread
    bool wanted() const;                                 // the PC wants pictures at the moment
    void picture(const emu::Planes& planes, int turn);   // a new one, see emu::fit. On the thread of the camera
    void closed();                                       // no more pictures

private:
    std::atomic<int64_t> last_ = 0;                      // when the PC asked, in ms
    std::mutex mutex_;                                   // for all that follows
    emu::UsbCamera::Wish wish_{};
    std::vector<uint8_t> data_;                          // the newest picture, as the PC wants it
    int64_t given_ = 0;                                  // when the PC got the last one
    int quality_ = 70;                                   // of the JPEGs: as good as the PC can get them in time
};
