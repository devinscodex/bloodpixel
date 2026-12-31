# bpx.line in x86-64 assembly (System V), scalar SSE, the same arithmetic in the
# same order as the Blood source. rdi = pixels, rsi = bytes, edx = width,
# ecx = 0xRRGGBBAA, xmm0..xmm4 = x0, y0, x1, y1, line width.
#
# Held through the loops: xmm0 x0, xmm1 y0, xmm5 vx, xmm6 vy, xmm7 len2,
# xmm9 outer, xmm10 half+0.5, xmm11 inner, xmm12..15 r g b ink,
# r12 width, r14 pixels, r8 row, r9 column.

        .set    PY, 0
        .set    WF, 4
        .set    HF, 8
        .set    X1, 12
        .set    Y1, 16
        .set    TOP, 24
        .set    BOTTOM, 32
        .set    LEFT, 40
        .set    RIGHT, 48

        .text
        .globl  asm_line

# One channel of the pixel at %rax: (\src * a) over it. a in xmm3, keep in xmm4.
        .macro  over n, src
        movzbl  \n(%rax), %ebx
        pxor    %xmm2, %xmm2
        cvtsi2ss %ebx, %xmm2
        mulss   %xmm4, %xmm2            # under * keep
        movaps  \src, %xmm8
        mulss   %xmm3, %xmm8            # colour * a
        addss   %xmm2, %xmm8
        addss   half_px(%rip), %xmm8
        minss   full(%rip), %xmm8
        cvttss2si %xmm8, %ebx
        movb    %bl, \n(%rax)
        .endm

# clamp(xmm2, 0, \limit) as an integer, stored at \slot
        .macro  clamp limit, slot
        maxss   zero(%rip), %xmm2
        minss   \limit(%rsp), %xmm2
        cvttss2si %xmm2, %rax
        mov     %rax, \slot(%rsp)
        .endm

asm_line:
        push    %rbx
        push    %r12
        push    %r14
        sub     $64, %rsp
        movss   %xmm2, X1(%rsp)
        movss   %xmm3, Y1(%rsp)
        movaps  %xmm2, %xmm5
        subss   %xmm0, %xmm5            # vx
        movaps  %xmm3, %xmm6
        subss   %xmm1, %xmm6            # vy
        movaps  %xmm5, %xmm7
        mulss   %xmm5, %xmm7
        movaps  %xmm6, %xmm8
        mulss   %xmm6, %xmm8
        addss   %xmm8, %xmm7            # len2
        comiss  zero(%rip), %xmm7
        ja      1f
        xorps   %xmm5, %xmm5            # a point: t stays 0
        xorps   %xmm6, %xmm6
        movss   one(%rip), %xmm7
1:
        mov     %rdi, %r14
        mov     %edx, %r12d
        mov     %rsi, %rax
        mov     %r12, %r8
        shl     $2, %r8
        xor     %edx, %edx
        div     %r8                     # rows
        cvtsi2ss %rax, %xmm2
        movss   %xmm2, HF(%rsp)
        cvtsi2ss %r12, %xmm2
        movss   %xmm2, WF(%rsp)

        mov     %ecx, %eax
        shr     $24, %eax
        cvtsi2ss %eax, %xmm12
        mov     %ecx, %eax
        shr     $16, %eax
        movzbl  %al, %eax
        cvtsi2ss %eax, %xmm13
        movzbl  %ch, %eax
        cvtsi2ss %eax, %xmm14
        movzbl  %cl, %eax
        cvtsi2ss %eax, %xmm15

        mulss   half_px(%rip), %xmm4    # half = width / 2
        movaps  %xmm4, %xmm8
        addss   one(%rip), %xmm8        # pad = half + 1
        movaps  %xmm4, %xmm10
        addss   half_px(%rip), %xmm10   # half + 0.5
        movaps  %xmm10, %xmm9
        mulss   %xmm10, %xmm9           # outer
        movss   minus_one(%rip), %xmm11
        comiss  half_px(%rip), %xmm4
        jbe     2f
        movaps  %xmm4, %xmm11
        subss   half_px(%rip), %xmm11
        mulss   %xmm11, %xmm11          # inner
2:
        movaps  %xmm0, %xmm2
        minss   X1(%rsp), %xmm2
        subss   %xmm8, %xmm2
        clamp   WF, LEFT
        movaps  %xmm0, %xmm2
        maxss   X1(%rsp), %xmm2
        addss   %xmm8, %xmm2
        addss   one(%rip), %xmm2
        clamp   WF, RIGHT
        movaps  %xmm1, %xmm2
        minss   Y1(%rsp), %xmm2
        subss   %xmm8, %xmm2
        clamp   HF, TOP
        movaps  %xmm1, %xmm2
        maxss   Y1(%rsp), %xmm2
        addss   %xmm8, %xmm2
        addss   one(%rip), %xmm2
        clamp   HF, BOTTOM

        mov     TOP(%rsp), %r8
row:
        cmp     BOTTOM(%rsp), %r8
        jae     done
        pxor    %xmm2, %xmm2
        cvtsi2ss %r8, %xmm2
        addss   half_px(%rip), %xmm2
        subss   %xmm1, %xmm2
        movss   %xmm2, PY(%rsp)
        mov     LEFT(%rsp), %r9
column:
        cmp     RIGHT(%rsp), %r9
        jae     next_row
        pxor    %xmm2, %xmm2
        cvtsi2ss %r9, %xmm2
        addss   half_px(%rip), %xmm2
        subss   %xmm0, %xmm2            # px
        movaps  %xmm2, %xmm3
        mulss   %xmm5, %xmm3
        movss   PY(%rsp), %xmm4
        mulss   %xmm6, %xmm4
        addss   %xmm4, %xmm3
        divss   %xmm7, %xmm3
        maxss   zero(%rip), %xmm3
        minss   one(%rip), %xmm3        # t
        movaps  %xmm5, %xmm4
        mulss   %xmm3, %xmm4
        subss   %xmm4, %xmm2            # dx
        mulss   %xmm6, %xmm3
        movss   PY(%rsp), %xmm4
        subss   %xmm3, %xmm4            # dy
        mulss   %xmm2, %xmm2
        mulss   %xmm4, %xmm4
        addss   %xmm4, %xmm2            # d2
        comiss  %xmm9, %xmm2
        jae     next_column
        movaps  ones(%rip), %xmm3       # cover
        comiss  %xmm11, %xmm2
        jbe     3f
        sqrtss  %xmm2, %xmm2
        movaps  %xmm10, %xmm3
        subss   %xmm2, %xmm3
        minss   one(%rip), %xmm3
3:
        mulss   %xmm15, %xmm3
        divss   full(%rip), %xmm3       # a
        movaps  ones(%rip), %xmm4
        subss   %xmm3, %xmm4            # keep
        mov     %r8, %rax
        imul    %r12, %rax
        add     %r9, %rax
        lea     (%r14,%rax,4), %rax
        over    0, %xmm12
        over    1, %xmm13
        over    2, %xmm14
        over    3, fulls(%rip)
next_column:
        inc     %r9
        jmp     column
next_row:
        inc     %r8
        jmp     row
done:
        add     $64, %rsp
        pop     %r14
        pop     %r12
        pop     %rbx
        ret

        .section .rodata
        .balign 4
zero:   .float  0
half_px: .float 0.5
one:    .float  1
minus_one: .float -1
full:   .float  255
        .balign 16
ones:   .float  1, 1, 1, 1
fulls:  .float  255, 255, 255, 255
        .section .note.GNU-stack,"",@progbits
