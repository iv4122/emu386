// x86 CPU: registers, memory access and execution.
//
// How it runs: machine code is decoded into blocks of Insn, cached by physical address. Every Insn has a
// handler that ends by jumping to the next one (guaranteed tail call), so there is no central loop.
//
// Fault rule: a handler changes registers and flags only after all its memory accesses have succeeded.
// (Exceptions, copied from the real chip: POPA, and the flags of AAM 0.)
// Memory access functions do not return on a fault, they jump back to run().
#pragma once
#include <algorithm>
#include <csetjmp>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#include "../bus.h"
#include "../jit/jit.h"
#include "fpu.h"

#if !defined(__clang__)
#error "The CPU core needs clang (guaranteed tail calls)."
#endif

#define EMU_LIKELY(x) __builtin_expect(!!(x), 1)
#define EMU_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define EMU_INLINE inline __attribute__((always_inline))
#define EMU_NOINLINE __attribute__((noinline))

namespace emu {

class StateIo;

enum Reg : uint8_t { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI, RZERO };  // RZERO always reads as 0
enum Seg : uint8_t { ES, CS, SS, DS, FS, GS, SEG_COUNT };

enum : uint32_t {
    F_CF = 1u << 0, F_PF = 1u << 2, F_AF = 1u << 4, F_ZF = 1u << 6, F_SF = 1u << 7, F_TF = 1u << 8, F_IF = 1u << 9,
    F_DF = 1u << 10, F_OF = 1u << 11, F_IOPL = 3u << 12, F_NT = 1u << 14, F_RF = 1u << 16, F_VM = 1u << 17, F_AC = 1u << 18,
    F_ID = 1u << 21,
    F_ARITH = F_CF | F_PF | F_AF | F_ZF | F_SF | F_OF,
};
enum : uint32_t { CR0_PE = 1, CR0_MP = 2, CR0_EM = 4, CR0_TS = 8, CR0_ET = 16, CR0_NE = 32, CR0_WP = 1u << 16, CR0_AM = 1u << 18, CR0_NW = 1u << 29, CR0_CD = 1u << 30, CR0_PG = 1u << 31 };
enum : uint32_t { CR4_TSD = 4, CR4_DE = 8, CR4_PSE = 16, CR4_PAE = 32, CR4_MCE = 64, CR4_PGE = 128, CR4_PCE = 256, CR4_OSFXSR = 512, CR4_OSXMMEXCPT = 1024 };
enum Vector : uint8_t {
    EX_DE = 0, EX_DB = 1, EX_BP = 3, EX_OF = 4, EX_BR = 5, EX_UD = 6, EX_NM = 7, EX_DF = 8, EX_TS = 10, EX_NP = 11, EX_SS = 12, EX_GP = 13, EX_PF = 14, EX_MF = 16, EX_AC = 17, EX_XM = 19,
};

// I386: 386DX without coprocessor. I486: 486SX, also without. Pentium: 200 MHz without MMX, coprocessor included.
// PentiumIII: with MMX, SSE, large physical addresses and global pages. Without a local APIC. Each one can do what the ones before it can.
enum class Model : uint8_t { I386, I486, Pentium, PentiumIII };

// The offsets a program may use in a segment, for the quick check before every access. Made for 1, 2 and 4 bytes.
struct Window {
    uint64_t low = 1ull << 40, span = 3;  // first offset, and distance to the last one: 3 or more. Like this, nothing fits
    bool has(uint32_t off, uint32_t size) const { return uint64_t(off) - low <= span - (size - 1); }
};

struct Segment {
    // Bits of `access`, taken from a segment descriptor
    enum : uint16_t { ACCESSED = 1, WRITABLE = 2, READABLE = 2, DOWN = 4, CONFORMING = 4, CODE = 8, NORMAL = 0x10, PRESENT = 0x80, BIG = 0x4000, PAGES = 0x8000 };
    uint32_t base = 0;
    uint32_t limit = 0xFFFF;
    uint16_t sel = 0;
    uint16_t access = PRESENT | NORMAL | WRITABLE | ACCESSED;
    Window readable{0, 0xFFFF}, writable{0, 0xFFFF};
    // For data that begins at address 0 and goes up to the end of the 4 GB. ALL: nothing to check. ABOVE: only the first offset,
    // which is how 32-bit Windows programs look.
    enum Flat : uint8_t { LIMITED, ABOVE, ALL };
    Flat flat = LIMITED;
    void update();  // sets these three, after a change of limit or access
};
struct TableReg { uint32_t base = 0; uint32_t limit = 0; };
struct Descriptor {
    uint32_t lo = 0, hi = 0;
    uint32_t at = 0;  // linear address
    uint32_t base() const { return lo >> 16 | (hi & 0xFF) << 16 | (hi & 0xFF000000); }
    uint32_t limit() const { const uint32_t l = (lo & 0xFFFF) | (hi & 0xF0000); return hi & 1u << 23 ? l << 12 | 0xFFF : l; }
    uint16_t access() const { return uint16_t(hi >> 8 & 0xF0FF); }
    int dpl() const { return hi >> 13 & 3; }
    int system_type() const { return hi >> 8 & 0xF; }
    bool normal() const { return hi >> 8 & Segment::NORMAL; }  // code or data, not a system descriptor
    bool code() const { return (hi >> 8 & (Segment::NORMAL | Segment::CODE)) == (Segment::NORMAL | Segment::CODE); }
    bool conforming() const { return hi >> 8 & Segment::CONFORMING; }
    bool present() const { return hi >> 8 & Segment::PRESENT; }
};

// Arithmetic flags, kept as the ingredients of the last result and worked out only when something reads them.
struct Flags {
    uint32_t res = 1;  // result, sign-extended: ZF = (res == 0)
    uint32_t cv = 0;   // bit 31: CF, bit 30: carry into the top bit. OF = bit 31 ^ bit 30
    uint32_t cin = 0;  // bit 4: AF
    uint32_t ex = 0;   // corrections for flags that no result can produce: SF and PF come from (res ^ ex)

    bool cf() const { return cv >> 31; }
    bool of() const { return ((cv >> 31) ^ (cv >> 30)) & 1; }
    bool zf() const { return res == 0; }
    bool sf() const { return (res ^ ex) >> 31; }
    bool af() const { return (cin >> 4) & 1; }
    bool pf() const { return !__builtin_parity((res ^ ex) & 0xFF); }
    void set_cf_of(bool c, bool o) { cv = uint32_t(c) << 31 | uint32_t(c != o) << 30; }
    uint32_t get() const { return cf() | uint32_t(pf()) << 2 | uint32_t(af()) << 4 | uint32_t(zf()) << 6 | uint32_t(sf()) << 7 | uint32_t(of()) << 11; }
    void set(uint32_t f) {
        res = f & F_ZF ? 0 : 1;
        ex = (f & F_SF ? 0x80000000u : 0) | (bool(f & F_PF) != bool(f & F_ZF) ? 1 : 0);  // res 0 has even parity, 1 odd
        cin = f & F_AF;
        set_cf_of(f & F_CF, f & F_OF);
    }
};

// A large array of zeros that takes real memory only where it is used.
template <class T> class Lazy {
public:
    explicit Lazy(size_t count) : p_(static_cast<T*>(std::calloc(count, sizeof(T)))) { if (!p_) throw std::bad_alloc(); }
    ~Lazy() { std::free(p_); }
    Lazy(const Lazy&) = delete;
    Lazy& operator=(const Lazy&) = delete;
    T& operator[](size_t n) const { return p_[n]; }
private:
    friend class Compiler;  // jit.cpp
    T* p_;
};

struct Cpu;
struct Insn;

// A register of SSE: four numbers, the first one in the lowest bits
struct alignas(16) Xmm {
    uint32_t d[4];
    uint64_t half(int n) const { return uint64_t(d[2 * n + 1]) << 32 | d[2 * n]; }
    void set_half(int n, uint64_t v) { d[2 * n] = uint32_t(v); d[2 * n + 1] = uint32_t(v >> 32); }
};
using Handler = void (*)(Cpu&, const Insn*);

struct Insn {
    Handler fn;
    uint32_t disp, imm;
    uint32_t amask;                    // 0xFFFF or 0xFFFFFFFF: address size
    uint16_t imm2;                     // selector of a far pointer, nesting level of ENTER, or error code of a page fault
    uint16_t off;                      // position of this instruction in its block
    uint8_t base, index, scale, seg;   // memory operand. base and index are byte offsets into Cpu::r
    uint8_t reg, rm;                   // register operands, as byte offsets into Cpu::r
    uint8_t len;
    uint8_t aux;
};
static_assert(sizeof(Insn) == 32 || sizeof(void*) != 8);

struct Block {
    uint32_t phys, tag;
    uint16_t count, bytes;
    uint32_t runs;         // how often, until it is compiled
    Block* next_in_page;   // list of the blocks of a page, so that a write can find them
    Block** link_to_this;  // where the list points to this block
    Handler first;         // the handler of the first instruction; insns[0].fn may count or lead to compiled code instead
    const void* code;      // where compiled code of other blocks may jump to
    Link* links;           // jumps in compiled code that lead here
    void unlink() { *link_to_this = next_in_page; if (next_in_page) next_in_page->link_to_this = link_to_this; }
    Insn insns[1];
};

struct Tlb {
    uint32_t tag;      // number of the linear page: address >> 12
    uintptr_t addend;  // host address = linear address + addend
    static constexpr uint32_t kEmpty = ~0u;  // no page has this number
    // The entry is chosen by the first byte, and the page of the last byte is compared: an access that goes on in the next
    // page never fits. All others do, also unaligned ones, which Windows programs use all the time.
    bool has(uint32_t la, uint32_t size) const { return tag == (la + size - 1) >> 12; }
};

// A page with decoded code has a map with one bit per byte: may this byte belong to a block?
struct CodeMap { uint64_t bits[64]; uint64_t end; };  // `end` stays 0, so that 16 bits can be read from any byte
struct CodePages { Block* blocks = nullptr; CodeMap* map = nullptr; bool listed = false; };  // for one page of memory

// Writes to such a page have to leave the code alone, so they are not in the normal table but here, with a look at the map.
// Windows keeps a lot of its data right next to code.
struct alignas(32) GuardedTlb { uint32_t tag; uintptr_t addend; const CodePages* page; };

struct TlbSet {
    static constexpr uint32_t kSize = 256, kGuarded = 64;
    Tlb read[kSize], write[kSize];
    GuardedTlb guarded[kGuarded];
    // One bit for each place that may be in use, and for those with a global page. Systems empty the TLB thousands of times per second.
    uint64_t used[3][kSize / 64] = {}, global[3][kSize / 64] = {};  // for read, write, guarded
    TlbSet() {
        for (Tlb& t : read) t = {Tlb::kEmpty, 0};
        for (Tlb& t : write) t = {Tlb::kEmpty, 0};
        for (GuardedTlb& t : guarded) t = {Tlb::kEmpty, 0, nullptr};
    }
    void put(bool to_write, uint32_t la, uintptr_t addend, bool is_global) {
        const uint32_t n = (la >> 12) % kSize;
        (to_write ? write : read)[n] = {la >> 12, addend};
        mark(to_write, n, is_global);
    }
    void put_guarded(uint32_t la, uintptr_t addend, const CodePages* page, bool is_global) {
        const uint32_t n = (la >> 12) % kGuarded;
        guarded[n] = {la >> 12, addend, page};
        mark(2, n, is_global);
    }
    void clear(bool keep_global = false) {
        for (int side = 0; side < 3; side++)
            for (uint32_t w = 0; w < kSize / 64; w++) {
                uint64_t gone = used[side][w] & ~(keep_global ? global[side][w] : 0);
                used[side][w] &= ~gone;
                for (; gone; gone &= gone - 1) {
                    const uint32_t n = w * 64 + uint32_t(__builtin_ctzll(gone));
                    (side == 0 ? read[n].tag : side == 1 ? write[n].tag : guarded[n].tag) = Tlb::kEmpty;
                }
            }
    }
    void mark(int side, uint32_t n, bool is_global) {
        const uint64_t bit = 1ull << n % 64;
        used[side][n / 64] |= bit;
        global[side][n / 64] = (global[side][n / 64] & ~bit) | (is_global ? bit : 0);
    }
    // Where to write if the page has code, but not in these bytes. Otherwise null.
    uint8_t* find_guarded(uint32_t la, uint32_t size) const {
        const GuardedTlb& t = guarded[(la >> 12) % kGuarded];
        if (t.tag != (la + size - 1) >> 12 || !t.page->map) return nullptr;
        uint16_t bits;
        std::memcpy(&bits, reinterpret_cast<const char*>(t.page->map->bits) + ((la & 0xFFF) >> 3), sizeof bits);
        if (bits >> (la & 7) & ((1u << size) - 1)) return nullptr;
        return reinterpret_cast<uint8_t*>(la + t.addend);
    }
};

struct Cpu {
    // --- registers
    alignas(64) uint32_t r[9] = {};
    uint32_t eip = 0;      // while a block runs: address of the block
    Flags f;
    uint32_t eflags = 2;   // all flags except the arithmetic ones, which are in f
    uint32_t sp_mask = 0xFFFF;
    int64_t budget = 0;    // instructions left before run() returns
    uint32_t event = 0;    // not 0: run() has something to do before the next block
    uint32_t code_page = 1, code_phys = 0;  // linear and physical address of the current code page
    uint32_t code_tag = 0;
    uint32_t code_stamp = 0;  // changes when a linear address may lead to other code than before. For the jump table of the compiler
    Block* block = nullptr;
    TlbSet* tlb = nullptr;               // the one for the current privilege, or the one that stays empty
    Segment seg[SEG_COUNT];
    uint32_t cs_limit = 0xFFFF;
    uint32_t cr0 = CR0_ET, cr2 = 0, cr3 = 0, cr4 = 0;
    uint32_t dr[8] = {0, 0, 0, 0, 0, 0, 0xFFFF0FF0, 0x400};
    uint32_t tr[8] = {};
    TableReg gdtr, idtr{0, 0x3FF};
    TableReg ldtr, tss;                  // base and limit of the current ones
    uint16_t ldt_sel = 0, tss_sel = 0;
    bool tss32 = true;                   // layout of the current task state segment
    uint32_t a20_mask = ~0u;             // clears address bit 20 while the A20 gate is shut
    Model model = Model::I386;
    uint8_t cpl = 0;                     // current privilege level. 3 in virtual 8086 mode
    bool prot = false;                   // segments work the protected way: CR0.PE is on and this is not virtual 8086 mode
    bool big = false;                    // the code segment is 32-bit
    bool halted = false, shutdown = false;
    enum Inhibit : uint8_t { NOTHING, INTERRUPTS, TRAPS };  // each one includes the ones before it
    Inhibit inhibit = NOTHING;  // what must not come before the next instruction: after STI interrupts, after MOV SS also the trace trap
    bool irq_line = false;   // an interrupt controller wants attention; irq_ack() returns the vector
    void set_irq(bool on) { irq_line = on; if (on) event = 1; }

    int last_vector = -1;    // for tests: the last exception or interrupt delivered
    Fpu fpu;
    uint32_t msr_tr12 = 0, msr_events = 0;  // Pentium test and performance registers: kept, but without effect
    uint64_t tsc_offset = 0, counter[2] = {};
    Xmm xmm[8] = {};
    uint32_t mxcsr = 0x1F80;
    uint64_t directory[4] = {};              // with large physical addresses (CR4.PAE): the four page directories, read when CR3 is loaded
    static constexpr int kMsrs = 88;
    uint64_t msr[kMsrs] = {};                // Pentium III: model-specific registers, in the order of the list in msr.cpp
    bool read_msr(uint32_t number, uint64_t& value);  // false: there is no such register
    bool write_msr(uint32_t number, uint64_t value);  // false: or the value is not allowed
    uint64_t msr_value(uint32_t number) const;        // of one that is in the list

    // Like `tlb`, for the pages that code runs in: a jump to another page needs no page walk.
    struct alignas(16) CodePage {
        uint32_t key, phys;
        // These two stay when the page is forgotten. If it turns out to be at the same place as before, jumps that were known then are
        // still right: those since the code_stamp `since` (without its lower 9 bits). Windows flushes the TLB all the time.
        uint32_t last, since;
        static constexpr uint32_t kCount = 1024, VALID = 1, USER = 2;  // key: linear address of the page with these bits, or 0
        static uint32_t slot(uint32_t la) { return (la >> 12 ^ la >> 22) % kCount; }
    };
    CodePage code_tlb[CodePage::kCount] = {};
    uint64_t code_used[CodePage::kCount / 64] = {}, code_global[CodePage::kCount / 64] = {};  // as in TlbSet

    explicit Cpu(Bus& bus, Model m = Model::I386);
    Cpu(const Cpu&) = delete;
    virtual ~Cpu() = default;
    virtual int irq_ack() { return -1; }
    virtual uint64_t tsc() { return 0; }  // clock cycles since power-on
    // The coprocessor has an error to report the old way, through an interrupt controller (CR0.NE off).
    virtual void coprocessor_error() {}
    Bus& bus() { return bus_; }

    void reset();
    uint32_t signature() const;          // family, model and stepping
    void state(StateIo& s);              // memory and decoded code are not part of it
    uint64_t run(int64_t instructions);  // returns the number executed; stops early on HLT
    uint64_t step();                     // the same for exactly one instruction (or one fault)
    void stop() { stop_ = true; event = 1; }  // makes run() return early; for devices, during a memory or port access
    // Memory written by a device: keeps decoded code up to date. Parts that are not RAM are skipped.
    void dma_write(uint32_t phys, const void* data, size_t size);
    void set_a20(bool open);
    void flush_code();                   // forget all decoded code
    void flush_tlb(bool keep_global = false);

    uint32_t get_eflags() const { return eflags | f.get(); }
    void set_eflags(uint32_t value, uint32_t mask);
    // What POPF and IRET may change at this privilege level, with an operand of 2 or 4 bytes.
    uint32_t loadable_flags(uint32_t size) const {
        uint32_t m = F_ARITH | F_TF | F_DF | F_NT;
        if (cpl == 0) m |= F_IOPL;
        if (cpl <= iopl()) m |= F_IF;
        if (size == 4 && model != Model::I386) m |= F_AC;
        if (size == 4 && model >= Model::Pentium) m |= F_ID;
        return m;
    }
    bool v86() const { return eflags & F_VM; }
    uint8_t iopl() const { return eflags >> 12 & 3; }
    // CLI, STI, port access and, in virtual 8086 mode, some more are only allowed with enough I/O privilege.
    bool io_sensitive() const { return cr0 & CR0_PE && cpl > iopl(); }           // CLI and STI are not allowed
    bool io_mapped() const { return cr0 & CR0_PE && (cpl > iopl() || v86()); }  // ports need the permission map
    void set_cr0(const Insn* i, uint32_t value);
    void set_cr3(const Insn* i, uint32_t value);
    void set_cr4(const Insn* i, uint32_t value);
    void set_dr(int n, uint32_t value);
    void update_mode();                  // after a change of cr0, cpl or the VM flag
    void set_cpl(int level) { cpl = uint8_t(level); update_mode(); }
    void load_seg_real(int s, uint16_t sel);
    // --- protected mode (protect.cpp)
    void load_seg_protected(const Insn* i, int s, uint16_t sel);
    void load_seg(const Insn* i, int s, uint16_t sel) { if (!prot) load_seg_real(s, sel); else load_seg_protected(i, s, sel); }
    void far_jump(const Insn* i, uint16_t sel, uint32_t target, uint32_t size, bool call);  // also through gates and to tasks
    void far_return(const Insn* i, uint32_t size, uint32_t extra, bool interrupt);          // RETF and IRET
    bool find_descriptor(const Insn* i, uint16_t sel, Descriptor& d);
    // LAR LSL VERR VERW: may this selector be looked at?
    enum Look { ACCESS, LIMIT, READ, WRITE };
    bool look(const Insn* i, uint16_t sel, Look what, Descriptor& d);
    void check_io(const Insn* i, uint16_t port, uint32_t size);  // the I/O permission map of the task
    void load_ldt(const Insn* i, uint16_t sel);
    void load_task(const Insn* i, uint16_t sel);
    void system_enter(const Insn* i);    // SYSENTER and SYSEXIT
    void system_exit(const Insn* i);

    // --- memory. `i` is the running instruction; it is needed to report faults
    template <class T> EMU_INLINE T read(const Insn* i, int s, uint32_t off) {
        const Segment& sg = seg[s];
        if (EMU_LIKELY(sg.readable.has(off, sizeof(T)))) {
            uint32_t la = sg.base + off;
            const Tlb& t = tlb->read[(la >> 12) & (TlbSet::kSize - 1)];
            if (EMU_LIKELY(t.has(la, sizeof(T)))) {
                T v;
                std::memcpy(&v, reinterpret_cast<const void*>(la + t.addend), sizeof v);
                return v;
            }
        }
        return T(read_slow(i, s, off, sizeof(T)));
    }
    template <class T> EMU_INLINE void write(const Insn* i, int s, uint32_t off, T v) {
        if (uint8_t* p = write_ptr<T>(s, off); EMU_LIKELY(p != nullptr)) std::memcpy(p, &v, sizeof v);
        else write_slow(i, s, off, v, sizeof(T));
    }
    // Direct pointer for read-modify-write, or null if the slow way is needed. It may be unaligned.
    template <class T> EMU_INLINE uint8_t* write_ptr(int s, uint32_t off) {
        const Segment& sg = seg[s];
        if (EMU_LIKELY(sg.writable.has(off, sizeof(T)))) {
            uint32_t la = sg.base + off;
            const Tlb& t = tlb->write[(la >> 12) & (TlbSet::kSize - 1)];
            if (EMU_LIKELY(t.has(la, sizeof(T)))) return reinterpret_cast<uint8_t*>(la + t.addend);
            static_assert(sizeof(T) <= 8);
            return tlb->find_guarded(la, sizeof(T));
        }
        return nullptr;
    }
    // The same, and looks for the page if it is not in the TLB.
    template <class T> EMU_INLINE uint8_t* modify_ptr(int s, uint32_t off) {
        if (uint8_t* p = write_ptr<T>(s, off); EMU_LIKELY(p != nullptr)) return p;
        if (!seg[s].writable.has(off, sizeof(T))) return nullptr;
        const uint32_t la = seg[s].base + off;
        const uintptr_t addend = refill(*this, la, sizeof(T), true);
        return addend ? reinterpret_cast<uint8_t*>(la + addend) : nullptr;
    }
    // The same for 8 and 16 bytes. Not one of them is written if any of them can't be.
    template <class T> EMU_INLINE T read_wide(const Insn* i, int s, uint32_t off) {
        const Segment& sg = seg[s];
        const uint32_t la = sg.base + off;
        T v;
        if (EMU_LIKELY(sg.readable.span >= sizeof(T) - 1 && sg.readable.has(off, sizeof(T)))) {
            const Tlb& t = tlb->read[(la >> 12) & (TlbSet::kSize - 1)];
            if (EMU_LIKELY(t.has(la, sizeof(T)))) {
                std::memcpy(&v, reinterpret_cast<const void*>(la + t.addend), sizeof v);
                return v;
            }
        }
        read_parts(i, s, off, &v, sizeof v);
        return v;
    }
    template <class T> EMU_INLINE void write_wide(const Insn* i, int s, uint32_t off, const T& v) {
        const Segment& sg = seg[s];
        const uint32_t la = sg.base + off;
        if (EMU_LIKELY(sg.writable.span >= sizeof(T) - 1 && sg.writable.has(off, sizeof(T)))) {
            const Tlb& t = tlb->write[(la >> 12) & (TlbSet::kSize - 1)];
            if (EMU_LIKELY(t.has(la, sizeof(T)))) { std::memcpy(reinterpret_cast<void*>(la + t.addend), &v, sizeof v); return; }
        }
        write_parts(i, s, off, &v, sizeof v);
    }
    // Puts the page of `la` into the TLB if it is normal memory and the access is allowed, and returns host address - linear address.
    // 0: this needs the slow way. Then nothing has changed, except that the page may be marked as accessed.
    static uintptr_t refill(Cpu& c, uint32_t la, uint32_t size, uint32_t write);
    // Loads DS, ES, FS or GS in protected mode if that is simple. 0: it needs the slow way, and nothing has changed.
    static uint32_t quick_segment(Cpu& c, uint32_t s, uint32_t sel);
    void check_write(const Insn* i, int s, uint32_t off, uint32_t size);  // faults if a write there would fault
    // Descriptors, task state and so on are always read with the rights of level 0.
    uint32_t read_linear(const Insn* i, uint32_t la, uint32_t size);
    void write_linear(const Insn* i, uint32_t la, uint32_t v, uint32_t size, bool user = false);
    void flush_page(uint32_t la);        // INVLPG
    // For devices whose memory the CPU may access directly, as Bus::page() said, and which now take that back
    void forget_memory(const uint8_t* memory, size_t size, bool reads);  // writes only, or reads as well
    void forget_devices();               // a page without direct access may have it now

    [[noreturn]] void fault(const Insn* i, int vector, uint32_t error = 0);
    [[noreturn]] void page_fault(const Insn* i, uint32_t la, uint32_t error) { cr2 = la; fault(i, EX_PF, error); }
    // `i` is set for INT instructions only: a fault then belongs to that instruction. `error` is pushed if not negative.
    void interrupt(int vector, uint32_t return_eip, const Insn* i = nullptr, int64_t error = -1, bool is_fault = false);

    // --- finding code
    // Large enough for a whole operating system: Linux spent a quarter of the time decoding with 8192 entries and 8 MB.
    static constexpr uint32_t kTableSize = 1u << 18;
    static constexpr size_t kArenaSize = 64u << 20;
    // Where a block and its compiled code are: in units of 64 bytes in the arena, and of 4 in the memory of the compiler (0: none).
    // So that compiled code finds the next block without a look at the block itself, which is mostly not in the cache.
    struct Entry { uint32_t phys, tag, block, code; };
    Block* block_of(const Entry& e) const { return reinterpret_cast<Block*>(&arena_[size_t(e.block) * 64]); }
    Lazy<Entry> table{kTableSize};     // tag 0 is never valid
    // A block can be in this place or in the one next to it (slot ^ 1). The pages are spread at random, the blocks of a page stay together
    static uint32_t slot(uint32_t phys, uint32_t tag) { return (phys + ((phys >> 12 ^ tag << 20) * 0x9E3779B1u >> 14)) & (kTableSize - 1); }
    EMU_INLINE Entry* find_entry(uint32_t phys, uint32_t tag) const {
        Entry* e = &table[slot(phys, tag)];
        if (EMU_LIKELY(e->phys == phys && e->tag == tag)) return e;
        e = &table[slot(phys, tag) ^ 1];
        return e->phys == phys && e->tag == tag ? e : nullptr;
    }
    // First instruction of the block at cs:eip if it is already decoded and nothing asks for attention, else null.
    EMU_INLINE const Insn* lookup() {
        if (EMU_UNLIKELY(budget <= 0 || event)) return nullptr;
        const uint32_t la = seg[CS].base + eip;
        if (EMU_UNLIKELY((la & ~0xFFFu) != code_page)) {
            const CodePage& page = code_tlb[CodePage::slot(la)];
            if (EMU_UNLIKELY(page.key != ((la & ~0xFFFu) | CodePage::VALID | (code_tag & LEVEL3) / (LEVEL3 / CodePage::USER)))) return nullptr;
            code_page = la & ~0xFFFu;
            code_phys = page.phys;
        }
        const uint32_t phys = code_phys | (la & 0xFFF);
        const Entry* const e = find_entry(phys, code_tag);
        if (EMU_UNLIKELY(!e || uint64_t(eip) + block_of(*e)->bytes > uint64_t(cs_limit) + 1)) return nullptr;
        return enter(block_of(*e));
    }
    const Insn* find_block();          // the same, but decodes the block if necessary. Null: run() has to look first, because there is a breakpoint in the page

    // --- compiled code (core/jit). Without it, the interpreter does everything
    // It is on from the start wherever it is possible. The environment variable EMU386_JIT decides otherwise, see use_jit().
    std::unique_ptr<Jit> jit;
    static constexpr uint32_t kCompileAfter = 12;
    int64_t look_every = 20000;        // instructions. Then the compiler gets to know where the program is, see Jit::Mode
    bool use_jit(uint32_t after = kCompileAfter);  // compiles blocks that have run so often. 0: only interpret. Returns what is the case

    // For decode.cpp and tests
    int fetch(uint32_t at_eip, uint8_t& out);  // -1, or the exception that prevents it. Page faults leave details in cr2 and error below
    uint32_t fetch_address = 0, fetch_error = 0;
    // --- coprocessor (fpu.cpp). False: an interrupt has to be handled before this instruction.
    bool fpu_ready(const Insn* i);
    bool fpu_execute(const Insn* i);

    // The situation in which a block runs. Decoding depends on the first three, compiled code on all of them, so they are part of
    // the block's identity. Call update_tag() whenever one of them may have changed.
    enum Situation : uint32_t {
        BIG_CODE = 1, SINGLE = 2, PROTECTED = 4,
        BIG_STACK = 8,        // ESP is used, not SP
        LEVEL3 = 16,          // privilege level 3
        FLAT_CODE = 32,       // the code segment begins at 0 and ends at the end of a page
        FLAT_DATA = 64,       // DS, ES and SS are all flat in the sense of Segment::ALL,
        FLAT_ABOVE = 128,     // or at least in the sense of Segment::ABOVE. Never both bits
        FULL_CODE = 256,      // FLAT_CODE, and the end is the end of the 4 GB: jumps can't leave the segment
        GENERATION = 512,     // the rest is a number that changes when all code is forgotten
    };
    uint32_t situation() const {
        uint32_t s = (big ? BIG_CODE : 0) | (single ? SINGLE : 0) | (prot ? PROTECTED : 0) | (sp_mask == ~0u ? BIG_STACK : 0) | (cpl == 3 ? LEVEL3 : 0);
        if (!seg[CS].base && big && (cs_limit & 0xFFF) == 0xFFF) s |= cs_limit == ~0u ? FLAT_CODE | FULL_CODE : FLAT_CODE;
        if (!(seg[DS].base | seg[ES].base | seg[SS].base)) {
            const auto least = std::min({seg[DS].flat, seg[ES].flat, seg[SS].flat});
            s |= least == Segment::ALL ? FLAT_DATA : least == Segment::ABOVE ? FLAT_ABOVE : 0;
        }
        return s;
    }
    void update_tag() {
        const uint32_t s = situation();
        if (s & FLAT_CODE && cs_limit != flat_limit_[s & LEVEL3 ? 1 : 0]) {  // hardly ever: each level has one such segment
            flat_limit_[s & LEVEL3 ? 1 : 0] = cs_limit;
            new_epoch();
        }
        code_tag = generation * GENERATION | s;
        code_stamp = epoch_ * GENERATION | s;
    }
    bool log_writes = false;           // tests: send every write through the slow path and record it
    std::vector<uint32_t> write_log;
    bool always_step = false;          // tests: with any breakpoint, run one instruction at a time everywhere, not only near it

private:
    friend class Compiler;  // jit.cpp
    // For levels 0 to 2, and for level 3. The third one is always empty: it is in use while programs have asked for
    // alignment checks, so that every access takes the slow path, which does them.
    enum { SYSTEM, USER, EMPTY };
    TlbSet tlbs_[3];
    const uint8_t* code_host_ = nullptr;     // memory of the current code page, if it is not a device
    uint32_t devices_[16] = {};              // pages where refill() found no memory
    uint32_t large_[32] = {};                // 4 MB areas whose pages came from one large page since the last flush
    Bus& bus_;
    std::jmp_buf jump_;
    const Insn* fault_insn_ = nullptr;
    int fault_vector_ = 0;
    uint32_t fault_error_ = 0;
    bool delivering_ = false;                // inside interrupt(), but not for an INT instruction
    int delivering_exception_ = -1;          // which exception, -1 if it is a device interrupt
    bool stop_ = false;
    bool single = false, stepping_ = false;  // blocks of one instruction: now / for the whole step() call
    bool interrupted_ = false;               // an interrupt was delivered since this was last cleared
    bool watching_ = false;                  // a breakpoint of the debug registers may be near: one instruction at a time, no TLB
    bool data_breaks_ = false;               // there are breakpoints on data: watching_ all the time
    bool code_breaks_ = false;               // there are only breakpoints on code: watching_ in their pages, which are never in code_tlb otherwise
    uint32_t watch_hits_ = 0;
    uint32_t generation = 0;
    uint32_t epoch_ = 1;                     // for code_stamp, 23 bits
    uint32_t flat_limit_[2] = {};            // cs_limit of the last flat code segment, for level 3 and the others
    void new_epoch() { if (++epoch_ == (1ull << 32) / GENERATION) { epoch_ = 1; if (jit) jit->forget_jumps(); } }

    int64_t look_in_ = 0;
    void look_around();

    std::vector<CodePages> pages_;
    std::vector<uint32_t> code_pages_;                 // pages that have had a map since the last flush
    std::vector<std::unique_ptr<CodeMap>> maps_;       // all maps
    std::vector<CodeMap*> free_maps_;                  // unused ones, all zero
    static uint64_t map_bits(uint32_t from, uint32_t to) { return ~0ull << (from & 63) & ~0ull >> (63 - (to & 63)); }  // in one word
    void reset_msrs();
    void release_map(CodePages& pg);
    Lazy<uint8_t> arena_{kArenaSize};
    size_t arena_used_ = 0;

    EMU_NOINLINE uint32_t read_slow(const Insn* i, int s, uint32_t off, uint32_t size);
    EMU_NOINLINE void write_slow(const Insn* i, int s, uint32_t off, uint32_t v, uint32_t size);
    EMU_NOINLINE void read_parts(const Insn* i, int s, uint32_t off, void* to, uint32_t size);
    EMU_NOINLINE void write_parts(const Insn* i, int s, uint32_t off, const void* from, uint32_t size);
    static bool allowed(const Segment& sg, uint32_t off, uint32_t size, bool write);
    // Physical address, or a page fault. walk() reports it in `error` instead.
    uint32_t translate(const Insn* i, uint32_t la, bool write, bool user);
    bool walk(uint32_t la, bool write, bool user, uint32_t& phys, uint32_t& error);
    bool walk_wide(uint32_t la, bool write, bool user, uint32_t& phys, uint32_t& error);  // with CR4.PAE
    bool walked_global_ = false;             // the last page that walk() found is a global one
    bool read_directories(uint32_t at, uint64_t (&to)[4]);
    // Physical addresses; the second one if it goes on in another page after `head` bytes
    struct Place { uint32_t first, second, head; bool global; };
    Place locate(const Insn* i, uint32_t la, uint32_t size, bool write, bool user);
    Place operand(const Insn* i, int s, uint32_t off, uint32_t size, bool write);  // with all checks
    uint32_t read_place(const Place& p, uint32_t size);
    void write_place(const Insn* i, const Place& p, uint32_t v, uint32_t size);
    void fill(TlbSet& set, uint32_t la, uint32_t phys, bool write, bool global);
    void watch(uint32_t la, uint32_t size, bool write);
    uint32_t code_breakpoints(uint32_t la) const;
    bool code_break_in_page(uint32_t la) const;
    void forget_break_pages();
    // protect.cpp
    struct Stack;
    enum class Switch { JUMP, CALL, INTERRUPT, RETURN };
    void interrupt_protected(int vector, uint32_t return_eip, const Insn* i, int64_t error, bool is_fault);
    void touch(const Insn* i, const Descriptor& d);  // sets the accessed bit in the table
    Descriptor code_descriptor(const Insn* i, uint16_t sel, uint32_t external);
    Descriptor stack_descriptor(const Insn* i, uint16_t sel, int level, int vector, uint32_t external);
    void inner_stack(const Insn* i, int level, uint32_t external, Descriptor& d, uint16_t& sel, uint32_t& sp);
    void set_cs(const Descriptor& d, uint16_t sel, int level, uint32_t target);
    void set_ss(const Descriptor& d, uint16_t sel);
    void enter_v86_segments(const uint16_t (&sel)[SEG_COUNT]);
    void drop_segments();  // after a return to an outer level
    void switch_task(const Insn* i, uint16_t sel, const Descriptor& d, Switch why, uint32_t return_eip, uint32_t external);
    void switch_by_selector(const Insn* i, uint16_t sel, Switch why, uint32_t return_eip, uint32_t external);
    void phys_write(const Insn* i, uint32_t phys, uint32_t v, uint32_t size);
    uint32_t phys_read(uint32_t phys, uint32_t size);
    void invalidate(const Insn* i, uint32_t phys, uint32_t size);
    EMU_INLINE const Insn* enter(Block* b) { block = b; budget -= b->count; return b->insns; }
    Block* decode_block(uint32_t phys);
    // Instructions that go on in the next page are not in the table, because they depend on two pages. But if the bytes are the same as
    // last time, they don't have to be decoded again. Some are in the middle of a loop.
    struct Crossing {
        uint32_t phys = 0, tag = 0;
        uint8_t bytes[16] = {};
        alignas(Block) uint8_t block[sizeof(Block) + sizeof(Insn)];
    };
    Crossing crossing_[32];
    void forget(Block& b);
    static void count_runs(Cpu& c, const Insn* i);
    void set_single(bool on) { single = on; update_tag(); }
    void on_fault();
    void exec_one();
    void start(const Insn* i, Handler fn) { if (jit) jit->enter(*this, i, fn); else fn(*this, i); }
};

// Decodes one instruction at cs:`at`. Returns false if it could not be fetched or is not allowed (`vector` is set).
// `ends` tells that no further instruction may follow in this block.
bool decode(Cpu& c, uint32_t at, Insn& out, bool& ends, int& vector);
Handler handler_fault();   // raises exception Insn::imm
Handler handler_resync();  // leaves the block and continues at this instruction
void dispatch(Cpu& c, const Insn* i);

}  // namespace emu
