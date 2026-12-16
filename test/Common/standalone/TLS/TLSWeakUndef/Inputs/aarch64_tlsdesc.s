        .weak   w

.text
foo_desc:
        adrp  x0, :tlsdesc:w
        ldr   x1, [x0, :tlsdesc_lo12:w]
        add   x0, x0, :tlsdesc_lo12:w
        .tlsdesccall w
        blr   x1
