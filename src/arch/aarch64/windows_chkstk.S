.text
.globl __chkstk
.p2align 2
__chkstk:
	// Windows passes the frame size in 16-byte units in x15.
	// Touch each guard page before the caller moves sp.
	mov x16, sp
	lsl x17, x15, #4
	cmp x17, #4096
	b.lo .Ltail
.Lpage:
	sub x16, x16, #4096
	ldr xzr, [x16]
	sub x17, x17, #4096
	cmp x17, #4096
	b.hs .Lpage
.Ltail:
	sub x16, x16, x17
	ldr xzr, [x16]
	ret
