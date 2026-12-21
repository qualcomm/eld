.section .tbss,"awT",@nobits
.p2align 3
.type local_tls, @object
local_tls:
  .zero 8

.text
  adrp x0, :gottprel:local_tls
  ldr x0, [x0, :gottprel_lo12:local_tls]

.data
.p2align 3
local_data:
  .quad 0
  .quad local_data@AUTH(da,42)
  .quad local_data
