/* aastock: code and constants execute in place in flash behind APFM
 * (LOAD, which `rnse staged` checks); variables, stacks and the heap
 * are in RAMSIZE bytes of RAM from RAM, claimed at stage 2 from the
 * boot ROM's pool as the stock modules claim theirs (main.c,
 * claim), the variables' first values copied there then. */
SECTIONS
{
    . = LOAD;
    _program = .;
    /* aa_key_pin and aa_knob_pin (start.S) at their addresses, with
     * start.S's own code before them and everything else behind. */
    .text : { KEEP(*(.head)) *start.o(.text*) . = 0x3ec; KEEP(*(.pin_key)) . = 0x4ec; KEEP(*(.pin_knob)) *(.text*) *(.rodata*) . = ALIGN(4); }
    _data_load = .;
    /* (A word of its own, so that the section is there, and the
     * variables behind it in RAM, whatever the program has.) */
    .data RAM : AT(_data_load) { _data_start = .; LONG(0) *(.data*) . = ALIGN(4); _data_end = .; }
    .bss : { *(.bss*) *(COMMON) . = ALIGN(4); _bss_end = .; }
    _viewer = _data_load + (_data_end - _data_start);
    _ram_end = RAM + RAMSIZE;
    ASSERT(_bss_end <= _ram_end, "the variables do not fit in the program's RAM")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
