SECTIONS { . = 0x4d000000; _image = .; .text : { *(.head) *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) . = ALIGN(16); } _shim_end = .; /DISCARD/ : { *(.ARM*) *(.comment) *(.note*) } }
