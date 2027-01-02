#include "cpu.h"

#include "../util/state.h"

#include <algorithm>

namespace emu {
namespace {
constexpr int kMaxBlock = 32;
enum : uint32_t { PAGE_PRESENT = 1, PAGE_WRITABLE = 2, PAGE_USER = 4, PAGE_ACCESSED = 0x20, PAGE_DIRTY = 0x40, PAGE_LARGE = 0x80, PAGE_GLOBAL = 0x100 };
enum : uint32_t { DR6_BD = 1u << 13, DR6_BS = 1u << 14 };
}

Cpu::Cpu(Bus& bus, Model m) : model(m), bus_(bus), pages_((bus.ram().size() + 4095) / 4096) {
    tlb = &tlbs_[SYSTEM];
    flush_tlb();
    reset();
    const char* const after = std::getenv("EMU386_JIT");
    use_jit(after ? uint32_t(std::atoi(after)) : kCompileAfter);
}

void Cpu::reset() {
    std::memset(r, 0, sizeof r);
    r[EDX] = signature();
    f = Flags{};
    eflags = 2;
    cr0 = model == Model::I386 ? CR0_ET : CR0_ET | CR0_CD | CR0_NW;
    cr2 = cr3 = cr4 = 0;
    std::memset(dr, 0, sizeof dr);
    dr[6] = 0xFFFF0FF0;
    set_dr(7, 0);
    fpu.reset();
    msr_tr12 = msr_events = 0;
    tsc_offset = counter[0] = counter[1] = 0;
    for (Xmm& x : xmm) x = Xmm{};
    mxcsr = 0x1F80;
    std::memset(directory, 0, sizeof directory);
    reset_msrs();
    for (auto& s : seg) s = Segment{};
    seg[CS].sel = 0xF000;
    seg[CS].base = 0xFFFF0000;
    cs_limit = 0xFFFF;
    sp_mask = 0xFFFF;
    eip = 0xFFF0;
    gdtr = ldtr = tss = {};
    ldt_sel = tss_sel = 0;
    tss32 = true;
    idtr = {0, 0x3FF};
    cpl = 0;
    big = halted = shutdown = delivering_ = single = stepping_ = false;
    inhibit = NOTHING;
    event = 0;
    update_mode();
    flush_code();
    flush_tlb();
}

void Cpu::state(StateIo& s) {
    for (int n = 0; n < 8; n++) s.wide(r[n]);
    s.wide(eip, cr0, cr2, cr3, dr, gdtr.base, idtr.base, ldtr.base, tss.base);
    s(gdtr.limit, idtr.limit, ldtr.limit, tss.limit, ldt_sel, tss_sel, tr);
    for (Segment& g : seg) {
        s.wide(g.base);
        s(g.limit, g.sel, g.access);
        uint64_t unused[2];
        if (s.loading && s.version < 3) s(unused);
        if (s.loading) g.update();
    }
    s(eflags, f.res, f.cv, f.cin, f.ex, sp_mask, cs_limit, model, cpl, big, halted, shutdown, inhibit, irq_line);
    s.check(cpl < 4 && inhibit <= TRAPS);
    if (!s.loading || s.version >= 2) {
        s.wide(cr4);
        s(tss32, msr_tr12, msr_events, tsc_offset, counter);
        fpu.state(s);
    }
    if (model >= Model::PentiumIII) {  // came with version 4
        for (Xmm& x : xmm) s(x.d);
        s(mxcsr, directory, msr);
    }
    if (!s.loading) return;
    set_dr(7, dr[7]);
    update_mode();
    event = 1;
    flush_code();
    flush_tlb();
}

void Cpu::flush_tlb(bool keep_global) {
    tlbs_[SYSTEM].clear(keep_global);
    tlbs_[USER].clear(keep_global);
    if (!keep_global) std::memset(large_, 0, sizeof large_);
    for (uint32_t w = 0; w < CodePage::kCount / 64; w++) {
        uint64_t gone = code_used[w] & ~(keep_global ? code_global[w] : 0);
        code_used[w] &= ~gone;
        for (; gone; gone &= gone - 1) code_tlb[w * 64 + uint32_t(__builtin_ctzll(gone))].key = 0;
    }
    std::memset(devices_, 0xFF, sizeof devices_);
    code_page = 1;
    new_epoch();
    update_tag();
}

void Cpu::forget_memory(const uint8_t* memory, size_t size, bool reads) {
    for (int set : {SYSTEM, USER})
        for (Tlb* side : {tlbs_[set].write, reads ? tlbs_[set].read : nullptr})
            for (uint32_t n = 0; side && n < TlbSet::kSize; n++)
                if (side[n].tag != Tlb::kEmpty && (uintptr_t(side[n].tag) << 12) + side[n].addend - reinterpret_cast<uintptr_t>(memory) < size) side[n].tag = Tlb::kEmpty;
}
void Cpu::forget_devices() { std::memset(devices_, 0xFF, sizeof devices_); }

void Cpu::flush_page(uint32_t la) {
    const bool large = large_[la >> 27] >> (la >> 22 & 31) & 1;
    const uint32_t keep = large ? 0xFFC00000 >> 12 : 0xFFFFF;  // of a large page, any part may be cached
    for (TlbSet& set : tlbs_) {
        for (GuardedTlb& t : set.guarded) if (!((t.tag ^ la >> 12) & keep)) t.tag = Tlb::kEmpty;
        for (Tlb* side : {set.read, set.write})
            for (uint32_t n = large ? 0 : la >> 12 & (TlbSet::kSize - 1), end = large ? TlbSet::kSize : n + 1; n < end; n++)
                if (!((side[n].tag ^ la >> 12) & keep)) side[n].tag = Tlb::kEmpty;
    }
    if (CodePage& p = code_tlb[CodePage::slot(la)]; !large && p.key >> 12 == la >> 12) p.key = 0;
    if (large) for (CodePage& p : code_tlb) if (!((p.key ^ la) >> 12 & keep)) p.key = 0;
    std::memset(devices_, 0xFF, sizeof devices_);
    code_page = 1;
    new_epoch();
    update_tag();
}

void Cpu::flush_code() {
    generation++;
    new_epoch();
    update_tag();
    for (uint32_t p : code_pages_) {
        release_map(pages_[p]);
        pages_[p] = CodePages{};
    }
    code_pages_.clear();
    if (jit) jit->flush();
    arena_used_ = 0;
    block = nullptr;
    code_page = 1;  // compiled code that is running has to leave
}

void Cpu::set_eflags(uint32_t value, uint32_t mask) {
    const uint32_t old = eflags, v = (get_eflags() & ~mask) | (value & mask);
    f.set(v);
    eflags = (v & ~F_ARITH) | 2;
    if (!watching_ && !code_breaks_) eflags &= ~F_RF;  // it only matters to breakpoints
    else if (eflags & F_RF) event = 1;                 // and only to the next instruction
    if ((old ^ eflags) & F_AC) update_mode();
    if (eflags & F_TF || (irq_line && eflags & F_IF)) event = 1;
}

// In real mode only the base changes. Limits stay as protected mode left them, and programs rely on that.
void Cpu::load_seg_real(int s, uint16_t sel) {
    seg[s].sel = sel;
    seg[s].base = uint32_t(sel) << 4;
    if (s == CS && seg[CS].access & Segment::CODE) {  // first jump after protected mode: code becomes writable again
        seg[CS].access = uint16_t((seg[CS].access & 0xF000) | Segment().access);
        seg[CS].update();
    }
    update_tag();
}

uint32_t Cpu::signature() const { return model == Model::I386 ? 0x0308 : model == Model::I486 ? 0x0422 : model == Model::Pentium ? 0x052C : 0x0686; }

void Cpu::update_mode() {
    prot = cr0 & CR0_PE && !v86();
    TlbSet* const wanted = &tlbs_[cpl != 3 ? SYSTEM : cr0 & CR0_AM && eflags & F_AC ? EMPTY : USER];
    if (tlb != wanted) code_page = 1;  // the page of the running code may not be allowed any more
    tlb = wanted;
    update_tag();
}

void Cpu::set_cr0(const Insn* i, uint32_t value) {
    if (value & CR0_PG && !(value & CR0_PE)) fault(i, EX_GP);
    if (model != Model::I386 && value & CR0_NW && !(value & CR0_CD)) fault(i, EX_GP);
    const uint32_t old = cr0;
    if (value & CR0_PG && !(old & CR0_PG) && cr4 & CR4_PAE && !read_directories(cr3, directory)) fault(i, EX_GP);
    const uint32_t writable = model == Model::I386 ? 0xF : CR0_PE | CR0_MP | CR0_EM | CR0_TS | CR0_NE | CR0_WP | CR0_AM | CR0_NW | CR0_CD;
    cr0 = (value & (writable | CR0_PG)) | CR0_ET;
    if ((old ^ cr0) & (CR0_PG | CR0_PE | CR0_WP)) flush_tlb();
    update_mode();
}

void Cpu::set_cr4(const Insn* i, uint32_t value) {
    const uint32_t known = CR4_TSD | CR4_DE | CR4_PSE | CR4_MCE | (model >= Model::PentiumIII ? CR4_PAE | CR4_PGE | CR4_PCE | CR4_OSFXSR | CR4_OSXMMEXCPT : 0);
    if (value & ~known) fault(i, EX_GP);
    const uint32_t changed = value ^ cr4, paging = CR4_PSE | CR4_PAE | CR4_PGE;
    if (changed & paging && value & CR4_PAE && cr0 & CR0_PG && !read_directories(cr3, directory)) fault(i, EX_GP);
    cr4 = value;
    if (changed & paging || model < Model::PentiumIII) flush_tlb();
}

void Cpu::set_cr3(const Insn* i, uint32_t value) {
    if (cr4 & CR4_PAE && cr0 & CR0_PG && !read_directories(value, directory)) fault(i, EX_GP);
    cr3 = value;
    flush_tlb(cr4 & CR4_PGE);
}

// The first level of the tables with large physical addresses. False: an entry has bits that it must not have.
bool Cpu::read_directories(uint32_t at, uint64_t (&to)[4]) {
    uint64_t v[4];
    for (uint32_t n = 0; n < 4; n++) {
        const uint32_t phys = ((at & ~31u) + n * 8) & a20_mask;
        v[n] = phys_read(phys, 4) | uint64_t(phys_read(phys + 4, 4)) << 32;
        if (v[n] & PAGE_PRESENT && v[n] & 0xFFFFFFFF000001E6) return false;
    }
    std::memcpy(to, v, sizeof v);
    return true;
}

// Windows XP's product activation keeps breakpoints on code where there is none, and the kernel loads the registers anew with every
// system call. So this has to be quick, and the program must run at full speed everywhere else.
void Cpu::set_dr(int n, uint32_t value) {
    dr[n] = n == 7 ? (value & 0xFFFF23FF) | 0x400 : n == 6 ? (value & 0xE00F) | 0xFFFF0FF0 : value;
    if (n == 6) return;
    const bool before = data_breaks_;
    data_breaks_ = code_breaks_ = false;
    for (int k = 0; k < 4; k++)
        if (dr[7] >> (2 * k) & 3) (dr[7] >> (16 + 4 * k) & 3 || always_step ? data_breaks_ : code_breaks_) = true;
    if (data_breaks_) code_breaks_ = false;
    watching_ = data_breaks_;  // near the others, run() switches it on
    if (data_breaks_ != before) flush_tlb();
    if (code_breaks_) forget_break_pages();
    if (watching_ || code_breaks_) event = 1;
}

bool Cpu::code_break_in_page(uint32_t la) const {
    for (int n = 0; n < 4; n++)
        if (dr[7] >> (2 * n) & 3 && !(dr[7] >> (16 + 4 * n) & 3) && !((dr[n] ^ la) >> 12)) return true;
    return false;
}

// Then find_block() sees when the program enters one of them.
void Cpu::forget_break_pages() {
    bool known = false;
    for (int n = 0; n < 4; n++) {
        CodePage& p = code_tlb[CodePage::slot(dr[n])];
        if (!p.key || (p.key ^ dr[n]) >> 12 || !code_break_in_page(dr[n])) continue;
        p.key = 0;
        known = true;
    }
    if (!known) return;
    code_page = 1;
    new_epoch();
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

// --- paging

bool Cpu::walk(uint32_t la, bool write, bool user, uint32_t& phys, uint32_t& error) {
    walked_global_ = false;
    if (!(cr0 & CR0_PG)) { phys = la & a20_mask; return true; }
    if (cr4 & CR4_PAE) return walk_wide(la, write, user, phys, error);
    error = (write ? 2 : 0) | (user ? 4 : 0);
    auto denied = [&](uint32_t rights) {
        if (user && !(rights & PAGE_USER)) return true;
        return write && !(rights & PAGE_WRITABLE) && (user || cr0 & CR0_WP);
    };
    const uint32_t touched = PAGE_ACCESSED | (write ? PAGE_DIRTY : 0);
    const uint32_t at = ((cr3 & ~0xFFFu) | (la >> 20 & 0xFFC)) & a20_mask, pde = phys_read(at, 4);
    if (!(pde & PAGE_PRESENT)) return false;
    if (pde & PAGE_LARGE && cr4 & CR4_PSE) {
        if (pde & 0x3FE000) { error |= 9; return false; }  // reserved bits
        if (denied(pde)) { error |= 1; return false; }
        if ((pde & touched) != touched) phys_write(nullptr, at, pde | touched, 4);
        large_[la >> 27] |= 1u << (la >> 22 & 31);
        walked_global_ = pde & PAGE_GLOBAL && cr4 & CR4_PGE;
        phys = ((pde & 0xFFC00000) | (la & 0x3FFFFF)) & a20_mask;
        return true;
    }
    const uint32_t table = ((pde & ~0xFFFu) | (la >> 10 & 0xFFC)) & a20_mask, pte = phys_read(table, 4);
    if (!(pte & PAGE_PRESENT)) return false;
    if (denied(pde & pte)) { error |= 1; return false; }
    if (!(pde & PAGE_ACCESSED)) phys_write(nullptr, at, pde | PAGE_ACCESSED, 4);
    if ((pte & touched) != touched) phys_write(nullptr, table, pte | touched, 4);
    walked_global_ = pte & PAGE_GLOBAL && cr4 & CR4_PGE;
    phys = ((pte & ~0xFFFu) | (la & 0xFFF)) & a20_mask;
    return true;
}

// Entries have 64 bits, and large pages 2 MB. Memory above 4 GB does not exist here: such an address counts as a wrong entry.
bool Cpu::walk_wide(uint32_t la, bool write, bool user, uint32_t& phys, uint32_t& error) {
    error = (write ? 2 : 0) | (user ? 4 : 0);
    auto denied = [&](uint32_t rights) {
        if (user && !(rights & PAGE_USER)) return true;
        return write && !(rights & PAGE_WRITABLE) && (user || cr0 & CR0_WP);
    };
    const uint32_t touched = PAGE_ACCESSED | (write ? PAGE_DIRTY : 0), first = uint32_t(directory[la >> 30]);
    if (!(first & PAGE_PRESENT)) return false;
    const uint32_t at = ((first & ~0xFFFu) | (la >> 18 & 0xFF8)) & a20_mask, pde = phys_read(at, 4);
    if (!(pde & PAGE_PRESENT)) return false;
    if (phys_read(at + 4, 4) || (pde & PAGE_LARGE && pde & 0x1FE000)) { error |= 9; return false; }
    if (pde & PAGE_LARGE) {
        if (denied(pde)) { error |= 1; return false; }
        if ((pde & touched) != touched) phys_write(nullptr, at, pde | touched, 4);
        large_[la >> 27] |= 1u << (la >> 22 & 31);
        walked_global_ = pde & PAGE_GLOBAL && cr4 & CR4_PGE;
        phys = ((pde & 0xFFE00000) | (la & 0x1FFFFF)) & a20_mask;
        return true;
    }
    const uint32_t table = ((pde & ~0xFFFu) | (la >> 9 & 0xFF8)) & a20_mask, pte = phys_read(table, 4);
    if (!(pte & PAGE_PRESENT)) return false;
    if (phys_read(table + 4, 4)) { error |= 9; return false; }
    if (denied(pde & pte)) { error |= 1; return false; }
    if (!(pde & PAGE_ACCESSED)) phys_write(nullptr, at, pde | PAGE_ACCESSED, 4);
    if ((pte & touched) != touched) phys_write(nullptr, table, pte | touched, 4);
    walked_global_ = pte & PAGE_GLOBAL && cr4 & CR4_PGE;
    phys = ((pte & ~0xFFFu) | (la & 0xFFF)) & a20_mask;
    return true;
}

uint32_t Cpu::translate(const Insn* i, uint32_t la, bool write, bool user) {
    uint32_t phys = 0, error = 0;
    if (!walk(la, write, user, phys, error)) page_fault(i, la, error);
    return phys;
}

Cpu::Place Cpu::locate(const Insn* i, uint32_t la, uint32_t size, bool write, bool user) {
    Place p{translate(i, la, write, user), 0, size, false};
    p.global = walked_global_;
    if ((la & 0xFFF) + size > 0x1000) {
        p.head = 0x1000 - (la & 0xFFF);
        p.second = translate(i, la + p.head, write, user);
    }
    return p;
}

uint32_t Cpu::read_place(const Place& p, uint32_t size) {
    if (p.head == size) return phys_read(p.first, size);
    uint32_t v = 0;
    for (uint32_t n = 0; n < size; n++) v |= phys_read(n < p.head ? p.first + n : p.second + n - p.head, 1) << (8 * n);
    return v;
}

void Cpu::write_place(const Insn* i, const Place& p, uint32_t v, uint32_t size) {
    if (p.head == size) return phys_write(i, p.first, v, size);
    for (uint32_t n = 0; n < size; n++) phys_write(i, n < p.head ? p.first + n : p.second + n - p.head, v >> (8 * n) & 0xFF, 1);
}

// Remembers a translation. For writes only after a page walk for writing, so that the dirty bit is set.
void Cpu::fill(TlbSet& set, uint32_t la, uint32_t phys, bool write, bool global) {
    if (watching_ || &set == &tlbs_[EMPTY] || (write && log_writes)) return;
    uint8_t* const p = bus_.page(phys & ~0xFFFu, write);
    if (!p) return;
    const uintptr_t addend = reinterpret_cast<uintptr_t>(p) - (la & ~0xFFFu);
    if (write && phys >> 12 < pages_.size() && pages_[phys >> 12].map) set.put_guarded(la, addend, &pages_[phys >> 12], global);
    else set.put(write, la, addend, global);
}

uintptr_t Cpu::refill(Cpu& c, uint32_t la, uint32_t size, uint32_t write) {
    const uint32_t tag = la >> 12;
    uint32_t& device = c.devices_[tag % 16];
    if (device == tag || (la + size - 1) >> 12 != tag || c.watching_ || c.tlb == &c.tlbs_[EMPTY] || (write && c.log_writes)) return 0;
    uint32_t phys = 0, error = 0;
    if (!c.walk(la, write, c.cpl == 3, phys, error)) return 0;
    uint8_t* const p = c.bus_.page(phys & ~0xFFFu, write);
    if (!p) { device = tag; return 0; }
    const uintptr_t addend = reinterpret_cast<uintptr_t>(p) - (la & ~0xFFFu);
    if (const CodePages* page = write && phys >> 12 < c.pages_.size() ? &c.pages_[phys >> 12] : nullptr; page && page->map) {
        const uint32_t first = phys & 0xFFF, last = first + size - 1;
        if (page->map->bits[first >> 6] & map_bits(first, std::min(last, first | 63))) return 0;
        if (last > (first | 63) && page->map->bits[last >> 6] & map_bits(last & ~63u, last)) return 0;
        c.tlb->put_guarded(la, addend, page, c.walked_global_);
    } else {
        c.tlb->put(write, la, addend, c.walked_global_);
    }
    return addend;
}

uint32_t Cpu::read_linear(const Insn* i, uint32_t la, uint32_t size) {
    const Tlb& t = tlbs_[SYSTEM].read[(la >> 12) & (TlbSet::kSize - 1)];
    if (EMU_LIKELY(t.has(la, size))) {
        uint32_t v = 0;
        std::memcpy(&v, reinterpret_cast<const void*>(la + t.addend), size);
        return v;
    }
    const Place p = locate(i, la, size, false, false);
    fill(tlbs_[SYSTEM], la, p.first, false, p.global);
    return read_place(p, size);
}

void Cpu::write_linear(const Insn* i, uint32_t la, uint32_t v, uint32_t size, bool user) {
    TlbSet& set = tlbs_[user ? USER : SYSTEM];
    const Tlb& t = set.write[(la >> 12) & (TlbSet::kSize - 1)];
    if (EMU_LIKELY(t.has(la, size))) {
        std::memcpy(reinterpret_cast<void*>(la + t.addend), &v, size);
        return;
    }
    if (uint8_t* p = set.find_guarded(la, size)) { std::memcpy(p, &v, size); return; }
    const Place p = locate(i, la, size, true, user);
    write_place(i, p, v, size);
    fill(set, la, p.first, true, p.global);
}

// --- memory as instructions see it, slow path

bool Cpu::allowed(const Segment& sg, uint32_t off, uint32_t size, bool write) {
    const uint64_t last = uint64_t(off) + size - 1;
    const bool code = sg.access & Segment::CODE;
    if (!(sg.access & Segment::NORMAL) || (write ? code || !(sg.access & Segment::WRITABLE) : code && !(sg.access & Segment::READABLE))) return false;
    if (code || !(sg.access & Segment::DOWN)) return last <= sg.limit;
    return off > sg.limit && last <= (sg.access & Segment::BIG ? 0xFFFFFFFF : 0xFFFF);
}

Cpu::Place Cpu::operand(const Insn* i, int s, uint32_t off, uint32_t size, bool write) {
    if (!allowed(seg[s], off, size, write)) fault(i, s == SS ? EX_SS : EX_GP);
    const uint32_t la = seg[s].base + off;
    if (la & (size - 1) && size <= 4 && cpl == 3 && cr0 & CR0_AM && eflags & F_AC) fault(i, EX_AC);
    if (watching_) watch(la, size, write);
    return locate(i, la, size, write, cpl == 3);
}

uint32_t Cpu::read_slow(const Insn* i, int s, uint32_t off, uint32_t size) {
    const Place p = operand(i, s, off, size, false);
    fill(*tlb, seg[s].base + off, p.first, false, p.global);
    return read_place(p, size);
}

void Cpu::check_write(const Insn* i, int s, uint32_t off, uint32_t size) { operand(i, s, off, size, true); }

void Cpu::write_slow(const Insn* i, int s, uint32_t off, uint32_t v, uint32_t size) {
    const Place p = operand(i, s, off, size, true);
    write_place(i, p, v, size);
    fill(*tlb, seg[s].base + off, p.first, true, p.global);
}

void Cpu::read_parts(const Insn* i, int s, uint32_t off, void* to, uint32_t size) {
    if (!allowed(seg[s], off, size, false)) fault(i, s == SS ? EX_SS : EX_GP);
    for (uint32_t n = 0; n < size; n += 4) {
        const uint32_t v = read<uint32_t>(i, s, off + n);
        std::memcpy(static_cast<char*>(to) + n, &v, 4);
    }
}

void Cpu::write_parts(const Insn* i, int s, uint32_t off, const void* from, uint32_t size) {
    check_write(i, s, off, size);
    for (uint32_t n = 0; n < size; n += 4) {
        uint32_t v;
        std::memcpy(&v, static_cast<const char*>(from) + n, 4);
        write<uint32_t>(i, s, off + n, v);
    }
}

// --- breakpoints of the debug registers

// If an enabled breakpoint hits, DR6 also gets the others that would.
void Cpu::watch(uint32_t la, uint32_t size, bool write) {
    uint32_t hits = 0, enabled = 0;
    for (int n = 0; n < 4; n++) {
        const uint32_t type = dr[7] >> (16 + 4 * n) & 3, length = dr[7] >> (18 + 4 * n) & 3, bytes = length == 2 ? 8 : length + 1;
        if (!(type == 3 || (type == 1 && write))) continue;
        const uint32_t from = dr[n] & ~(bytes - 1);
        if (la - from >= bytes && from - la >= size) continue;
        hits |= 1u << n;
        if (dr[7] >> (2 * n) & 3) enabled |= 1u << n;
    }
    if (enabled) watch_hits_ |= hits;
}

uint32_t Cpu::code_breakpoints(uint32_t la) const {
    uint32_t hits = 0, enabled = 0;
    for (int n = 0; n < 4; n++) {
        if (dr[7] >> (16 + 4 * n) & 3 || dr[n] != la) continue;
        hits |= 1u << n;
        if (dr[7] >> (2 * n) & 3) enabled |= 1u << n;
    }
    return enabled ? hits : 0;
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

void Cpu::release_map(CodePages& pg) {
    if (!pg.map) return;
    *pg.map = CodeMap{};
    free_maps_.push_back(pg.map);
    pg.map = nullptr;
}

void Cpu::forget(Block& b) {
    b.unlink();
    if (jit) jit->drop(b);
}

// A write hit a page with decoded code: drop the blocks it touched.
void Cpu::invalidate(const Insn* i, uint32_t phys, uint32_t size) {
    CodePages& pg = pages_[phys >> 12];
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
        if (Entry* e = find_entry(b->phys, b->tag)) *e = Entry{1, 0, 0, 0};
        // The running block changed itself: leave it after this instruction.
        if (b == block && i && i + 1 < b->insns + b->count) const_cast<Insn*>(i)[1].fn = handler_resync();
        forget(*b);
    }
    if (!pg.blocks) release_map(pg);
}

// --- decoding

int Cpu::fetch(uint32_t at, uint8_t& out) {
    if (at > cs_limit) return EX_GP;
    const uint32_t la = seg[CS].base + at;
    if ((la & ~0xFFFu) == code_page) {  // must come from the same place as the address that the block is stored under
        out = code_host_ ? code_host_[la & 0xFFF] : uint8_t(phys_read(code_phys | (la & 0xFFF), 1));
        return -1;
    }
    const Tlb& t = tlb->read[(la >> 12) & (TlbSet::kSize - 1)];
    if (EMU_LIKELY(t.has(la, 1))) { out = *reinterpret_cast<uint8_t*>(la + t.addend); return -1; }
    uint32_t phys = 0;
    if (!walk(la, false, cpl == 3, phys, fetch_error)) { fetch_address = la; return EX_PF; }
    fill(*tlb, la, phys, false, walked_global_);
    out = uint8_t(phys_read(phys, 1));
    return -1;
}

Block* Cpu::decode_block(uint32_t phys) {
    constexpr size_t kLargest = sizeof(Block) + sizeof(Insn) * (kMaxBlock + 1);
    if (arena_used_ + kLargest > kArenaSize) flush_code();
    Block* b = reinterpret_cast<Block*>(&arena_[arena_used_]);
    *b = Block{phys, code_tag, 0, 0, 0, nullptr, nullptr, nullptr, jit ? jit->not_compiled() : nullptr, nullptr, {}};
    code_host_ = code_page != 1 ? bus_.page(code_phys, false) : nullptr;
    const uint32_t room = 0x1000 - ((seg[CS].base + eip) & 0xFFF);  // bytes left in this page
    Crossing& crossing = crossing_[(phys >> 12 ^ phys) % 32];
    if (room < 15 && crossing.phys == phys && crossing.tag == code_tag) {  // 15: the longest instruction
        Block* const known = reinterpret_cast<Block*>(crossing.block);
        int k = 0;
        for (uint8_t byte = 0; k < known->bytes && fetch(eip + uint32_t(k), byte) < 0 && byte == crossing.bytes[k]; k++) {}
        if (k == known->bytes) return known;
    }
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
            in.disp = fetch_address;
            in.imm2 = uint16_t(fetch_error);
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
    b->first = b->insns[0].fn;
    if (!ends) {
        Insn in{};
        in.fn = handler_resync();
        in.off = b->bytes;
        b->insns[n] = in;
    }
    uint32_t page = phys >> 12;
    if (!cacheable || page >= pages_.size() || !bus_.keeps_code(phys)) {  // not linked and arena not advanced: valid until the next decode
        if (n == 1 && b->bytes > room && b->bytes <= 15 && b->first != handler_fault()) {
            int k = 0;
            while (k < b->bytes && fetch(eip + uint32_t(k), crossing.bytes[k]) < 0) k++;
            crossing.phys = phys;
            crossing.tag = k == b->bytes ? code_tag : 0;
            std::memcpy(crossing.block, static_cast<void*>(b), sizeof crossing.block);
        }
        return b;
    }

    arena_used_ += (sizeof(Block) + sizeof(Insn) * size_t(n + 1) + 63) & ~size_t(63);
    CodePages& pg = pages_[page];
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
        for (TlbSet& set : tlbs_)
            for (Tlb& t : set.write)
                if (t.tag != Tlb::kEmpty && reinterpret_cast<uint8_t*>((t.tag << 12) + t.addend) == host) t.tag = Tlb::kEmpty;
    }
    const uint32_t first = phys & 0xFFF, end = first + b->bytes - 1;
    for (uint32_t k = first; k <= end; k = (k | 63) + 1) pg.map->bits[k >> 6] |= map_bits(k, std::min(end, k | 63));
    // The new one gets the first place. What was there moves to the second, and what was there is forgotten
    Entry *e = &table[slot(phys, code_tag)], *other = &table[slot(phys, code_tag) ^ 1];
    const auto in_use = [&](const Entry& x) { return x.tag / GENERATION == code_tag / GENERATION; };
    if (Entry* same = find_entry(phys, code_tag)) {
        forget(*block_of(*same));
        e = same;
    } else if (in_use(*e)) {
        if (in_use(*other)) forget(*block_of(*other));
        *other = *e;
    }
    *e = Entry{phys, code_tag, uint32_t(size_t(reinterpret_cast<uint8_t*>(b) - &arena_[0]) / 64), 0};
    if (jit) b->insns[0].fn = count_runs;
    b->next_in_page = pg.blocks;
    b->link_to_this = &pg.blocks;
    if (b->next_in_page) b->next_in_page->link_to_this = &b->next_in_page;
    pg.blocks = b;
    return b;
}

// Stands before the first instruction of a block until it is worth compiling.
void Cpu::count_runs(Cpu& c, const Insn* i) {
    Block& b = *c.block;
    if (++b.runs >= c.jit->after && !c.jit->full()) {
        if (c.jit->compile(b)) {
            if (Entry* e = c.find_entry(b.phys, b.tag); e && c.block_of(*e) == &b) e->code = c.jit->place(b);
            [[clang::musttail]] return i->fn(c, i);
        }
    }
    [[clang::musttail]] return b.first(c, i);
}

bool Cpu::use_jit(uint32_t after) {
    flush_code();
    if (!after) jit.reset();
    else if (!jit) jit = Jit::create(*this);
    if (jit) jit->after = after;
    return jit != nullptr;
}

const Insn* Cpu::find_block() {
    if (EMU_UNLIKELY(jit && jit->full())) flush_code();  // no block is running now
    uint32_t la = seg[CS].base + eip;
    if (eip > cs_limit) return enter(decode_block(la));  // gives a block that raises the fault
    const uint32_t page = la & ~0xFFFu, key = page | CodePage::VALID | (cpl == 3 ? CodePage::USER : 0);
    CodePage& known = code_tlb[CodePage::slot(la)];
    if (known.key != key) {
        if (EMU_UNLIKELY(code_breaks_ && !watching_) && code_break_in_page(la)) {
            event = 1;
            return nullptr;
        }
        const uint32_t phys = translate(nullptr, la, false, cpl == 3) & ~0xFFFu;
        if (known.key) {  // compiled code must not know more pages than this table, so that it does the same as the interpreter
            new_epoch();
            update_tag();
        }
        if (known.last != key || known.phys != phys) known.since = epoch_ * GENERATION;
        known.key = known.last = key;
        const uint32_t n = CodePage::slot(la);
        const uint64_t bit = 1ull << n % 64;
        code_used[n / 64] |= bit;
        code_global[n / 64] = (code_global[n / 64] & ~bit) | (walked_global_ ? bit : 0);
        known.phys = phys;
    }
    code_page = page;
    code_phys = known.phys;
    uint32_t phys = code_phys | (la & 0xFFF);
    const Entry* const e = find_entry(phys, code_tag);
    if (e && uint64_t(eip) + block_of(*e)->bytes <= uint64_t(cs_limit) + 1) return enter(block_of(*e));
    return enter(decode_block(phys));
}

// --- running

void Cpu::fault(const Insn* i, int vector, uint32_t error) {
    fault_insn_ = i;
    fault_vector_ = vector;
    fault_error_ = error;
    _longjmp(jump_, 1);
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
        if (!(cr0 & CR0_PE) || (serious(first) && serious(vector)) || (first == EX_PF && (serious(vector) || vector == EX_PF))) {
            vector = EX_DF;
            error = 0;
        }
    } else if (fault_insn_) {
        budget += block->count - (fault_insn_ - block->insns) - 1;  // instructions of the block that did not run
        eip += fault_insn_->off;
    }
    const bool has_error = vector == EX_DF || (vector >= EX_TS && vector <= EX_PF) || vector == EX_AC;
    delivering_exception_ = vector;
    interrupt(vector, eip, nullptr, has_error ? int64_t(error) : -1, true);
    delivering_exception_ = -1;
}

void Cpu::interrupt(int vector, uint32_t return_eip, const Insn* i, int64_t error, bool is_fault) {
    delivering_ = !i;
    interrupted_ = true;
    last_vector = vector;
    if (cr0 & CR0_PE) {
        interrupt_protected(vector, return_eip, i, error, is_fault);
    } else {
        uint32_t at = uint32_t(vector) * 4;
        if (at + 3 > idtr.limit) fault(i, EX_DF);
        // The vector is read before the pushes, which matters if the stack overlaps the table.
        const uint32_t target = read_linear(i, idtr.base + at, 4);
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
    start(i, i->fn);
    set_single(stepping_);
}

// The block at the current place: is it one of those that run all the time? Changes only how fast the program runs.
void Cpu::look_around() {
    const uint32_t la = seg[CS].base + eip;
    const CodePage& page = code_tlb[CodePage::slot(la)];
    if (page.key != ((la & ~0xFFFu) | CodePage::VALID | (cpl == 3 ? CodePage::USER : 0))) return;
    Entry* const e = find_entry(page.phys | (la & 0xFFF), code_tag);
    if (!e || !e->code || !jit->seen(*block_of(*e))) return;
    forget(*block_of(*e));
    *e = Entry{1, 0, 0, 0};
}

uint64_t Cpu::run(int64_t instructions) {
    if (jit && (look_in_ -= instructions) < 0 && !halted) {
        look_in_ = look_every;
        look_around();
    }
    budget = instructions;
    if (_setjmp(jump_)) on_fault();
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
            if (code_breaks_ && !halted) {
                const bool near = code_break_in_page(seg[CS].base + eip);
                if (watching_ && !near) forget_break_pages();
                watching_ = near;
                if (!near) eflags &= ~F_RF;
            }
            if ((eflags & F_TF || watching_) && !halted) {
                const bool trace = eflags & F_TF;
                uint32_t why = 0;
                event = 1;
                if (watching_ && !(eflags & F_RF)) why = code_breakpoints(seg[CS].base + eip);
                if (!why) {
                    eflags &= ~F_RF;
                    interrupted_ = false;
                    watch_hits_ = 0;
                    exec_one();
                    if (inhibit == TRAPS) continue;
                    why = watch_hits_ | (trace && !interrupted_ ? DR6_BS : 0);  // INT n switches tracing off for itself
                    event = 1;
                } else {
                    budget--;  // nothing has run, but a breakpoint at the beginning of its own handler would never end
                }
                if (why) {
                    dr[6] |= why;
                    interrupt(EX_DB, eip);
                    event = 1;
                }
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
        start(nullptr, dispatch);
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
