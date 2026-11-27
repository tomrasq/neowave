#include "audio/engine.h"

#include "audio/midi_core.h"
#include "audio/fx_runtime.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef NW_HAVE_JACK
#include <jack/jack.h>
#endif

#define NW_AUDIO_COMMAND_CAPACITY 256u
#define NW_AUDIO_MAX_RENDER_FRAMES 8192u
#define NW_AUDIO_MAX_TRACKS 24u
#define NW_AUDIO_CAPTURE_FRAMES 262144u
#define NW_AUDIO_MAX_JACK_INPUTS 128u
#define NW_AUDIO_JACK_PORT_NAME_LEN 256u
#define NW_METRONOME_TIME_EPS 1e-9
#define NW_METRONOME_MIX 0.5f
#define NW_METRONOME_MAX_SAMPLE_SETS 8u

typedef struct NwCaptureSlot {
    uint64_t track_id;
    float *left;
    float *right;
    _Atomic uint64_t write_frame;
    _Atomic uint64_t read_frame;
} NwCaptureSlot;

typedef struct NwTrackMixOverride {
    uint64_t id;
    bool valid;
    float volume;
    float vol_l;
    float vol_r;
    bool muted;
    bool solo;
} NwTrackMixOverride;

/* Immutable mono click buffers prepared by the UI thread. The audio thread
 * publishes the active set and keeps replaced sets alive until engine teardown,
 * so a JACK callback can never read a buffer that is being rewritten. */
typedef struct NwMetronomeSamples {
    float *tick;
    float *tock;
    uint32_t tick_frames;
    uint32_t tock_frames;
    uint32_t sample_rate;
} NwMetronomeSamples;

struct NwAudioEngine {
    _Atomic uintptr_t current_project;
    _Atomic uint64_t completed_generation;

    _Atomic uint64_t status_seq;
    NwAudioSnapshot status;
    uint64_t status_generation;

    _Atomic uint32_t command_head;
    _Atomic uint32_t command_tail;
    NwAudioCommand commands[NW_AUDIO_COMMAND_CAPACITY];
    uint64_t last_command_sequence;

    _Atomic int playing;
    _Atomic uint64_t transport_frame;
    _Atomic uint32_t sample_rate;
    _Atomic double tempo;
    _Atomic int time_signature_numerator;
    _Atomic int time_signature_denominator;
    _Atomic float master_override;
    _Atomic int master_override_valid;

    NwTrackMixOverride mix_overrides[NW_AUDIO_MAX_TRACKS];
    NwMidiHeld held[NW_AUDIO_MAX_TRACKS];
    bool midi_reset_pending;
    bool fx_panic_pending;

    /* Independent MIDI editor preview. These fields are only mutated by
     * command processing on the audio thread; the UI queues value commands. */
    _Atomic int preview_active;
    _Atomic uint64_t preview_track_id;
    _Atomic uint64_t preview_clip_id;
    _Atomic int64_t preview_frame;
    NwMidiHeld preview_held;
    bool preview_panic_pending;

    /* Short one-shot piano-key audition. The id is published by command
     * processing; the remaining fields are audio-thread-only. */
    _Atomic uint64_t audition_track_id;
    int64_t audition_frames_left;
    bool audition_note_on_sent;
    bool audition_release_pending;
    uint8_t audition_pitch;
    uint8_t audition_velocity;
    uint8_t audition_release_pitch;

    /* Audio-thread recording state and UI-owned capture rings. */
    _Atomic int recording;
    NwCaptureSlot capture_slots[NW_AUDIO_MAX_TRACKS];

    /* Peak accumulator. The audio thread keeps the largest clean-mix peak
     * since the last UI poll so short transients cannot be missed between
     * JACK blocks and video frames. The metronome is excluded. */
    _Atomic float ui_peak_l;
    _Atomic float ui_peak_r;

    /* Metronome. The enabled flag is command-driven; sample publication is a
     * single-slot mailbox so a rate change can be retried without overwriting
     * an update the audio thread has not consumed yet. */
    _Atomic int metronome_enabled;
    _Atomic uintptr_t metronome_pending;
    const NwMetronomeSamples *metronome_active;
    NwMetronomeSamples *metronome_sets[NW_METRONOME_MAX_SAMPLE_SETS];
    uint32_t metronome_set_count;
    int64_t metronome_next_beat;
    bool metronome_tick_active;
    bool metronome_tock_active;
    double metronome_tick_cursor;
    double metronome_tock_cursor;

    float track_l[NW_AUDIO_MAX_RENDER_FRAMES];
    float track_r[NW_AUDIO_MAX_RENDER_FRAMES];
    float preview_l[NW_AUDIO_MAX_RENDER_FRAMES];
    float preview_r[NW_AUDIO_MAX_RENDER_FRAMES];
    float audition_l[NW_AUDIO_MAX_RENDER_FRAMES];
    float audition_r[NW_AUDIO_MAX_RENDER_FRAMES];
    float metronome_l[NW_AUDIO_MAX_RENDER_FRAMES];
    float metronome_r[NW_AUDIO_MAX_RENDER_FRAMES];
    float monitor_l[NW_AUDIO_MAX_RENDER_FRAMES];
    float monitor_r[NW_AUDIO_MAX_RENDER_FRAMES];
    NwMidiBatch batch;

    float manual_left[NW_AUDIO_MAX_RENDER_FRAMES];
    float manual_right[NW_AUDIO_MAX_RENDER_FRAMES];
    double manual_frame_remainder;

    bool using_jack;

#ifdef NW_HAVE_JACK
    jack_client_t *jack_client;
    jack_port_t *jack_ports[2];

    /* Track input routing. The JACK port pointers and their owning stable IDs
     * are atomic so the audio callback can read them while the UI rewires a
     * track. Port discovery fills a UI-thread-only name cache. */
    _Atomic uint64_t input_track_ids[NW_AUDIO_MAX_TRACKS];
    _Atomic uintptr_t input_ports[NW_AUDIO_MAX_TRACKS];
    char input_port_names[NW_AUDIO_MAX_JACK_INPUTS]
                         [NW_AUDIO_JACK_PORT_NAME_LEN];
    uint32_t input_port_count;
#endif
};

static const NwRtProject *current_project(const NwAudioEngine *engine) {
    return (const NwRtProject *)(uintptr_t)atomic_load_explicit(
        &engine->current_project, memory_order_acquire);
}

/* Clear FX DSP history on a transport jump. Stateful plugins (convolver,
 * chorus) keep delay/partition buffers that still hold audio from before the
 * seek; without this they ring that audio out over the new position. */
static void reset_fx_history(const NwAudioEngine *engine) {
    const NwRtProject *project = current_project(engine);
    if (!project) return;
    for (uint32_t t = 0; t < project->track_count && t < NW_AUDIO_MAX_TRACKS; ++t) {
        nw_fx_runtime_reset(project->tracks[t].fx.runtime);
    }
    nw_fx_runtime_reset(project->master_fx.runtime);
}

static uint32_t effective_rate(const NwAudioEngine *engine,
                               const NwRtProject *project) {
    const uint32_t rate = atomic_load_explicit(&engine->sample_rate,
                                               memory_order_relaxed);
    if (rate != 0) return rate;
    if (project && project->sample_rate != 0) return project->sample_rate;
    return 48000u;
}

static double effective_tempo(const NwAudioEngine *engine,
                              const NwRtProject *project) {
    const double tempo = atomic_load_explicit(&engine->tempo,
                                              memory_order_relaxed);
    if (tempo > 0.0) return tempo;
    return project ? project->tempo : 110.0;
}

static int64_t seconds_to_frames(double seconds, uint32_t rate) {
    if (seconds < 0.0) seconds = 0.0;
    return (int64_t)(seconds * (double)rate + 0.5);
}

static int64_t preview_ticks_to_frames(const NwAudioEngine *engine,
                                       const NwRtProject *project, int tick) {
    if (tick <= 0) return 0;
    const double tempo = effective_tempo(engine, project);
    if (tempo <= 0.0) return 0;
    return seconds_to_frames((double)tick * 60.0 /
                                 (NW_AUDIO_MIDI_PPQ * tempo),
                             effective_rate(engine, project));
}

static int preview_frames_to_tick(const NwAudioEngine *engine,
                                  const NwRtProject *project, int64_t frame) {
    if (frame <= 0) return 0;
    const double tempo = effective_tempo(engine, project);
    const uint32_t rate = effective_rate(engine, project);
    if (tempo <= 0.0 || rate == 0) return 0;
    const double ticks = (double)frame / (double)rate * tempo * NW_AUDIO_MIDI_PPQ /
                         60.0;
    if (ticks <= 0.0) return 0;
    return (int)(ticks + 0.5);
}

static void store_preview_frame(NwAudioEngine *engine, int tick) {
    const int64_t frame = preview_ticks_to_frames(
        engine, current_project(engine), tick);
    atomic_store_explicit(&engine->preview_frame, frame, memory_order_relaxed);
}

static void free_metronome_samples(NwMetronomeSamples *samples) {
    if (!samples) return;
    free(samples->tick);
    free(samples->tock);
    free(samples);
}

/* Runs on the audio thread. Replaced sets are retained because the previous
 * render may still be unwinding when a new sample set arrives. */
static void install_pending_metronome_samples(NwAudioEngine *engine) {
    const uintptr_t pending = atomic_exchange_explicit(
        &engine->metronome_pending, 0, memory_order_acq_rel);
    if (!pending) return;

    const NwMetronomeSamples *next = (const NwMetronomeSamples *)(uintptr_t)pending;
    const NwMetronomeSamples *previous = engine->metronome_active;
    engine->metronome_active = next;
    if (previous) {
        if (engine->metronome_set_count < NW_METRONOME_MAX_SAMPLE_SETS) {
            engine->metronome_sets[engine->metronome_set_count++] =
                (NwMetronomeSamples *)previous;
        } else {
            /* This runs on the audio thread before rendering, so the previous
             * set can no longer be read once the active pointer moves on. */
            free_metronome_samples((NwMetronomeSamples *)previous);
        }
    }
}

static int metronome_beats_per_bar(const NwAudioEngine *engine,
                                   const NwRtProject *project) {
    int numerator = atomic_load_explicit(&engine->time_signature_numerator,
                                         memory_order_relaxed);
    if (numerator <= 0) numerator = project ? project->time_signature_numerator : 4;
    return numerator > 0 ? numerator : 4;
}

static double metronome_seconds_per_beat(const NwAudioEngine *engine,
                                         const NwRtProject *project) {
    const double tempo = effective_tempo(engine, project);
    if (tempo <= 0.0) return 0.5;

    int denominator = atomic_load_explicit(&engine->time_signature_denominator,
                                           memory_order_relaxed);
    if (denominator <= 0) {
        denominator = project ? project->time_signature_denominator : 4;
    }
    if (denominator <= 0) denominator = 4;

    /* Tempo names the beat unit: quarter, eighth, etc. */
    const double beat_unit = 4.0 / (double)denominator;
    return 60.0 / tempo * beat_unit;
}

static void reset_metronome_voices(NwAudioEngine *engine) {
    engine->metronome_tick_active = false;
    engine->metronome_tock_active = false;
    engine->metronome_tick_cursor = 0.0;
    engine->metronome_tock_cursor = 0.0;
}

static void resync_metronome_at(NwAudioEngine *engine,
                                const NwRtProject *project, int64_t frame) {
    reset_metronome_voices(engine);
    if (frame < 0) frame = 0;

    const uint32_t rate = effective_rate(engine, project);
    const double seconds_per_beat = metronome_seconds_per_beat(engine, project);
    if (rate == 0 || seconds_per_beat <= 0.0) {
        engine->metronome_next_beat = 0;
        return;
    }

    const double beats = (double)frame / (double)rate / seconds_per_beat;
    double next = floor(beats + NW_METRONOME_TIME_EPS);
    if (beats > next + NW_METRONOME_TIME_EPS) next += 1.0;
    engine->metronome_next_beat = (int64_t)next;
}

static void resync_metronome(NwAudioEngine *engine,
                             const NwRtProject *project) {
    resync_metronome_at(
        engine, project,
        (int64_t)atomic_load_explicit(&engine->transport_frame,
                                      memory_order_relaxed));
}

static void trigger_metronome_click(NwAudioEngine *engine,
                                    const NwRtProject *project, int64_t beat) {
    reset_metronome_voices(engine);
    const int beats_per_bar = metronome_beats_per_bar(engine, project);
    const int in_bar = (int)(((beat % beats_per_bar) + beats_per_bar) %
                             beats_per_bar);
    if (in_bar == 0) {
        engine->metronome_tock_active = true;
    } else {
        engine->metronome_tick_active = true;
    }
}

static float metronome_sample_at(const float *samples, uint32_t frames,
                                 double cursor) {
    if (!samples || frames == 0 || cursor < 0.0) return 0.0f;
    const uint32_t i0 = (uint32_t)cursor;
    if (i0 >= frames) return 0.0f;
    const uint32_t i1 = i0 + 1 < frames ? i0 + 1 : i0;
    const float fraction = (float)(cursor - (double)i0);
    return samples[i0] + (samples[i1] - samples[i0]) * fraction;
}

static void render_metronome_range(NwAudioEngine *engine,
                                   const NwRtProject *project,
                                   int64_t range_start, uint32_t frames,
                                   uint32_t buffer_offset, float *metro_l,
                                   float *metro_r) {
    if (!atomic_load_explicit(&engine->metronome_enabled,
                              memory_order_relaxed)) {
        return;
    }
    const NwMetronomeSamples *samples = engine->metronome_active;
    if (!samples || (!samples->tick_frames && !samples->tock_frames)) return;

    const uint32_t rate = effective_rate(engine, project);
    const double seconds_per_beat = metronome_seconds_per_beat(engine, project);
    if (rate == 0 || seconds_per_beat <= 0.0) return;

    /* Normally 1.0: the UI prepares samples at the effective host rate. If a
     * JACK rate change arrives first, interpolate at the source rate so the
     * click stays in tune until fresh buffers are published. */
    const double step = samples->sample_rate > 0
                            ? (double)samples->sample_rate / (double)rate
                            : 1.0;

    for (uint32_t f = 0; f < frames; ++f) {
        const double now = (double)(range_start + (int64_t)f) / (double)rate;
        int guard = 0;
        while ((double)engine->metronome_next_beat * seconds_per_beat <=
               now + NW_METRONOME_TIME_EPS) {
            trigger_metronome_click(engine, project,
                                    engine->metronome_next_beat);
            ++engine->metronome_next_beat;
            if (++guard >= 32) {
                engine->metronome_next_beat =
                    (int64_t)floor(now / seconds_per_beat +
                                   NW_METRONOME_TIME_EPS) + 1;
                break;
            }
        }

        if (engine->metronome_tick_active) {
            const float sample = metronome_sample_at(
                samples->tick, samples->tick_frames,
                engine->metronome_tick_cursor);
            metro_l[buffer_offset + f] += sample * NW_METRONOME_MIX;
            metro_r[buffer_offset + f] += sample * NW_METRONOME_MIX;
            engine->metronome_tick_cursor += step;
            if (engine->metronome_tick_cursor >= samples->tick_frames) {
                engine->metronome_tick_active = false;
                engine->metronome_tick_cursor = 0.0;
            }
        }
        if (engine->metronome_tock_active) {
            const float sample = metronome_sample_at(
                samples->tock, samples->tock_frames,
                engine->metronome_tock_cursor);
            metro_l[buffer_offset + f] += sample * NW_METRONOME_MIX;
            metro_r[buffer_offset + f] += sample * NW_METRONOME_MIX;
            engine->metronome_tock_cursor += step;
            if (engine->metronome_tock_cursor >= samples->tock_frames) {
                engine->metronome_tock_active = false;
                engine->metronome_tock_cursor = 0.0;
            }
        }
    }
}

/* Capture slots are created/reused by nw_audio_prepare_capture() on the UI
 * thread before recording starts, so lookup during render never allocates. */
static NwCaptureSlot *find_capture_slot(NwAudioEngine *engine,
                                        uint64_t track_id) {
    if (!engine || track_id == 0) return NULL;
    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        if (engine->capture_slots[i].track_id == track_id) {
            return &engine->capture_slots[i];
        }
    }
    return NULL;
}

static void capture_write(NwCaptureSlot *slot, const float *left,
                          const float *right, uint32_t frames) {
    if (!slot || !slot->left || !slot->right || !left || !right ||
        frames == 0) {
        return;
    }

    const uint64_t capacity = (uint64_t)NW_AUDIO_CAPTURE_FRAMES;
    uint64_t write = atomic_load_explicit(&slot->write_frame,
                                          memory_order_relaxed);
    uint64_t read = atomic_load_explicit(&slot->read_frame,
                                         memory_order_acquire);
    if (write - read > capacity) {
        /* Overrun: drop the oldest audio rather than blocking the callback. */
        read = write - capacity;
        atomic_store_explicit(&slot->read_frame, read, memory_order_release);
    }

    uint64_t available = capacity - (write - read);
    if (available > frames) available = frames;
    if (available == 0) return;

    for (uint64_t i = 0; i < available; ++i) {
        const uint64_t index = (write + i) % capacity;
        slot->left[index] = left[i];
        slot->right[index] = right[i];
    }
    atomic_store_explicit(&slot->write_frame, write + available,
                          memory_order_release);
}

#ifdef NW_HAVE_JACK
static jack_port_t *track_input_port(const NwAudioEngine *engine,
                                     uint64_t track_id) {
    if (!engine || !engine->using_jack) return NULL;
    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        if (atomic_load_explicit(&engine->input_track_ids[i],
                                 memory_order_relaxed) != track_id) {
            continue;
        }
        return (jack_port_t *)(uintptr_t)atomic_load_explicit(
            &engine->input_ports[i], memory_order_acquire);
    }
    return NULL;
}
#endif

/* The offline backend has no external sources, so it never mutes armed-track
 * playback or adds an input monitor to the mix. */
static bool track_has_live_input(const NwAudioEngine *engine, uint64_t track_id) {
#ifdef NW_HAVE_JACK
    return track_input_port(engine, track_id) != NULL;
#else
    (void)engine;
    (void)track_id;
    return false;
#endif
}

static void apply_mix_override(const NwAudioEngine *engine,
                               const NwRtTrack *track, float *volume,
                               float *vol_l, float *vol_r, bool *muted,
                               bool *solo);
static float effective_master(const NwAudioEngine *engine,
                              const NwRtProject *project);
static bool any_solo_active(const NwAudioEngine *engine,
                            const NwRtProject *project);

/* Live input monitoring for armed tracks. This mirrors the original engine:
 * the selected input is processed through the track FX chain, panned, and
 * folded into the master bus even while the transport is stopped. */
static void render_monitor_inputs(NwAudioEngine *engine,
                                  const NwRtProject *project, uint32_t frames,
                                  float *monitor_l, float *monitor_r) {
    if (!monitor_l || !monitor_r) return;
    memset(monitor_l, 0, sizeof(float) * frames);
    memset(monitor_r, 0, sizeof(float) * frames);
#ifdef NW_HAVE_JACK
    if (!engine || !project || !engine->using_jack || frames == 0) return;

    const bool any_solo = any_solo_active(engine, project);
    for (uint32_t t = 0; t < project->track_count &&
                         t < NW_AUDIO_MAX_TRACKS; ++t) {
        const NwRtTrack *track = &project->tracks[t];
        if (!track->record_armed) continue;

        float volume = 1.0f;
        float vol_l = 1.0f;
        float vol_r = 1.0f;
        bool muted = false;
        bool solo = false;
        apply_mix_override(engine, track, &volume, &vol_l, &vol_r,
                           &muted, &solo);
        if (muted || (any_solo && !solo)) continue;

        jack_port_t *input = track_input_port(engine, track->id);
        if (!input) continue;
        const float *source = jack_port_get_buffer(input, (jack_nframes_t)frames);
        if (!source) continue;

        for (uint32_t f = 0; f < frames; ++f) {
            engine->track_l[f] = source[f];
            engine->track_r[f] = source[f];
        }
        if (track->fx.process) {
            NwMidiBatch events;
            nw_midi_batch_clear(&events);
            track->fx.process(track->fx.runtime, engine->track_l,
                              engine->track_r, frames, events.events,
                              events.count);
        }
        for (uint32_t f = 0; f < frames; ++f) {
            monitor_l[f] += engine->track_l[f] * volume * vol_l;
            monitor_r[f] += engine->track_r[f] * volume * vol_r;
        }
    }

    const float master = effective_master(engine, project);
    for (uint32_t f = 0; f < frames; ++f) {
        monitor_l[f] *= master;
        monitor_r[f] *= master;
    }
#else
    (void)engine;
    (void)project;
    (void)frames;
#endif
}

/* Keep the largest peak between UI polls. A plain store could overwrite a
 * brief clip with a quieter block before the meter thread ever sees it. */
static void store_peak_max(_Atomic float *dst, float value) {
    float current = atomic_load_explicit(dst, memory_order_relaxed);
    while (current < value &&
           !atomic_compare_exchange_weak_explicit(dst, &current, value,
                                                  memory_order_relaxed,
                                                  memory_order_relaxed)) {
        /* compare_exchange refreshes current on failure. */
    }
}

static void capture_audio(NwAudioEngine *engine, const NwRtProject *project,
                          const float *left, const float *right,
                          uint32_t frames) {
    if (!engine || !project || !left || !right || frames == 0) return;
    if (!atomic_load_explicit(&engine->recording, memory_order_relaxed)) return;

    for (uint32_t t = 0; t < project->track_count &&
         t < NW_AUDIO_MAX_TRACKS; ++t) {
        const NwRtTrack *track = &project->tracks[t];
        if (!track->record_armed) continue;
        NwCaptureSlot *slot = find_capture_slot(engine, track->id);
        if (!slot) continue;

        const float *capture_l = NULL;
        const float *capture_r = NULL;
#ifdef NW_HAVE_JACK
        jack_port_t *input = track_input_port(engine, track->id);
        if (input) {
            jack_default_audio_sample_t *buffer =
                jack_port_get_buffer(input, (jack_nframes_t)frames);
            if (buffer) {
                capture_l = buffer;
                capture_r = buffer;
            }
        }
#endif
        if (!capture_l || !capture_r) {
            /* Manual backend (or no connected source): capture the rendered
             * mix so the record button always produces a usable clip. */
            capture_l = left;
            capture_r = right;
        }
        capture_write(slot, capture_l, capture_r, frames);
    }
}

static bool command_dequeue(NwAudioEngine *engine, NwAudioCommand *out) {
    const uint32_t head = atomic_load_explicit(&engine->command_head,
                                               memory_order_relaxed);
    const uint32_t tail = atomic_load_explicit(&engine->command_tail,
                                               memory_order_acquire);
    if (head == tail) return false;
    *out = engine->commands[head % NW_AUDIO_COMMAND_CAPACITY];
    atomic_store_explicit(&engine->command_head, head + 1,
                          memory_order_release);
    return true;
}

static void reset_held_voices(NwAudioEngine *engine) {
    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        nw_midi_held_reset(&engine->held[i]);
    }
}

static NwTrackMixOverride *mix_override(NwAudioEngine *engine, uint64_t id) {
    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        NwTrackMixOverride *slot = &engine->mix_overrides[i];
        if (slot->valid && slot->id == id) return slot;
    }
    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        NwTrackMixOverride *slot = &engine->mix_overrides[i];
        if (!slot->valid) return slot;
    }
    return NULL;
}

static void process_commands(NwAudioEngine *engine) {
    install_pending_metronome_samples(engine);

    NwAudioCommand command;
    while (command_dequeue(engine, &command)) {
        if (command.sequence != 0) {
            if (command.sequence <= engine->last_command_sequence) continue;
            engine->last_command_sequence = command.sequence;
        }

        switch (command.kind) {
        case NW_AUDIO_CMD_SET_PLAYING:
            atomic_store_explicit(&engine->playing,
                                  command.payload.transport.playing ? 1 : 0,
                                  memory_order_relaxed);
            reset_fx_history(engine);
            engine->midi_reset_pending = true;
            resync_metronome(engine, current_project(engine));
            break;
        case NW_AUDIO_CMD_RESET_TRANSPORT:
            atomic_store_explicit(&engine->transport_frame, 0,
                                  memory_order_relaxed);
            reset_held_voices(engine);
            reset_fx_history(engine);
            engine->midi_reset_pending = true;
            resync_metronome_at(engine, current_project(engine), 0);
            break;
        case NW_AUDIO_CMD_SET_TRANSPORT_TIME: {
            const double seconds = command.payload.transport.time > 0.0
                                       ? command.payload.transport.time
                                       : 0.0;
            atomic_store_explicit(
                &engine->transport_frame,
                (uint64_t)seconds_to_frames(seconds,
                                            effective_rate(engine,
                                                           current_project(engine))),
                memory_order_relaxed);
            reset_held_voices(engine);
            reset_fx_history(engine);
            engine->midi_reset_pending = true;
            resync_metronome_at(
                engine, current_project(engine),
                (int64_t)atomic_load_explicit(&engine->transport_frame,
                                              memory_order_relaxed));
            break;
        }
        case NW_AUDIO_CMD_SET_SAMPLE_RATE:
            if (command.payload.sample_rate.rate != 0) {
                atomic_store_explicit(&engine->sample_rate,
                                      command.payload.sample_rate.rate,
                                      memory_order_relaxed);
                resync_metronome(engine, current_project(engine));
            }
            break;
        case NW_AUDIO_CMD_SET_TEMPO:
            if (command.payload.tempo.tempo > 0.0) {
                atomic_store_explicit(&engine->tempo,
                                      command.payload.tempo.tempo,
                                      memory_order_relaxed);
                resync_metronome(engine, current_project(engine));
            }
            break;
        case NW_AUDIO_CMD_SET_TIME_SIGNATURE:
            if (command.payload.time_signature.numerator > 0) {
                atomic_store_explicit(
                    &engine->time_signature_numerator,
                    command.payload.time_signature.numerator,
                    memory_order_relaxed);
            }
            if (command.payload.time_signature.denominator > 0) {
                atomic_store_explicit(
                    &engine->time_signature_denominator,
                    command.payload.time_signature.denominator,
                    memory_order_relaxed);
            }
            resync_metronome(engine, current_project(engine));
            break;
        case NW_AUDIO_CMD_SET_TRACK_MIX: {
            NwTrackMixOverride *slot = mix_override(engine, command.target_id);
            if (!slot) break;
            slot->id = command.target_id;
            slot->valid = true;
            slot->volume = command.payload.track_mix.volume;
            slot->vol_l = command.payload.track_mix.vol_l;
            slot->vol_r = command.payload.track_mix.vol_r;
            slot->muted = command.payload.track_mix.muted;
            slot->solo = command.payload.track_mix.solo;
            break;
        }
        case NW_AUDIO_CMD_SET_MASTER_VOLUME:
            atomic_store_explicit(&engine->master_override,
                                  command.payload.master.volume,
                                  memory_order_relaxed);
            atomic_store_explicit(&engine->master_override_valid, 1,
                                  memory_order_relaxed);
            break;
        case NW_AUDIO_CMD_FLUSH_VOICES:
            engine->midi_reset_pending = true;
            reset_held_voices(engine);
            nw_midi_held_reset(&engine->preview_held);
            engine->preview_panic_pending = true;
            resync_metronome(engine, current_project(engine));
            break;
        case NW_AUDIO_CMD_SET_MIDI_PREVIEW:
            atomic_store_explicit(&engine->preview_active,
                                  command.payload.preview.active ? 1 : 0,
                                  memory_order_relaxed);
            if (command.payload.preview.active) {
                atomic_store_explicit(&engine->preview_track_id,
                                      command.payload.preview.track_id,
                                      memory_order_relaxed);
                atomic_store_explicit(&engine->preview_clip_id,
                                      command.payload.preview.clip_id,
                                      memory_order_relaxed);
                store_preview_frame(engine, command.payload.preview.start_tick);
            }
            nw_midi_held_reset(&engine->preview_held);
            engine->preview_panic_pending = true;
            break;
        case NW_AUDIO_CMD_SEEK_MIDI_PREVIEW:
            store_preview_frame(engine, command.payload.preview.start_tick);
            nw_midi_held_reset(&engine->preview_held);
            engine->preview_panic_pending = true;
            break;
        case NW_AUDIO_CMD_AUDITION_NOTE: {
            int pitch = command.payload.audition.pitch;
            int velocity = command.payload.audition.velocity;
            atomic_store_explicit(&engine->audition_track_id,
                                  command.target_id, memory_order_relaxed);
            /* Retriggering must release the previous voice; otherwise its
             * scheduled note-off is replaced and the note hangs. */
            if (engine->audition_note_on_sent &&
                engine->audition_frames_left > 0) {
                engine->audition_release_pitch = engine->audition_pitch;
                engine->audition_release_pending = true;
            }
            if (pitch < 0) pitch = 0;
            if (pitch > 127) pitch = 127;
            if (velocity < 1) velocity = 1;
            if (velocity > 127) velocity = 127;
            engine->audition_pitch = (uint8_t)pitch;
            engine->audition_velocity = (uint8_t)velocity;
            engine->audition_frames_left =
                (int64_t)effective_rate(engine, current_project(engine)) * 180 /
                1000;
            engine->audition_note_on_sent = false;
            break;
        }
        case NW_AUDIO_CMD_SET_RECORDING:
            atomic_store_explicit(&engine->recording,
                                  command.payload.record.recording ? 1 : 0,
                                  memory_order_release);
            break;
        case NW_AUDIO_CMD_SET_METRONOME:
            atomic_store_explicit(&engine->metronome_enabled,
                                  command.payload.metronome.enabled ? 1 : 0,
                                  memory_order_relaxed);
            resync_metronome(engine, current_project(engine));
            break;
        case NW_AUDIO_CMD_PUBLISH_CLIP:
        case NW_AUDIO_CMD_REMOVE_CLIP:
        case NW_AUDIO_CMD_SET_FX_ENABLED:
            /* FX enable/disable is owned by immutable snapshots; accepted
             * here but intentionally a no-op. */
            break;
        case NW_AUDIO_CMD_SET_FX_PORT: {
            /* RT-safe per-port parameter tweak: update the live plugin
             * instance's control value without recreating the LV2 instance
             * (which would reload the convolver IR and gap the audio).
             * target_id == 0 means the master FX chain; otherwise it names
             * the owning track. */
            const NwRtProject *project = current_project(engine);
            if (!project) break;
            NwFxRuntime *target = NULL;
            if (command.target_id == 0) {
                target = project->master_fx.runtime;
            } else {
                for (uint32_t t = 0; t < project->track_count &&
                                         t < NW_AUDIO_MAX_TRACKS; ++t) {
                    if (project->tracks[t].id != command.target_id) continue;
                    target = project->tracks[t].fx.runtime;
                    break;
                }
            }
            if (target) {
                nw_fx_runtime_set_port(target, command.payload.fx_port.fx_id,
                                       command.payload.fx_port.port_index,
                                       command.payload.fx_port.value);
            }
            break;
        }
        case NW_AUDIO_CMD_NONE:
        default:
            break;
        }
    }
}

static void publish_status(NwAudioEngine *engine, const NwRtProject *project,
                           float peak_l, float peak_r) {
    const uint64_t seq = atomic_load_explicit(&engine->status_seq,
                                              memory_order_relaxed);
    atomic_store_explicit(&engine->status_seq, seq + 1,
                          memory_order_release);

    engine->status.generation = ++engine->status_generation;
    engine->status.transport_frame =
        atomic_load_explicit(&engine->transport_frame, memory_order_relaxed);
    engine->status.sample_rate = effective_rate(engine, project);
    engine->status.transport_time =
        (double)engine->status.transport_frame /
        (double)engine->status.sample_rate;
    engine->status.tempo = effective_tempo(engine, project);
    engine->status.playing =
        atomic_load_explicit(&engine->playing, memory_order_relaxed) != 0;
    engine->status.recording =
        atomic_load_explicit(&engine->recording, memory_order_relaxed) != 0;
    engine->status.meter_l = peak_l;
    engine->status.meter_r = peak_r;
    engine->status.preview_active =
        atomic_load_explicit(&engine->preview_active, memory_order_relaxed) != 0;
    engine->status.preview_frame = (uint64_t)atomic_load_explicit(
        &engine->preview_frame, memory_order_relaxed);

    atomic_store_explicit(&engine->status_seq, seq + 2,
                          memory_order_release);
}

static void dispatch_batch(NwAudioEngine *engine) {
    nw_midi_batch_sort(&engine->batch);
    engine->batch.count = 0;
}

static void panic_and_dispatch(NwAudioEngine *engine, uint32_t frame) {
    nw_midi_emit_panic(&engine->batch, frame);
    dispatch_batch(engine);
    reset_held_voices(engine);
    /* Instruments consume the panic in their next block; raw sink listeners
     * have already received it above. */
    engine->fx_panic_pending = true;
}

static float clip_fade(int64_t position, int64_t active_length,
                       uint32_t sample_rate) {
    if (active_length <= 0) return 0.0f;

    int64_t fade = (int64_t)(sample_rate * 3.0 / 1000.0 + 0.5);
    if (fade < 1) fade = 1;
    if (fade > active_length / 2) fade = active_length / 2;
    if (fade < 1) return 1.0f;

    float gain = 1.0f;
    if (position < fade) {
        gain *= (float)position / (float)fade;
    }
    const int64_t remaining = active_length - position;
    if (remaining <= fade) {
        gain *= (float)remaining / (float)fade;
    }
    return gain;
}

static void collect_midi_events(NwAudioEngine *engine, uint32_t track_index,
                                const NwRtClip *clip, int64_t range_start,
                                uint32_t frames, double tempo, uint32_t rate,
                                uint32_t event_offset, NwMidiBatch *batch) {
    NwMidiClipView view;
    view.start_sample = clip->start_sample;
    view.offset_samples = clip->offset_samples;
    view.active_length = clip->active_length;
    view.midi = clip->midi;
    nw_midi_collect(&view, range_start, frames, tempo, rate,
                    &engine->held[track_index], event_offset, batch);
}

static void apply_mix_override(const NwAudioEngine *engine,
                               const NwRtTrack *track, float *volume,
                               float *vol_l, float *vol_r, bool *muted,
                               bool *solo) {
    *volume = track->volume;
    *vol_l = track->vol_l;
    *vol_r = track->vol_r;
    *muted = track->muted;
    *solo = track->solo;

    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        const NwTrackMixOverride *override = &engine->mix_overrides[i];
        if (override->valid && override->id == track->id) {
            *volume = override->volume;
            *vol_l = override->vol_l;
            *vol_r = override->vol_r;
            *muted = override->muted;
            *solo = override->solo;
            return;
        }
    }
}

static float effective_master(const NwAudioEngine *engine,
                              const NwRtProject *project) {
    if (atomic_load_explicit(&engine->master_override_valid,
                             memory_order_relaxed)) {
        return atomic_load_explicit(&engine->master_override,
                                    memory_order_relaxed);
    }
    return project ? project->master_volume : 1.0f;
}

static bool any_solo_active(const NwAudioEngine *engine,
                            const NwRtProject *project) {
    if (!project) return false;
    for (uint32_t i = 0; i < project->track_count; ++i) {
        bool muted = false;
        bool solo = false;
        float volume = 0.0f;
        float vol_l = 0.0f;
        float vol_r = 0.0f;
        apply_mix_override(engine, &project->tracks[i], &volume, &vol_l,
                           &vol_r, &muted, &solo);
        if (solo) return true;
    }
    return false;
}

static void render_range(NwAudioEngine *engine, const NwRtProject *project,
                         int64_t range_start, uint32_t frames,
                         uint32_t buffer_offset, uint32_t event_offset,
                         float *left, float *right) {
    const uint32_t rate = effective_rate(engine, project);
    const double tempo = effective_tempo(engine, project);
    const bool any_solo = any_solo_active(engine, project);
    const bool inject_panic = engine->fx_panic_pending;

    for (uint32_t t = 0; t < project->track_count && t < NW_AUDIO_MAX_TRACKS; ++t) {
        const NwRtTrack *track = &project->tracks[t];
        float volume = 1.0f;
        float vol_l = 1.0f;
        float vol_r = 1.0f;
        bool muted = false;
        bool solo = false;
        apply_mix_override(engine, track, &volume, &vol_l, &vol_r,
                           &muted, &solo);
        if (muted || (any_solo && !solo)) continue;
        /* Armed tracks with a live source are heard through the monitor path;
         * playing their clips as well would double the signal. */
        if (track->record_armed && track_has_live_input(engine, track->id)) {
            continue;
        }

        memset(engine->track_l, 0, sizeof(float) * frames);
        memset(engine->track_r, 0, sizeof(float) * frames);

        NwMidiBatch notes;
        nw_midi_batch_clear(&notes);

        for (uint32_t c = 0; c < track->clip_count; ++c) {
            const NwRtClip *clip = &track->clips[c];
            if (clip->active_length <= 0) continue;

            const int64_t clip_start = clip->start_sample;
            const int64_t clip_end = clip_start + clip->active_length;
            if (range_start + (int64_t)frames <= clip_start ||
                range_start >= clip_end) {
                continue;
            }

            if (clip->kind == NW_RT_CLIP_MIDI) {
                collect_midi_events(engine, t, clip, range_start, frames,
                                    tempo, rate, event_offset + buffer_offset,
                                    &notes);
                continue;
            }

            for (uint32_t f = 0; f < frames; ++f) {
                const int64_t timeline = range_start + f;
                if (timeline < clip_start || timeline >= clip_end) continue;
                const int64_t position = timeline - clip_start;
                const int64_t local = position + clip->offset_samples;
                if (local < 0 || (uint64_t)local >= clip->frame_count || !clip->left) {
                    continue;
                }

                const float fade =
                    clip_fade(position, clip->active_length, rate);
                const float sample_l = clip->left[local] * fade;
                const float sample_r =
                    (clip->stereo && clip->right) ? clip->right[local] * fade
                                                  : sample_l;
                engine->track_l[f] += sample_l;
                engine->track_r[f] += sample_r;
            }
        }

        nw_midi_batch_sort(&notes);

        if (track->fx.process) {
            /* MIDI events are timestamped relative to the whole
             * nw_audio_render() call for external sinks, but plugin run()
             * expects frames inside this 8192-frame block. */
            const uint32_t last_frame = frames - 1;
            NwMidiBatch fx_events;
            nw_midi_batch_clear(&fx_events);
            if (inject_panic && track->fx.handles_midi) {
                nw_midi_emit_panic(
                    &fx_events,
                    buffer_offset < last_frame ? buffer_offset : last_frame);
            }
            for (uint32_t i = 0; i < notes.count; ++i) {
                uint32_t local = notes.events[i].frame >= event_offset
                                     ? notes.events[i].frame - event_offset
                                     : 0;
                if (local > last_frame) local = last_frame;
                nw_midi_batch_add(&fx_events, local, notes.events[i].status,
                                  notes.events[i].pitch,
                                  notes.events[i].velocity,
                                  notes.events[i].order);
            }
            nw_midi_batch_sort(&fx_events);
            track->fx.process(track->fx.runtime, engine->track_l,
                              engine->track_r, frames, fx_events.events,
                              fx_events.count);
        }

        for (uint32_t f = 0; f < frames; ++f) {
            left[f + buffer_offset] += engine->track_l[f] * volume * vol_l;
            right[f + buffer_offset] += engine->track_r[f] * volume * vol_r;
        }
    }

    if (inject_panic) engine->fx_panic_pending = false;

    if (project && project->master_fx.process) {
        project->master_fx.process(project->master_fx.runtime,
                                   left + buffer_offset, right + buffer_offset,
                                   frames, NULL, 0);
    }

    const float master = effective_master(engine, project);
    for (uint32_t f = 0; f < frames; ++f) {
        left[f + buffer_offset] *= master;
        right[f + buffer_offset] *= master;
    }

    dispatch_batch(engine);
}

static const NwRtTrack *find_preview_track(const NwAudioEngine *engine,
                                            const NwRtProject *project) {
    if (!project) return NULL;
    const uint64_t id = atomic_load_explicit(&engine->preview_track_id,
                                             memory_order_relaxed);
    if (id == 0) return NULL;
    for (uint32_t i = 0; i < project->track_count && i < NW_AUDIO_MAX_TRACKS; ++i) {
        if (project->tracks[i].id == id) return &project->tracks[i];
    }
    return NULL;
}

static const NwRtClip *find_preview_clip(const NwAudioEngine *engine,
                                         const NwRtTrack *track) {
    if (!track) return NULL;
    const uint64_t id = atomic_load_explicit(&engine->preview_clip_id,
                                             memory_order_relaxed);
    if (id == 0) return NULL;
    for (uint32_t i = 0; i < track->clip_count; ++i) {
        if (track->clips[i].id == id && track->clips[i].kind == NW_RT_CLIP_MIDI) {
            return &track->clips[i];
        }
    }
    return NULL;
}

static void render_preview_segment(NwAudioEngine *engine,
                                   const NwRtProject *project,
                                   const NwRtTrack *track,
                                   const NwRtClip *clip, int64_t range_start,
                                   uint32_t frames, uint32_t out_offset,
                                   uint32_t event_offset, bool panic,
                                   float *left, float *right) {
    const uint32_t rate = effective_rate(engine, project);
    const double tempo = effective_tempo(engine, project);
    const uint32_t absolute_offset = event_offset + out_offset;

    memset(engine->preview_l, 0, sizeof(float) * frames);
    memset(engine->preview_r, 0, sizeof(float) * frames);

    NwMidiBatch events;
    nw_midi_batch_clear(&events);
    if (panic) nw_midi_emit_panic(&events, absolute_offset);
    NwMidiClipView view;
    view.start_sample = 0;
    view.offset_samples = 0;
    view.active_length = clip->active_length;
    view.midi = clip->midi;
    nw_midi_collect(&view, range_start, frames, tempo, rate,
                    &engine->preview_held, absolute_offset, &events);
    nw_midi_batch_sort(&events);

    if (track->fx.process) {
        NwMidiBatch fx_events;
        nw_midi_batch_clear(&fx_events);
        for (uint32_t i = 0; i < events.count; ++i) {
            uint32_t local = events.events[i].frame >= absolute_offset
                                 ? events.events[i].frame - absolute_offset
                                 : 0;
            if (local >= frames) local = frames - 1;
            nw_midi_batch_add(&fx_events, local, events.events[i].status,
                              events.events[i].pitch,
                              events.events[i].velocity,
                              events.events[i].order);
        }
        nw_midi_batch_sort(&fx_events);
        track->fx.process(track->fx.runtime, engine->preview_l,
                          engine->preview_r, frames, fx_events.events,
                          fx_events.count);
    }

    float volume = track->volume;
    float vol_l = track->vol_l;
    float vol_r = track->vol_r;
    bool muted = false;
    bool solo = false;
    apply_mix_override(engine, track, &volume, &vol_l, &vol_r, &muted, &solo);
    /* Preview intentionally ignores mute/solo, matching the original editor. */
    for (uint32_t f = 0; f < frames; ++f) {
        left[out_offset + f] += engine->preview_l[f] * volume * vol_l;
        right[out_offset + f] += engine->preview_r[f] * volume * vol_r;
    }
}

static void render_preview(NwAudioEngine *engine, const NwRtProject *project,
                           uint32_t frames, uint32_t event_offset,
                           float *left, float *right) {
    const NwRtTrack *track = find_preview_track(engine, project);
    const NwRtClip *clip = find_preview_clip(engine, track);
    if (!track || !clip || clip->active_length <= 0) {
        atomic_store_explicit(&engine->preview_frame, 0, memory_order_relaxed);
        return;
    }

    const int64_t length = clip->active_length;
    int64_t frame = atomic_load_explicit(&engine->preview_frame,
                                         memory_order_relaxed);
    if (frame < 0 || frame >= length) frame = 0;

    uint32_t done = 0;
    while (done < frames) {
        if (frame >= length) {
            frame = 0;
            nw_midi_held_reset(&engine->preview_held);
            engine->preview_panic_pending = true;
        }
        const int64_t remaining = length - frame;
        uint32_t segment = frames - done;
        if ((int64_t)segment > remaining) segment = (uint32_t)remaining;
        const bool panic = engine->preview_panic_pending;
        engine->preview_panic_pending = false;
        render_preview_segment(engine, project, track, clip, frame, segment,
                               done, event_offset, panic, left, right);
        frame += segment;
        done += segment;
    }
    atomic_store_explicit(&engine->preview_frame, frame, memory_order_relaxed);

    if (project && project->master_fx.process) {
        project->master_fx.process(project->master_fx.runtime, left, right,
                                   frames, NULL, 0);
    }
    const float master = effective_master(engine, project);
    for (uint32_t f = 0; f < frames; ++f) {
        left[f] *= master;
        right[f] *= master;
    }
}

static void render_impl(NwAudioEngine *engine, float *left, float *right,
                        uint32_t frames, uint32_t event_offset);
static void render_audition(NwAudioEngine *engine, const NwRtProject *project,
                            uint32_t frames, uint32_t event_offset,
                            float *left, float *right);

void nw_audio_render(NwAudioEngine *engine, float *left, float *right,
                     uint32_t frames) {
    if (!engine) return;

    /* Fixed scratch arrays keep the callback allocation-free. Extremely large
     * buffers are handled as a sequence of bounded chunks. Event frames stay
     * relative to the original callback via event_offset. */
    if (left && right && frames > NW_AUDIO_MAX_RENDER_FRAMES) {
        uint32_t offset = 0;
        while (offset < frames) {
            const uint32_t chunk =
                frames - offset > NW_AUDIO_MAX_RENDER_FRAMES
                    ? NW_AUDIO_MAX_RENDER_FRAMES
                    : frames - offset;
            render_impl(engine, left + offset, right + offset, chunk, offset);
            offset += chunk;
        }
        return;
    }

    render_impl(engine, left, right, frames, 0);
}

static void render_impl(NwAudioEngine *engine, float *left, float *right,
                        uint32_t frames, uint32_t event_offset) {
    process_commands(engine);

    const NwRtProject *project = current_project(engine);
    const uint32_t rate = effective_rate(engine, project);
    const uint64_t rendered_generation =
        project ? project->generation : atomic_load_explicit(
                                            &engine->completed_generation,
                                            memory_order_relaxed);

    if (left && right && frames > 0) {
        memset(left, 0, sizeof(float) * frames);
        memset(right, 0, sizeof(float) * frames);
        memset(engine->metronome_l, 0, sizeof(float) * frames);
        memset(engine->metronome_r, 0, sizeof(float) * frames);
    }

    const bool preview_active =
        atomic_load_explicit(&engine->preview_active, memory_order_relaxed) != 0;
    const bool monitoring =
        !preview_active && project && left && right && frames > 0;
    if (monitoring) {
        render_monitor_inputs(engine, project, frames,
                              engine->monitor_l, engine->monitor_r);
    }

    /* Panic even while stopped: a flush/seek command must clear held notes in
     * the sink immediately instead of lingering until the next play. */
    if (engine->midi_reset_pending) {
        nw_midi_batch_clear(&engine->batch);
        panic_and_dispatch(engine, event_offset);
        engine->midi_reset_pending = false;
    }

    /* Stopping preview leaves render_preview() unused, so its queued panic
     * would otherwise never reach the sink. Emit it here without touching the
     * transport's held voices. */
    if (!preview_active && engine->preview_panic_pending) {
        NwMidiBatch batch;
        nw_midi_batch_clear(&batch);
        nw_midi_emit_panic(&batch, event_offset);
        nw_midi_batch_sort(&batch);
        engine->preview_panic_pending = false;
    }

    const bool playing =
        atomic_load_explicit(&engine->playing, memory_order_relaxed) != 0;
    float peak_l = 0.0f;
    float peak_r = 0.0f;

    /* Preview replaces transport playback for the duration of the editor
     * session. It never touches is_playing or the transport clock. */
    if (preview_active && project && left && right && frames > 0) {
        render_preview(engine, project, frames, event_offset, left, right);
    } else if (playing && project && left && right && frames > 0) {
        uint64_t position =
            atomic_load_explicit(&engine->transport_frame, memory_order_relaxed);
        uint32_t done = 0;

        while (done < frames) {
            uint32_t segment = frames - done;
            bool wrapped = false;
            int64_t loop_left = 0;
            int64_t loop_right = 0;

            if (project->loop_enabled &&
                project->loop_right_seconds > project->loop_left_seconds) {
                loop_left = seconds_to_frames(project->loop_left_seconds, rate);
                loop_right = seconds_to_frames(project->loop_right_seconds, rate);
                if (position >= (uint64_t)loop_right) {
                    position = (uint64_t)loop_left;
                    resync_metronome_at(engine, project, loop_left);
                    nw_midi_batch_clear(&engine->batch);
                    panic_and_dispatch(engine, done + event_offset);
                }
                if (loop_right > loop_left &&
                    position + segment > (uint64_t)loop_right) {
                    segment = (uint32_t)((uint64_t)loop_right - position);
                    wrapped = true;
                }
            }

            if (segment > 0) {
                const int64_t segment_start = (int64_t)position;
                render_range(engine, project, segment_start, segment,
                             done, event_offset, left, right);
                render_metronome_range(engine, project, segment_start, segment,
                                       done, engine->metronome_l,
                                       engine->metronome_r);
                position += segment;
                done += segment;
            }

            if (wrapped) {
                position = (uint64_t)loop_left;
                resync_metronome_at(engine, project, loop_left);
                nw_midi_batch_clear(&engine->batch);
                const uint32_t local = done < frames ? done : frames - 1;
                panic_and_dispatch(engine, local + event_offset);
            }
        }

        atomic_store_explicit(&engine->transport_frame, position,
                              memory_order_relaxed);
    }

    if (monitoring) {
        for (uint32_t f = 0; f < frames; ++f) {
            left[f] += engine->monitor_l[f];
            right[f] += engine->monitor_r[f];
        }
    }

    /* Capture the clean mix; the metronome is a monitoring aid and must not be
     * printed into armed track recordings. */
    capture_audio(engine, project, left, right, frames);

    /* Measure the audible mix before adding the metronome. The click must be
     * heard, but it must not drive the master meter or clip indicators. */
    if (left && right && frames > 0) {
        for (uint32_t f = 0; f < frames; ++f) {
            const float l = fabsf(left[f]);
            const float r = fabsf(right[f]);
            if (l > peak_l) peak_l = l;
            if (r > peak_r) peak_r = r;
        }
    }
    store_peak_max(&engine->ui_peak_l, peak_l);
    store_peak_max(&engine->ui_peak_r, peak_r);

    /* Audition is a monitoring aid like the metronome: not captured, not
     * metered, and mixed in after the normal bus processing. */
    render_audition(engine, project, frames, event_offset, left, right);

    if (left && right && frames > 0) {
        for (uint32_t f = 0; f < frames; ++f) {
            left[f] += engine->metronome_l[f];
            right[f] += engine->metronome_r[f];
        }
    }

    atomic_store_explicit(&engine->completed_generation, rendered_generation,
                          memory_order_release);
    publish_status(engine, project, peak_l, peak_r);
}

static const NwRtTrack *find_audition_track(const NwAudioEngine *engine,
                                            const NwRtProject *project) {
    if (!project) return NULL;
    const uint64_t id = atomic_load_explicit(&engine->audition_track_id,
                                             memory_order_relaxed);
    if (id == 0) return NULL;
    for (uint32_t i = 0; i < project->track_count && i < NW_AUDIO_MAX_TRACKS; ++i) {
        if (project->tracks[i].id == id) return &project->tracks[i];
    }
    return NULL;
}

/* A single fixed-length piano-key audition. It is mixed in after the normal
 * bus processing, so transport, preview, capture and metering are untouched;
 * its note-off is scheduled in the same batch when the note fits one buffer. */
static void render_audition(NwAudioEngine *engine, const NwRtProject *project,
                            uint32_t frames, uint32_t event_offset,
                            float *left, float *right) {
    const int64_t remaining = engine->audition_frames_left;
    if (remaining <= 0 || !project || !left || !right || frames == 0) return;
    const uint32_t count = frames < (uint32_t)remaining
                               ? frames : (uint32_t)remaining;

    memset(engine->audition_l, 0, sizeof(float) * count);
    memset(engine->audition_r, 0, sizeof(float) * count);

    NwMidiBatch events;
    nw_midi_batch_clear(&events);
    if (engine->audition_release_pending) {
        /* Order 2 sorts before a note-on at the same frame, so retriggering
         * the same pitch cannot cancel its own note-on. */
        nw_midi_batch_add(&events, event_offset, 0x80,
                          engine->audition_release_pitch, 0,
                          NW_MIDI_ORDER_PANIC_OFF);
        engine->audition_release_pending = false;
    }
    if (!engine->audition_note_on_sent) {
        nw_midi_batch_add(&events, event_offset, 0x90,
                          engine->audition_pitch,
                          engine->audition_velocity,
                          NW_MIDI_ORDER_NOTE_ON);
    }
    if (remaining <= (int64_t)frames) {
        nw_midi_batch_add(&events,
                          event_offset + (uint32_t)remaining - 1,
                          0x80, engine->audition_pitch, 0,
                          NW_MIDI_ORDER_NOTE_OFF);
    }
    nw_midi_batch_sort(&events);

    const NwRtTrack *track = find_audition_track(engine, project);
    /* The FX chain must run on every buffer of the one-shot, not just on
     * buffers containing MIDI events; otherwise the voice stops after the
     * first block and the sudden silence is heard as a cut. */
    if (track && track->fx.process) {
        NwMidiBatch fx_events;
        nw_midi_batch_clear(&fx_events);
        for (uint32_t i = 0; i < events.count; ++i) {
            uint32_t local = events.events[i].frame >= event_offset
                                 ? events.events[i].frame - event_offset
                                 : 0;
            if (local >= count) local = count - 1;
            nw_midi_batch_add(&fx_events, local, events.events[i].status,
                              events.events[i].pitch,
                              events.events[i].velocity,
                              events.events[i].order);
        }
        nw_midi_batch_sort(&fx_events);
        track->fx.process(track->fx.runtime, engine->audition_l,
                          engine->audition_r, count, fx_events.events,
                          fx_events.count);
    }

    /* A bare note-off can stop the synth mid-waveform and click. Ramp the
     * final 20 ms to zero before mixing. The fade can span several render
     * buffers, so its position is derived from the frames still remaining. */
    const uint32_t fade_frames =
        (uint32_t)effective_rate(engine, project) * 20u / 1000u;
    if (fade_frames > 0) {
        const int64_t fade_offset = remaining - (int64_t)fade_frames;
        if (fade_offset < (int64_t)count) {
            const uint32_t fade_start =
                fade_offset > 0 ? (uint32_t)fade_offset : 0u;
            for (uint32_t f = fade_start; f < count; ++f) {
                const float t = (float)((int64_t)f - fade_offset + 1) /
                                (float)fade_frames;
                const float gain = 0.5f * (1.0f + cosf(acosf(-1.0f) * t));
                engine->audition_l[f] *= gain;
                engine->audition_r[f] *= gain;
            }
        }
    }

    if (track) {
        float volume = track->volume;
        float vol_l = track->vol_l;
        float vol_r = track->vol_r;
        bool muted = false;
        bool solo = false;
        apply_mix_override(engine, track, &volume, &vol_l, &vol_r, &muted,
                           &solo);
        /* An explicit key audition ignores mute/solo, like clip preview. */
        const float master = effective_master(engine, project);
        for (uint32_t f = 0; f < count; ++f) {
            left[f] += engine->audition_l[f] * volume * vol_l * master;
            right[f] += engine->audition_r[f] * volume * vol_r * master;
        }
    }

    engine->audition_note_on_sent = true;
    engine->audition_frames_left = remaining - (int64_t)count;
}

#ifdef NW_HAVE_JACK
static int jack_process_callback(jack_nframes_t nframes, void *arg) {
    NwAudioEngine *engine = (NwAudioEngine *)arg;
    float *left = jack_port_get_buffer(engine->jack_ports[0], nframes);
    float *right = jack_port_get_buffer(engine->jack_ports[1], nframes);
    nw_audio_render(engine, left, right, nframes);
    return 0;
}

static int jack_sample_rate_callback(jack_nframes_t rate, void *arg) {
    NwAudioEngine *engine = (NwAudioEngine *)arg;
    atomic_store_explicit(&engine->sample_rate, rate, memory_order_relaxed);
    return 0;
}

static void start_jack(NwAudioEngine *engine) {
    engine->jack_client =
        jack_client_open("neowave", JackNoStartServer, NULL);
    if (!engine->jack_client) return;

    jack_set_process_callback(engine->jack_client, jack_process_callback,
                              engine);
    jack_set_sample_rate_callback(engine->jack_client,
                                  jack_sample_rate_callback, engine);
    atomic_store_explicit(&engine->sample_rate,
                          jack_get_sample_rate(engine->jack_client),
                          memory_order_relaxed);

    engine->jack_ports[0] =
        jack_port_register(engine->jack_client, "out_left",
                           JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
    engine->jack_ports[1] =
        jack_port_register(engine->jack_client, "out_right",
                           JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
    if (!engine->jack_ports[0] || !engine->jack_ports[1]) {
        jack_client_close(engine->jack_client);
        engine->jack_client = NULL;
        return;
    }

    if (jack_activate(engine->jack_client) != 0) {
        jack_client_close(engine->jack_client);
        engine->jack_client = NULL;
        return;
    }

    jack_connect(engine->jack_client,
                 jack_port_name(engine->jack_ports[0]), "system:playback_1");
    jack_connect(engine->jack_client,
                 jack_port_name(engine->jack_ports[1]), "system:playback_2");
    engine->using_jack = true;
}
#endif

static NwAudioEngine *create_engine(bool allow_jack) {
    NwAudioEngine *engine = calloc(1, sizeof(*engine));
    if (!engine) return NULL;

    atomic_init(&engine->current_project, 0);
    atomic_init(&engine->completed_generation, 0);
    atomic_init(&engine->status_seq, 0);
    atomic_init(&engine->command_head, 0);
    atomic_init(&engine->command_tail, 0);
    atomic_init(&engine->playing, 0);
    atomic_init(&engine->transport_frame, 0);
    atomic_init(&engine->sample_rate, 48000);
    atomic_init(&engine->tempo, 110.0);
    atomic_init(&engine->time_signature_numerator, 4);
    atomic_init(&engine->time_signature_denominator, 4);
    atomic_init(&engine->master_override, 1.0f);
    atomic_init(&engine->master_override_valid, 0);
    atomic_init(&engine->preview_active, 0);
    atomic_init(&engine->preview_track_id, 0);
    atomic_init(&engine->preview_clip_id, 0);
    atomic_init(&engine->preview_frame, 0);
    atomic_init(&engine->audition_track_id, 0);
    atomic_init(&engine->recording, 0);
    atomic_init(&engine->ui_peak_l, 0.0f);
    atomic_init(&engine->ui_peak_r, 0.0f);
    atomic_init(&engine->metronome_enabled, 0);
    atomic_init(&engine->metronome_pending, 0);
    engine->metronome_active = NULL;
    engine->metronome_set_count = 0;
    engine->metronome_next_beat = 0;
    engine->status_generation = 0;

#ifdef NW_HAVE_JACK
    if (allow_jack) start_jack(engine);
#else
    (void)allow_jack;
#endif

    return engine;
}

NwAudioEngine *nw_audio_create(void) {
    return create_engine(true);
}

NwAudioEngine *nw_audio_create_offline(void) {
    return create_engine(false);
}

void nw_audio_destroy(NwAudioEngine *engine) {
    if (!engine) return;
#ifdef NW_HAVE_JACK
    if (engine->jack_client) {
        jack_deactivate(engine->jack_client);
        jack_client_close(engine->jack_client);
    }
#endif
    const uintptr_t pending = atomic_exchange_explicit(
        &engine->metronome_pending, 0, memory_order_acq_rel);
    free_metronome_samples((NwMetronomeSamples *)(uintptr_t)pending);
    free_metronome_samples((NwMetronomeSamples *)engine->metronome_active);
    for (uint32_t i = 0; i < engine->metronome_set_count; ++i) {
        free_metronome_samples(engine->metronome_sets[i]);
    }
    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        free(engine->capture_slots[i].left);
        free(engine->capture_slots[i].right);
    }
    free(engine);
}

bool nw_audio_using_jack(const NwAudioEngine *engine) {
    return engine ? engine->using_jack : false;
}

uint32_t nw_audio_sample_rate(const NwAudioEngine *engine) {
    return engine ? effective_rate(engine, current_project(engine)) : 0u;
}

void nw_audio_set_sample_rate(NwAudioEngine *engine, uint32_t rate) {
    if (!engine || rate == 0) return;
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_SET_SAMPLE_RATE;
    command.payload.sample_rate.rate = rate;
    nw_audio_enqueue_command(engine, &command);
}

bool nw_audio_enqueue_command(NwAudioEngine *engine,
                              const NwAudioCommand *command) {
    if (!engine || !command) return false;

    const uint32_t head = atomic_load_explicit(&engine->command_head,
                                               memory_order_acquire);
    const uint32_t tail = atomic_load_explicit(&engine->command_tail,
                                               memory_order_relaxed);
    if (tail - head >= NW_AUDIO_COMMAND_CAPACITY) return false;

    engine->commands[tail % NW_AUDIO_COMMAND_CAPACITY] = *command;
    atomic_store_explicit(&engine->command_tail, tail + 1,
                          memory_order_release);
    return true;
}

bool nw_audio_publish_project_snapshot(NwAudioEngine *engine,
                                       const NwRtProject *project) {
    if (!engine) return false;
    atomic_store_explicit(&engine->current_project, (uintptr_t)project,
                          memory_order_release);
    if (project) {
        atomic_store_explicit(&engine->tempo, project->tempo,
                              memory_order_relaxed);
        atomic_store_explicit(&engine->time_signature_numerator,
                              project->time_signature_numerator,
                              memory_order_relaxed);
        atomic_store_explicit(&engine->time_signature_denominator,
                              project->time_signature_denominator,
                              memory_order_relaxed);
    }
    return true;
}

uint64_t nw_audio_completed_generation(const NwAudioEngine *engine) {
    return engine ? atomic_load_explicit(&engine->completed_generation,
                                         memory_order_acquire)
                  : 0;
}

bool nw_audio_snapshot(const NwAudioEngine *engine, NwAudioSnapshot *out) {
    if (!engine || !out) return false;

    uint64_t before = 0;
    uint64_t after = 0;
    do {
        before = atomic_load_explicit(&engine->status_seq,
                                      memory_order_acquire);
        if (before & 1u) continue;
        *out = engine->status;
        after = atomic_load_explicit(&engine->status_seq,
                                     memory_order_acquire);
    } while (before != after || (after & 1u));
    return true;
}

bool nw_audio_set_metronome_samples(NwAudioEngine *engine,
                                    const float *tick, uint32_t tick_frames,
                                    const float *tock, uint32_t tock_frames,
                                    uint32_t sample_rate) {
    if (!engine || sample_rate == 0 ||
        (!tick && tick_frames != 0) || (!tock && tock_frames != 0)) {
        return false;
    }
    if (atomic_load_explicit(&engine->metronome_pending,
                             memory_order_acquire) != 0) {
        return false;
    }

    NwMetronomeSamples *samples =
        (NwMetronomeSamples *)calloc(1, sizeof(*samples));
    if (!samples) return false;
    if (tick_frames) {
        samples->tick =
            (float *)malloc((size_t)tick_frames * sizeof(float));
        if (!samples->tick) {
            free_metronome_samples(samples);
            return false;
        }
        memcpy(samples->tick, tick, (size_t)tick_frames * sizeof(float));
    }
    if (tock_frames) {
        samples->tock =
            (float *)malloc((size_t)tock_frames * sizeof(float));
        if (!samples->tock) {
            free_metronome_samples(samples);
            return false;
        }
        memcpy(samples->tock, tock, (size_t)tock_frames * sizeof(float));
    }
    samples->tick_frames = tick_frames;
    samples->tock_frames = tock_frames;
    samples->sample_rate = sample_rate;

    uintptr_t expected = 0;
    if (!atomic_compare_exchange_strong_explicit(
            &engine->metronome_pending, &expected, (uintptr_t)samples,
            memory_order_release, memory_order_relaxed)) {
        free_metronome_samples(samples);
        return false;
    }
    return true;
}

void nw_audio_set_metronome(NwAudioEngine *engine, bool enabled) {
    if (!engine) return;
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_SET_METRONOME;
    command.payload.metronome.enabled = enabled;
    nw_audio_enqueue_command(engine, &command);
}

bool nw_audio_metronome(const NwAudioEngine *engine) {
    if (!engine) return false;
    return atomic_load_explicit(&engine->metronome_enabled,
                                memory_order_relaxed) != 0;
}

void nw_audio_set_playing(NwAudioEngine *engine, int playing) {
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_SET_PLAYING;
    command.payload.transport.playing = playing ? true : false;
    nw_audio_enqueue_command(engine, &command);
}

int nw_audio_playing(const NwAudioEngine *engine) {
    if (!engine) return 0;
    return atomic_load_explicit(&engine->playing, memory_order_relaxed);
}

void nw_audio_reset(NwAudioEngine *engine) {
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_RESET_TRANSPORT;
    nw_audio_enqueue_command(engine, &command);
}

void nw_audio_set_time(NwAudioEngine *engine, double seconds) {
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_SET_TRANSPORT_TIME;
    command.payload.transport.time = seconds > 0.0 ? seconds : 0.0;
    nw_audio_enqueue_command(engine, &command);
}

void nw_audio_flush_voices(NwAudioEngine *engine) {
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_FLUSH_VOICES;
    nw_audio_enqueue_command(engine, &command);
}

void nw_audio_set_midi_preview(NwAudioEngine *engine, bool active,
                               uint64_t track_id, uint64_t clip_id,
                               int start_tick) {
    if (!engine) return;
    if (!active) {
        track_id = 0;
        clip_id = 0;
        start_tick = 0;
    }
    if (start_tick < 0) start_tick = 0;

    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_SET_MIDI_PREVIEW;
    command.payload.preview.active = active;
    command.payload.preview.track_id = track_id;
    command.payload.preview.clip_id = clip_id;
    command.payload.preview.start_tick = start_tick;
    nw_audio_enqueue_command(engine, &command);
}

void nw_audio_seek_midi_preview(NwAudioEngine *engine, int start_tick) {
    if (!engine) return;
    if (start_tick < 0) start_tick = 0;
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_SEEK_MIDI_PREVIEW;
    command.payload.preview.start_tick = start_tick;
    nw_audio_enqueue_command(engine, &command);
}

bool nw_audio_preview_active(const NwAudioEngine *engine) {
    if (!engine) return false;
    return atomic_load_explicit(&engine->preview_active, memory_order_relaxed) != 0;
}

int nw_audio_preview_tick(const NwAudioEngine *engine) {
    if (!engine) return 0;
    const int64_t frame = atomic_load_explicit(&engine->preview_frame,
                                               memory_order_relaxed);
    return preview_frames_to_tick(engine, current_project(engine), frame);
}

void nw_audio_audition_note(NwAudioEngine *engine, uint64_t track_id,
                            int pitch, int velocity) {
    if (!engine) return;
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_AUDITION_NOTE;
    command.target_id = track_id;
    command.payload.audition.pitch = pitch;
    command.payload.audition.velocity = velocity;
    nw_audio_enqueue_command(engine, &command);
}

bool nw_audio_prepare_capture(NwAudioEngine *engine, const uint64_t *track_ids,
                              uint32_t count) {
    if (!engine || (!track_ids && count != 0)) return false;
    if (count > NW_AUDIO_MAX_TRACKS) return false;

    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t id = track_ids[i];
        if (id == 0) return false;
        NwCaptureSlot *slot = find_capture_slot(engine, id);
        if (!slot) {
            for (uint32_t s = 0; s < NW_AUDIO_MAX_TRACKS; ++s) {
                if (engine->capture_slots[s].track_id == 0) {
                    slot = &engine->capture_slots[s];
                    break;
                }
            }
        }
        if (!slot) return false;

        if (!slot->left) {
            slot->left = (float *)calloc(NW_AUDIO_CAPTURE_FRAMES,
                                         sizeof(float));
        }
        if (!slot->right) {
            slot->right = (float *)calloc(NW_AUDIO_CAPTURE_FRAMES,
                                          sizeof(float));
        }
        if (!slot->left || !slot->right) return false;

        slot->track_id = id;
        atomic_store_explicit(&slot->write_frame, 0, memory_order_relaxed);
        atomic_store_explicit(&slot->read_frame, 0, memory_order_release);
    }
    return true;
}

uint32_t nw_audio_read_capture(NwAudioEngine *engine, uint64_t track_id,
                               float *left, float *right, uint32_t frames) {
    if (!engine || frames == 0 || (!left && !right)) return 0;
    NwCaptureSlot *slot = find_capture_slot(engine, track_id);
    if (!slot || !slot->left || !slot->right) return 0;

    const uint64_t write = atomic_load_explicit(&slot->write_frame,
                                                memory_order_acquire);
    const uint64_t read = atomic_load_explicit(&slot->read_frame,
                                               memory_order_relaxed);
    uint64_t available = write - read;
    if (available > NW_AUDIO_CAPTURE_FRAMES) {
        available = NW_AUDIO_CAPTURE_FRAMES;
    }
    if (available > frames) available = frames;
    if (available == 0) return 0;

    for (uint64_t i = 0; i < available; ++i) {
        const uint64_t index = (read + i) % NW_AUDIO_CAPTURE_FRAMES;
        if (left) left[i] = slot->left[index];
        if (right) right[i] = slot->right[index];
    }
    atomic_store_explicit(&slot->read_frame, read + available,
                          memory_order_release);
    return (uint32_t)available;
}

void nw_audio_set_recording(NwAudioEngine *engine, int recording) {
    if (!engine) return;
    NwAudioCommand command = {0};
    command.kind = NW_AUDIO_CMD_SET_RECORDING;
    command.payload.record.recording = recording ? true : false;
    nw_audio_enqueue_command(engine, &command);
}

bool nw_audio_recording(const NwAudioEngine *engine) {
    if (!engine) return false;
    return atomic_load_explicit(&engine->recording, memory_order_acquire) != 0;
}

#ifdef NW_HAVE_JACK
static uint32_t find_input_slot(NwAudioEngine *engine, uint64_t track_id,
                                bool create) {
    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        if (atomic_load_explicit(&engine->input_track_ids[i],
                                 memory_order_relaxed) == track_id) {
            return i;
        }
    }
    if (!create) return NW_AUDIO_MAX_TRACKS;

    for (uint32_t i = 0; i < NW_AUDIO_MAX_TRACKS; ++i) {
        uint64_t expected = 0;
        if (atomic_compare_exchange_strong_explicit(
                &engine->input_track_ids[i], &expected, track_id,
                memory_order_release, memory_order_relaxed)) {
            return i;
        }
    }
    return NW_AUDIO_MAX_TRACKS;
}
#endif

void nw_audio_refresh_input_ports(NwAudioEngine *engine) {
    if (!engine) return;
#ifdef NW_HAVE_JACK
    engine->input_port_count = 0;
    if (!engine->using_jack || !engine->jack_client) return;

    const char **ports = jack_get_ports(engine->jack_client, NULL, NULL,
                                        JackPortIsOutput);
    if (!ports) return;
    const char *client_name = jack_get_client_name(engine->jack_client);
    const size_t client_len = client_name ? strlen(client_name) : 0;

    for (uint32_t i = 0; ports[i] != NULL &&
         engine->input_port_count < NW_AUDIO_MAX_JACK_INPUTS; ++i) {
        jack_port_t *port = jack_port_by_name(engine->jack_client, ports[i]);
        if (!port || !(jack_port_flags(port) & JackPortIsOutput)) continue;
        const char *name = jack_port_name(port);
        if (!name || !*name) continue;
        if (client_len && strncmp(name, client_name, client_len) == 0 &&
            name[client_len] == ':') {
            continue;
        }

        bool duplicate = false;
        for (uint32_t p = 0; p < engine->input_port_count; ++p) {
            if (strcmp(engine->input_port_names[p], name) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;

        strncpy(engine->input_port_names[engine->input_port_count], name,
                NW_AUDIO_JACK_PORT_NAME_LEN - 1);
        engine->input_port_names[engine->input_port_count]
                                [NW_AUDIO_JACK_PORT_NAME_LEN - 1] = '\0';
        ++engine->input_port_count;
    }
    jack_free(ports);
#endif
}

uint32_t nw_audio_input_port_count(const NwAudioEngine *engine) {
#ifdef NW_HAVE_JACK
    return engine ? engine->input_port_count : 0u;
#else
    (void)engine;
    return 0u;
#endif
}

const char *nw_audio_input_port_name(const NwAudioEngine *engine,
                                     uint32_t index) {
#ifdef NW_HAVE_JACK
    if (!engine || index >= engine->input_port_count) return NULL;
    return engine->input_port_names[index];
#else
    (void)engine;
    (void)index;
    return NULL;
#endif
}

bool nw_audio_set_track_input(NwAudioEngine *engine, uint64_t track_id,
                              const char *source_port_name) {
    if (!engine || track_id == 0) return false;
#ifdef NW_HAVE_JACK
    if (!engine->using_jack || !engine->jack_client) return true;

    const uint32_t index = find_input_slot(engine, track_id, true);
    if (index >= NW_AUDIO_MAX_TRACKS) return false;

    jack_port_t *port = (jack_port_t *)(uintptr_t)atomic_load_explicit(
        &engine->input_ports[index], memory_order_acquire);
    if (!port) {
        char name[64];
        snprintf(name, sizeof(name), "in_%llu",
                 (unsigned long long)track_id);
        port = jack_port_register(engine->jack_client, name,
                                  JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0);
        if (!port) return false;
        atomic_store_explicit(&engine->input_ports[index], (uintptr_t)port,
                              memory_order_release);
    }

    jack_port_disconnect(engine->jack_client, port);
    if (!source_port_name || !*source_port_name ||
        strcmp(source_port_name, "<Select Input>") == 0) {
        return true;
    }

    jack_port_t *source = jack_port_by_name(engine->jack_client,
                                            source_port_name);
    if (!source) return false;
    if (jack_connect(engine->jack_client, source_port_name,
                     jack_port_name(port)) != 0) {
        return false;
    }
#else
    (void)track_id;
    (void)source_port_name;
#endif
    return true;
}

void nw_audio_update(NwAudioEngine *engine, double dt) {
    if (!engine || engine->using_jack) return;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.1) dt = 0.1;

    const uint32_t rate = effective_rate(engine, current_project(engine));
    const double total = dt * (double)rate + engine->manual_frame_remainder;
    uint64_t frames = (uint64_t)total;
    engine->manual_frame_remainder = total - (double)frames;
    if (frames > NW_AUDIO_MAX_RENDER_FRAMES) {
        frames = NW_AUDIO_MAX_RENDER_FRAMES;
        engine->manual_frame_remainder = 0.0;
    }

    nw_audio_render(engine, engine->manual_left, engine->manual_right,
                    (uint32_t)frames);
}

double nw_audio_time(const NwAudioEngine *engine) {
    NwAudioSnapshot snapshot;
    if (!nw_audio_snapshot(engine, &snapshot)) return 0.0;
    return snapshot.transport_time;
}

void nw_audio_meters(const NwAudioEngine *engine, float *left, float *right) {
    if (!engine) {
        if (left) *left = 0.0f;
        if (right) *right = 0.0f;
        return;
    }
    /* Consume the accumulated peak. Reading only the latest snapshot can miss
     * a short transient in the blocks between two UI frames. */
    if (left) {
        *left = atomic_exchange_explicit(&engine->ui_peak_l, 0.0f,
                                         memory_order_relaxed);
    }
    if (right) {
        *right = atomic_exchange_explicit(&engine->ui_peak_r, 0.0f,
                                          memory_order_relaxed);
    }
}
