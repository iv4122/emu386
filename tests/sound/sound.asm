; Plays a tone of about one second: sound.com N
; 1 = speaker, 1000 Hz. 2 = FM synthesizer, 440 Hz on both sides. 3 = 8 bits with DMA 1, one block, 1010 Hz at 11111 samples/s
; 4 = 16 bits in stereo with DMA 5 again and again, 441 Hz left and 882 Hz right at 44100 samples/s. 5 = 8 bits without DMA, 500 Hz
; Prints what the card answers, so that the text can be checked too.
org 100h
bits 16
cpu 586
    fninit
    mov al, [82h]
    sub al, '1'
    and ax, 7
    push ax
    call reset
    call fm_detect
    pop bx
    add bx, bx
    call [bx + table]
    mov dx, done
    mov ah, 9
    int 21h
    mov ax, 4C00h
    int 21h
table dw speaker, fm, eight, sixteen, direct

; --- help

wait_ticks:                             ; cx = number of timer interrupts, 18.2 in a second
    push ds
    push 40h
    pop ds
.next:
    mov ax, [6Ch]
.same:
    hlt
    cmp ax, [6Ch]
    je .same
    loop .next
    pop ds
    ret

dsp:                                    ; sends al
    push ax
    mov dx, 22Ch
.busy:
    in al, dx
    test al, 80h
    jnz .busy
    pop ax
    out dx, al
    ret

answer:                                 ; -> al
    push cx
    xor cx, cx
    mov dx, 22Eh
.wait:
    in al, dx
    test al, 80h
    loopz .wait
    mov dx, 22Ah
    in al, dx
    pop cx
    ret

print_byte:                             ; al in hex, and a space
    push ax
    shr al, 4
    call .digit
    pop ax
    and al, 15
    call .digit
    mov al, -16                         ; space
.digit:
    add al, '0'
    cmp al, '9'
    jbe .ok
    add al, 7
.ok:
    mov dl, al
    mov ah, 2
    int 21h
    ret

reset:
    mov dx, 226h
    mov al, 1
    out dx, al
    mov cx, 1000
    loop $
    mov al, 0
    out dx, al
    call answer                         ; AA
    call print_byte
    mov al, 0E1h                        ; version 4.05
    call dsp
    call answer
    call print_byte
    call answer
    call print_byte
    mov dx, 224h
    mov al, 80h                         ; interrupt and DMA channels
    out dx, al
    inc dx
    in al, dx
    call print_byte
    mov dx, 224h
    mov al, 81h
    out dx, al
    inc dx
    in al, dx
    jmp print_byte

fm_write:                               ; register ah = al
    push ax
    push dx
    mov dx, 388h
    xchg al, ah
    out dx, al
    inc dx
    xchg al, ah
    out dx, al
    pop dx
    pop ax
    ret

fm_detect:                              ; with its timer, the way every game does it
    mov ax, 0460h
    call fm_write
    mov ax, 0480h
    call fm_write
    mov dx, 388h
    in al, dx
    call print_byte                     ; 00
    mov ax, 02FFh
    call fm_write
    mov ax, 0421h
    call fm_write
    mov cx, 2
    call wait_ticks
    mov dx, 388h
    in al, dx
    call print_byte                     ; C0
    mov ax, 0460h
    call fm_write
    mov ax, 0480h
    jmp fm_write

; --- the five tones

speaker:
    mov al, 0B6h
    out 43h, al
    mov ax, 1193
    out 42h, al
    mov al, ah
    out 42h, al
    in al, 61h
    or al, 3
    out 61h, al
    mov cx, 18
    call wait_ticks
    in al, 61h
    and al, 0FCh
    out 61h, al
    ret

fm: mov si, .registers
    mov cx, (.end - .registers) / 2
.next:
    lodsw
    call fm_write
    loop .next
    mov cx, 18
    call wait_ticks
    mov ax, 0B012h                      ; key up
    jmp fm_write
.registers:                             ; the low byte is the value
    dw 2021h, 2321h, 403Fh, 4300h, 60F0h, 63F0h, 800Fh, 830Fh, 0E000h, 0E300h, 0C031h, 0A044h, 0B032h  ; 244h = 580 in octave 4
.end:

buffer:                                 ; es = memory that begins at a multiple of 64 KB
    mov ax, cs
    add ax, 1FFFh
    and ax, 0F000h
    mov es, ax
    xor di, di
    ret

interrupts:                             ; on with interrupt 5
    push es
    xor ax, ax
    mov es, ax
    cli
    mov word [es:0Dh * 4], handler
    mov [es:0Dh * 4 + 2], cs
    in al, 21h
    and al, 0DFh
    out 21h, al
    sti
    pop es
    ret

handler:
    push ax
    push dx
    mov dx, 224h
    mov al, 82h
    out dx, al
    inc dx
    in al, dx
    mov [cs:reason], al
    mov dx, 22Eh
    test al, 2
    jz .eight
    inc dx
.eight:
    in al, dx
    inc word [cs:count]
    mov al, 20h
    out 20h, al
    pop dx
    pop ax
    iret

eight:
    call buffer
    mov cx, 1000
.period:                                ; 11 samples of a sine
    push cx
    mov cx, 11
    mov word [n], 0
.sample:
    fild word [n]
    fldpi
    fmulp
    fadd st0
    fidiv word [eleven]
    fsin
    fimul word [hundred]
    fistp word [value]
    mov ax, [value]
    add al, 80h
    stosb
    inc word [n]
    loop .sample
    pop cx
    loop .period
    call interrupts
    mov al, 5                           ; DMA 1: from memory, once
    out 0Ah, al
    out 0Ch, al
    mov al, 49h
    out 0Bh, al
    mov al, 0
    out 2, al
    out 2, al
    mov ax, es
    shr ax, 12
    out 83h, al
    mov ax, 10999
    out 3, al
    mov al, ah
    out 3, al
    mov al, 1
    out 0Ah, al
    mov al, 0D1h
    call dsp
    mov al, 40h
    call dsp
    mov al, 166
    call dsp
    mov al, 14h
    call dsp
    mov al, 10999 & 255
    call dsp
    mov al, 10999 >> 8
    call dsp
.wait:
    hlt
    cmp word [count], 1
    jb .wait
    jmp report

sixteen:
    call buffer
    mov cx, 40
.part:
    push cx
    mov cx, 100
    mov word [n], 0
.sample:
    fild word [n]
    fldpi
    fmulp
    fidiv word [fifty]
    fld st0
    fsin
    fimul word [loud]
    fistp word [es:di]
    fadd st0
    fsin
    fimul word [loud]
    fistp word [es:di + 2]
    add di, 4
    inc word [n]
    loop .sample
    pop cx
    loop .part
    call interrupts
    mov al, 5                           ; DMA 5: from memory, again and again
    out 0D4h, al
    out 0D8h, al
    mov al, 59h
    out 0D6h, al
    mov ax, es
    shr ax, 12
    out 8Bh, al
    and al, 1
    shl al, 7
    mov ah, al
    mov al, 0
    out 0C4h, al
    mov al, ah
    out 0C4h, al
    mov ax, 7999
    out 0C6h, al
    mov al, ah
    out 0C6h, al
    mov al, 1
    out 0D4h, al
    mov al, 41h
    call dsp
    mov al, 44100 >> 8
    call dsp
    mov al, 44100 & 255
    call dsp
    mov al, 0B6h
    call dsp
    mov al, 30h
    call dsp
    mov al, 3999 & 255
    call dsp
    mov al, 3999 >> 8
    call dsp
.wait:
    hlt
    cmp word [count], 22
    jb .wait
    mov al, 0D9h                        ; ends with the next block
    call dsp
.last:
    hlt
    cmp word [count], 23
    jb .last
    mov cx, 4
    call wait_ticks
report:                                 ; number of interrupts, and the reason of the last one
    mov al, [count]
    call print_byte
    mov al, [reason]
    jmp print_byte

direct:                                 ; the timer chip gives the time: 1000 half waves of 1 ms each
    mov cx, 1000
    mov bl, 0C0h
.half:
    mov al, 10h
    call dsp
    mov al, bl
    call dsp
    xor bl, 80h
    mov al, 0B0h                        ; channel 2, counts down once
    out 43h, al
    in al, 61h
    and al, 0FCh
    or al, 1
    out 61h, al
    mov ax, 1193
    out 42h, al
    mov al, ah
    out 42h, al
.wait:
    in al, 61h
    test al, 20h
    jz .wait
    loop .half
    mov al, 10h
    call dsp
    mov al, 80h
    jmp dsp

done db "done", 13, 10, "$"
eleven dw 11
fifty dw 50
hundred dw 100
loud dw 20000
count dw 0
reason db 0
n dw 0
value dw 0
