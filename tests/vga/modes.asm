; Draws a test picture in a VGA mode: modes.com N, with N = 1..7. Waits for a key before it returns to text mode.
; 1 = 04h, 2 = 06h, 3 = 0Dh, 4 = 12h, 5 = 13h through the BIOS, 6 = 320x400 with 256 colours without BIOS help
; (the kind of mode of the Windows 98 start picture), 7 = 12h with the write modes 0 to 3 and a split screen
org 100h
bits 16
cpu 386
    mov al, [82h]
    sub al, '1'
    and ax, 7
    mov si, ax
    shl si, 3
    add si, table
    lodsw                               ; mode
    mov [mode], ax
    int 10h
    cmp byte [82h], '6'
    je planar
    cmp byte [82h], '7'
    je writes
    lodsw
    mov [width], ax
    lodsw
    mov [height], ax
    lodsw
    mov [colours], ax
    xor dx, dx
.row:
    xor cx, cx
.pixel:
    mov ax, cx
    shr ax, 4
    mov bx, dx
    shr bx, 4
    add ax, bx
    mov bx, cx
    xor bx, dx
    test bl, 15                         ; a diagonal line in each square
    jnz .plain
    not ax
.plain:
    and ax, [colours]
    mov ah, 0Ch
    mov bh, 0
    int 10h
    inc cx
    cmp cx, [width]
    jb .pixel
    inc dx
    cmp dx, [height]
    jb .row
    jmp name

planar:                                 ; 320x400: chain 4 off, double scan off, one plane at a time
    mov dx, 3C4h
    mov ax, 0604h
    out dx, ax
    mov dx, 3D4h
    mov ax, 0014h
    out dx, ax
    mov ax, 0E317h
    out dx, ax
    mov ax, 4009h
    out dx, ax
    push word 0A000h
    pop es
    mov cx, 0                           ; plane
.plane:
    mov dx, 3C4h
    mov ax, 102h
    shl ah, cl
    out dx, ax
    xor di, di
    xor bx, bx                          ; row
.row:
    xor si, si                          ; column / 4
.column:
    mov ax, si
    shl ax, 2
    add ax, cx
    add ax, bx
    shr ax, 2
    stosb
    inc si
    cmp si, 80
    jb .column
    inc bx
    cmp bx, 400
    jb .row
    inc cx
    cmp cx, 4
    jb .plane
    jmp name

writes:
    push word 0A000h
    pop es
    mov dx, 3CEh
    ; write mode 0 with set/reset: a band in colour 9
    mov ax, 0900h
    out dx, ax
    mov ax, 0F01h
    out dx, ax
    mov di, 80 * 100
    mov cx, 80 * 40
    xor al, al
    rep stosb
    mov ax, 0001h
    out dx, ax
    ; write mode 2 with a bit mask: vertical stripes in colour 14
    mov ax, 0205h
    out dx, ax
    mov ax, 3C08h
    out dx, ax
    mov di, 80 * 100
    mov cx, 80 * 80
.two:
    mov al, [es:di]                     ; fills the latches
    mov al, 14
    stosb
    loop .two
    ; write mode 3: the byte is the mask, colour from set/reset, with rotation by 4
    mov ax, 0FF08h
    out dx, ax
    mov ax, 0305h
    out dx, ax
    mov ax, 0C00h
    out dx, ax
    mov ax, 0403h
    out dx, ax
    mov di, 80 * 200
    mov cx, 80 * 40
.three:
    mov al, [es:di]
    mov al, 1Fh
    stosb
    loop .three
    ; XOR through the function select, write mode 0
    mov ax, 0005h
    out dx, ax
    mov ax, 1803h
    out dx, ax
    mov di, 80 * 180
    mov cx, 80 * 40
.xor:
    mov al, [es:di]
    mov al, 0F0h
    stosb
    loop .xor
    ; write mode 1 copies all four planes: the block again further down
    mov ax, 0003h
    out dx, ax
    mov ax, 0105h
    out dx, ax
    mov si, 80 * 100
    mov di, 80 * 260
    mov cx, 80 * 100
    push ds
    push es
    pop ds
    rep movsb
    pop ds
    mov ax, 0005h
    out dx, ax
    ; split screen: the lines from 400 on show the start of the memory again
    mov dx, 3D4h
    mov al, 7
    out dx, al
    inc dx
    in al, dx
    or al, 10h
    mov ah, al
    dec dx
    mov al, 11h
    out dx, al
    inc dx
    in al, dx
    and al, 7Fh                         ; allow writes to registers 0 to 7
    out dx, al
    dec dx
    mov al, 7
    out dx, ax
    mov al, 9
    out dx, al
    inc dx
    in al, dx
    and al, 0BFh
    out dx, al
    dec dx
    mov ax, 9018h
    out dx, ax

name:
    cmp byte [82h], '6'
    je wait_key
    mov si, text
.next:
    lodsb
    or al, al
    jz wait_key
    mov ah, 0Eh
    mov bx, 0Fh
    int 10h
    jmp .next
wait_key:
    mov ah, 0
    int 16h
    mov ax, 3
    int 10h
    ret

text db 'VGA test picture', 0
align 8
table dw 04h, 320, 200, 3
    dw 06h, 640, 200, 1
    dw 0Dh, 320, 200, 15
    dw 12h, 640, 480, 15
    dw 13h, 320, 200, 255
    dw 13h, 0, 0, 0
    dw 12h, 0, 0, 0
mode dw 0
width dw 0
height dw 0
colours dw 0
