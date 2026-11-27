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

#define NW_FX_MAX_SCALE_POINTS 8
#define NW_FX_MAX_SCALE_LABEL 32

typedef struct NwFxScalePoint {
    float value;
    char label[NW_FX_MAX_SCALE_LABEL];
} NwFxScalePoint;

typedef struct NwFxControlInfo {
    char symbol[128];
    char name[128];
    /* Optional Neowave presentation hints from the LV2 bundle. Empty values
     * mean the host should use its legacy inference. */
    char widget[64];
    char page[128];
    char group[128];
    char unit[64];
    int order;
    int column;
    int row;
    bool hidden;
    float min_value;
    float max_value;
    float default_value;
    bool is_trigger;
    bool is_toggled;
    bool is_logarithmic;
    float step_value;
    uint32_t scale_point_count;
    NwFxScalePoint scale_points[NW_FX_MAX_SCALE_POINTS];
} NwFxControlInfo;

typedef struct NwFxPluginInfo {
    char uri[512];
    char name[256];
    char author[256];
    char path[512];
    bool has_audio_output;
    bool handles_midi;
    bool accepts_path;
    uint32_t control_count;
    NwFxControlInfo *controls;
} NwFxPluginInfo;

/* UI-thread plugin discovery and control metadata. The caller owns `out` and
 * must free control arrays with nw_fx_plugin_info_clear(). */
uint32_t nw_fx_enumerate_plugins(NwFxPluginInfo **out, char *error, uint32_t error_size);
void nw_fx_plugin_info_clear(NwFxPluginInfo *info, uint32_t count);

/* All functions below except nw_fx_runtime_process() are UI-thread only. */
/* `stereo_bus` requests dual-mono instances for mono plugins on a stereo bus
 * (used for master FX so a mono plugin does not fold L/R and erase panning). */
NwFxRuntime *nw_fx_runtime_create(const NwFxChainSpec *spec,
                                  uint32_t sample_rate, bool stereo_bus);
void nw_fx_runtime_destroy(NwFxRuntime *runtime);
bool nw_fx_runtime_handles_midi(const NwFxRuntime *runtime);

/* RT-safe. Sets control port `port_index` of the plugin instance identified
 * by `fx_id` to `value`. No allocation, no locking; safe to call from the
 * audio thread. Returns false if the fx_id or port_index is not found. */
bool nw_fx_runtime_set_port(NwFxRuntime *runtime, uint64_t fx_id,
                            uint32_t port_index, float value);

/* RT-safe for the host's own plugins. Re-invokes each instance's LV2
 * activate() callback, which clears DSP history (convolver partition history,
 * chorus delay lines, etc.). Used on transport seeks so audio from before the
 * jump cannot ring out over the new position. No allocation or locking. */
void nw_fx_runtime_reset(NwFxRuntime *runtime);

/* RT-safe. Events carry absolute frame numbers within the current callback.
 * Left/right are the bus scratch buffers and are replaced by plugin output.
 * Mono plugins on a track duplicate their output to both channels; on a stereo
 * master bus they run as an independent L/R instance pair so panning survives. */
void nw_fx_runtime_process(NwFxRuntime *runtime, float *left, float *right,
                           uint32_t frames, const NwMidiEvent *events,
                           uint32_t event_count);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif
