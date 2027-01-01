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
enum : uint32_t { CR4_TSD = 4, CR4_DE = 8, CR4_PSE = 16, CR4_MCE = 64 };
enum Vector : uint8_t {
    EX_DE = 0, EX_DB = 1, EX_BP = 3, EX_OF = 4, EX_BR = 5, EX_UD = 6, EX_NM = 7, EX_DF = 8, EX_TS = 10, EX_NP = 11, EX_SS = 12, EX_GP = 13, EX_PF = 14, EX_MF = 16, EX_AC = 17,
};

// I386: 386DX without coprocessor. I486: 486SX, also without. Pentium: 200 MHz without MMX, coprocessor included.
enum class Model : uint8_t { I386, I486, Pentium };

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
    void update();  // sets these two, after a change of limit or access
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
    T* p_;
};

struct Cpu;
struct Insn;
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
    uint32_t phys;
    uint16_t count, bytes;
    Block* next_in_page;   // list of the blocks of a page, so that a write can find them
    Block** link_to_this;  // where the list points to this block
    void unlink() { *link_to_this = next_in_page; if (next_in_page) next_in_page->link_to_this = link_to_this; }
    Insn insns[1];
};

struct Tlb {
    uint32_t tag;      // linear page
    uintptr_t addend;  // host address = linear address + addend
    static constexpr uint32_t kEmpty = 0x800;  // no page has this number
    // The entry is chosen by the first byte, and the page of the last byte is compared: an access that goes on in the next
    // page never fits. All others do, also unaligned ones, which Windows programs use all the time.
    bool has(uint32_t la, uint32_t size) const { return tag == ((la + size - 1) & 0xFFFFF000u); }
};

struct TlbSet { static constexpr uint32_t kSize = 256; Tlb read[kSize], write[kSize]; };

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
    void flush_tlb();

    uint32_t get_eflags() const { return eflags | f.get(); }
    void set_eflags(uint32_t value, uint32_t mask);
    // What POPF and IRET may change at this privilege level, with an operand of 2 or 4 bytes.
    uint32_t loadable_flags(uint32_t size) const {
        uint32_t m = F_ARITH | F_TF | F_DF | F_NT;
        if (cpl == 0) m |= F_IOPL;
        if (cpl <= iopl()) m |= F_IF;
        if (size == 4 && model != Model::I386) m |= F_AC;
        if (size == 4 && model == Model::Pentium) m |= F_ID;
        return m;
    }
    bool v86() const { return eflags & F_VM; }
    uint8_t iopl() const { return eflags >> 12 & 3; }
    // CLI, STI, port access and, in virtual 8086 mode, some more are only allowed with enough I/O privilege.
    bool io_sensitive() const { return cr0 & CR0_PE && cpl > iopl(); }           // CLI and STI are not allowed
    bool io_mapped() const { return cr0 & CR0_PE && (cpl > iopl() || v86()); }  // ports need the permission map
    void set_cr0(const Insn* i, uint32_t value);
    void set_cr4(const Insn* i, uint32_t value);
    void set_dr7(uint32_t value);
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
        }
        return nullptr;
    }
    void check_write(const Insn* i, int s, uint32_t off, uint32_t size);  // faults if a write there would fault
    // Descriptors, task state and so on are always read with the rights of level 0.
    uint32_t read_linear(const Insn* i, uint32_t la, uint32_t size);
    void write_linear(const Insn* i, uint32_t la, uint32_t v, uint32_t size, bool user = false);
    void flush_page(uint32_t la);        // INVLPG

    [[noreturn]] void fault(const Insn* i, int vector, uint32_t error = 0);
    [[noreturn]] void page_fault(const Insn* i, uint32_t la, uint32_t error) { cr2 = la; fault(i, EX_PF, error); }
    // `i` is set for INT instructions only: a fault then belongs to that instruction. `error` is pushed if not negative.
    void interrupt(int vector, uint32_t return_eip, const Insn* i = nullptr, int64_t error = -1, bool is_fault = false);

    // --- finding code
    // Large enough for a whole operating system: Linux spent a quarter of the time decoding with 8192 entries and 8 MB.
    static constexpr uint32_t kTableSize = 1u << 17;
    static constexpr size_t kArenaSize = 32u << 20;
    struct Entry { uint32_t phys, tag; Block* block; };
    Lazy<Entry> table{kTableSize};     // tag 0 is never valid
    static uint32_t slot(uint32_t phys) { return (phys ^ phys >> 13) & (kTableSize - 1); }
    // First instruction of the block at cs:eip if it is already decoded and nothing asks for attention, else null.
    EMU_INLINE const Insn* lookup() {
        if (EMU_UNLIKELY(budget <= 0 || event)) return nullptr;
        uint32_t la = seg[CS].base + eip;
        if (EMU_UNLIKELY((la & ~0xFFFu) != code_page)) return nullptr;
        uint32_t phys = code_phys | (la & 0xFFF);
        const Entry& e = table[slot(phys)];
        if (EMU_UNLIKELY(e.phys != phys || e.tag != code_tag)) return nullptr;
        if (EMU_UNLIKELY(uint64_t(eip) + e.block->bytes > uint64_t(cs_limit) + 1)) return nullptr;
        return enter(e.block);
    }
    const Insn* find_block();          // the same, but decodes the block if necessary

    // For decode.cpp and tests
    int fetch(uint32_t at_eip, uint8_t& out);  // -1, or the exception that prevents it. Page faults leave details in cr2 and error below
    uint32_t fetch_address = 0, fetch_error = 0;
    // --- coprocessor (fpu.cpp). False: an interrupt has to be handled before this instruction.
    bool fpu_ready(const Insn* i);
    bool fpu_execute(const Insn* i);

    // Decoded code depends on these, so they are part of its identity.
    void update_tag() { code_tag = generation << 3 | uint32_t(prot) << 2 | uint32_t(single) << 1 | uint32_t(big); }
    bool log_writes = false;           // tests: send every write through the slow path and record it
    std::vector<uint32_t> write_log;

private:
    // For levels 0 to 2, and for level 3. The third one is always empty: it is in use while programs have asked for
    // alignment checks, so that every access takes the slow path, which does them.
    enum { SYSTEM, USER, EMPTY };
    TlbSet tlbs_[3];
    const uint8_t* code_host_ = nullptr;     // memory of the current code page, if it is not a device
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
    bool watching_ = false;                  // debug registers are in use: one instruction at a time, no TLB
    uint32_t watch_hits_ = 0;
    uint32_t generation = 0;

    // A page with decoded code has a map with one bit per byte: may this byte belong to a block?
    struct CodeMap { uint64_t bits[64]; };
    struct Page { Block* blocks = nullptr; CodeMap* map = nullptr; bool listed = false; };
    std::vector<Page> pages_;
    std::vector<uint32_t> code_pages_;                 // pages that have had a map since the last flush
    std::vector<std::unique_ptr<CodeMap>> maps_;       // all maps
    std::vector<CodeMap*> free_maps_;                  // unused ones, all zero
    static uint64_t map_bits(uint32_t from, uint32_t to) { return ~0ull << (from & 63) & ~0ull >> (63 - (to & 63)); }  // in one word
    void release_map(Page& pg);
    Lazy<uint8_t> arena_{kArenaSize};
    size_t arena_used_ = 0;

    EMU_NOINLINE uint32_t read_slow(const Insn* i, int s, uint32_t off, uint32_t size);
    EMU_NOINLINE void write_slow(const Insn* i, int s, uint32_t off, uint32_t v, uint32_t size);
    static bool allowed(const Segment& sg, uint32_t off, uint32_t size, bool write);
    // Physical address, or a page fault. walk() reports it in `error` instead.
    uint32_t translate(const Insn* i, uint32_t la, bool write, bool user);
    bool walk(uint32_t la, bool write, bool user, uint32_t& phys, uint32_t& error);
    struct Place { uint32_t first, second, head; };  // physical addresses; the second one if it goes on in another page after `head` bytes
    Place locate(const Insn* i, uint32_t la, uint32_t size, bool write, bool user);
    Place operand(const Insn* i, int s, uint32_t off, uint32_t size, bool write);  // with all checks
    uint32_t read_place(const Place& p, uint32_t size);
    void write_place(const Insn* i, const Place& p, uint32_t v, uint32_t size);
    void fill(Tlb (&set)[TlbSet::kSize], uint32_t la, uint32_t phys, bool write);
    void watch(uint32_t la, uint32_t size, bool write);
    uint32_t code_breakpoints(uint32_t la) const;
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
    void set_single(bool on) { single = on; update_tag(); }
    void on_fault();
    void exec_one();
};

// Decodes one instruction at cs:`at`. Returns false if it could not be fetched or is not allowed (`vector` is set).
// `ends` tells that no further instruction may follow in this block.
bool decode(Cpu& c, uint32_t at, Insn& out, bool& ends, int& vector);
Handler handler_fault();   // raises exception Insn::imm
Handler handler_resync();  // leaves the block and continues at this instruction
void dispatch(Cpu& c, const Insn* i);

}  // namespace emu
