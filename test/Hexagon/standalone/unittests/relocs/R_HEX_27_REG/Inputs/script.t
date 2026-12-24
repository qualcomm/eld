SECTIONS {
.text : { *(.text*) }
.rodata (0xf000) : {
            _MSG_BASE_ = .;
            . = . + 100;
            *(.rodata.str1.8)
          }
/* Preserve the 512 MiB + 100 relocation value without padding. */
.rodata.overflow 0x2000f064 : { *(.rodata.overflow) }
}
