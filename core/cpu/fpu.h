// State of the x87 coprocessor. What the instructions do is in fpu.cpp, the arithmetic in float80.cpp.
#pragma once
#include "float80.h"

namespace emu {

class StateIo;

struct Fpu {
    enum : uint16_t {  // status word
        STACK_FAULT = 0x40, ERROR = 0x80, C0 = 0x100, C1 = 0x200, C2 = 0x400, TOP = 0x3800, C3 = 0x4000, BUSY = 0x8000, EXCEPTIONS = 0x3F,
    };
    F80 reg[8];
    uint16_t control = 0x40, status = 0;     // the status word without TOP
    uint8_t top = 0, used = 0;               // register number of ST(0), and one bit per register that is not empty
    uint16_t code_sel = 0, data_sel = 0, opcode = 0;  // of the last instruction that was not about control
    uint32_t code_at = 0, data_at = 0;
    bool ignore_error = false;               // the PC told us not to wait for its error interrupt any more (port F0h)

    void reset() { *this = Fpu{}; }
    void state(StateIo& s);
    void init();                             // FNINIT
    uint16_t status_word() const { return uint16_t(status | top << 11); }
    void set_status_word(uint16_t v) { status = v & ~TOP; top = v >> 11 & 7; update_error(); }
    uint16_t tag_word() const;
    void set_tag_word(uint16_t v);
    void update_error() {                    // after a change of control or status
        const bool on = status & ~control & EXCEPTIONS;
        status = uint16_t((status & ~(ERROR | BUSY)) | (on ? ERROR | BUSY : 0));
        if (!on) ignore_error = false;
    }
};

}  // namespace emu
