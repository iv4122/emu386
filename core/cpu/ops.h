// Tables of instruction handlers, filled in by exec.cpp and used by decode.cpp.
// Size index: 0 = 8 bits, 1 = 16 bits, 2 = 32 bits. Tables without 8-bit forms use [size - 1].
#pragma once
#include "cpu.h"

namespace emu::ops {

enum Form { RR, RM, MR, RI, MI, FORMS };  // destination, source: register, memory, immediate
enum Place { INREG, INMEM };
enum Rep { REP_NONE, REP_E, REP_NE };

extern const Handler alu[8][FORMS][3];      // ADD OR ADC SBB AND SUB XOR CMP
extern const Handler test[FORMS][3];        // no RM
extern const Handler mov[FORMS][3];
extern const Handler unary[4][2][3];        // INC DEC NOT NEG [op][place][size]
extern const Handler muldiv[4][2][3];       // MUL IMUL DIV IDIV
extern const Handler imul2[2][2], imul3[2][2];             // [place][size - 1]
extern const Handler shift_imm[8][2][3], shift_cl[8][2][3];
extern const Handler shld_imm[2][2][2], shld_cl[2][2][2];  // [SHRD?][place][size - 1]
extern const Handler movx[2][2][2][2];      // [signed][source is 16-bit][place][size - 1]
extern const Handler lea[2];
extern const Handler xchg[2][3];            // [place][size]
extern const Handler push_reg[2], push_mem[2], push_imm[2], push_seg[2];
extern const Handler pop_reg[2], pop_mem[2], pop_seg[2], pop_ss[2];
extern const Handler pusha[2], popa[2], pushf[2], popf[2], enter[2], leave[2];
extern const Handler mov_rm_seg[2][2];      // [place][size - 1]
extern const Handler mov_seg[2], mov_ss[2]; // [place]
extern const Handler load_far[2];           // LES LCS(never) LSS LDS LFS LGS, segment in Insn::aux
extern const Handler jcc[16], setcc[16][2];
extern const Handler jmp_rel, call_rel[2], loop[4];        // LOOPNE LOOPE LOOP JCXZ
extern const Handler jmp_ind[2][2], call_ind[2][2];        // [place][size - 1]
extern const Handler jmp_far[2], call_far[2], jmp_far_mem[2], call_far_mem[2];
extern const Handler ret_near[2], ret_far[2], iret[2];
extern const Handler int_n, into, bound[2];
extern const Handler bt_reg[4][2][2], bt_imm[4][2][2];     // BT BTS BTR BTC [op][place][size - 1]
extern const Handler bscan[2][2][2];        // BSF BSR
extern const Handler movs[2][3], stos[2][3], lods[2][3], ins[2][3], outs[2][3];  // [repeated][size]
extern const Handler cmps[3][3], scas[3][3];               // [Rep][size]
extern const Handler in_imm[3], in_dx[3], out_imm[3], out_dx[3];
extern const Handler xlat, cbw[2], cwd[2], lahf, sahf, salc;
extern const Handler daa, das, aaa, aas, aam, aad;
extern const Handler clc, stc, cmc, cld, std, cli, sti;
extern const Handler nop, hlt, wait, esc[2], clts, fpu;  // fpu: opcode (11 bits) in imm
extern const Handler store_table[2][2], load_table[2][2];  // [IDT?][size - 1]
extern const Handler smsw[2][2], lmsw[2];   // [place][size - 1], [place]
extern const Handler mov_from_ctl, mov_to_ctl;             // imm2: 0 = CR, 1 = DR, 2 = TR; number in aux
extern const Handler task_reg[2];           // SLDT STR LLDT LTR [place], number in aux
extern const Handler verify[2][2];          // VERR VERW [place]
extern const Handler look[2][2][2], arpl[2];                // LAR LSL [place][size - 1]
extern const Handler cache, invlpg, cmpxchg8b, cpuid, rdtsc, rdmsr, wrmsr;
extern const Handler cmpxchg[2][3], xadd[2][3], bswap;     // [place][size]
extern const Handler cmov[16][2][2];        // [condition][place][size - 1]
extern const Handler rdpmc, sysenter, sysexit;

// simd.cpp. Null: there is no such instruction
Handler mmx(int opcode, int place);
Handler mmx_shift(int opcode);              // the one of the same instruction with the count in a register
Handler sse(int opcode, bool scalar, int place);
extern const Handler movd_to[2], movd_from[2], movq_store[2], pshufw[2], pinsrw[2];  // [place]
extern const Handler pextrw, pmovmskb, maskmovq, emms, fxsave, fxrstor, ldmxcsr, stmxcsr;

}  // namespace emu::ops
