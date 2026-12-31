// Protected mode: segment descriptors, far jumps and interrupts at the current privilege level.
// Privilege changes, tasks, V86 and paging arrive in M4; until then not_built() stops the machine with a message.
#include "cpu.h"

namespace emu {

void Segment::update() {
    const bool code = access & CODE;
    if (!code && access & DOWN) rlimit = wlimit = -1;
    else {
        rlimit = !code || access & READABLE ? int64_t(limit) : -1;
        wlimit = !code && access & WRITABLE ? int64_t(limit) : -1;
    }
}

uint32_t Cpu::read_linear(uint32_t la, uint32_t size) {
    uint32_t v = 0;
    for (uint32_t n = 0; n < size; n++) v |= phys_read(translate(la + n), 1) << (8 * n);
    return v;
}

// False if the selector points outside its table.
bool Cpu::find_descriptor(uint16_t sel, Descriptor& d) {
    const TableReg& t = sel & 4 ? ldtr : gdtr;
    const uint32_t off = sel & 0xFFF8;
    if ((sel & 4 && !(ldt_sel & 0xFFFC)) || off + 7 > t.limit) return false;
    d.at = t.base + off;
    d.lo = read_linear(d.at, 4);
    d.hi = read_linear(d.at + 4, 4);
    return true;
}

static void assign(Segment& s, const Descriptor& d, uint16_t sel) {
    s.sel = sel;
    s.base = d.base();
    s.limit = d.limit();
    s.access = d.access();
    s.update();
}

void Cpu::load_seg_protected(const Insn* i, int s, uint16_t sel) {
    const uint32_t error = sel & 0xFFFC;
    if (!error) {
        if (s == SS) fault(i, EX_GP);
        seg[s].sel = sel;
        seg[s].access = 0;
        seg[s].rlimit = seg[s].wlimit = -1;
        return;
    }
    Descriptor d;
    if (!find_descriptor(sel, d) || !d.normal()) fault(i, EX_GP, error);
    const uint16_t a = d.access();
    const int rpl = sel & 3;
    if (s == SS) {
        if (rpl != cpl || d.dpl() != cpl || a & Segment::CODE || !(a & Segment::WRITABLE)) fault(i, EX_GP, error);
        if (!d.present()) fault(i, EX_SS, error);
    } else {
        if (a & Segment::CODE && !(a & Segment::READABLE)) fault(i, EX_GP, error);
        if (!(d.code() && d.conforming()) && (rpl > d.dpl() || cpl > d.dpl())) fault(i, EX_GP, error);
        if (!d.present()) fault(i, EX_NP, error);
    }
    if (!(a & Segment::ACCESSED)) phys_write(i, translate(d.at + 5), (a | Segment::ACCESSED) & 0xFF, 1);
    assign(seg[s], d, sel);
    if (s == SS) sp_mask = a & Segment::BIG ? 0xFFFFFFFF : 0xFFFF;
}

Descriptor Cpu::code_target(const Insn* i, uint16_t sel, uint32_t target, bool returning) {
    const uint32_t error = sel & 0xFFFC;
    const int rpl = sel & 3;
    if (!error) fault(i, EX_GP);
    Descriptor d;
    if (!find_descriptor(sel, d)) fault(i, EX_GP, error);
    if (returning) {
        if (rpl < cpl || !d.code()) fault(i, EX_GP, error);
        if (d.conforming() ? d.dpl() > rpl : d.dpl() != rpl) fault(i, EX_GP, error);
        if (rpl > cpl) not_built("return to a lower privilege level");
    } else {
        if (!d.normal()) not_built("jump or call through a gate or to a task");
        if (!d.code() || (d.conforming() ? d.dpl() > cpl : rpl > cpl || d.dpl() != cpl)) fault(i, EX_GP, error);
    }
    if (!d.present()) fault(i, EX_NP, error);
    if (target > d.limit()) fault(i, EX_GP);
    return d;
}

void Cpu::set_cs(const Descriptor& d, uint16_t sel, uint32_t target) {
    if (!(d.access() & Segment::ACCESSED)) phys_write(nullptr, translate(d.at + 5), (d.access() | Segment::ACCESSED) & 0xFF, 1);
    assign(seg[CS], d, uint16_t((sel & 0xFFFC) | cpl));
    cs_limit = seg[CS].limit;
    big = d.access() & Segment::BIG;
    update_tag();
    eip = target;
}

void Cpu::load_ldt(const Insn* i, uint16_t sel) {
    const uint32_t error = sel & 0xFFFC;
    if (error) {
        Descriptor d;
        if (sel & 4 || !find_descriptor(sel, d) || d.normal() || d.system_type() != 2) fault(i, EX_GP, error);
        if (!d.present()) fault(i, EX_NP, error);
        ldtr = {d.base(), d.limit()};
    }
    ldt_sel = sel;
}

void Cpu::load_task(const Insn* i, uint16_t sel) {
    const uint32_t error = sel & 0xFFFC;
    Descriptor d;
    if (!error) fault(i, EX_GP);
    if (sel & 4 || !find_descriptor(sel, d) || d.normal() || (d.system_type() & 7) != 1) fault(i, EX_GP, error);  // a free TSS
    if (!d.present()) fault(i, EX_NP, error);
    phys_write(i, translate(d.at + 5), (d.access() | 2) & 0xFF, 1);  // now busy
    tss = {d.base(), d.limit()};
    tss_sel = sel;
}

void Cpu::interrupt_protected(int vector, uint32_t return_eip, const Insn* i, int64_t error) {
    const uint32_t external = i ? 0 : 1, at = uint32_t(vector) * 8, where = at | 2 | external;
    if (at + 7 > idtr.limit) fault(i, EX_GP, where);
    const uint32_t lo = read_linear(idtr.base + at, 4), hi = read_linear(idtr.base + at + 4, 4);
    const int type = hi >> 8 & 0x1F;
    if (type == 5) not_built("interrupt through a task gate");
    if ((type & ~9) != 6) fault(i, EX_GP, where);  // 6, 7: 16-bit interrupt and trap gate. E, F: 32-bit
    if (i && int(hi >> 13 & 3) < cpl) fault(i, EX_GP, where);
    if (!(hi & 0x8000)) fault(i, EX_NP, where);

    const uint16_t sel = uint16_t(lo >> 16);
    const uint32_t bad = (sel & 0xFFFC) | external;
    Descriptor d;
    if (!(sel & 0xFFFC)) fault(i, EX_GP, external);
    if (!find_descriptor(sel, d) || !d.code() || d.dpl() > cpl) fault(i, EX_GP, bad);
    if (!d.present()) fault(i, EX_NP, bad);
    if (!d.conforming() && d.dpl() < cpl) not_built("interrupt to a higher privilege level");
    const bool wide = type & 8;
    const uint32_t target = (lo & 0xFFFF) | (wide ? hi & 0xFFFF0000 : 0);
    if (target > d.limit()) fault(i, EX_GP, external);

    uint32_t sp = r[ESP];
    auto push = [&](uint32_t v) {
        sp = (sp - (wide ? 4 : 2)) & sp_mask;
        if (wide) write<uint32_t>(i, SS, sp, v);
        else write<uint16_t>(i, SS, sp, uint16_t(v));
    };
    push(get_eflags());
    push(seg[CS].sel);
    push(return_eip);
    if (error >= 0) push(uint32_t(error));
    r[ESP] = (r[ESP] & ~sp_mask) | sp;
    eflags &= ~(F_TF | F_NT | F_RF | F_VM | (type & 1 ? 0 : F_IF));
    set_cs(d, sel, target);
}

}  // namespace emu
