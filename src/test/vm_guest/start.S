/*
 * \brief  Start-up of the bare-metal test guests of the VMM
 * \author Ivan Loskutov
 * \date   2026-11-18
 *
 * An arm64 Linux image header, so that Genode's VMM and Qemu's '-kernel'
 * load the same file at RAM + 0x80000 and enter it with x0 = DTB.
 *
 * The MMU is switched on with an identity map of 1-GiB blocks: below 1 GiB
 * device memory (PL011, virtio-mmio), from 1 GiB (RAM) normal write-back
 * memory. So the guest's view of RAM is cached as the VMM's is, which keeps
 * the virtqueues coherent on KVM and on base-hw, and unaligned accesses are
 * allowed.
 */

/*
 * SPDX-License-Identifier: MIT
 */

.section .text.head
.global _start
_start:
	b      entry                 /* code0 */
	.long  0                     /* code1 */
	.quad  0x80000               /* text_offset */
	.quad  _image_end - _start   /* image_size */
	.quad  0xa                   /* flags: LE, 4K pages, anywhere */
	.quad  0, 0, 0               /* res2..res4 */
	.ascii "ARM\x64"             /* magic */
	.long  0                     /* res5 */

entry:
	mov    x19, x0               /* DTB */

	ldr    x1, =_stack_top
	mov    sp, x1

	ldr    x1, =vectors
	msr    vbar_el1, x1

	/* clear bss */
	ldr    x1, =_bss_start
	ldr    x2, =_bss_end
1:	cmp    x1, x2
	b.hs   2f
	str    xzr, [x1], #8
	b      1b
2:
	/* translation table: 4 entries of 1 GiB at level 1 (T0SZ = 32) */
	ldr    x1, =ttbr0_table
	mov    x2, #0x401            /* block, AF, AttrIndx 0: device */
	str    x2, [x1]
	ldr    x3, =0x40000705       /* block, AF, inner shareable, AttrIndx 1 */
	str    x3, [x1, #8]
	mov    x4, #0x40000000
	add    x3, x3, x4
	str    x3, [x1, #16]
	add    x3, x3, x4
	str    x3, [x1, #24]
	dsb    sy

	ldr    x2, =0xff00           /* attr0 device-nGnRnE, attr1 normal WB */
	msr    mair_el1, x2
	/* T0SZ 32, IRGN0/ORGN0 WB, SH0 inner, TG0 4K, EPD1, IPS 32 bit */
	ldr    x2, =((32) | (1 << 8) | (1 << 10) | (3 << 12) | (1 << 23))
	msr    tcr_el1, x2
	msr    ttbr0_el1, x1
	isb
	tlbi   vmalle1
	dsb    sy
	isb
	mrs    x2, sctlr_el1
	orr    x2, x2, #(1 << 0)     /* M */
	orr    x2, x2, #(1 << 2)     /* C */
	orr    x2, x2, #(1 << 12)    /* I */
	bic    x2, x2, #(1 << 1)     /* A: no alignment check */
	msr    sctlr_el1, x2
	isb

	/* FP/SIMD at EL1, the compiler may use it */
	mov    x2, #(3 << 20)
	msr    cpacr_el1, x2
	isb

	mov    x0, x19
	bl     guest_main
	bl     psci_system_off
3:	wfi
	b      3b


/* every exception: report and stop */
.macro vector
	.align 7
	mrs    x0, esr_el1
	mrs    x1, elr_el1
	mrs    x2, far_el1
	b      guest_exception
.endm

.align 11
vectors:
	.rept 16
	vector
	.endr

.ltorg

.section .bss
.align 12
ttbr0_table:
	.space 4096
