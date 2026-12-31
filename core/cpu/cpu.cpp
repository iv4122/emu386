#include "cpu.h"

#include <algorithm>

namespace emu {
namespace {
constexpr size_t kArenaSize = 8u << 20;
constexpr int kMaxBlock = 32;
}

Cpu::Cpu(Bus& bus) : bus_(bus), pages_((bus.ram().size() + 4095) / 4096), arena_(kArenaSize) {
    flush_tlb();
    reset();
}

void Cpu::reset() {
    std::memset(r, 0, sizeof r);
    r[EDX] = 0x0308;  // 386DX
    f = Flags{};
    eflags = 2;
    cr0 = CR0_ET;
    for (auto& s : seg) s = Segment{};
    seg[CS].sel = 0xF000;
    seg[CS].base = 0xFFFF0000;
    cs_limit = 0xFFFF;
    sp_mask = 0xFFFF;
    eip = 0xFFF0;
    gdtr = {};
    idtr = {0, 0x3FF};
    halted = shutdown = inhibit = delivering_ = single = stepping_ = false;
    event = 0;
    flush_code();
    flush_tlb();
}

void Cpu::flush_tlb() {
    for (auto& t : rtlb) t = {Tlb::kEmpty, 0};
    for (auto& t : wtlb) t = {Tlb::kEmpty, 0};
    code_page = 1;
}

void Cpu::flush_code() {
    generation++;
    update_tag();
    for (uint32_t p : code_pages_) pages_[p] = Page{};
    code_pages_.clear();
    arena_used_ = 0;
    block = nullptr;
}

void Cpu::set_eflags(uint32_t value, uint32_t mask) {
    uint32_t v = (get_eflags() & ~mask) | (value & mask);
    f.set(v);
    eflags = (v & ~F_ARITH) | 2;
    if (eflags & F_TF || (irq_line && eflags & F_IF)) event = 1;
}

void Cpu::load_seg_real(int s, uint16_t sel) {
    seg[s].sel = sel;
    seg[s].base = uint32_t(sel) << 4;
}

// --- memory, slow path

uint32_t Cpu::phys_read(uint32_t phys, uint32_t size) {
    if (uint8_t* p = bus_.page(phys & ~0xFFFu, false)) {
        uint32_t v = 0;
        std::memcpy(&v, p + (phys & 0xFFF), size);
        return v;
    }
    return bus_.mmio_read(phys, int(size));
}

uint32_t Cpu::read_slow(const Insn* i, int s, uint32_t off, uint32_t size) {
    const Segment& sg = seg[s];
    if (int64_t(off) + size - 1 > sg.rlimit) fault(i, s == SS ? EX_SS : EX_GP);
    uint32_t la = sg.base + off;
    if ((la & 0xFFF) + size > 0x1000) {
        uint32_t v = 0;
        for (uint32_t n = 0; n < size; n++) v |= phys_read(translate(la + n), 1) << (8 * n);
        return v;
    }
    uint32_t phys = translate(la);
    if (uint8_t* p = bus_.page(phys & ~0xFFFu, false))
        rtlb[(la >> 12) & (kTlbSize - 1)] = {la & ~0xFFFu, reinterpret_cast<uintptr_t>(p) - (la & ~0xFFFu)};
    return phys_read(phys, size);
}

void Cpu::check_write(const Insn* i, int s, uint32_t off, uint32_t size) {
    if (int64_t(off) + size - 1 > seg[s].wlimit) fault(i, s == SS ? EX_SS : EX_GP);
}

void Cpu::write_slow(const Insn* i, int s, uint32_t off, uint32_t v, uint32_t size) {
    check_write(i, s, off, size);
    uint32_t la = seg[s].base + off;
    if ((la & 0xFFF) + size > 0x1000) {
        for (uint32_t n = 0; n < size; n++) phys_write(i, translate(la + n), v >> (8 * n) & 0xFF, 1);
        return;
    }
    uint32_t phys = translate(la);
    phys_write(i, phys, v, size);
    uint32_t page = phys >> 12;
    if (uint8_t* p = bus_.page(phys & ~0xFFFu, true); p && !log_writes && !(page < pages_.size() && pages_[page].code))
        wtlb[(la >> 12) & (kTlbSize - 1)] = {la & ~0xFFFu, reinterpret_cast<uintptr_t>(p) - (la & ~0xFFFu)};
}

void Cpu::phys_write(const Insn* i, uint32_t phys, uint32_t v, uint32_t size) {
    if (log_writes)
        for (uint32_t n = 0; n < size; n++) write_log.push_back(phys + n);
    uint8_t* p = bus_.page(phys & ~0xFFFu, true);
    if (!p) return bus_.mmio_write(phys, v, int(size));
    std::memcpy(p + (phys & 0xFFF), &v, size);
    uint32_t page = phys >> 12;
    if (page < pages_.size() && pages_[page].code) invalidate(i, phys, size);
}

// A write hit a page with decoded code: drop the blocks it touched.
void Cpu::invalidate(const Insn* i, uint32_t phys, uint32_t size) {
    Page& pg = pages_[phys >> 12];
    uint32_t first = phys & 0xFFF, last = first + size - 1;
    if (!((pg.code >> (first >> 6) | pg.code >> (last >> 6)) & 1)) return;
    pg.code = 0;
    Block** link = &pg.blocks;
    while (Block* b = *link) {
        uint32_t from = b->phys & 0xFFF, to = from + b->bytes - 1;
        if (from <= last && to >= first) {
            Entry& e = table[slot(b->phys)];
            if (e.block == b) e = Entry{1, 0, nullptr};
            // The running block changed itself: leave it after this instruction.
            if (b == block && i && i + 1 < b->insns + b->count) const_cast<Insn*>(i)[1].fn = handler_resync();
            *link = b->next_in_page;
        } else {
            for (uint32_t n = from >> 6; n <= to >> 6; n++) pg.code |= 1ull << n;
            link = &b->next_in_page;
        }
    }
}

// --- decoding

bool Cpu::fetch(uint32_t at, uint8_t& out) {
    if (at > cs_limit) return false;
    uint32_t la = seg[CS].base + at;
    const Tlb& t = rtlb[(la >> 12) & (kTlbSize - 1)];
    if (EMU_LIKELY(t.tag == (la & ~0xFFFu))) { out = *reinterpret_cast<uint8_t*>(la + t.addend); return true; }
    uint32_t phys = translate(la);
    if (uint8_t* p = bus_.page(phys & ~0xFFFu, false))
        rtlb[(la >> 12) & (kTlbSize - 1)] = {la & ~0xFFFu, reinterpret_cast<uintptr_t>(p) - (la & ~0xFFFu)};
    out = uint8_t(phys_read(phys, 1));
    return true;
}

Block* Cpu::decode_block(uint32_t phys) {
    constexpr size_t kLargest = sizeof(Block) + sizeof(Insn) * (kMaxBlock + 1);
    if (arena_used_ + kLargest > arena_.size()) flush_code();
    Block* b = reinterpret_cast<Block*>(arena_.data() + arena_used_);
    *b = Block{phys, 0, 0, nullptr, {}};
    const uint32_t room = 0x1000 - ((seg[CS].base + eip) & 0xFFF);  // bytes left in this page
    const int max = single ? 1 : kMaxBlock;
    uint32_t at = eip;
    bool ends = false, cacheable = true;
    int n = 0;
    while (!ends && n < max) {
        Insn in{};
        int vector = 0;
        in.off = uint16_t(at - eip);
        bool last = false;
        if (!decode(*this, at, in, last, vector)) {
            if (n) break;  // the instructions before it must run first
            in = Insn{};
            in.fn = handler_fault();
            in.imm = uint32_t(vector);
            b->insns[n++] = in;
            ends = true;
            cacheable = false;
            break;
        }
        in.off = uint16_t(at - eip);
        if (uint32_t(in.off) + in.len > room) {
            if (n) break;       // starts in this page, ends in the next: gets a block of its own
            cacheable = false;  // depends on two pages, so decode it again every time
        }
        b->insns[n++] = in;
        ends = last;
        at += in.len;
    }
    b->count = uint16_t(n);
    b->bytes = uint16_t(at - eip);
    if (!ends) {
        Insn in{};
        in.fn = handler_resync();
        in.off = b->bytes;
        b->insns[n] = in;
    }
    uint32_t page = phys >> 12;
    if (!cacheable || page >= pages_.size()) return b;  // not linked and arena not advanced: valid until the next decode

    arena_used_ += (sizeof(Block) + sizeof(Insn) * size_t(n + 1) + 63) & ~size_t(63);
    Page& pg = pages_[page];
    if (!pg.code) {
        code_pages_.push_back(page);
        // From now on writes to this page must be noticed.
        uint8_t* host = bus_.page(phys & ~0xFFFu, true);
        for (auto& t : wtlb)
            if (t.tag != Tlb::kEmpty && reinterpret_cast<uint8_t*>(t.tag + t.addend) == host) t.tag = Tlb::kEmpty;
    }
    for (uint32_t m = (phys & 0xFFF) >> 6; m <= ((phys & 0xFFF) + b->bytes - 1) >> 6; m++) pg.code |= 1ull << m;
    b->next_in_page = pg.blocks;
    pg.blocks = b;
    table[slot(phys)] = Entry{phys, code_tag, b};
    return b;
}

const Insn* Cpu::find_block() {
    uint32_t la = seg[CS].base + eip;
    if (eip > cs_limit) return enter(decode_block(la));  // gives a block that raises the fault
    code_page = la & ~0xFFFu;
    code_phys = translate(code_page);
    uint32_t phys = code_phys | (la & 0xFFF);
    const Entry& e = table[slot(phys)];
    if (e.phys == phys && e.tag == code_tag && uint64_t(eip) + e.block->bytes <= uint64_t(cs_limit) + 1) return enter(e.block);
    return enter(decode_block(phys));
}

// --- running

void Cpu::fault(const Insn* i, int vector) {
    fault_insn_ = i;
    fault_vector_ = vector;
    _longjmp(jump_, 1);
}

void Cpu::on_fault() {
    if (single != stepping_) set_single(stepping_);  // the fault may have cut exec_one() short
    if (delivering_) {  // a fault while delivering another one
        if (last_vector == EX_DF) {
            delivering_ = false;
            shutdown = halted = true;
            return;
        }
        fault_vector_ = EX_DF;
    } else if (fault_insn_) {
        budget += block->count - (fault_insn_ - block->insns) - 1;  // instructions of the block that did not run
        eip += fault_insn_->off;
    }
    interrupt(fault_vector_, eip);
}

// Real mode: through the vector table. Protected mode arrives in M4.
void Cpu::interrupt(int vector, uint32_t return_eip) {
    delivering_ = interrupted_ = true;
    last_vector = vector;
    uint32_t at = uint32_t(vector) * 4;
    if (at + 3 > idtr.limit) fault(nullptr, EX_DF);
    // The vector is read before the pushes, which matters if the stack overlaps the table.
    uint32_t target = 0;
    for (uint32_t n = 0; n < 4; n++) target |= phys_read(translate(idtr.base + at + n), 1) << (8 * n);
    uint32_t flags = get_eflags(), sp = r[ESP];
    write<uint16_t>(nullptr, SS, sp = (sp - 2) & sp_mask, uint16_t(flags));
    write<uint16_t>(nullptr, SS, sp = (sp - 2) & sp_mask, seg[CS].sel);
    write<uint16_t>(nullptr, SS, sp = (sp - 2) & sp_mask, uint16_t(return_eip));
    r[ESP] = (r[ESP] & ~sp_mask) | sp;
    eflags &= ~(F_IF | F_TF);
    load_seg_real(CS, uint16_t(target >> 16));
    eip = target & 0xFFFF;
    halted = false;
    delivering_ = false;
}

// Runs one instruction even if an event is waiting.
void Cpu::exec_one() {
    set_single(true);
    event = 1;  // makes the instruction return here
    const Insn* i = find_block();
    i->fn(*this, i);
    set_single(stepping_);
}

uint64_t Cpu::run(int64_t instructions) {
    budget = instructions;
    if (_setjmp(jump_)) on_fault();
    while (budget > 0) {
        if (EMU_UNLIKELY(event || irq_line)) {
            event = 0;
            if (inhibit) {
                inhibit = false;
                if (!halted) exec_one();
                event = 1;
                continue;
            }
            if (irq_line && eflags & F_IF) {
                if (int v = irq_ack(); v >= 0) interrupt(v, eip);
                event = 1;
                continue;
            }
            if (eflags & F_TF && !halted) {
                interrupted_ = false;
                exec_one();
                if (!interrupted_) {  // INT n switches tracing off for itself
                    dr[6] |= 1u << 14;
                    interrupt(EX_DB, eip);
                }
                event = 1;
                continue;
            }
        }
        if (halted) break;
        inhibit = false;
        dispatch(*this, nullptr);
    }
    return uint64_t(instructions - budget);
}

uint64_t Cpu::step() {
    stepping_ = true;
    set_single(true);
    const uint64_t n = run(1);
    stepping_ = false;
    set_single(false);
    return n;
}

}  // namespace emu
