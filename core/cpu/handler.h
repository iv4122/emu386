// What the files with instruction handlers (exec.cpp, simd.cpp) have in common. See cpu.h for the rules handlers must follow.
#pragma once
#include <type_traits>

#include "ops.h"

namespace emu {
namespace {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
template <class T> using S = std::make_signed_t<T>;
template <class T> constexpr int kBits = int(sizeof(T)) * 8;
template <class T> using Wide = std::conditional_t<sizeof(T) == 1, u16, std::conditional_t<sizeof(T) == 2, u32, u64>>;

#define H(name) void name(Cpu& c, const Insn* i)
#define ALWAYS __attribute__((always_inline))
#define NEXT [[clang::musttail]] return i[1].fn(c, i + 1)
#define DISPATCH                                                               \
    do {                                                                       \
        if (const Insn* n_ = c.lookup(); EMU_LIKELY(n_ != nullptr)) {          \
            [[clang::musttail]] return n_->fn(c, n_);                          \
        }                                                                      \
        [[clang::musttail]] return dispatch(c, i);                             \
    } while (0)
// A handler that does not go to the next instruction must be the last of its block (`ends` in decode.cpp), otherwise
// run() counts instructions that never ran.
#define END_BLOCK do { c.eip = next_eip(c, i); DISPATCH; } while (0)  // for instructions after which run() may have work

// --- helpers

template <class T> EMU_INLINE T get(const Cpu& c, u8 off) {
    T v;
    std::memcpy(&v, reinterpret_cast<const char*>(c.r) + off, sizeof v);
    return v;
}
template <class T> EMU_INLINE void put(Cpu& c, u8 off, T v) { std::memcpy(reinterpret_cast<char*>(c.r) + off, &v, sizeof v); }
template <class T> EMU_INLINE T acc(const Cpu& c) { return T(c.r[EAX]); }
template <class T> EMU_INLINE void set_acc(Cpu& c, T v) { put<T>(c, EAX * 4, v); }

EMU_INLINE u32 address(const Cpu& c, const Insn* i) {
    return (get<u32>(c, i->base) + (get<u32>(c, i->index) << i->scale) + i->disp) & i->amask;
}
EMU_INLINE u32 next_eip(const Cpu& c, const Insn* i) { return c.eip + i->off + i->len; }
EMU_INLINE u32 merge(u32 old, u32 v, u32 mask) { return (old & ~mask) | (v & mask); }

}  // namespace
}  // namespace emu
