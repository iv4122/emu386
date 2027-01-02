// Protected mode: segments, privilege levels, gates, tasks and virtual 8086 mode.
//
// Every operation first reads and checks everything, then writes to memory, and only then changes registers.
// `external` is bit 0 of an error code: set if the fault happened while something from outside the program was delivered.
#include "cpu.h"

namespace emu {
namespace {
enum SystemType { TSS16 = 1, LDT = 2, CALL16 = 4, TASK_GATE = 5, TSS32 = 9, CALL32 = 0xC };  // a busy task has bit 1 set too
constexpr int kBusy = 2;
uint32_t error_of(uint16_t sel) { return sel & 0xFFFC; }
bool free_task(const Descriptor& d) { return !d.normal() && (d.system_type() == TSS16 || d.system_type() == TSS32); }
}  // namespace

void Segment::update() {
    const bool code = access & CODE;
    Window w{0, limit};
    // A segment that grows down has everything above its limit. Windows 98 gives one to every 32-bit program.
    if (!code && access & DOWN) w = {uint64_t(limit) + 1, (access & BIG ? 0xFFFFFFFFull : 0xFFFFull) - limit - 1};
    if (!(access & NORMAL) || w.span < 3 || w.span > 0xFFFFFFFF) w = {};  // also if less than nothing is left
    readable = !code || access & READABLE ? w : Window{};
    writable = !code && access & WRITABLE ? w : Window{};
    flat = writable.low + writable.span != 0xFFFFFFFF ? LIMITED : writable.low ? ABOVE : ALL;
}

static Segment make_segment(const Descriptor& d, uint16_t sel) {
    Segment s;
    s.sel = sel;
    s.base = d.base();
    s.limit = d.limit();
    s.access = d.access();
    s.update();
    return s;
}

static void make_null(Segment& s, uint16_t sel) {
    s.sel = sel;
    s.access = 0;
    s.update();
}

// False if the selector points outside its table.
bool Cpu::find_descriptor(const Insn* i, uint16_t sel, Descriptor& d) {
    const TableReg& t = sel & 4 ? ldtr : gdtr;
    const uint32_t off = sel & 0xFFF8;
    if ((sel & 4 && !(ldt_sel & 0xFFFC)) || off + 7 > t.limit) return false;
    d.at = t.base + off;
    d.lo = read_linear(i, d.at, 4);
    d.hi = read_linear(i, d.at + 4, 4);
    return true;
}

void Cpu::touch(const Insn* i, const Descriptor& d) {
    if (!(d.access() & Segment::ACCESSED)) write_linear(i, d.at + 5, (d.access() | Segment::ACCESSED) & 0xFF, 1);
}

void Cpu::load_seg_protected(const Insn* i, int s, uint16_t sel) {
    const uint32_t error = error_of(sel);
    if (!error) {
        if (s == SS) fault(i, EX_GP);
        make_null(seg[s], sel);
        return update_tag();
    }
    Descriptor d;
    if (s == SS) {
        d = stack_descriptor(i, sel, cpl, EX_GP, 0);
        touch(i, d);
        set_ss(d, sel);
        return update_tag();
    }
    if (!find_descriptor(i, sel, d) || !d.normal()) fault(i, EX_GP, error);
    if (d.code() && !(d.access() & Segment::READABLE)) fault(i, EX_GP, error);
    if (!(d.code() && d.conforming()) && ((sel & 3) > d.dpl() || cpl > d.dpl())) fault(i, EX_GP, error);
    if (!d.present()) fault(i, EX_NP, error);
    touch(i, d);
    seg[s] = make_segment(d, sel);
    update_tag();
}

uint32_t Cpu::quick_segment(Cpu& c, uint32_t s, uint32_t sel) {
    if (!error_of(uint16_t(sel))) {
        make_null(c.seg[s], uint16_t(sel));
    } else {
        const TableReg& t = sel & 4 ? c.ldtr : c.gdtr;
        const uint32_t off = sel & 0xFFF8, la = t.base + off;
        if ((sel & 4 && !(c.ldt_sel & 0xFFFC)) || off + 7 > t.limit) return 0;
        const Tlb& place = c.tlbs_[SYSTEM].read[(la >> 12) & (TlbSet::kSize - 1)];
        if (!place.has(la, 8)) return 0;
        Descriptor d;
        std::memcpy(&d.lo, reinterpret_cast<const void*>(la + place.addend), 4);
        std::memcpy(&d.hi, reinterpret_cast<const void*>(la + 4 + place.addend), 4);
        if (!d.normal() || !d.present() || !(d.access() & Segment::ACCESSED) || (d.code() && !(d.access() & Segment::READABLE))) return 0;
        if (!(d.code() && d.conforming()) && (int(sel & 3) > d.dpl() || c.cpl > d.dpl())) return 0;
        c.seg[s] = make_segment(d, uint16_t(sel));
    }
    c.update_tag();
    return 1;
}

// A code segment that a gate or a task state points to: exists and is code. Privilege is up to the caller.
Descriptor Cpu::code_descriptor(const Insn* i, uint16_t sel, uint32_t external) {
    Descriptor d;
    if (!error_of(sel)) fault(i, EX_GP, external);
    if (!find_descriptor(i, sel, d) || !d.code() || d.dpl() > cpl) fault(i, EX_GP, error_of(sel) | external);
    if (!d.present()) fault(i, EX_NP, error_of(sel) | external);
    return d;
}

// A writable data segment of exactly this level. `vector` is raised if it is not.
Descriptor Cpu::stack_descriptor(const Insn* i, uint16_t sel, int level, int vector, uint32_t external) {
    Descriptor d;
    const uint32_t error = error_of(sel) | external;
    if (!error_of(sel)) fault(i, vector, external);
    if (!find_descriptor(i, sel, d) || (sel & 3) != level || d.dpl() != level || !d.normal() || d.code() || !(d.access() & Segment::WRITABLE)) fault(i, vector, error);
    if (!d.present()) fault(i, EX_SS, error);
    return d;
}

// Stack for a more privileged level, from the current task state.
void Cpu::inner_stack(const Insn* i, int level, uint32_t external, Descriptor& d, uint16_t& sel, uint32_t& sp) {
    const uint32_t at = tss32 ? uint32_t(level) * 8 + 4 : uint32_t(level) * 4 + 2, size = tss32 ? 4 : 2;
    if (at + size + 1 > tss.limit) fault(i, EX_TS, error_of(tss_sel) | external);
    sp = read_linear(i, tss.base + at, size);
    sel = uint16_t(read_linear(i, tss.base + at + size, 2));
    d = stack_descriptor(i, sel, level, EX_TS, external);
}

void Cpu::set_cs(const Descriptor& d, uint16_t sel, int level, uint32_t target) {
    seg[CS] = make_segment(d, uint16_t((sel & 0xFFFC) | level));
    cs_limit = seg[CS].limit;
    big = d.access() & Segment::BIG;
    cpl = uint8_t(level);
    update_mode();
    eip = target;
}

void Cpu::set_ss(const Descriptor& d, uint16_t sel) {
    seg[SS] = make_segment(d, sel);
    sp_mask = d.access() & Segment::BIG ? 0xFFFFFFFF : 0xFFFF;
}

// Pushes values on a stack that is not yet the current one.
struct Cpu::Stack {
    Cpu& c;
    const Insn* i;
    Segment s;
    uint32_t sp, mask;
    uint32_t error;     // of the stack fault if there is no room
    uint32_t size;      // of every value: 2 or 4
    bool user;
    void push(uint32_t v) {
        sp = (sp - size) & mask;
        if (!allowed(s, sp, size, true)) c.fault(i, EX_SS, error);
        c.write_linear(i, s.base + sp, v, size, user);
    }
    uint32_t pointer(uint32_t old) const { return (old & ~mask) | sp; }
};

// --- far jumps, calls and returns

void Cpu::far_jump(const Insn* i, uint16_t sel, uint32_t target, uint32_t size, bool call) {
    const uint32_t error = error_of(sel), back = eip + i->off + i->len;
    const int rpl = sel & 3;
    Descriptor d;
    if (!error) fault(i, EX_GP);
    if (!find_descriptor(i, sel, d)) fault(i, EX_GP, error);
    int level = cpl;
    uint32_t count = 0;  // values to copy to the new stack
    if (d.normal()) {
        if (!d.code() || (d.conforming() ? d.dpl() > cpl : rpl > cpl || d.dpl() != cpl)) fault(i, EX_GP, error);
        if (!d.present()) fault(i, EX_NP, error);
    } else {
        const int type = d.system_type();
        const bool task = (type & 7) == TSS16, gate = type == CALL16 || type == CALL32 || type == TASK_GATE;
        if (!(gate || task) || d.dpl() < cpl || d.dpl() < rpl) fault(i, EX_GP, error);
        if (task || type == TASK_GATE) {
            if (type == TASK_GATE && !d.present()) fault(i, EX_NP, error);
            return switch_by_selector(i, task ? sel : uint16_t(d.lo >> 16), call ? Switch::CALL : Switch::JUMP, back, 0);
        }
        if (!d.present()) fault(i, EX_NP, error);
        sel = uint16_t(d.lo >> 16);
        target = (d.lo & 0xFFFF) | (type == CALL32 ? d.hi & 0xFFFF0000 : 0);
        count = d.hi & 31;
        size = type == CALL32 ? 4 : 2;
        d = code_descriptor(i, sel, 0);
        if (!d.conforming() && d.dpl() < cpl) {
            if (!call) fault(i, EX_GP, error_of(sel));
            level = d.dpl();
        }
    }
    Descriptor stack;
    uint16_t stack_sel = 0;
    if (level != cpl) {
        uint32_t sp;
        inner_stack(i, level, 0, stack, stack_sel, sp);
        const Segment s = make_segment(stack, stack_sel);
        const uint32_t mask = s.access & Segment::BIG ? 0xFFFFFFFF : 0xFFFF;
        Stack to{*this, i, s, sp & mask, mask, error_of(stack_sel), size, false};
        if (target > d.limit()) fault(i, EX_GP);
        to.push(seg[SS].sel);
        to.push(r[ESP]);
        while (count--) {
            const uint32_t from = (r[ESP] + count * size) & sp_mask;
            to.push(size == 4 ? read<uint32_t>(i, SS, from) : read<uint16_t>(i, SS, from));
        }
        to.push(seg[CS].sel);
        to.push(back);
        touch(i, stack);
        touch(i, d);
        set_ss(stack, stack_sel);
        r[ESP] = to.pointer(sp);
    } else {
        if (target > d.limit()) fault(i, EX_GP);
        if (call) {
            Stack to{*this, i, seg[SS], r[ESP], sp_mask, 0, size, cpl == 3};
            to.push(seg[CS].sel);
            to.push(back);
            touch(i, d);
            r[ESP] = to.pointer(r[ESP]);
        } else {
            touch(i, d);
        }
    }
    set_cs(d, sel, level, target);
}

// After a return to an outer level, segments that belong to the inner one must not stay usable.
void Cpu::drop_segments() {
    for (int s : {ES, DS, FS, GS}) {
        const uint16_t a = seg[s].access;
        const bool conforming = (a & (Segment::CODE | Segment::CONFORMING)) == (Segment::CODE | Segment::CONFORMING);
        if (a & Segment::NORMAL && !conforming && (a >> 5 & 3) < cpl) make_null(seg[s], 0);
    }
    update_tag();
}

void Cpu::enter_v86_segments(const uint16_t (&sel)[SEG_COUNT]) {
    for (int s = 0; s < SEG_COUNT; s++) {
        seg[s] = Segment{};
        seg[s].access |= 3 << 5;
        seg[s].sel = sel[s];
        seg[s].base = uint32_t(sel[s]) << 4;
    }
    cs_limit = 0xFFFF;
    sp_mask = 0xFFFF;
    big = false;
    cpl = 3;
}

void Cpu::far_return(const Insn* i, uint32_t size, uint32_t extra, bool interrupt) {
    auto pop = [&](uint32_t n, uint32_t skip = 0) {  // the n-th value on the stack
        const uint32_t at = (r[ESP] + n * size + skip) & sp_mask;
        return size == 4 ? read<uint32_t>(i, SS, at) : read<uint16_t>(i, SS, at);
    };
    if (interrupt && eflags & F_NT) {
        const uint16_t link = uint16_t(read_linear(i, tss.base, 2));
        Descriptor d;
        if (link & 4 || !find_descriptor(i, link, d) || d.normal() || (d.system_type() & 7) != (TSS16 | kBusy)) fault(i, EX_TS, error_of(link));
        if (!d.present()) fault(i, EX_NP, error_of(link));
        return switch_task(i, link, d, Switch::RETURN, eip + i->off + i->len, 0);
    }
    const uint32_t target = pop(0);
    const uint16_t sel = uint16_t(pop(1));
    const uint32_t flags = interrupt ? pop(2) : 0;
    const uint32_t mask = loadable_flags(size) | (size == 4 ? F_RF : 0);  // decided with the old privilege level

    if (interrupt && size == 4 && flags & F_VM && cpl == 0) {
        const uint32_t sp = pop(3);
        const uint16_t sels[SEG_COUNT] = {uint16_t(pop(5)), sel, uint16_t(pop(4)), uint16_t(pop(6)), uint16_t(pop(7)), uint16_t(pop(8))};
        r[ESP] = sp;
        enter_v86_segments(sels);
        eip = target & 0xFFFF;  // the manuals promise a fault instead, but Windows 2000 relies on this
        set_eflags(flags, mask | F_VM);
        return update_mode();
    }

    const uint32_t error = error_of(sel);
    const int rpl = sel & 3;
    Descriptor d;
    if (!error) fault(i, EX_GP);
    if (!find_descriptor(i, sel, d) || rpl < cpl || !d.code() || (d.conforming() ? d.dpl() > rpl : d.dpl() != rpl)) fault(i, EX_GP, error);
    if (!d.present()) fault(i, EX_NP, error);
    const uint32_t count = interrupt ? 3 : 2;
    if (rpl == cpl) {
        if (target > d.limit()) fault(i, EX_GP);
        touch(i, d);
        r[ESP] = (r[ESP] & ~sp_mask) | ((r[ESP] + count * size + extra) & sp_mask);
        set_cs(d, sel, rpl, target);
    } else {
        const uint32_t sp = pop(count, extra);  // behind the parameters
        const uint16_t stack_sel = uint16_t(pop(count + 1, extra));
        const Descriptor stack = stack_descriptor(i, stack_sel, rpl, EX_GP, 0);
        if (target > d.limit()) fault(i, EX_GP);
        touch(i, d);
        touch(i, stack);
        set_ss(stack, stack_sel);
        r[ESP] = (r[ESP] & ~sp_mask) | ((sp + extra) & sp_mask);
        set_cs(d, sel, rpl, target);
        drop_segments();
    }
    if (interrupt) set_eflags(flags, mask);
}

// --- quick system calls

// Both use flat segments that are not read from the table.
void Cpu::system_enter(const Insn* i) {
    const uint32_t cs = uint32_t(msr_value(0x174)) & 0xFFFC;
    if (!(cr0 & CR0_PE) || !cs) fault(i, EX_GP);
    set_eflags(0, F_VM | F_IF | F_RF);
    set_ss({0xFFFF, 0xCF9300}, uint16_t(cs + 8));
    set_cs({0xFFFF, 0xCF9B00}, uint16_t(cs), 0, uint32_t(msr_value(0x176)));
    r[ESP] = uint32_t(msr_value(0x175));
}
void Cpu::system_exit(const Insn* i) {
    const uint32_t cs = uint32_t(msr_value(0x174)) & 0xFFFC;
    if (!(cr0 & CR0_PE) || cpl || !cs) fault(i, EX_GP);
    set_ss({0xFFFF, 0xCFF300}, uint16_t((cs + 24) | 3));
    set_cs({0xFFFF, 0xCFFB00}, uint16_t(cs + 16), 3, r[EDX]);
    r[ESP] = r[ECX];
}

// --- interrupts

void Cpu::interrupt_protected(int vector, uint32_t return_eip, const Insn* i, int64_t error, bool is_fault) {
    const uint32_t external = i ? 0 : 1, at = uint32_t(vector) * 8, where = at | 2 | external;
    if (at + 7 > idtr.limit) fault(i, EX_GP, where);
    const uint32_t lo = read_linear(i, idtr.base + at, 4), hi = read_linear(i, idtr.base + at + 4, 4);
    const int type = hi >> 8 & 0x1F;
    if (type != TASK_GATE && (type & ~9) != 6) fault(i, EX_GP, where);  // 6, 7: 16-bit interrupt and trap gate. E, F: 32-bit
    if (i && int(hi >> 13 & 3) < cpl) fault(i, EX_GP, where);
    if (!(hi & 0x8000)) fault(i, EX_NP, where);
    const uint16_t sel = uint16_t(lo >> 16);
    if (type == TASK_GATE) {
        if (is_fault) eflags |= F_RF;  // for the state that is saved in the old task
        switch_by_selector(i, sel, Switch::INTERRUPT, return_eip, external);
        if (error >= 0) {
            Stack to{*this, nullptr, seg[SS], r[ESP], sp_mask, external, tss32 ? 4u : 2u, cpl == 3};
            to.push(uint32_t(error));
            r[ESP] = to.pointer(r[ESP]);
        }
        return;
    }

    const Descriptor d = code_descriptor(i, sel, external);
    const bool inner = !d.conforming() && d.dpl() < cpl;
    if (v86() && !(inner && d.dpl() == 0)) fault(i, EX_GP, error_of(sel) | external);
    const bool wide = type & 8;
    const uint32_t target = (lo & 0xFFFF) | (wide ? hi & 0xFFFF0000 : 0), size = wide ? 4 : 2;
    const uint32_t flags = get_eflags() | (is_fault ? F_RF : 0);
    const int level = inner ? d.dpl() : cpl;

    Descriptor stack;
    uint16_t stack_sel = 0;
    uint32_t sp = r[ESP];
    if (inner) inner_stack(i, level, external, stack, stack_sel, sp);
    const Segment s = inner ? make_segment(stack, stack_sel) : seg[SS];
    const uint32_t mask = !inner ? sp_mask : s.access & Segment::BIG ? 0xFFFFFFFF : 0xFFFF;
    Stack to{*this, i, s, sp & mask, mask, (inner ? error_of(stack_sel) : 0) | external, size, level == 3};
    if (target > d.limit()) fault(i, EX_GP, external);
    if (inner) {
        if (v86()) for (int n : {GS, FS, DS, ES}) to.push(seg[n].sel);
        to.push(seg[SS].sel);
        to.push(r[ESP]);
    }
    to.push(flags);
    to.push(seg[CS].sel);
    to.push(return_eip);
    if (error >= 0) to.push(uint32_t(error));
    if (inner) touch(i, stack);
    touch(i, d);

    if (v86()) for (int n : {GS, FS, DS, ES}) make_null(seg[n], 0);
    if (inner) set_ss(stack, stack_sel);
    r[ESP] = to.pointer(sp);
    eflags &= ~(F_TF | F_NT | F_RF | F_VM | (type & 1 ? 0 : F_IF));
    set_cs(d, sel, level, target);
}

// --- tasks

void Cpu::load_ldt(const Insn* i, uint16_t sel) {
    const uint32_t error = error_of(sel);
    if (error) {
        Descriptor d;
        if (sel & 4 || !find_descriptor(i, sel, d) || d.normal() || d.system_type() != LDT) fault(i, EX_GP, error);
        if (!d.present()) fault(i, EX_NP, error);
        ldtr = {d.base(), d.limit()};
    }
    ldt_sel = sel;
}

void Cpu::load_task(const Insn* i, uint16_t sel) {
    const uint32_t error = error_of(sel);
    Descriptor d;
    if (!error) fault(i, EX_GP);
    if (sel & 4 || !find_descriptor(i, sel, d) || !free_task(d)) fault(i, EX_GP, error);
    if (!d.present()) fault(i, EX_NP, error);
    write_linear(i, d.at + 5, (d.access() | kBusy) & 0xFF, 1);
    tss = {d.base(), d.limit()};
    tss_sel = sel;
    tss32 = d.system_type() == TSS32;
}

void Cpu::switch_by_selector(const Insn* i, uint16_t sel, Switch why, uint32_t return_eip, uint32_t external) {
    Descriptor d;
    const uint32_t error = error_of(sel) | external;
    if (sel & 4 || !find_descriptor(i, sel, d) || !free_task(d)) fault(i, EX_GP, error);
    if (!d.present()) fault(i, EX_NP, error);
    switch_task(i, sel, d, why, return_eip, external);
}

void Cpu::switch_task(const Insn* i, uint16_t sel, const Descriptor& d, Switch why, uint32_t return_eip, uint32_t external) {
    // The two layouts: where the registers start, and the size of each value.
    struct Layout { uint32_t size, eip, regs, segs, ldt, limit; int segments; };
    static constexpr Layout k16{2, 0x0E, 0x12, 0x22, 0x2A, 0x2B, 4}, k32{4, 0x20, 0x28, 0x48, 0x60, 0x67, 6};
    const Layout &from = tss32 ? k32 : k16, &to = d.system_type() & 8 ? k32 : k16;
    const uint32_t old = tss.base, base = d.base(), limit = d.limit();
    if (limit < to.limit) fault(i, EX_TS, error_of(sel) | external);

    // Everything that can fault in the old task: the new state is read and the old one is checked before any change.
    auto get = [&](uint32_t at) { return read_linear(i, base + at, to.size); };
    const uint32_t new_cr3 = to.size == 4 ? get(0x1C) : cr3, new_eip = get(to.eip), new_flags = get(to.eip + to.size);
    uint32_t regs[8];
    uint16_t segs[SEG_COUNT] = {};
    for (uint32_t n = 0; n < 8; n++) regs[n] = get(to.regs + n * to.size) | (to.size == 2 ? 0xFFFF0000 : 0);
    for (int n = 0; n < to.segments; n++) segs[n] = uint16_t(get(to.segs + uint32_t(n) * to.size));
    const uint16_t new_ldt = uint16_t(get(to.ldt));
    const bool trap = to.size == 4 && read_linear(i, base + 0x64, 2) & 1;
    const bool nested = why == Switch::CALL || why == Switch::INTERRUPT;
    locate(i, old + from.eip, from.ldt - from.eip, true, false);
    if (nested) locate(i, base, 2, true, false);
    locate(i, d.at, 8, true, false);
    if (!nested && error_of(tss_sel)) {
        const uint32_t at = gdtr.base + error_of(tss_sel) + 5;
        write_linear(i, at, read_linear(i, at, 1) & ~uint32_t(kBusy), 1);
    }

    uint32_t flags = get_eflags();
    if (why == Switch::RETURN) flags &= ~F_NT;
    auto put = [&](uint32_t at, uint32_t v, uint32_t size) { write_linear(i, old + at, v, size); };
    put(from.eip, return_eip, from.size);
    put(from.eip + from.size, flags, from.size);
    for (uint32_t n = 0; n < 8; n++) put(from.regs + n * from.size, r[n], from.size);
    for (uint32_t n = 0; n < uint32_t(from.segments); n++) put(from.segs + n * from.size, seg[n].sel, 2);
    if (nested) write_linear(i, base, tss_sel, 2);
    if (why != Switch::RETURN) write_linear(i, d.at + 5, (d.access() | kBusy) & 0xFF, 1);

    // From here on faults belong to the new task.
    i = nullptr;
    delivering_ = false;
    tss = {base, limit};
    tss_sel = sel;
    tss32 = to.size == 4;
    cr0 |= CR0_TS;
    set_dr(7, dr[7] & ~0x155u);  // breakpoints of the old task
    if (cr0 & CR0_PG) {
        set_cr3(i, new_cr3);
    }
    for (int n = 0; n < 8; n++) r[n] = regs[n];
    eip = new_eip;
    cpl = 0;
    set_eflags((new_flags & (loadable_flags(to.size) | F_RF | F_VM)) | (nested ? F_NT : 0), ~0u);
    code_page = 1;
    if (v86()) {
        enter_v86_segments(segs);
        update_mode();
    } else {
        // Until each one is checked, the segments hold their selectors but can't be used.
        for (int n = 0; n < SEG_COUNT; n++) make_null(seg[n], segs[n]);
        // Level 3, so that a fault before SS is loaded uses the stack that the new task has for level 0.
        cpl = 3;
        cs_limit = 0;
        update_mode();
    }

    Descriptor t;
    ldt_sel = new_ldt;
    if (error_of(new_ldt)) {
        const uint32_t error = error_of(new_ldt) | external;
        ldt_sel = 0;
        if (new_ldt & 4 || !find_descriptor(i, new_ldt, t) || t.normal() || t.system_type() != LDT || !t.present()) fault(i, EX_TS, error);
        ldtr = {t.base(), t.limit()};
        ldt_sel = new_ldt;
    }
    if (!v86()) {
        const uint16_t cs = segs[CS];
        const int level = cs & 3;
        t = stack_descriptor(i, segs[SS], level, EX_TS, external);
        touch(i, t);
        set_ss(t, segs[SS]);
        cpl = level;
        update_mode();
        if (!error_of(cs)) fault(i, EX_TS, external);
        if (!find_descriptor(i, cs, t) || !t.code() || (t.conforming() ? t.dpl() > level : t.dpl() != level)) fault(i, EX_TS, error_of(cs) | external);
        if (!t.present()) fault(i, EX_NP, error_of(cs) | external);
        touch(i, t);
        set_cs(t, cs, level, new_eip);
        for (int s : {ES, DS, FS, GS}) {
            const uint32_t error = error_of(segs[s]);
            if (!error) continue;
            if (!find_descriptor(i, segs[s], t) || !t.normal() || (t.code() && !(t.access() & Segment::READABLE)) ||
                (!(t.code() && t.conforming()) && ((segs[s] & 3) > t.dpl() || cpl > t.dpl()))) fault(i, EX_TS, error | external);
            if (!t.present()) fault(i, EX_NP, error | external);
            touch(i, t);
            seg[s] = make_segment(t, segs[s]);
        }
        update_tag();
    }
    if (new_eip > cs_limit) fault(i, EX_GP, external);
    if (trap) {
        dr[6] |= 1u << 15;
        interrupt(EX_DB, eip);
    }
}

// --- checks that programs can ask for

bool Cpu::look(const Insn* i, uint16_t sel, Look what, Descriptor& d) {
    if (!error_of(sel) || !find_descriptor(i, sel, d)) return false;
    const int level = std::max<int>(cpl, sel & 3), type = d.system_type();
    const bool conforming = d.code() && d.conforming();
    if (!conforming && d.dpl() < level) return false;
    if (d.normal()) {
        if (what == READ) return !d.code() || d.access() & Segment::READABLE;
        if (what == WRITE) return !d.code() && d.access() & Segment::WRITABLE;
        return true;
    }
    const bool has_limit = type == LDT || (type & 5) == TSS16;  // both kinds of task, free or busy
    return what == LIMIT ? has_limit : what == ACCESS && (has_limit || type == CALL16 || type == TASK_GATE || type == CALL32);
}

void Cpu::check_io(const Insn* i, uint16_t port, uint32_t size) {
    if (!tss32 || !(tss_sel & 0xFFFC) || tss.limit < 0x67) fault(i, EX_GP);
    const uint32_t at = read_linear(i, tss.base + 0x66, 2) + port / 8;
    if (at + 1 > tss.limit) fault(i, EX_GP);
    if (read_linear(i, tss.base + at, 2) >> (port & 7) & ((1u << size) - 1)) fault(i, EX_GP);
}

}  // namespace emu
