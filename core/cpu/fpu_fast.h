// Quick versions of the common x87 instructions, for compiled code. See fpu_fast.cpp.
#pragma once
#include <cstdint>

#include "cpu.h"

namespace emu {

struct FastFpu {
    // at: the operand in our memory, la: its linear address, eip: of the instruction. Returns 0 if it has done the instruction.
    // If not, nothing has changed, and Cpu::fpu_execute() has to do it.
    using Fn = uint32_t (*)(Cpu& c, uint32_t info, uint8_t* at, uint32_t la, uint32_t eip);
    enum Use : uint8_t { REGISTERS, READS, WRITES, FLAGS };  // FLAGS: changes the flags of the CPU
    Fn fn = nullptr;
    Use use = REGISTERS;
    uint8_t size = 0;  // of the operand: 1 << size bytes
    uint16_t info = 0; // for the function: the 11 bits of the opcode, and above them the segment of the operand
};
FastFpu fast_fpu(const Insn& i);  // for an instruction with the handler ops::fpu. fn is null if there is none

}  // namespace emu
