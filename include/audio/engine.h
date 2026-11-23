#ifndef NW_AUDIO_ENGINE_H
#define NW_AUDIO_ENGINE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NwAudioEngine NwAudioEngine;

NwAudioEngine *nw_audio_create(void);
void nw_audio_destroy(NwAudioEngine *engine);

void nw_audio_set_playing(NwAudioEngine *engine, int playing);
int  nw_audio_playing(const NwAudioEngine *engine);
void nw_audio_reset(NwAudioEngine *engine);

/* Simulated audio-clock advance for the PoC. A real JACK backend will drive
 * this from the RT callback instead; the UI only reads atomics. */
void nw_audio_update(NwAudioEngine *engine, double dt);

double nw_audio_time(const NwAudioEngine *engine);
void nw_audio_meters(const NwAudioEngine *engine, float *left, float *right);

#ifdef __cplusplus
}
#endif

#endif
