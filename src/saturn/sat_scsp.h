/*
 * Sound on the SCSP (docs/saturn_sound.txt): the mixer's queue each
 * game frame played by the sound chip's 32 voices, from samples copied
 * into its 512 KB of sound RAM as they are first played.
 */

#ifndef SAT_SCSP_H__
#define SAT_SCSP_H__

#include <stdint.h>

struct MixerChannel;

/* Stops the sound CPU, the 68000, and takes the SCSP over */
void satScspInit();
/* One game frame's queue (Mixer::_voices): each sound playing, its
   sample, place, gain and pan */
void satScspFrame(const MixerChannel *channels, int count);
/* Every voice off and sound RAM forgotten: at a level's start and end,
   when the samples' memory is about to be reused */
void satScspReset();
/* Every voice stopped, the samples kept in sound RAM: a sound the
   game still plays starts again at its place next frame */
void satScspStopVoices();
void satScspSetMute(bool mute);
bool satScspMuted();

/* A cutscene's sound (saturn_sound.txt 7): 16-bit stereo at 22050 Hz,
   streamed into a ring at the top of sound RAM that two looping voices
   play, in two halves. Start stops the game's voices and takes the
   ring's room from the samples; Want says whether a half is free to
   fill now - both before the voices start, then the one the voices
   have just left - and Write fills it with kSatStreamHalf frames,
   stereo interleaved, keying the voices on once both are full; Stop
   keys them off and gives the room back */
enum {
	kSatStreamFrames = 8192,	/* the ring, a channel: 16 KB, 0.37 s */
	kSatStreamHalf = kSatStreamFrames / 2
};
void satScspStreamStart();
bool satScspStreamWant();
void satScspStreamWrite(const int16_t *stereo);
void satScspStreamStop();
bool satScspStreaming();

struct SatScspStats {
	uint32_t uploads;	/* samples copied into sound RAM */
	uint32_t uploadKb;	/* their bytes, KB */
	uint32_t evictions;	/* samples dropped to make room */
	uint32_t misses;	/* sounds not played: no room, no voice */
	uint32_t residentKb;	/* sound RAM in use */
	uint32_t voices;	/* SCSP voices playing */
	uint32_t uploadUsMax;	/* the most one frame spent copying */
	uint32_t streamFrames;	/* a cutscene's frames streamed, all told */
};
extern SatScspStats g_satScspStats;

#endif /* SAT_SCSP_H__ */
