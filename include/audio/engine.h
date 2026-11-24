#ifndef NW_AUDIO_ENGINE_H
#define NW_AUDIO_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

#include "audio/protocol.h"
#include "audio/rt_snapshot.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NwAudioEngine NwAudioEngine;

typedef void (*NwMidiEventSink)(void *user, uint32_t frame, uint8_t status,
                                uint8_t pitch, uint8_t velocity);

/* Preferred backend: JACK when a server is available, otherwise the manual
 * backend driven by nw_audio_update(). */
NwAudioEngine *nw_audio_create(void);
/* Manual backend only. Useful for headless tests and deterministic rendering. */
NwAudioEngine *nw_audio_create_offline(void);
void nw_audio_destroy(NwAudioEngine *engine);

bool nw_audio_using_jack(const NwAudioEngine *engine);

/* Effective render sample rate (JACK rate when connected, else the published
 * snapshot or the default). Headless tests can override it with the setter. */
uint32_t nw_audio_sample_rate(const NwAudioEngine *engine);
void nw_audio_set_sample_rate(NwAudioEngine *engine, uint32_t rate);

/* UI thread -> audio thread. Lock-free SPSC ring; returns false when full. */
bool nw_audio_enqueue_command(NwAudioEngine *engine,
                              const NwAudioCommand *command);

/* Publishes the newest immutable project snapshot. The engine does not own or
 * free the pointed-to memory. */
bool nw_audio_publish_project_snapshot(NwAudioEngine *engine,
                                       const NwRtProject *project);

/* Generation of the last project snapshot actually consumed by a render. */
uint64_t nw_audio_completed_generation(const NwAudioEngine *engine);

/* Coherent copy of the latest audio -> UI status snapshot. */
bool nw_audio_snapshot(const NwAudioEngine *engine, NwAudioSnapshot *out);

void nw_audio_set_midi_sink(NwAudioEngine *engine, NwMidiEventSink sink,
                            void *user);

/* Renders exactly `frames` stereo frames. JACK calls this from its callback;
 * tests can call it directly on an offline engine. */
void nw_audio_render(NwAudioEngine *engine, float *left, float *right,
                     uint32_t frames);

/* Compatibility helpers used by the retained-UI PoC. With JACK these are
 * read-only; with the manual backend this advances the transport by `dt`. */
void nw_audio_set_playing(NwAudioEngine *engine, int playing);
int  nw_audio_playing(const NwAudioEngine *engine);
void nw_audio_reset(NwAudioEngine *engine);
/* Seek without changing play state. Held notes are flushed on the next render. */
void nw_audio_set_time(NwAudioEngine *engine, double seconds);
/* Stop held voices without rewinding the transport. */
void nw_audio_flush_voices(NwAudioEngine *engine);

/* Editor preview renders only the identified MIDI clip through its owning
 * track's FX chain, looping it independently of the transport. The track and
 * clip are addressed by stable ids; no raw pointers cross into the callback. */
void nw_audio_set_midi_preview(NwAudioEngine *engine, bool active,
                               uint64_t track_id, uint64_t clip_id,
                               int start_tick);
void nw_audio_seek_midi_preview(NwAudioEngine *engine, int start_tick);
bool nw_audio_preview_active(const NwAudioEngine *engine);
int nw_audio_preview_tick(const NwAudioEngine *engine);

void nw_audio_update(NwAudioEngine *engine, double dt);
double nw_audio_time(const NwAudioEngine *engine);
void nw_audio_meters(const NwAudioEngine *engine, float *left, float *right);

#ifdef __cplusplus
}
#endif

#endif
