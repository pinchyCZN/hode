/*
 * The memory box's pools on Windows (src/arena.h): each at a fixed
 * address, so the engine's heap is at the same addresses every run, as
 * a Saturn's is. The addresses keep the Saturn's own low bits - high
 * work RAM 0x06000000, low 0x00200000, the cartridge 0x22400000 - moved
 * clear of the program. baseShift moves all three, so a run can be
 * tried at other addresses (hode_mon --arena-shift).
 */

#include <windows.h>
#include <stdio.h>
#include <stdint.h>

void *arena_platformReserve(int num, uint32_t size, uint32_t baseShift);

static const uintptr_t kPoolBase[] = { 0x26000000, 0x20200000, 0x42400000 };

void *arena_platformReserve(int num, uint32_t size, uint32_t baseShift) {
	const uintptr_t want = kPoolBase[num] + baseShift;
	const DWORD kind = MEM_RESERVE | MEM_COMMIT;
	void *p = VirtualAlloc((void *)want, size, kind, PAGE_READWRITE);
	if (!p) {
		// taken: anywhere will do, but the addresses then vary by run
		fprintf(stderr, "WARNING: arena pool %d not at 0x%08x\n", num,
		        (unsigned)want);
		p = VirtualAlloc(0, size, kind, PAGE_READWRITE);
	}
	return p;
}
