#ifndef NW_AUDIO_MIDI_CORE_H
#define NW_AUDIO_MIDI_CORE_H

#include <stdbool.h>
#include <stdint.h>

#include "audio/rt_snapshot.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fixed-capacity, allocation-free MIDI event collection for the audio thread.
 * The same batch type is used by transport playback, editor preview, and
 * offline bounce so their note/held/panic semantics stay identical. */
#define NW_MIDI_BATCH_CAPACITY 1024u

/* Sort priority within one frame. Panic must precede any note-ons generated in
 * the same block; real note-ons precede real note-offs. */
typedef enum NwMidiOrder {
    NW_MIDI_ORDER_PANIC_CC_NOTES = 0,
    NW_MIDI_ORDER_PANIC_CC_SOUNDS = 1,
    NW_MIDI_ORDER_PANIC_OFF = 2,
    NW_MIDI_ORDER_NOTE_ON = 3,
    NW_MIDI_ORDER_NOTE_OFF = 4,
} NwMidiOrder;

typedef struct NwMidiEvent {
    uint32_t frame;
    uint8_t status;
    uint8_t pitch;
    uint8_t velocity;
    uint8_t order;
} NwMidiEvent;

typedef struct NwMidiBatch {
    NwMidiEvent events[NW_MIDI_BATCH_CAPACITY];
    uint32_t count;
} NwMidiBatch;

/* Overlapping voices per pitch, persisted across audio blocks. */
typedef struct NwMidiHeld {
    uint16_t counts[128];
} NwMidiHeld;

/* A view over the immutable MIDI portion of a clip snapshot. */
typedef struct NwMidiClipView {
    int64_t start_sample;
    int64_t offset_samples;
    int64_t active_length;
    NwRtMidiSnapshot midi;
} NwMidiClipView;

void nw_midi_batch_clear(NwMidiBatch *batch);
bool nw_midi_batch_add(NwMidiBatch *batch, uint32_t frame, uint8_t status,
                       uint8_t pitch, uint8_t velocity, uint8_t order);
void nw_midi_batch_sort(NwMidiBatch *batch);

void nw_midi_held_reset(NwMidiHeld *held);
void nw_midi_emit_panic(NwMidiBatch *batch, uint32_t frame);

/* Collect note on/off transitions for [range_start, range_start + frames) at
 * the runtime sample rate. frame_offset shifts events within the callback. */
void nw_midi_collect(const NwMidiClipView *clip, int64_t range_start,
                     uint32_t frames, double tempo, uint32_t rate,
                     NwMidiHeld *held, uint32_t frame_offset,
                     NwMidiBatch *batch);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif
