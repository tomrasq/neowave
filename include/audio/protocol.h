#ifndef NW_AUDIO_PROTOCOL_H
#define NW_AUDIO_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>

#define NW_AUDIO_MIDI_PPQ 960

#ifdef __cplusplus
extern "C" {
#endif

/* UI thread -> audio thread commands.
 *
 * The UI owns the typed project model. Audio receives only immutable snapshots
 * and small value-type commands like these. Command submission must not
 * allocate, lock, or touch C++ objects from the audio callback. IDs are the
 * stable IDs from nw::ProjectModel, never array indexes or raw pointers. */
typedef enum NwAudioCommandKind {
    NW_AUDIO_CMD_NONE = 0,
    NW_AUDIO_CMD_SET_PLAYING,
    NW_AUDIO_CMD_RESET_TRANSPORT,
    NW_AUDIO_CMD_SET_TRANSPORT_TIME,
    NW_AUDIO_CMD_SET_SAMPLE_RATE,
    NW_AUDIO_CMD_SET_TEMPO,
    NW_AUDIO_CMD_SET_TIME_SIGNATURE,
    NW_AUDIO_CMD_SET_TRACK_MIX,
    NW_AUDIO_CMD_SET_MASTER_VOLUME,
    NW_AUDIO_CMD_FLUSH_VOICES,
    NW_AUDIO_CMD_PUBLISH_CLIP,
    NW_AUDIO_CMD_REMOVE_CLIP,
    NW_AUDIO_CMD_SET_FX_ENABLED,
    NW_AUDIO_CMD_SET_FX_PORT,
    NW_AUDIO_CMD_SET_MIDI_PREVIEW,
    NW_AUDIO_CMD_SEEK_MIDI_PREVIEW,
    NW_AUDIO_CMD_AUDITION_NOTE,
    NW_AUDIO_CMD_SET_RECORDING,
    NW_AUDIO_CMD_SET_METRONOME,
} NwAudioCommandKind;

typedef struct NwAudioCommand {
    NwAudioCommandKind kind;
    uint64_t sequence;
    uint64_t target_id;

    union {
        struct {
            bool playing;
            double time;
        } transport;

        struct {
            uint32_t rate;
        } sample_rate;

        struct {
            double tempo;
        } tempo;

        struct {
            int numerator;
            int denominator;
        } time_signature;

        struct {
            float volume;
            float vol_l;
            float vol_r;
            float pan;
            bool muted;
            bool solo;
        } track_mix;

        struct {
            float volume;
        } master;

        struct {
            uint64_t clip_id;
            int64_t start_sample;
            int64_t offset_samples;
            int64_t active_length;
        } clip;

        struct {
            uint64_t fx_id;
            bool enabled;
        } fx_enabled;

        struct {
            uint64_t fx_id;
            uint32_t port_index;
            float value;
        } fx_port;

        struct {
            bool active;
            uint64_t track_id;
            uint64_t clip_id;
            int32_t start_tick;
        } preview;

        struct {
            int32_t pitch;
            int32_t velocity;
        } audition;

        struct {
            bool recording;
        } record;

        struct {
            bool enabled;
        } metronome;
    } payload;
} NwAudioCommand;

/* Audio thread -> UI snapshots. Published atomically with a generation count;
 * the UI reads the newest complete snapshot without blocking the audio thread. */
typedef struct NwAudioSnapshot {
    uint64_t generation;
    uint64_t transport_frame;
    double transport_time;
    double tempo;
    uint32_t sample_rate;
    bool playing;
    bool recording;
    float meter_l;
    float meter_r;
    bool preview_active;
    uint64_t preview_frame;
} NwAudioSnapshot;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif
