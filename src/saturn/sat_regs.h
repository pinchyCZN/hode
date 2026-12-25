/*
 * Saturn hardware registers the port uses (docs/saturn_boot.txt).
 *
 * Addresses are the cache-through mirrors (0x2xxxxxxx), so a write
 * reaches the chip at once. Offsets are from Sega's manuals - VDP2
 * (ST-058), SMPC (ST-169-R1), the SH7604 hardware manual - checked
 * against Kronos's register decoding.
 */

#ifndef SAT_REGS_H__
#define SAT_REGS_H__

#include <stdint.h>

#define SAT_REG16(a)	(*(volatile uint16_t *)(a))
#define SAT_REG8(a)	(*(volatile uint8_t *)(a))

/* VDP2: video RAM, color RAM, registers */
#define VDP2_VRAM	0x25E00000u
#define VDP2_CRAM	0x25F00000u
#define VDP2_REG(o)	SAT_REG16(0x25F80000u + (o))
#define VDP2_TVMD	VDP2_REG(0x000)	/* display on, resolution */
#define VDP2_EXTEN	VDP2_REG(0x002)
#define VDP2_TVSTAT	VDP2_REG(0x004)	/* bit 3 VBLANK, bit 2 HBLANK */
#define VDP2_RAMCTL	VDP2_REG(0x00E)	/* color RAM mode, VRAM banks */
#define VDP2_CYCA0L	VDP2_REG(0x010)	/* VRAM access cycles, bank A0 */
#define VDP2_CYCA0U	VDP2_REG(0x012)
#define VDP2_CYCA1L	VDP2_REG(0x014)
#define VDP2_CYCA1U	VDP2_REG(0x016)
#define VDP2_CYCB0L	VDP2_REG(0x018)
#define VDP2_CYCB0U	VDP2_REG(0x01A)
#define VDP2_CYCB1L	VDP2_REG(0x01C)
#define VDP2_CYCB1U	VDP2_REG(0x01E)
#define VDP2_BGON	VDP2_REG(0x020)	/* screens on, transparency off */
#define VDP2_CHCTLA	VDP2_REG(0x028)	/* NBG0/1 colors, bitmap */
#define VDP2_BMPNA	VDP2_REG(0x02C)	/* NBG0/1 bitmap palette number */
#define VDP2_MPOFN	VDP2_REG(0x03C)	/* NBG bitmap / map offsets */
#define VDP2_SCXIN0	VDP2_REG(0x070)	/* NBG0 scroll */
#define VDP2_SCXDN0	VDP2_REG(0x072)
#define VDP2_SCYIN0	VDP2_REG(0x074)
#define VDP2_SCYDN0	VDP2_REG(0x076)
#define VDP2_ZMXIN0	VDP2_REG(0x078)	/* NBG0 coordinate increment */
#define VDP2_ZMXDN0	VDP2_REG(0x07A)
#define VDP2_ZMYIN0	VDP2_REG(0x07C)
#define VDP2_ZMYDN0	VDP2_REG(0x07E)
#define VDP2_BKTAU	VDP2_REG(0x0AC)	/* back screen color table */
#define VDP2_BKTAL	VDP2_REG(0x0AE)
#define VDP2_PRISA	VDP2_REG(0x0F0)	/* sprite priorities, 4 words */
#define VDP2_PRISB	VDP2_REG(0x0F2)
#define VDP2_PRISC	VDP2_REG(0x0F4)
#define VDP2_PRISD	VDP2_REG(0x0F6)
#define VDP2_PRINA	VDP2_REG(0x0F8)	/* NBG0/1 priorities */

/* VDP1: its command table starts the video RAM */
#define VDP1_VRAM	0x25C00000u
#define VDP1_REG(o)	SAT_REG16(0x25D00000u + (o))
#define VDP1_TVMR	VDP1_REG(0x000)
#define VDP1_FBCR	VDP1_REG(0x002)
#define VDP1_PTMR	VDP1_REG(0x004)	/* plot trigger: 0 idle */

/* SMPC: the registers are the odd bytes */
#define SMPC_REG(o)	SAT_REG8(0x20100000u + (o))
#define SMPC_IREG(n)	SMPC_REG(0x01 + 2 * (n))
#define SMPC_COMREG	SMPC_REG(0x1F)
#define SMPC_OREG(n)	SMPC_REG(0x21 + 2 * (n))
#define SMPC_SR		SMPC_REG(0x61)
#define SMPC_SF		SMPC_REG(0x63)
#define SMPC_INTBACK	0x10

/* SH7604 free-running timer: read FRCH first, it latches FRCL */
#define FRT_TIER	SAT_REG8(0xFFFFFE10u)
#define FRT_FTCSR	SAT_REG8(0xFFFFFE11u)
#define FRT_FRCH	SAT_REG8(0xFFFFFE12u)
#define FRT_FRCL	SAT_REG8(0xFFFFFE13u)
#define FRT_TCR		SAT_REG8(0xFFFFFE16u)	/* bits 1-0: clock / 8, 32, 128 */

#endif /* SAT_REGS_H__ */
