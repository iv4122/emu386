// The functions of Native.kt. One machine at a time. Functions that can fail return the reason, or null if all went well.
#include <cstring>
#include <jni.h>
#include <sched.h>
#include <shared_mutex>
#include <sys/resource.h>

#include "machine/library.h"
#include "machine/runner.h"
#include "phone_camera.h"
#include "phone_microphone.h"
#include "screen.h"
#include "speaker.h"
#include "util/json.h"
#include "util/png.h"

using namespace emu;

namespace {

std::shared_mutex mutex_;          // exclusive only while a machine is started or stopped
std::unique_ptr<Speaker> speaker_;  // these three before the runner, which uses them until its end
std::unique_ptr<PhoneMicrophone> microphone_;
std::unique_ptr<PhoneCamera> camera_;
std::unique_ptr<Runner> runner_;
std::atomic<uint64_t> machine_number_ = 0;
// One for each OpenGL thread: when the app goes from one PC to the next, the old and the new screen exist side by side.
thread_local Screen screen_;
thread_local uint64_t screen_number_ = 0;

jstring text(JNIEnv* env, const std::string& s) { return env->NewStringUTF(s.c_str()); }
jstring failure(JNIEnv* env, const std::string& s) { return s.empty() ? nullptr : text(env, s); }
std::string string(JNIEnv* env, jstring s) {
    if (!s) return "";
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c;
    env->ReleaseStringUTFChars(s, c);
    return out;
}
std::vector<uint8_t> bytes(JNIEnv* env, jbyteArray a) {
    std::vector<uint8_t> out(size_t(env->GetArrayLength(a)));
    env->GetByteArrayRegion(a, 0, jsize(out.size()), reinterpret_cast<jbyte*>(out.data()));
    return out;
}

// The machine's thread belongs on one of the fastest cores.
void use_fast_cores() {
    cpu_set_t fast;
    CPU_ZERO(&fast);
    long best = 0;
    for (int n = 0; n < CPU_SETSIZE; n++) {
        const std::string path = "/sys/devices/system/cpu/cpu" + std::to_string(n) + "/cpufreq/cpuinfo_max_freq";
        FILE* f = fopen(path.c_str(), "re");
        if (!f) { if (n >= 8) break; else continue; }
        long khz = 0;
        if (fscanf(f, "%ld", &khz) == 1 && khz >= best) {
            if (khz > best) CPU_ZERO(&fast);
            best = khz;
            CPU_SET(n, &fast);
        }
        fclose(f);
    }
    if (best) sched_setaffinity(0, sizeof fast, &fast);
    setpriority(PRIO_PROCESS, 0, -8);
}

std::unique_ptr<Disk> medium(const std::string& drive, const std::string& path, std::string& error) {
    if (drive == "cd") return Disk::open(path, Disk::Changes::None, "", error);
    return Disk::open(path, Disk::Changes::Keep, path + ".changes", error);
}
std::unique_ptr<Disk> hard_disk(const std::string& folder, ImageInfo& info, std::string& error) {
    if (!load_image(folder, info, error)) return nullptr;
    return Disk::open(info.disk_path(), Disk::Changes::Keep, info.changes_path(), error);
}

void connect_microphone(Machine& m, bool on) {
    m.microphone.connect(on ? [mic = microphone_.get()](int16_t* to, size_t count) { mic->listen(to, count); } : Microphone::Source());
}

std::string start(const std::string& options, std::vector<uint8_t> bios, std::vector<uint8_t> vga_bios) {
    std::string error;
    Json o;
    if (!Json::parse(options, o, error)) return error;
    if (runner_) return "another system is still running";
    MachineConfig c;
    c.bios = std::move(bios);
    c.vga_bios = std::move(vga_bios);
    ImageInfo info, second;
    if (!(c.hard_disk[0] = hard_disk(o.get("folder", ""), info, error))) return error;
    if (const std::string f = o.get("second", ""); !f.empty() && !(c.hard_disk[1] = hard_disk(f, second, error))) return error;
    if (const std::string f = o.get("cd", ""); !f.empty() && !(c.cd = medium("cd", f, error))) return error;
    if (const std::string f = o.get("floppy", ""); !f.empty() && !(c.floppy[0] = medium("floppy", f, error))) return error;
    c.profile = info.profile;
    c.boot = info.boot;
    c.ram_mb = info.ram_mb;
    c.video = info.video;
    c.sound = info.sound;
    c.network = info.network;
    c.usb = info.usb;
    if (const std::string f = o.get("stick", ""); !f.empty() && c.usb != UsbController::None && !(c.stick = medium("usb", f, error))) return error;
    c.start_time = int64_t(o.get("time", double(c.start_time)));
    auto machine = std::make_unique<Machine>(std::move(c));
    if (o.get("interpret", 0.0) != 0) machine->cpu.use_jit(0);
    if (const std::string f = o.get("state", ""); !f.empty() && !machine->load_state(f, error)) return error;
    Runner::Options r;
    r.mips = uint32_t(o.get("mips", 0.0));
    r.thread_start = use_fast_cores;
    speaker_ = std::make_unique<Speaker>();
    r.sound = [s = speaker_.get()](const int16_t* samples, size_t frames) { s->play(samples, frames); };
    microphone_ = std::make_unique<PhoneMicrophone>();
    const bool microphone = o.get("microphone", 0.0) != 0;
    microphone_->allow(microphone);
    connect_microphone(*machine, microphone);
    camera_ = std::make_unique<PhoneCamera>();
    if (machine->usb) {
        machine->usb->camera_source = [c = camera_.get()](const UsbCamera::Wish& wish, std::vector<uint8_t>& data) { return c->give(wish, data); };
        machine->usb->use_camera(o.get("camera", 0.0) != 0);  // also if that was different when the session was kept
    }
    runner_ = std::make_unique<Runner>(std::move(machine), std::move(r));
    machine_number_++;
    return "";
}

}  // namespace

#define NATIVE(type, name) extern "C" JNIEXPORT type JNICALL Java_org_emu386_app_Native_##name
#define RUNNING(otherwise) std::shared_lock lock(mutex_); if (!runner_) return otherwise

NATIVE(jstring, start)(JNIEnv* env, jobject, jstring options, jbyteArray bios, jbyteArray vga_bios) {
    std::unique_lock lock(mutex_);
    return failure(env, start(string(env, options), bytes(env, bios), bytes(env, vga_bios)));
}
NATIVE(void, stop)(JNIEnv*, jobject) {
    std::unique_lock lock(mutex_);
    runner_.reset();
    speaker_.reset();
    microphone_.reset();
    camera_.reset();
}
// A PC that waits doesn't listen. `microphone`: the user lets this PC use it
NATIVE(void, pause)(JNIEnv*, jobject, jboolean on, jboolean microphone) {
    RUNNING();
    runner_->pause(on);
    microphone_->allow(!on && microphone);
}
NATIVE(void, microphone)(JNIEnv*, jobject, jboolean on) {
    RUNNING();
    microphone_->allow(on);
    runner_->post([on = bool(on)](Machine& m) { connect_microphone(m, on); });
}
NATIVE(void, microphoneTone)(JNIEnv*, jobject, jint hertz) { RUNNING(); microphone_->tone(hertz); }
// Plugs the USB camera in or pulls it out
NATIVE(void, camera)(JNIEnv*, jobject, jboolean on) { RUNNING(); runner_->set_camera(on); }
NATIVE(jboolean, cameraWanted)(JNIEnv*, jobject) { RUNNING(false); return camera_->wanted(); }
NATIVE(void, cameraClosed)(JNIEnv*, jobject) { RUNNING(); camera_->closed(); }
NATIVE(void, cameraPicture)(JNIEnv* env, jobject, jobject y, jobject u, jobject v, jint y_row, jint uv_row, jint uv_step, jint width, jint height, jint turn) {
    RUNNING();
    Planes p{width, height, nullptr, nullptr, nullptr, y_row, uv_row, uv_step};
    const auto plane = [&](jobject from, const uint8_t*& to, int64_t needed) { to = static_cast<const uint8_t*>(env->GetDirectBufferAddress(from)); return to && env->GetDirectBufferCapacity(from) >= needed; };
    const int64_t color = int64_t(uv_row) * (height / 2 - 1) + int64_t(uv_step) * (width / 2 - 1) + 1;
    if (width < 2 || height < 2 || !plane(y, p.y, int64_t(y_row) * (height - 1) + width) || !plane(u, p.u, color) || !plane(v, p.v, color)) return;
    camera_->picture(p, turn);
}
NATIVE(void, reset)(JNIEnv*, jobject) { RUNNING(); runner_->post([](Machine& m) { m.request_reset(); }); }
NATIVE(void, powerButton)(JNIEnv*, jobject) { RUNNING(); runner_->post([](Machine& m) { if (m.power) m.power->press_button(); }); }
NATIVE(void, key)(JNIEnv*, jobject, jint code, jboolean down) {
    RUNNING();
    runner_->key(uint16_t(code), down);
}
NATIVE(void, mouse)(JNIEnv*, jobject, jint dx, jint dy, jint wheel, jint buttons) {
    RUNNING();
    runner_->post([=](Machine& m) { m.keyboard.mouse(dx, -dy, wheel, buttons); });
}
NATIVE(jboolean, pointerReady)(JNIEnv*, jobject) { RUNNING(false); return runner_->status().pointer; }
NATIVE(void, point)(JNIEnv*, jobject, jint x, jint y, jint wheel, jint buttons) {
    RUNNING();
    runner_->post([=](Machine& m) { m.point(x, y, wheel, buttons); });
}
NATIVE(jstring, insert)(JNIEnv* env, jobject, jstring drive, jstring path) {
    RUNNING(text(env, "nothing is running"));
    const std::string d = string(env, drive), p = string(env, path);
    std::string error;
    std::unique_ptr<Disk> disk;
    // The old medium has to be closed first: it could be the same one.
    auto set = [&](std::unique_ptr<Disk> medium) {
        if (d == "cd") runner_->set_cd(std::move(medium));
        else if (d == "usb") runner_->set_stick(std::move(medium));
        else runner_->set_floppy(0, std::move(medium));
    };
    set(nullptr);
    if (!p.empty() && !(disk = medium(d, p, error))) return text(env, error);
    if (disk) set(std::move(disk));
    return nullptr;
}
NATIVE(jstring, saveState)(JNIEnv* env, jobject, jstring path, jstring note) {
    RUNNING(text(env, "nothing is running"));
    const std::string p = string(env, path), n = string(env, note);
    return failure(env, runner_->call([&](Machine& m) { std::string e; m.save_state(p, n, e); return e; }));
}
NATIVE(jstring, stateNote)(JNIEnv* env, jobject, jstring path) {
    std::string note, error;
    return Machine::state_note(string(env, path), note, error) ? text(env, note) : nullptr;
}
NATIVE(jstring, status)(JNIEnv* env, jobject) {
    RUNNING(nullptr);
    const Runner::Status s = runner_->status();
    auto flag = [](bool b) { return b ? "true" : "false"; };
    return text(env, std::string("{\"paused\":") + flag(s.paused) + ",\"off\":" + flag(s.off) + ",\"pointer\":" + flag(s.pointer) + ",\"mips\":" + std::to_string(s.mips) +
                         ",\"busy\":" + std::to_string(s.busy) + ",\"guest_ms\":" + std::to_string(s.guest_ms) + ",\"read\":" + std::to_string(s.sectors_read) +
                         ",\"written\":" + std::to_string(s.sectors_written) + ",\"resets\":" + std::to_string(s.resets) + ",\"sound_ms\":" + std::to_string(speaker_->queue().reserve_ms()) +
                         ",\"sound_gaps\":" + std::to_string(speaker_->queue().gaps()) + ",\"recording\":" + flag(microphone_->wanted()) + ",\"microphone_open\":" + flag(microphone_->open()) +
                         ",\"camera_wanted\":" + flag(camera_->wanted()) + ",\"pictures\":" + std::to_string(s.pictures) + "}");
}
// The screen as it is now, for the list of systems. False if there is nothing to see, for example after the PC has switched off.
NATIVE(jboolean, screenshot)(JNIEnv* env, jobject, jstring path) {
    RUNNING(false);
    Frame f;
    runner_->call([&](Machine& m) { m.vga.render(f); return true; });
    if (f.width < 64 || std::memcmp(f.rgb.data(), f.rgb.data() + 3, f.rgb.size() - 3) == 0) return false;  // all pixels are the same
    const auto png = encode_png(f.width, f.height, f.rgb.data());
    return write_file(string(env, path), png.data(), png.size());
}
// What is on the screen in text mode, null in graphics modes. For tests and for copying text.
NATIVE(jstring, screenText)(JNIEnv* env, jobject) {
    RUNNING(nullptr);
    const TextScreen t = runner_->call([](Machine& m) { return m.vga.cells(); });
    if (t.cells.empty()) return nullptr;
    std::string all;
    for (const std::string& l : t.lines()) all += l + "\n";
    return text(env, all);
}

NATIVE(jstring, createDisk)(JNIEnv* env, jobject, jstring path, jlong size) {
    std::string error;
    return create_empty_image(string(env, path), uint64_t(size), error) ? nullptr : text(env, error);
}
// Is the disk of this image usable and free? Also brings everything written to it to the storage.
NATIVE(jstring, checkDisk)(JNIEnv* env, jobject, jstring folder) {
    std::string error;
    ImageInfo info;
    const auto d = hard_disk(string(env, folder), info, error);
    return d && d->flush() ? nullptr : text(env, error.empty() ? "can't write to the disk" : error);
}
// Original plus changes as one plain disk image
NATIVE(jstring, flatten)(JNIEnv* env, jobject, jstring folder, jstring path) {
    std::string error;
    ImageInfo info;
    const auto d = hard_disk(string(env, folder), info, error);
    return d && d->save_as(string(env, path), error) ? nullptr : text(env, error);
}

NATIVE(void, screenCreate)(JNIEnv*, jobject) { screen_.create(); }
// A different number for every picture of every machine
NATIVE(jlong, newestPicture)(JNIEnv*, jobject) {
    RUNNING(0);
    return jlong(machine_number_ << 40 | runner_->newest_picture());
}
NATIVE(void, screenDraw)(JNIEnv*, jobject, jint width, jint height) {
    std::shared_lock lock(mutex_);
    if (screen_number_ != machine_number_) {
        screen_.forget();
        screen_number_ = machine_number_;
    }
    screen_.draw(runner_.get(), width, height);
}
