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

/* Preferred backend: JACK when a server is available, otherwise the manual
 * backend driven by nw_audio_update(). */
NwAudioEngine *nw_audio_create(void);
/* Manual backend only. Useful for offline rendering and bounce. */
NwAudioEngine *nw_audio_create_offline(void);
void nw_audio_destroy(NwAudioEngine *engine);

bool nw_audio_using_jack(const NwAudioEngine *engine);

/* Effective render sample rate (JACK rate when connected, else the published
 * snapshot or the default). The setter overrides it on an offline engine. */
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

/* Metronome. Samples are mono PCM prepared for `sample_rate`; the engine copies
 * them into its own audio-thread-owned storage. `sample_rate` is retained so a
 * brief rate change can be interpolated until the UI supplies new samples. */
bool nw_audio_set_metronome_samples(NwAudioEngine *engine,
                                    const float *tick, uint32_t tick_frames,
                                    const float *tock, uint32_t tock_frames,
                                    uint32_t sample_rate);
void nw_audio_set_metronome(NwAudioEngine *engine, bool enabled);
bool nw_audio_metronome(const NwAudioEngine *engine);

/* Renders exactly `frames` stereo frames. JACK calls this from its callback;
 * offline rendering and bounce call it directly. */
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

/* Short one-shot audition of a single pitch through the given track's FX
 * chain. Independent of preview and transport; repeated calls simply restart
 * the one-shot. Audio-thread safe to call from the UI thread. */
void nw_audio_audition_note(NwAudioEngine *engine, uint64_t track_id,
                            int pitch, int velocity);

/* Recording. The UI allocates capture rings for the armed tracks, tells the
 * audio thread to start/stop, then drains the rings into ClipModel audio data.
 * Capture is allocation-free on the audio thread. With JACK, an armed track
 * captures its selected input port; without one it captures the rendered mix. */
bool nw_audio_prepare_capture(NwAudioEngine *engine, const uint64_t *track_ids,
                              uint32_t count);
uint32_t nw_audio_read_capture(NwAudioEngine *engine, uint64_t track_id,
                               float *left, float *right, uint32_t frames);
void nw_audio_set_recording(NwAudioEngine *engine, int recording);
bool nw_audio_recording(const NwAudioEngine *engine);

/* JACK input discovery/routing. Safe to call from the UI thread. */
void nw_audio_refresh_input_ports(NwAudioEngine *engine);
uint32_t nw_audio_input_port_count(const NwAudioEngine *engine);
const char *nw_audio_input_port_name(const NwAudioEngine *engine,
                                     uint32_t index);
bool nw_audio_set_track_input(NwAudioEngine *engine, uint64_t track_id,
                              const char *source_port_name);

void nw_audio_update(NwAudioEngine *engine, double dt);
double nw_audio_time(const NwAudioEngine *engine);
/* Returns the largest clean-mix peak since the previous call and resets the
 * accumulator. The metronome is intentionally excluded. */
void nw_audio_meters(const NwAudioEngine *engine, float *left, float *right);

#ifdef __cplusplus
}
#endif

#endif
