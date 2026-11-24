#ifndef NW_AUDIO_RT_SNAPSHOT_H
#define NW_AUDIO_RT_SNAPSHOT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NW_RT_CLIP_AUDIO 0
#define NW_RT_CLIP_MIDI 1

/* Immutable POD snapshot built on the UI thread and handed to the audio
 * thread. All pointer targets remain valid until the UI retires the snapshot
 * after the audio thread has completed a later generation. */
typedef struct NwRtMidiNote {
    int32_t start_tick;
    int32_t length_tick;
    int32_t pitch;
    int32_t velocity;
} NwRtMidiNote;

/* Immutable snapshot of one clip's MIDI notes. Pointer targets stay valid
 * until the owning generation is retired by the UI. */
typedef struct NwRtMidiSnapshot {
    const NwRtMidiNote *notes;
    uint32_t note_count;
} NwRtMidiSnapshot;

typedef struct NwRtClip {
    uint64_t id;
    int32_t kind;
    bool stereo;

    int64_t start_sample;
    int64_t offset_samples;
    int64_t active_length;

    uint32_t frame_count;
    const float *left;
    const float *right;

    NwRtMidiSnapshot midi;
} NwRtClip;

struct NwFxRuntime;
struct NwMidiEvent;

typedef void (*NwFxProcessFn)(struct NwFxRuntime *runtime, float *left,
                              float *right, uint32_t frames,
                              const struct NwMidiEvent *events,
                              uint32_t event_count);

typedef struct NwRtFxChain {
    struct NwFxRuntime *runtime;
    NwFxProcessFn process;
    bool handles_midi;
} NwRtFxChain;

typedef struct NwRtTrack {
    uint64_t id;
    float volume;
    float vol_l;
    float vol_r;
    bool muted;
    bool solo;

    const NwRtClip *clips;
    uint32_t clip_count;
    NwRtFxChain fx;

    /* Recording metadata. The audio thread uses record_armed to decide which
     * tracks to capture; input_source_name is kept for diagnostics/UI parity. */
    bool record_armed;
    const char *input_source_name;
} NwRtTrack;

typedef struct NwRtProject {
    uint64_t generation;
    uint32_t sample_rate;

    double tempo;
    int32_t time_signature_numerator;
    int32_t time_signature_denominator;

    bool loop_enabled;
    double loop_left_seconds;
    double loop_right_seconds;

    float master_volume;
    NwRtFxChain master_fx;

    const NwRtTrack *tracks;
    uint32_t track_count;
} NwRtProject;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif
