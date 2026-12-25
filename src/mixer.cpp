
#include "mixer.h"
#include "pcm8.h"
#include "util.h"

static void nullMixerLock(int lock) {
}

Mixer::Mixer()
	: _lock(nullMixerLock) {
	memset(_mixingQueue, 0, sizeof(_mixingQueue));
	_mixingQueueSize = 0;
	_voices = 0;
	_voicesUserdata = 0;
}

Mixer::~Mixer() {
}

void Mixer::queue(const int8_t *data, uint32_t frames, int rateShift, int gain, uint32_t pos, uint32_t frames22, int panType, int panL, int panR, bool stereo) {
	if (_mixingQueueSize >= kMixingQueueSize) {
		warning("MixingQueue overflow %d", _mixingQueueSize);
		return;
	}
	MixerChannel *channel = &_mixingQueue[_mixingQueueSize];
	channel->data = data;
	channel->frames = frames;
	channel->rateShift = rateShift;
	channel->gain = gain;
	channel->pos = pos;
	channel->frames22 = frames22;
	channel->panL = panL;
	channel->panR = panR;
	channel->panType = panType;
	channel->stereo = stereo;
	++_mixingQueueSize;
}

static int gain(int v) {
	return v + (v / 8) + (v / 16);
}

// Reads the converted sample as the sound chip would play it
// (pcm8Sample()); the volume and panning are upstream's.
template <bool stereo, int panning>
static void mixS16(int16_t *dst, const MixerChannel *ch, int len, int panL, int panR) {

	static const int kPanBits = 14; // 0..16384
	static const int kChannels = stereo ? 2 : 1;

	uint32_t frame = ch->pos;
	for (int j = 0; j < len; j += 2, dst += 2, ++frame) {
		if (frame >= ch->frames22) {
			break;
		}
		const int sampleL = pcm8Sample(ch->data, ch->frames, kChannels, ch->rateShift, ch->gain, frame, 0);
		const int sampleR = stereo ? pcm8Sample(ch->data, ch->frames, kChannels, ch->rateShift, ch->gain, frame, 1) : sampleL;
		if (panning != 1) {
			dst[0] = CLIP(dst[0] + gain(((panL * sampleL) >> kPanBits)), -32768, 32767);
		}
		if (panning != 2) {
			dst[1] = CLIP(dst[1] + gain(((panR * sampleR) >> kPanBits)), -32768, 32767);
		}
	}
}

void Mixer::mix(int16_t *buf, int len) {
	// stereo s16
	assert((len & 1) == 0);
	// A sound chip that mixes in hardware takes the queue as it is: what
	// plays, from where, how loud, how panned. Summing it here is most of
	// a busy frame's work on the SH-2 (docs/saturn_engine.txt 8).
	if (_voices) {
		_voices(_voicesUserdata, _mixingQueue, _mixingQueueSize);
		return;
	}
	if (_mixingQueueSize == 0) {
		return;
	}
	for (int i = 0; i < _mixingQueueSize; ++i) {
		const MixerChannel *channel = &_mixingQueue[i];
		const int panL = channel->panL;
		const int panR = channel->panR;
		if (channel->stereo) {
			assert(channel->pos + len / 2 <= channel->frames22);
			switch (channel->panType) {
			case 1:
				mixS16<true, 1>(buf, channel, len, panL, panR);
				break;
			case 2:
				mixS16<true, 2>(buf, channel, len, panL, panR);
				break;
			default:
				mixS16<true, 0>(buf, channel, len, panL, panR);
				break;
			}
		} else {
			assert(channel->pos + len / 2 <= channel->frames22);
			switch (channel->panType) {
			case 1:
				mixS16<false, 1>(buf, channel, len, panL, panR);
				break;
			case 2:
				mixS16<false, 2>(buf, channel, len, panL, panR);
				break;
			default:
				mixS16<false, 0>(buf, channel, len, panL, panR);
				break;
			}
		}
	}
}
