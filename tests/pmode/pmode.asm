; Protected mode at privilege level 0: segments, limits, faults, gates, LDT, and the way back to real mode.
; Prints one line per case to port E9h. A DOS .COM file, so the same program also runs in other emulators:
; expected.txt was compared with Bochs, see tools/bochs_compare.sh. Ends with a line that starts with #.
cpu 586                         ; NASM counts CMPXCHG as 586. Nothing newer than a 486 is used
org 100h
bits 16

%macro CASE 1               ; prints the name. A fault prints vector, error code and place, then goes to ENDCASE
%push case
    mov esi, %$name
    call puts
    mov dword [case_at], %$code
    mov dword [resume], %$done
    jmp near %$code
%$name: db %1, 0
%$code:
%endmacro
%macro ENDCASE 0
%$done:
    mov ebp, %$end
    jmp reset
%$end:
%pop
%endmacro
%macro SHOW 1
    push dword %1
    call show
%endmacro
%macro DESCRIPTOR 3         ; limit, access byte, flags (4 = 16-bit bytes, C = 32-bit pages...). Base is filled in at run time
    dw (%1) & 0FFFFh, 0
    db 0, %2, ((%3) << 4) | (((%1) >> 16) & 15), 0
%endmacro

start:
    cli
    cld
    mov ax, cs
    mov ds, ax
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
    mov di, idt                         ; 32 gates for the faults
    mov ax, stubs
    mov cx, 32
.gate:
    mov [di], ax
    mov word [di + 2], 08h
    mov word [di + 4], 8E00h
    add di, 8
    add ax, STUB
    loop .gate
    lgdt [gdt_pointer]
    lidt [idt_pointer]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp dword 08h:main

bits 32
main:
    mov ebp, .ready
    jmp reset.quiet
.ready:

CASE "flat segment above 1 MB"
    mov ax, 20h
    mov es, ax
    mov ebx, 1F0000h
    mov dword [es:ebx], 12345678h
    SHOW [es:ebx]
ENDCASE

CASE "last bytes of a small segment"
    mov ax, 28h
    mov es, ax
    mov dword [es:0Ch], 0A1B2C3D4h
    movzx eax, byte [es:0Fh]
    SHOW eax
ENDCASE
CASE "dword across the limit"
    mov ax, 28h
    mov es, ax
    mov eax, [es:0Dh]
ENDCASE
CASE "byte past the limit"
    mov ax, 28h
    mov es, ax
    mov [es:10h], al
ENDCASE

CASE "read-only segment, read"
    mov ax, 30h
    mov es, ax
    movzx eax, byte [es:start]
    SHOW eax
ENDCASE
CASE "read-only segment, write"
    mov ax, 30h
    mov es, ax
    mov [es:scratch], al
ENDCASE
CASE "read-only segment, read and change"
    mov ax, 30h
    mov es, ax
    add dword [es:scratch], 1
ENDCASE

CASE "null selector, load"
    mov ax, 3
    mov es, ax
    mov eax, es
    SHOW eax
ENDCASE
CASE "null selector, use"
    xor eax, eax
    mov es, ax
    mov eax, [es:scratch]
ENDCASE
CASE "null selector in SS"
    xor eax, eax
    mov ss, ax
ENDCASE
CASE "segment not present"
    mov ax, 38h
    mov es, ax
ENDCASE
CASE "segment not present, POP"
    push dword 38h
    pop fs
ENDCASE
CASE "stack segment not present"
    mov ax, 38h
    mov ss, ax
ENDCASE
CASE "read-only stack segment"
    mov ax, 30h
    mov ss, ax
ENDCASE
CASE "stack segment with a wrong RPL"
    mov ax, 13h
    mov ss, ax
ENDCASE
CASE "selector outside the GDT"
    mov ax, gdt_end - gdt
    mov gs, ax
ENDCASE
CASE "system descriptor in DS"
    mov ax, 60h
    mov ds, ax
ENDCASE
CASE "execute-only segment in DS"
    mov ax, 48h
    mov ds, ax
ENDCASE
CASE "data segment of level 3"
    mov ax, 5Bh
    mov es, ax
    mov eax, es
    SHOW eax
ENDCASE

CASE "expand-down segment, inside"
    mov ax, 40h
    mov es, ax
    mov byte [es:8000h], 5
    movzx eax, byte [es:8000h]
    mov al, [es:0FFFFh]
    mov al, 7
    SHOW eax
ENDCASE
CASE "expand-down segment, below"
    mov ax, 40h
    mov es, ax
    mov al, [es:7FFFh]
ENDCASE
CASE "expand-down segment, above"
    mov ax, 40h
    mov es, ax
    mov eax, [es:0FFFEh]
ENDCASE

CASE "read through CS"
    movzx eax, byte [cs:start]
    SHOW eax
ENDCASE
CASE "write through CS"
    mov [cs:scratch], al
ENDCASE

CASE "descriptor gets its accessed bit"
    movzx eax, byte [gdt + 80h + 5]
    SHOW eax
    mov ax, 80h
    mov es, ax
    movzx eax, byte [gdt + 80h + 5]
    SHOW eax
ENDCASE

CASE "jump to a data segment"
    jmp 10h:0
ENDCASE
CASE "jump past the limit"
    jmp 08h:12345678h
ENDCASE
CASE "jump to a null selector"
    jmp 0:0
ENDCASE
CASE "jump to code that is not present"
    jmp 88h:0
ENDCASE
CASE "call into conforming code"
    call 50h:.conforming
    SHOW eax
    jmp short .after
.conforming:
    mov eax, cs
    retf
.after:
ENDCASE
CASE "RETF that drops 8 bytes"
    mov ebx, esp
    push eax
    push eax
    call 08h:.far
    sub ebx, esp
    SHOW ebx
    jmp short .after2
.far:
    retf 8
.after2:
ENDCASE

CASE "16-bit code"
    mov ebx, esp
    jmp 18h:.code16
bits 16
.code16:
    push ax
    sub ebx, esp
    pop ax
    mov ax, 0FFFFh
    add ax, 2
    jmp dword 08h:.back
bits 32
.back:
    movzx eax, ax
    SHOW ebx
    SHOW eax
ENDCASE

CASE "16-bit stack segment"
    mov ebx, 0FFFF0000h + stack_top
    mov eax, 70h
    mov ss, ax
    mov esp, ebx
    push eax
    mov ecx, esp
    mov eax, 10h
    mov ss, ax
    mov esp, stack_top
    sub ebx, ecx
    SHOW ebx
ENDCASE
CASE "stack segment limit"
    mov eax, 78h
    mov ss, ax
    mov esp, 100h
    mov ebp, 0FEh
    mov eax, [ebp]
ENDCASE

CASE "REP MOVSB stops at the limit"
    mov ax, 28h
    mov es, ax
    mov esi, scratch
    xor edi, edi
    mov ecx, 25h
    mov byte [registers], 1
    rep movsb
ENDCASE

CASE "INT through a 32-bit gate"
    mov ebx, esp
    int 30h
    SHOW eax
    sub ebx, esp
    SHOW ebx
ENDCASE
CASE "INT through a 16-bit gate"
    mov ebx, esp
    int 31h
    SHOW eax
    sub ebx, esp
    SHOW ebx
ENDCASE
CASE "INT with an empty gate"
    int 32h
ENDCASE
CASE "INT with a gate that is not present"
    int 33h
ENDCASE
CASE "INT past the end of the table"
    int 40h
ENDCASE
CASE "INT3"
    int3
ENDCASE
CASE "divide by zero"
    xor ecx, ecx
    div ecx
ENDCASE
CASE "BOUND"
    mov eax, 5
    bound eax, [bounds]
ENDCASE
CASE "undefined instruction"
    db 0Fh, 0Bh
ENDCASE

CASE "LDT"
    mov ax, 60h
    lldt ax
    sldt eax
    and eax, 0FFFFh
    SHOW eax
    mov ax, 0Ch
    mov es, ax
    mov dword [scratch], 0CAFE1234h
    SHOW [es:0]
ENDCASE
CASE "selector outside the LDT"
    mov ax, 14h
    mov es, ax
ENDCASE
CASE "LLDT with a data segment"
    mov ax, 10h
    lldt ax
ENDCASE
CASE "no LDT"
    xor eax, eax
    lldt ax
    mov ax, 0Ch
    mov es, ax
ENDCASE
CASE "LTR marks the task busy"
    mov ax, 68h
    ltr ax
    str eax
    and eax, 0FFFFh
    SHOW eax
    movzx eax, byte [gdt + 68h + 5]
    SHOW eax
ENDCASE
CASE "LTR with a busy task"
    mov ax, 68h
    ltr ax
ENDCASE

CASE "BSWAP, XADD, CMPXCHG"
    mov eax, 11223344h
    bswap eax
    SHOW eax
    mov ebx, 5
    xadd [bounds], ebx
    SHOW ebx
    SHOW [bounds]
    mov eax, 6
    mov ecx, 77h
    cmpxchg [bounds], ecx
    setz dl
    movzx edx, dl
    SHOW edx
    SHOW eax
    cmpxchg [bounds], ecx
    setz dl
    movzx edx, dl
    SHOW edx
    SHOW [bounds]
ENDCASE

; Back to real mode. The 4 GB limit loaded in protected mode stays ("unreal mode").
    mov esi, unreal_name
    call puts
    jmp 18h:leave16
bits 16
leave16:
    mov ax, 70h
    mov ds, ax
    mov ss, ax
    mov ax, 20h
    mov es, ax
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
    xor ax, ax
    mov es, ax                          ; changes the base only
    mov ebx, 1F0000h
    mov eax, [es:ebx]
    mov cx, 8
.digit:
    rol eax, 4
    mov bl, al
    and bx, 15
    mov dl, [digits + bx]
    xchg al, dl
    out 0E9h, al
    xchg al, dl
    loop .digit
    mov al, 10
    out 0E9h, al
    mov al, '#'
    out 0E9h, al
    mov al, 10
    out 0E9h, al
    sti
    mov ax, 4C00h
    int 21h

bits 32
; --- output

puts:                                   ; esi: text
    lodsb
    test al, al
    jz .end
    out 0E9h, al
    jmp puts
.end:
    mov al, ':'
    out 0E9h, al
    mov al, ' '
    out 0E9h, al
    ret

show:                                   ; one dword from the stack, keeps all registers
    pushad
    push ds
    mov ax, 10h
    mov ds, ax
    mov edx, [esp + 40]
    mov ecx, 8
.digit:
    rol edx, 4
    mov eax, edx
    and eax, 15
    mov al, [digits + eax]
    out 0E9h, al
    loop .digit
    mov al, ' '
    out 0E9h, al
    pop ds
    popad
    ret 4

reset:                                  ; a clean state after every case, then on to EBP
    mov al, 10
    out 0E9h, al
.quiet:
    mov ax, 10h
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, stack_top
    xor eax, eax
    mov fs, ax
    mov gs, ax
    jmp ebp

; --- faults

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

fault:
    push dword 10h
    pop ds
    mov [saved_ecx], ecx
    mov [saved_edi], edi
    pop ecx                             ; vector
    pop edx                             ; error code
    pop ebx                             ; where
    mov ax, 10h
    mov ss, ax
    mov esp, stack_top
    sub ebx, [case_at]
    mov esi, fault_name
    call puts
    SHOW ecx
    SHOW edx
    SHOW ebx
    cmp byte [registers], 0
    je .end
    mov byte [registers], 0
    SHOW [saved_ecx]
    SHOW [saved_edi]
.end:
    jmp [resume]

gate32:                                 ; returns where it was called from
    mov eax, [esp]
    sub eax, [case_at]
    iretd
gate16:
    movzx eax, word [esp]
    sub eax, [case_at]
    iretw

; --- data

digits db '0123456789ABCDEF'
fault_name db 'fault', 0
unreal_name db '4 GB limit in real mode', 0
align 4
base dd 0
real_ss dw 0
real_sp dw 0
case_at dd 0
resume dd 0
saved_ecx dd 0
saved_edi dd 0
registers dd 0
bounds dd 1, 4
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
    DESCRIPTOR 0Fh, 92h, 4              ; 28 16 bytes at "scratch"
    DESCRIPTOR 0FFFFh, 90h, 4           ; 30 read-only
    DESCRIPTOR 0FFFFh, 12h, 4           ; 38 not present
    DESCRIPTOR 7FFFh, 96h, 0            ; 40 expand-down, 8000..FFFF
    DESCRIPTOR 0FFFFh, 98h, 4           ; 48 execute-only
    DESCRIPTOR 0FFFFh, 9Eh, 4           ; 50 conforming code
    DESCRIPTOR 0FFFFh, 0F2h, 4          ; 58 data, level 3
    DESCRIPTOR 0Fh, 82h, 0              ; 60 LDT
    DESCRIPTOR 67h, 89h, 0              ; 68 task
    DESCRIPTOR 0FFFFh, 92h, 0           ; 70 this program as data, 16-bit stack
    DESCRIPTOR 0FFh, 92h, 4             ; 78 small stack
    DESCRIPTOR 0FFFFh, 92h, 4           ; 80 used by one case only
    DESCRIPTOR 0FFFFh, 1Ah, 4           ; 88 code, not present
gdt_end:
ldt:
    dq 0
    DESCRIPTOR 3Fh, 92h, 4              ; 0C "scratch"

with_base:
    dw gdt + 08h, 0, gdt + 10h, 0, gdt + 18h, 0, gdt + 28h, scratch, gdt + 30h, 0, gdt + 38h, 0, gdt + 40h, 0, gdt + 48h, 0
    dw gdt + 50h, 0, gdt + 58h, 0, gdt + 60h, ldt, gdt + 68h, task, gdt + 70h, 0, gdt + 78h, small_stack, gdt + 80h, 0, gdt + 88h, 0
    dw ldt + 8, scratch, 0

align 8
idt:
    times 30h dq 0
    dw gate32, 08h, 8E00h, 0            ; 30
    dw gate16, 08h, 8600h, 0            ; 31
    dq 0                                ; 32
    dw gate32, 08h, 0E00h, 0            ; 33 not present
idt_end:
task times 68h db 0
scratch times 64 db 0

small_stack equ 0D000h
stack_top equ 0E000h
