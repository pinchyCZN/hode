
#ifndef MIXER_H__
#define MIXER_H__

#include "intern.h"

// A channel plays a converted sample (pcm8.h) from frame pos, at the
// output's 22050 Hz; frames22 is its length at that rate.
struct MixerChannel {
	const int8_t *data;
	uint32_t frames;
	int rateShift;
	int gain;
	uint32_t pos;
	uint32_t frames22;
	int panL;
	int panR;
	uint8_t panType;
	bool stereo;
};

struct Mixer {

	static const int kMixingQueueSize = 32;

	void (*_lock)(int);

	MixerChannel _mixingQueue[kMixingQueueSize];
	int _mixingQueueSize;

	// Set by a platform whose sound chip mixes (the Saturn's SCSP): mix()
	// hands it each frame's queue instead of summing it (mixer.cpp).
	void (*_voices)(void *userdata, const MixerChannel *channels, int count);
	void *_voicesUserdata;

	Mixer();
	~Mixer();

	void queue(const int8_t *data, uint32_t frames, int rateShift, int gain, uint32_t pos, uint32_t frames22, int panType, int panL, int panR, bool stereo);

	void mix(int16_t *buf, int len);
};

struct MixerLock {
	Mixer *_mix;
	MixerLock(Mixer *mix)
		: _mix(mix) {
		_mix->_lock(1);
	}
	~MixerLock() {
		_mix->_lock(0);
	}
};

#endif
