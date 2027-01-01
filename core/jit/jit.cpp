// See jit.h for the idea. Registers of compiled code:
//   w20..w27  EAX ECX EDX EBX ESP EBP ESI EDI        x19  the Cpu
//   w13       EIP of the block that is running       x28  address translations for reading
//   x15       budget - 1; negative: leave before     x17  the same for writing
//             the next block                         w9 w10 w11 w12  pending flags: two operands, result of INC/DEC, kind
//   x0..x8    free for every instruction             x16, x30  for jumps
// Flags live in up to three places. In the processor's own flags (NZCV), if a later instruction of the same block reads them. In
// w9..w12, as the numbers they can be worked out from. And in Cpu::f, after an instruction that the interpreter has done.
#include "jit.h"

#include "../cpu/ops.h"
#include "a64.h"

#if defined(__aarch64__)
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include <array>
#include <unordered_map>

#pragma clang diagnostic ignored "-Winvalid-offsetof"

namespace emu {

#if !defined(__aarch64__)

struct Jit::Work {};
std::unique_ptr<Jit> Jit::create(Cpu&, size_t) { return nullptr; }
Jit::Jit() = default;
Jit::~Jit() = default;
void Jit::forget_jumps() {}
bool Jit::compile(Block&) { return false; }
void Jit::link(Link&, Block&) {}
void Jit::drop(Block&) {}
void Jit::flush() {}

#else

namespace {

using namespace a64;
using std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t;

// --- what the handlers mean

enum class Kind : uint8_t {
    OTHER, ALU, TEST, MOV, UNARY, MULDIV, IMUL2, IMUL3, SHIFT_IMM, SHIFT_CL, MOVX, LEA, XCHG, PUSH_REG, PUSH_MEM, PUSH_IMM, PUSH_SEG, POP_REG,
    LEAVE, MOV_FROM_SEG, PUSHF, POPF, IN, OUT, JCC, SETCC, JMP, CALL, JMP_IND, CALL_IND, RET, LOOP, CBW, CWD, NOP, CLD, STD, CLI, BSWAP,
    STI, ROTATE, CARRY, SHLD, LODS, STOS, MOVS, XLAT, PUSHA, POPA, RDTSC,
    SEG_LOAD,   // changes the situation
    SS_LOAD,    // MOV SS, POP SS
    FAR_LOAD,   // LDS, LES, LFS, LGS, and LSS, which stays with the interpreter
};
struct Op { Kind kind = Kind::OTHER; uint8_t op = 0, form = 0, size = 0; };
enum AluOp { ADD, OR, ADC, SBB, AND, SUB, XOR, CMP };
enum UnaryOp { INC, DEC, NOT, NEG };
enum ShiftOp { ROL, ROR_, RCL, RCR, SHL, SHR, SAL, SAR };
enum LoopOp { LOOPNE, LOOPE, LOOP_, JCXZ };

const std::unordered_map<Handler, Op>& meanings() {
    static const auto table = [] {
        std::unordered_map<Handler, Op> m;
        auto add = [&](Handler h, Kind k, int op, int form, int size) { if (h) m[h] = Op{k, uint8_t(op), uint8_t(form), uint8_t(size)}; };
        for (int size = 0; size < 3; size++) {
            for (int form = 0; form < ops::FORMS; form++) {
                for (int op = 0; op < 8; op++) add(ops::alu[op][form][size], Kind::ALU, op, form, size);
                add(ops::test[form][size], Kind::TEST, 0, form, size);
                add(ops::mov[form][size], Kind::MOV, 0, form, size);
            }
            for (int place = 0; place < 2; place++) {
                for (int op = 0; op < 4; op++) add(ops::unary[op][place][size], Kind::UNARY, op, place, size);
                for (int op = 0; op < 4; op++) add(ops::muldiv[op][place][size], Kind::MULDIV, op, place, size);
                for (int op : {SHL, SHR, SAL, SAR}) {
                    add(ops::shift_imm[op][place][size], Kind::SHIFT_IMM, op, place, size);
                    add(ops::shift_cl[op][place][size], Kind::SHIFT_CL, op, place, size);
                }
                for (int op : {ROL, ROR_, RCL, RCR}) add(ops::shift_imm[op][place][size], Kind::ROTATE, op, place, size);
                add(ops::xchg[place][size], Kind::XCHG, 0, place, size);
            }
            add(ops::lods[0][size], Kind::LODS, 0, 0, size);
            add(ops::stos[0][size], Kind::STOS, 0, 0, size);
            add(ops::movs[0][size], Kind::MOVS, 0, 0, size);
            for (int dx = 0; dx < 2; dx++) {
                add((dx ? ops::in_dx : ops::in_imm)[size], Kind::IN, dx, 0, size);
                add((dx ? ops::out_dx : ops::out_imm)[size], Kind::OUT, dx, 0, size);
            }
        }
        for (int n = 0; n < 2; n++) {
            const int size = n + 1;
            for (int place = 0; place < 2; place++) {
                add(ops::imul2[place][n], Kind::IMUL2, 0, place, size);
                add(ops::imul3[place][n], Kind::IMUL3, 0, place, size);
                for (int sign = 0; sign < 2; sign++)
                    for (int from = 0; from < 2; from++) add(ops::movx[sign][from][place][n], Kind::MOVX, sign << 1 | from, place, size);
                add(ops::jmp_ind[place][n], Kind::JMP_IND, 0, place, size);
                add(ops::call_ind[place][n], Kind::CALL_IND, 0, place, size);
            }
            for (int place = 0; place < 2; place++) add(ops::mov_rm_seg[place][n], Kind::MOV_FROM_SEG, 0, place, size);
            for (int right = 0; right < 2; right++) add(ops::shld_imm[right][ops::INREG][n], Kind::SHLD, right, 0, size);
            add(ops::lea[n], Kind::LEA, 0, 0, size);
            add(ops::push_reg[n], Kind::PUSH_REG, 0, 0, size);
            add(ops::push_mem[n], Kind::PUSH_MEM, 0, 0, size);
            add(ops::push_imm[n], Kind::PUSH_IMM, 0, 0, size);
            add(ops::push_seg[n], Kind::PUSH_SEG, 0, 0, size);
            add(ops::pop_reg[n], Kind::POP_REG, 0, 0, size);
            add(ops::leave[n], Kind::LEAVE, 0, 0, size);
            add(ops::call_rel[n], Kind::CALL, 0, 0, size);
            add(ops::ret_near[n], Kind::RET, 0, 0, size);
            add(ops::cbw[n], Kind::CBW, 0, 0, size);
            add(ops::cwd[n], Kind::CWD, 0, 0, size);
            add(ops::pushf[n], Kind::PUSHF, 0, 0, size);
            add(ops::popf[n], Kind::POPF, 0, 0, size);
            add(ops::pop_seg[n], Kind::SEG_LOAD, 1, 0, size);
            add(ops::mov_seg[n], Kind::SEG_LOAD, 0, n, 1);  // n: register or memory
            add(ops::pop_ss[n], Kind::SS_LOAD, 1, 0, size);
            add(ops::mov_ss[n], Kind::SS_LOAD, 0, n, 1);
            add(ops::load_far[n], Kind::FAR_LOAD, 0, 0, size);
        }
        for (int cc = 0; cc < 16; cc++) {
            add(ops::jcc[cc], Kind::JCC, cc, 0, 2);
            for (int place = 0; place < 2; place++) add(ops::setcc[cc][place], Kind::SETCC, cc, place, 0);
        }
        for (int op = 0; op < 4; op++) add(ops::loop[op], Kind::LOOP, op, 0, 2);
        add(ops::jmp_rel, Kind::JMP, 0, 0, 2);
        add(ops::nop, Kind::NOP, 0, 0, 0);
        add(ops::sti, Kind::STI, 0, 0, 0);
        add(ops::clc, Kind::CARRY, 0, 0, 0);
        add(ops::stc, Kind::CARRY, 1, 0, 0);
        add(ops::cmc, Kind::CARRY, 2, 0, 0);
        add(ops::xlat, Kind::XLAT, 0, 0, 0);
        add(ops::pusha[1], Kind::PUSHA, 0, 0, 2);
        add(ops::popa[1], Kind::POPA, 0, 0, 2);
        add(ops::rdtsc, Kind::RDTSC, 0, 0, 0);
        add(ops::cld, Kind::CLD, 0, 0, 0);
        add(ops::std, Kind::STD, 0, 0, 0);
        add(ops::cli, Kind::CLI, 0, 0, 0);
        add(ops::bswap, Kind::BSWAP, 0, 0, 2);
        return m;
    }();
    return table;
}

constexpr Gpr CPU = X19, READS = X28, WRITES = X17, EIP = X13, BUDGET = X15, FA = X9, FB = X10, FR = X11, KIND = X12;
constexpr Gpr guest(int n) { return Gpr(X20 + n); }
constexpr int kFrame = 256, kReturnSlot = 96, kCallSlot = 104, kFlagSlot = 112, kRefillSlot = 128;  // stack frame of enter()
constexpr uint64_t kEvent = 1ull << 63;        // in BUDGET: something has to be done before the next block

#define AT(member) uint32_t(offsetof(Cpu, member))
constexpr uint32_t seg_at(int s) { return uint32_t(offsetof(Cpu, seg) + size_t(s) * sizeof(Segment)); }

// Flags that an instruction needs from NZCV. N and Z are always valid together.
enum : uint8_t { F_C = 1, F_NZ = 2, F_V = 4, F_ALL = 7 };
// C++ functions for compiled code
uint32_t port_in(Cpu& c, uint32_t port, uint32_t size) { return c.bus().io_read(uint16_t(port), int(size)); }
void port_out(Cpu& c, uint32_t port, uint32_t value, uint32_t size) { c.bus().io_write(uint16_t(port), value, int(size)); }
void set_flags(Cpu& c, uint32_t value, uint32_t size) { c.set_eflags(value, c.loadable_flags(size)); }
uint64_t read_tsc(Cpu& c) { return c.tsc() + c.tsc_offset; }

// What NZCV means: C is the carry, or the opposite of it after a subtraction. After a logical operation C and V are both 0 on x86.
enum class Conv : uint8_t { SUB, ADD, LOGIC };

struct Exit { Label stub; uint32_t site; Link* link; };
struct Guard { Label at, back; Gpr la; int size, k; bool write; };  // an access to a page that is not in the normal table

}  // namespace

struct Jit::Work {
    Assembler a;
    std::vector<std::pair<Label, uint64_t>> numbers;
    std::vector<Exit> exits;
    std::vector<Guard> guards;
    void clear(int32_t often, int32_t rare) { a.clear(often, rare); numbers.clear(); exits.clear(); guards.clear(); }
};

class Compiler {
public:
    Compiler(Jit& j, Block& b) : j_(j), b_(b), n_(b.count), a(j.work_->a), numbers_(j.work_->numbers), exits_(j.work_->exits), guards_(j.work_->guards), flat_data_(b.tag & (Cpu::FLAT_DATA | Cpu::FLAT_ABOVE)),
        flat_code_(b.tag & Cpu::FLAT_CODE), big_stack_(b.tag & Cpu::BIG_STACK) { j.work_->clear(int32_t(j.often_), int32_t(j.rare_)); }
    void run();

    // The common pieces
    struct Common { uint32_t out, leave, link, reload, call, refill, search, guarded[3], nzcv_sub, nzcv_add, enter, settle, parity, pushf, popf; };
    static Common common(Assembler& a, const Jit& j, const Cpu& c);

private:
    static constexpr int kMax = 32;
    struct Info {
        Op op;
        bool native = false;
        bool exits = false;       // may go to the interpreter, for a fault or as its normal way
        uint8_t reads = 0;        // flags it needs from NZCV
        uint8_t kills = 0;        // flags it sets in NZCV
        uint8_t live = 0;         // flags that are needed from NZCV after it
        uint8_t live_before = 0;
        bool settles = false;     // works with the flags in Cpu::f
        bool keep = false;        // its flags may be asked for later in another way, so they must be kept in FA, FB, FR, KIND
        Conv conv = Conv::SUB;    // meaning of NZCV before it
        bool needs_entry = false; // the interpreter may come back here
        Label start, entry, slow, near;  // near: for jumps that don't reach `slow`
    };
    Jit& j_;
    Block& b_;
    const int n_;
    Assembler& a;
    std::vector<std::pair<Label, uint64_t>>& numbers_;
    std::vector<Exit>& exits_;
    std::vector<Guard>& guards_;
    uint32_t flat_data_;
    const bool flat_code_, big_stack_;
    bool fixed_ = true;           // the situation at the end of the block is the one at its beginning
    std::array<Info, kMax> info_;
    Label leave_, search_;

    const Insn& insn(int k) const { return b_.insns[k]; }
    Handler handler(int k) const { return k ? b_.insns[k].fn : b_.first; }
    void read_block();
    void plan_flags();
    bool reject(int k) const;

    void far(uint32_t target) { a.word(Assembler::encode_b(int64_t(target) - a.here())); }
    void far_call(uint32_t target) { a.word(Assembler::encode_b(int64_t(target) - a.here()) | 0x80000000); }
    void load_number(Gpr d, uint64_t v) {
        for (auto& [label, known] : numbers_) if (known == v) return a.ldrx_literal(d, label);
        numbers_.emplace_back(Label{}, v);
        a.ldrx_literal(d, numbers_.back().first);
    }
    void add_number(Gpr d, Gpr n, uint32_t v, Gpr temp);

    // operands
    Gpr get(int off, int size, Gpr temp);
    void put(int off, int size, Gpr v);
    Gpr address(const Insn& i);
    struct Mem { Gpr base, index; };
    Mem mem(int k, int seg, Gpr off, int size, bool write);
    Mem operand(int k, int size, bool write) { return mem(k, insn(k).seg, address(insn(k)), size, write); }
    Gpr stack_top(int down);
    void set_stack(Gpr sp);
    void drop(uint32_t bytes);
    void push(int k, Gpr v, int size);

    // instructions
    void emit(int k);
    void alu(int k, int op, int form, int size);
    void compute(int op, int size, Gpr x, Gpr y, bool has_number, uint32_t number, Gpr d, const Info& in);
    void unary(int k);
    void shift(int k);
    void shift_by_cl(int k);
    void muldiv(int k);
    void rotate(int k);
    void shift_double(int k);
    void string(int k);
    void load_segment(int k, int s, Gpr sel);
    void hold_interrupts(int k);
    void kind(uint32_t v) { a.mov_i(KIND, v); }
    void settle() { far_call(j_.settle_); }                // brings the flags to Cpu::f. Changes x0 to x8 and NZCV
    void nzcv_again(const Info& in) { if (in.live) far_call(j_.nzcv_sub_); }  // after something that made flags in Cpu::f
    Gpr place(int reg, uint32_t amask) { if (amask == 0xFFFF) { a.and_i(X0, guest(reg), 0xFFFF); return X0; } return guest(reg); }
    void advance(int reg, uint32_t amask, uint32_t by) {
        if (amask != 0xFFFF) return add_number(guest(reg), guest(reg), by, X1);
        add_number(X0, guest(reg), by, X1);
        a.bfi(guest(reg), X0, 0, 16);
    }
    void port(int k);
    void call(uint64_t fn) { load_number(X16, fn); far_call(j_.call_); }  // a C++ function: x1... = arguments after the Cpu, result in x0
    void branch(int cc, Conv conv, Label& to);
    void setcc(int cc, Conv conv);  // 0 or 1 in x4
    bool condition(int cc, Conv conv, Cond& c) const;
    void entry(int k);

    // ways out of the block
    void go(int32_t distance);
    void jump(int k, const Insn& i);
    void check_target(int k, Gpr target);
    void go_to(const Insn& i);
    int32_t distance(const Insn& i) const { return i.disp == 0xFFFF ? int16_t(i.imm) : int32_t(i.imm); }
    bool in_page(int64_t distance) const { const int64_t place = int64_t(b_.phys & 0xFFF) + distance; return place >= 0 && place < 0x1000; }
    void lookup();
};

// --- planning

void Compiler::read_block() {
    bool usable = true;
    for (int k = 0; k < n_; k++) {
        Info& in = info_[size_t(k)];
        const Insn& i = insn(k);
        const auto found = meanings().find(handler(k));
        if (found != meanings().end()) in.op = found->second;
        Op& op = in.op;
        const bool memory = op.form == ops::INMEM;
        switch (op.kind) {
            case Kind::OTHER: in.native = false; break;
            case Kind::SEG_LOAD: in.native = b_.tag & Cpu::PROTECTED || !flat_data_; in.exits = true; break;
            case Kind::SS_LOAD: in.native = !(b_.tag & Cpu::PROTECTED) && !flat_data_; in.exits = true; break;
            case Kind::FAR_LOAD: in.native = !(b_.tag & Cpu::PROTECTED) && !flat_data_ && op.size == 1 && i.aux != SS; in.exits = true; break;
            case Kind::ROTATE: {
                const uint32_t n = i.imm & 31;
                in.native = n && n < 8u << op.size;
                in.exits = memory;
                in.settles = true;
                in.kills = F_ALL;
                break;
            }
            case Kind::CARRY: in.native = true; in.settles = true; in.kills = F_ALL; break;
            case Kind::SHLD: { const uint32_t n = i.imm & 31; in.native = n && n < 8u << op.size; in.kills = F_ALL; break; }
            case Kind::LODS: case Kind::STOS: case Kind::MOVS: case Kind::XLAT: case Kind::PUSHA: case Kind::POPA: in.native = true; in.exits = true; break;
            case Kind::RDTSC: case Kind::STI: in.native = !(b_.tag & Cpu::LEVEL3); in.exits = true; break;
            case Kind::ALU:
                in.native = true;
                in.exits = op.form == ops::RM || op.form == ops::MR || op.form == ops::MI;
                in.kills = F_ALL;
                if (op.op == ADC || op.op == SBB) in.reads = F_C;
                break;
            case Kind::TEST:
                in.native = true;
                in.exits = op.form == ops::MR || op.form == ops::MI;
                in.kills = F_ALL;
                break;
            case Kind::MOV: in.native = true; in.exits = op.form == ops::RM || op.form == ops::MR || op.form == ops::MI; break;
            case Kind::UNARY:
                in.native = true;
                in.exits = memory;
                in.kills = op.op == NOT ? 0 : op.op == NEG ? F_ALL : F_NZ | F_V;
                break;
            case Kind::MULDIV: in.native = op.size == 2 && op.op < 3; in.exits = memory || op.op == 2; in.kills = op.op < 2 ? F_ALL : 0; break;
            case Kind::IMUL2: case Kind::IMUL3: in.native = true; in.exits = memory; in.kills = F_ALL; break;
            case Kind::SHIFT_IMM: {
                const uint32_t n = i.imm & 31;
                in.native = n && n < 8u << op.size;
                in.exits = memory;
                in.kills = F_ALL;
                break;
            }
            case Kind::SHIFT_CL: in.native = op.size == 2 && !memory; break;  // kills nothing: the count may be 0
            case Kind::MOVX: case Kind::XCHG: case Kind::SETCC:
                in.native = true;
                in.exits = memory;
                break;
            case Kind::MOV_FROM_SEG: in.native = true; in.exits = memory; break;
            case Kind::LEA: case Kind::CBW: case Kind::CWD: case Kind::NOP: case Kind::CLD: case Kind::STD: case Kind::BSWAP: in.native = true; break;
            case Kind::CLI: case Kind::IN: case Kind::OUT: in.native = !(b_.tag & Cpu::LEVEL3); in.exits = true; break;
            case Kind::PUSHF: case Kind::POPF:  // not in virtual 8086 mode
                in.native = b_.tag & Cpu::PROTECTED || !(b_.tag & Cpu::LEVEL3);
                in.exits = true;
                in.settles = op.kind == Kind::PUSHF;
                if (op.kind == Kind::POPF) in.kills = F_ALL;
                break;
            case Kind::PUSH_REG: case Kind::PUSH_MEM: case Kind::PUSH_IMM: case Kind::PUSH_SEG: case Kind::POP_REG: case Kind::LEAVE:
            case Kind::CALL_IND: case Kind::JMP_IND: case Kind::RET: in.native = true; in.exits = true; break;
            // 32-bit jumps in 16-bit code are normal for our BIOS. The opposite hardly exists
            case Kind::JCC: case Kind::JMP: case Kind::CALL:
                in.native = i.disp == 0xFFFFFFFF || !(b_.tag & Cpu::BIG_CODE);
                in.exits = true;
                break;
            case Kind::LOOP:
                in.native = i.disp == 0xFFFFFFFF || !(b_.tag & Cpu::BIG_CODE);
                if (op.op < LOOP_) in.reads = F_NZ;
                in.exits = true;
                break;
        }
        if (op.kind == Kind::JCC || op.kind == Kind::SETCC) {
            static constexpr uint8_t kNeeds[8] = {F_V, F_C, F_NZ, F_C | F_NZ, F_NZ, 0, F_NZ | F_V, F_NZ | F_V};
            in.reads = kNeeds[op.op >> 1];
            if (op.op >> 1 == 5) in.settles = true;  // parity
        }
        if (!usable) in.native = false;
        if (op.kind == Kind::SEG_LOAD || op.kind == Kind::SS_LOAD || op.kind == Kind::FAR_LOAD) fixed_ = fixed_ && !(b_.tag & Cpu::PROTECTED) && in.native;  // else a selector can mean anything
        if (op.kind == Kind::FAR_LOAD && i.aux == SS) usable = false;  // the stack may have another size now
        if (!in.native) { in.exits = true; in.reads = 0; }
    }
}

// Can instruction k not be done here, because flags are needed that it can't provide or read?
bool Compiler::reject(int k) const {
    const Info& in = info_[size_t(k)];
    const uint8_t wanted = in.live;
    switch (in.op.kind) {
        case Kind::UNARY: return in.op.op <= DEC && wanted & F_C;              // they keep the carry, NZCV does not
        case Kind::IMUL2: case Kind::IMUL3: case Kind::SHIFT_CL: return wanted;
        case Kind::MULDIV: case Kind::IN: case Kind::OUT: case Kind::PUSHF: case Kind::RDTSC: return wanted;
        case Kind::SEG_LOAD: return wanted && b_.tag & Cpu::PROTECTED;
        case Kind::SHIFT_IMM: return wanted != 0 && wanted != F_C && wanted != F_NZ;
        case Kind::SETCC: { Cond c; return in.op.op >> 1 == 5 ? wanted != 0 : !condition(in.op.op, in.conv, c); }
        default: return false;
    }
}

void Compiler::plan_flags() {
    for (bool again = true; again;) {
        again = false;
        uint8_t live = 0;
        for (int k = n_ - 1; k >= 0; k--) {
            Info& in = info_[size_t(k)];
            in.live = live;
            if (in.native) live = uint8_t((live & ~in.kills) | in.reads);
            else live = 0;
            in.live_before = live;
        }
        Conv conv = Conv::SUB;  // also how NZCV is loaded from Cpu::f
        for (int k = 0; k < n_; k++) {
            Info& in = info_[size_t(k)];
            in.conv = conv;
            if (!in.native) { conv = Conv::SUB; continue; }
            switch (in.op.kind) {
                case Kind::ALU: conv = in.op.op == ADD || (in.op.op == ADC && in.op.size == 2) ? Conv::ADD : in.op.op == ADC || in.op.op == SUB || in.op.op == SBB || in.op.op == CMP ? Conv::SUB : Conv::LOGIC; break;
                case Kind::TEST: conv = Conv::LOGIC; break;
                case Kind::UNARY: if (in.op.op != NOT) conv = Conv::SUB; break;
                case Kind::SHIFT_IMM: conv = Conv::ADD; break;
                case Kind::ROTATE: case Kind::CARRY: case Kind::SHLD: case Kind::POPF: conv = Conv::SUB; break;
                default: break;
            }
        }
        for (int k = 0; k < n_; k++) {
            Info& in = info_[size_t(k)];
            if (!in.native || !reject(k)) continue;
            in.native = false;
            in.exits = true;
            in.reads = 0;
            again = true;
        }
    }
    bool keep = true;  // the next block may need them
    for (int k = n_ - 1; k >= 0; k--) {
        Info& in = info_[size_t(k)];
        in.keep = keep;
        if (in.native && in.kills == F_ALL) keep = false;
        if (in.exits || in.settles) keep = true;
    }
    for (int k = 1; k < n_; k++) info_[size_t(k)].needs_entry = info_[size_t(k)].native && info_[size_t(k - 1)].exits;
    info_[0].needs_entry = info_[0].native;
}

// --- operands

void Compiler::add_number(Gpr d, Gpr n, uint32_t v, Gpr temp) {
    if (!v) { if (d != n) a.mov(d, n); }
    else if (Assembler::fits_add(v)) a.add_i(d, n, v);
    else if (Assembler::fits_add(0 - v)) a.sub_i(d, n, 0 - v);
    else { a.mov_i(temp, v); a.add(d, n, temp); }
}

// A register of the guest. With 8 or 16 bits the upper bits of the result are not defined.
Gpr Compiler::get(int off, int size, Gpr temp) {
    if (size == 0 && off & 1) { a.ubfx(temp, guest(off / 4), 8, 8); return temp; }
    return guest(off / 4);
}
void Compiler::put(int off, int size, Gpr v) {
    const Gpr d = guest(off / 4);
    if (size == 2) { if (d != v) a.mov(d, v); }
    else a.bfi(d, v, off & 1 ? 8 : 0, 8 << size);
}

// Offset of a memory operand: in x0, or in the register of the guest that holds it already.
Gpr Compiler::address(const Insn& i) {
    const int none = RZERO * 4;
    Gpr r = ZR;
    if (i.base != none && i.index != none) { a.add(X0, guest(i.base / 4), guest(i.index / 4), i.scale); r = X0; }
    else if (i.base != none) r = guest(i.base / 4);
    else if (i.index != none) {
        r = guest(i.index / 4);
        if (i.scale) { a.lsl_i(X0, r, i.scale); r = X0; }
    }
    if (r == ZR) { a.mov_i(X0, i.disp & i.amask); return X0; }
    if (i.disp) { add_number(X0, r, i.disp, X1); r = X0; }
    if (i.amask == 0xFFFF) { a.and_i(X0, r, 0xFFFF); r = X0; }
    return r;
}

// The place in our memory of `off` in a segment, for the next load or store. Goes to the interpreter if there is anything special.
// Changes x0 to x3, but not NZCV.
Compiler::Mem Compiler::mem(int k, int seg, Gpr off, int size, bool write) {
    Label& near = info_[size_t(k)].near;
    const uint32_t window = seg_at(seg) + uint32_t(write ? offsetof(Segment, writable) : offsetof(Segment, readable));
    const int last = (1 << size) - 1;
    Gpr la = off;
    if (!flat_data_ || (seg != DS && seg != ES && seg != SS)) {
        a.ldpx(X1, X3, CPU, int(window));          // low, span
        a.subx(X1, off, X1);
        if (last) a.subx_i(X3, X3, uint32_t(last));
        a.subx(X3, X3, X1);
        a.orrx(X1, X1, X3);                        // negative if off < low or off - low > span - last
        a.tbnz(X1, 63, near);
        a.ldr(2, X1, CPU, seg_at(seg) + uint32_t(offsetof(Segment, base)));
        a.add(X0, off, X1);
        la = X0;
    } else if (flat_data_ & Cpu::FLAT_ABOVE) {
        a.ldr(3, X1, CPU, window);                 // low
        a.subx(X1, off, X1);
        a.tbnz(X1, 63, near);
    }
    a.ubfx(X1, la, 12, 8);
    a.addx(X1, write ? WRITES : READS, X1, 4);
    a.ldpx(X1, X2, X1, 0);                         // tag, addend
    Gpr end = la;
    if (last) { a.add_i(X3, la, uint32_t(last)); end = X3; }
    a.eor(X1, X1, end, LSR, 12);
    guards_.push_back({{}, {}, la, size, k, write});
    a.cbnz(X1, guards_.back().at);
    a.bind(guards_.back().back);
    return {X2, la};
}

// The stack pointer, `down` bytes lower, in x0 (or ESP itself).
Gpr Compiler::stack_top(int down) {
    Gpr r = guest(ESP);
    if (down) { a.sub_i(X0, r, uint32_t(down)); r = X0; }
    if (!big_stack_) { a.and_i(X0, r, 0xFFFF); r = X0; }
    return r;
}
void Compiler::set_stack(Gpr sp) {
    if (big_stack_) a.mov(guest(ESP), sp);
    else a.bfi(guest(ESP), sp, 0, 16);
}
void Compiler::drop(uint32_t bytes) {
    if (big_stack_) return add_number(guest(ESP), guest(ESP), bytes, X0);
    add_number(X0, guest(ESP), bytes, X1);
    a.bfi(guest(ESP), X0, 0, 16);
}
void Compiler::push(int k, Gpr v, int size) {
    const Mem m = mem(k, SS, stack_top(1 << size), size, true);
    a.str_index(size, v, m.base, m.index);
    if (big_stack_) a.sub_i(guest(ESP), guest(ESP), 1u << size);
    else { a.sub_i(X0, guest(ESP), 1u << size); a.bfi(guest(ESP), X0, 0, 16); }
}

// --- instructions

// d = x op y, or x op number. d is ZR if only the flags are wanted. With 8 and 16 bits only the lower bits of everything count.
void Compiler::compute(int op, int size, Gpr x, Gpr y, bool has_number, uint32_t number, Gpr d, const Info& in) {
    const int up = 32 - (8 << size);  // moves a small operand to the top, where the processor makes the right flags
    const bool flags = in.live, logic = op == AND || op == OR || op == XOR;
    if (size < 2 && has_number) number &= (1u << (8 << size)) - 1;
    if (logic) {
        if (in.keep && d == ZR) d = FA;
        if (has_number && !Assembler::fits_logic(number)) { a.mov_i(X7, number); y = X7; has_number = false; }
        if (op == AND && size == 2 && flags) {
            if (has_number) a.ands_i(d, x, number); else a.ands(d, x, y);
        } else {
            if (d == ZR) d = X6;
            if (op == AND) { if (has_number) a.and_i(d, x, number); else a.and_(d, x, y); }
            else if (op == OR) { if (has_number) a.orr_i(d, x, number); else a.orr(d, x, y); }
            else { if (has_number) a.eor_i(d, x, number); else a.eor(d, x, y); }
            if (flags) {
                if (up) { a.lsl_i(X7, d, up); a.ands(ZR, X7, X7); }
                else a.ands(ZR, d, d);
            }
        }
        if (in.keep) {
            if (d != FA) a.mov(FA, d);
            kind(pending::LOGIC + uint32_t(size));
        }
        return;
    }
    if ((op == ADC || op == SBB) && size < 2) {  // alu() takes care of NZCV
        if (has_number) { a.mov_i(X7, number); y = X7; }
        if (in.conv == Conv::LOGIC) a.mov_i(X6, 0);
        else a.cset(X6, in.conv == Conv::ADD ? HS : LO);
        if (in.keep || in.live) { a.mov(FA, x); a.mov(FB, y); a.add_i(KIND, X6, (op == ADC ? pending::ADC : pending::SBB) + (size ? 8 : 4)); }
        if (op == ADC) { a.add(d, x, y); a.add(d, d, X6); } else { a.sub(d, x, y); a.sub(d, d, X6); }
        return;
    }
    if (op == ADC || op == SBB) {
        if (has_number) { a.mov_i(X7, number); y = X7; }
        const bool direct = in.conv == (op == ADC ? Conv::ADD : Conv::SUB);
        if (in.conv == Conv::LOGIC) a.mov_i(X8, 0);
        else a.cset(X8, in.conv == Conv::ADD ? HS : LO);
        if (in.keep) { a.mov(FA, x); a.mov(FB, y); a.add_i(KIND, X8, op == ADC ? pending::ADC : pending::SBB); }
        if (in.keep && x == d) x = FA;
        if (!direct) { if (op == ADC) a.cmp_i(X8, 1); else a.cmp(ZR, X8); }
        if (op == ADC) a.adcs(d, x, y); else a.sbcs(d, x, y);
        return;
    }
    const bool add = op == ADD;
    if (in.keep) {
        a.mov(FA, x);
        if (has_number) a.mov_i(FB, number); else a.mov(FB, y);
        kind((add ? pending::ADD : pending::SUB) + uint32_t(size));
    }
    if (up && flags) {
        a.lsl_i(X6, x, up);
        if (has_number) {
            a.mov_i(X7, number << up);
            if (add) a.adds(X6, X6, X7); else a.subs(X6, X6, X7);
        } else {
            if (add) a.adds(X6, X6, y, up); else a.subs(X6, X6, y, up);
        }
        if (d != ZR) a.lsr_i(d, X6, up);
        return;
    }
    if (d == ZR && !flags) return;
    if (has_number) {
        const uint32_t minus = 0 - number;
        if (Assembler::fits_add(number)) {
            if (add) { if (flags) a.adds_i(d, x, number); else a.add_i(d, x, number); }
            else { if (flags) a.subs_i(d, x, number); else a.sub_i(d, x, number); }
            return;
        }
        if (Assembler::fits_add(minus)) {  // the flags are the same, because neither number is 0 or 80000000h
            if (add) { if (flags) a.subs_i(d, x, minus); else a.sub_i(d, x, minus); }
            else { if (flags) a.adds_i(d, x, minus); else a.add_i(d, x, minus); }
            return;
        }
        a.mov_i(X7, number);
        y = X7;
    }
    if (add) { if (flags) a.adds(d, x, y); else a.add(d, x, y); }
    else { if (flags) a.subs(d, x, y); else a.sub(d, x, y); }
}

void Compiler::alu(int k, int op, int form, int size) {
    const Insn& i = insn(k);
    const Info& in = info_[size_t(k)];
    const bool number = form == ops::RI || form == ops::MI, only_flags = op == CMP || in.op.kind == Kind::TEST;
    if (form == ops::MR || form == ops::MI) {
        const Mem m = operand(k, size, !only_flags);
        a.ldr_index(size, X4, m.base, m.index);
        const Gpr y = number ? ZR : get(i.reg, size, X5);
        compute(op, size, X4, y, number, i.imm, only_flags ? ZR : X5, in);
        if (!only_flags) a.str_index(size, X5, m.base, m.index);
        if (size < 2 && (op == ADC || op == SBB) && in.live) { settle(); nzcv_again(in); }
        return;
    }
    Gpr y = ZR;
    if (form == ops::RM) {
        const Mem m = operand(k, size, false);
        a.ldr_index(size, X5, m.base, m.index);
        y = X5;
    } else if (form == ops::RR) {
        y = get(i.reg, size, X5);
    }
    const int dst = form == ops::RM ? i.reg : i.rm;
    const Gpr x = get(dst, size, X4), d = only_flags ? ZR : size == 2 ? x : X8;
    compute(op, size, x, y, number, i.imm, d, in);
    if (!only_flags) put(dst, size, d);
    if (size < 2 && (op == ADC || op == SBB) && in.live) { settle(); nzcv_again(in); }
}

void Compiler::unary(int k) {
    const Insn& i = insn(k);
    const Info& in = info_[size_t(k)];
    const int size = in.op.size, op = in.op.op, up = 32 - (8 << size);
    Mem m{};
    Gpr x;
    if (in.op.form == ops::INMEM) {
        m = operand(k, size, true);
        a.ldr_index(size, X4, m.base, m.index);
        x = X4;
    } else {
        x = get(i.rm, size, X4);
    }
    const Gpr d = size == 2 && in.op.form == ops::INREG ? x : X8;
    if (op == NOT) {
        a.mvn(d, x);
    } else if (op == NEG) {
        if (in.keep) { a.mov_i(FA, 0); a.mov(FB, x); kind(pending::SUB + uint32_t(size)); }
        if (up && in.live) { a.subs(X6, ZR, x, up); a.lsr_i(d, X6, up); }
        else if (in.live) a.subs(d, ZR, x);
        else a.sub(d, ZR, x);
    } else {
        if (up && in.live) {
            a.lsl_i(X6, x, up);
            a.mov_i(X7, 1u << up);
            if (op == INC) a.adds(X6, X6, X7); else a.subs(X6, X6, X7);
            a.lsr_i(d, X6, up);
        } else if (op == INC) {
            if (in.live) a.adds_i(d, x, 1); else a.add_i(d, x, 1);
        } else {
            if (in.live) a.subs_i(d, x, 1); else a.sub_i(d, x, 1);
        }
        if (in.keep) {
            a.mov(FR, d);
            a.mov_i(X7, ((op == INC ? pending::INC : pending::DEC) >> 8) + uint32_t(size));
            a.bfi(KIND, X7, 8, 8);
        }
    }
    if (in.op.form == ops::INMEM) a.str_index(size, d, m.base, m.index);
    else put(i.rm, size, d);
}

void Compiler::shift(int k) {
    const Insn& i = insn(k);
    const Info& in = info_[size_t(k)];
    const int size = in.op.size, bits = 8 << size, op = in.op.op == SAL ? SHL : in.op.op, n = int(i.imm & 31);
    Mem m{};
    Gpr x;
    if (in.op.form == ops::INMEM) {
        m = operand(k, size, true);
        a.ldr_index(size, X4, m.base, m.index);
        x = X4;
    } else {
        x = get(i.rm, size, X4);
    }
    if (in.keep) {
        a.mov(FA, x);
        a.mov_i(FB, uint32_t(n));
        kind((op == SHL ? pending::SHL : op == SHR ? pending::SHR : pending::SAR) + uint32_t(size));
    }
    if (in.live == F_C) a.ubfx(X6, x, op == SHL ? bits - n : n - 1, 1);
    const Gpr d = size == 2 && in.op.form == ops::INREG ? x : X8;
    if (op == SHL) a.lsl_i(d, x, n);
    else if (op == SHR) a.ubfx(d, x, n, bits - n);
    else a.sbfx(d, x, n, bits - n);
    if (in.live == F_C) a.cmp_i(X6, 1);
    if (in.live == F_NZ) {
        if (size == 2) a.ands(ZR, d, d);
        else { a.lsl_i(X7, d, 32 - bits); a.ands(ZR, X7, X7); }
    }
    if (in.op.form == ops::INMEM) a.str_index(size, d, m.base, m.index);
    else put(i.rm, size, d);
}

void Compiler::shift_by_cl(int k) {
    const Info& in = info_[size_t(k)];
    const int op = in.op.op == SAL ? SHL : in.op.op;
    const Gpr d = guest(insn(k).rm / 4);
    Label nothing;
    if (in.keep) {
        a.and_i(X6, guest(ECX), 31);
        a.cbz(X6, nothing);
        a.mov(FA, d);
        a.mov(FB, X6);
        kind((op == SHL ? pending::SHL : op == SHR ? pending::SHR : pending::SAR) + 2);
    }
    if (op == SHL) a.lsl(d, d, guest(ECX));  // uses the lowest 5 bits only, like x86
    else if (op == SHR) a.lsr(d, d, guest(ECX));
    else a.asr(d, d, guest(ECX));
    a.bind(nothing);
}

void Compiler::rotate(int k) {
    const Insn& i = insn(k);
    const Info& in = info_[size_t(k)];
    const int size = in.op.size, bits = 8 << size, op = in.op.op, n = int(i.imm & 31);
    const bool through = op == RCL || op == RCR, flags = in.keep || in.live;
    if (flags || through) settle();  // the others stay as they are, and the carry is needed
    Mem m{};
    if (in.op.form == ops::INMEM) {
        m = operand(k, size, true);
        a.ldr_index(size, X4, m.base, m.index);
    } else {
        a.ubfx(X4, guest(i.rm / 4), i.rm & 1 ? 8 : 0, bits);
    }
    if (through) {  // `bits` + 1 wide, with the carry on top
        const int left = op == RCL ? n : bits + 1 - n;
        a.ldr(2, X7, CPU, AT(f) + uint32_t(offsetof(Flags, cv)));
        a.lsr_i(X7, X7, 31);
        a.orrx(X4, X4, X7, LSL, bits);
        a.orrx(X7, ZR, X4, LSL, left);
        a.orrx(X8, X7, X4, LSR, bits + 1 - left);
        a.lsrx_i(X7, X8, bits);
        a.lsl_i(X7, X7, 31);  // the new carry
    } else {
        const int right = op == ROR_ ? n : bits - n;
        if (size < 2) { a.orr(X4, X4, X4, LSL, bits); a.lsr_i(X8, X4, right); }
        else a.ror_i(X8, X4, right);
    }
    if (flags) {  // Flags::cv: the carry, and below it carry != overflow
        if (op == ROL || op == RCL) {
            if (op == ROL) a.lsl_i(X7, X8, 31);
            a.ubfx(X6, X8, bits - 1, 1);
            a.orr(X7, X7, X6, LSL, 30);
        } else if (op == ROR_) {
            a.ubfx(X7, X8, bits - 2, 2);
            a.lsl_i(X7, X7, 30);
        } else {
            a.ubfx(X6, X8, bits - 1, 1);
            a.ubfx(X5, X8, bits - 2, 1);
            a.eor(X6, X6, X5);
            a.eor(X6, X6, X7, LSR, 31);
            a.orr(X7, X7, X6, LSL, 30);
        }
        a.str(2, X7, CPU, AT(f) + uint32_t(offsetof(Flags, cv)));
    }
    if (in.op.form == ops::INMEM) a.str_index(size, X8, m.base, m.index);
    else put(i.rm, size, X8);
    nzcv_again(in);
}

void Compiler::shift_double(int k) {  // SHLD, SHRD with a number
    const Insn& i = insn(k);
    const Info& in = info_[size_t(k)];
    const int size = in.op.size, bits = 8 << size, n = int(i.imm & 31);
    const bool right = in.op.op;
    const Gpr x = guest(i.rm / 4), y = guest(i.reg / 4);
    if (size == 2) {
        if (right) a.extr(X8, y, x, n); else a.extr(X8, x, y, 32 - n);
    } else {
        a.ubfx(X6, right ? x : y, 0, 16);
        a.bfi(X6, right ? y : x, 16, 16);
        a.lsr_i(X8, X6, right ? n : 16 - n);
    }
    if (in.keep || in.live) {
        a.ubfx(X7, x, right ? n - 1 : bits - n, 1);  // carry
        a.eor(X6, x, X8);                            // overflow: the sign has changed
        a.ubfx(X6, X6, bits - 1, 1);
        a.eor(X6, X6, X7);
        a.lsl_i(X7, X7, 31);
        a.orr(X7, X7, X6, LSL, 30);
        if (size == 1) a.sbfx(X6, X8, 0, 16); else a.mov(X6, X8);
        static_assert(offsetof(Flags, cin) == offsetof(Flags, res) + 8 && offsetof(Flags, ex) == offsetof(Flags, res) + 12);
        a.stp(X6, X7, CPU, int(AT(f)));
        a.stp(ZR, ZR, CPU, int(AT(f)) + 8);
        kind(0);
    }
    put(i.rm, size, X8);
    nzcv_again(in);
}

void Compiler::string(int k) {  // one element
    const Insn& i = insn(k);
    Info& in = info_[size_t(k)];
    const int size = in.op.size;
    a.ldr(2, X1, CPU, AT(eflags));
    static_assert(F_DF == 1 << 10);
    a.tbnz(X1, 10, in.near);  // backwards
    if (in.op.kind == Kind::STOS) a.mov(X4, guest(EAX));
    else {
        const Mem m = mem(k, i.seg, place(ESI, i.amask), size, false);
        a.ldr_index(size, X4, m.base, m.index);
    }
    if (in.op.kind == Kind::LODS) put(EAX * 4, size, X4);
    else {
        const Mem m = mem(k, ES, place(EDI, i.amask), size, true);
        a.str_index(size, X4, m.base, m.index);
        advance(EDI, i.amask, 1u << size);
    }
    if (in.op.kind != Kind::STOS) advance(ESI, i.amask, 1u << size);
}

// Outside of protected mode only the base changes. But if the segment has been made larger there, a base of 0 can change the situation.
void Compiler::load_segment(int k, int s, Gpr sel) {
    if (s == DS || s == ES || s == SS) {
        Label good;
        a.cbnz(sel, good);
        a.ldr(0, X1, CPU, seg_at(s) + uint32_t(offsetof(Segment, flat)));
        a.cbnz(X1, info_[size_t(k)].slow);
        a.bind(good);
    }
    a.str(1, sel, CPU, seg_at(s) + uint32_t(offsetof(Segment, sel)));
    a.lsl_i(X1, sel, 4);
    a.str(2, X1, CPU, seg_at(s) + uint32_t(offsetof(Segment, base)));
}

// See hold_interrupts() in exec.cpp. The flags are in x0 already.
void Compiler::hold_interrupts(int k) {
    Info& in = info_[size_t(k)];
    a.ldr(0, X1, CPU, AT(irq_line));
    a.cbnz(X1, in.slow);
    a.tbnz(BUDGET, 63, in.near);  // an event, or nothing left
    a.cbzx(BUDGET, in.slow);      // only one instruction left
    static_assert(F_TF == 1 << 8);
    a.tbnz(X0, 8, in.near);
}

void Compiler::muldiv(int k) {  // 32 bits
    const Insn& i = insn(k);
    Info& in = info_[size_t(k)];
    Gpr y;
    if (in.op.form == ops::INMEM) {
        const Mem m = operand(k, 2, false);
        a.ldr_index(2, X5, m.base, m.index);
        y = X5;
    } else {
        y = get(i.rm, 2, X5);
    }
    const Gpr eax = guest(EAX), edx = guest(EDX);
    if (in.op.op == 2) {  // DIV
        a.cmp(edx, y);                       // also right for a division by 0
        a.b(HS, in.slow);
        a.orrx(X4, eax, edx, LSL, 32);
        a.udivx(X6, X4, y);
        a.msubx(X4, X6, y, X4);
        a.mov(eax, X6);
        a.mov(edx, X4);
        return;
    }
    if (in.keep) { a.mov(FA, eax); a.mov(FB, y); kind(in.op.op ? pending::IMUL_WIDE : pending::MUL_WIDE); }
    if (in.op.op) a.smull(X4, eax, y); else a.umull(X4, eax, y);
    a.mov(eax, X4);
    a.lsrx_i(edx, X4, 32);
}

void Compiler::port(int k) {
    const Insn& i = insn(k);
    const Info& in = info_[size_t(k)];
    const int bits = 8 << in.op.size;
    if (b_.tag & Cpu::PROTECTED) { a.ldr(0, X1, CPU, AT(cpl)); a.cbnz(X1, info_[size_t(k)].slow); }  // may need a look at the permissions
    if (in.op.op) a.ubfx(X1, guest(EDX), 0, 16); else a.mov_i(X1, i.imm & 0xFFFF);
    if (in.op.kind == Kind::IN) {
        a.mov_i(X2, uint32_t(bits / 8));
        call(uint64_t(&port_in));
        put(EAX * 4, in.op.size, X0);
    } else {
        a.ubfx(X2, guest(EAX), 0, bits);
        a.mov_i(X3, uint32_t(bits / 8));
        call(uint64_t(&port_out));
    }
}

// The condition of Jcc or SETcc as one of the processor's own. False if it takes two.
bool Compiler::condition(int cc, Conv conv, Cond& c) const {
    static constexpr Cond kSub[8] = {VS, LO, EQ, LS, MI, AL, LT, LE}, kAdd[8] = {VS, HS, EQ, AL, MI, AL, LT, LE}, kLogic[8] = {VS, AL, EQ, EQ, MI, AL, LT, LE};
    c = (conv == Conv::SUB ? kSub : conv == Conv::ADD ? kAdd : kLogic)[cc >> 1];
    if (c == AL) return false;
    if (cc & 1) c = inverse(c);
    return true;
}

void Compiler::setcc(int cc, Conv conv) {
    if (cc >> 1 == 5) {
        far_call(j_.parity_);
        if (cc & 1) a.mov(X4, X6); else a.eor_i(X4, X6, 1);
        return;
    }
    Cond c = AL;
    condition(cc, conv, c);
    a.cset(X4, c);
}

void Compiler::branch(int cc, Conv conv, Label& to) {
    Cond c;
    if (condition(cc, conv, c)) return a.b(c, to);
    if (conv == Conv::LOGIC) {  // no carry
        if (cc & 1) a.b(to);
        return;
    }
    // JBE and JA after an addition: carry or zero
    if (cc & 1) {
        Label no;
        a.b(HS, no);
        a.b(NE, to);
        a.bind(no);
    } else {
        a.b(HS, to);
        a.b(EQ, to);
    }
}

// --- ways out of the block

void Compiler::check_target(int k, Gpr target) {
    a.ldr(2, X1, CPU, AT(cs_limit));
    a.cmp(X1, target);
    a.b(LO, info_[size_t(k)].slow);
}

// A jump to a fixed distance, whose target is checked first. Afterwards nothing can go wrong any more.
void Compiler::jump(int k, const Insn& i) {
    if (flat_code_) {
        if (in_page(distance(i))) return;  // in the same page, which is inside of the segment
        add_number(X0, EIP, i.imm, X1);
        return check_target(k, X0);
    }
    add_number(X0, EIP, uint32_t(distance(i)), X1);
    if (i.disp == 0xFFFF) {
        if (fixed_ && in_page(distance(i))) {  // go() is for the same page. Going around the end of 64 KB is left to the interpreter
            a.lsr_i(X1, X0, 16);
            a.cbnz(X1, info_[size_t(k)].slow);
        } else {
            a.and_i(X0, X0, 0xFFFF);
        }
    }
    check_target(k, X0);
}
void Compiler::go_to(const Insn& i) {
    if (i.disp == 0xFFFFFFFF || (fixed_ && in_page(distance(i)))) return go(distance(i));
    add_number(EIP, EIP, uint32_t(distance(i)), X0);
    a.and_i(EIP, EIP, 0xFFFF);
    lookup();
}

// Leaves for the block that is `distance` bytes behind the beginning of this one.
void Compiler::go(int32_t distance) {
    const int64_t place = int64_t(b_.phys & 0xFFF) + distance;
    add_number(EIP, EIP, uint32_t(distance), X0);
    if (!fixed_ || place < 0 || place >= 0x1000) return lookup();
    j_.links_.emplace_back();
    Link& l = j_.links_.back();
    l.tag = b_.tag;
    l.phys = (b_.phys & ~0xFFFu) | uint32_t(place);
    exits_.push_back({{}, uint32_t(a.here()), &l});
    a.b(exits_.back().stub);
}

// Leaves for the block at EIP, wherever it is.
void Compiler::lookup() {
    Gpr la = EIP;
    if (!flat_code_) { a.ldr(2, X0, CPU, seg_at(CS) + uint32_t(offsetof(Segment, base))); a.add(X0, X0, EIP); la = X0; }
    a.ldr(2, X3, CPU, AT(code_stamp));
    a.eor(X1, la, la, LSR, 10);
    a.and_i(X1, X1, Jit::kJumps - 1);
    load_number(X2, uint64_t(j_.jumps_.get()));
    a.addx(X1, X2, X1, 4);
    a.ldpx(X4, X5, X1, 0);
    a.orrx(X3, la, X3, LSL, 32);
    a.eorx(X4, X4, X3);
    a.cbnzx(X4, search_);
    a.br(X5);
}

// --- putting it together

void Compiler::emit(int k) {
    Info& in = info_[size_t(k)];
    const Insn& i = insn(k);
    const Op op = in.op;
    switch (op.kind) {
        case Kind::ALU: alu(k, op.op, op.form, op.size); break;
        case Kind::TEST: alu(k, AND, op.form, op.size); break;
        case Kind::MOV:
            if (op.form == ops::RR) put(i.rm, op.size, get(i.reg, op.size, X4));
            else if (op.form == ops::RI) {
                if (op.size == 2) a.mov_i(guest(i.rm / 4), i.imm);
                else { a.mov_i(X4, i.imm & 0xFFFF); put(i.rm, op.size, X4); }
            } else {
                const Mem m = operand(k, op.size, op.form != ops::RM);
                if (op.form == ops::RM) {
                    const Gpr d = op.size == 2 ? guest(i.reg / 4) : X4;
                    a.ldr_index(op.size, d, m.base, m.index);
                    put(i.reg, op.size, d);
                } else if (op.form == ops::MR) {
                    a.str_index(op.size, get(i.reg, op.size, X4), m.base, m.index);
                } else {
                    Gpr v = ZR;
                    if (i.imm) { a.mov_i(X4, op.size == 2 ? i.imm : i.imm & 0xFFFF); v = X4; }
                    a.str_index(op.size, v, m.base, m.index);
                }
            }
            break;
        case Kind::UNARY: unary(k); break;
        case Kind::MULDIV: muldiv(k); break;
        case Kind::IMUL2: case Kind::IMUL3: {
            Gpr x;
            if (op.form == ops::INMEM) {
                const Mem m = operand(k, op.size, false);
                a.ldr_index(op.size, X4, m.base, m.index);
                x = X4;
            } else {
                x = get(i.rm, op.size, X4);
            }
            Gpr y = guest(i.reg / 4);
            if (op.kind == Kind::IMUL3) { a.mov_i(X5, i.imm); y = X5; }
            if (in.keep) { a.mov(FA, x); a.mov(FB, y); kind(pending::IMUL + uint32_t(op.size)); }
            const Gpr d = op.size == 2 ? guest(i.reg / 4) : X6;
            a.mul(d, x, y);
            put(i.reg, op.size, d);
            break;
        }
        case Kind::SHIFT_IMM: shift(k); break;
        case Kind::SHIFT_CL: shift_by_cl(k); break;
        case Kind::MOVX: {
            const int from = op.op & 1, sign = op.op >> 1, bits = 8 << from;
            const Gpr d = op.size == 2 ? guest(i.reg / 4) : X5;
            if (op.form == ops::INMEM) {
                const Mem m = operand(k, from, false);
                a.ldr_index(from, sign ? X4 : d, m.base, m.index);
                if (sign) a.sbfx(d, X4, 0, bits);
            } else {
                const Gpr x = guest(i.rm / 4);
                const int at = from == 0 && i.rm & 1 ? 8 : 0;
                if (sign) a.sbfx(d, x, at, bits); else a.ubfx(d, x, at, bits);
            }
            put(i.reg, op.size, d);
            break;
        }
        case Kind::LEA: put(i.reg, op.size, address(i)); break;
        case Kind::XCHG:
            if (op.form == ops::INMEM) {
                const Mem m = operand(k, op.size, true);
                a.ldr_index(op.size, X4, m.base, m.index);
                a.str_index(op.size, get(i.reg, op.size, X5), m.base, m.index);
                put(i.reg, op.size, X4);
            } else {
                const Gpr y = get(i.reg, op.size, X5);
                a.mov(X4, get(i.rm, op.size, X4));
                put(i.rm, op.size, y);
                put(i.reg, op.size, X4);
            }
            break;
        case Kind::PUSH_REG: push(k, guest(i.rm / 4), op.size); break;
        case Kind::PUSH_IMM: {
            Gpr v = ZR;
            if (i.imm) { a.mov_i(X4, i.imm); v = X4; }
            push(k, v, op.size);
            break;
        }
        case Kind::PUSH_MEM: {
            const Mem m = operand(k, op.size, false);
            a.ldr_index(op.size, X4, m.base, m.index);
            push(k, X4, op.size);
            break;
        }
        case Kind::PUSH_SEG: {  // moves the stack pointer by 4 but writes 2 bytes
            const Mem m = mem(k, SS, stack_top(1 << op.size), 1, true);
            a.ldr(1, X4, CPU, seg_at(i.aux) + uint32_t(offsetof(Segment, sel)));
            a.str_index(1, X4, m.base, m.index);
            drop(0u - (1u << op.size));
            break;
        }
        case Kind::POP_REG: {
            const Mem m = mem(k, SS, stack_top(0), op.size, false);
            a.ldr_index(op.size, X4, m.base, m.index);
            drop(1u << op.size);
            put(i.rm, op.size, X4);
            break;
        }
        case Kind::LEAVE: {
            Gpr sp = guest(EBP);
            if (!big_stack_) { a.and_i(X0, sp, 0xFFFF); sp = X0; }
            const Mem m = mem(k, SS, sp, op.size, false);
            a.ldr_index(op.size, X4, m.base, m.index);
            a.add_i(X5, guest(EBP), 1u << op.size);
            set_stack(X5);
            put(EBP * 4, op.size, X4);
            break;
        }
        case Kind::IN: case Kind::OUT: port(k); break;
        case Kind::PUSHF:
            far_call(j_.pushf_);
            push(k, X4, op.size);
            break;
        case Kind::POPF: {
            const Mem m = mem(k, SS, stack_top(0), op.size, false);
            a.ldr_index(op.size, X4, m.base, m.index);
            drop(1u << op.size);
            a.mov_i(X2, 1u << op.size);
            a.mov_i(X1, op.size == 2 ? F_NT | F_IOPL | F_AC | F_ID : F_NT | F_IOPL);
            far_call(j_.popf_);
            a.mov_i(KIND, 0);
            nzcv_again(in);
            break;
        }
        case Kind::MOV_FROM_SEG: {
            Mem m{};
            if (op.form == ops::INMEM) m = operand(k, 1, true);  // always 2 bytes
            a.ldr(1, X4, CPU, seg_at(i.aux) + uint32_t(offsetof(Segment, sel)));
            if (op.form == ops::INMEM) a.str_index(1, X4, m.base, m.index); else put(i.rm, op.size, X4);
            break;
        }
        case Kind::SEG_LOAD: case Kind::SS_LOAD:
            if (op.kind == Kind::SS_LOAD) { a.ldr(2, X0, CPU, AT(eflags)); hold_interrupts(k); }
            if (op.op || op.form == ops::INMEM) {
                const Mem m = op.op ? mem(k, SS, stack_top(0), 1, false) : operand(k, 1, false);
                a.ldr_index(1, X4, m.base, m.index);
            } else {
                a.ubfx(X4, guest(i.rm / 4), 0, 16);
            }
            if (b_.tag & Cpu::PROTECTED) {
                a.mov_i(X1, i.aux);
                a.mov(X2, X4);
                call(uint64_t(&Cpu::quick_segment));
                a.cbz(X0, in.slow);
                flat_data_ = 0;
            } else {
                load_segment(k, i.aux, X4);
            }
            if (op.op) drop(1u << op.size);
            break;
        case Kind::FAR_LOAD: {
            const Mem m = operand(k, 2, false);
            a.ldr_index(2, X5, m.base, m.index);
            a.lsr_i(X4, X5, 16);
            load_segment(k, i.aux, X4);
            put(i.reg, 1, X5);
            break;
        }
        case Kind::ROTATE: rotate(k); break;
        case Kind::SHLD: shift_double(k); break;
        case Kind::CARRY:
            settle();
            a.ldr(2, X6, CPU, AT(f) + uint32_t(offsetof(Flags, cv)));
            if (op.op == 2) a.eor_i(X6, X6, 0xC0000000);
            else {
                a.eor(X6, X6, X6, LSL, 1);  // the overflow flag stays
                a.lsr_i(X6, X6, 31);
                if (op.op) a.eor_i(X6, X6, 1);
                a.lsl_i(X6, X6, 30);
                if (op.op) a.orr_i(X6, X6, 0x80000000);
            }
            a.str(2, X6, CPU, AT(f) + uint32_t(offsetof(Flags, cv)));
            nzcv_again(in);
            break;
        case Kind::LODS: case Kind::STOS: case Kind::MOVS: string(k); break;
        case Kind::XLAT: {
            a.ubfx(X0, guest(EAX), 0, 8);
            a.add(X0, X0, guest(EBX));
            if (i.amask == 0xFFFF) a.and_i(X0, X0, 0xFFFF);
            const Mem m = mem(k, i.seg, X0, 0, false);
            a.ldr_index(0, X4, m.base, m.index);
            put(EAX * 4, 0, X4);
            break;
        }
        case Kind::PUSHA: {
            const Mem m = mem(k, SS, stack_top(32), 5, true);  // 1 << 5 bytes
            a.addx(X1, m.base, m.index);
            for (int n = 0; n < 4; n++) a.stp(guest(7 - 2 * n), guest(6 - 2 * n), X1, 8 * n);
            drop(0u - 32);
            break;
        }
        case Kind::POPA: {
            const Mem m = mem(k, SS, stack_top(0), 5, false);
            a.addx(X1, m.base, m.index);
            a.ldp(guest(EDI), guest(ESI), X1, 0);
            a.ldp(guest(EBP), X5, X1, 8);
            a.ldp(guest(EBX), guest(EDX), X1, 16);
            a.ldp(guest(ECX), guest(EAX), X1, 24);
            if (!big_stack_) { a.bfi(X5, guest(ESP), 0, 16); a.mov(guest(ESP), X5); }  // see h_popa
            drop(32);
            break;
        }
        case Kind::RDTSC:
            if (b_.tag & Cpu::PROTECTED) { a.ldr(0, X1, CPU, AT(cpl)); a.cbnz(X1, in.slow); }
            call(uint64_t(&read_tsc));
            a.lsrx_i(guest(EDX), X0, 32);
            a.mov(guest(EAX), X0);
            break;
        case Kind::STI: {
            Label on;
            a.ldr(0, X1, CPU, AT(cpl));
            a.cbnz(X1, in.slow);
            a.ldr(2, X0, CPU, AT(eflags));
            static_assert(F_IF == 1 << 9);
            a.tbnz(X0, 9, on);
            hold_interrupts(k);
            a.orr_i(X0, X0, F_IF);
            a.str(2, X0, CPU, AT(eflags));
            a.bind(on);
            break;
        }
        case Kind::SETCC: {
            if (op.form == ops::INMEM) {
                if (op.op >> 1 == 5) setcc(op.op, in.conv);  // changes more than x4
                const Mem m = operand(k, 0, true);
                if (op.op >> 1 != 5) setcc(op.op, in.conv);
                a.str_index(0, X4, m.base, m.index);
            } else {
                setcc(op.op, in.conv);
                put(i.rm, 0, X4);
            }
            break;
        }
        case Kind::CBW:
            if (op.size == 1) { a.sbfx(X4, guest(EAX), 0, 8); put(EAX * 4, 1, X4); }
            else a.sbfx(guest(EAX), guest(EAX), 0, 16);
            break;
        case Kind::CWD:
            if (op.size == 1) { a.sbfx(X4, guest(EAX), 15, 1); put(EDX * 4, 1, X4); }
            else a.asr_i(guest(EDX), guest(EAX), 31);
            break;
        case Kind::NOP: break;
        case Kind::CLD: case Kind::STD: case Kind::CLI:
            if (op.kind == Kind::CLI) { a.ldr(0, X1, CPU, AT(cpl)); a.cbnz(X1, in.slow); }
            a.ldr(2, X0, CPU, AT(eflags));
            if (op.kind == Kind::STD) a.orr_i(X0, X0, F_DF);
            else a.and_i(X0, X0, op.kind == Kind::CLD ? ~F_DF : ~F_IF);
            a.str(2, X0, CPU, AT(eflags));
            break;
        case Kind::BSWAP: a.rev(guest(i.rm / 4), guest(i.rm / 4)); break;

        // --- the last instruction of a block
        case Kind::JMP: jump(k, i); go_to(i); break;
        case Kind::JCC: {
            Label taken;
            if (op.op >> 1 == 5) {
                far_call(j_.parity_);
                if (op.op & 1) a.cbnz(X6, taken); else a.cbz(X6, taken);
            } else {
                branch(op.op, in.conv, taken);
            }
            go(i.off + i.len);
            a.bind(taken);
            jump(k, i);
            go_to(i);
            break;
        }
        case Kind::LOOP: {
            Label taken;
            const bool wide = i.amask != 0xFFFF;
            const auto count = [&] {
                if (op.op == JCXZ) return;
                if (wide) a.sub_i(guest(ECX), guest(ECX), 1);
                else { a.sub_i(X4, guest(ECX), 1); a.bfi(guest(ECX), X4, 0, 16); }
            };
            Gpr left = guest(ECX);
            if (op.op != JCXZ) { a.sub_i(X4, left, 1); left = X4; }
            if (!wide) { a.and_i(X4, left, 0xFFFF); left = X4; }
            Label no;
            if (op.op == JCXZ) a.cbz(left, taken);
            else if (op.op == LOOP_) a.cbnz(left, taken);
            else { a.cbz(left, no); a.b(op.op == LOOPNE ? NE : EQ, taken); }
            a.bind(no);
            count();
            go(i.off + i.len);
            a.bind(taken);
            jump(k, i);
            count();
            go_to(i);
            break;
        }
        case Kind::CALL:
            jump(k, i);
            add_number(X4, EIP, i.off + i.len, X5);
            push(k, X4, op.size);
            go_to(i);
            break;
        case Kind::JMP_IND: case Kind::CALL_IND: {
            Gpr target = X5;
            if (op.form == ops::INMEM) {
                const Mem m = operand(k, op.size, false);
                a.ldr_index(op.size, X5, m.base, m.index);
            } else {
                a.ubfx(X5, guest(i.rm / 4), 0, 8 << op.size);
            }
            check_target(k, target);
            if (op.kind == Kind::CALL_IND) {
                add_number(X4, EIP, i.off + i.len, X6);
                push(k, X4, op.size);
            }
            a.mov(EIP, target);
            lookup();
            break;
        }
        case Kind::RET: {
            const Mem m = mem(k, SS, stack_top(0), op.size, false);
            a.ldr_index(op.size, X5, m.base, m.index);
            check_target(k, X5);
            drop((1u << op.size) + i.imm);
            a.mov(EIP, X5);
            lookup();
            break;
        }
        case Kind::OTHER: break;
    }
}

// Where the interpreter comes back to, or comes from.
void Compiler::entry(int k) {
    Info& in = info_[size_t(k)];
    a.bind(in.entry);
    far_call(j_.reload_);
    if (in.live_before) far_call(in.conv == Conv::ADD ? j_.nzcv_add_ : j_.nzcv_sub_);
}

void Compiler::run() {
    read_block();
    plan_flags();

    // The entrance for other blocks
    if (!flat_code_) {
        a.ldr(2, X0, CPU, AT(cs_limit));
        a.addx_i(X1, EIP, uint32_t(b_.bytes - 1));
        a.subx(X0, X0, X1);
        a.tbnz(X0, 63, leave_);
    }
    a.tbnz(BUDGET, 63, leave_);
    a.subx_i(BUDGET, BUDGET, uint32_t(n_));
    Label flags_first, flags_ready;
    if (info_[0].live_before) {  // mostly after CMP with 32 bits
        a.sub_i(X0, KIND, pending::SUB + 2);
        a.cbnz(X0, flags_first);
        a.subs(ZR, FA, FB);
        a.bind(flags_ready);
    }

    bool reachable = true;
    for (int k = 0; k < n_; k++) {
        Info& in = info_[size_t(k)];
        if (!in.native) {
            if (reachable) a.b(in.slow);
            reachable = false;
            j_.left_to_handlers++;
            // From here on, segments may be different ones
            if (in.op.kind == Kind::SEG_LOAD || in.op.kind == Kind::SS_LOAD || in.op.kind == Kind::FAR_LOAD) flat_data_ = 0;
            continue;
        }
        if (!reachable) { entry(k); in.needs_entry = false; }
        a.bind(in.start);
        reachable = true;
        emit(k);
    }
    const Info& last = info_[size_t(n_ - 1)];
    const bool jumps = last.op.kind >= Kind::JCC && last.op.kind <= Kind::LOOP && last.op.kind != Kind::SETCC;
    if (reachable && !jumps) go(b_.bytes);

    if (leave_.used()) { a.bind(leave_); far(j_.leave_); }
    for (int k = 0; k < n_; k++) {
        Info& in = info_[size_t(k)];
        if (in.near.used()) { a.bind(in.near); a.b(in.slow); }
    }

    // --- rare ways
    a.in_rare = true;
    for (int k = 0; k < n_; k++) {
        Info& in = info_[size_t(k)];
        if (in.needs_entry) { entry(k); a.b(in.start); }
    }
    const auto hand_over = [&](uint64_t fn, int k) {
        load_number(X16, fn);
        load_number(X1, uint64_t(&b_.insns[k]));
        a.mov_i(X2, uint32_t(offsetof(Block, insns) + size_t(k) * sizeof(Insn)));
        far(j_.out_);
    };
    if (flags_first.used()) {  // the flags go to Cpu::f and come back from there
        a.bind(flags_first);
        settle();
        far_call(j_.nzcv_sub_);
        a.b(flags_ready);
    }
    for (Guard& g : guards_) {
        a.bind(g.at);
        if (g.write && g.size < 3) {
            a.mov(X3, g.la);
            far_call(j_.guarded_[g.size]);
            a.cbz(X3, g.back);
        }
        a.mov(X3, g.la);
        a.mov_i(X1, 1u << g.size | (g.write ? 256 : 0));
        far_call(j_.refill_);
        a.cbnzx(X2, g.back);
        a.b(info_[size_t(g.k)].slow);
    }
    for (int k = 0; k < n_; k++) {
        Info& in = info_[size_t(k)];
        if (!in.slow.used()) continue;
        a.bind(in.slow);
        hand_over(uint64_t(handler(k)), k);
    }
    for (Exit& e : exits_) {
        a.bind(e.stub);
        e.link->site = e.site;
        e.link->stub = uint32_t(e.stub.at);
        load_number(X1, uint64_t(e.link));
        far(j_.link_);
    }
    if (search_.used()) { a.bind(search_); far(j_.search_); }
    if (a.here() & 1) a.word(0);
    for (auto& [label, v] : numbers_) {
        a.bind(label);
        a.word(uint32_t(v));
        a.word(uint32_t(v >> 32));
    }

    assert(a.code.size() < Jit::kMargin && a.rare.size() < Jit::kMargin);
    j_.write(j_.often_, a.code);
    j_.write(j_.rare_, a.rare);
    for (int k = 0; k < n_; k++) {
        const Info& in = info_[size_t(k)];
        if (in.entry.at >= 0) b_.insns[k].fn = Handler(uintptr_t(j_.address(uint32_t(in.entry.at))));
        else if (!k) b_.insns[0].fn = b_.first;
    }
    b_.code = j_.address(j_.often_);
    b_.runs = 0;
    j_.often_ += uint32_t(a.code.size());
    j_.rare_ += uint32_t(a.rare.size());
    j_.blocks++;
    j_.instructions += uint64_t(n_);
}

// --- common pieces

// Called at the end of a linked jump: goes to the block at EIP and lets the jump lead there directly from now on.
static void go_on(Cpu& c, const Insn* i) {
    if (c.budget <= 0 || c.event) return;
    Link* const l = reinterpret_cast<Link*>(const_cast<Insn*>(i));
    const uint32_t tag = l->tag;
    const Insn* n = c.find_block();
    if (c.block->tag == tag && c.block->code != c.jit->not_compiled()) c.jit->link(*l, *c.block);  // the tag says that `l` still exists
    [[clang::musttail]] return n->fn(c, n);
}

Compiler::Common Compiler::common(Assembler& a, const Jit& j, const Cpu& c) {
    Common p{};
    const auto number = [&](Gpr d, uint64_t v) {
        Label at, behind;
        a.ldrx_literal(d, at);
        a.b(behind);
        if (a.here() & 1) a.word(0);
        a.bind(at);
        a.word(uint32_t(v));
        a.word(uint32_t(v >> 32));
        a.bind(behind);
    };
    // enter(Cpu&, const Insn*, Handler)
    p.enter = uint32_t(a.here());
    a.subx_i(SP, SP, kFrame);
    for (int n = 0; n < 6; n++) a.stpx(Gpr(X19 + 2 * n), Gpr(X20 + 2 * n), SP, 16 * n);  // x19 to x30
    Label back;
    a.adr(X3, back);
    a.str(3, X3, SP, kReturnSlot);
    a.blr(X2);
    a.bind(back);
    for (int n = 0; n < 6; n++) a.ldpx(Gpr(X19 + 2 * n), Gpr(X20 + 2 * n), SP, 16 * n);
    a.addx_i(SP, SP, kFrame);
    a.ret();

    // out: everything into the Cpu, then on to the handler in x16 with instruction x1. x2: distance from the block to the instruction
    p.out = uint32_t(a.here());
    a.subx(X2, X1, X2);
    a.str(3, X2, CPU, AT(block));
    Label save;
    a.bind(save);
    for (int n = 0; n < 4; n++) a.stp(guest(2 * n), guest(2 * n + 1), CPU, int(AT(r)) + 8 * n);
    a.sbfxx(BUDGET, BUDGET, 0, 63);  // without kEvent
    a.addx_i(BUDGET, BUDGET, 1);
    a.str(3, BUDGET, CPU, AT(budget));
    a.str(2, EIP, CPU, AT(eip));
    Label done;
    a.cbz(KIND, done);
    a.movx(X20, X1);
    a.movx(X21, X16);
    a.movx(X0, CPU);
    a.mov(X1, FA);
    a.mov(X2, FB);
    a.mov(X3, FR);
    a.mov(X4, KIND);
    number(X8, uint64_t(&resolve_flags));
    a.blr(X8);
    a.movx(X1, X20);
    a.movx(X16, X21);
    a.bind(done);
    a.ldr(3, X30, SP, kReturnSlot);
    a.movx(X0, CPU);
    a.br(X16);

    // leave: the next block can't be entered directly
    while (a.here() & 3) a.word(0);
    p.leave = uint32_t(a.here());
    Label leave;
    a.bind(leave);
    number(X16, uint64_t(&dispatch));
    a.b(save);

    p.link = uint32_t(a.here());
    number(X16, uint64_t(&go_on));
    a.b(save);

    // search: the address in EIP is not in the jump table. Does what Cpu::lookup() does, and remembers what it finds
    while (a.here() & 3) a.word(0);
    p.search = uint32_t(a.here());
    a.ldr(2, X0, CPU, seg_at(CS) + uint32_t(offsetof(Segment, base)));
    a.add(X0, X0, EIP);
    static_assert(Cpu::CodePage::kCount == 1024 && Cpu::LEVEL3 == 16 && Cpu::CodePage::USER == 2);
    a.lsr_i(X1, X0, 12);              // Cpu::CodePage::slot()
    a.eor(X1, X1, X1, LSR, 10);
    a.and_i(X1, X1, Cpu::CodePage::kCount - 1);
    a.addx(X1, CPU, X1, 4);
    a.ldr(2, X16, X1, AT(code_tlb) + uint32_t(offsetof(Cpu::CodePage, since)));
    a.ldr(3, X1, X1, AT(code_tlb));
    a.ldr(2, X5, CPU, AT(code_tag));
    a.and_i(X2, X0, 0xFFFFF000);
    a.orr_i(X2, X2, Cpu::CodePage::VALID);
    a.ubfx(X6, X5, 4, 1);
    a.orr(X2, X2, X6, LSL, 1);
    a.eor(X2, X2, X1);
    a.cbnz(X2, leave);
    a.lsrx_i(X3, X1, 32);
    a.ldr(2, X4, CPU, AT(cs_limit));  // segments that are not flat are checked again by the next block, with its length
    a.cmp(X4, EIP);
    a.b(LO, leave);
    // Maybe it is there, but from before the last flush of the TLB. See Cpu::CodePage
    Label look, found;
    a.eor(X4, X0, X0, LSR, 10);
    a.and_i(X4, X4, Jit::kJumps - 1);
    number(X2, uint64_t(j.jumps_.get()));
    a.addx(X2, X2, X4, 4);
    a.ldpx(X6, X7, X2, 0);
    a.cmp(X6, X0);
    a.b(NE, look);
    a.lsrx_i(X6, X6, 32);
    a.ldr(2, X8, CPU, AT(code_stamp));
    a.eor(X4, X6, X8);
    a.and_i(X4, X4, Cpu::GENERATION - 1);
    a.cbnz(X4, look);
    a.cmp(X6, X16);
    a.b(LO, look);
    a.orrx(X6, X0, X8, LSL, 32);
    a.str(3, X6, X2, 0);
    a.br(X7);
    a.bind(look);
    a.bfxil(X3, X0, 0, 12);
    a.lsr_i(X4, X3, 12);              // Cpu::slot()
    a.eor(X4, X4, X5, LSL, 20);
    a.mov_i(X6, 0x9E3779B1);
    a.mul(X4, X4, X6);
    a.lsr_i(X4, X4, 14);
    a.add(X4, X4, X3);
    a.and_i(X4, X4, Cpu::kTableSize - 1);
    number(X6, uint64_t(c.table.p_));
    a.orrx(X3, X3, X5, LSL, 32);
    a.addx(X16, X6, X4, 4);
    a.ldpx(X7, X8, X16, 0);           // phys and tag, block
    a.eorx(X7, X7, X3);
    a.cbzx(X7, found);
    a.eor_i(X4, X4, 1);
    a.addx(X16, X6, X4, 4);
    a.ldpx(X7, X8, X16, 0);
    a.eorx(X7, X7, X3);
    a.cbnzx(X7, leave);
    a.bind(found);
    a.ldr(3, X1, X8, uint32_t(offsetof(Block, code)));
    a.adr(X2, leave);                 // Jit::not_compiled()
    a.subx(X2, X1, X2);
    a.cbzx(X2, leave);
    a.ldr(2, X3, CPU, AT(code_stamp));
    a.orrx(X3, X0, X3, LSL, 32);
    a.eor(X4, X0, X0, LSR, 10);
    a.and_i(X4, X4, Jit::kJumps - 1);
    a.str(2, X4, X8, uint32_t(offsetof(Block, runs)));
    number(X2, uint64_t(j.jumps_.get()));
    a.addx(X2, X2, X4, 4);
    a.stpx(X3, X1, X2, 0);
    a.br(X1);

    // reload: everything from the Cpu in x0
    const auto reload = [&] {
        a.ldr(3, READS, CPU, AT(tlb));
        a.ldr(2, EIP, CPU, AT(eip));
        a.ldr(3, BUDGET, CPU, AT(budget));
        static_assert(offsetof(Cpu, code_page) == offsetof(Cpu, event) + 4 && offsetof(Cpu, code_phys) == offsetof(Cpu, code_page) + 4);
        a.ldp(X1, X2, CPU, int(AT(event)));
        a.orr(X1, X1, X2, LSL, 31);  // code_page is 1 if translations or blocks have been forgotten: then find_block() has to look at it
        a.addx_i(WRITES, READS, uint32_t(offsetof(TlbSet, write)));
        a.subx_i(BUDGET, BUDGET, 1);
        Label quiet;
        a.cbz(X1, quiet);
        a.orrx_i(BUDGET, BUDGET, kEvent);
        a.bind(quiet);
    };
    p.reload = uint32_t(a.here());
    a.movx(CPU, X0);
    for (int n = 0; n < 4; n++) a.ldp(guest(2 * n), guest(2 * n + 1), CPU, int(AT(r)) + 8 * n);
    a.mov_i(KIND, 0);
    reload();
    a.ret();

    // call: the C++ function in x16. The registers of the guest stay where they are, because functions leave x19 to x28 alone. So the
    // function must not look at them, and it must not cause a fault
    while (a.here() & 3) a.word(0);
    Label call;
    a.bind(call);
    p.call = uint32_t(a.here());
    a.str(3, X30, SP, kCallSlot);
    a.stp(FA, FB, SP, kFlagSlot);
    a.stp(FR, KIND, SP, kFlagSlot + 8);
    a.sbfxx(X0, BUDGET, 0, 63);
    a.addx_i(X0, X0, 1);
    a.str(3, X0, CPU, AT(budget));
    a.str(2, EIP, CPU, AT(eip));
    a.movx(X0, CPU);
    a.blr(X16);
    a.ldp(FA, FB, SP, kFlagSlot);
    a.ldp(FR, KIND, SP, kFlagSlot + 8);
    reload();
    a.ldr(3, X30, SP, kCallSlot);
    a.ret();

    // refill: Cpu::refill() for the address in x3. x1: size, and 256 for a write. x2 = addend, or 0. Changes x1 to x3 and x16, nothing else
    while (a.here() & 3) a.word(0);
    p.refill = uint32_t(a.here());
    constexpr Gpr kSaved[] = {X0, X30, X4, X5, X6, X7, X8, FA, FB, FR, KIND, EIP, BUDGET, WRITES};
    a.mrs_nzcv(X16);
    a.str(3, X16, SP, kRefillSlot);
    for (int n = 0; n < 14; n += 2) a.stpx(kSaved[n], kSaved[n + 1], SP, kRefillSlot + 16 + 8 * n);
    a.movx(X0, CPU);
    a.ubfx(X2, X1, 0, 8);
    a.lsr_i(X16, X1, 8);
    a.mov(X1, X3);
    a.mov(X3, X16);
    number(X16, uint64_t(&Cpu::refill));
    a.blr(X16);
    a.movx(X2, X0);
    a.ldr(3, X16, SP, kRefillSlot);
    for (int n = 0; n < 14; n += 2) a.ldpx(kSaved[n], kSaved[n + 1], SP, kRefillSlot + 16 + 8 * n);
    a.msr_nzcv(X16);
    a.ret();

    // guarded: TlbSet::find_guarded() for the address in x3. x3 = 0 if the write is allowed, and then x2 = addend
    for (int size = 0; size < 3; size++) {
        static_assert(sizeof(GuardedTlb) == 32 && offsetof(GuardedTlb, page) == offsetof(GuardedTlb, addend) + 8 && offsetof(TlbSet, guarded) == offsetof(TlbSet, write) + 4096);
        while (a.here() & 3) a.word(0);
        p.guarded[size] = uint32_t(a.here());
        Label no;
        a.ubfx(X1, X3, 12, 6);
        a.addx(X1, WRITES, X1, 5);
        a.addx_i(X1, X1, 4096);
        a.add_i(X7, X3, (1u << size) - 1);
        a.ldr(2, X6, X1, 0);
        a.eor(X6, X6, X7, LSR, 12);
        a.cbnz(X6, no);
        a.ldpx(X2, X7, X1, int(offsetof(GuardedTlb, addend)));
        a.ldr(3, X7, X7, uint32_t(offsetof(CodePages, map)));
        a.cbzx(X7, no);
        a.ubfx(X6, X3, 3, 9);
        a.and_i(X3, X3, 7);
        // 16 bits of the map from that byte on. ldr_index() is for a scale of 1 byte, so this works for every address
        a.ldr_index(1, X6, X7, X6);
        a.lsr(X6, X6, X3);
        a.and_i(X3, X6, (1u << (1 << size)) - 1);
        a.ret();
        a.bind(no);
        a.mov_i(X3, 1);
        a.ret();
    }

    // settle: brings the flags to Cpu::f. Changes x0 to x8, x16 and NZCV
    const auto settle = [&] {
        Label done, other, sum, logic, store;
        a.cbz(KIND, done);
        // ADD, SUB and logical operations. Small operands are moved to the top, where carry and sign are
        static_assert(pending::ADD == 1 && pending::SUB == 4 && pending::LOGIC == 7);
        a.sub_i(X4, KIND, 1);
        a.cmp_i(X4, 9);
        a.b(HS, other);
        a.mov_i(X5, 3 | 2 << 3 | 3 << 9 | 2 << 12 | 3 << 18 | 2 << 21);  // for each kind: 24, 16 or 0 bits up, divided by 8
        a.add(X6, X4, X4, 1);
        a.lsr(X5, X5, X6);
        a.and_i(X5, X5, 3);
        a.lsl_i(X5, X5, 3);
        a.lsl(X0, FA, X5);
        a.lsl(X1, FB, X5);
        a.cmp_i(X4, 6);
        a.b(HS, logic);
        a.eor(X3, X0, X1);
        a.cmp_i(X4, 3);
        a.b(LO, sum);
        a.sub(X2, X0, X1);
        a.bic(X4, X1, X0);                    // Flags::cv, like set_sub() in exec.cpp
        a.bic(X6, X2, X3);
        a.orr(X4, X4, X6);
        a.b(store);
        a.bind(sum);
        a.add(X2, X0, X1);                    // and set_add()
        a.and_(X4, X0, X1);
        a.orr(X6, X0, X1);
        a.bic(X6, X6, X2);
        a.orr(X4, X4, X6);
        a.bind(store);
        a.eor(X3, X3, X2);
        a.lsr(X3, X3, X5);                    // cin
        a.asr(X2, X2, X5);                    // res
        a.stp(X2, X4, CPU, int(AT(f)));
        a.stp(X3, ZR, CPU, int(AT(f)) + 8);
        a.mov_i(KIND, 0);
        a.b(done);
        a.bind(logic);
        a.asr(X2, X0, X5);
        a.stp(X2, ZR, CPU, int(AT(f)));
        a.stp(ZR, ZR, CPU, int(AT(f)) + 8);
        a.mov_i(KIND, 0);
        a.b(done);
        a.bind(other);
        a.stpx(EIP, BUDGET, SP, kRefillSlot);
        a.stpx(WRITES, X30, SP, kRefillSlot + 16);
        a.movx(X0, CPU);
        a.mov(X1, FA);
        a.mov(X2, FB);
        a.mov(X3, FR);
        a.mov(X4, KIND);
        number(X16, uint64_t(&resolve_flags));
        a.blr(X16);
        a.ldpx(EIP, BUDGET, SP, kRefillSlot);
        a.ldpx(WRITES, X30, SP, kRefillSlot + 16);
        a.mov_i(KIND, 0);
        a.bind(done);
    };
    while (a.here() & 3) a.word(0);
    p.settle = uint32_t(a.here());
    settle();
    a.ret();

    // parity: x6 = 1 if the parity flag is off, otherwise 0
    p.parity = uint32_t(a.here());
    Label other, fold;
    a.sub_i(X6, KIND, pending::LOGIC);
    a.cmp_i(X6, 3);
    a.b(HS, other);
    a.mov(X6, FA);
    a.b(fold);
    a.bind(other);
    settle();
    a.ldr(2, X6, CPU, AT(f) + uint32_t(offsetof(Flags, res)));
    a.ldr(2, X7, CPU, AT(f) + uint32_t(offsetof(Flags, ex)));
    a.eor(X6, X6, X7);
    a.bind(fold);
    a.eor(X6, X6, X6, LSR, 4);
    a.eor(X6, X6, X6, LSR, 2);
    a.eor(X6, X6, X6, LSR, 1);
    a.and_i(X6, X6, 1);
    a.ret();

    // pushf: x4 = the value to push, like Cpu::get_eflags() without RF and VM
    while (a.here() & 3) a.word(0);
    p.pushf = uint32_t(a.here());
    settle();
    a.ldp(X0, X1, CPU, int(AT(f)));           // res, cv
    a.ldp(X2, X3, CPU, int(AT(f)) + 8);       // cin, ex
    a.ldr(2, X4, CPU, AT(eflags));
    a.and_i(X4, X4, ~(F_RF | F_VM));
    a.orr(X4, X4, X1, LSR, 31);               // CF
    a.eor(X5, X1, X1, LSL, 1);
    a.lsr_i(X5, X5, 31);
    a.orr(X4, X4, X5, LSL, 11);               // OF
    a.and_i(X2, X2, F_AF);
    a.orr(X4, X4, X2);
    a.cmp_i(X0, 0);
    a.cset(X5, EQ);
    a.orr(X4, X4, X5, LSL, 6);                // ZF
    a.eor(X3, X3, X0);
    a.lsr_i(X5, X3, 31);
    a.orr(X4, X4, X5, LSL, 7);                // SF
    a.eor(X5, X3, X3, LSR, 4);
    a.eor(X5, X5, X5, LSR, 2);
    a.eor(X5, X5, X5, LSR, 1);
    a.and_i(X5, X5, 1);
    a.eor_i(X5, X5, 1);
    a.orr(X4, X4, X5, LSL, 2);                // PF
    a.ret();

    // popf: loads the flags from x4. Cpu::set_eflags() if more than the arithmetic flags, DF and IF would change.
    // x1: flags that must not change for the quick way, x2: size in bytes
    while (a.here() & 3) a.word(0);
    p.popf = uint32_t(a.here());
    Label slow_popf, quiet;
    a.ldr(2, X0, CPU, AT(eflags));
    a.ldr(0, X6, CPU, AT(cpl));
    a.eor(X3, X0, X4);
    a.and_(X3, X3, X1);
    a.orr(X5, X4, X0);                        // switched on or off
    a.and_i(X5, X5, F_TF);
    a.orr(X3, X3, X5);
    a.and_i(X5, X0, F_RF);
    a.orr(X3, X3, X5);
    a.orr(X3, X3, X6);
    a.cbnz(X3, slow_popf);
    a.and_i(X0, X0, ~(F_IF | F_DF));
    a.and_i(X3, X4, F_IF | F_DF);
    a.orr(X0, X0, X3);
    a.str(2, X0, CPU, AT(eflags));
    a.ubfx(X5, X4, 6, 1);                     // Flags::set()
    a.ubfx(X1, X4, 2, 1);
    a.eor(X1, X1, X5);                        // ex: PF != ZF,
    a.ubfx(X3, X4, 7, 1);
    a.orr(X1, X1, X3, LSL, 31);               // and SF
    a.eor_i(X5, X5, 1);                       // res
    a.and_i(X0, X4, F_AF);                    // cin
    a.and_i(X3, X4, 1);
    a.ubfx(X2, X4, 11, 1);
    a.eor(X2, X2, X3);
    a.lsl_i(X3, X3, 31);
    a.orr(X3, X3, X2, LSL, 30);               // cv
    a.stp(X5, X3, CPU, int(AT(f)));
    a.stp(X0, X1, CPU, int(AT(f)) + 8);
    a.tbz(X4, 9, quiet);
    a.ldr(0, X0, CPU, AT(irq_line));
    a.cbz(X0, quiet);
    a.mov_i(X0, 1);
    a.str(2, X0, CPU, AT(event));
    a.orrx_i(BUDGET, BUDGET, kEvent);
    a.bind(quiet);
    a.ret();
    a.bind(slow_popf);
    a.mov(X1, X4);
    number(X16, uint64_t(&set_flags));
    a.b(call);

    // nzcv: from Cpu::f, with the carry as after a subtraction or an addition
    for (bool add : {false, true}) {
        (add ? p.nzcv_add : p.nzcv_sub) = uint32_t(a.here());
        a.ldp(X0, X1, CPU, int(AT(f) + offsetof(Flags, res)));
        a.ldr(2, X3, CPU, AT(f) + uint32_t(offsetof(Flags, ex)));
        a.eor(X4, X0, X3);
        a.and_i(X4, X4, 0x80000000);          // N
        a.cmp_i(X0, 0);
        a.cset(X5, EQ);
        a.orr(X4, X4, X5, LSL, 30);           // Z
        a.eor(X5, X1, X1, LSL, 1);            // overflow in the top bit
        if (!add) a.mvn(X1, X1);
        a.lsr_i(X1, X1, 31);
        a.orr(X4, X4, X1, LSL, 29);           // C
        a.lsr_i(X5, X5, 31);
        a.orr(X4, X4, X5, LSL, 28);           // V
        a.msr_nzcv(X4);
        a.ret();
    }
    while (a.here() & 3) a.word(0);
    return p;
}

// --- Jit

Jit::Jit() : jumps_(new Jump[kJumps]()), work_(new Work) {}

void Jit::forget_jumps() { std::fill_n(jumps_.get(), kJumps, Jump{}); }

std::unique_ptr<Jit> Jit::create(Cpu& c, size_t bytes) {
    static_assert(offsetof(Flags, cv) == offsetof(Flags, res) + 4 && sizeof(Insn) == 32);
    std::unique_ptr<Jit> j(new Jit);
    j->fd_ = int(syscall(SYS_memfd_create, "emu386-code", 1u /* MFD_CLOEXEC */));
    if (j->fd_ < 0 || ftruncate(j->fd_, off_t(bytes))) return nullptr;
    void* w = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, j->fd_, 0);
    if (w == MAP_FAILED) return nullptr;
    j->write_ = static_cast<uint32_t*>(w);
    j->words_ = bytes / 4;
    void* x = mmap(nullptr, bytes, PROT_READ | PROT_EXEC, MAP_SHARED, j->fd_, 0);
    if (x == MAP_FAILED) return nullptr;
    j->run_ = static_cast<const uint32_t*>(x);
    j->prepare(c);
    return j;
}

Jit::~Jit() {
    if (write_) munmap(write_, words_ * 4);
    if (run_) munmap(const_cast<uint32_t*>(run_), words_ * 4);
    if (fd_ >= 0) close(fd_);
}

void Jit::prepare(Cpu& c) {
    Assembler a;
    const Compiler::Common p = Compiler::common(a, *this, c);
    write(0, a.code);
    out_ = p.out;
    leave_ = p.leave;
    link_ = p.link;
    reload_ = p.reload;
    call_ = p.call;
    refill_ = p.refill;
    search_ = p.search;
    settle_ = p.settle;
    parity_ = p.parity;
    pushf_ = p.pushf;
    popf_ = p.popf;
    std::copy_n(p.guarded, 3, guarded_);
    nzcv_sub_ = p.nzcv_sub;
    nzcv_add_ = p.nzcv_add;
    enter_ = reinterpret_cast<decltype(enter_)>(uintptr_t(address(p.enter)));
    not_compiled_ = address(leave_);
    begin_ = uint32_t(a.code.size());
    flush();
    flushes = 0;
}

void Jit::write(uint32_t at, const std::vector<uint32_t>& code) {
    std::memcpy(write_ + at, code.data(), code.size() * 4);
    char* const run = reinterpret_cast<char*>(const_cast<uint32_t*>(run_ + at));
    __builtin___clear_cache(run, run + code.size() * 4);
    bytes_ += code.size() * 4;
}

bool Jit::make_room() {
    const uint32_t from = piece_ * kPiece;
    if (often_ + kMargin <= from + kPiece / 2 && rare_ + kMargin <= from + kPiece) return true;
    if ((piece_ + 2) * kPiece > words_) { full_ = true; return false; }
    piece_++;
    often_ = piece_ * kPiece;
    rare_ = often_ + kPiece / 2;
    return true;
}

bool Jit::compile(Block& b) {
    if (flushed_) links_.clear();
    flushed_ = false;
    if (!make_room()) return false;
    Compiler(*this, b).run();
    return true;
}

void Jit::patch(uint32_t at, uint32_t word) {
    write_[at] = word;
    char* const run = reinterpret_cast<char*>(const_cast<uint32_t*>(run_ + at));
    __builtin___clear_cache(run, run + 4);
}

void Jit::link(Link& l, Block& target) {
    if (l.target || target.phys != l.phys) return;  // not in this page any more: other memory is mapped there now
    linked++;
    l.target = &target;
    l.next = target.links;
    target.links = &l;
    patch(l.site, a64::Assembler::encode_b((static_cast<const uint32_t*>(target.code) - run_) - int64_t(l.site)));
}

void Jit::drop(Block& b) {
    for (Link *l = b.links, *next; l; l = next) {
        next = l->next;
        l->target = nullptr;
        l->next = nullptr;
        patch(l->site, a64::Assembler::encode_b(int64_t(l->stub) - int64_t(l->site)));
    }
    b.links = nullptr;
    if (b.code == not_compiled_) return;
    // Whoever still has the address of its code finds the way out there
    const uint32_t at = uint32_t(static_cast<const uint32_t*>(b.code) - run_);
    patch(at, a64::Assembler::encode_b(int64_t(leave_) - int64_t(at)));
    if (Jump& jump = jumps_[b.runs]; jump.code == b.code) jump = {};
}

void Jit::flush() {
    flushed_ = true;
    forget_jumps();
    piece_ = 0;
    often_ = begin_;
    rare_ = kPiece / 2;
    bytes_ = 0;
    full_ = false;
    flushes++;
}

#endif

}  // namespace emu
