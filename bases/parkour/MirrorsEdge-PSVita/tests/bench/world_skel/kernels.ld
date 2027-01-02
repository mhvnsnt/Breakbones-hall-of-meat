__dso_handle = 0;
SECTIONS {
  . = 0x10000;
  .text : { *(.text._ZN3amr14quat_normalize*) *(.text._ZN3amr15mat4_from_xform*) *(.text._ZN3amr8mat4_mul*) *(.text._ZNK3amr5World10next_awake*) *(.text._ZN3amrL10normalized*) }
  .rodata : { *(.rodata*) }
  /DISCARD/ : { *(*) }
}
