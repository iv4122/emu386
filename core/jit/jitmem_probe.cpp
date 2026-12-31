#include "jitmem_probe.h"

#include <cerrno>
#include <chrono>
#include <csetjmp>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <functional>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#if defined(__ANDROID__)
#include <android/sharedmem.h>
#endif

namespace emu::jit {
namespace {

using Fn = int (*)();

// int f() { return value; }
size_t emit(uint8_t* at, uint16_t value) {
#if defined(__aarch64__)
    uint32_t code[2] = {0x52800000u | (uint32_t(value) << 5), 0xD65F03C0u};  // movz w0, #value ; ret
#elif defined(__x86_64__)
    uint8_t code[6] = {0xB8, uint8_t(value), uint8_t(value >> 8), 0, 0, 0xC3};  // mov eax, value ; ret
#else
#error unsupported host
#endif
    std::memcpy(at, code, sizeof code);
    return sizeof code;
}

void sync_icache(uint8_t* at, size_t n) {
    __builtin___clear_cache(reinterpret_cast<char*>(at), reinterpret_cast<char*>(at + n));
}

sigjmp_buf g_jump;
void on_fault(int sig) { siglongjmp(g_jump, sig); }

struct FaultGuard {
    struct sigaction old_segv {}, old_bus {}, old_ill {};
    FaultGuard() {
        struct sigaction sa {};
        sa.sa_handler = on_fault;
        sigaction(SIGSEGV, &sa, &old_segv);
        sigaction(SIGBUS, &sa, &old_bus);
        sigaction(SIGILL, &sa, &old_ill);
    }
    ~FaultGuard() {
        sigaction(SIGSEGV, &old_segv, nullptr);
        sigaction(SIGBUS, &old_bus, nullptr);
        sigaction(SIGILL, &old_ill, nullptr);
    }
};

std::string err(const char* step) { return std::string(step) + ": " + std::strerror(errno); }

struct Region {
    uint8_t* write = nullptr;
    uint8_t* exec = nullptr;
    size_t size = 0;
    bool flip = false;  // needs mprotect between writing and running
    int fd = -1;
    ~Region() {
        if (write) munmap(write, size);
        if (exec && exec != write) munmap(exec, size);
        if (fd >= 0) close(fd);
    }
};

std::string map_shared(Region& r) {
    void* w = mmap(nullptr, r.size, PROT_READ | PROT_WRITE, MAP_SHARED, r.fd, 0);
    if (w == MAP_FAILED) return err("map writable view");
    r.write = static_cast<uint8_t*>(w);
    void* x = mmap(nullptr, r.size, PROT_READ | PROT_EXEC, MAP_SHARED, r.fd, 0);
    if (x == MAP_FAILED) return err("map executable view");
    r.exec = static_cast<uint8_t*>(x);
    return "";
}

ProbeResult probe(const char* name, const std::function<std::string(Region&)>& create) {
    ProbeResult res;
    res.method = name;
    Region r;
    r.size = size_t(sysconf(_SC_PAGESIZE)) * 4;
    res.detail = create(r);
    if (!res.detail.empty()) return res;

    FaultGuard guard;
    if (int sig = sigsetjmp(g_jump, 1)) {
        res.detail = "crashed with signal " + std::to_string(sig);
        return res;
    }
    constexpr int kPatches = 1000;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kPatches; i++) {
        if (r.flip && mprotect(r.write, r.size, PROT_READ | PROT_WRITE)) { res.detail = err("make writable"); return res; }
        size_t n = emit(r.write, uint16_t(i + 1));
        if (r.flip && mprotect(r.write, r.size, PROT_READ | PROT_EXEC)) { res.detail = err("make executable"); return res; }
        sync_icache(r.exec, n);
        int got = reinterpret_cast<Fn>(r.exec)();
        if (got != i + 1) {
            res.detail = "ran old code after change " + std::to_string(i);
            return res;
        }
    }
    res.patch_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / kPatches;
    res.ok = true;
    return res;
}

std::string anon(Region& r, int prot) {
    void* p = mmap(nullptr, r.size, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return err("mmap");
    r.write = r.exec = static_cast<uint8_t*>(p);
    return "";
}

}  // namespace

std::vector<ProbeResult> probe_all() {
    std::vector<ProbeResult> out;
    out.push_back(probe("anonymous, switch RW/RX", [](Region& r) { r.flip = true; return anon(r, PROT_READ | PROT_WRITE); }));
    out.push_back(probe("memfd, two views", [](Region& r) {
        r.fd = int(syscall(__NR_memfd_create, "emu-jit", 1u /* MFD_CLOEXEC */));
        if (r.fd < 0) return err("memfd_create");
        if (ftruncate(r.fd, off_t(r.size))) return err("ftruncate");
        return map_shared(r);
    }));
#if defined(__ANDROID__)
    out.push_back(probe("ASharedMemory, two views", [](Region& r) {
        r.fd = ASharedMemory_create("emu-jit", r.size);
        if (r.fd < 0) return err("ASharedMemory_create");
        return map_shared(r);
    }));
#endif
    out.push_back(probe("anonymous, RWX", [](Region& r) { return anon(r, PROT_READ | PROT_WRITE | PROT_EXEC); }));
    return out;
}

}  // namespace emu::jit
