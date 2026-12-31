; Guest program for the M0 speed test. Flat 32-bit code at 0x4000.
; [0x8000] = rounds (in), [0x8004] = result (out)
; Mix: loads, stores, ALU, a poorly predictable branch, push/call/ret/pop.
; Regenerate core/bench/bench_guest*.inc with tools/gen_bench_guest.sh
; MODE=16 gives the same program as 16-bit code with size prefixes, for the real CPU core.
%ifndef MODE
%define MODE 32
%endif
        BITS MODE
        ORG 0x4000
        mov ebx, [0x8000]
        xor eax, eax
outer:  mov esi, 0x10000
        mov edi, 0x20000
        mov ecx, 1024
inner:  mov edx, [esi]
        add eax, edx
        xor edx, eax
        mov [edi+4], edx
        shl edx, 3
        sub eax, edx
        test eax, 1
        jz skip
        add eax, 0x1234567
skip:   push ecx
        call mix
        pop ecx
        add esi, 4
        add edi, 4
        dec ecx
        jnz inner
        dec ebx
        jnz outer
        mov [0x8004], eax
        hlt
mix:    movzx edx, byte [esi+1]
        lea eax, [eax+edx*4+7]
        cmp eax, edx
        jb done
        inc eax
done:   ret
