#!/bin/bash
# Does test_jit notice errors in the compiler? Puts one error at a time into a copy of the source, and runs test_jit with it under qemu.
# Each one must be found. From Windows, after tools/test.sh:
#   wsl -d Ubuntu-24.04 -- bash /mnt/c/work/_386emu/tests/jit_mutants.sh [NAME]      NAME: only errors with this text in their line
# Environment: N = programs for each (4000), T = seconds for each (250), P = how many at once (10), EMU386_ARM64 = the build for ARM64.
# Errors in code that both sides of test_jit use can only be found by test_cpu.
S=$(cd "$(dirname "$0")/.." && pwd); B=${EMU386_ARM64:-$HOME/build/emu386/arm64}; M=$(mktemp -d); trap 'rm -rf $M' EXIT
# name | file | text | replacement
cat > $M/list <<'L'
condition|jit/jit|{VS, LO, EQ, LS, MI, AL, LT, LE}, kAdd|{VS, LO, EQ, LO, MI, AL, LT, LE}, kAdd
guard mask|jit/jit|a.and_i(X3, X6, (1u << (1 << size)) - 1);|a.mov_i(X3, 0);
old code still runs|jit/jit|void Jit::drop(Block& b) {\n|void Jit::drop(Block& b) {\n    b.links = nullptr;\n    return;\n
forgotten translations|jit/jit|        a.orr(X1, X1, X2, LSL, 31);  |//
shift by 0|jit/jit|        a.cbz(X6, nothing);|
low limit|jit/jit|        a.tbnz(X1, 63, near);\n    }\n    a.ubfx|    }\n    a.ubfx
page end|jit/jit|    if (last) { a.add_i(X3, la, uint32_t(last)); end = X3; }|
carry of inc|jit/jit|            a.bfi(KIND, X7, 8, 8);|            a.mov(KIND, X7);
segment limit|jit/jit|        if (last) a.subx_i(X3, X3, uint32_t(last));|
DIV keeps flags|jit/jit|case Kind::MULDIV: case Kind::IN:|case Kind::IN:
flags of SBB|jit/jit|X8, op == ADC ? pending::ADC : pending::SBB|X8, op == ADC ? pending::ADC : pending::ADC
stop the clock|jit/jit|    a.subx_i(BUDGET, BUDGET, uint32_t(n_));|    a.subx_i(BUDGET, BUDGET, uint32_t(n_ > 9 ? 9 : n_));
other address in jump table|jit/jit|    a.cbnzx(X4, search);|
return outside of the segment|jit/jit|                a.b(LO, failed);\n|
jump outside of the segment|jit/jit|    if (b_.tag & Cpu::FULL_CODE) return;\n    a.ldr(2, X1, CPU, AT(cs_limit));|    return;\n    a.ldr(2, X1, CPU, AT(cs_limit));
segment that grows down|jit/jit|        a.tbnz(X1, 63, failed);\n    };|    };
bit outside of the operand|jit/jit|            a.add(X0, off, X1, size);|            a.add(X0, off, ZR, size);
bt changes overflow|jit/jit|        a.eor(X6, X6, X6, LSL, 1);                   // the|        // the
bsf of 0|jit/jit|    a.csel(X8, X8, guest(i.reg / 4), NE);|
bsf changes parity|jit/jit|    a.eor(X7, X7, X5);\n|
cmov parity|jit/jit|if (parity) a.cmp_i(X4, 0);|if (parity) a.cmp_i(X4, 1);
cmpxchg sizes|jit/jit|if (size < 2) a.ands_i(ZR, X6, (1u << (8 << size)) - 1); else a.cmp_i(X6, 0);|a.cmp_i(X6, 0);
cmpxchg with eax|jit/jit|    if (memory \|\| i.rm != EAX * 4) put|    put
xadd with itself|jit/jit|        if (memory \|\| i.rm != i.reg) put|        put
pop to an address with esp|jit/jit|to.disp += 1u << op.size;|;
sahf changes overflow|jit/jit|            a.eor(X6, X7, X6, LSR, 31);|            a.mov(X6, X7);
shrd by cl carry|jit/jit|if (right) a.sub_i(X5, X6, 1);|if (right) a.mov(X5, X6);
idiv overflow|jit/jit|        a.cbnzx(X7, in.slow);                // does|        // does
x87 function says no|jit/jit|    a.cbnz(X0, in.slow);\n    if (in.kills)|    if (in.kills)
x87 access before the check|jit/jit|        help(k, j_.at_.ready[write]);|        
x87 store with an exception|jit/jit|            a.and_i(X3, X3, Fpu::EXCEPTIONS);\n            a.orr(X1, X1, X3);|
x87 loses flags|jit/jit|        if (flags) a.msr_nzcv(X5);|
x87 at the end of 64 KB|jit/jit|            a.tbnz(X1, 16, in.near);|
fcomi|jit/jit|    if (in.kills) { kind(0); nzcv_again(in); }|    if (in.kills) nzcv_again(in);
fnstsw without coprocessor|jit/jit|            a.and_i(X0, X0, CR0_EM \| CR0_TS);\n            a.cbnz(X0, in.slow);|
fnstsw top|jit/jit|            a.orr(X4, X4, X5, LSL, 11);|
x87 push on a full stack|cpu/fpu_fast|if (!op.room() \|\| !Op::load<From>(at, v)) return 1;|if (!Op::load<From>(at, v)) return 1;
x87 address of the operand|cpu/fpu_fast|        f.data_at = la - s.base;|        f.data_at = la;
old jump although the page moved|jit/jit|    a.cmp(X6, X16);\n    a.b(LO, look);|
old jump of another situation|jit/jit|    a.cbnz(X4, look);|
page moved is not noticed|cpu/cpu|        if (known.last != key \|\| known.phys != phys) known.since|        if (known.last != key) known.since
irq after popf|jit/jit|    a.orrx_i(BUDGET, BUDGET, kEvent);\n    a.bind(quiet);\n    a.ret();|    a.bind(quiet);\n    a.ret();
popf of TF|jit/jit|    a.orr(X5, X4, X0); |    a.mov(X5, X4); 
popf ends TF|jit/jit|    a.and_i(X5, X5, F_TF);|    a.and_i(X5, X0, F_TF);
popf overflow|jit/jit|    a.eor(X2, X2, X3);\n    a.lsl_i(X3, X3, 31);|    a.lsl_i(X3, X3, 31);
pushf parity|jit/jit|    a.eor(X5, X5, X5, LSR, 2);\n    a.eor(X5, X5, X5, LSR, 1);|    a.eor(X5, X5, X5, LSR, 1);
settle of SUB|jit/jit|        a.bic(X6, X2, X3);|        a.bic(X6, X3, X2);
settle of ADD|jit/jit|        a.bic(X6, X6, X2);|
settle sizes|jit/jit|3 \| 2 << 3 \| 3 << 9|3 \| 3 << 3 \| 3 << 9
rotate carry|jit/jit|            a.eor(X6, X6, X7, LSR, 31);|
rotate left overflow|jit/jit|            a.ubfx(X6, X8, bits - 1, 1);\n            a.orr(X7|            a.ubfx(X6, X8, bits - 2, 1);\n            a.orr(X7
rotate right 16|jit/jit|a.orr(X4, X4, X4, LSL, bits);|
shld|jit/jit|a.extr(X8, x, y, 32 - n);|a.extr(X8, x, y, 31 - n);
shrd carry|jit/jit|right ? n - 1 : bits - n, 1);|right ? n : bits - n, 1);
clc changes overflow|jit/jit|                a.eor(X6, X6, X6, LSL, 1);  |//
string backwards|jit/jit|    a.tbnz(X1, 10, in.near);  |//
16-bit pointers|jit/jit|if (amask == 0xFFFF) { a.and_i(X0, guest(reg), 0xFFFF); return X0; } return guest(reg);|return guest(reg);
pusha order|jit/jit|guest(7 - 2 * n), guest(6 - 2 * n), X1, 8 * n|guest(6 - 2 * n), guest(7 - 2 * n), X1, 8 * n
popa upper half of ESP|jit/jit|a.bfi(X5, guest(ESP), 0, 16); a.mov(guest(ESP), X5);|
pusha over the page end|jit/jit|stack_top(32), 5, true)|stack_top(32), 2, true)
real-mode base|jit/jit|    a.lsl_i(X1, sel, 4);|    a.lsl_i(X1, sel, 3);
quick segment without limit|cpu/protect| \|\| off + 7 > t.limit) return 0;|) return 0;
flat after a segment load|jit/jit|                a.cbz(X0, in.slow);\n                flat_data_ = 0;|                a.cbz(X0, in.slow);
16-bit jump around the end|jit/jit|    a.and_i(EIP, EIP, 0xFFFF);\n|
8-bit adc leaves carry 0|jit/jit|Conv::ADD : in.op.op == ADC \|\| in.op.op == SUB|Conv::ADD : in.op.op == SUB
mov from segment may fault|jit/jit|case Kind::MOV_FROM_SEG: in.native = true; in.exits = memory; break;|case Kind::MOV_FROM_SEG: in.native = true; break;
refill of code bytes|cpu/cpu|        if (page->map->bits[first >> 6] & map_bits(first, std::min(last, first \| 63))) return 0;|
refill loses flags|jit/jit|    a.msr_nzcv(X16);\n    a.ret();|    a.ret();
sti with a waiting interrupt|jit/jit|    a.ldr(0, X1, CPU, AT(irq_line));\n    a.cbnz(X1, in.slow);|
sti with one instruction left|jit/jit|    a.cbzx(BUDGET, in.slow);|
sti with an event|jit/jit|    a.tbnz(BUDGET, 63, in.near);  // an event|  // an event
loope|jit/jit|op.op == LOOPNE ? NE : EQ, taken|op.op == LOOPNE ? EQ : NE, taken
parity|jit/jit|    a.eor(X6, X6, X6, LSR, 4);|
L
LINE="/usr/bin/clang++ --target=aarch64-linux-gnu -Icore -O1 -DNDEBUG -std=gnu++20"
one() {
  n=$1; name=$2; f=$3; d=$M/$n; mkdir -p $d/core; cp -r $S/core/{jit,cpu,util,bus.h,machine,devices,disk} $d/core/ 2>/dev/null
  python3 - "$d/core/$f.cpp" "$4" "$5" <<'PY' || { echo "$name: TEXT NOT FOUND"; return; }
import sys
p=sys.argv[1]; a,b=[x.replace('\\n','\n').replace('\\|','|') for x in sys.argv[2:4]]; s=open(p,newline='').read()
if s.count(a)<1: sys.exit(1)
open(p,'w',newline='').write(s.replace(a,b,1))
PY
  (cd $d; $LINE -c core/$f.cpp -o new.o) > $d/log 2>&1 || { echo "$name: DOES NOT COMPILE: $(grep error $d/log | head -1)"; return; }
  cp $B/libemucore.a $d/; aarch64-linux-gnu-ar d $d/libemucore.a $(basename $f).cpp.o
  /usr/bin/clang++ --target=aarch64-linux-gnu -static -fuse-ld=lld $B/CMakeFiles/test_jit.dir/tests/test_jit.cpp.o $d/new.o $d/libemucore.a -o $d/t >> $d/log 2>&1 || { echo "$name: DOES NOT LINK: $(tail -2 $d/log)"; return; }
  r=$(cd $d; timeout ${T:-250} qemu-aarch64 $d/t ${N:-4000} 2>&1); c=$?; f=$(echo "$r" | grep -c "^FAIL"); [ $c = 0 ] && echo "NOT FOUND: $name" || { [ $c = 124 ] && [ $f = 0 ] && echo "unknown (time): $name" || echo "found: $name ($f programs, exit $c)"; }
  rm -rf $d
}
export -f one; export S B M LINE N T
python3 - "$M/list" "${ONLYM:-${1:-.}}" <<'PY' | xargs -0 -n5 -P${P:-10} bash -c 'one "$@"' _
import sys,re
i=0
for l in open(sys.argv[1]):
    if not re.search(sys.argv[2],l): continue
    i+=1; v=re.split(r'(?<!\\)\|',l.rstrip('\n')); assert len(v)==4,l
    sys.stdout.write('\0'.join([str(i)]+v)+'\0')
PY
