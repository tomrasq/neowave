#ifndef NW_AUDIO_FX_RUNTIME_H
#define NW_AUDIO_FX_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

#include "audio/midi_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Non-real-time host for LV2 plugin chains. Instances are created on the UI
 * thread at snapshot publish time; the audio thread only calls the process
 * function below, which performs no allocation or locking. */
typedef struct NwFxRuntime NwFxRuntime;

typedef struct NwFxSpec {
    uint64_t id;
    const char *plugin_uri;
    const char *const *port_symbols;
    const float *port_values;
    uint32_t port_count;
    const char *atom_path;
} NwFxSpec;

typedef struct NwFxChainSpec {
    const NwFxSpec *entries;
    uint32_t count;
} NwFxChainSpec;

/* All functions below except nw_fx_runtime_process() are UI-thread only. */
NwFxRuntime *nw_fx_runtime_create(const NwFxChainSpec *spec,
                                  uint32_t sample_rate);
void nw_fx_runtime_destroy(NwFxRuntime *runtime);
bool nw_fx_runtime_handles_midi(const NwFxRuntime *runtime);
/* Diagnostic count of MIDI events delivered to plugin atom inputs. */
uint64_t nw_fx_runtime_event_count(const NwFxRuntime *runtime);

/* RT-safe. Events carry absolute frame numbers within the current callback.
 * Left/right are the track's scratch buffers and are replaced by plugin output
 * (mono output is duplicated to both channels). */
void nw_fx_runtime_process(NwFxRuntime *runtime, float *left, float *right,
                           uint32_t frames, const NwMidiEvent *events,
                           uint32_t event_count);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif
