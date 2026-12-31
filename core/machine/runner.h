// Runs a machine on a thread of its own, in real time, for programs with a user interface.
// All functions can be called from any thread.
//
// The guest's clock follows the real one. How many instructions fit into a second is measured all the time, so that the
// guest gets about as much as this device can do. If it still falls behind, its clock runs slower for a moment.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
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

    void set_cd(std::unique_ptr<Disk> disc);                  // null: empty drive
    void set_floppy(int drive, std::unique_ptr<Disk> disk);

    // Fetches the newest picture if it is newer than `number`, and updates `number`. Start with 0.
    bool picture(VgaPicture& picture, uint64_t& guest_time, uint64_t& number);
    uint64_t newest_picture() const { return picture_number_; }

    struct Status {
        bool paused = false, off = false;   // off: the guest has switched itself off
        std::string missing;                // the machine stopped because the guest needs this, which is not built yet
        uint32_t mips = 0;                  // current guest speed
        int busy = 0;                       // percent of the time the guest is not idle
        uint64_t guest_ms = 0, sectors_read = 0, sectors_written = 0, resets = 0;
    };
    Status status();

private:
    using Time = std::chrono::steady_clock;
    void loop();
    void flush_loop();
    void publish();
    void tune(uint64_t guest_ns, uint64_t host_ns, uint64_t instructions);

    std::unique_ptr<Machine> machine_;
    const Options options_;

    std::mutex mutex_;                      // tasks and flags
    std::condition_variable wake_, wake_flush_;
    std::vector<std::function<void(Machine&)>> tasks_;
    bool quit_ = false, paused_ = false;

    std::mutex media_mutex_;                // held while disks are flushed or exchanged

    std::mutex picture_mutex_;
    VgaPicture picture_;
    uint64_t picture_time_ = 0;
    std::atomic<uint64_t> picture_number_ = 0;
    std::atomic<bool> picture_wanted_ = true;
    uint64_t shown_version_ = ~0ull, shown_blink_ = 0;

    std::mutex status_mutex_;
    Status status_;

    std::thread thread_, flusher_;
};

}  // namespace emu
