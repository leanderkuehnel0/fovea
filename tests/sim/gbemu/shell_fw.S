/*
 * Mocks the gbemu shell test (test_shell.c) needs on top of ../log/fw.S (files, heap, sleep,
 * sprintf, PSW, the USB key), ../cfg/fw.S (cache purge) and ../key/appevent.S (the recording
 * appevent_post), placed at the real firmware addresses with the jmp trick: the cache calls of the
 * hook runtime, and forwards to c_OlyTaskCreate, c_recfile_alloc and c_recfile_free (A0, A1, D0,
 * D1 and the entry SP in mreg[], the C function's D0 returned in D0 and A0).
 */
	.macro	MOCK name
	.section .fw.\name,"ax"
	jmp	_mock_\name
	.section .mock,"ax"
_mock_\name:
	.endm

	.macro	FORWARD name, frame, regs:vararg
	MOCK	\name
	mov	a0,(_mreg)
	mov	a1,(_mreg+4)
	mov	d0,(_mreg+8)
	mov	d1,(_mreg+12)
	mov	sp,a0
	mov	a0,(_mreg+16)
	add	-12,sp
	call	_c_\name,[],0
	add	12,sp
	mov	d0,a0
	ret	\regs,\frame
	.endm

/* void cache_invalidate(d@D0); ret [d2],8 */
	MOCK	cache_invalidate
	ret	[d2],8

/* unsigned cache_enable(d@D0); retf [d2],4 */
	MOCK	cache_enable
	ret	[d2],4

/* unsigned cache_busy(d@D0); retf [],0: never busy */
	MOCK	cache_busy
	mov	0,d0
	ret	[],0

	FORWARD	OlyTaskCreate, 48, [d2,d3,a2,a3]
	FORWARD	recfile_alloc, 0x20, [d2,d3]
	FORWARD	recfile_free, 8, [d2]

/* void sim_exit(code@D0): ends the simulation with this exit status */
	.section .mock,"ax"
	.global	_sim_exit
_sim_exit:
	mov	d0,d1
	mov	1,d0
	syscall
