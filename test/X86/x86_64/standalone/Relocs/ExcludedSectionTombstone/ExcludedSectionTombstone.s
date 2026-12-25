#---ExcludedSectionTombstone.s--------------------- Executable --------------#
#BEGIN_COMMENT
# Debug references to an SHF_EXCLUDE section get the tombstone value: 1 in
# .debug_ranges and .debug_loc, where (0,0) ends the list, and 0 elsewhere.
# References to a live section keep their address.
#END_COMMENT
#START_TEST
# RUN: %llvm-mc -triple=x86_64 -filetype=obj %s -o %t.o
# RUN: %link %linkopts -e _start --section-start=.text=0x1000 %t.o -o %t.out
# RUN: %readelf -x .debug_info -x .debug_ranges -x .debug_loc -x .debug_addr %t.out | %filecheck %s
#END_TEST

# CHECK-LABEL: section '.debug_info':
# CHECK-NEXT:  0x00000000 00000000 00000000 00100000 00000000
# CHECK-LABEL: section '.debug_ranges':
# CHECK-NEXT:  0x00000000 01000000 00000000 01000000 00000000
# CHECK-NEXT:  0x00000010 00100000 00000000 01100000 00000000
# CHECK-NEXT:  0x00000020 00000000 00000000 00000000 00000000
# CHECK-LABEL: section '.debug_loc':
# CHECK-NEXT:  0x00000000 01000000 00000000 01000000 00000000
# CHECK-NEXT:  0x00000010 00000000 00000000 00000000 00000000
# CHECK-LABEL: section '.debug_addr':
# CHECK-NEXT:  0x00000000 00000000 00000000 00100000 00000000

.section .text,"ax",@progbits
.globl _start
_start:
  ret
.Lend:

.section .excluded,"ae",@progbits
.Lexcluded:
  .quad 0
.Lexcluded_end:

.section .debug_info,"",@progbits
  .quad .Lexcluded
  .quad _start

.section .debug_ranges,"",@progbits
  .quad .Lexcluded, .Lexcluded_end
  .quad _start, .Lend
  .quad 0, 0

.section .debug_loc,"",@progbits
  .quad .Lexcluded, .Lexcluded_end
  .quad 0, 0

.section .debug_addr,"",@progbits
  .quad .Lexcluded
  .quad _start
