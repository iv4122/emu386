#include "cpu.h"

#include "../util/state.h"

#include <algorithm>

namespace emu {
namespace {
constexpr size_t kArenaSize = 8u << 20;
constexpr int kMaxBlock = 32;
}

Cpu::Cpu(Bus& bus, Model m) : model(m), bus_(bus), pages_((bus.ram().size() + 4095) / 4096), arena_(kArenaSize) {
    flush_tlb();
    reset();
}

void Cpu::reset() {
    std::memset(r, 0, sizeof r);
    r[EDX] = model == Model::I386 ? 0x0308 : 0x0422;  // 386DX or 486SX
    f = Flags{};
    eflags = 2;
    cr0 = CR0_ET;
    for (auto& s : seg) s = Segment{};
    seg[CS].sel = 0xF000;
    seg[CS].base = 0xFFFF0000;
    cs_limit = 0xFFFF;
    sp_mask = 0xFFFF;
    eip = 0xFFF0;
    gdtr = ldtr = tss = {};
    ldt_sel = tss_sel = 0;
    idtr = {0, 0x3FF};
    cpl = 0;
    big = halted = shutdown = delivering_ = single = stepping_ = false;
    inhibit = NOTHING;
    missing = nullptr;
    event = 0;
    flush_code();
    flush_tlb();
}

void Cpu::state(StateIo& s) {
    for (int n = 0; n < 8; n++) s.wide(r[n]);
    s.wide(eip, cr0, cr2, cr3, dr, gdtr.base, idtr.base, ldtr.base, tss.base);
    s(gdtr.limit, idtr.limit, ldtr.limit, tss.limit, ldt_sel, tss_sel, tr);
    for (Segment& g : seg) {
        s.wide(g.base);
        s(g.limit, g.sel, g.access, g.rlimit, g.wlimit);
    }
    s(eflags, f.res, f.cv, f.cin, f.ex, sp_mask, cs_limit, model, cpl, big, halted, shutdown, inhibit, irq_line);
    s.check(cpl < 4 && inhibit <= TRAPS);
    if (!s.loading) return;
    event = 1;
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
    for (uint32_t p : code_pages_) {
        release_map(pages_[p]);
        pages_[p] = Page{};
    }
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

// In real mode only the base changes. Limits stay as protected mode left them, and programs rely on that.
void Cpu::load_seg_real(int s, uint16_t sel) {
    seg[s].sel = sel;
    seg[s].base = uint32_t(sel) << 4;
    if (s == CS && seg[CS].access & Segment::CODE) {  // first jump after protected mode: code becomes writable again
        seg[CS].access = uint16_t((seg[CS].access & 0xF000) | Segment().access);
        seg[CS].update();
        cpl = 0;
    }
}

void Cpu::set_cr0(uint32_t value) {
    if (value & CR0_PG) not_built("paging (CR0.PG)");
    const uint32_t writable = model == Model::I386 ? 0xF : CR0_PE | CR0_MP | CR0_EM | CR0_TS | CR0_NE | CR0_WP | CR0_AM | CR0_NW | CR0_CD;
    cr0 = (value & writable) | CR0_ET;
    update_tag();
}

void Cpu::set_a20(bool open) {
    const uint32_t mask = open ? ~0u : ~(1u << 20);
    if (mask == a20_mask) return;
    a20_mask = mask;
    flush_tlb();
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

bool Cpu::allowed(int s, uint32_t off, uint32_t size, bool write) const {
    const Segment& sg = seg[s];
    const int64_t last = int64_t(off) + size - 1;
    if (last <= (write ? sg.wlimit : sg.rlimit)) return true;
    if ((sg.access & (Segment::CODE | Segment::DOWN)) != Segment::DOWN || (write && !(sg.access & Segment::WRITABLE))) return false;
    return off > sg.limit && last <= (sg.access & Segment::BIG ? 0xFFFFFFFFll : 0xFFFFll);
}

uint32_t Cpu::read_slow(const Insn* i, int s, uint32_t off, uint32_t size) {
    if (!allowed(s, off, size, false)) fault(i, s == SS ? EX_SS : EX_GP);
    uint32_t la = seg[s].base + off;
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
    if (!allowed(s, off, size, true)) fault(i, s == SS ? EX_SS : EX_GP);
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
    if (uint8_t* p = bus_.page(phys & ~0xFFFu, true); p && !log_writes && !(page < pages_.size() && pages_[page].map))
        wtlb[(la >> 12) & (kTlbSize - 1)] = {la & ~0xFFFu, reinterpret_cast<uintptr_t>(p) - (la & ~0xFFFu)};
}

void Cpu::phys_write(const Insn* i, uint32_t phys, uint32_t v, uint32_t size) {
    if (log_writes)
        for (uint32_t n = 0; n < size; n++) write_log.push_back(phys + n);
    uint8_t* p = bus_.page(phys & ~0xFFFu, true);
    if (!p) return bus_.mmio_write(phys, v, int(size));
    std::memcpy(p + (phys & 0xFFF), &v, size);
    uint32_t page = phys >> 12;
    if (page < pages_.size() && pages_[page].map) invalidate(i, phys, size);
}

void Cpu::dma_write(uint32_t phys, const void* data, size_t size) {
    auto from = static_cast<const uint8_t*>(data);
    while (size) {
        const uint32_t off = phys & 0xFFF, n = uint32_t(std::min<size_t>(size, 0x1000 - off)), page = phys >> 12;
        if (uint8_t* p = bus_.page(phys & ~0xFFFu, true)) {
            std::memcpy(p + off, from, n);
            if (page < pages_.size() && pages_[page].map) invalidate(nullptr, phys, n);
        }
        phys += n;
        from += n;
        size -= n;
    }
}

void Cpu::release_map(Page& pg) {
    if (!pg.map) return;
    *pg.map = CodeMap{};
    free_maps_.push_back(pg.map);
    pg.map = nullptr;
}

// A write hit a page with decoded code: drop the blocks it touched.
void Cpu::invalidate(const Insn* i, uint32_t phys, uint32_t size) {
    Page& pg = pages_[phys >> 12];
    const uint32_t first = phys & 0xFFF, last = first + size - 1;
    uint64_t hit = 0;
    for (uint32_t n = first; n <= last; n = (n | 63) + 1) {
        uint64_t& word = pg.map->bits[n >> 6];
        const uint64_t mask = map_bits(n, std::min(last, n | 63));
        hit |= word & mask;
        word &= ~mask;  // no block will contain these bytes. The rest of the dropped blocks stays marked, which is harmless
    }
    if (!hit) return;
    for (Block *b = pg.blocks, *next; b; b = next) {
        next = b->next_in_page;
        const uint32_t from = b->phys & 0xFFF, to = from + b->bytes - 1;
        if (from > last || to < first) continue;
        table[slot(b->phys)] = Entry{1, 0, nullptr};
        // The running block changed itself: leave it after this instruction.
        if (b == block && i && i + 1 < b->insns + b->count) const_cast<Insn*>(i)[1].fn = handler_resync();
        b->unlink();
    }
    if (!pg.blocks) release_map(pg);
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
    *b = Block{phys, 0, 0, nullptr, nullptr, {}};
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
    if (!pg.map) {
        if (free_maps_.empty()) {
            maps_.push_back(std::make_unique<CodeMap>());
            free_maps_.push_back(maps_.back().get());
        }
        pg.map = free_maps_.back();
        free_maps_.pop_back();
        if (!pg.listed) code_pages_.push_back(page);
        pg.listed = true;
        // From now on writes to this page must be noticed.
        uint8_t* host = bus_.page(phys & ~0xFFFu, true);
        for (auto& t : wtlb)
            if (t.tag != Tlb::kEmpty && reinterpret_cast<uint8_t*>(t.tag + t.addend) == host) t.tag = Tlb::kEmpty;
    }
    const uint32_t first = phys & 0xFFF, end = first + b->bytes - 1;
    for (uint32_t k = first; k <= end; k = (k | 63) + 1) pg.map->bits[k >> 6] |= map_bits(k, std::min(end, k | 63));
    Entry& e = table[slot(phys)];
    if (e.block && e.tag >> 3 == generation) e.block->unlink();  // pushed out of the table, so nobody can find it any more
    e = Entry{phys, code_tag, b};
    b->next_in_page = pg.blocks;
    b->link_to_this = &pg.blocks;
    if (b->next_in_page) b->next_in_page->link_to_this = &b->next_in_page;
    pg.blocks = b;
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

void Cpu::fault(const Insn* i, int vector, uint32_t error) {
    fault_insn_ = i;
    fault_vector_ = vector;
    fault_error_ = error;
    _longjmp(jump_, 1);
}

void Cpu::not_built(const char* what) {
    missing = what;
    shutdown = halted = true;
    _longjmp(jump_, 2);
}

void Cpu::on_fault() {
    if (single != stepping_) set_single(stepping_);  // the fault may have cut exec_one() short
    int vector = fault_vector_;
    uint32_t error = fault_error_;
    if (delivering_) {  // a fault while delivering something else
        const int first = delivering_exception_;
        delivering_ = false;
        if (first == EX_DF) {
            shutdown = halted = true;
            return;
        }
        auto serious = [](int v) { return v == EX_DE || (v >= EX_TS && v <= EX_GP); };
        if (!protected_mode() || (serious(first) && serious(vector)) || (first == EX_PF && (serious(vector) || vector == EX_PF))) {
            vector = EX_DF;
            error = 0;
        }
    } else if (fault_insn_) {
        budget += block->count - (fault_insn_ - block->insns) - 1;  // instructions of the block that did not run
        eip += fault_insn_->off;
    }
    const bool has_error = vector == EX_DF || (vector >= EX_TS && vector <= EX_PF);
    delivering_exception_ = vector;
    interrupt(vector, eip, nullptr, has_error ? int64_t(error) : -1);
    delivering_exception_ = -1;
}

void Cpu::interrupt(int vector, uint32_t return_eip, const Insn* i, int64_t error) {
    delivering_ = !i;
    interrupted_ = true;
    last_vector = vector;
    if (protected_mode()) {
        interrupt_protected(vector, return_eip, i, error);
    } else {
        uint32_t at = uint32_t(vector) * 4;
        if (at + 3 > idtr.limit) fault(i, EX_DF);
        // The vector is read before the pushes, which matters if the stack overlaps the table.
        uint32_t target = 0;
        for (uint32_t n = 0; n < 4; n++) target |= phys_read(translate(idtr.base + at + n), 1) << (8 * n);
        uint32_t flags = get_eflags(), sp = r[ESP];
        write<uint16_t>(i, SS, sp = (sp - 2) & sp_mask, uint16_t(flags));
        write<uint16_t>(i, SS, sp = (sp - 2) & sp_mask, seg[CS].sel);
        write<uint16_t>(i, SS, sp = (sp - 2) & sp_mask, uint16_t(return_eip));
        r[ESP] = (r[ESP] & ~sp_mask) | sp;
        eflags &= ~(F_IF | F_TF | F_AC);
        load_seg_real(CS, uint16_t(target >> 16));
        eip = target & 0xFFFF;
    }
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
    if (_setjmp(jump_) == 1) on_fault();  // 2: not_built(), stops below because of `shutdown`
    while (budget > 0 && !shutdown) {
        if (EMU_UNLIKELY(event || irq_line)) {
            if (stop_) {
                stop_ = false;
                event = 1;  // the next run() looks at the rest
                break;
            }
            event = 0;
            const bool inhibited = inhibit != NOTHING;
            inhibit = NOTHING;
            if (!inhibited && irq_line && eflags & F_IF) {
                if (int v = irq_ack(); v >= 0) interrupt(v, eip);
                event = 1;
                continue;
            }
            if (eflags & F_TF && !halted) {
                interrupted_ = false;
                exec_one();
                if (!interrupted_ && inhibit != TRAPS) {  // INT n switches tracing off for itself
                    dr[6] |= 1u << 14;
                    interrupt(EX_DB, eip);
                }
                event = 1;
                continue;
            }
            if (inhibited && !halted) {
                exec_one();
                event = 1;
                continue;
            }
        }
        if (halted) break;
        inhibit = NOTHING;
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
