#pragma once
/* android.media.AudioTrack for the runner's OpenAL Soft (Android backend),
 * played on libnx audout at 48 kHz stereo s16. */
#include <stdint.h>
void *gm_audio_track_new(int rate,int channel_config,int encoding,int buffer_bytes);
int gm_audio_min_buffer(int rate,int channel_config,int encoding);
int gm_audio_track_write(void *track,const uint8_t *data,int32_t bytes);
void gm_audio_track_play(void *track);
void gm_audio_track_stop(void *track);
void gm_audio_track_release(void *track);
int gm_audio_rate(void *track);
