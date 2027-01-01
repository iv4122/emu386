// Compiles decoded blocks into ARM64 machine code. On other processors create() returns nothing, and the interpreter does everything.
//
// How it fits in: compiled code is entered through Insn::fn, exactly like a handler of the interpreter, and it can hand over to any
// handler in the same way. So whatever is rare or complicated is left to the interpreter: an instruction it does not know, a page
// fault, a device, an access over the edge of a page. The handler does the whole instruction and then goes to the next one, where
// it finds compiled code again. The blocks are the same as in the interpreter, and so is the count of instructions. That is why
// both give the same result to the last bit, which the tests use.
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace emu {

struct Cpu;
struct Block;
struct Insn;

// A jump from one compiled block to another.
struct Link {
    uint32_t site = 0, stub = 0;  // places in the code memory, in words: the jump, and where it goes as long as it is not linked
    uint32_t phys = 0, tag = 0;   // the target. It is in the same page as the jump
    Block* target = nullptr;
    Link* next = nullptr;         // the next one that leads to the same target
};

class Jit {
public:
    static std::unique_ptr<Jit> create(Cpu& c, size_t bytes = 64u << 20);
    ~Jit();
    Jit(const Jit&) = delete;
    Jit& operator=(const Jit&) = delete;

    // Runs `fn` with everything that compiled code needs around it.
    void enter(Cpu& c, const Insn* i, void (*fn)(Cpu&, const Insn*)) const { enter_(c, i, fn); }
    bool compile(Block& b);      // false: no room. Then flush() is due, at a moment when no block is running
    void link(Link& l, Block& target);
    void drop(Block& b);                 // nobody may jump to it any more
    void flush();
    void forget_jumps();
    bool full() const { return full_; }
    uint32_t place(const Block& b) const;  // of its code, in words. 0: none
    const void* not_compiled() const { return not_compiled_; }  // for Block::code
    static constexpr uint32_t kJumps = 4096;  // places in the jump table

    uint32_t after = 12;                 // compile a block when it has run this often
    // Code for a block can be written out, which is faster if it runs all the time. Or it can use common pieces for its memory accesses,
    // which makes it much smaller. That matters more when a system starts: most code then comes from outside of the processor's caches.
    // AUTO: the second way, until a block is seen twice within a short time by someone who looks now and then.
    enum Mode { AUTO, SMALL, WIDE } mode = AUTO;
    bool seen(Block& b);                 // this block was about to run at a random moment. True: forget it, and it will be written out
    uint64_t blocks = 0, instructions = 0, left_to_handlers = 0, wide_blocks = 0, flushes = 0, linked = 0;  // statistics
    size_t used() const { return bytes_; }

private:
    friend class Compiler;
    Jit();
    void prepare(Cpu& c);
    bool wide(const Block& b) const;
    void patch(uint32_t at, uint32_t word);
    void write(uint32_t at, const std::vector<uint32_t>& code);
    const void* address(uint32_t at) const { return run_ + at; }

    int fd_ = -1;
    uint32_t* write_ = nullptr;          // two views of the same memory: one to write,
    const uint32_t* run_ = nullptr;      // one to run
    size_t words_ = 0, bytes_ = 0;
    // The memory is used in pieces: code that runs often in one half, the rest in the other. So the first is close together, which
    // the processor's instruction cache needs, and both are near enough for all kinds of jumps
    static constexpr uint32_t kPiece = 1u << 18, kMargin = 1u << 12;  // in words. No block needs more than the margin
    uint32_t piece_ = 0, often_ = 0, rare_ = 0, begin_ = 0;
    bool make_room();
    bool full_ = false;
    void (*enter_)(Cpu&, const Insn*, void (*)(Cpu&, const Insn*)) = nullptr;
    const void* not_compiled_ = nullptr;
    // Common pieces of code, and where they are
    struct Common {
        uint32_t out, leave, link, reload, call, refill, search, guarded[4], nzcv_sub, nzcv_add, enter, settle, parity, pushf, popf, stale, ready[2], light[2];
        uint32_t mem[13][2][4];  // [0: flat, 1 + s: segment s, which must be Segment::ABOVE, 7 + s: any kind][write][size]
        uint32_t push[2][9], pop[2][8], ret[2][2], lookup[2];
    } at_{};
    static constexpr uint32_t kHot = 1024, kOften = 200;
    uint64_t hot_[kHot] = {};            // blocks that were seen often
    uint32_t samples_ = 0;
    // Where compiled code for an address is, for jumps whose target is not known in advance. Key: linear address, and Cpu::code_stamp above it
    struct Jump { uint64_t key; const void* code; };
    std::unique_ptr<Jump[]> jumps_;
    struct Work;                         // what Compiler needs, kept so that it does not ask for memory all the time
    std::unique_ptr<Work> work_;
    std::deque<Link> links_;
    bool flushed_ = false;               // links_ is to be cleared. Not at once: code that is still running has one in its hand
};

// Flags that compiled code has not worked out, in Compiler's registers: what made them, and from which numbers.
// resolve_flags() in exec.cpp turns them into Cpu::f. The size is added: 0, 1 or 2 for 8, 16 or 32 bits.
namespace pending {
enum : uint32_t {
    NONE = 0, ADD = 1, SUB = 4, LOGIC = 7, SHL = 10, SHR = 13, SAR = 16, IMUL = 19, MUL_WIDE = 22, IMUL_WIDE = 23,
    ADC = 24, SBB = 26,            // plus 1 if the carry was set, plus 4 for 8 bits, plus 8 for 16 bits
    INC = 1 << 8, DEC = 4 << 8,    // on top of the others, because they keep the carry. Size in the same place: n << 8
    BASE = 0xFF,
};
}
void resolve_flags(Cpu& c, uint32_t a, uint32_t b, uint32_t r, uint32_t kind);

}  // namespace emu
