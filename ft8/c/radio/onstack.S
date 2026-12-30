	.text
	.align 2
	.global on_stack
	// r0, r1: the arguments of fn (r2), run with its stack at r3
on_stack:
	subi	r3, 8
	mov	r12, sp
	stw	r12, (r3, 0)
	stw	r15, (r3, 4)
	mov	sp, r3
	jsr	r2
	ldw	r15, (sp, 4)
	ldw	r12, (sp, 0)
	mov	sp, r12
	rts
