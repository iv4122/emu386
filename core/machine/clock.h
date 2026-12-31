// Guest time and timers. Time follows the number of executed instructions, so every run is repeatable.
#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <vector>

#include "../cpu/cpu.h"
#include "../util/state.h"

namespace emu {

constexpr uint64_t kMicrosecond = 1000, kMillisecond = 1000 * kMicrosecond, kSecond = 1000 * kMillisecond;

struct Timer {
    static constexpr uint64_t kNever = ~0ull;
    uint64_t when = kNever;  // in picoseconds
    std::function<void()> fire;
};

class Clock {
public:
    explicit Clock(Cpu& cpu) : cpu_(cpu) {}

    uint64_t now_ps() const { return base_ + uint64_t(slice_ - (slice_ ? cpu_.budget : 0)) * insn_ps_; }
    uint64_t now() const { return now_ps() / 1000; }  // nanoseconds since power-on
    uint64_t instructions() const { return instructions_; }  // executed so far, not counting a running slice

    void add(Timer& t) { timers_.push_back(&t); }
    void at(Timer& t, uint64_t ns) {
        t.when = ns * 1000;
        next_ = std::min(next_, t.when);
        if (slice_ && t.when < end_) cpu_.stop();  // sooner than the CPU was told to stop
    }
    void after(Timer& t, uint64_t ns) { at(t, now() + ns); }
    void cancel(Timer& t) { t.when = Timer::kNever; }
    static bool armed(const Timer& t) { return t.when != Timer::kNever; }

    // For the machine's main loop
    uint64_t next_ps() const { return next_; }
    void run_due() {
        while (next_ <= base_) {
            for (Timer* t : timers_)
                if (t->when <= base_) {
                    t->when = Timer::kNever;
                    t->fire();
                }
            next_ = Timer::kNever;
            for (Timer* t : timers_) next_ = std::min(next_, t->when);
        }
    }
    void run_cpu(uint64_t until_ps) {
        end_ = until_ps;
        slice_ = int64_t(std::min<uint64_t>((until_ps - base_ + insn_ps_ - 1) / insn_ps_, 1u << 24));
        const uint64_t done = cpu_.run(slice_);
        base_ += done * insn_ps_;
        instructions_ += done;
        slice_ = 0;
    }
    void skip_to(uint64_t ps) { base_ = std::max(base_, ps); }
    void set_speed(uint32_t mips) { insn_ps_ = 1000000 / mips; }
    uint32_t speed() const { return 1000000 / insn_ps_; }

    void state(StateIo& s) {
        s(instructions_, base_, insn_ps_);
        s.check(insn_ps_ > 0);
    }
    void loaded() {  // all timers have their old values again
        next_ = Timer::kNever;
        for (Timer* t : timers_) next_ = std::min(next_, t->when);
    }

private:
    Cpu& cpu_;
    std::vector<Timer*> timers_;
    uint64_t instructions_ = 0;
    uint64_t base_ = 0, end_ = 0, next_ = Timer::kNever;
    int64_t slice_ = 0;       // instructions given to the CPU, 0 while it is not running
    uint32_t insn_ps_ = 10000;  // 100 million instructions per second
};

}  // namespace emu
