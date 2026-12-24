.section .tdata,"awT",%progbits
.global initialized_tls
initialized_tls:
  .long 1
.section .tbss,"awT",%nobits
.global empty_tls
empty_tls:
