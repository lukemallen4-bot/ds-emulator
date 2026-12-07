/* Used for both CPUs; build.py passes the load address as --defsym LOAD_ADDR. */
ENTRY(_start)
SECTIONS {
    . = LOAD_ADDR;
    .text   : { *(.text.start) *(.text*) }
    .rodata : { *(.rodata*) }
    .data   : { *(.data*) }
    .bss (NOLOAD) : { . = ALIGN(4); __bss_start = .; *(.bss*) *(COMMON); . = ALIGN(4); __bss_end = .; }
}
