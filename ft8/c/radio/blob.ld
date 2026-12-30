ENTRY(entry)
SECTIONS { . = 0x00044400; .text : { *(.entry) *(.text*) *(.rodata*) *(.data*) } . = ALIGN(4); __bss_start__ = .; .bss : { *(.bss*) *(COMMON) } __bss_end__ = .; }
