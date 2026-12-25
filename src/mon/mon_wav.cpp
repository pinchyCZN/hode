/*
 * hode_mon --wav=DIR: every sample of a level's SSS file as a WAV, as
 * the PC data holds it and as the Saturn plays it.
 *
 * For choosing each sample's Saturn rate by ear (docs/samples.txt).
 * Run with --level; on the first frame each loaded sample is written
 * three times, all 16-bit PCM at 22050 Hz, mono or interleaved stereo:
 *
 *   DIR/<level>/<name>      the SSS data decoded, as upstream played it
 *   DIR/<level>/sat/<name>  the converted sample, read back as the
 *                           mixer reads it (pcm8Sample()): 8-bit, at its
 *                           kept rate, its level restored
 *   DIR/<level>/q/<name>    the same at 5512 Hz, whatever the kept rate:
 *                           for choosing the samples that bear it
 *
 * <name> is <level>_<num>_<seconds>s[_st].wav, num being the sample's
 * index in the SSS PCM table (the num of the PCM and PEAKSET report
 * lines). DIR/<level>/index.csv has one row per sample; its loss_db is
 * how much quieter the converted sample is, in dB - what an 11 kHz rate
 * dropped above 5.5 kHz - so the samples it hurts most sort first;
 * q_loss_db is the same for the 5512 Hz copy against the kept one.
 */

#include <direct.h>
#include <math.h>
#include "mon.h"
#include "game.h"
#include "pcm8.h"
#include "resource.h"

static const int kRate = 22050;

static void put16(FILE *fp, uint16_t v) {
	const uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
	fwrite(b, 1, 2, fp);
}

static void put32(FILE *fp, uint32_t v) {
	const uint8_t b[4] = {
		(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)
	};
	fwrite(b, 1, 4, fp);
}

static bool writeWav(const char *path, const int16_t *pcm, uint32_t bytes, int channels) {
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		return false;
	}
	fwrite("RIFF", 1, 4, fp);
	put32(fp, 36 + bytes);
	fwrite("WAVEfmt ", 1, 8, fp);
	put32(fp, 16);
	put16(fp, 1);	/* PCM */
	put16(fp, (uint16_t)channels);
	put32(fp, kRate);
	put32(fp, kRate * channels * 2);
	put16(fp, (uint16_t)(channels * 2));
	put16(fp, 16);
	fwrite("data", 1, 4, fp);
	put32(fp, bytes);
	/* the host is little-endian, as WAV is */
	fwrite(pcm, 1, bytes, fp);
	fclose(fp);
	return true;
}

int mon_wavDump(Game *g, const char *dir, const char *levelName) {
	Resource *res = g->_res;
	char path[512];
	_mkdir(dir);
	snprintf(path, sizeof(path), "%s/%s", dir, levelName);
	_mkdir(path);
	snprintf(path, sizeof(path), "%s/%s/sat", dir, levelName);
	_mkdir(path);
	snprintf(path, sizeof(path), "%s/%s/q", dir, levelName);
	_mkdir(path);
	snprintf(path, sizeof(path), "%s/%s/index.csv", dir, levelName);
	FILE *index = fopen(path, "w");
	if (!index) {
		return -1;
	}
	fprintf(index, "num,file,channels,seconds,pcm16_bytes,sat_bytes,sat_rate,crc,loss_db,sss_bytes,q_bytes,q_loss_db\n");
	int written = 0;
	for (uint32_t i = 0; i < res->_sssPcmTable.count; ++i) {
		const SssPcm *pcm = &res->_sssPcmTable[i];
		if (!pcm->ptr || pcm->pcmSize == 0) {
			continue;
		}
		const int channels = (pcm->flags & 1) ? 2 : 1;
		const uint32_t frames22 = pcm->pcmSize / 2 / channels;
		const double seconds = (double)frames22 / kRate;
		uint8_t *sss = (uint8_t *)malloc(pcm->totalSize);
		int16_t *pcm16 = (int16_t *)malloc(pcm->pcmSize);
		int16_t *q16 = (int16_t *)malloc(pcm->pcmSize);
		const uint32_t qFrames = pcm8Frames(frames22, 2);
		int8_t *q = (int8_t *)malloc(qFrames * channels);
		if (!sss || !pcm16 || !q16 || !q || !res->readSssPcmData(pcm, sss)) {
			free(sss);
			free(pcm16);
			free(q16);
			free(q);
			fclose(index);
			return -1;
		}
		int16_t *p = pcm16;
		for (int s = 0; s < pcm->strideCount; ++s) {
			p += res->decodeSssStride(pcm, sss + s * pcm->strideSize, p) * channels;
		}
		assert((uint32_t)(p - pcm16) * 2 == pcm->pcmSize);
		char name[96];
		snprintf(name, sizeof(name), "%s_%03u_%.2fs%s.wav", levelName, i, seconds, channels == 2 ? "_st" : "");
		snprintf(path, sizeof(path), "%s/%s/%s", dir, levelName, name);
		bool ok = writeWav(path, pcm16, pcm->pcmSize, channels);
		/* the 5512 Hz copy, converted as Resource::loadSssPcm() would */
		int qPeak = 0;
		for (int pass = 0; pass < 2; ++pass) {
			Pcm8Converter conv;
			conv.begin(channels, 2, frames22, pass ? q : 0, qPeak);
			conv.push(pcm16, (int)frames22);
			conv.end();
			qPeak = conv._peak;
		}
		const int qGain = pcm8Gain(qPeak);
		const uint32_t frames = pcm->dataSize / channels;
		double energy16 = 0, energySat = 0, energyQ = 0;
		for (uint32_t f = 0; f < frames22; ++f) {
			for (int ch = 0; ch < channels; ++ch) {
				const int v = pcm8Sample(pcm->ptr, frames, channels, pcm->rateShift, pcm->gain, f, ch);
				const int w = pcm8Sample(q, qFrames, channels, 2, qGain, f, ch);
				const int o = pcm16[f * channels + ch];
				energy16 += (double)o * o;
				energySat += (double)v * v;
				energyQ += (double)w * w;
				pcm16[f * channels + ch] = (int16_t)CLIP(v, -32768, 32767);
				q16[f * channels + ch] = (int16_t)CLIP(w, -32768, 32767);
			}
		}
		const double lossDb = (energy16 > 0 && energySat > 0) ? 10 * log10(energy16 / energySat) : 0;
		const double qLossDb = (energySat > 0 && energyQ > 0) ? 10 * log10(energySat / energyQ) : 0;
		snprintf(path, sizeof(path), "%s/%s/sat/%s", dir, levelName, name);
		ok = ok && writeWav(path, pcm16, pcm->pcmSize, channels);
		snprintf(path, sizeof(path), "%s/%s/q/%s", dir, levelName, name);
		ok = ok && writeWav(path, q16, pcm->pcmSize, channels);
		free(sss);
		free(pcm16);
		free(q16);
		free(q);
		if (!ok) {
			fclose(index);
			return -1;
		}
		fprintf(index, "%u,%s,%d,%.3f,%u,%u,%d,%08x,%.1f,%u,%u,%.1f\n", i, name, channels, seconds,
		        pcm->pcmSize, pcm->dataSize, kRate >> pcm->rateShift, pcm->crc, lossDb, pcm->totalSize,
		        qFrames * channels, qLossDb);
		++written;
	}
	fclose(index);
	return written;
}
