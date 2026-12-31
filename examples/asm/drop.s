# x86-64 Linux (System V).
# cc drop.s -L ../../dist -lbpx -o drop && ./drop > drop.pam
        .set    W, 128
        .set    BYTES, W * W * 4

# bpx_line(px, BYTES, W, x0, y0, x1, y1, width, rgba): the four integers go in
# rdi, rsi, rdx, rcx and the five floats in xmm0 to xmm4.
        .macro  line x0, y0, x1, y1, width, rgba
        lea     px(%rip), %rdi
        mov     $BYTES, %rsi
        mov     $W, %edx
        movss   \x0(%rip), %xmm0
        movss   \y0(%rip), %xmm1
        movss   \x1(%rip), %xmm2
        movss   \y1(%rip), %xmm3
        movss   \width(%rip), %xmm4
        mov     $\rgba, %ecx
        call    bpx_line@PLT
        .endm

        .text
        .globl  main
main:
        sub     $8, %rsp                # keep the stack 16-byte aligned
        line    c64, c64, c64, c64, c120, 0x6E0A14FF
        line    c64, c64, c36, c44, c8, 0xE8DCC8FF
        line    c64, c64, c104, c40, c5, 0xE8DCC8FF
        lea     px(%rip), %rdi
        mov     $BYTES, %rsi
        call    bpx_straighten@PLT
        mov     $1, %edi                # write(stdout, header)
        lea     head(%rip), %rsi
        mov     $head_end - head, %rdx
        call    write@PLT
        mov     $1, %edi                # write(stdout, pixels)
        lea     px(%rip), %rsi
        mov     $BYTES, %rdx
        call    write@PLT
        xor     %eax, %eax
        add     $8, %rsp
        ret

        .section .rodata
head:   .ascii  "P7\nWIDTH 128\nHEIGHT 128\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n"
head_end:
        .balign 4
c5:     .float  5
c8:     .float  8
c36:    .float  36
c40:    .float  40
c44:    .float  44
c64:    .float  64
c104:   .float  104
c120:   .float  120

        .bss
        .balign 16
px:     .zero   BYTES
        .section .note.GNU-stack,"",@progbits
