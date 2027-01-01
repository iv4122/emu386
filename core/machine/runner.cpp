#include "runner.h"

#include <algorithm>
#include <pthread.h>

namespace emu {
namespace {
constexpr uint64_t kSlice = 4 * kMillisecond;        // guest time between two looks at tasks and the picture
constexpr uint64_t kMostBehind = 200 * kMillisecond; // more than this is not made up for
constexpr uint64_t kTuneEvery = 100 * kMillisecond;
constexpr auto kFlushEvery = std::chrono::seconds(3);
constexpr uint32_t kSlowest = 5, kFastest = 2000;
uint64_t ns(std::chrono::steady_clock::duration d) { return uint64_t(std::chrono::nanoseconds(d).count()); }
}

Runner::Runner(std::unique_ptr<Machine> machine, Options options) : machine_(std::move(machine)), options_(std::move(options)) {
    if (options_.mips) machine_->clock.set_speed(options_.mips);
    thread_ = std::thread([this] { loop(); });
    flusher_ = std::thread([this] { flush_loop(); });
}

Runner::~Runner() {
    {
        std::lock_guard lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    wake_flush_.notify_all();
    thread_.join();
    flusher_.join();
}

void Runner::post(std::function<void(Machine&)> task) {
    {
        std::lock_guard lock(mutex_);
        tasks_.push_back(std::move(task));
    }
    wake_.notify_all();
}

void Runner::pause(bool on) {
    {
        std::lock_guard lock(mutex_);
        paused_ = on;
    }
    wake_.notify_all();
}

void Runner::set_cd(std::unique_ptr<Disk> disc) {
    auto shared = std::make_shared<std::unique_ptr<Disk>>(std::move(disc));  // a std::function has to be copyable
    call([this, shared](Machine& m) {
        std::lock_guard lock(media_mutex_);
        m.ide.set_cd(std::move(*shared));
        return true;
    });
}

void Runner::set_floppy(int drive, std::unique_ptr<Disk> disk) {
    auto shared = std::make_shared<std::unique_ptr<Disk>>(std::move(disk));
    call([this, drive, shared](Machine& m) {
        std::lock_guard lock(media_mutex_);
        m.floppy.set_disk(drive, std::move(*shared));
        return true;
    });
}

bool Runner::picture(VgaPicture& picture, uint64_t& guest_time, uint64_t& number) {
    picture_wanted_ = true;
    std::lock_guard lock(picture_mutex_);
    if (number == picture_number_) return false;
    picture = picture_;
    guest_time = picture_time_;
    number = picture_number_;
    return true;
}

Runner::Status Runner::status() {
    std::lock_guard lock(status_mutex_);
    return status_;
}

void Runner::publish() {
    if (!picture_wanted_) return;
    const uint64_t now = machine_->clock.now(), blink = VgaPicture::blink_phase(now);
    const bool blinks = machine_->vga.text_mode() && blink != shown_blink_;
    if (machine_->vga.version() == shown_version_ && !blinks) return;
    picture_wanted_ = false;
    shown_version_ = machine_->vga.version();
    shown_blink_ = blink;
    std::lock_guard lock(picture_mutex_);
    picture_ = machine_->vga.picture();
    picture_time_ = now;
    picture_number_++;
}

// Chooses the guest speed from what was possible in the last moments. Almost no reserve: if the thread often sleeps while
// the guest has work to do, Android lowers the clock of the core, and then even less is possible. A speed that is a bit too
// high only makes the guest's clock lose some milliseconds, and it makes up for them as soon as the guest is idle.
void Runner::tune(uint64_t guest_ns, uint64_t host_ns, uint64_t instructions) {
    const uint32_t speed = machine_->clock.speed();
    const double busy = double(instructions) * 1000 / (double(guest_ns) * speed);  // 1 = the guest was never idle
    if (!options_.mips && busy > 0.3 && host_ns) {
        const double possible = double(instructions) * 1000 / double(host_ns) * 0.97;
        machine_->clock.set_speed(std::clamp(uint32_t((speed + possible) / 2 + 0.5), kSlowest, kFastest));
    }
    std::lock_guard lock(status_mutex_);
    status_.mips = machine_->clock.speed();
    status_.busy = std::min(100, int(busy * 100));
}

void Runner::loop() {
    pthread_setname_np(pthread_self(), "machine");
    if (options_.thread_start) options_.thread_start();
    Machine& m = *machine_;
    std::vector<std::function<void(Machine&)>> tasks;
    auto last = Time::now();
    uint64_t behind = 0, guest_ns = 0, host_ns = 0, instructions = 0;
    for (;;) {
        bool idle;
        {
            std::unique_lock lock(mutex_);
            const bool stopped = m.stopped();
            idle = paused_ || stopped;
            {
                std::lock_guard status(status_mutex_);
                status_.paused = paused_;
                status_.off = stopped;
                status_.guest_ms = m.clock.now() / kMillisecond;
                status_.sectors_read = m.ide.sectors_read();
                status_.sectors_written = m.ide.sectors_written();
                status_.resets = m.resets();
            }
            if (idle) {
                // The picture may be asked for only now, so look from time to time.
                wake_.wait_for(lock, std::chrono::milliseconds(50), [&] { return quit_ || !tasks_.empty() || (paused_ || stopped) != idle; });
            } else if (behind < kSlice) {
                wake_.wait_for(lock, std::chrono::nanoseconds(kSlice - behind), [&] { return quit_ || !tasks_.empty(); });
            }
            if (quit_) return;
            tasks.swap(tasks_);
        }
        for (auto& t : tasks) t(m);
        tasks.clear();

        const auto now = Time::now();
        behind = idle ? 0 : std::min(behind + ns(now - last), kMostBehind);
        last = now;
        if (behind >= kSlice) {
            const uint64_t before = m.clock.instructions(), from = m.clock.now();
            m.run_for(kSlice);
            const uint64_t done = m.clock.now() - from;
            behind -= std::min(behind, done);
            instructions += m.clock.instructions() - before;
            guest_ns += done;
            host_ns += ns(Time::now() - now);
            if (guest_ns >= kTuneEvery) {
                tune(guest_ns, host_ns, instructions);
                guest_ns = host_ns = instructions = 0;
            }
        }
        publish();
    }
}

// Storage can take a long time to confirm, so this happens beside the running machine.
void Runner::flush_loop() {
    pthread_setname_np(pthread_self(), "disk flush");
    std::unique_lock lock(mutex_);
    while (!wake_flush_.wait_for(lock, kFlushEvery, [this] { return quit_; })) {
        lock.unlock();
        {
            std::lock_guard media(media_mutex_);
            for (Disk* d : machine_->media())
                if (d && d->dirty()) d->flush();
        }
        lock.lock();
    }
}

}  // namespace emu
