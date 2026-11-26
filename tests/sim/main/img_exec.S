/* img_exec at its real address with its real first six bytes, for the main R/B swap simulator
   test (test_main_rbswap.c). It records the colour matrix the pass sees (IMG_CTRL +0x60 ->
   IMG_PARAM +0x18, 9 x s16) in seen_mat. If store_new is set it then stores 0x40 into ashMat[1],
   as a firmware task updating the matrix during the pass would. It records the white-balance
   gains at IMG_PARAM +0x2A, +0x30 and +0x44 in seen_gains; if store_gain is set it stores 0x111
   into +0x2A, as a firmware task updating the gains would. It records the tone bytes at +0x4C,
   +0x4D, +0x50 and +0x51 in seen_tone; if store_tone is set it stores 1 into +0x4D (contrast). Without IMG_PARAM it only returns. Returns 0x2d00; CALL [d2,d3,a2,a3],0x14. */
	.section .fw.img_exec,"ax"
	.global	_fw_mock_img_exec
_fw_mock_img_exec:
	.byte	0x93,0x9a,0x00,0x31,0x50,0x80	/* mov a0,a3; mov 0,a2; mov (0x8050),d1 -- relocate span */
	mov	(0x60,a3),a0
	cmp	0,a0
	beq	2f
	add	0x18,a0
	mov	_seen_mat,a1
	mov	9,d0
1:	movhu	(a0),d1
	movhu	d1,(a1)
	add	2,a0
	add	2,a1
	add	-1,d0
	bne	1b
	mov	(0x60,a3),a0
	mov	_seen_gains,a1
	movhu	(0x2a,a0),d1
	movhu	d1,(a1)
	movhu	(0x30,a0),d1
	movhu	d1,(2,a1)
	movhu	(0x44,a0),d1
	movhu	d1,(4,a1)
	mov	_seen_tone,a1
	movbu	(0x4c,a0),d1
	movbu	d1,(a1)
	movbu	(0x4d,a0),d1
	movbu	d1,(1,a1)
	movbu	(0x50,a0),d1
	movbu	d1,(2,a1)
	movbu	(0x51,a0),d1
	movbu	d1,(3,a1)
	mov	(_store_tone),d0
	cmp	0,d0
	beq	4f
	mov	1,d1
	movbu	d1,(0x4d,a0)
4:	mov	(_store_gain),d0
	cmp	0,d0
	beq	3f
	mov	0x111,d1
	movhu	d1,(0x2a,a0)
3:	mov	(_store_new),d0
	cmp	0,d0
	beq	2f
	mov	(0x60,a3),a0
	mov	0x40,d1
	movhu	d1,(0x1a,a0)
2:	mov	0xdead0d02,d2
	mov	0xdead0d03,d3
	mov	0xdead0a02,a2
	mov	0xdead0a03,a3
	mov	0x2d00,d0
	ret	[d2,d3,a2,a3],0x14

	.section .mock,"ax"
/* unsigned fw_exec_caller(ctrl@D0): enters img_exec as its firmware callers do (A0, CALL
   [d2,d3,a2,a3],0x14) with sentinels in D2/D3/A2/A3; returns 0xbad if any of them or SP changed;
   caller: [d2,d3,a2,a3],0x18. */
	.global	_fw_exec_caller
_fw_exec_caller:
	mov	sp,a2
	mov	a2,(4,sp)
	mov	d0,a0
	mov	0x5a5a0002,d2
	mov	0x5a5a0003,d3
	mov	0x5a5a000a,a2
	mov	0x5a5a000b,a3
	call	fw_addr_img_exec,[d2,d3,a2,a3],0x14
	cmp	0x5a5a0002,d2
	bne	.Lbad
	cmp	0x5a5a0003,d3
	bne	.Lbad
	cmp	0x5a5a000a,a2
	bne	.Lbad
	cmp	0x5a5a000b,a3
	bne	.Lbad
	mov	(4,sp),a1
	mov	sp,a0
	cmp	a1,a0
	bne	.Lbad
	ret	[d2,d3,a2,a3],0x18
.Lbad:	mov	0xbad,d0
	ret	[d2,d3,a2,a3],0x18

/* GCC -> Panasonic thunk: unsigned call_fw_exec_caller(void *ctrl); GCC passes it in D0. */
	.global	_call_fw_exec_caller
_call_fw_exec_caller:
	add	-4,sp
	call	_fw_exec_caller,[d2,d3,a2,a3],0x18
	ret	[],4

/* void sim_write(buf@D0, len@D1): SYS_write to stdout (GDB simulator), for the full failure mask */
	.section .mock,"ax"
	.global	_sim_write
_sim_write:
	add	-20,sp
	mov	d0,(12,sp)
	mov	d1,(16,sp)
	mov	1,d1
	mov	5,d0
	syscall
	add	20,sp
	ret	[],0
