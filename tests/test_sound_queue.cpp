// The sound queue with a machine and a loudspeaker whose clocks differ, with stalls and with pauses. Plays a tone and looks for
// gaps, clicks and wrong pitch.
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "machine/sound_queue.h"

using emu::SoundQueue;

namespace {
int failed = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok   " : "FAIL ", what.c_str());
    failed += !ok;
}

constexpr double kTone = 440, kLoud = 8000, kTurn = 2 * 3.14159265358979;

struct Result { double steepest = 0, pitch = 0; uint32_t gaps = 0, reserve = 0; size_t frames = 0; };

// The machine gives 4 ms at a time, `drift` too fast. `stall` ms long it gives nothing every 5 s, and then everything at once.
Result play(double drift, int stall, int seconds, size_t burst) {
    SoundQueue q;
    q.pulling(true);
    std::mt19937 rng(1);
    std::vector<int16_t> in, out(2 * burst);
    Result r;
    double made = 0, real = 0, before = 0;
    uint64_t sample = 0;
    int up = 0;
    size_t up_from = 0, up_to = 0, total = 0;
    while (real < seconds) {
        real += double(burst) / SoundQueue::kRate;
        const double in_gap = std::fmod(real, 5.0) * 1000;
        const double due = (real + double(rng() % 3) / 1000) * (1 + drift);
        if (!(real > 4 && in_gap < stall))
            while (made + 0.004 <= due) {
                in.clear();
                for (int n = 0; n < 192; n++, sample++) {
                    const auto v = int16_t(std::lround(kLoud * std::sin(kTurn * kTone * double(sample) / SoundQueue::kRate)));
                    in.insert(in.end(), {v, int16_t(-v)});
                }
                q.push(in.data(), 192);
                made += 0.004;
            }
        q.pull(out.data(), burst);
        for (size_t n = 0; n < burst; n++, total++) {
            const double v = out[2 * n];
            if (out[2 * n + 1] > -v + 1.5 || out[2 * n + 1] < -v - 1.5) r.steepest = 1e9;  // the two sides belong together
            if (real > 1) {
                r.steepest = std::max(r.steepest, std::fabs(v - before));
                if (before < 0 && v >= 0) { if (!up++) up_from = total; up_to = total; }
            }
            before = v;
        }
    }
    r.pitch = (up - 1) * double(SoundQueue::kRate) / double(up_to - up_from);
    r.gaps = q.gaps();
    r.reserve = q.reserve_ms();
    r.frames = total;
    return r;
}
}  // namespace

int main() {
    const double normal = kLoud * kTurn * kTone / SoundQueue::kRate;  // steepest place of the tone
    char line[200];
    for (size_t burst : {96, 192, 480, 1024})
        for (double drift : {0.0, 0.003, -0.003}) {
            const Result r = play(drift, 0, 60, burst);
            std::snprintf(line, sizeof line, "%4zu frames at once, %+.1f%% drift: %u gaps, pitch %.2f Hz, steepest %.0f of %.0f, reserve %u ms", burst, drift * 100, r.gaps, r.pitch, r.steepest, normal, r.reserve);
            check(r.gaps == 0 && std::fabs(r.pitch - kTone * (1 + drift)) < 0.5 && r.steepest < normal * 1.05 && r.reserve >= 15 && r.reserve < 90, line);
        }
    for (int stall : {20, 100, 300}) {
        const Result r = play(0.001, stall, 60, 192);
        const uint32_t stalls = 11;
        std::snprintf(line, sizeof line, "stalls of %3d ms: %u gaps, steepest %.0f of %.0f, reserve %u ms", stall, r.gaps, r.steepest, normal, r.reserve);
        check(r.gaps <= (stall > 150 ? stalls : stall > 20 ? 6u : 0u) && r.steepest < normal * 2.2 && r.reserve < 200, line);
    }

    SoundQueue q;
    std::vector<int16_t> quiet(384, 3), loud(384, 5000), out(384);
    bool asked = false;
    for (int n = 0; n < 1000; n++) asked |= q.push(quiet.data(), 192);
    check(!asked && q.reserve_ms() == 0, "silence wakes nobody");
    check(q.push(loud.data(), 192), "a sound does");
    for (int n = 0; n < 30; n++) q.push(quiet.data(), 192), asked |= q.push(loud.data(), 192);  // the loudspeaker needs a moment
    check(asked, "and asks until somebody comes");
    q.pulling(true);
    int pulls = 1;
    double heard = 0;
    while (q.pull(out.data(), 192)) {
        q.push(quiet.data(), 192);
        for (int16_t v : out) heard = std::max(heard, double(v));
        pulls++;
    }
    check(heard >= 4999 && pulls > 250 && pulls < 1600, "after some seconds of silence it ends (" + std::to_string(pulls * 4) + " ms)");
    for (int n = 0; n < 1000; n++) q.push(loud.data(), 192);
    check(q.reserve_ms() < 690, "nobody pulls: the queue does not overflow");
    std::printf(failed ? "%d FAILED\n" : "all passed\n", failed);
    return failed != 0;
}
