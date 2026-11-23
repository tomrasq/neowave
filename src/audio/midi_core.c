#include "audio/midi_core.h"

#include <limits.h>
#include <string.h>

#include "audio/protocol.h"

#define NW_MIDI_MAX_TRANSITIONS 512u

typedef struct NwMidiTransition {
    uint32_t frame;
    uint8_t pitch;
    uint8_t velocity;
    uint8_t on;
    uint8_t order;
} NwMidiTransition;

static int64_t ticks_to_samples(int64_t ticks, double tempo, uint32_t rate) {
    if (tempo <= 0.0 || rate == 0) return 0;
    const double seconds =
        (double)ticks * 60.0 / ((double)NW_AUDIO_MIDI_PPQ * tempo);
    return (int64_t)(seconds * (double)rate + 0.5);
}

void nw_midi_batch_clear(NwMidiBatch *batch) {
    if (batch) batch->count = 0;
}

bool nw_midi_batch_add(NwMidiBatch *batch, uint32_t frame, uint8_t status,
                       uint8_t pitch, uint8_t velocity, uint8_t order) {
    if (!batch || batch->count >= NW_MIDI_BATCH_CAPACITY) return false;
    NwMidiEvent *event = &batch->events[batch->count++];
    event->frame = frame;
    event->status = status;
    event->pitch = pitch;
    event->velocity = velocity;
    event->order = order;
    return true;
}

void nw_midi_batch_sort(NwMidiBatch *batch) {
    if (!batch || batch->count < 2) return;
    for (uint32_t i = 1; i < batch->count; ++i) {
        const NwMidiEvent value = batch->events[i];
        int32_t j = (int32_t)i - 1;
        while (j >= 0) {
            const NwMidiEvent previous = batch->events[(uint32_t)j];
            const bool after =
                previous.frame > value.frame ||
                (previous.frame == value.frame && previous.order > value.order) ||
                (previous.frame == value.frame && previous.order == value.order &&
                 previous.pitch > value.pitch);
            if (!after) break;
            batch->events[(uint32_t)(j + 1)] = previous;
            --j;
        }
        batch->events[(uint32_t)(j + 1)] = value;
    }
}

void nw_midi_held_reset(NwMidiHeld *held) {
    if (held) memset(held->counts, 0, sizeof(held->counts));
}

void nw_midi_emit_panic(NwMidiBatch *batch, uint32_t frame) {
    nw_midi_batch_add(batch, frame, 0xb0, 123, 0,
                      NW_MIDI_ORDER_PANIC_CC_NOTES);
    nw_midi_batch_add(batch, frame, 0xb0, 120, 0,
                      NW_MIDI_ORDER_PANIC_CC_SOUNDS);
    for (uint16_t pitch = 0; pitch < 128; ++pitch) {
        nw_midi_batch_add(batch, frame, 0x80, (uint8_t)pitch, 0,
                          NW_MIDI_ORDER_PANIC_OFF);
    }
}

void nw_midi_collect(const NwMidiClipView *clip, int64_t range_start,
                     uint32_t frames, double tempo, uint32_t rate,
                     NwMidiHeld *held, uint32_t frame_offset,
                     NwMidiBatch *batch) {
    if (!clip || !held || !batch || frames == 0 || !clip->midi.notes ||
        clip->midi.note_count == 0) {
        return;
    }

    const int64_t block_end = range_start + (int64_t)frames;
    const int64_t clip_start = clip->start_sample;
    const int64_t clip_end = clip_start + clip->active_length;
    NwMidiTransition transitions[NW_MIDI_MAX_TRANSITIONS];
    uint32_t trans_count = 0;

    for (uint32_t i = 0; i < clip->midi.note_count; ++i) {
        const NwRtMidiNote *note = &clip->midi.notes[i];
        if (note->pitch < 0 || note->pitch > 127) continue;

        int64_t on = clip_start +
                     ticks_to_samples(note->start_tick, tempo, rate) -
                     clip->offset_samples;
        int64_t off = on + ticks_to_samples(note->length_tick, tempo, rate);
        if (on < clip_start) on = clip_start;
        if (off > clip_end) off = clip_end;
        if (off <= on || off <= range_start || on >= block_end) continue;

        const uint8_t pitch = (uint8_t)note->pitch;
        const uint8_t velocity =
            (note->velocity > 0 && note->velocity <= 127)
                ? (uint8_t)note->velocity
                : 100;

        /* A note already ringing from an earlier block is not retriggered. */
        if (on >= range_start || held->counts[pitch] == 0) {
            if (trans_count < NW_MIDI_MAX_TRANSITIONS) {
                uint32_t frame = on < range_start
                                     ? 0
                                     : (uint32_t)(on - range_start);
                if (frame >= frames) frame = frames - 1;
                transitions[trans_count].frame = frame;
                transitions[trans_count].pitch = pitch;
                transitions[trans_count].velocity = velocity;
                transitions[trans_count].on = 1;
                transitions[trans_count].order = NW_MIDI_ORDER_NOTE_ON;
                ++trans_count;
            }
        }

        if (off > range_start && off <= block_end) {
            if (trans_count < NW_MIDI_MAX_TRANSITIONS) {
                uint32_t frame = (uint32_t)(off - range_start);
                if (frame >= frames) frame = frames - 1;
                transitions[trans_count].frame = frame;
                transitions[trans_count].pitch = pitch;
                transitions[trans_count].velocity = 0;
                transitions[trans_count].on = 0;
                transitions[trans_count].order = NW_MIDI_ORDER_NOTE_OFF;
                ++trans_count;
            }
        }
    }

    /* Onsets precede releases at the same frame; both stay frame-ordered. */
    for (uint32_t i = 1; i < trans_count; ++i) {
        const NwMidiTransition value = transitions[i];
        int32_t j = (int32_t)i - 1;
        while (j >= 0) {
            const NwMidiTransition previous = transitions[(uint32_t)j];
            const bool after =
                previous.frame > value.frame ||
                (previous.frame == value.frame && previous.order > value.order) ||
                (previous.frame == value.frame && previous.order == value.order &&
                 previous.pitch > value.pitch);
            if (!after) break;
            transitions[(uint32_t)(j + 1)] = previous;
            --j;
        }
        transitions[(uint32_t)(j + 1)] = value;
    }

    for (uint32_t i = 0; i < trans_count; ++i) {
        const NwMidiTransition *transition = &transitions[i];
        const uint8_t pitch = transition->pitch;
        const uint32_t frame = transition->frame + frame_offset;
        if (transition->on) {
            if (held->counts[pitch] < UINT16_MAX) ++held->counts[pitch];
            nw_midi_batch_add(batch, frame, 0x90, pitch,
                              transition->velocity, transition->order);
        } else if (held->counts[pitch] > 0) {
            --held->counts[pitch];
            if (held->counts[pitch] == 0) {
                nw_midi_batch_add(batch, frame, 0x80, pitch, 0,
                                  transition->order);
            }
        }
    }
}
