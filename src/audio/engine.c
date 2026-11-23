#include "audio/engine.h"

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
#define NW_AUDIO_MAX_MIDI_EVENTS 1024u

typedef struct NwAudioEvent {
    uint32_t frame;
    uint8_t status;
    uint8_t pitch;
    uint8_t velocity;
    uint8_t order;
} NwAudioEvent;

typedef struct NwTrackMixOverride {
    uint64_t id;
    bool valid;
    float volume;
    float vol_l;
    float vol_r;
    bool muted;
    bool solo;
} NwTrackMixOverride;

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
    uint16_t held_counts[NW_AUDIO_MAX_TRACKS][128];
    bool midi_reset_pending;

    NwMidiEventSink midi_sink;
    void *midi_user;

    float track_l[NW_AUDIO_MAX_RENDER_FRAMES];
    float track_r[NW_AUDIO_MAX_RENDER_FRAMES];
    NwAudioEvent events[NW_AUDIO_MAX_MIDI_EVENTS];

    float manual_left[NW_AUDIO_MAX_RENDER_FRAMES];
    float manual_right[NW_AUDIO_MAX_RENDER_FRAMES];
    double manual_frame_remainder;

    bool using_jack;

#ifdef NW_HAVE_JACK
    jack_client_t *jack_client;
    jack_port_t *jack_ports[2];
#endif
};

static const NwRtProject *current_project(const NwAudioEngine *engine) {
    return (const NwRtProject *)(uintptr_t)atomic_load_explicit(
        &engine->current_project, memory_order_acquire);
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

static int64_t ticks_to_samples(int64_t ticks, double tempo, uint32_t rate) {
    if (tempo <= 0.0) return 0;
    const double seconds = (double)ticks * 60.0 /
                           ((double)NW_AUDIO_MIDI_PPQ * tempo);
    return (int64_t)(seconds * (double)rate + 0.5);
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
    memset(engine->held_counts, 0, sizeof(engine->held_counts));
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
            engine->midi_reset_pending = true;
            break;
        case NW_AUDIO_CMD_RESET_TRANSPORT:
            atomic_store_explicit(&engine->transport_frame, 0,
                                  memory_order_relaxed);
            reset_held_voices(engine);
            engine->midi_reset_pending = true;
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
            engine->midi_reset_pending = true;
            break;
        }
        case NW_AUDIO_CMD_SET_TEMPO:
            if (command.payload.tempo.tempo > 0.0) {
                atomic_store_explicit(&engine->tempo,
                                      command.payload.tempo.tempo,
                                      memory_order_relaxed);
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
            break;
        case NW_AUDIO_CMD_PUBLISH_CLIP:
        case NW_AUDIO_CMD_REMOVE_CLIP:
        case NW_AUDIO_CMD_SET_FX_ENABLED:
        case NW_AUDIO_CMD_SET_FX_PORT:
            /* Clip data and FX state are owned by immutable snapshots in this
             * phase; these commands are accepted but intentionally no-ops. */
            break;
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
    engine->status.meter_l = peak_l;
    engine->status.meter_r = peak_r;

    atomic_store_explicit(&engine->status_seq, seq + 2,
                          memory_order_release);
}

static void emit_event(NwAudioEngine *engine, uint32_t frame, uint8_t status,
                       uint8_t pitch, uint8_t velocity, uint8_t order,
                       uint32_t frame_offset, NwAudioEvent *events,
                       uint32_t *count) {
    (void)engine;
    if (*count >= NW_AUDIO_MAX_MIDI_EVENTS) return;
    NwAudioEvent *event = &events[(*count)++];
    uint64_t absolute = (uint64_t)frame + frame_offset;
    if (absolute > UINT32_MAX) absolute = UINT32_MAX;
    event->frame = (uint32_t)absolute;
    event->status = status;
    event->pitch = pitch;
    event->velocity = velocity;
    event->order = order;
}

static void dispatch_events(NwAudioEngine *engine, NwAudioEvent *events,
                            uint32_t count) {
    if (!engine->midi_sink) return;

    for (uint32_t i = 1; i < count; ++i) {
        const NwAudioEvent value = events[i];
        int32_t j = (int32_t)i - 1;
        while (j >= 0) {
            const NwAudioEvent previous = events[(uint32_t)j];
            const bool after = previous.frame > value.frame ||
                               (previous.frame == value.frame &&
                                previous.order > value.order) ||
                               (previous.frame == value.frame &&
                                previous.order == value.order &&
                                previous.pitch > value.pitch);
            if (!after) break;
            events[(uint32_t)(j + 1)] = previous;
            --j;
        }
        events[(uint32_t)(j + 1)] = value;
    }

    for (uint32_t i = 0; i < count; ++i) {
        engine->midi_sink(engine->midi_user, events[i].frame,
                          events[i].status, events[i].pitch,
                          events[i].velocity);
    }
}

static void emit_panic(NwAudioEngine *engine, uint32_t frame,
                       uint32_t frame_offset, NwAudioEvent *events,
                       uint32_t *count) {
    emit_event(engine, frame, 0xb0, 123, 0, 2, frame_offset, events, count);
    emit_event(engine, frame, 0xb0, 120, 0, 2, frame_offset, events, count);
    for (uint16_t pitch = 0; pitch < 128; ++pitch) {
        emit_event(engine, frame, 0x80, (uint8_t)pitch, 0, 1,
                   frame_offset, events, count);
    }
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
                                uint32_t frame_offset, NwAudioEvent *events,
                                uint32_t *count) {
    const int64_t block_end = range_start + frames;
    const int64_t clip_start = clip->start_sample;
    const int64_t clip_end = clip_start + clip->active_length;
    uint16_t *held = engine->held_counts[track_index];

    for (uint32_t i = 0; i < clip->note_count; ++i) {
        const NwRtMidiNote *note = &clip->notes[i];
        if (note->pitch < 0 || note->pitch > 127) continue;

        int64_t on = clip_start +
                     ticks_to_samples(note->start_tick, tempo, rate) -
                     clip->offset_samples;
        int64_t off = on + ticks_to_samples(note->length_tick, tempo, rate);
        if (on < clip_start) on = clip_start;
        if (off > clip_end) off = clip_end;
        if (off <= on) continue;
        if (off <= range_start || on >= block_end) continue;

        const uint8_t pitch = (uint8_t)note->pitch;
        const uint8_t velocity = note->velocity > 0 && note->velocity <= 127
                                     ? (uint8_t)note->velocity
                                     : 100;

        if (on >= range_start && on < block_end) {
            uint32_t frame = (uint32_t)(on - range_start);
            if (frame >= frames) frame = frames - 1;
            emit_event(engine, frame, 0x90, pitch, velocity, 0,
                       frame_offset, events, count);
            if (held[pitch] < UINT16_MAX) ++held[pitch];
        } else if (held[pitch] == 0) {
            emit_event(engine, 0, 0x90, pitch, velocity, 0,
                       frame_offset, events, count);
            held[pitch] = 1;
        }

        if (off > range_start && off <= block_end) {
            uint32_t frame = (uint32_t)(off - range_start);
            if (frame >= frames) frame = frames - 1;
            emit_event(engine, frame, 0x80, pitch, 0, 1,
                       frame_offset, events, count);
            if (held[pitch] > 0) --held[pitch];
        }
    }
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
                         uint32_t frame_offset, float *left, float *right) {
    const uint32_t rate = effective_rate(engine, project);
    const double tempo = effective_tempo(engine, project);
    const bool any_solo = any_solo_active(engine, project);
    uint32_t event_count = 0;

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

        memset(engine->track_l, 0, sizeof(float) * frames);
        memset(engine->track_r, 0, sizeof(float) * frames);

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
                                    tempo, rate, frame_offset,
                                    engine->events, &event_count);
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

        for (uint32_t f = 0; f < frames; ++f) {
            left[f + frame_offset] += engine->track_l[f] * volume * vol_l;
            right[f + frame_offset] += engine->track_r[f] * volume * vol_r;
        }
    }

    const float master = effective_master(engine, project);
    for (uint32_t f = 0; f < frames; ++f) {
        left[f + frame_offset] *= master;
        right[f + frame_offset] *= master;
    }

    dispatch_events(engine, engine->events, event_count);
}

void nw_audio_render(NwAudioEngine *engine, float *left, float *right,
                     uint32_t frames) {
    if (!engine) return;

    /* Fixed scratch arrays keep the callback allocation-free. Extremely large
     * buffers are handled as a sequence of bounded chunks. */
    if (left && right && frames > NW_AUDIO_MAX_RENDER_FRAMES) {
        uint32_t offset = 0;
        while (offset < frames) {
            const uint32_t chunk =
                frames - offset > NW_AUDIO_MAX_RENDER_FRAMES
                    ? NW_AUDIO_MAX_RENDER_FRAMES
                    : frames - offset;
            nw_audio_render(engine, left + offset, right + offset, chunk);
            offset += chunk;
        }
        return;
    }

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
    }

    /* Panic even while stopped: a flush/seek command must clear held notes in
     * the sink immediately instead of lingering until the next play. */
    if (engine->midi_reset_pending) {
        uint32_t panic_count = 0;
        emit_panic(engine, 0, 0, engine->events, &panic_count);
        dispatch_events(engine, engine->events, panic_count);
        reset_held_voices(engine);
        engine->midi_reset_pending = false;
    }

    const bool playing =
        atomic_load_explicit(&engine->playing, memory_order_relaxed) != 0;
    float peak_l = 0.0f;
    float peak_r = 0.0f;

    if (playing && project && left && right && frames > 0) {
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
                    uint32_t panic_count = 0;
                    emit_panic(engine, done, 0, engine->events, &panic_count);
                    dispatch_events(engine, engine->events, panic_count);
                    reset_held_voices(engine);
                }
                if (loop_right > loop_left &&
                    position + segment > (uint64_t)loop_right) {
                    segment = (uint32_t)((uint64_t)loop_right - position);
                    wrapped = true;
                }
            }

            if (segment > 0) {
                render_range(engine, project, (int64_t)position, segment,
                             done, left, right);
                position += segment;
                done += segment;
            }

            if (wrapped) {
                position = (uint64_t)loop_left;
                uint32_t panic_count = 0;
                emit_panic(engine, done < frames ? done : frames - 1, 0,
                           engine->events, &panic_count);
                dispatch_events(engine, engine->events, panic_count);
                reset_held_voices(engine);
            }
        }

        atomic_store_explicit(&engine->transport_frame, position,
                              memory_order_relaxed);

        for (uint32_t f = 0; f < frames; ++f) {
            const float l = fabsf(left[f]);
            const float r = fabsf(right[f]);
            if (l > peak_l) peak_l = l;
            if (r > peak_r) peak_r = r;
        }
    }

    atomic_store_explicit(&engine->completed_generation, rendered_generation,
                          memory_order_release);
    publish_status(engine, project, peak_l, peak_r);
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

static NwAudioEngine *create_engine(bool allow_jack, bool warn_on_fallback) {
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
    engine->status_generation = 0;

#ifdef NW_HAVE_JACK
    if (allow_jack) start_jack(engine);
#else
    (void)allow_jack;
#endif

    if (!engine->using_jack && warn_on_fallback) {
        fprintf(stderr, "JACK unavailable; using manual render backend\n");
    }
    return engine;
}

NwAudioEngine *nw_audio_create(void) {
    return create_engine(true, true);
}

NwAudioEngine *nw_audio_create_offline(void) {
    return create_engine(false, false);
}

void nw_audio_destroy(NwAudioEngine *engine) {
    if (!engine) return;
#ifdef NW_HAVE_JACK
    if (engine->jack_client) {
        jack_deactivate(engine->jack_client);
        jack_client_close(engine->jack_client);
    }
#endif
    free(engine);
}

bool nw_audio_using_jack(const NwAudioEngine *engine) {
    return engine ? engine->using_jack : false;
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

void nw_audio_set_midi_sink(NwAudioEngine *engine, NwMidiEventSink sink,
                            void *user) {
    if (!engine) return;
    engine->midi_sink = sink;
    engine->midi_user = user;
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
    NwAudioSnapshot snapshot;
    if (!nw_audio_snapshot(engine, &snapshot)) {
        if (left) *left = 0.0f;
        if (right) *right = 0.0f;
        return;
    }
    if (left) *left = snapshot.meter_l;
    if (right) *right = snapshot.meter_r;
}
