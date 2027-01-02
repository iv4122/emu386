#include "runner.h"

#include <algorithm>
#include <cmath>
#include <pthread.h>

namespace emu {
namespace {
constexpr uint64_t kSlice = 4 * kMillisecond;        // guest time between two looks at tasks and the picture
constexpr uint64_t kMostBehind = 200 * kMillisecond; // more than this is not made up for
constexpr int kParts = 4;                            // the speed is chosen again after each part of a slice
constexpr uint64_t kHeld = 20 * kMillisecond;        // Ctrl stays down after the last other key. Windows 98 needs about 8 after its start
constexpr uint64_t kStatusEvery = 100 * kMillisecond;
constexpr auto kFlushEvery = std::chrono::seconds(3);
constexpr uint32_t kSlowest = 5, kFastest = 2000;
bool modifier(uint16_t code) {
    const int key = code & 0xFF;
    return key == 0x1D || key == 0x38 || key == 0x2A || key == 0x36 || code == 0xE05B || code == 0xE05C;
}
uint64_t ns(std::chrono::steady_clock::duration d) { return uint64_t(std::chrono::nanoseconds(d).count()); }
}

Runner::Runner(std::unique_ptr<Machine> machine, Options options) : machine_(std::move(machine)), options_(std::move(options)) {
    if (options_.mips) machine_->clock.set_speed(options_.mips);
    if (options_.sound) machine_->audio.listen(true);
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

void Runner::key(uint16_t code, bool down) {
    post([this, code, down](Machine&) {
        keys_.emplace_back(code, down);
        send_keys();
    });
}

void Runner::send_keys() {
    const uint64_t now = machine_->clock.now();
    for (; !keys_.empty(); keys_.pop_front()) {
        const auto [code, down] = keys_.front();
        if (!down && modifier(code) && now < release_ && !idle_) return;
        if (down && !modifier(code)) release_ = now + kHeld;
        machine_->key(code, down);
    }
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

void Runner::set_camera(bool on) {
    post([on](Machine& m) { if (m.usb) m.usb->use_camera(on); });
}

void Runner::set_stick(std::unique_ptr<Disk> disk) {
    auto shared = std::make_shared<std::unique_ptr<Disk>>(std::move(disk));
    call([this, shared](Machine& m) {
        std::lock_guard lock(media_mutex_);
        if (m.usb) m.usb->plug_stick(std::move(*shared));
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
    if (!blinks && !machine_->vga.changed_since(shown_version_, picture_)) return;
    picture_wanted_ = false;
    shown_version_ = machine_->vga.version();
    shown_blink_ = blink;
    std::lock_guard lock(picture_mutex_);
    machine_->vga.picture().copy_to(picture_);
    picture_time_ = now;
    picture_number_++;
}

// Chooses the guest speed after each millisecond. `most` is how many instructions would have fitted into it.
// The guest's work can become ten times harder from one moment to the next, for example when it goes from calculating to loading
// drivers. So this looks at the last few milliseconds only, and at how late the guest's clock is:
// - Late: the speed goes below what is possible, and the clock catches up. This costs the guest nothing, the work goes on all the time.
// - Not late at all: the speed goes above it. Otherwise this thread would sleep while the guest has work to do, and that does cost
//   something, also because Android then lowers the clock of the core.
// - The guest had time left: nothing to measure. The speed goes back to the usual one, to be ready for the next work.
void Runner::tune(double host_ns, double instructions, double most, double late_ns) {
    const double late = late_ns / kMillisecond, speed = machine_->clock.speed();
    if (options_.mips || host_ns <= 0) return;
    double wanted;
    if (late < 4 && instructions < 0.9 * most) {
        wanted = std::min(speed * 1.1 + 1, usual_.speed());
        if (wanted <= speed) return;
    } else {
        if (instructions < 0.1 * most) return;
        recent_.add(instructions, host_ns, 8.0 * kMillisecond);
        if (working_) usual_.add(instructions, host_ns, 300.0 * kMillisecond);  // timer interrupts of an idle guest say nothing about it
        wanted = recent_.speed() * (late < 8 ? std::min(2.0, 3 - late / 4) : std::max(0.5, 1 - (late - 8) / 84));
    }
    machine_->clock.set_speed(uint32_t(std::clamp(wanted + 0.5, double(kSlowest), double(kFastest))));
}

void Runner::Measured::add(double n, double host_ns, double memory_ns) {
    const double keep = std::exp(-std::max(host_ns, double(kSlice / kParts)) / memory_ns);
    instructions = instructions * keep + n;
    ns = ns * keep + host_ns;
}

void Runner::run_slice(uint64_t behind) {
    Machine& m = *machine_;
    double late = double(behind);
    for (int n = 0; n < kParts && !m.stopped(); n++) {
        const auto start = Time::now();
        const uint64_t before = m.clock.instructions(), from = m.clock.now();
        const double speed = m.clock.speed();
        m.run_for(kSlice / kParts);
        const double done = double(m.clock.now() - from), took = double(ns(Time::now() - start)), instructions = double(m.clock.instructions() - before);
        late += took - done;
        tune(took, instructions, done * speed / 1000, late);
        sum_.guest_ns += done;
        sum_.instructions += instructions;
        sum_.most += done * speed / 1000;
    }
    if (std::vector<int16_t>& samples = m.audio.samples(); !samples.empty()) {
        options_.sound(samples.data(), samples.size() / 2);
        samples.clear();
    }
    if (sum_.guest_ns < double(kStatusEvery)) return;
    const double busy = sum_.instructions / sum_.most;  // 1 = the guest was never idle
    working_ = busy > 0.3;
    std::lock_guard lock(status_mutex_);
    status_.mips = options_.mips ? options_.mips : uint32_t(usual_.speed());
    status_.busy = std::min(100, int(busy * 100));
    sum_ = {};
}

void Runner::loop() {
    pthread_setname_np(pthread_self(), "machine");
    if (options_.thread_start) options_.thread_start();
    Machine& m = *machine_;
    std::vector<std::function<void(Machine&)>> tasks;
    auto last = Time::now();
    uint64_t behind = 0;
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            const bool stopped = m.stopped();
            const bool idle = paused_ || stopped;
            {
                std::lock_guard status(status_mutex_);
                status_.paused = paused_;
                status_.off = stopped;
                status_.pointer = m.usb && m.usb->pointer_ready();
                status_.guest_ms = m.clock.now() / kMillisecond;
                status_.sectors_read = m.ide.sectors_read();
                status_.sectors_written = m.ide.sectors_written();
                status_.resets = m.resets();
                status_.pictures = m.usb && m.usb->camera() ? m.usb->camera()->pictures() : 0;
            }
            if (idle) {
                // The picture may be asked for only now, so look from time to time.
                wake_.wait_for(lock, std::chrono::milliseconds(50), [&] { return quit_ || !tasks_.empty() || (paused_ || stopped) != idle; });
            } else if (behind < kSlice) {
                wake_.wait_for(lock, std::chrono::nanoseconds(kSlice - behind), [&] { return quit_ || !tasks_.empty(); });
            }
            if (quit_) return;
            idle_ = paused_ || stopped;  // a pause may have begun while this thread was waiting
            tasks.swap(tasks_);
        }
        send_keys();
        for (auto& t : tasks) t(m);
        tasks.clear();

        const auto now = Time::now();
        behind = idle_ ? 0 : std::min(behind + ns(now - last), kMostBehind);
        last = now;
        if (behind >= kSlice) {
            const uint64_t from = m.clock.now();
            run_slice(behind);
            behind -= std::min(behind, m.clock.now() - from);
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
