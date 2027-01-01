ENTRY(hash_blocks)
SECTIONS {
    . = 0;
    .text : { *(.entry) *(.text .text.*) *(.rodata .rodata.*) }
    ASSERT(hash_blocks == 0, "long mode call must land on hash_blocks")
    .data : { *(.data .data.*) *(.bss .bss.*) *(.got .got.*) }
    ASSERT(SIZEOF(.data) == 0, "long mode worker must be self-contained")
    /DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) }
}
