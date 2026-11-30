! aadiag (diag.c): the diagnostic resident behind the stock module
! APFM.  The stock software calls diag_stage2 and diag_stage3 at the
! second and third stage of its start; no word of it is changed.

        .section .head, "ax"
        .ascii  "RNST"
        .long   _program
        .long   0
        .long   diag_stage2
        .long   diag_stage3
        .long   0                       ! no patches

        .text
! A service of the boot ROM: TRAPA #62 with its number in r0.
        .global rom_call
        .align  2
rom_call:                               ! (number, a, b)
        mov     r4, r0
        mov     r5, r4
        mov     r6, r5
        trapa   #62
        rts
         nop

! A service of the stock OS: TRAPA #32 with the service's number in
! r2, its arguments in r4-r6, as the stock module APFM calls them.
        .global os_call
        .align  2
os_call:                                ! (number, a, b, c)
        mov     r4, r2
        mov     r5, r4
        mov     r6, r5
        mov     r7, r6
        trapa   #32
        rts
         nop

! From the stock software's interrupt entry, in the place of its tick
! handler (rnse-sdk's examples/side193): that entry gets here by RTE
! with the interrupted program's registers in place, its stack, and PR
! at its own way out.  The resident's work is done on a stack of its
! own with everything it may change put away, and then the stock
! handler runs as if nothing had been before it.
        .global side_entry
        .align  2
side_entry:
        mov.l   r0, @-r15
        mov.l   r1, @-r15
        mov.l   1f, r0
        mov.l   r15, @r0
        mov.l   2f, r15
        mov.l   r2, @-r15
        mov.l   r3, @-r15
        mov.l   r4, @-r15
        mov.l   r5, @-r15
        mov.l   r6, @-r15
        mov.l   r7, @-r15
        sts.l   pr, @-r15
        sts.l   mach, @-r15
        sts.l   macl, @-r15
        mov.l   3f, r0
        jsr     @r0
         nop
        lds.l   @r15+, macl
        lds.l   @r15+, mach
        lds.l   @r15+, pr
        mov.l   @r15+, r7
        mov.l   @r15+, r6
        mov.l   @r15+, r5
        mov.l   @r15+, r4
        mov.l   @r15+, r3
        mov.l   @r15+, r2
        mov.l   1f, r0
        mov.l   @r0, r15
        mov.l   4f, r0
        mov.l   @r0, r0
        mov.l   @r15+, r1
        jmp     @r0
         mov.l  @r15+, r0
        .align  2
1:      .long   side_sp
2:      .long   side_stack + 8192
3:      .long   side_tick
4:      .long   side_stock_tick

        .section .note.GNU-stack, "", @progbits
