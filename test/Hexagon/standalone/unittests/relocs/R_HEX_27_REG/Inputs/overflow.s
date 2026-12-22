	.text
	.file	"msg.s"
	.globl	foo
	.balign 32
	.type	foo,@function
foo:                                    // @foo
	{
		r0 = iconst(#.L.str)
	}
.Ltmp0:
	.size	foo, .Ltmp0-foo

	.type	.L.str,@object          // @.str
	.section	.rodata.overflow,"aMS",@progbits,1
        // The linker script places this string out of range of _MSG_BASE_.
.L.str:
	.string	"string"
	.size	.L.str, 7
