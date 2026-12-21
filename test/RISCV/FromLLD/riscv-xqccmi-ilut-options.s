## Select ILUT relaxation explicitly by extension. Unsupported extension names
## are rejected, and the last enable/disable option takes precedence.
#
# REQUIRES: riscv32
#
# RUN: %llvm-mc -filetype=obj -mattr=+relax,+experimental-xqccmi %s -o %t.o
# RUN: %link %linkopts --relax-ilut=xqccmi %t.o -o %t.explicit
# RUN: %link %linkopts --relax-ilut=XQCCMI %t.o -o %t.upper
# RUN: %link %linkopts --relax-ilut %t.o -o %t.bare
# RUN: %link %linkopts --no-relax-ilut --relax-ilut=xqccmi %t.o -o %t.enabled
# RUN: %link %linkopts --relax-ilut=xqccmi --no-relax-ilut %t.o -o %t.disabled
# RUN: %link %linkopts --relax-ilut --no-relax-ilut %t.o -o %t.disabled-bare
# RUN: %objdump -d --section=.text --mattr=+experimental-xqccmi %t.explicit \
# RUN:   | %filecheck --check-prefix=ENABLED %s
# RUN: %objdump -d --section=.text --mattr=+experimental-xqccmi %t.upper \
# RUN:   | %filecheck --check-prefix=ENABLED %s
# RUN: %objdump -d --section=.text --mattr=+experimental-xqccmi %t.bare \
# RUN:   | %filecheck --check-prefix=ENABLED %s
# RUN: %objdump -d --section=.text --mattr=+experimental-xqccmi %t.enabled \
# RUN:   | %filecheck --check-prefix=ENABLED %s
# RUN: %objdump -d --section=.text --mattr=+experimental-xqccmi %t.disabled \
# RUN:   | %filecheck --check-prefix=DISABLED %s
# RUN: %objdump -d --section=.text --mattr=+experimental-xqccmi %t.disabled-bare \
# RUN:   | %filecheck --check-prefix=DISABLED %s
# RUN: %not %link %linkopts --relax-ilut=zcmi %t.o -o %t.invalid 2>&1 \
# RUN:   | %filecheck --check-prefix=INVALID %s
# RUN: %not %link %linkopts --relax-ilut=xqccmt %t.o -o %t.invalid 2>&1 \
# RUN:   | %filecheck --check-prefix=INVALID %s
# RUN: %not %link %linkopts --relax-ilut=unknown %t.o -o %t.invalid 2>&1 \
# RUN:   | %filecheck --check-prefix=INVALID %s
# RUN: %not %link %linkopts --relax-ilut= %t.o -o %t.invalid 2>&1 \
# RUN:   | %filecheck --check-prefix=INVALID %s
# RUN: %not %link %linkopts --relax-ilut=xqccmi -shared %t.o -o %t.so 2>&1 \
# RUN:   | %filecheck --check-prefix=SHARED %s
#
# ENABLED-COUNT-5: qc.cm.ilut
# DISABLED-NOT: qc.cm.ilut
# INVALID: Invalid value for --relax-ilut=:
# SHARED: Xqccmi instruction lookup table relaxation is not supported for shared libraries

.text
.globl _start
.option norvc
_start:
  .rept 5
  addi a0, a0, 1
  addi a1, a1, 2
  .endr
  ret
