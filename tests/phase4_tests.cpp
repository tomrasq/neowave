#include "audio/engine.h"
#include "audio/midi_core.h"
#include "audio/midi_bounce.h"
#include "audio/project_bridge.h"
#include "audio/protocol.h"
#include "editor/editor.h"
#include "io/project_io.h"
#include "model/project.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using namespace nw;

namespace {

int g_failures = 0;
int g_checks = 0;

void report_failure(const char *file, int line, const std::string &message) {
    std::cerr << "FAIL " << file << ':' << line << ": " << message << '\n';
    ++g_failures;
}

#define CHECK(condition)                                                            \
    do {                                                                            \
        ++g_checks;                                                                 \
        if (!(condition)) {                                                         \
            report_failure(__FILE__, __LINE__, #condition);                         \
        }                                                                           \
    } while (0)

#define CHECK_EQ(actual, expected)                                                  \
    do {                                                                            \
        ++g_checks;                                                                 \
        const long long a_ = static_cast<long long>(actual);                        \
        const long long e_ = static_cast<long long>(expected);                      \
        if (a_ != e_) {                                                             \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " == " + #expected +              \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

#define CHECK_NEAR(actual, expected, tolerance)                                      \
    do {                                                                            \
        ++g_checks;                                                                 \
        const double a_ = static_cast<double>(actual);                              \
        const double e_ = static_cast<double>(expected);                            \
        const double t_ = static_cast<double>(tolerance);                           \
        if (std::fabs(a_ - e_) > t_) {                                              \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " ~= " + #expected);              \
        }                                                                           \
    } while (0)

struct CapturedEvent {
    uint32_t frame;
    uint8_t status;
    uint8_t pitch;
    uint8_t velocity;
};

struct MidiCapture {
    std::vector<CapturedEvent> events;
};

void capture_midi(void *user, uint32_t frame, uint8_t status, uint8_t pitch,
                  uint8_t velocity) {
    static_cast<MidiCapture *>(user)->events.push_back(
        {frame, status, pitch, velocity});
}

/* Starting playback queues a panic. A zero-frame render consumes it without
 * advancing the transport, so captures contain only the notes under test. */
void start_playback(NwAudioEngine *engine) {
    nw_audio_set_playing(engine, 1);
    nw_audio_render(engine, nullptr, nullptr, 0);
}

NwRtMidiNote midi_note(int start_tick, int length_tick, int pitch,
                       int velocity = 100) {
    NwRtMidiNote note{};
    note.start_tick = start_tick;
    note.length_tick = length_tick;
    note.pitch = pitch;
    note.velocity = velocity;
    return note;
}

NwMidiClipView clip_view(const std::vector<NwRtMidiNote> &notes,
                         int64_t start_sample, int64_t active_length,
                         int64_t offset_samples = 0) {
    NwMidiClipView view{};
    view.start_sample = start_sample;
    view.offset_samples = offset_samples;
    view.active_length = active_length;
    view.midi.notes = notes.empty() ? nullptr : notes.data();
    view.midi.note_count = static_cast<uint32_t>(notes.size());
    return view;
}

std::vector<CapturedEvent> direct_collect(
    const std::vector<NwRtMidiNote> &notes, int64_t range_start,
    uint32_t frames, double tempo, uint32_t rate, NwMidiHeld *held) {
    const NwMidiClipView view = clip_view(notes, 0, 96000);
    NwMidiBatch batch{};
    nw_midi_collect(&view, range_start, frames, tempo, rate, held, 0, &batch);
    nw_midi_batch_sort(&batch);
    std::vector<CapturedEvent> result;
    for (uint32_t i = 0; i < batch.count; ++i) {
        const NwMidiEvent &event = batch.events[i];
        result.push_back({event.frame, event.status, event.pitch,
                          event.velocity});
    }
    return result;
}

int count_status(const std::vector<CapturedEvent> &events, uint8_t status) {
    int count = 0;
    for (const CapturedEvent &event : events) {
        if (event.status == status) ++count;
    }
    return count;
}

int find_event(const std::vector<CapturedEvent> &events, uint8_t status,
               uint8_t pitch) {
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].status == status && events[i].pitch == pitch) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

ProjectModel basic_project(double tempo = 120.0) {
    ProjectModel project;
    project.tempo = tempo;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;

    TrackModel track;
    track.id = project.allocate_id();
    project.tracks.push_back(track);
    return project;
}

ClipModel make_midi_clip(ProjectModel *project, double start_time,
                         double duration,
                         const std::vector<MidiNote> &notes) {
    ClipModel clip;
    clip.id = project->allocate_id();
    clip.kind = ClipKind::Midi;
    clip.start_time = start_time;
    clip.duration = duration;
    clip.active_length = seconds_to_samples(duration, DEFAULT_SAMPLE_RATE);
    clip.length_ticks = seconds_to_ticks(duration, project->tempo);
    clip.notes = notes;
    return clip;
}

void test_runtime_rate_timing() {
    /* At 44.1 kHz a 240-tick note at 120 BPM lasts 5513 samples, not 6000. */
    NwMidiHeld held{};
    const std::vector<NwRtMidiNote> notes = {midi_note(0, 240, 60)};
    const std::vector<CapturedEvent> events =
        direct_collect(notes, 0, 8192, 120.0, 44100, &held);

    CHECK_EQ(events.size(), 2);
    if (events.size() == 2) {
        CHECK_EQ(events[0].frame, 0);
        CHECK_EQ(events[0].status, 0x90);
        CHECK_EQ(events[1].frame, 5513);
        CHECK_EQ(events[1].status, 0x80);
    }

    NwMidiHeld held_48{};
    const std::vector<CapturedEvent> events_48 =
        direct_collect(notes, 0, 8192, 120.0, 48000, &held_48);
    CHECK_EQ(events_48.size(), 2);
    if (events_48.size() == 2) CHECK_EQ(events_48[1].frame, 6000);
}

void test_held_notes_across_blocks() {
    NwMidiHeld held{};
    const std::vector<NwRtMidiNote> notes = {midi_note(0, 960, 60)};

    const std::vector<CapturedEvent> first =
        direct_collect(notes, 0, 8192, 120.0, 48000, &held);
    CHECK_EQ(first.size(), 1);
    if (!first.empty()) CHECK_EQ(first[0].status, 0x90);

    const std::vector<CapturedEvent> second =
        direct_collect(notes, 8192, 8192, 120.0, 48000, &held);
    CHECK(second.empty());

    const std::vector<CapturedEvent> third =
        direct_collect(notes, 16384, 8192, 120.0, 48000, &held);
    CHECK_EQ(third.size(), 1);
    if (!third.empty()) {
        CHECK_EQ(third[0].status, 0x80);
        CHECK_EQ(third[0].frame, 7616);
    }
}

void test_overlapping_pitch() {
    /* Note B starts while A is still held and ends first. Only one note-off is
     * emitted, when the last voice on pitch 60 finishes. */
    const std::vector<NwRtMidiNote> notes = {
        midi_note(0, 1440, 60), /* 0 .. 36000 */
        midi_note(480, 480, 60) /* 12000 .. 24000 */
    };
    NwMidiHeld held{};
    const std::vector<CapturedEvent> events =
        direct_collect(notes, 0, 48000, 120.0, 48000, &held);

    CHECK_EQ(count_status(events, 0x90), 2);
    CHECK_EQ(count_status(events, 0x80), 1);
    if (count_status(events, 0x80) == 1) {
        const int off = find_event(events, 0x80, 60);
        CHECK(off >= 0);
        if (off >= 0) CHECK_EQ(events[off].frame, 36000);
    }
}

void test_panic_batch() {
    NwMidiBatch batch{};
    nw_midi_emit_panic(&batch, 7);
    CHECK_EQ(batch.count, 130);
    nw_midi_batch_sort(&batch);

    CHECK_EQ(batch.events[0].status, 0xb0);
    CHECK_EQ(batch.events[0].pitch, 123);
    CHECK_EQ(batch.events[0].frame, 7);
    CHECK_EQ(batch.events[1].status, 0xb0);
    CHECK_EQ(batch.events[1].pitch, 120);
    for (uint32_t i = 0; i < 128; ++i) {
        const NwMidiEvent &event = batch.events[2 + i];
        CHECK_EQ(event.status, 0x80);
        CHECK_EQ(event.pitch, i);
        CHECK_EQ(event.velocity, 0);
        CHECK_EQ(event.frame, 7);
    }
}

void test_engine_rate_command_and_bridge() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    nw_audio_set_sample_rate(engine, 44100);
    float silent[8] = {0};
    nw_audio_render(engine, silent, silent, 8);
    CHECK_EQ(nw_audio_sample_rate(engine), 44100);

    NwAudioSnapshot status{};
    CHECK(nw_audio_snapshot(engine, &status));
    CHECK_EQ(status.sample_rate, 44100);

    AudioBridge bridge(engine);
    ProjectModel project = basic_project();
    project.tracks[0].clips.push_back(make_midi_clip(
        &project, 1.0, 0.5, {MidiNote{0, 240, 60, 100}}));
    CHECK(bridge.publish(project));

    start_playback(engine);
    MidiCapture capture;
    nw_audio_set_midi_sink(engine, capture_midi, &capture);

    std::vector<float> left(50000, 0.0f);
    std::vector<float> right(50000, 0.0f);
    nw_audio_render(engine, left.data(), right.data(), 50000);

    CHECK_EQ(capture.events.size(), 2);
    if (capture.events.size() == 2) {
        /* Clip begins at 1.0s -> frame 44100; note ends 5513 frames later. */
        CHECK_EQ(capture.events[0].frame, 44100);
        CHECK_EQ(capture.events[0].status, 0x90);
        CHECK_EQ(capture.events[1].frame, 49613);
        CHECK_EQ(capture.events[1].status, 0x80);
    }

    nw_audio_set_midi_sink(engine, nullptr, nullptr);
    bridge.unpublish();
    nw_audio_destroy(engine);
}

void test_loop_wrap_no_stuck_notes() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    AudioBridge bridge(engine);
    ProjectModel project = basic_project();
    project.loop.enabled = true;
    project.loop.left = 0.0;
    project.loop.right = 0.25; /* 12000 frames at 48 kHz */
    project.tracks[0].clips.push_back(make_midi_clip(
        &project, 0.0, 1.0, {MidiNote{0, 1920, 60, 100}}));
    CHECK(bridge.publish(project));

    start_playback(engine);
    MidiCapture capture;
    nw_audio_set_midi_sink(engine, capture_midi, &capture);

    std::vector<float> left(20000, 0.0f);
    std::vector<float> right(20000, 0.0f);
    nw_audio_render(engine, left.data(), right.data(), 11000);
    CHECK_EQ(count_status(capture.events, 0x90), 1);
    CHECK_EQ(count_status(capture.events, 0x80), 0);

    /* This block reaches the loop point after 1000 frames. The panic emitted
     * then must be ordered before the retriggered note-on at the same frame. */
    const std::size_t before = capture.events.size();
    nw_audio_render(engine, left.data(), right.data(), 2000);
    const std::vector<CapturedEvent> tail(capture.events.begin() + before,
                                          capture.events.end());

    CHECK_EQ(tail.size(), 131);
    if (tail.size() >= 131) {
        CHECK_EQ(tail[0].status, 0xb0);
        CHECK_EQ(tail[0].pitch, 123);
        const int off = find_event(tail, 0x80, 60);
        const int on = find_event(tail, 0x90, 60);
        CHECK(off >= 0);
        CHECK(on >= 0);
        if (off >= 0 && on >= 0) {
            CHECK(off < on);
            CHECK_EQ(tail[on].frame, 1000);
        }
    }

    nw_audio_set_midi_sink(engine, nullptr, nullptr);
    bridge.unpublish();
    nw_audio_destroy(engine);
}

void test_midi_test_project_through_lv2() {
    const char *override_path = std::getenv("NW_MIDI_TEST_PROJECT");
    const std::string path = override_path
                                 ? override_path
                                 : "/home/tomrasq/dev/neowave.old/midi-test.nw";
    ProjectModel project;
    std::string error;
    CHECK(load_project(path, &project, &error));
    CHECK_EQ(project.tracks.size(), 1);
    if (project.tracks.empty()) return;
    CHECK_EQ(project.tracks[0].fx_chain.size(), 1);
    if (project.tracks[0].fx_chain.empty()) return;
    CHECK(project.tracks[0].fx_chain[0].enabled);
    CHECK(project.tracks[0].fx_chain[0].plugin_uri ==
          "https://grumpydog.dev/plugins/polysynth");

    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    AudioBridge bridge(engine);
    CHECK(bridge.publish(project, &error));
    if (!error.empty()) std::cerr << "publish: " << error << '\n';

    start_playback(engine);
    MidiCapture capture;
    nw_audio_set_midi_sink(engine, capture_midi, &capture);

    const uint32_t frames = 288000; /* 6 seconds at 48 kHz */
    std::vector<float> left(frames, 0.0f);
    std::vector<float> right(frames, 0.0f);
    nw_audio_render(engine, left.data(), right.data(), frames);

    CHECK_EQ(count_status(capture.events, 0x90), 10);
    CHECK_EQ(count_status(capture.events, 0x80), 10);

    float peak_l = 0.0f;
    float peak_r = 0.0f;
    for (uint32_t f = 0; f < frames; ++f) {
        peak_l = std::max(peak_l, std::fabs(left[f]));
        peak_r = std::max(peak_r, std::fabs(right[f]));
    }
    CHECK(peak_l > 1e-4f);
    CHECK(peak_r > 1e-4f);

    nw_audio_set_midi_sink(engine, nullptr, nullptr);
    bridge.unpublish();
    nw_audio_destroy(engine);
}

void test_loop_wrap_panic_reaches_plugin() {
    ProjectModel project = basic_project();
    project.loop.enabled = true;
    project.loop.left = 0.0;
    project.loop.right = 0.25;
    project.tracks[0].clips.push_back(make_midi_clip(
        &project, 0.0, 2.0, {MidiNote{0, 3840, 60, 100}}));

    FxEntry instrument;
    instrument.id = project.allocate_id();
    instrument.plugin_uri = "https://grumpydog.dev/plugins/polysynth";
    instrument.enabled = true;
    project.tracks[0].fx_chain.push_back(instrument);

    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    AudioBridge bridge(engine);
    CHECK(bridge.publish(project));
    NwFxRuntime *runtime = bridge.fx_runtime(project.tracks[0].id);
    CHECK(runtime != nullptr);
    CHECK(nw_fx_runtime_handles_midi(runtime));
    if (!runtime) {
        bridge.unpublish();
        nw_audio_destroy(engine);
        return;
    }

    start_playback(engine);
    float buffer[11000] = {0};
    nw_audio_render(engine, buffer, buffer, 11000);
    const uint64_t after_start = nw_fx_runtime_event_count(runtime);
    CHECK(after_start >= 130); /* initial panic reached the instrument */

    nw_audio_render(engine, buffer, buffer, 2000);
    const uint64_t after_wrap = nw_fx_runtime_event_count(runtime);
    CHECK(after_wrap - after_start >= 131); /* panic + retrigger at loop point */

    bridge.unpublish();
    nw_audio_destroy(engine);
}

void test_bounce_midi_clip_audio() {
    const char *override_path = std::getenv("NW_MIDI_TEST_PROJECT");
    const std::string path = override_path
                                 ? override_path
                                 : "/home/tomrasq/dev/neowave.old/midi-test.nw";
    ProjectModel project;
    std::string error;
    CHECK(load_project(path, &project, &error));
    CHECK_EQ(project.tracks.size(), 1);
    if (project.tracks.empty() || project.tracks[0].clips.empty()) return;

    const TrackModel &track = project.tracks[0];
    const ClipModel &clip = track.clips[0];
    const MidiBounceResult result =
        bounce_midi_clip(project, track.id, clip.id, 48000);
    CHECK(result.ok);
    if (!result.ok) {
        std::cerr << "bounce: " << result.error << '\n';
        return;
    }
    CHECK_EQ(result.sample_rate, 48000);
    CHECK_EQ(result.left.size(), result.right.size());

    const std::size_t source_frames =
        static_cast<std::size_t>(seconds_to_samples(clip.duration, 48000));
    CHECK(result.left.size() >= source_frames);
    CHECK(result.left.size() < source_frames + 30u * 48000u);

    float peak = 0.0f;
    for (float sample : result.left) peak = std::max(peak, std::fabs(sample));
    for (float sample : result.right) peak = std::max(peak, std::fabs(sample));
    CHECK(peak > 1e-4f);

    /* Silence detection must leave a quiet, not stuck-note, tail. */
    float tail_peak = 0.0f;
    const std::size_t tail = std::min<std::size_t>(4800, result.left.size());
    for (std::size_t i = result.left.size() - tail; i < result.left.size(); ++i) {
        tail_peak = std::max(tail_peak, std::fabs(result.left[i]));
        tail_peak = std::max(tail_peak, std::fabs(result.right[i]));
    }
    CHECK(tail_peak < 1e-4f);
}

void test_bounce_is_undoable_clip_insertion() {
    ProjectModel project = basic_project(120.0);
    ClipModel source = make_midi_clip(
        &project, 1.0, 0.5, {MidiNote{0, 240, 60, 100},
                             MidiNote{480, 240, 64, 100}});
    FxEntry instrument;
    instrument.id = project.allocate_id();
    instrument.plugin_uri = "https://grumpydog.dev/plugins/polysynth";
    instrument.enabled = true;
    project.tracks[0].fx_chain.push_back(instrument);
    project.tracks[0].clips.push_back(source);

    Editor editor(&project);
    CHECK(editor.select_clip(project.tracks[0].id, source.id, false));
    std::string error;
    const EditFlags flags = editor.bounce_selected_midi_clip(48000, &error);
    CHECK(flags & kEditStaticDirty);
    CHECK(flags & kEditPublishAudio);
    CHECK(flags & kEditFlushVoices);
    if (error.empty() == false) std::cerr << "bounce: " << error << '\n';
    CHECK(editor.can_undo());

    CHECK_EQ(project.tracks[0].clips.size(), 2);
    if (project.tracks[0].clips.size() != 2) return;
    const ClipModel &bounced = project.tracks[0].clips[1];
    CHECK_EQ(bounced.id != source.id, true);
    CHECK(bounced.kind == ClipKind::Audio);
    CHECK(bounced.stereo);
    const ClipSource *bounced_source =
        project.find_source_by_id(bounced.source_id);
    CHECK(bounced_source != nullptr);
    if (bounced_source) {
        CHECK_EQ(bounced_source->audio_sample_rate, 48000);
        CHECK_EQ(bounced_source->audio_channels, 2);
        CHECK_EQ(bounced_source->audio_left.size(),
                 bounced_source->audio_right.size());
        CHECK(bounced_source->audio_left.size() > 0);
        CHECK(!bounced_source->peaks.empty());
        CHECK(!bounced_source->peaks_r.empty());
        CHECK_NEAR(bounced.duration,
                   static_cast<double>(bounced_source->audio_left.size()) /
                       48000.0,
                   1e-9);
    }
    CHECK_NEAR(bounced.start_time, source.start_time + source.duration, 1e-9);
    CHECK_EQ(editor.selection().primary_clip_id, bounced.id);

    editor.undo();
    CHECK_EQ(project.tracks[0].clips.size(), 1);
    CHECK_EQ(editor.selection().primary_clip_id, source.id);
    CHECK(editor.can_redo());

    editor.redo();
    CHECK_EQ(project.tracks[0].clips.size(), 2);
    CHECK_EQ(editor.selection().primary_clip_id, bounced.id);
}

void test_sample_rate_republished_to_bridge() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    nw_audio_set_sample_rate(engine, 44100);
    float silent[8] = {0};
    nw_audio_render(engine, silent, silent, 8);

    AudioBridge bridge(engine);
    ProjectModel project = basic_project();
    project.tracks[0].clips.push_back(make_midi_clip(
        &project, 2.0, 1.0, {MidiNote{0, 960, 64, 90}}));
    CHECK(bridge.publish(project));

    NwAudioCommand command{};
    command.kind = NW_AUDIO_CMD_SET_TEMPO;
    command.payload.tempo.tempo = 120.0;
    CHECK(nw_audio_enqueue_command(engine, &command));

    start_playback(engine);
    MidiCapture capture;
    nw_audio_set_midi_sink(engine, capture_midi, &capture);

    std::vector<float> left(140000, 0.0f);
    std::vector<float> right(140000, 0.0f);
    nw_audio_render(engine, left.data(), right.data(), 140000);

    CHECK_EQ(capture.events.size(), 2);
    if (!capture.events.empty()) CHECK_EQ(capture.events[0].frame, 88200);

    nw_audio_set_midi_sink(engine, nullptr, nullptr);
    bridge.unpublish();
    nw_audio_destroy(engine);
}

} // namespace

int main() {
    test_runtime_rate_timing();
    test_held_notes_across_blocks();
    test_overlapping_pitch();
    test_panic_batch();
    test_engine_rate_command_and_bridge();
    test_midi_test_project_through_lv2();
    test_loop_wrap_panic_reaches_plugin();
    test_loop_wrap_no_stuck_notes();
    test_bounce_midi_clip_audio();
    test_bounce_is_undoable_clip_insertion();
    test_sample_rate_republished_to_bridge();

    std::cout << "phase4: " << (g_checks - g_failures) << '/' << g_checks
              << " checks passed\n";
    return g_failures == 0 ? 0 : 1;
}
