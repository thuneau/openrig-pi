/* pi_guard_call: runs a function whose crash ends only that function. The core that uses it gets exception vectors of
 * its own. */
#ifndef PI_USER_TEST
	.text
	.align 2
	.globl pi_guard_call
pi_guard_call:				/* x0 = function, x1 = its argument */
	adrp	x2, guard_regs
	add	x2, x2, :lo12:guard_regs
	stp	x19, x20, [x2, #0]
	stp	x21, x22, [x2, #16]
	stp	x23, x24, [x2, #32]
	stp	x25, x26, [x2, #48]
	stp	x27, x28, [x2, #64]
	stp	x29, x30, [x2, #80]
	stp	d8, d9, [x2, #96]
	stp	d10, d11, [x2, #112]
	stp	d12, d13, [x2, #128]
	stp	d14, d15, [x2, #144]
	mov	x3, sp
	mrs	x4, fpcr
	stp	x3, x4, [x2, #160]
	mrs	x3, daif		/* the processor's mode, to come back to */
	mrs	x4, spsel
	orr	x3, x3, x4
	orr	x3, x3, #4
	str	x3, [x2, #176]
	mov	x3, #1
	str	x3, [x2, #184]		/* on */
	mov	x3, x0
	mov	x0, x1
	blr	x3
	mov	x0, #0
	adrp	x2, guard_regs
	add	x2, x2, :lo12:guard_regs
	str	xzr, [x2, #184]
	b	2f
guard_out:				/* it crashed */
	adrp	x2, guard_regs
	add	x2, x2, :lo12:guard_regs
	mov	x0, #1
2:	ldp	x3, x4, [x2, #160]
	mov	sp, x3
	msr	fpcr, x4
	ldp	x19, x20, [x2, #0]
	ldp	x21, x22, [x2, #16]
	ldp	x23, x24, [x2, #32]
	ldp	x25, x26, [x2, #48]
	ldp	x27, x28, [x2, #64]
	ldp	x29, x30, [x2, #80]
	ldp	d8, d9, [x2, #96]
	ldp	d10, d11, [x2, #112]
	ldp	d12, d13, [x2, #128]
	ldp	d14, d15, [x2, #144]
	ret

	.globl pi_guard_init
pi_guard_init:
	adrp	x1, guard_vectors
	add	x1, x1, :lo12:guard_vectors
	msr	vbar_el1, x1
	isb
	ret

	/* Circle's own handlers (exceptionstub64.S) for everything but a crash in a guarded function */
	.align	11
guard_vectors:
	.rept	2			/* from the current level with either stack: Circle's code uses the first */
	.align	7
	b	guard_sync
	.align	7
	b	IRQStub
	.align	7
	b	FIQStub
	.align	7
	b	SErrorStub
	.endr
	.rept	8
	.align	7
	b	UnexpectedStub
	.endr

guard_sync:
	msr	tpidr_el1, x0		/* no stack here: it may be what broke */
	adrp	x0, guard_regs
	add	x0, x0, :lo12:guard_regs
	ldr	x0, [x0, #184]
	cbnz	x0, 1f
	mrs	x0, tpidr_el1
	b	SynchronousStub
1:	adrp	x0, guard_regs
	add	x0, x0, :lo12:guard_regs
	str	xzr, [x0, #184]
	ldr	x0, [x0, #176]
	msr	spsr_el1, x0
	adrp	x0, guard_out
	add	x0, x0, :lo12:guard_out
	msr	elr_el1, x0
	eret

	.bss
	.align	6
guard_regs:
	.skip	192
#endif
