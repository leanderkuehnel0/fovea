/*
 * Mock firmware for the MySet simulator test (test_myset.c), linked with tests/sim/log/fw.S and
 * tests/sim/cfg/fw.S. setting_get, api_modedial_get and setting_ctl_get forward to C (c_<name>,
 * registers in mreg[] as in log/fw.S). The SettingController's stock saveCustom, clearCustom and
 * loadCustom sit at their real addresses (firmware.toml slots.setting_ctl_*) and are entered with
 * `calls`: each counts, records its bank (and cmd) in mock_my[] and returns mock_my[6].
 *   mock_my: [0] saves, [1] save bank, [2] clears, [3] loads, [4] load bank, [5] load cmd,
 *            [6] the result, [7] clear bank
 * ui_key_inject_level forwards to C.
 */
	.macro	MOCK name
	.section .fw.\name,"ax"
	jmp	_mock_\name
	.section .mock,"ax"
_mock_\name:
	.endm

	.macro	FORWARD name, regs, frame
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

	FORWARD	api_modedial_get, [d2], 8
	FORWARD	setting_ctl_get, [], 4

/* setting_get: ret [d2,d3],16 (a register list the macro cannot take) */
	MOCK	setting_get
	mov	a0,(_mreg)
	mov	a1,(_mreg+4)
	mov	d0,(_mreg+8)
	mov	d1,(_mreg+12)
	mov	sp,a0
	mov	a0,(_mreg+16)
	add	-12,sp
	call	_c_setting_get,[],0
	add	12,sp
	mov	d0,a0
	ret	[d2,d3],16

/* ui_key_inject_level: ret [d2,d3,a2,a3],36 */
	MOCK	ui_key_inject_level
	mov	a0,(_mreg)
	mov	a1,(_mreg+4)
	mov	d0,(_mreg+8)
	mov	d1,(_mreg+12)
	mov	sp,a0
	mov	a0,(_mreg+16)
	add	-12,sp
	call	_c_ui_key_inject_level,[],0
	add	12,sp
	mov	d0,a0
	ret	[d2,d3,a2,a3],36

/* saveCustom 0x6EB8D82A: unsigned (ctl@A0, bank@D0) */
	.section .fw.stock_save,"ax"
_mock_stock_save:
	add	-4,sp
	mov	(_mock_my),d1
	add	1,d1
	mov	d1,(_mock_my)
	mov	d0,(_mock_my+4)
	mov	(_mock_my+24),d0
	ret	[],4

/* clearCustom 0x6EB8D017: unsigned (ctl@A0, bank@D0) */
	.section .fw.stock_clear,"ax"
_mock_stock_clear:
	add	-4,sp
	mov	(_mock_my+8),d1
	add	1,d1
	mov	d1,(_mock_my+8)
	mov	d0,(_mock_my+28)
	mov	(_mock_my+24),d0
	ret	[],4

/* loadCustom 0x6EB8D499: unsigned (ctl@A0, bank@D0, cmd@D1) */
	.section .fw.stock_load,"ax"
_mock_stock_load:
	add	-4,sp
	mov	d0,(_mock_my+16)
	mov	d1,(_mock_my+20)
	mov	(_mock_my+12),d0
	add	1,d0
	mov	d0,(_mock_my+12)
	mov	(_mock_my+24),d0
	ret	[],4
