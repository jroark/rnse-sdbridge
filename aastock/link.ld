/* aastock: behind APFM in flash (LOAD, which `rnse staged` checks) are
 * the start (start.S, and main.c's stage 2 with what it calls before
 * the RAM is set up) and the routines the stock software's table names;
 * they execute in place.  Everything else, code and constants too, runs
 * in RAMSIZE bytes of RAM from RAM, claimed at stage 2 from the boot
 * ROM's pool as the stock modules claim theirs (main.c, claim) and
 * copied there then: the decoder is too slow out of the flash (a bench
 * 193, 2026-11-29). */
SECTIONS
{
    . = LOAD;
    _program = .;
    /* aa_key_pin and aa_knob_pin (start.S) at their addresses, with
     * start.S's own code before them and everything else behind. */
    .text : {
        KEEP(*(.head)) *start.o(.text*) . = 0x3ec; KEEP(*(.pin_key)) . = 0x4ec; KEEP(*(.pin_knob))
        *(.text.aa_stage2 .text.claim* .text.find_build* .text.aa_key_report .text.aa_knob_report .text.for_stock* .rodata.builds)
        . = ALIGN(4);
    }
    _data_load = .;
    /* (A word of its own, so that the section is there, whatever the
     * program has.) */
    .data RAM : AT(_data_load) { _data_start = .; LONG(0) *(.text*) *(.rodata*) *(.data*) . = ALIGN(4); _data_end = .; }
    .bss : { *(.bss*) *(COMMON) . = ALIGN(4); _bss_end = .; }
    _viewer = _data_load + (_data_end - _data_start);
    _ram_end = RAM + RAMSIZE;
    ASSERT(_bss_end <= _ram_end, "the variables do not fit in the program's RAM")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
