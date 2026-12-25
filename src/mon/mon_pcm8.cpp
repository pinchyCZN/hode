/*
 * hode_mon --pcm8=DIR: a sound set's samples, converted, as an .S8 file
 * for the Saturn's disc (docs/samples.txt 2).
 *
 * The samples in the SSS PCM table are the ones Resource::loadSssPcm()
 * converted as the sound set loaded, by the same code the Saturn would
 * run: they are written as they are, so the Saturn reads the bytes it
 * would have made. The format is Resource::openPcm8()'s.
 */

#include <direct.h>
#include "mon.h"
#include "game.h"
#include "pcm8.h"
#include "resource.h"

static void put32(FILE *fp, uint32_t v) {
	const uint8_t b[4] = {
		(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)
	};
	fwrite(b, 1, 4, fp);
}

/* Returns the samples written, or -1 */
int mon_pcm8Export(Game *g, const char *dir, const char *name) {
	Resource *res = g->_res;
	char path[512];
	_mkdir(dir);
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		return -1;
	}
	const uint32_t count = res->_sssPcmTable.count;
	put32(fp, kPcm8FileMagic);
	put32(fp, kPcm8FileVersion);
	put32(fp, count);
	uint32_t offset = 12 + count * 7 * 4;
	int written = 0;
	for (uint32_t i = 0; i < count; ++i) {
		const SssPcm *pcm = &res->_sssPcmTable[i];
		const uint32_t size = pcm->ptr ? pcm->dataSize : 0;
		/* a sample not loaded is all zeros: what its other fields hold
		   then is not the sample's, and the file is the same each time */
		put32(fp, size ? offset : 0);
		put32(fp, size);
		put32(fp, size ? pcm->totalSize : 0);
		put32(fp, size ? pcm->pcmSize : 0);
		put32(fp, size ? pcm->crc : 0);
		put32(fp, size ? (uint32_t)pcm->gain : 0);
		put32(fp, size ? pcm->rateShift : 0);
		offset += size;
	}
	for (uint32_t i = 0; i < count; ++i) {
		const SssPcm *pcm = &res->_sssPcmTable[i];
		if (pcm->ptr && pcm->dataSize) {
			fwrite(pcm->ptr, 1, pcm->dataSize, fp);
			++written;
		}
	}
	const bool ok = ferror(fp) == 0;
	fclose(fp);
	return ok ? written : -1;
}
