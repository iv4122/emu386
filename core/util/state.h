// Reads or writes the state of a device. The same function does both, so that the two can't drift apart:
//   void Pic::state(StateIo& s) { s(mask_, base_); s.list(queue_); }
// Numbers are stored in the byte order of the PC, which is also that of ARM64.
#pragma once
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

namespace emu {

class StateIo {
public:
    StateIo() : loading(false) {}
    StateIo(std::vector<uint8_t> data, uint32_t version) : loading(true), version(version), data(std::move(data)) {}

    const bool loading;
    const uint32_t version = 0;    // when loading: of this section in the file
    std::vector<uint8_t> data;
    bool ok = true;                // false: the data makes no sense

    template <class... T> void operator()(T&... v) { (one(v), ...); }
    // Registers and addresses: 64 bits in the file, so that a 64-bit processor will not need a new format.
    template <class... T> void wide(T&... v) { (one_wide(v), ...); }
    template <class C> void list(C& c, size_t limit = 1 << 20) {
        uint32_t n = uint32_t(c.size());
        one(n);
        if (loading) {
            check(n <= limit && n <= data.size() - at_);
            c.assign(ok ? n : 0, typename C::value_type());
        }
        for (auto& v : c) one(v);
    }
    void bytes(void* p, size_t n) {
        if (!loading) data.insert(data.end(), static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + n);
        else if (n > data.size() - at_) ok = false;
        else { std::memcpy(p, data.data() + at_, n); at_ += n; }
    }
    void check(bool good) { ok = ok && good; }
    bool finished() const { return ok && at_ == data.size(); }

private:
    template <class T> void one(T& v) {
        if constexpr (std::is_array_v<T>) {
            for (auto& e : v) one(e);
        } else if constexpr (std::is_same_v<T, bool>) {
            uint8_t b = v;
            bytes(&b, 1);
            if (loading) v = b != 0;
        } else {
            static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>);
            bytes(&v, sizeof v);
        }
    }
    template <class T> void one_wide(T& v) {
        if constexpr (std::is_array_v<T>) {
            for (auto& e : v) one_wide(e);
        } else {
            uint64_t w = v;
            one(w);
            if (loading) v = T(w);
        }
    }
    size_t at_ = 0;
};

}  // namespace emu
