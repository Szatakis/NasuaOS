OUTPUT_FORMAT(elf32-littlearm)
ENTRY(_start)

PHDRS
{
    requests PT_LOAD;
    text PT_LOAD;
    rodata PT_LOAD;
    data PT_LOAD;
}

SECTIONS
{
    . = 0x4f000000;
    .limine_requests : {
        KEEP(*(.limine_requests_start))
        KEEP(*(.limine_requests))
        KEEP(*(.limine_requests_end))
    } :requests

    . = ALIGN(0x1000);
    .text : { *(.text.start) *(.text*) } :text
    . = ALIGN(0x1000);
    .rodata : { *(.rodata*) } :rodata
    . = ALIGN(0x1000);
    .data : { *(.data*) } :data
    .bss : { *(COMMON) *(.bss*) } :data

    . = ALIGN(16);
    .stack (NOLOAD) : {
        . = . + 0x10000;
        stack_top = .;
    } :data

    /DISCARD/ : { *(.eh_frame*) *(.note .note.*) }
}
