/*
 * The Saturn's internal backup RAM: saves in the boot ROM's format, so
 * its memory manager lists them and other games' saves stay as they
 * are (sat_bup.cpp, docs/saturn_engine.txt 4).
 */

#ifndef SAT_BUP_H__
#define SAT_BUP_H__

#include <stdint.h>

/* The save name (11 characters at most), read into buf, up to size
   bytes; its size, or -1 if there is none */
int satBupRead(const char *name, uint8_t *buf, uint32_t size);
/* Writes the save, replacing one of the same name; comment is 10
   characters at most. 0, or -1 when the backup RAM has no room for it,
   the old save then kept. Formats the RAM only if it is not formatted. */
int satBupWrite(const char *name, const char *comment, const uint8_t *data,
                uint32_t size);
/* The 64-byte blocks free, of the 510 for saves */
int satBupFreeBlocks();

#endif /* SAT_BUP_H__ */
