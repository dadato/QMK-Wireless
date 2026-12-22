/* SDK app_main/boot_vectors contract, not an STM32 Reset_Handler startup.
 * Also link the local SDK syscall_gcc.txt ROM symbol script. */
MEMORY
{
    FLASH (rx) : ORIGIN = 0x10000000, LENGTH = 128K
    RST_MEM (xrw) : ORIGIN = 0x11000000, LENGTH = 0x100
    RAM (xrw) : ORIGIN = 0x11001000, LENGTH = 0xB000
}
ENTRY(main)
SECTIONS
{
    .jump_table : ALIGN(4) {
        KEEP(*(jump_table_0))
        KEEP(*(jump_table_1))
        KEEP(*(jump_table_2))
        KEEP(*(jump_table_3))
        KEEP(*(jump_table_4))
    } > FLASH
    .text : ALIGN(0x2000) {
        *(.text .text.*)
        *(.rodata .rodata.* .constdata .constdata.*)
        *(.glue_7 .glue_7t)
        KEEP(*(.eh_frame*))
    } > FLASH
    .core_driver_entry : ALIGN(4) {
        __core_driver_start__ = .; KEEP(*(.core_driver_entry)) __core_driver_end__ = .;
    } > FLASH
    .bus_driver_entry : ALIGN(4) {
        __bus_driver_start__ = .; KEEP(*(*.bus_driver_entry)) __bus_driver_end__ = .;
    } > FLASH
    .early_driver_entry : ALIGN(4) {
        __early_driver_start__ = .; KEEP(*(*.early_driver_entry)) __early_driver_end__ = .;
    } > FLASH
    .vfs_driver_entry : ALIGN(4) {
        __vfs_driver_start__ = .; KEEP(*(*.vfs_driver_entry)) __vfs_driver_end__ = .;
    } > FLASH
    .level0_driver_entry : ALIGN(4) {
        __level0_driver_start__ = .; KEEP(*(*.level0_driver_entry)) __level0_driver_end__ = .;
    } > FLASH
    .level1_driver_entry : ALIGN(4) {
        __level1_driver_start__ = .; KEEP(*(*.level1_driver_entry)) __level1_driver_end__ = .;
    } > FLASH
    .level2_driver_entry : ALIGN(4) {
        __level2_driver_start__ = .; KEEP(*(*.level2_driver_entry)) __level2_driver_end__ = .;
    } > FLASH
    .level3_driver_entry : ALIGN(4) {
        __level3_driver_start__ = .; KEEP(*(*.level3_driver_entry)) __level3_driver_end__ = .;
    } > FLASH
    .post_driver_entry : ALIGN(4) {
        __post_driver_start__ = .; KEEP(*(*.post_driver_entry)) __post_driver_end__ = .;
    } > FLASH
    .inits : ALIGN(4) {
        __vector_regions_array_start = .;
        LONG(LOADADDR(.isr_vector)); LONG(ADDR(.isr_vector)); LONG(ADDR(.isr_vector)+SIZEOF(.isr_vector));
        __vector_regions_array_end = .;
        __critical_regions_array_front_start = .;
        LONG(LOADADDR(.critical_regions_front)); LONG(ADDR(.critical_regions_front)); LONG(ADDR(.critical_regions_front)+SIZEOF(.critical_regions_front));
        __critical_regions_array_front_end = .;
        __critical_regions_array_start = .;
        LONG(LOADADDR(.critical_regions)); LONG(ADDR(.critical_regions)); LONG(ADDR(.critical_regions)+SIZEOF(.critical_regions));
        __critical_regions_array_end = .;
        __data_regions_array_start = .;
        LONG(LOADADDR(.data)); LONG(ADDR(.data)); LONG(ADDR(.data)+SIZEOF(.data));
        __data_regions_array_end = .;
        __bss_regions_array_start = .;
        LONG(ADDR(.bss)); LONG(ADDR(.bss)+SIZEOF(.bss));
        __bss_regions_array_end = .;
        KEEP(*(.init)) KEEP(*(.fini))
        . = ALIGN(4);
        __preinit_array_start = .;
        KEEP(*(.preinit_array_sysinit .preinit_array_sysinit.*))
        KEEP(*(.preinit_array_platform .preinit_array_platform.*))
        KEEP(*(.preinit_array .preinit_array.*))
        __preinit_array_end = .;
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array))
        __init_array_end = .;
        __fini_array_start = .;
        KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array))
        __fini_array_end = .;
    } > FLASH
    .ARM.extab : ALIGN(4) { *(.ARM.extab* .gnu.linkonce.armextab.*) } > FLASH
    .ARM.exidx : ALIGN(4) {
        __exidx_start = .; *(.ARM.exidx* .gnu.linkonce.armexidx.*) __exidx_end = .;
    } > FLASH
    _etext = .; __etext = .;
    .isr_vector : ALIGN(4) {
        __vectors_start = ABSOLUTE(.); KEEP(*(.isr_vector)) __vectors_end = ABSOLUTE(.);
    } > RST_MEM AT> FLASH
    .critical_regions_front : ALIGN(4) { *(.ram_code_front.*) *(ram_code_front*) . = ALIGN(4); } > RAM AT> FLASH
    .critical_regions : ALIGN(4) { *(.ram_code.*) *(ram_code*) *(.after_vectors .after_vectors.*) . = ALIGN(4); } > RAM AT> FLASH
    .data : ALIGN(4) {
        __data_start__ = .; *(.data .data.*) . = ALIGN(4); __data_end__ = .;
    } > RAM AT> FLASH
    .bss (NOLOAD) : ALIGN(4) {
        __bss_start__ = .; *(.bss .bss.*) *(COMMON) . = ALIGN(4); __bss_end__ = .;
    } > RAM
    .noinit (NOLOAD) : ALIGN(4) { _noinit = .; *(.noinit .noinit.*) . = ALIGN(4); _end_noinit = .; } > RAM
    .user_heap_section (NOLOAD) : ALIGN(4) { . += 0x400; } > RAM
    .heap_ke (NOLOAD) : ALIGN(4) { KEEP(*(heap_ke)) } > RAM
    .stack_section ORIGIN(RAM) + LENGTH(RAM) - 0x800 (NOLOAD) : {
        __stack_start__ = .; KEEP(*(stack_section)) . = ALIGN(8); __stack_end__ = .;
    } > RAM
    PROVIDE(end = _end_noinit); PROVIDE(_end = _end_noinit);
    PROVIDE(__end = _end_noinit); PROVIDE(__end__ = _end_noinit);
    ASSERT(LOADADDR(.data) + SIZEOF(.data) <= ORIGIN(FLASH) + LENGTH(FLASH), "BOOT exceeds 128KB")
    ASSERT(__stack_end__ <= ORIGIN(RAM) + LENGTH(RAM), "BOOT stack overflow")
}
