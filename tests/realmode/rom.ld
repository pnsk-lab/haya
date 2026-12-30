OUTPUT_FORMAT(binary)
SECTIONS {
    .origin 0 : { BYTE(0) }
    . = 0x100;
    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }
    .bss : { *(.bss .bss.*) *(COMMON) }
    ASSERT(. < 0xb000, "test image too large")
    .copy 0xff00 : { *(.copy) }
    .reset 0xfff0 : { *(.reset) }
    .last 0xffff : { BYTE(0) }
    /DISCARD/ : { *(.note*) *(.eh_frame*) *(.comment) }
}
