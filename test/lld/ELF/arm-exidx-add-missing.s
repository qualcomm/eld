// REQUIRES: arm
// RUN: %llvm-mc -filetype=obj -triple=armv7a-none-linux-gnueabi --arm-add-build-attributes %s -o %t
// RUN: %link %linkopts %t --no-merge-exidx-entries -o %t2
// RUN: %objdump -s %t2 | %filecheck %s
// RUN: %link %linkopts %t -o %t3
// RUN: %objdump -s %t3 | %filecheck %s --check-prefix=CHECK-MERGE

/// The ARM.exidx section is a table of 8-byte entries of the form:
/// | PREL31 Relocation to start of function | Unwinding information |
/// The range of addresses covered by the table entry is terminated by the
/// next table entry. This means that an executable section without a .ARM.exidx
/// section does not terminate the range of addresses. To fix this the linker
/// synthesises an EXIDX_CANTUNWIND entry for each section without a .ARM.exidx
/// section.

        .syntax unified

        /// Expect inline unwind instructions
        .section .text.01, "ax", %progbits
        .global f1
f1:
        .fnstart
        bx lr
        .save {r7, lr}
        .setfp r7, sp, #0
        .fnend

        /// Expect no unwind information from assembler. The linker must
        /// synthesise an EXIDX_CANTUNWIND entry to prevent an exception
        /// thrown through f2 from matching against the unwind instructions
        /// for f1.
        .section .text.02, "ax", %progbits
        .global f2
f2:
        bx lr


        /// Expect 1 EXIDX_CANTUNWIND entry that can be merged into the linker
        /// generated EXIDX_CANTUNWIND as if the assembler had generated it.
        .section .text.03, "ax",%progbits
        .global f3
f3:
        .fnstart
        bx lr
        .cantunwind
        .fnend

        /// Dummy implementation of personality routines to satisfy reference
        /// from exception tables, linker will generate EXIDX_CANTUNWIND.
        .section .text.__aeabi_unwind_cpp_pr0, "ax", %progbits
        .global __aeabi_unwind_cpp_pr0
__aeabi_unwind_cpp_pr0:
        bx lr

/// BFD coalesces CANTUNWIND even with --no-merge-exidx-entries, and does
/// not add a sentinel when the final entry is already CANTUNWIND.
/// f1, (f2, f3, __aeabi_unwind_cpp_pr0)
// CHECK: Contents of section .ARM.exidx:
// CHECK-NEXT: 0010 f0ffff7f 08849780 ecffff7f 01000000
// CHECK-NEXT: Contents of section .ARM.attributes:

// CHECK-MERGE: Contents of section .ARM.exidx:
// CHECK-MERGE-NEXT: 0010 f0ffff7f 08849780 ecffff7f 01000000
// CHECK-MERGE-NEXT: Contents of section .ARM.attributes:
