/* Mocks for the grain worker's simulator test (test_main_grain_cpu1.c), at the real firmware
   addresses with the jmp trick. OlyTaskSleep calls the test's t_on_sleep (C), which plays CPU0. */
	.macro	MOCK name
	.section .fw.\name,"ax"
	jmp	_mock_\name
	.section .mock,"ax"
_mock_\name:
	.endm

/* int OlyTaskSleep(ticks@D0); ret [d2],8 */
	MOCK	OlyTaskSleep
	add	-12,sp
	call	_t_on_sleep,[],0
	add	12,sp
	mov	0xdead0d02,d2
	mov	0,d0
	ret	[d2],8

/* void dcache_purge_all_irqsafe(); ret [d2],8 */
	MOCK	dcache_purge_all_irqsafe
	mov	(_t_purges),d1
	add	1,d1
	mov	d1,(_t_purges)
	mov	0xdead0d02,d2
	ret	[d2],8
