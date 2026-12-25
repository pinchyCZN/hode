! hode_sat start-up (docs/saturn_boot.txt).
!
! The first program starts here, at its load address 06004000H: the
! boot ROM jumps to it from IP.BIN's initial program, Kronos's
! --binary directly. Interrupts are masked, the cache purged and
! turned on - a program Kronos loads with --binary cannot count on the
! boot ROM's, and without it every instruction is fetched from RAM -
! the stack set,
! .bss cleared, then satStart() runs the static constructors and
! satMain(), which never returns.

	.section .text.start, "ax"
	.global	start
start:
	mov.l	sr_masked, r0
	ldc	r0, sr			! interrupt mask 15: nothing is set up
	mov.l	ccr, r1
	mov	#0x10, r0		! CP: purge every line
	mov.b	r0, @r1
	mov	#0x01, r0		! CE: cache on, four ways
	mov.b	r0, @r1
	mov.l	stack_top, r15
	mov.l	bss_start, r0
	mov.l	bss_end, r1
	mov	#0, r2
1:	cmp/hs	r1, r0			! r0 >= r1: done
	bt	2f
	mov.l	r2, @r0
	bra	1b
	add	#4, r0			! delay slot
2:	mov.l	main, r0
	jsr	@r0
	nop
3:	bra	3b
	nop

	.align	2
sr_masked:	.long	0x000000F0
ccr:		.long	0xFFFFFE92	! SH7604 cache control register
stack_top:	.long	__stack_top
bss_start:	.long	__bss_start
bss_end:	.long	__bss_end
main:		.long	_satStart	! sat_start.cpp: constructors, then satMain()
