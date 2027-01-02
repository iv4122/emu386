// Runs a machine on a thread of its own, in real time, for programs with a user interface.
// All functions can be called from any thread.
//
// The guest's clock follows the real one. How many instructions fit into a second is measured every millisecond, so that the
// guest gets about as much as this device can do. When its clock is late, each instruction counts as more time until the clock
// is right again: to the guest it looks like a slower processor. Otherwise sound would have gaps.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "machine.h"

namespace emu {

class Runner {
public:
    struct Options {
        uint32_t mips = 0;                  // guest speed in million instructions per second, 0 = as fast as possible
        std::function<void(const int16_t*, size_t)> sound;  // gets what the PC lets you hear, see Audio. On the machine's thread
        std::function<void()> thread_start; // runs on the machine's thread, for example to choose the processor core
    };
    Runner(std::unique_ptr<Machine> machine, Options options);
    ~Runner();  // stops the machine and closes its disks

    // Runs on the machine's thread between two short time slices, in the order of the calls, also during a pause.
    void post(std::function<void(Machine&)> task);
    template <class F> auto call(F f) {     // the same, and waits for the result. Not from inside a task
        auto done = std::make_shared<std::promise<decltype(f(*machine_))>>();
        auto result = done->get_future();
        post([done, f = std::move(f)](Machine& m) mutable { done->set_value(f(m)); });
        return result.get();
    }
    void pause(bool on);
    // A key goes down or up, see Keyboard::key. Ctrl, Alt, Shift and the Windows key don't go up at the moment when another key is
    // pressed, as no finger does that: Windows 98 then finds Ctrl up when it looks at what Esc means. A pause doesn't wait for it.
    void key(uint16_t code, bool down);

    void set_cd(std::unique_ptr<Disk> disc);                  // null: empty drive
    void set_floppy(int drive, std::unique_ptr<Disk> disk);
    void set_stick(std::unique_ptr<Disk> disk);               // only with a USB controller
    void set_camera(bool on);                                 // into the same socket. The stick must be out

    // Fetches the newest picture if it is newer than `number`, and updates `number`. Start with 0.
    bool picture(VgaPicture& picture, uint64_t& guest_time, uint64_t& number);
    uint64_t newest_picture() const { return picture_number_; }

    struct Status {
        bool paused = false, off = false;   // off: the guest has switched itself off
        bool pointer = false;               // the guest uses the USB tablet, see Uhci::pointer_ready
        uint32_t mips = 0;                  // current guest speed
        int busy = 0;                       // percent of the time the guest is not idle
        uint64_t guest_ms = 0, sectors_read = 0, sectors_written = 0, resets = 0;
        uint32_t pictures = 0;              // sent by the USB camera
    };
    Status status();

private:
    using Time = std::chrono::steady_clock;
    void loop();
    void flush_loop();
    void publish();
    void run_slice(uint64_t behind);
    void send_keys();
    void tune(double host_ns, double instructions, double most, double late_ns);

    std::unique_ptr<Machine> machine_;
    const Options options_;

    std::mutex mutex_;                      // tasks and flags
    std::condition_variable wake_, wake_flush_;
    std::vector<std::function<void(Machine&)>> tasks_;
    bool quit_ = false, paused_ = false;

    // Only for the machine's thread
    std::deque<std::pair<uint16_t, bool>> keys_;  // waiting
    uint64_t release_ = 0;                  // the guest time when Ctrl may go up
    bool idle_ = false;                     // paused or off

    std::mutex media_mutex_;                // held while disks are flushed or exchanged

    std::mutex picture_mutex_;
    VgaPicture picture_;
    uint64_t picture_time_ = 0;
    std::atomic<uint64_t> picture_number_ = 0;
    std::atomic<bool> picture_wanted_ = true;
    uint64_t shown_version_ = ~0ull, shown_blink_ = 0;

    std::mutex status_mutex_;
    Status status_;
    struct Measured {                       // how fast this device was while the guest had work to do
        double instructions = 0, ns = 1;
        void add(double n, double host_ns, double memory_ns);
        double speed() const { return instructions * 1000 / ns; }  // million instructions in a second
    } recent_, usual_{100, 1000};           // in the last 8 and 300 milliseconds
    bool working_ = true;                   // the guest had much to do in the last 100 milliseconds
    struct { double guest_ns = 0, instructions = 0, most = 0; } sum_;  // for the status

    std::thread thread_, flusher_;
};

}  // namespace emu
