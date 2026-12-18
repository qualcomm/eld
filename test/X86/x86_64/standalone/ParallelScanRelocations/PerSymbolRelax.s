## GOT allocation must preserve relaxation work at every call site.

# RUN: %llvm-mc -triple=x86_64 -filetype=obj %s -o %t.o
# RUN: %link %linkopts --relax -shared --no-threads %t.o -o %t.serial.so
# RUN: %link %linkopts --relax -shared --enable-threads=all --thread-count=4 %t.o -o %t.parallel.so
# RUN: %diff %t.serial.so %t.parallel.so
# RUN: %objdump -d %t.parallel.so | %filecheck %s

# CHECK: <caller>:
# CHECK-NEXT: {{.*}} addr32 call{{.*}} <foo>
# CHECK-NEXT: {{.*}} addr32 call{{.*}} <foo>
# CHECK-NEXT: {{.*}} ret

.data
.long foo@GOTPCREL
.text
.globl caller
caller:
  call *foo@GOTPCREL(%rip)
  call *foo@GOTPCREL(%rip)
  ret
.local foo
.type foo,@function
foo:
  ret
