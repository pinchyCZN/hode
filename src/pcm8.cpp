/*
 * Samples in the Saturn's form (docs/samples.txt).
 */

#include "pcm8.h"

/*
 * Samples kept at another rate than 11025 Hz: rateShift 0 for 22050
 * Hz, 2 for 5512 Hz; every other sample is halved to 11025 Hz.
 * Keyed by the CRC-32 of the sample's SSS bytes, which is the same in
 * every level that carries it: the crc column of build/wav/distinct.csv
 * (tools/wav_dump.py), where the name to listen to is beside it.
 */
static const struct {
	uint32_t crc;
	uint8_t rateShift;
} kRateOverrides[] = {
	/* 5512 Hz: pwr1's 30 largest samples, ranked by the bytes the rate
	   saves (build/wav/pwr1_rates/rates.csv, docs/samples.txt 3), so
	   pwr1 fits the memory box with room to spare. Chosen by size, not
	   by ear; one that sounds too rough can go back to 11025 Hz, and a
	   smaller one take its place. */
	{ 0xba49a49e, 2 },	/* pwr1_rates #01, pwr1_290_4.08s, also isld lar1 lava pwr2 */
	{ 0xd115561b, 2 },	/* pwr1_rates #02, pwr1_001_3.52s, also lar1 lar2 lava pwr2 rock */
	{ 0xff08481f, 2 },	/* pwr1_rates #03, pwr1_026_3.20s */
	{ 0x3a7df3b3, 2 },	/* pwr1_rates #04, pwr1_022_3.12s, also lar1 */
	{ 0xb99855fd, 2 },	/* pwr1_rates #05, pwr1_035_3.12s */
	{ 0x8f1c44a5, 2 },	/* pwr1_rates #06, pwr1_012_3.04s, also pwr2 */
	{ 0x17ef876b, 2 },	/* pwr1_rates #07, pwr1_002_2.96s, also lar1 lar2 lava pwr2 rock */
	{ 0x4647e9c3, 2 },	/* pwr1_rates #08, pwr1_027_2.96s */
	{ 0x278b8551, 2 },	/* pwr1_rates #09, pwr1_015_2.64s, also pwr2 */
	{ 0xf287466e, 2 },	/* pwr1_rates #10, pwr1_152_2.64s */
	{ 0xe22dc1b2, 2 },	/* pwr1_rates #11, pwr1_004_2.56s, also pwr2 */
	{ 0x5fa89b0e, 2 },	/* pwr1_rates #12, pwr1_024_2.40s */
	{ 0x061c52c1, 2 },	/* pwr1_rates #13, pwr1_129_2.32s, also dark isld lar1 lar2 lava pwr2 rock */
	{ 0xa786678f, 2 },	/* pwr1_rates #14, pwr1_014_2.16s, also pwr2 */
	{ 0xf4bcb9d3, 2 },	/* pwr1_rates #15, pwr1_003_2.08s, also lar1 lava pwr2 */
	{ 0x60cde03c, 2 },	/* pwr1_rates #16, pwr1_005_2.00s, also pwr2 */
	{ 0x13618d75, 2 },	/* pwr1_rates #17, pwr1_016_2.00s, also pwr2 */
	{ 0xbc9c73f7, 2 },	/* pwr1_rates #18, pwr1_280_2.00s, also isld lar1 lava */
	{ 0xaace70ff, 2 },	/* pwr1_rates #19, pwr1_301_2.00s */
	{ 0x6d813dbb, 2 },	/* pwr1_rates #20, pwr1_302_2.00s, also fort */
	{ 0xd65fa788, 2 },	/* pwr1_rates #21, pwr1_007_1.84s, also lar1 lar2 pwr2 */
	{ 0x31085531, 2 },	/* pwr1_rates #22, pwr1_017_1.84s, also pwr2 */
	{ 0x39cfcb20, 2 },	/* pwr1_rates #23, pwr1_272_1.84s, also isld lar1 lava */
	{ 0xd05a6b15, 2 },	/* pwr1_rates #24, pwr1_006_1.76s, also lar1 lar2 pwr2 */
	{ 0x8f819d82, 2 },	/* pwr1_rates #25, pwr1_025_1.76s */
	{ 0x8e4dac93, 2 },	/* pwr1_rates #26, pwr1_062_1.76s */
	{ 0xcedc47c0, 2 },	/* pwr1_rates #27, pwr1_216_1.76s, also isld lar1 lar2 pwr2 rock */
	{ 0xbd107eae, 2 },	/* pwr1_rates #28, pwr1_210_1.68s, also isld lar1 lar2 pwr2 rock */
	{ 0xc55dac16, 2 },	/* pwr1_rates #29, pwr1_236_1.68s, also isld lar1 lar2 lava pwr2 rock */
	{ 0xd4cf39e3, 2 },	/* pwr1_rates #30, pwr1_013_1.60s, also pwr2 */
};

int pcm8RateShift(uint32_t crc) {
	for (size_t i = 0; i < ARRAYSIZE(kRateOverrides); ++i) {
		if (kRateOverrides[i].crc == crc) {
			return kRateOverrides[i].rateShift;
		}
	}
	return 1;
}

uint32_t pcm8Crc(const uint8_t *data, uint32_t size) {
	uint32_t crc = 0xFFFFFFFF;
	for (uint32_t i = 0; i < size; ++i) {
		crc ^= data[i];
		for (int b = 0; b < 8; ++b) {
			crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
		}
	}
	return ~crc;
}

/*
 * Half-band low-pass at a quarter of a stage's input rate:
 * Blackman-windowed sinc, 27 taps, in Q15, summing to 32768. Taps at
 * even distances from the centre are 0, so only the centre and the odd
 * ones are kept.
 */
static const int kCentreTap = 16386;
static const int kOddTaps[] = { 10244, -2953, 1314, -587, 233, -73, 13 };	/* distance 1, 3, ... 13 */
static const int kReach = 13;

void Pcm8Converter::begin(int channels, int rateShift, uint32_t frames22, int8_t *dst, int peak) {
	assert(channels >= 1 && channels <= kPcm8MaxChannels);
	assert(rateShift >= 0 && rateShift <= kPcm8MaxShift);
	_channels = channels;
	_rateShift = rateShift;
	_dst = dst;
	_peak = peak;
	_outFrames = 0;
	_totalOut = pcm8Frames(frames22, rateShift);
	memset(_stage, 0, sizeof(_stage));
	for (int s = 0; s < rateShift; ++s) {
		_stage[s].totalOut = pcm8Frames(frames22, s + 1);
	}
}

void Pcm8Converter::emit(int ch, int value) {
	if (!_dst) {
		const int a = (value < 0) ? -value : value;
		if (a > _peak) {
			_peak = a;
		}
		return;
	}
	int v = 0;
	if (_peak != 0) {
		const int half = _peak / 2;
		v = (value * 127 + (value < 0 ? -half : half)) / _peak;
		v = CLIP(v, -127, 127);
	}
	_dst[_outFrames * _channels + ch] = (int8_t)v;
}

/*
 * One frame into stage s, which halves the rate; past the last stage
 * it is written. A stage's output frame n is centred on its input
 * frame 2n, and is made once the input reaches 13 frames past that.
 */
void Pcm8Converter::feed(int s, const int32_t *frame) {
	if (s == _rateShift) {
		for (int ch = 0; ch < _channels; ++ch) {
			emit(ch, frame[ch]);
		}
		++_outFrames;
		return;
	}
	Stage *st = &_stage[s];
	/* a frame before the sample's start reads 0: the ring starts
	   cleared, and frame n overwrites frame n - 32 only once every
	   output that needs the older one is out */
	for (int ch = 0; ch < _channels; ++ch) {
		st->ring[ch][st->inFrames & (kPcm8Ring - 1)] = frame[ch];
	}
	++st->inFrames;
	while (st->outFrames < st->totalOut && st->outFrames * 2 + kReach < st->inFrames) {
		const uint32_t c = st->outFrames * 2;
		int32_t out[kPcm8MaxChannels];
		for (int ch = 0; ch < _channels; ++ch) {
			const int32_t *r = st->ring[ch];
			int32_t sum = kCentreTap * r[c & (kPcm8Ring - 1)];
			for (int k = 0; k < (int)ARRAYSIZE(kOddTaps); ++k) {
				const int d = 2 * k + 1;
				sum += kOddTaps[k] * (r[(c - d) & (kPcm8Ring - 1)] + r[(c + d) & (kPcm8Ring - 1)]);
			}
			const int value = (sum + (1 << 14)) >> 15;
			out[ch] = CLIP(value, -32768, 32767);
		}
		++st->outFrames;
		feed(s + 1, out);
	}
}

void Pcm8Converter::push(const int16_t *frames, int count) {
	for (int i = 0; i < count; ++i, frames += _channels) {
		int32_t frame[kPcm8MaxChannels];
		for (int ch = 0; ch < _channels; ++ch) {
			frame[ch] = frames[ch];
		}
		feed(0, frame);
	}
}

/* Past the sample's end each stage's input reads 0: every stage is
   run out in turn, each feeding the next. */
void Pcm8Converter::end() {
	static const int32_t kSilence[kPcm8MaxChannels] = { 0, 0 };
	for (int s = 0; s < _rateShift; ++s) {
		while (_stage[s].outFrames < _stage[s].totalOut) {
			feed(s, kSilence);
		}
	}
	assert(_outFrames == _totalOut);
}
