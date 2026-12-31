; What both protected-mode tests use: cases, output, descriptors.

%assign cases 0
%macro CASE 1               ; prints the name. A fault prints vector, error code and place, then goes to ENDCASE.
                            ; BACK is what brings the program back to a clean state at level 0
%push case
    mov esi, %$name
    call puts
    mov dword [case_at], %$code
    mov dword [resume], %$done
    jmp near %$code
%$name: db %1, 0
%assign cases cases + 1
case%[cases]:                 ; local labels belong to their case
%$code:
%endmacro
%macro ENDCASE 0
%$done:
    mov ebp, %$end
    BACK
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

%macro OUTPUT 0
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
    mov edx, [esp + 36]
    mov ecx, 8
.digit:
    rol edx, 4
    mov eax, edx
    and eax, 15
    mov al, [cs:digits + eax]
    out 0E9h, al
    loop .digit
    mov al, ' '
    out 0E9h, al
    popad
    ret 4

digits db '0123456789ABCDEF'
fault_name db 'fault', 0
%endmacro
