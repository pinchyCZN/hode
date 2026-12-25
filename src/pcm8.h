/*
 * Samples in the Saturn's form (docs/samples.txt): 8-bit signed PCM,
 * at the data's 22050 Hz or halved to 11025 Hz or 5512 Hz, each scaled
 * to full range with the gain that restores its level kept beside it.
 *
 * The engine still counts a sound's place in the 16-bit 22 kHz words
 * the PC data decodes to - its scripts seek in those units - and reads
 * the converted data through pcm8Sample().
 */

#ifndef PCM8_H__
#define PCM8_H__

#include "intern.h"

enum {
	kPcm8MaxChannels = 2,
	kPcm8MaxShift    = 2,	/* 22050 Hz >> 2: 5512 Hz */
	kPcm8Ring        = 32	/* input frames the filter looks at, a power of 2 */
};

/* An .S8 file: a sound set's samples converted on the PC (Resource::
   openPcm8(), hode_mon --pcm8) */
enum {
	kPcm8FileMagic = 0x384D4350,	/* "PCM8", read little-endian */
	kPcm8FileVersion = 1
};

/* The rate a sample is kept at, 22050 Hz >> the shift: 0 is 22050 Hz,
   1 is 11025 Hz, 2 is 5512 Hz. */
int pcm8RateShift(uint32_t crc);

/* CRC-32 of a sample's bytes as stored in the SSS file. */
uint32_t pcm8Crc(const uint8_t *data, uint32_t size);

/* Frames kept for frames22 frames of the data at 22050 Hz. */
static inline uint32_t pcm8Frames(uint32_t frames22, int rateShift) {
	return (frames22 + (1u << rateShift) - 1) >> rateShift;
}

/* The gain that maps a sample scaled to +-127 back to its peak. */
static inline int pcm8Gain(int peak) {
	return (peak * 256 + 63) / 127;
}

/*
 * Converts one sample, fed as 16-bit frames in order. Run it twice over
 * the same frames: first with dst 0, to find the peak, then with dst
 * and that peak, to write. Each halving of the rate is a stage that
 * low-passes first, with a 27-tap half-band filter, so what is above
 * half the new rate is dropped rather than folded back; 5512 Hz is two
 * stages, one after the other.
 */
struct Pcm8Converter {
	int _channels;
	int _rateShift;
	int8_t *_dst;
	int _peak;
	uint32_t _outFrames;	/* written */
	uint32_t _totalOut;
	struct Stage {
		uint32_t inFrames, outFrames, totalOut;
		int32_t ring[kPcm8MaxChannels][kPcm8Ring];
	} _stage[kPcm8MaxShift];

	void begin(int channels, int rateShift, uint32_t frames22, int8_t *dst, int peak);
	void push(const int16_t *frames, int count);
	void end();

	void emit(int ch, int value);
	void feed(int s, const int32_t *frame);
};

/*
 * The 16-bit value of channel ch at frame frame22 (22050 Hz), as the
 * mixer plays a converted sample: a sample at a lower rate is
 * interpolated linearly between its frames. frames is the count kept,
 * after pcm8Frames().
 */
static inline int pcm8Sample(const int8_t *data, uint32_t frames, int channels, int rateShift, int gain, uint32_t frame22, int ch) {
	if (!rateShift) {
		return (data[frame22 * channels + ch] * gain) >> 8;
	}
	const uint32_t i = frame22 >> rateShift;
	const int a = data[i * channels + ch];
	const int frac = frame22 & ((1 << rateShift) - 1);
	if (frac == 0) {
		return (a * gain) >> 8;
	}
	const int b = (i + 1 < frames) ? data[(i + 1) * channels + ch] : a;
	return ((a * ((1 << rateShift) - frac) + b * frac) * gain) >> (8 + rateShift);
}

#endif /* PCM8_H__ */
