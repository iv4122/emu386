; Plays a tone of about one second: sound.com N
; 1 = speaker, 1000 Hz. 2 = FM synthesizer, 440 Hz on both sides. 3 = 8 bits with DMA 1, one block, 1010 Hz at 11111 samples/s
; 4 = 16 bits in stereo with DMA 5 again and again, 441 Hz left and 882 Hz right at 44100 samples/s. 5 = 8 bits without DMA, 500 Hz
; 6 = AC'97, 16 bits in stereo, 441 and 882 Hz at 44100 samples/s, in the middle a pause of 0.2 s, 7 = the same at 8000 samples/s without
; a pause, 200 and 400 Hz, and silence is recorded at the same time
; These record the microphone for a second and then play what they have: a = AC'97 at 16000 samples/s, b = 16 bits at 22050 samples/s,
; c = 8 bits at 11111 samples/s, d = the same without DMA. They also print how often the sound went from below to above zero
; Prints what the card answers, so that the text can be checked too.
org 100h
bits 16
cpu 586
    fninit
    mov al, [82h]
    cmp al, 'a'
    je record_ac97
    ja .letter
    sub al, '1' - 'b' + 7               ; 1 to 7 are 0 to 6, b to d are 7 to 9
.letter:
    sub al, 'b' - 7
    and ax, 15
    cmp al, 5
    jb .card
    cmp al, 7
    jb ac97
    sub al, 2
.card:
    push ax
    call reset
    call fm_detect
    pop bx
    add bx, bx
    call [bx + table]
finish:
    mov dx, done
    mov ah, 9
    int 21h
    mov ax, 4C00h
    int 21h
table dw speaker, fm, eight, sixteen, direct, record_sixteen, record_eight, record_direct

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
play_eight:
    mov bl, 49h                         ; from memory, once
    call dma1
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
    mov ax, [blocks]
    cmp [count], ax
    jb .wait
    jmp report

dma1:                                   ; bl = mode, for 11000 bytes at es:0
    mov al, 5
    out 0Ah, al
    out 0Ch, al
    mov al, bl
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
    ret

record_eight:
    call buffer
    call microphone
    call interrupts
    mov bl, 45h                         ; to memory, once
    call dma1
    mov al, 40h
    call dsp
    mov al, 166
    call dsp
    mov al, 24h
    call dsp
    mov al, 10999 & 255
    call dsp
    mov al, 10999 >> 8
    call dsp
.wait:
    hlt
    cmp word [count], 1
    jb .wait
    mov word [blocks], 2
.play:
    mov cx, 11000
    xor si, si
.signed:
    xor byte [es:si], 80h
    inc si
    loop .signed
    xor bx, bx
    mov si, 1
    mov cx, 10999
    call waves_heard
    mov cx, 11000
    xor si, si
.unsigned:
    xor byte [es:si], 80h
    inc si
    loop .unsigned
    jmp play_eight

record_direct:                          ; 1193182 / 107 = 11151 samples/s, so it is a little too slow when it is played
    call buffer
    call microphone
    cld
    mov cx, 11000
.next:
    mov al, 0B0h                        ; channel 2 of the timer chip counts down once
    out 43h, al
    in al, 61h
    and al, 0FCh
    or al, 1
    out 61h, al
    mov al, 107
    out 42h, al
    mov al, 0
    out 42h, al
    mov al, 20h
    call dsp
    call answer
    stosb
.wait:
    in al, 61h
    test al, 20h
    jz .wait
    loop .next
    call interrupts
    jmp record_eight.play

; Prints how often the samples go from below to above zero. Their highest bytes are at es:bx, one every si bytes, and there are cx + 1
waves_heard:
    xor bp, bp
.next:
    mov al, [es:bx]
    add bx, si
    test al, 80h
    jz .same
    test byte [es:bx], 80h
    jnz .same
    inc bp
.same:
    loop .next
    mov ax, bp
    mov al, ah
    call print_byte
    mov ax, bp
    jmp print_byte

microphone:                             ; on, and as loud as possible
    mov si, .settings
    mov cx, 3
    mov dx, 224h
.next:
    lodsw
    out dx, ax
    loop .next
    ret
.settings db 3Ah, 0F8h, 3Dh, 1, 3Eh, 1

record_sixteen:
    call buffer
    call microphone
    call interrupts
    mov bl, 45h
    mov cx, 22049
    call dma5
    mov al, 42h
    call dsp
    mov al, 22050 >> 8
    call dsp
    mov al, 22050 & 255
    call dsp
    mov al, 0B8h
    call .once
.wait:
    hlt
    cmp word [count], 1
    jb .wait
    mov bx, 1
    mov si, 2
    mov cx, 22049
    call waves_heard
    mov bl, 49h
    mov cx, 22049
    call dma5
    mov al, 41h
    call dsp
    mov al, 22050 >> 8
    call dsp
    mov al, 22050 & 255
    call dsp
    mov al, 0B0h
    call .once
.play:
    hlt
    cmp word [count], 2
    jb .play
    jmp report
.once:                                  ; signed samples, one side
    call dsp
    mov al, 10h
    call dsp
    mov al, 22049 & 255
    call dsp
    mov al, 22049 >> 8
    jmp dsp

dma5:                                   ; bl = mode, cx = words at es:0, minus 1
    mov al, 5
    out 0D4h, al
    out 0D8h, al
    mov al, bl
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
    mov ax, cx
    out 0C6h, al
    mov al, ah
    out 0C6h, al
    mov al, 1
    out 0D4h, al
    ret

sixteen:
    call buffer
    mov cx, 40
.part:
    push cx
    mov cx, 100
    mov word [n], 0
    call waves
    pop cx
    loop .part
    call interrupts
    mov bl, 59h                         ; from memory, again and again
    mov cx, 7999
    call dma5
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

waves:                                  ; cx samples at es:di: one period left, two right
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
    loop waves
    ret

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

; --- AC'97: a ring of 32 buffers with 100 or 40 samples for each side. The interrupt handler gives a buffer back as soon as it is over

CODEC equ 0E000h                        ; where this program puts the ports of the card
CARD  equ 0E100h

%macro codec 2                          ; register, value
    mov dx, CODEC + %1
    mov ax, %2
    out dx, ax
%endmacro
%macro config 2                         ; register, value
    mov ax, 0B10Dh
    mov di, %1
    mov ecx, %2
    int 1Ah
%endmacro

ac97_open:                              ; finds the card and switches it on
    mov ax, 0B103h                      ; PCI BIOS: a card of this kind -> bx
    mov ecx, 040100h
    xor si, si
    int 1Ah
    jnc .found
    pop ax
    jmp finish
.found:
    config 10h, CODEC
    config 14h, CARD
    config 04h, 5
    mov ax, 0B108h                      ; its interrupt
    mov di, 3Ch
    int 1Ah
    mov [line], cl
    mov dx, CARD + 30h                  ; nobody there before the end of the reset: 00, and then 01
    in ax, dx
    mov al, ah
    call print_byte
    mov dx, CARD + 2Ch
    mov eax, 2
    out dx, eax
    mov dx, CARD + 30h
    in ax, dx
    mov al, ah
    call print_byte
    mov dx, CODEC + 7Ch                 ; SigmaTel: 83 84
    in ax, dx
    push ax
    mov al, ah
    call print_byte
    pop ax
    call print_byte
    codec 02h, 0
    codec 18h, 0808h
    codec 2Ah, 1
    mov dx, CARD + 0Bh                  ; input and output forget what an earlier program has left there
    call .stop
    mov dx, CARD + 1Bh
.stop:
    mov al, 0
    out dx, al
    mov al, 2
    out dx, al
    ret

record_ac97:                            ; 32 buffers with 500 samples for each side at es:0, their description at es:FA00
    call ac97_open
    codec 2Ch, 16000
    codec 32h, 16000
    codec 1Ah, 0                        ; from the microphone
    codec 1Ch, 0                        ; not silent, and not louder
    call buffer
    xor eax, eax
    mov ax, es
    shl eax, 4
    push eax
    mov di, 0FA00h
    mov cx, 32
.list:
    mov [es:di], eax
    mov dword [es:di + 4], 1000
    add eax, 2000
    add di, 8
    loop .list
    pop eax
    add eax, 0FA00h
    mov bx, CARD                        ; first the input, and then the output
.next:
    mov dx, bx
    out dx, eax
    mov dx, bx
    add dx, 5
    push ax
    mov al, 31
    out dx, al
    mov dx, bx
    add dx, 0Bh
    mov al, 1
    out dx, al
    mov dx, bx
    add dx, 6
.wait:
    hlt
    in al, dx
    test al, 1
    jz .wait
    call print_byte                     ; 07: stopped, at the last buffer, which is over
    pop ax
    add bx, 10h
    cmp bx, CARD + 20h
    jb .next
    mov bx, 1
    mov si, 4
    mov cx, 15999
    call waves_heard
    mov cx, 2
    call wait_ticks
    jmp finish

ac97:
    sub al, 5
    mov [slow], al
    call ac97_open
    mov ax, 44100
    mov bx, 100
    cmp byte [slow], 0
    je .rate
    mov ax, 8000
    mov bx, 40
.rate:
    mov dx, CODEC + 2Ch
    out dx, ax
    mov dx, CODEC + 32h
    out dx, ax
    mov [length], bx
    mov ax, bx
    shr ax, 1
    mov [fifty], ax

    call buffer                         ; one buffer at es:0, its description 32 times at es:1000, then silence to be recorded at es:2000
    mov cx, [length]
    mov word [n], 0
    call waves
    mov di, 2000h
    mov cx, 800h
    mov ax, 5555h
    rep stosw
    xor eax, eax
    mov ax, es
    shl eax, 4
    mov di, 1000h
    mov cx, 32
.list:
    mov [es:di], eax
    mov dx, [length]
    add dx, dx
    mov [es:di + 4], dx
    mov word [es:di + 6], 8000h
    lea edx, [eax + 2000h]
    mov [es:di + 100h], edx
    mov dword [es:di + 104h], 400h      ; no interrupt
    add di, 8
    loop .list
    add eax, 1000h
    mov dx, CARD + 10h
    out dx, eax
    add eax, 100h
    mov dx, CARD
    out dx, eax
    mov dx, CARD + 15h
    mov al, 30
    out dx, al
    mov dx, CARD + 05h                  ; records three times the same place, until the last buffer
    mov al, 2
    out dx, al

    push es
    xor ax, ax
    mov es, ax
    movzx bx, byte [line]
    sub bx, 8
    shl bx, 2
    cli
    mov word [es:bx + 70h * 4], .handler
    mov [es:bx + 70h * 4 + 2], cs
    in al, 0A1h
    mov cl, [line]
    sub cl, 8
    mov ah, 1
    shl ah, cl
    not ah
    and al, ah
    out 0A1h, al
    in al, 21h
    and al, 0FBh
    out 21h, al
    sti
    pop es
    mov dx, CARD + 1Bh
    mov al, 11h
    out dx, al
    cmp byte [slow], 0
    je .half
    mov dx, CARD + 0Bh
    mov al, 1
    out dx, al
.half:
    hlt
    cmp word [count], 300
    jb .half
    cmp byte [slow], 0
    jne .rest
    mov dx, CARD + 1Bh                  ; stop, and go on with the same buffer
    mov al, 10h
    out dx, al
    mov cx, 4
    call wait_ticks
    mov dx, CARD + 1Bh
    mov al, 11h
    out dx, al
.rest:                                  ; no buffers are given back after 400, so the card stops after the last one
    mov dx, CARD + 16h
.wait:
    hlt
    in al, dx
    test al, 1
    jz .wait
    call print_byte                     ; 03: stopped, at the last one. Its reasons are cleared
    mov ax, [count]
    mov [n], ax
    mov al, [n + 1]
    call print_byte
    mov al, [n]
    call print_byte
    mov dx, CARD + 06h                  ; the recording: 07, buffer 02, nothing left, and the memory is empty except for what comes after it
    in al, dx
    call print_byte
    mov dx, CARD + 04h
    in al, dx
    call print_byte
    mov di, 2000h
    mov cx, 400h
    xor ax, ax
    repe scasw
    setz al
    call print_byte
    mov al, [es:2800h]
    call print_byte
    jmp finish

.handler:
    push ax
    push dx
    mov dx, CARD + 16h
    in al, dx
    out dx, al
    test al, 8
    jz .over
    inc word [cs:count]
    cmp word [cs:count], 400
    jae .over
    mov dx, CARD + 14h                  ; the card may play all buffers up to the one before this one
    in al, dx
    dec al
    and al, 31
    inc dx
    out dx, al
.over:
    mov al, 20h
    out 0A0h, al
    out 20h, al
    pop dx
    pop ax
    iret

line db 0
slow db 0
length dw 0

done db "done", 13, 10, "$"
eleven dw 11
fifty dw 50
hundred dw 100
loud dw 20000
count dw 0
blocks dw 1
reason db 0
n dw 0
value dw 0
