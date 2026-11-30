! aastock: Android Auto in the stock software of the 193, as a program
! behind its module APFM (rnse's docs/firmware-format.md, "A program
! behind a module"; `rnse staged` packs it).  The stock software calls
! the function named here at the second stage of its start and goes on
! as it would without it.

        .section .head, "ax"
        .ascii  "RNST"
        .long   _program
        .long   0
#ifdef AA_NO_STAGE                      /* a trial: nothing at the start */
        .long   0
#else
        .long   aa_stage2
#endif
        .long   0
! Words of the stock software to change (address, the word expected,
! the word to put); `rnse staged` refuses a disc on which one is not as
! expected.  V575, OS V57510AA and V5751050 (main.c, builds):
        .long   2
        ! The faceplate driver's routines for a report of the keys and
        ! for one of the knobs, in its table of what to do with each
        ! kind of message: aa_key_report and aa_knob_report, which call
        ! them (main.c).
        ! (Through aa_key_pin and aa_knob_pin below, which are at the
        ! same two addresses in every build: a build can take another's
        ! place behind APFM with these words as they are.)
        .long   S_KEY_TABLE, S_KEY_REPORT, aa_key_pin
        .long   S_KEY_TABLE + 4, S_KNOB_REPORT, aa_knob_pin

! The two routines the stock software's table names, at addresses of
! their own (link.ld: 0x3ec and 0x4ec from the program's start, where
! the first build put on a unit had the routines themselves).
        .section .pin_key, "ax"
        .global aa_key_pin
        .align  2
aa_key_pin:
        mov.l   1f, r0
        jmp     @r0
         nop
        .align  2
#ifdef AA_PINS_STOCK                    /* a trial: the pins into the stock routines */
1:      .long   S_KEY_REPORT
#else
1:      .long   aa_key_report
#endif
        .section .pin_knob, "ax"
        .global aa_knob_pin
        .align  2
aa_knob_pin:
        mov.l   1f, r0
        jmp     @r0
         nop
        .align  2
#ifdef AA_PINS_STOCK                    /* a trial: the pins into the stock routines */
1:      .long   S_KNOB_REPORT
#else
1:      .long   aa_knob_report
#endif

! Only the second stage (aa_stage2: the RAM claimed, the tasks'
! descriptions given to the OS); the first is too early for the RAM on
! a real unit and the third is not called there (main.c).
        .text
        .align  2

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
        mov.l   1f, r4
        mov.l   3f, r0
        jsr     @r0
         mov.l  @r4, r4                 ! the interrupted program's stack, for the black box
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

! The handler of timer 1's interrupt while Android Auto is in front
! (beside.c, fast_on): entered from the stock software's interrupt entry
! like its own handlers, with the interrupted program's registers in
! place and PR at that entry's way out, to which it returns.
        .global aa_fast_entry
        .align  2
aa_fast_entry:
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
        mov.l   @r15+, r1
        rts
         mov.l  @r15+, r0
        .align  2
1:      .long   aa_fast_sp
2:      .long   aa_fast_stack + 1024
3:      .long   beside_fast

#ifdef AA_BOX
! In front of a stock handler for an exception (box.c): the processor
! has come through the stock entry at VBR + 0x100, which has used r0
! and r1 of the other bank and nothing else.  box_exception says what
! happened and gives the stock handler, which is then entered as it
! would have been.
        .global box_exc_entry
        .align  2
box_exc_entry:
        mov.l   1f, r0
        mov.l   r15, @r0
        mov     r15, r5
        mov.l   2f, r15
        sts.l   pr, @-r15
        sts.l   mach, @-r15
        sts.l   macl, @-r15
        mov.l   3f, r0
        jsr     @r0
         sts    pr, r4
        lds.l   @r15+, macl
        lds.l   @r15+, mach
        lds.l   @r15+, pr
        mov.l   1f, r1
        mov.l   @r1, r15
        jmp     @r0
         nop
        .align  2
1:      .long   box_sp
2:      .long   box_stack + 2048
3:      .long   box_exception
#endif

        .global vbr_get
vbr_get:
        rts
         stc    vbr, r0
        .global sr_get
sr_get:
        rts
         stc    sr, r0
        .global sr_set
! (Not in the delay slot of the RTS: there an LDC to SR is a slot
! illegal instruction on the processor, EXPEVT 0x1a0, which the
! emulator did not have.  On a bench 193, 2026-11-29, that was the end
! of the stock software half a second after this program's task first
! ran.)
sr_set:
        ldc     r4, sr
        rts
         nop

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
