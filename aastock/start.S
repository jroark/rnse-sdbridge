! aastock: Android Auto in the stock software of the 193, as a program
! behind its module APFM (rnse's docs/firmware-format.md, "A program
! behind a module"; `rnse staged` packs it).  The stock software calls
! the three functions named here at the three stages of its start and
! goes on as it would without them.

        .section .head, "ax"
        .ascii  "RNST"
        .long   _program
        .long   _stage1
        .long   aa_stage2
        .long   aa_start
! Words of the stock software to change (address, the word expected,
! the word to put); `rnse staged` refuses a disc on which one is not as
! expected.  V575, OS V57510AA:
        .long   2
        ! The faceplate driver's routines for a report of the keys and
        ! for one of the knobs, in its table of what to do with each
        ! kind of message: aa_key_report and aa_knob_report, which call
        ! them (main.c).
        .long   0x8054ea10, 0x805fb0cc, aa_key_report
        .long   0x8054ea14, 0x805fb148, aa_knob_report

! Stage 1 (aa_stage1): the program claims its RAM as the stock modules
! claim theirs, and its variables get their values.  Stage 2 (aa_stage2): the OS takes
! its tasks' descriptions.  Stage 3 (aa_start): it has its tables and
! has not started its tasks yet; the tick is hooked.
        .text
        .align  2
_stage1:
        mov.l   1f, r0
        jmp     @r0
         nop
        .align  2
1:      .long   aa_stage1

! A service of the boot ROM: TRAPA #62 with its number in r0 (rnse's
! docs/boot-rom.md), as the stock modules call them.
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

! The stock software's printf: its format and arguments are on the
! stack (its compiler's way), not in r4-r7.
        .global stock_printf_at
        .align  2
stock_printf_at:                        ! (address, format, a, b)
        sts.l   pr, @-r15
        mov.l   r7, @-r15
        mov.l   r6, @-r15
        mov.l   r5, @-r15
        jsr     @r4
         nop
        add     #12, r15
        lds.l   @r15+, pr
        rts
         nop

! From the stock software's interrupt entry, in the place of its tick
! handler (as rnse-sdk's examples/side193 does it): that entry gets
! here by RTE with the interrupted program's registers in place, its
! stack, and PR at its own way out.  The watcher's work is done on a
! stack of its own with everything it may change put away, and then
! the stock handler runs as if nothing had been before it.
        .global aa_tick_entry
        .align  2
aa_tick_entry:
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
1:      .long   aa_sp
2:      .long   aa_stack + 8192
3:      .long   aa_tick
4:      .long   aa_stock_tick

        .global vbr_get
vbr_get:
        rts
         stc    vbr, r0
        .global sr_get
sr_get:
        rts
         stc    sr, r0
        .global sr_set
sr_set:
        rts
         ldc    r4, sr

! The take-over: never comes back.  r4 = the program's first entry
! point, r5 = its third, r6 = a stack for it.  Interrupts and
! exceptions are off from here until the program opens them itself.
        .global aa_jump
        .align  2
aa_jump:
        mov     r4, r8
        mov     r5, r9
        mov     r6, r15
        mov     #0, r4
        mov     #0, r5
        jsr     @r8
         mov    #0, r6
        mov     #0, r4
        mov     #0, r5
        jsr     @r9
         mov    #0, r6
1:      bra     1b
         nop

        .section .note.GNU-stack, "", @progbits
