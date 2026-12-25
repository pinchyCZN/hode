/*
 * The Saturn's internal backup RAM (sat_bup.h, docs/saturn_engine.txt 4).
 *
 * 32 KB of battery-backed SRAM on the odd bytes of 00180000H-0018FFFFH:
 * byte n of it is the bus byte at 00180001H + 2n. The boot ROM's format,
 * as Kronos's model of the BIOS's backup library writes and reads it
 * (bios.c, memory.c):
 *
 *   0-63     "BackUpRam Format" four times; blocks 0 and 1 reserved
 *   then 64-byte blocks. A save's first block:
 *     0        80H: a save starts here (0 when deleted)
 *     4-14     its name, 11 characters, NUL padded
 *     15       language
 *     16-25    comment, 10 characters
 *     26-29    date, minutes since 1980-01-01, big-endian
 *     30-33    the data's size in bytes, big-endian
 *     34-      the save's other blocks, 2 bytes each, big-endian, then
 *              2 bytes of 0, then the data
 *   Its other blocks give their first 4 bytes up; the list and the data
 *   run on through them in the list's order.
 *
 * A save is written into free blocks before the old one of its name is
 * deleted, and marked as started last: a write cut short leaves the old
 * one, or none.
 */

#include <string.h>
#include "sat_bup.h"
#include "sat_log.h"
#include "sat_regs.h"

enum {
	kSize = 0x8000,
	kBlock = 64,
	kBlocks = kSize / kBlock,	/* 512, 0 and 1 the header's */
	kFirst = 2
};

/* byte n of the RAM, through the cache's cache-through mirror */
#define BUP(n)	(*(volatile uint8_t *)(0x20180001u + 2 * (uint32_t)(n)))

static const char kHeader[16] = {
	'B', 'a', 'c', 'k', 'U', 'p', 'R', 'a', 'm', ' ',
	'F', 'o', 'r', 'm', 'a', 't'
};

static bool formatted() {
	for (int i = 0; i < 16; ++i) {
		if (BUP(i) != (uint8_t)kHeader[i]) {
			return false;
		}
	}
	return true;
}

static void format() {
	for (int i = 0; i < 64; ++i) {
		BUP(i) = (uint8_t)kHeader[i & 15];
	}
	for (int i = 64; i < kSize; ++i) {
		BUP(i) = 0;
	}
	satLogf("bup: formatted\n");
}

/* A walk through a save's bytes from its block list on: pos is the RAM
   byte; at a block's end it goes on in the next listed block */
struct Cursor {
	uint32_t pos;
	uint16_t list[kBlocks];
	int count;	/* blocks listed */
	int next;	/* the list's next to go on in */
	bool broken;
};

static void advance(Cursor &c) {
	++c.pos;
	if ((c.pos % kBlock) == 0) {
		if (c.next < c.count) {
			c.pos = c.list[c.next++] * kBlock + 4;
		} else {
			c.broken = true;
		}
	}
}

static uint8_t readByte(Cursor &c) {
	const uint8_t b = BUP(c.pos);
	advance(c);
	return b;
}

/* The save starting at block first: its list read, the cursor on its
   data; false if the list is broken */
static bool openSave(int first, Cursor &c) {
	c.pos = first * kBlock + 34;
	c.count = 0;
	c.next = 0;
	c.broken = false;
	for (;;) {
		const uint16_t b = (uint16_t)(readByte(c) << 8);
		const uint16_t block = b | readByte(c);
		if (c.broken) {
			return false;
		}
		if (block == 0) {
			return true;
		}
		if (block < kFirst || block >= kBlocks || c.count >= kBlocks) {
			return false;
		}
		c.list[c.count++] = block;
	}
}

static uint32_t read32(uint32_t pos) {
	return ((uint32_t)BUP(pos) << 24) | ((uint32_t)BUP(pos + 1) << 16) |
	       ((uint32_t)BUP(pos + 2) << 8) | BUP(pos + 3);
}

static bool nameMatches(int block, const char *name) {
	for (int i = 0; i < 11; ++i) {
		const uint8_t want = (uint8_t)name[i];
		if (BUP(block * kBlock + 4 + i) != want) {
			return false;
		}
		if (want == 0) {
			return true;
		}
	}
	return true;
}

static int findSave(const char *name) {
	for (int b = kFirst; b < kBlocks; ++b) {
		if ((BUP(b * kBlock) & 0x80) && nameMatches(b, name)) {
			return b;
		}
	}
	return -1;
}

/* Every block a save uses, marked */
static void markUsed(bool *used, Cursor &c) {
	memset(used, 0, kBlocks);
	used[0] = used[1] = true;
	for (int b = kFirst; b < kBlocks; ++b) {
		if (BUP(b * kBlock) & 0x80) {
			used[b] = true;
			if (openSave(b, c)) {
				for (int i = 0; i < c.count; ++i) {
					used[c.list[i]] = true;
				}
			}
		}
	}
}

/* The tables below are on the stack, which has room, not statics: high
   work RAM has none to spare (docs/saturn_engine.txt 2) */
int satBupFreeBlocks() {
	if (!formatted()) {
		return kBlocks - kFirst;
	}
	Cursor c;
	bool used[kBlocks];
	markUsed(used, c);
	int n = 0;
	for (int b = 0; b < kBlocks; ++b) {
		n += used[b] ? 0 : 1;
	}
	return n;
}

int satBupRead(const char *name, uint8_t *buf, uint32_t size) {
	if (!formatted()) {
		return -1;
	}
	const int first = findSave(name);
	Cursor c;
	if (first < 0 || !openSave(first, c)) {
		return -1;
	}
	const uint32_t dataSize = read32(first * kBlock + 30);
	uint32_t n = 0;
	for (; n < dataSize && n < size && !c.broken; ++n) {
		buf[n] = readByte(c);
	}
	if (c.broken && n < dataSize && n < size) {
		satLogf("bup: %s broken\n", name);
		return -1;
	}
	return (int)n;
}

/* The date as the boot ROM keeps it: minutes since 1980-01-01, from the
   SMPC's clock (INTBACK status, ST-169); 0 if it does not answer */
static uint32_t bupDate() {
	int guard = 100000;
	while ((SMPC_SF & 1) && --guard) {
	}
	SMPC_SF = 1;
	SMPC_IREG(0) = 0x01;	/* the status, with the clock */
	SMPC_IREG(1) = 0x00;	/* no pads */
	SMPC_IREG(2) = 0xF0;
	SMPC_COMREG = SMPC_INTBACK;
	guard = 100000;
	while ((SMPC_SF & 1) && --guard) {
	}
	if (!guard) {
		return 0;
	}
	const int bcd[7] = {
		SMPC_OREG(1), SMPC_OREG(2), SMPC_OREG(3), SMPC_OREG(4),
		SMPC_OREG(5), SMPC_OREG(6), SMPC_OREG(7)
	};
	const int year = ((bcd[0] >> 4) * 10 + (bcd[0] & 15)) * 100 +
	                 (bcd[1] >> 4) * 10 + (bcd[1] & 15);
	const int month = bcd[2] & 15;			/* 1-12 */
	const int day = (bcd[3] >> 4) * 10 + (bcd[3] & 15);
	const int hour = (bcd[4] >> 4) * 10 + (bcd[4] & 15);
	const int minute = (bcd[5] >> 4) * 10 + (bcd[5] & 15);
	if (year < 1980 || month < 1 || month > 12 || day < 1 || day > 31) {
		return 0;
	}
	static const int kDays[12] = {
		0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
	};
	uint32_t days = 0;
	for (int y = 1980; y < year; ++y) {
		days += ((y & 3) == 0) ? 366 : 365;
	}
	days += kDays[month - 1] + (uint32_t)(day - 1);
	if (month > 2 && (year & 3) == 0) {
		++days;
	}
	return (days * 24 + (uint32_t)hour) * 60 + (uint32_t)minute;
}

static void write32(uint32_t pos, uint32_t v) {
	BUP(pos) = (uint8_t)(v >> 24);
	BUP(pos + 1) = (uint8_t)(v >> 16);
	BUP(pos + 2) = (uint8_t)(v >> 8);
	BUP(pos + 3) = (uint8_t)v;
}

static void writeByte(Cursor &c, uint8_t b) {
	BUP(c.pos) = b;
	advance(c);
}

int satBupWrite(const char *name, const char *comment, const uint8_t *data,
                uint32_t size) {
	if (!formatted()) {
		format();
	}
	/* each block holds 58 of the list's and the data's bytes; the first
	   gives 30 more to the name, comment and sizes */
	const int need = 1 + (int)((size + 0x1D) / (kBlock - 6));
	const int old = findSave(name);
	Cursor c;
	bool used[kBlocks];
	markUsed(used, c);
	int freeBlocks[kBlocks];
	int n = 0;
	for (int b = kFirst; b < kBlocks && n < need; ++b) {
		if (!used[b]) {
			freeBlocks[n++] = b;
		}
	}
	if (n < need && old >= 0) {
		/* no room beside the old save: it goes first, then its blocks
		   are free too */
		BUP(old * kBlock) = 0;
		markUsed(used, c);
		n = 0;
		for (int b = kFirst; b < kBlocks && n < need; ++b) {
			if (!used[b]) {
				freeBlocks[n++] = b;
			}
		}
	}
	if (n < need) {
		satLogf("bup: no room for %s, %d blocks of %d\n", name, n, need);
		return -1;
	}
	const uint32_t first = (uint32_t)freeBlocks[0] * kBlock;
	BUP(first) = 0;			/* not a save until it is whole */
	for (int i = 1; i < 4; ++i) {
		BUP(first + i) = 0;
	}
	for (int i = 0; i < 11; ++i) {
		BUP(first + 4 + i) = (uint8_t)((size_t)i < strlen(name) ? name[i] : 0);
	}
	BUP(first + 15) = 1;		/* language: English */
	for (int i = 0; i < 10; ++i) {
		const bool in = (size_t)i < strlen(comment);
		BUP(first + 16 + i) = (uint8_t)(in ? comment[i] : 0);
	}
	write32(first + 26, bupDate());
	write32(first + 30, size);
	for (int i = 1; i < need; ++i) {
		const uint32_t b = (uint32_t)freeBlocks[i] * kBlock;
		for (int k = 0; k < 4; ++k) {
			BUP(b + k) = 0;
		}
	}
	c.pos = first + 34;
	c.count = 0;
	for (int i = 1; i < need; ++i) {
		c.list[c.count++] = (uint16_t)freeBlocks[i];
	}
	c.next = 0;
	c.broken = false;
	for (int i = 1; i < need; ++i) {
		writeByte(c, (uint8_t)(freeBlocks[i] >> 8));
		writeByte(c, (uint8_t)freeBlocks[i]);
	}
	writeByte(c, 0);
	writeByte(c, 0);
	for (uint32_t i = 0; i < size; ++i) {
		writeByte(c, data[i]);
	}
	/* the old save gone, the new one marked started: no moment with
	   two of the name */
	if (old >= 0 && (BUP(old * kBlock) & 0x80)) {
		BUP(old * kBlock) = 0;
	}
	BUP(first) = 0x80;
	return 0;
}
