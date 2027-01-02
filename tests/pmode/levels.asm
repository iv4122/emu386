; Protected mode, second part: privilege levels, call gates, tasks, virtual 8086 mode, paging, breakpoints, the I/O map.
; Works like pmode.asm: a DOS .COM file that prints one line per case to port E9h. levels.txt was compared with Bochs.
cpu 586
org 100h
bits 16

%include "common.inc"
%define BACK int 2Fh

CODE0 equ 08h
DATA0 equ 10h
CODE16 equ 18h
FLAT0 equ 20h
CODE3 equ 28h | 3
DATA3 equ 30h | 3
CODE1 equ 38h | 1
DATA1 equ 40h | 1
CONFORMING equ 48h
FLAT3 equ 50h | 3
TSS0 equ 58h
TASK_A equ 60h
TASK_16 equ 68h
TASK_ABSENT equ 70h
TASK_SHORT equ 78h
CALL32 equ 80h
CALL16 equ 88h
CALL_DPL0 equ 90h
CALL_LEVEL1 equ 98h
CALL_ABSENT equ 0A0h
CALL_DATA equ 0A8h
TASK_GATE equ 0B0h
LDT0 equ 0B8h
CODE3_ABSENT equ 0C0h
CODE3_EXECUTE equ 0C8h | 3
CALL_CONFORMING equ 0D0h
FLATCODE3 equ 0D8h | 3
STACK3_16 equ 0E0h | 3
TASK_GATE_BAD equ 0E8h

STACK0 equ 0E000h
STACK1 equ 0D800h
STACK3 equ 0D000h
STACK_TASK equ 0C800h
STACK_V86 equ 0C000h
SHOWN_FLAGS equ 37700h                  ; TF IF DF IOPL NT RF VM

DIRECTORY equ 110000h                   ; physical addresses for paging, all behind the first MB
TABLE0 equ 111000h
TABLE1 equ 112000h
PAGES equ 120000h

%macro GATE 4               ; offset, selector, access byte, number of parameters
    dw %1, %2, ((%3) << 8) | %4, 0
%endmacro
%macro LEVEL 3              ; goes on at an outer level: code selector, stack selector, flags
    push dword %2
    push dword STACK3
    push dword (%3) | 2
    push dword %1
    push dword %%on
    iretd
%%on:
%endmacro
%macro LEVEL3 0
    LEVEL CODE3, DATA3, 0
    mov ax, DATA3
    mov ds, ax
    mov es, ax
%endmacro
%macro V86 1                ; goes on in virtual 8086 mode, 16-bit code
    movzx eax, word [real_cs]
    push dword 0
    push dword 0
    push eax
    push dword 0
    push eax
    push dword STACK_V86
    push dword 20002h | (%1)
    push eax
    push dword %%on
    iretd
bits 16
%%on:
    xor eax, eax
%endmacro
%macro SHOW_FLAGS 0
    pushfd
    and dword [esp], SHOWN_FLAGS
    call show
%endmacro
%macro SHOW_BYTE 1
    movzx eax, byte %1
    SHOW eax
%endmacro
%macro IOPL_CASE 2+         ; an instruction in V86 mode with IOPL 0
CASE %1
    V86 0
    %2
    mov eax, 600Dh
    int 2Eh
bits 32
ENDCASE
%endmacro
%macro LEVEL3_CASE 2+
CASE %1
    LEVEL3
    %2
    SHOW 600Dh
ENDCASE
%endmacro
%macro TASK_CASE 2+         ; a task that cannot start
CASE %1
    %2
    call TASK_A:0
    SHOW 600Dh
ENDCASE
%endmacro

start:
    cli
    cld
    mov ax, cs
    mov ds, ax
    mov es, ax
    mov [real_cs], ax
    mov [real_ss], ss
    mov [real_sp], sp
    movzx eax, ax
    shl eax, 4
    mov [base], eax
    mov si, with_base                   ; list: descriptor, offset of the segment in this program
.fill:
    lodsw
    test ax, ax
    jz .filled
    mov bx, ax
    lodsw
    movzx eax, ax
    add eax, [base]
    mov [bx + 2], ax
    shr eax, 16
    mov [bx + 4], al
    mov [bx + 7], ah
    jmp .fill
.filled:
    mov eax, gdt
    add eax, [base]
    mov [gdt_pointer + 2], eax
    mov eax, idt
    add eax, [base]
    mov [idt_pointer + 2], eax
    mov di, idt
    mov ax, stubs
    mov cx, 32
.gate:
    mov [di], ax
    mov word [di + 2], CODE0
    mov word [di + 4], 8E00h
    add di, 8
    add ax, STUB
    loop .gate
    mov si, gdt                         ; copies, to start every case with fresh ones
    mov di, copies
    mov cx, tables_end - gdt
    rep movsb
    lgdt [gdt_pointer]
    lidt [idt_pointer]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp dword CODE0:.main
bits 32
.main:
    mov ebp, main
    jmp back.quiet

; --- the way back to level 0 and to a clean state after every case, then on to EBP

back:
    mov al, 10
    out 0E9h, al
.quiet:
    mov eax, cr0
    and eax, 7FFAFFD1h                  ; PG AM WP NE TS EM MP
    mov cr0, eax
    xor eax, eax
    mov cr4, eax
    mov cr3, eax
    mov dr7, eax
    mov dr6, eax
    mov ax, DATA0
    mov ss, ax
    mov esp, STACK0
    mov ds, ax
    mov es, ax
    cld
    mov esi, copies
    mov edi, gdt
    mov ecx, tables_end - gdt
    rep movsb
    mov edi, tss
    mov ecx, tss_end - tss
    xor eax, eax
    rep stosb
    mov dword [tss + 4], STACK0
    mov dword [tss + 8], DATA0
    mov dword [tss + 12], STACK1
    mov dword [tss + 16], DATA1
    mov word [tss + 102], 104
    mov edi, tss + 104                  ; I/O map: ports up to FFh, only E9h and 80h..83h are allowed
    mov ecx, 33
    mov al, 0FFh
    rep stosb
    mov byte [tss + 104 + (0E9h >> 3)], 0FFh & ~(1 << (0E9h & 7))
    mov byte [tss + 104 + (80h >> 3)], 0F0h
    mov dword [tss_a + 32], task_a
    mov dword [tss_a + 36], 3002h
    mov dword [tss_a + 40], 0A0A0A0Ah
    mov dword [tss_a + 44], 0C0C0C0Ch
    mov dword [tss_a + 56], STACK_TASK
    mov dword [tss_a + 72], DATA0
    mov dword [tss_a + 76], CODE0
    mov dword [tss_a + 80], DATA0
    mov dword [tss_a + 84], DATA0
    mov dword [tss_a + 4], STACK0
    mov dword [tss_a + 8], DATA0
    mov word [tss_a + 102], 104
    mov word [tss_16 + 14], task_16
    mov word [tss_16 + 16], 2
    mov word [tss_16 + 18], 0A0Ah
    mov word [tss_16 + 26], STACK_TASK
    mov word [tss_16 + 34], DATA0
    mov word [tss_16 + 36], CODE0
    mov word [tss_16 + 38], DATA0
    mov word [tss_16 + 40], DATA0
    mov byte [task_jumps], 0
    xor eax, eax
    lldt ax
    mov fs, ax
    mov gs, ax
    mov ax, TSS0
    ltr ax
    push dword 2
    popfd
    mov [resume], ebp
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    xor edi, edi
    xor ebp, ebp
    jmp [resume]

main:

; --- levels

CASE "IRETD to level 3"
    mov eax, DATA0
    mov es, ax
    mov eax, FLAT3
    mov fs, ax
    mov eax, CODE0
    mov gs, ax
    LEVEL CODE3, DATA3, 3000h
    mov eax, cs
    SHOW eax
    mov eax, ss
    SHOW eax
    SHOW esp
    mov eax, ds                         ; segments of a lower level are taken away
    SHOW eax
    mov eax, es
    SHOW eax
    mov eax, fs
    SHOW eax
    mov eax, gs
    SHOW eax
    SHOW_FLAGS
ENDCASE
CASE "IRETD to level 1"
    LEVEL CODE1, DATA1, 200h
    mov eax, cs
    SHOW eax
    mov eax, DATA3
    mov ds, ax
    mov eax, ds
    SHOW eax
    SHOW_FLAGS
    mov eax, DATA0
    mov ds, ax
ENDCASE
CASE "IRETD to level 3 with the stack of level 0"
    LEVEL CODE3, DATA0, 0
ENDCASE
CASE "IRETD to level 3 without a stack"
    LEVEL CODE3, 0, 0
ENDCASE
CASE "IRETD to code that is not present"
    LEVEL CODE3_ABSENT | 3, DATA3, 0
ENDCASE
CASE "IRETD to a data segment"
    LEVEL DATA3, DATA3, 0
ENDCASE
CASE "RETF to level 3, dropping 8 bytes on both stacks"
    push dword DATA3
    push dword STACK3
    push eax
    push eax
    push dword CODE3
    push dword .outside
    retf 8
.outside:
    SHOW esp
    mov eax, cs
    SHOW eax
ENDCASE
CASE "RETF to an inner level"
    LEVEL3
    push dword CODE0
    push dword start
    retf
ENDCASE
CASE "level 3 loads data of level 0"
    LEVEL3
    mov ax, DATA0
    mov es, ax
ENDCASE
CASE "level 3 loads data of level 3 with RPL 0"
    LEVEL3
    mov ax, DATA3 & ~3
    mov es, ax
    mov eax, es
    SHOW eax
ENDCASE
CASE "level 3 loads a stack with RPL 0"
    LEVEL3
    mov ax, DATA3 & ~3
    mov ss, ax
ENDCASE
CASE "level 3 loads execute-only code"
    LEVEL3
    mov ax, CODE3_EXECUTE
    mov es, ax
ENDCASE
CASE "level 3 loads conforming code of level 0"
    LEVEL3
    mov ax, CONFORMING | 3
    mov es, ax
    SHOW [es:base - 4]
ENDCASE
CASE "level 3 jumps to level 0"
    LEVEL3
    jmp CODE0:start
ENDCASE
CASE "level 3 calls conforming code"
    LEVEL3
    call CONFORMING:.conforming
    SHOW eax
    jmp .after
.conforming:
    mov eax, cs
    retf
.after:
ENDCASE
CASE "level 0 jumps to level 3"
    jmp CODE3:start
ENDCASE

LEVEL3_CASE "level 3: HLT", hlt
LEVEL3_CASE "level 3: LGDT", lgdt [gdt_pointer]
LEVEL3_CASE "level 3: LIDT", lidt [idt_pointer]
LEVEL3_CASE "level 3: LLDT", lldt ax
LEVEL3_CASE "level 3: LTR", ltr ax
LEVEL3_CASE "level 3: LMSW", lmsw ax
LEVEL3_CASE "level 3: CLTS", clts
LEVEL3_CASE "level 3: MOV from CR0", mov eax, cr0
LEVEL3_CASE "level 3: MOV to CR3", mov cr3, eax
LEVEL3_CASE "level 3: MOV from DR7", mov eax, dr7
LEVEL3_CASE "level 3: INVD", invd
LEVEL3_CASE "level 3: WBINVD", wbinvd
LEVEL3_CASE "level 3: INVLPG", invlpg [0]
LEVEL3_CASE "level 3: RDMSR", rdmsr
LEVEL3_CASE "level 3: WRMSR", wrmsr
LEVEL3_CASE "level 3: SGDT", sgdt [scratch]
LEVEL3_CASE "level 3: CPUID", cpuid
LEVEL3_CASE "level 3: RDTSC", rdtsc
CASE "level 3: RDTSC with CR4.TSD"
    mov eax, 4
    mov cr4, eax
    rdtsc
    LEVEL3
    rdtsc
ENDCASE
CASE "level 3: STR, SMSW"
    LEVEL3
    xor eax, eax
    str ax
    SHOW eax
    xor eax, eax
    smsw ax
    and eax, 1
    SHOW eax
ENDCASE

LEVEL3_CASE "IOPL 0: CLI", cli
LEVEL3_CASE "IOPL 0: STI", sti
LEVEL3_CASE "I/O map: allowed port", in al, 80h
LEVEL3_CASE "I/O map: forbidden port", in al, 84h
LEVEL3_CASE "I/O map: allowed dword", in eax, 80h
LEVEL3_CASE "I/O map: half allowed dword", in eax, 81h
LEVEL3_CASE "I/O map: forbidden word", out 0E8h, ax
CASE "I/O map: port past its end"
    LEVEL3
    mov dx, 100h
    in al, dx
ENDCASE
CASE "I/O map: past the end of the task segment"
    LEVEL3
    mov dx, 5000h
    in al, dx
ENDCASE
CASE "I/O map: string instruction"
    LEVEL3
    mov dx, 84h
    mov edi, scratch
    mov ecx, 2
    rep insb
ENDCASE
CASE "I/O map: TSS without one"
    mov word [tss + 102], 0FFFFh
    LEVEL3
    in al, 80h
ENDCASE
CASE "IOPL 3: ports and CLI"
    LEVEL CODE3, DATA3, 3200h
    in al, 84h
    cli
    SHOW_FLAGS
    sti
    nop
    SHOW_FLAGS
ENDCASE
CASE "POPF at level 3, IOPL 0"
    LEVEL CODE3, DATA3, 200h
    push dword 7402h
    popfd
    SHOW_FLAGS
ENDCASE
CASE "POPF at level 3, IOPL 3"
    LEVEL CODE3, DATA3, 3200h
    push dword 0
    popfd
    SHOW_FLAGS
    push dword 200h
    popfd
    SHOW_FLAGS
ENDCASE
CASE "POPF at level 0"
    push dword 7600h
    popfd
    pushfd
    pop ebx
    push dword 0
    popfd
    and ebx, SHOWN_FLAGS
    SHOW ebx
    SHOW_FLAGS
ENDCASE

; --- gates

CASE "INT from level 3"
    LEVEL CODE3, DATA3, 200h
    int 30h
    SHOW_FLAGS
    SHOW esp
ENDCASE
CASE "INT from level 0"
    int 30h
ENDCASE
CASE "INT from level 3, 16-bit gate"
    LEVEL3
    int 31h
    SHOW esp
ENDCASE
CASE "INT from level 3, trap gate"
    LEVEL CODE3, DATA3, 200h
    int 34h
ENDCASE
CASE "INT from level 3, gate for level 0"
    LEVEL3
    int 32h
ENDCASE
CASE "INT from level 3 to level 1"
    LEVEL3
    int 35h
ENDCASE
CASE "INT from level 0 to level 1"
    int 35h
ENDCASE
CASE "INT from level 3 to conforming code"
    LEVEL3
    int 36h
ENDCASE
CASE "INT to a data segment"
    LEVEL3
    int 37h
ENDCASE
CASE "INT with the stack for level 1 not present"
    mov dword [tss + 16], TASK_ABSENT | 1
    LEVEL3
    int 35h
ENDCASE
CASE "INT without a stack for level 1"
    mov dword [tss + 16], 0
    LEVEL3
    int 35h
ENDCASE
CASE "INT with a stack of the wrong level"
    mov dword [tss + 16], DATA0
    LEVEL3
    int 35h
ENDCASE

CASE "call gate, 32-bit"
    LEVEL3
    push dword 11112222h
    push dword 33334444h
    call CALL32 | 3:0
    SHOW esp
    mov eax, cs
    SHOW eax
ENDCASE
CASE "call gate, 16-bit"
    LEVEL3
    push word 1111h
    push word 2222h
    call CALL16 | 3:0
    SHOW esp
ENDCASE
CASE "call gate from level 0"
    push dword 11112222h
    push dword 33334444h
    call CALL32:0
    SHOW esp
ENDCASE
CASE "call gate to level 1"
    LEVEL3
    push dword 55556666h
    call CALL_LEVEL1 | 3:0
    SHOW esp
ENDCASE
CASE "call gate to level 1 from level 0"
    call CALL_LEVEL1:0
ENDCASE
CASE "call gate for level 0"
    LEVEL3
    call CALL_DPL0:0
ENDCASE
CASE "call gate with a wrong RPL"
    call CALL_DPL0 | 3:0
ENDCASE
CASE "call gate that is not present"
    LEVEL3
    call CALL_ABSENT:0
ENDCASE
CASE "call gate to a data segment"
    LEVEL3
    call CALL_DATA:0
ENDCASE
CASE "call gate to conforming code"
    LEVEL3
    call CALL_CONFORMING:0
    SHOW esp
ENDCASE
CASE "jump through a call gate to an inner level"
    LEVEL3
    jmp CALL32 | 3:0
ENDCASE
CASE "jump through a call gate at the same level"
    push dword CODE0
    push dword .returned
    jmp CALL_DPL0:0
.returned:
    SHOW esp
ENDCASE
CASE "call gate, outer stack ends inside the parameters"
    LEVEL3
    mov esp, 0FFFCh
    call CALL32 | 3:0
ENDCASE
CASE "call gate, inner stack too small"
    mov dword [tss + 12], 4
    LEVEL3
    push dword 0
    call CALL_LEVEL1 | 3:0
ENDCASE

; --- looking at descriptors

%macro LOOK 2               ; instruction, selectors with this RPL
    xor ebx, ebx
%%next:
    lea ecx, [ebx + %2]
    mov eax, 0BADh
    %1 eax, ecx
    jnz %%no
    SHOW eax
%%no:
    lea ecx, [ebx + %2]
    mov eax, 0BADh
    %1 eax, ecx
    jz %%yes
    SHOW 0
%%yes:
    add ebx, 8
    cmp ebx, gdt_end - gdt + 8
    jb %%next
%endmacro
%macro VERIFY 1
    xor ebx, ebx
%%next:
    mov ecx, ebx
    %1 cx
    setz al
    movzx eax, al
    SHOW eax
    add ebx, 8
    cmp ebx, gdt_end - gdt + 8
    jb %%next
%endmacro
CASE "LAR at level 0"
    LOOK lar, 0
ENDCASE
CASE "LAR at level 3"
    LEVEL3
    LOOK lar, 0
ENDCASE
CASE "LAR with RPL 3"
    LOOK lar, 3
ENDCASE
CASE "LSL at level 0"
    LOOK lsl, 0
ENDCASE
CASE "LSL at level 3"
    LEVEL3
    LOOK lsl, 0
ENDCASE
CASE "VERR at level 0"
    VERIFY verr
ENDCASE
CASE "VERR at level 3"
    LEVEL3
    VERIFY verr
ENDCASE
CASE "VERW at level 0"
    VERIFY verw
ENDCASE
CASE "VERW at level 3"
    LEVEL3
    VERIFY verw
ENDCASE
CASE "ARPL"
    mov eax, 10h
    mov ebx, 3
    arpl ax, bx
    setz cl
    movzx ecx, cl
    SHOW eax
    SHOW ecx
    arpl ax, bx
    setz cl
    movzx ecx, cl
    SHOW ecx
ENDCASE

; --- tasks

CASE "CALL to a task"
    call TASK_A:0
    call task_state
    SHOW [tss_a + 32 + 8]               ; its EAX was saved
ENDCASE
CASE "CALL to a task, twice"
    call TASK_A:0
    call TASK_A:0
    call task_state
ENDCASE
CASE "JMP to a task and back"
    mov byte [task_jumps], 1
    jmp TASK_A:0
    call task_state
ENDCASE
CASE "CALL through a task gate from level 3"
    LEVEL3
    call TASK_GATE | 3:0
    mov eax, cs
    SHOW eax
    SHOW esp
ENDCASE
CASE "INT through a task gate from level 3"
    LEVEL CODE3, DATA3, 200h
    int 33h
    mov eax, cs
    SHOW eax
    SHOW_FLAGS
ENDCASE
CASE "CALL to a task of level 0 from level 3"
    LEVEL3
    call TASK_A:0
ENDCASE
CASE "fault through a task gate"
    mov word [idt + 13 * 8 + 2], TASK_A
    mov word [idt + 13 * 8 + 4], 8500h
    mov dword [tss_a + 32], task_fault
    xor eax, eax
    mov ax, CODE3_EXECUTE
    mov ds, ax
ENDCASE
CASE "double fault through a task gate"
    mov word [idt + 8 * 8 + 2], TASK_A
    mov word [idt + 8 * 8 + 4], 8500h
    mov dword [tss_a + 32], task_fault
    mov word [idt + 13 * 8 + 4], 0      ; the first fault finds no handler
    xor eax, eax
    mov ax, CODE3_EXECUTE
    mov ds, ax
ENDCASE
CASE "CALL to a 16-bit task"
    call TASK_16:0
    call task_state
    movzx eax, word [tss_16 + 18]
    SHOW eax
ENDCASE
CASE "CALL to the running task"
    call TSS0:0
ENDCASE
CASE "CALL to a task that is not present"
    call TASK_ABSENT:0
ENDCASE
CASE "CALL to a task segment that is too short"
    call TASK_SHORT:0
ENDCASE
CASE "JMP through a task gate to a data segment"
    jmp TASK_GATE_BAD:0
ENDCASE
TASK_CASE "task without CS", mov dword [tss_a + 76], 0
TASK_CASE "task with data in CS", mov dword [tss_a + 76], DATA0
TASK_CASE "task with CS not present", mov dword [tss_a + 76], CODE3_ABSENT | 3
TASK_CASE "task without SS", mov dword [tss_a + 80], 0
TASK_CASE "task with SS of another level", mov dword [tss_a + 80], DATA3
TASK_CASE "task with execute-only DS", mov dword [tss_a + 84], CODE3_EXECUTE
TASK_CASE "task with a wrong LDT", mov dword [tss_a + 96], DATA0
TASK_CASE "task with EIP past the limit", mov dword [tss_a + 32], 12345678h
TASK_CASE "task with the debug trap", mov byte [tss_a + 100], 1
CASE "task with an LDT"
    mov dword [tss_a + 96], LDT0
    mov dword [tss_a + 72], 0Ch
    mov dword [tss_a + 32], .inside
    call TASK_A:0
    jmp .after
.inside:
    xor eax, eax
    sldt ax
    SHOW eax
    SHOW [es:0]
    iretd
.after:
    xor eax, eax
    sldt ax
    SHOW eax
ENDCASE
CASE "task at level 3"
    mov dword [tss_a + 76], CODE3
    mov dword [tss_a + 80], DATA3
    mov dword [tss_a + 84], DATA3
    mov dword [tss_a + 72], 0
    mov dword [tss_a + 32], .inside
    call TASK_A:0
    mov eax, cs
    SHOW eax
    jmp .after
.inside:
    mov eax, cs
    SHOW eax
    iretd
.after:
ENDCASE
CASE "IRETD with NT and no task to return to"
    push dword 4000h
    popfd
    iretd
ENDCASE
CASE "IRETD with NT to a task that is not busy"
    mov word [tss], TASK_A
    push dword 4000h
    popfd
    iretd
ENDCASE
CASE "task in virtual 8086 mode"
    movzx eax, word [real_cs]
    mov [tss_a + 72], eax
    mov [tss_a + 76], eax
    mov [tss_a + 80], eax
    mov [tss_a + 84], eax
    mov dword [tss_a + 36], 23002h
    mov dword [tss_a + 32], .inside
    call TASK_A:0
    SHOW 600Dh
bits 16
.inside:
    mov eax, [base - 4]
    int 2Eh
bits 32
ENDCASE

; --- virtual 8086 mode

CASE "V86: segments, stack, flags"
    V86 3200h
    push ds
    pop es
    mov eax, [es:base - 4]
    mov ebx, esp
    mov cx, cs
    mov dx, ds
    sub cx, dx
    mov dx, 0
    int 2Eh
bits 32
ENDCASE
CASE "V86: IRETD with something in the upper half of EIP"  ; Windows 2000 does that
    movzx eax, word [real_cs]
    push dword 0
    push dword 0
    push eax
    push dword 0
    push eax
    push dword STACK_V86
    push dword 23202h
    push eax
    mov ebx, .on
    or ebx, 0C0000000h
    push ebx
    iretd
bits 16
.on:
    mov eax, 600Dh
    xor ebx, ebx
    int 2Eh
bits 32
ENDCASE
CASE "V86: PUSHF, POPF, CLI, IRET with IOPL 3"
    V86 3200h
    pushfd
    pop ebx
    push word 7000h                     ; IOPL stays, IF goes
    popf
    pushf
    pop cx
    push word 200h
    push cs
    push word .returned
    iret
.returned:
    pushf
    pop dx
    and ebx, SHOWN_FLAGS
    and ecx, SHOWN_FLAGS
    and edx, SHOWN_FLAGS
    int 2Eh
bits 32
ENDCASE
CASE "V86: far call"
    mov ax, [real_cs]
    mov [.segment], ax
    V86 3000h
    db 9Ah                              ; call real_cs:.far
    dw .far
.segment:
    dw 0
    int 2Eh
.far:
    mov ax, 77h
    retf
bits 32
ENDCASE
CASE "V86: INT to level 0 and back"
    V86 3200h
    int 30h
    mov eax, 600Dh
    int 2Eh
bits 32
ENDCASE
CASE "V86: INT to level 1"
    V86 3000h
    int 35h
bits 32
ENDCASE
CASE "V86: INT through a task gate"
    V86 3000h
    int 33h
    mov eax, 600Dh
    int 2Eh
bits 32
ENDCASE
IOPL_CASE "V86, IOPL 0: CLI", cli
IOPL_CASE "V86, IOPL 0: STI", sti
IOPL_CASE "V86, IOPL 0: PUSHF", pushf
IOPL_CASE "V86, IOPL 0: POPF", popf
IOPL_CASE "V86, IOPL 0: INT", int 30h
IOPL_CASE "V86, IOPL 0: INT3", int3
IOPL_CASE "V86, IOPL 0: IRET", iret
IOPL_CASE "V86, IOPL 0: allowed port", in al, 80h
%macro V86_CASE 2+
CASE %1
    V86 3000h
    %2
    mov eax, 600Dh
    int 2Eh
bits 32
ENDCASE
%endmacro
V86_CASE "V86, IOPL 3: allowed port", in al, 80h
V86_CASE "V86, IOPL 3: forbidden port", in al, 84h
V86_CASE "V86: HLT", hlt
V86_CASE "V86: LLDT", lldt ax
V86_CASE "V86: ARPL", arpl ax, bx
V86_CASE "V86: LAR", lar eax, ebx
V86_CASE "V86: MOV to CR0", mov cr0, eax
V86_CASE "V86: LGDT", lgdt [0]
V86_CASE "V86: SMSW", smsw ax
V86_CASE "V86: word at FFFF", mov ax, [0FFFFh]
V86_CASE "V86: address above FFFF", mov al, [dword 10000h]
V86_CASE "V86: undefined instruction", ud2
V86_CASE "V86: divide by zero", aam 0

; --- paging

%macro PAGING 1             ; bits for CR0
    call page_tables
    mov eax, DIRECTORY
    mov cr3, eax
    mov eax, 10h                        ; 4 MB pages
    mov cr4, eax
    mov eax, cr0
    or eax, 80000000h | (%1)
    mov cr0, eax
    jmp %%on
%%on:
    mov ax, FLAT3
    mov es, ax
%endmacro
%macro PAGE_CASE 4          ; level, WP, write, address
CASE "page"
    SHOW ((%1) << 28) | ((%2) << 24) | ((%3) << 20)
    SHOW %4
    PAGING (%2) << 16
%if %1
    LEVEL CODE3, DATA3, 0
    mov ax, FLAT3
    mov es, ax
%endif
%if %3
    mov byte [es:%4], 0
%else
    mov al, [es:%4]
%endif
    SHOW 600Dh
ENDCASE
%endmacro
%assign level 0
%rep 2
%assign wp 0
%rep 2
%assign write 0
%rep 2
%assign directory 1
%rep 4
%assign page 0
%rep 5
    PAGE_CASE level, wp, write, (directory << 22) + (page << 12) + 8
%assign page page + 1
%endrep
%assign directory directory + 1
%endrep
%assign write write + 1
%endrep
%assign wp wp + 1
%endrep
%assign level level + 3
%endrep

CASE "accessed and dirty bits"
    PAGING 0
    mov al, [es:400000h]
    call page_bits
    mov [es:400000h], al
    call page_bits
ENDCASE
CASE "accessed and dirty bits after a fault"
    PAGING 10000h
    mov eax, .next
    mov [resume], eax
    mov [es:401000h], al
.next:
    mov ax, FLAT0
    mov es, ax
    mov eax, [es:TABLE1 + 4]
    SHOW eax
ENDCASE
CASE "4 MB page"
    PAGING 0
    mov eax, [es:1400000h + PAGES + 4]
    SHOW eax
    mov eax, [es:DIRECTORY + 5 * 4]
    SHOW eax
    mov dword [es:1400000h + PAGES + 4], 4B4B4B4Bh
    mov eax, [es:PAGES + 4]
    SHOW eax
    mov eax, [es:DIRECTORY + 5 * 4]
    SHOW eax
ENDCASE
CASE "4 MB page without CR4.PSE is a table"
    PAGING 0
    xor eax, eax
    mov cr4, eax
    mov eax, cr3
    mov cr3, eax
    mov dword [es:DIRECTORY + 5 * 4], TABLE1 | 87h
    mov eax, [es:1400000h + 4]
    SHOW eax
ENDCASE
CASE "write across two pages, the second not present"
    PAGING 0
    mov dword [es:403FFEh], 12345678h
ENDCASE
CASE "and the first page was not changed"
    call page_tables
    mov ax, FLAT0
    mov es, ax
    movzx eax, word [es:PAGES + 3FFEh]
    SHOW eax
ENDCASE
CASE "read across two pages"
    PAGING 0
    mov dword [es:400FFEh], 12345678h
    movzx eax, word [es:PAGES + 0FFEh]
    SHOW eax
    movzx eax, word [es:PAGES + 1000h]
    SHOW eax
    mov eax, [es:400FFEh]
    SHOW eax
ENDCASE
CASE "read and change on a read-only page"
    PAGING 10000h
    add dword [es:401004h], 1
ENDCASE
CASE "INVLPG"
    PAGING 0
    mov eax, [es:400004h]
    SHOW eax
    mov dword [es:TABLE1], (PAGES + 5000h) | 7
    invlpg [es:400004h]
    mov eax, [es:400004h]
    SHOW eax
ENDCASE
CASE "MOV to CR3 forgets old pages"
    PAGING 0
    mov eax, [es:400004h]
    mov dword [es:TABLE1], (PAGES + 5000h) | 7
    mov eax, cr3
    mov cr3, eax
    mov eax, [es:400004h]
    SHOW eax
ENDCASE
CASE "code on a page that is not present"
    PAGING 0
    LEVEL3
    jmp FLATCODE3:404010h
ENDCASE
CASE "code of level 3 on a page of level 0"
    PAGING 0
    LEVEL3
    jmp FLATCODE3:402010h
ENDCASE
CASE "REP STOSD into a page that is not present"
    PAGING 0
    mov eax, .next
    mov [resume], eax
    mov edi, 403FF0h
    mov ecx, 8
    rep stosd
.next:
    SHOW [saved_ecx]
    SHOW [saved_edi]
ENDCASE
CASE "page fault while a fault is delivered"
    mov word [idt + 8 * 8 + 2], TASK_A  ; page fault without a stack: double fault, which has its own task
    mov word [idt + 8 * 8 + 4], 8500h
    mov dword [tss_a + 32], task_fault
    mov dword [tss_a + 28], DIRECTORY
    mov dword [tss + 28], DIRECTORY
    PAGING 0
    mov ax, FLAT0
    mov ss, ax
    mov esp, 404800h
    push eax
ENDCASE

; --- control registers and other instructions

CASE "CR0: PG without PE"
    mov eax, cr0
    and al, 0FEh
    or eax, 80000000h
    mov cr0, eax
ENDCASE
CASE "CR0: NW without CD"
    mov eax, cr0
    and eax, 0BFFFFFFFh
    or eax, 20000000h
    mov cr0, eax
ENDCASE
CASE "CR4: reserved bit"
    mov eax, 80000000h
    mov cr4, eax
ENDCASE
CASE "MOV to CR1"
    db 0Fh, 22h, 0C8h
ENDCASE
CASE "LMSW cannot leave protected mode"
    xor eax, eax
    lmsw ax
    mov eax, cr0
    and eax, 0Fh
    SHOW eax
ENDCASE
CASE "CMPXCHG8B"
    mov dword [scratch], 1
    mov dword [scratch + 4], 2
    mov eax, 1
    mov edx, 3
    mov ebx, 5
    mov ecx, 6
    cmpxchg8b [scratch]
    setz bl
    movzx ebx, bl
    SHOW ebx
    SHOW eax
    SHOW edx
    mov ebx, 5
    cmpxchg8b [scratch]
    setz bl
    movzx ebx, bl
    SHOW ebx
    SHOW [scratch]
    SHOW [scratch + 4]
ENDCASE
CASE "CMPXCHG8B with a register"
    db 0Fh, 0C7h, 0C8h
ENDCASE
CASE "alignment check at level 3"
    mov eax, cr0
    or eax, 40000h
    mov cr0, eax
    push dword 40000h
    popfd
    mov eax, [scratch + 1]
    LEVEL CODE3, DATA3, 40000h
    mov ax, DATA3
    mov ds, ax
    mov eax, [scratch]
    mov al, [scratch + 1]
    mov ax, [scratch + 1]
ENDCASE

; --- the coprocessor's faults

CASE "coprocessor: CR0.EM"
    mov eax, cr0
    or al, 4
    mov cr0, eax
    fninit
ENDCASE
CASE "coprocessor: CR0.TS"
    mov eax, cr0
    or al, 8
    mov cr0, eax
    fninit
ENDCASE
CASE "coprocessor: WAIT with TS and without MP"
    mov eax, cr0
    or al, 8
    mov cr0, eax
    fwait
    SHOW 600Dh
ENDCASE
CASE "coprocessor: WAIT with TS and MP"
    mov eax, cr0
    or al, 0Ah
    mov cr0, eax
    fwait
ENDCASE
CASE "coprocessor: error with CR0.NE"
    mov eax, cr0
    or al, 20h
    mov cr0, eax
    fninit
    mov word [scratch], 37Bh            ; divide by zero is not masked
    fldcw [scratch]
    fld1
    fldz
    fdivp st1, st0
    fnstsw ax
    movzx eax, ax
    SHOW eax
    fld1
ENDCASE
CASE "coprocessor: after the error"
    fninit
    fnstsw ax
    movzx eax, ax
    SHOW eax
    fnstcw [scratch]
    movzx eax, word [scratch]
    SHOW eax
ENDCASE

; --- breakpoints

%macro COUNT 0              ; from now on #DB only counts
    mov word [idt + 8], count_debug
    mov dword [hits], 0
    mov dword [seen], 0
%endmacro
%macro BREAKPOINT 2         ; offset in this program, DR7
    mov eax, %1
    add eax, [base]
    mov dr0, eax
    mov eax, %2
    mov dr7, eax
%endmacro
CASE "breakpoint on code"
    BREAKPOINT .here, 2h
    nop
.here:
    nop
ENDCASE
CASE "breakpoint on code goes on with RF"
    COUNT
    BREAKPOINT .here, 2h
    mov ecx, 3
.here:
    dec ecx
    jnz .here
    SHOW [hits]
    SHOW [seen]
ENDCASE
CASE "breakpoint on writes"
    COUNT
    BREAKPOINT scratch + 4, 0D0002h
    mov eax, [scratch + 4]
    mov byte [scratch + 3], 1
    mov byte [scratch + 8], 1
    SHOW [hits]
    mov byte [scratch + 7], 1
    SHOW [hits]
    mov dword [scratch + 1], 1
    SHOW [hits]
    add dword [scratch + 4], 1
    SHOW [hits]
    SHOW [seen]
ENDCASE
CASE "breakpoint on reads and writes"
    COUNT
    BREAKPOINT scratch + 4, 0F0002h
    mov eax, [scratch + 4]
    SHOW [hits]
    mov [scratch + 4], eax
    SHOW [hits]
    push dword [scratch + 4]
    pop eax
    SHOW [hits]
ENDCASE
CASE "breakpoint on a write, where it reports"
    BREAKPOINT scratch + 4, 0D0002h
    mov dword [scratch + 4], 1
    nop
ENDCASE
CASE "two breakpoints, one enabled"
    BREAKPOINT scratch + 4, 0D0D0002h & 0FFFFFFFFh
    mov eax, scratch + 4
    add eax, [base]
    mov dr1, eax
    mov eax, 0DD0002h
    mov dr7, eax
    mov dword [scratch + 4], 1
ENDCASE
CASE "single steps"
    COUNT
    push dword 100h
    popfd
    nop
    nop
    push dword 0
    popfd
    SHOW [hits]
    SHOW [seen]
ENDCASE
CASE "single step over INT"
    COUNT
    push dword 102h
    popfd
    int 30h
    push dword 0
    popfd
    SHOW [hits]
ENDCASE
CASE "DR7.GD"
    COUNT                               ; not the first fault itself: Bochs has no RF there, the Intel manual does
    mov eax, 2000h
    mov dr7, eax
    mov eax, dr6
    SHOW [hits]
    SHOW [seen]
ENDCASE
CASE "DR7: fixed bits"
    xor eax, eax
    mov dr7, eax
    mov eax, dr7
    SHOW eax
    mov eax, dr6
    SHOW eax
ENDCASE
CASE "a task switch clears the local breakpoints"
    BREAKPOINT scratch + 4, 0D0303h
    mov byte [task_jumps], 0
    call TASK_A:0
    mov eax, dr7
    SHOW eax
ENDCASE

; --- back to real mode

    jmp CODE16:leave16
bits 16
leave16:
    mov ax, STACK3_16 & ~3
    mov ax, DATA16
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov eax, cr0
    and al, 0FEh
    mov cr0, eax
    db 0EAh                             ; jmp real_cs:real
    dw real
real_cs dw 0
real:
    mov ax, cs
    mov ds, ax
    mov ss, [real_ss]
    mov sp, [real_sp]
    lidt [real_idt]
    mov al, '#'
    out 0E9h, al
    mov al, 10
    out 0E9h, al
    sti
    mov ax, 4C00h
    int 21h

bits 32
; --- routines

    OUTPUT

task_state:                             ; after a task has come back
    push eax
    xor eax, eax
    str ax
    SHOW eax
    SHOW_BYTE [gdt + TSS0 + 5]
    SHOW_BYTE [gdt + TASK_A + 5]
    SHOW_BYTE [gdt + TASK_16 + 5]
    SHOW_FLAGS
    mov eax, cr0
    and eax, 8
    SHOW eax
    pop eax
    ret

task_16:                                ; the upper halves of its registers are not defined
    movzx esp, sp
    movzx eax, ax
    movzx ecx, cx
task_a:
    SHOW eax
    SHOW ecx
    SHOW esp
    SHOW_FLAGS
    mov eax, cr0
    and eax, 8
    SHOW eax
    clts
    SHOW_BYTE [gdt + TSS0 + 5]
    SHOW_BYTE [gdt + TASK_A + 5]
    xor eax, eax
    str ax
    SHOW eax
    mov ebx, tss_a
    cmp eax, TASK_A
    je .link
    mov ebx, tss_16
.link:
    movzx eax, word [ebx]
    SHOW eax
    mov eax, 0A5A5h
    cmp byte [task_jumps], 0
    jne .jump
    iretd
    jmp task_a
.jump:
    jmp TSS0:0

task_fault:                             ; a task for a fault with an error code
    mov esi, .name
    call puts
    pop eax
    SHOW eax
    SHOW_FLAGS
    movzx eax, word [tss_a]
    SHOW eax
    mov eax, [tss + 32]
    sub eax, [case_at]
    SHOW eax
    mov eax, [tss + 36]
    and eax, SHOWN_FLAGS
    SHOW eax
    SHOW [tss + 56]
    jmp [resume]
.name db 'task', 0

page_tables:                            ; the first 4 MB as they are, then the same small table three times, a hole, a 4 MB page
    pushad
    push es
    mov ax, FLAT0
    mov es, ax
    mov edi, DIRECTORY
    mov ecx, 3 * 1024
    xor eax, eax
    rep stosd
    mov dword [es:DIRECTORY], TABLE0 | 7
    mov dword [es:DIRECTORY + 4], TABLE1 | 7
    mov dword [es:DIRECTORY + 8], TABLE1 | 5
    mov dword [es:DIRECTORY + 12], TABLE1 | 3
    mov dword [es:DIRECTORY + 20], 87h
    mov edi, TABLE0
    mov ecx, 1024
    mov eax, 7
.next:
    stosd
    add eax, 1000h
    loop .next
    mov dword [es:TABLE1], PAGES | 7
    mov dword [es:TABLE1 + 4], (PAGES + 1000h) | 5
    mov dword [es:TABLE1 + 8], (PAGES + 2000h) | 3
    mov dword [es:TABLE1 + 12], (PAGES + 3000h) | 1
    mov edi, PAGES                      ; every page starts with its number
    mov ecx, 8
    xor eax, eax
.mark:
    mov [es:edi], eax
    mov dword [es:edi + 4], 11111111h
    mov dword [es:edi + 0FFCh], 22222222h
    add eax, 1
    add edi, 1000h
    loop .mark
    mov dword [es:PAGES + 5004h], 55555555h
    pop es
    popad
    ret

page_bits:
    push eax
    mov eax, [es:TABLE1]
    SHOW eax
    mov eax, [es:DIRECTORY + 4]
    SHOW eax
    pop eax
    ret

; Targets of gates

gate_target:                            ; two parameters
    mov eax, cs
    SHOW eax
    mov eax, ss
    SHOW eax
    SHOW esp
    SHOW [esp + 8]
    SHOW [esp + 12]
    retf 8
gate_target16:
    mov eax, ss
    SHOW eax
    SHOW esp
    SHOW [esp + 4]
    SHOW [esp + 8]
    o16 retf 4
gate_simple:
    mov eax, cs
    SHOW eax
    SHOW esp
    retf
level1:                                 ; one parameter
    mov eax, cs
    SHOW eax
    mov eax, ss
    SHOW eax
    SHOW esp
    SHOW [esp + 8]
    retf 4

show_frame:                             ; interrupt handler: prints where it came from
    pushad
    mov ebp, esp
    mov eax, cs
    SHOW eax
    SHOW esp
    SHOW_FLAGS
    mov eax, [ss:ebp + 40]
    and eax, SHOWN_FLAGS
    SHOW eax
    test eax, 20000h
    jnz .outer
    mov eax, [ss:ebp + 36]
    SHOW eax
    and al, 3
    mov cx, cs
    and cl, 3
    cmp al, cl
    je .end
.outer:
    SHOW [ss:ebp + 44]
    mov eax, ds                         ; empty when it was V86 mode
    SHOW eax
.end:
    popad
    iretd
show_frame16:
    push eax
    SHOW esp
    movzx eax, word [ss:esp + 6]
    SHOW eax
    movzx eax, word [ss:esp + 10]
    SHOW eax
    movzx eax, word [ss:esp + 12]
    SHOW eax
    pop eax
    iretw

leave_v86:                              ; ends a case that runs 16-bit code
    push gs
    push fs
    push es
    push ds
    push edx
    push ecx
    push ebx
    push eax
    mov ax, DATA0
    mov ds, ax
    SHOW [esp]
    SHOW [esp + 4]
    SHOW [esp + 8]
    SHOW [esp + 12]
    SHOW [esp + 16]
    SHOW [esp + 20]
    jmp [resume]

count_debug:
    push eax
    push ds
    mov ax, DATA0
    mov ds, ax
    inc dword [hits]
    mov eax, dr6
    or [seen], eax
    xor eax, eax
    mov dr6, eax
    pop ds
    pop eax
    or dword [esp + 8], 10000h
    iretd

; Faults

stubs:
%assign n 0
%rep 32
%if n = 8 || (n >= 10 && n <= 14) || n = 17
    nop
    nop
%else
    push byte 0                         ; stands for the error code
%endif
    push byte n
    jmp near fault
%assign n n + 1
%endrep
STUB equ ($ - stubs) / 32

fault:                                  ; vector, error code, where, flags, CS, stack; then CR2 or DR6
    mov ax, DATA0
    mov ds, ax
    mov es, ax
    cld
    mov [saved_ecx], ecx
    mov [saved_edi], edi
    mov ebp, esp
    mov esi, fault_name
    call puts
    SHOW [ebp]
    SHOW [ebp + 4]
    mov eax, [ebp + 8]
    sub eax, [case_at]
    SHOW eax
    mov eax, [ebp + 16]
    and eax, SHOWN_FLAGS
    SHOW eax
    test eax, 20000h
    jnz .v86
    movzx eax, word [ebp + 12]
    SHOW eax
    test al, 3
    jz .same
    movzx eax, word [ebp + 24]
    SHOW eax
.v86:
    SHOW [ebp + 20]
.same:
    SHOW ebp
    cmp dword [ebp], 14
    jne .no_page
    mov eax, cr2
    SHOW eax
.no_page:
    cmp dword [ebp], 1
    jne .no_debug
    mov eax, dr6
    SHOW eax
    mov eax, dr7
    SHOW eax
.no_debug:
    jmp [resume]

; --- data

align 4
    dd 0CAFE1234h
base dd 0
real_ss dw 0
real_sp dw 0
case_at dd 0
resume dd 0
saved_ecx dd 0
saved_edi dd 0
hits dd 0
seen dd 0
task_jumps dd 0
real_idt dw 3FFh
    dd 0
gdt_pointer dw gdt_end - gdt - 1
    dd 0
idt_pointer dw idt_end - idt - 1
    dd 0

align 8
gdt:
    dq 0
    DESCRIPTOR 0FFFFh, 9Ah, 4           ; 08 this program as 32-bit code
    DESCRIPTOR 0FFFFh, 92h, 4           ; 10 this program as data, 32-bit stack
    DESCRIPTOR 0FFFFh, 9Ah, 0           ; 18 this program as 16-bit code
    DESCRIPTOR 0FFFFFh, 92h, 0Ch        ; 20 all memory
    DESCRIPTOR 0FFFFh, 0FAh, 4          ; 28 code of level 3
    DESCRIPTOR 0FFFFh, 0F2h, 4          ; 30 data of level 3
    DESCRIPTOR 0FFFFh, 0BAh, 4          ; 38 code of level 1
    DESCRIPTOR 0FFFFh, 0B2h, 4          ; 40 data of level 1
    DESCRIPTOR 0FFFFh, 9Eh, 4           ; 48 conforming code
    DESCRIPTOR 0FFFFFh, 0F2h, 0Ch       ; 50 all memory for level 3
    DESCRIPTOR 103 + 33, 89h, 0         ; 58 the main task
    DESCRIPTOR 103, 89h, 0              ; 60 another task
    DESCRIPTOR 43, 81h, 0               ; 68 a 16-bit task
    DESCRIPTOR 103, 09h, 0              ; 70 not present
    DESCRIPTOR 102, 89h, 0              ; 78 too short
    GATE gate_target, CODE0, 0ECh, 2    ; 80
    GATE gate_target16, CODE0, 0E4h, 2  ; 88
    GATE gate_simple, CODE0, 8Ch, 0     ; 90
    GATE level1, CODE1, 0ECh, 1         ; 98
    GATE gate_simple, CODE0, 6Ch, 0     ; A0
    GATE gate_simple, DATA0, 0ECh, 0    ; A8
    GATE 0, TASK_A, 0E5h, 0             ; B0
    DESCRIPTOR 0Fh, 82h, 0              ; B8 LDT
    DESCRIPTOR 0FFFFh, 7Ah, 4           ; C0 code of level 3, not present
    DESCRIPTOR 0FFFFh, 0F8h, 4          ; C8 code of level 3, execute-only
    GATE gate_simple, CONFORMING, 0ECh, 0  ; D0
    DESCRIPTOR 0FFFFFh, 0FAh, 0Ch       ; D8 all memory as code of level 3
    DESCRIPTOR 0FFFFh, 0F2h, 0          ; E0 data of level 3, 16-bit stack
    GATE 0, DATA0, 0E5h, 0              ; E8
    DESCRIPTOR 0FFFFh, 92h, 0           ; F0 data for the way back to real mode
DATA16 equ 0F0h
gdt_end:
ldt:
    dq 0
    DESCRIPTOR 3Fh, 92h, 4              ; 0C "marker"
align 8
idt:
    times 2Eh dq 0
    GATE leave_v86, CODE0, 0EEh, 0      ; 2E
    GATE back, CODE0, 0EEh, 0           ; 2F
    GATE show_frame, CODE0, 0EEh, 0     ; 30
    GATE show_frame16, CODE0, 0E6h, 0   ; 31
    GATE show_frame, CODE0, 8Eh, 0      ; 32
    GATE 0, TASK_A, 0E5h, 0             ; 33
    GATE show_frame, CODE0, 0EFh, 0     ; 34
    GATE show_frame, CODE1, 0EEh, 0     ; 35
    GATE show_frame, CONFORMING, 0EEh, 0  ; 36
    GATE show_frame, DATA0, 0EEh, 0     ; 37
idt_end:
tables_end:

with_base:
    dw gdt + 08h, 0, gdt + 10h, 0, gdt + 18h, 0, gdt + 28h, 0, gdt + 30h, 0, gdt + 38h, 0, gdt + 40h, 0, gdt + 48h, 0
    dw gdt + TSS0, tss, gdt + TASK_A, tss_a, gdt + TASK_16, tss_16, gdt + TASK_ABSENT, tss_a, gdt + TASK_SHORT, tss_a
    dw gdt + LDT0, ldt, gdt + 0C0h, 0, gdt + 0C8h, 0, gdt + 0E0h, 0, gdt + 0F0h, 0, ldt + 8, base - 4, 0

align 8
absolute $
copies resb tables_end - gdt
alignb 8
tss resb 104 + 33
alignb 8
tss_a resb 104
tss_16 resb 44
tss_end:
scratch resb 64
end_of_program:
