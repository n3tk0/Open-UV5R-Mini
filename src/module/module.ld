/* Open-UV5R-Mini: one app module (docs/PATCH-UPDATE.md). Linked on its own, at its own place, against the system's
 * fixed entries (api.ld): nothing of the system's layout is in it. APP_* come from modules.mk. */
INCLUDE src/module/api.ld
ENTRY(APP_DEF)
MEMORY {
  slot (rx)  : ORIGIN = 0x01E52000, LENGTH = 0x25000   /* the modules, and the big run slot of the external flash's apps (map.h MAP_BIG) */
  ram (rwx)  : ORIGIN = 0x00009000, LENGTH = 0x22DC0   /* the modules' RAM (modules.h), or a resident app's (map.h): the ASSERT below keeps each in its own */
}
SECTIONS {
  .head APP_AT : {
    LONG(0x31444F4D) SHORT(API_MAJOR) SHORT(API_COUNT) LONG(APP_DEF) LONG(__mod_end - APP_AT)
    LONG(__data_load) LONG(__data_start) LONG(__data_end) LONG(__bss_end)
    BYTE(APP_ID) BYTE(APP_FLAGS) BYTE(APP_UNITS) BYTE(0) LONG(4)
    SHORT(APP_VER) SHORT(0) LONG(0) LONG(0) LONG(0) LONG(0) LONG(0)
  } > slot
  .text : { KEEP(*(.rodata.APP_*)) *(.text*) *(.rodata*) *(.srodata*) . = ALIGN(4); } > slot
  .data APP_RAM : ALIGN(4) { __data_start = .; *(.data*) *(.sdata*) . = ALIGN(4); __data_end = .; } > ram AT> slot
  __data_load = LOADADDR(.data);
  __mod_end = __data_load + SIZEOF(.data);
  .bss (NOLOAD) : ALIGN(4) { *(.bss*) *(.sbss*) *(.ram2*) *(COMMON) . = ALIGN(4); __bss_end = .; } > ram
  ASSERT(__mod_end <= APP_AT + APP_UNITS * 0x800, "the module is bigger than its units (modules.def)")
  ASSERT(__bss_end <= APP_RAM + APP_RAM_LEN, "the module uses more RAM than it has (modules.def)")
  /DISCARD/ : { *(.comment) *(.note*) *(.llvm*) *(.eh_frame*) }
}
