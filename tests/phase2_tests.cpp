#include "audio/engine.h"
#include "audio/project_bridge.h"
#include "audio/protocol.h"
#include "io/project_io.h"
#include "model/project.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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

#define CHECK_NEAR(actual, expected, epsilon)                                       \
    do {                                                                            \
        ++g_checks;                                                                 \
        const double a_ = static_cast<double>(actual);                              \
        const double e_ = static_cast<double>(expected);                            \
        if (!(std::fabs(a_ - e_) <= (epsilon))) {                                   \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " == " + #expected +             \
                               " (got " + std::to_string(a_) + ")");                \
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
    MidiCapture *capture = static_cast<MidiCapture *>(user);
    capture->events.push_back({frame, status, pitch, velocity});
}

NwAudioCommand make_command(NwAudioCommandKind kind, uint64_t sequence,
                            uint64_t target_id = 0) {
    NwAudioCommand command{};
    command.kind = kind;
    command.sequence = sequence;
    command.target_id = target_id;
    return command;
}

ProjectModel basic_project() {
    ProjectModel project;
    project.tempo = 120.0;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;

    TrackModel track;
    track.id = project.allocate_id();
    project.tracks.push_back(track);
    return project;
}

ClipModel make_audio_clip(ProjectModel *project, std::size_t frames,
                          float value) {
    ClipModel clip;
    clip.id = project->allocate_id();
    clip.kind = ClipKind::Audio;
    clip.start_time = 0.0;
    clip.offset = 0.0;
    clip.duration = static_cast<double>(frames) / DEFAULT_SAMPLE_RATE;
    clip.active_length = static_cast<std::int64_t>(frames);

    ClipSource source;
    source.wav_file = "synthetic.wav";
    source.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    source.audio_channels = 1;
    source.audio_left.assign(frames, value);
    generate_peaks(source.audio_left, &source.peaks);
    clip.source_id = project->add_clip_source(source)->id;
    return clip;
}

void test_transport_and_snapshot() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    AudioBridge bridge(engine);
    ProjectModel project = basic_project();
    CHECK(bridge.publish(project));

    NwAudioCommand command = make_command(NW_AUDIO_CMD_SET_PLAYING, 10000);
    command.payload.transport.playing = true;
    CHECK(nw_audio_enqueue_command(engine, &command));

    float left[256] = {0};
    float right[256] = {0};
    nw_audio_render(engine, left, right, 256);
    CHECK(nw_audio_playing(engine) == 1);
    CHECK_NEAR(nw_audio_time(engine), 256.0 / 48000.0, 1e-9);

    NwAudioSnapshot snapshot{};
    CHECK(nw_audio_snapshot(engine, &snapshot));
    CHECK(snapshot.generation > 0);
    CHECK(snapshot.sample_rate == 48000);
    CHECK_NEAR(snapshot.tempo, 120.0, 1e-9);
    CHECK(snapshot.playing);

    command = make_command(NW_AUDIO_CMD_RESET_TRANSPORT, 10001);
    CHECK(nw_audio_enqueue_command(engine, &command));
    nw_audio_render(engine, left, right, 0);
    CHECK_NEAR(nw_audio_time(engine), 0.0, 1e-9);

    nw_audio_render(engine, left, right, 256);
    CHECK_NEAR(nw_audio_time(engine), 256.0 / 48000.0, 1e-9);

    nw_audio_set_time(engine, 1.5);
    nw_audio_render(engine, left, right, 0);
    CHECK_NEAR(nw_audio_time(engine), 1.5, 1e-9);
    CHECK(nw_audio_playing(engine) == 1);

    nw_audio_flush_voices(engine);
    nw_audio_render(engine, left, right, 0);
    CHECK_NEAR(nw_audio_time(engine), 1.5, 1e-9);

    nw_audio_set_time(engine, -2.0);
    nw_audio_render(engine, left, right, 0);
    CHECK_NEAR(nw_audio_time(engine), 0.0, 1e-9);

    command = make_command(NW_AUDIO_CMD_SET_PLAYING, 10002);
    command.payload.transport.playing = false;
    CHECK(nw_audio_enqueue_command(engine, &command));
    nw_audio_render(engine, left, right, 256);
    CHECK(nw_audio_playing(engine) == 0);

    CHECK(nw_audio_using_jack(engine) == false);
    bridge.reclaim();
    bridge.detach();
    nw_audio_destroy(engine);
}

void test_audio_clip_mixing() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    AudioBridge bridge(engine);
    ProjectModel project = basic_project();
    project.tracks[0].clips.push_back(make_audio_clip(&project, 1000, 0.5f));
    CHECK(bridge.publish(project));

    NwAudioCommand command = make_command(NW_AUDIO_CMD_SET_PLAYING, 20000);
    command.payload.transport.playing = true;
    CHECK(nw_audio_enqueue_command(engine, &command));
    command = make_command(NW_AUDIO_CMD_SET_MASTER_VOLUME, 20001);
    command.payload.master.volume = 0.5f;
    CHECK(nw_audio_enqueue_command(engine, &command));

    std::vector<float> left(1000);
    std::vector<float> right(1000);
    nw_audio_render(engine, left.data(), right.data(), 1000);

    CHECK_NEAR(left[500], 0.25f, 1e-5f);
    CHECK_NEAR(right[500], 0.25f, 1e-5f);
    CHECK(left[0] < 0.02f);
    CHECK(right[0] < 0.02f);
    CHECK(left[999] < left[500]);

    command = make_command(NW_AUDIO_CMD_SET_TRACK_MIX, 20002,
                           project.tracks[0].id);
    command.payload.track_mix.volume = 1.0f;
    command.payload.track_mix.vol_l = 1.0f;
    command.payload.track_mix.vol_r = 1.0f;
    command.payload.track_mix.muted = true;
    command.payload.track_mix.solo = false;
    CHECK(nw_audio_enqueue_command(engine, &command));
    command = make_command(NW_AUDIO_CMD_RESET_TRANSPORT, 20003);
    CHECK(nw_audio_enqueue_command(engine, &command));
    std::fill(left.begin(), left.end(), 0.0f);
    std::fill(right.begin(), right.end(), 0.0f);
    nw_audio_render(engine, left.data(), right.data(), 1000);
    CHECK_NEAR(left[500], 0.0f, 1e-6f);
    CHECK_NEAR(right[500], 0.0f, 1e-6f);

    bridge.detach();
    nw_audio_destroy(engine);
}

void test_loop_wrap() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    AudioBridge bridge(engine);
    ProjectModel project = basic_project();
    project.loop.enabled = true;
    project.loop.left = 0.0;
    project.loop.right = 240.0 / DEFAULT_SAMPLE_RATE;
    project.tracks[0].clips.push_back(make_audio_clip(&project, 1000, 0.5f));
    CHECK(bridge.publish(project));

    NwAudioCommand command = make_command(NW_AUDIO_CMD_SET_PLAYING, 30000);
    command.payload.transport.playing = true;
    CHECK(nw_audio_enqueue_command(engine, &command));

    std::vector<float> left(480);
    std::vector<float> right(480);
    nw_audio_render(engine, left.data(), right.data(), 480);

    CHECK_NEAR(left[0], left[240], 1e-6f);
    CHECK_NEAR(left[100], left[340], 1e-6f);
    CHECK_NEAR(right[0], right[240], 1e-6f);
    CHECK_NEAR(nw_audio_time(engine), 240.0 / DEFAULT_SAMPLE_RATE, 1e-9);

    bridge.detach();
    nw_audio_destroy(engine);
}

void test_midi_events() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    MidiCapture capture;
    nw_audio_set_midi_sink(engine, capture_midi, &capture);

    AudioBridge bridge(engine);
    ProjectModel project = basic_project();

    ClipModel clip;
    clip.id = project.allocate_id();
    clip.kind = ClipKind::Midi;
    clip.start_time = 0.0;
    clip.offset = 0.0;
    clip.duration = 1.0;
    clip.active_length = DEFAULT_SAMPLE_RATE;
    clip.length_ticks = NW_MIDI_PPQ * 2;
    clip.notes.push_back(MidiNote{0, 240, 60, 100});
    project.tracks[0].clips.push_back(clip);
    CHECK(bridge.publish(project));

    NwAudioCommand command = make_command(NW_AUDIO_CMD_SET_PLAYING, 40000);
    command.payload.transport.playing = true;
    CHECK(nw_audio_enqueue_command(engine, &command));

    std::vector<float> left(7000);
    std::vector<float> right(7000);
    nw_audio_render(engine, left.data(), right.data(), 7000);

    bool found_on = false;
    bool found_off = false;
    for (const CapturedEvent &event : capture.events) {
        if (event.status == 0x90 && event.pitch == 60 && event.frame == 0) {
            found_on = true;
            CHECK(event.velocity == 100);
        }
        if (event.status == 0x80 && event.pitch == 60 &&
            event.frame == 6000) {
            found_off = true;
        }
    }
    CHECK(found_on);
    CHECK(found_off);

    bridge.detach();
    nw_audio_destroy(engine);
}

void test_loaded_project_publish() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    AudioBridge bridge(engine);
    ProjectModel project;
    std::string error;
    const char *root = std::getenv("NW_OLD_PROJECTS");
    const std::string path = std::string(root ? root : "/home/tomrasq/dev/neowave.old") +
                             "/midi-test.nw";
    CHECK(load_project(path, &project, &error));
    CHECK(bridge.publish(project, &error));

    NwAudioCommand command = make_command(NW_AUDIO_CMD_SET_PLAYING, 50000);
    command.payload.transport.playing = true;
    CHECK(nw_audio_enqueue_command(engine, &command));

    float left[512] = {0};
    float right[512] = {0};
    nw_audio_render(engine, left, right, 512);
    CHECK(nw_audio_completed_generation(engine) == 1);
    bridge.reclaim();

    bridge.detach();
    nw_audio_destroy(engine);
}

void test_paused_flush_dispatches_panic() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    MidiCapture capture;
    nw_audio_set_midi_sink(engine, capture_midi, &capture);

    nw_audio_flush_voices(engine);
    nw_audio_render(engine, nullptr, nullptr, 0);

    bool found_all_notes_off = false;
    bool found_all_sounds_off = false;
    for (const CapturedEvent &event : capture.events) {
        if (event.status == 0xb0 && event.pitch == 123) found_all_notes_off = true;
        if (event.status == 0xb0 && event.pitch == 120) found_all_sounds_off = true;
    }
    CHECK(found_all_notes_off);
    CHECK(found_all_sounds_off);
    CHECK(capture.events.size() >= 130);
    CHECK_NEAR(nw_audio_time(engine), 0.0, 1e-9);

    nw_audio_destroy(engine);
}

void test_metronome_scheduling_and_mix() {
    const uint32_t rate = 48000;
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);

    std::vector<float> tick(64, 0.25f);
    std::vector<float> tock(64, 0.5f);
    CHECK(nw_audio_set_metronome_samples(engine, tick.data(),
                                         static_cast<uint32_t>(tick.size()),
                                         tock.data(),
                                         static_cast<uint32_t>(tock.size()),
                                         rate));
    /* A second publication before the audio thread consumed the first must be
     * rejected rather than replacing the pending buffers underneath it. */
    CHECK(!nw_audio_set_metronome_samples(engine, tick.data(),
                                          static_cast<uint32_t>(tick.size()),
                                          tock.data(),
                                          static_cast<uint32_t>(tock.size()),
                                          rate));

    NwRtProject project{};
    project.generation = 1;
    project.sample_rate = rate;
    project.tempo = 120.0;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;
    project.master_volume = 1.0f;
    CHECK(nw_audio_publish_project_snapshot(engine, &project));

    nw_audio_set_metronome(engine, true);
    nw_audio_set_playing(engine, 1);

    const std::size_t frames = 50000;
    std::vector<float> left(frames, 0.0f);
    std::vector<float> right(frames, 0.0f);
    nw_audio_render(engine, left.data(), right.data(),
                    static_cast<uint32_t>(frames));

    CHECK(nw_audio_metronome(engine));
    int onsets = 0;
    float downbeat_peak = 0.0f;
    float tick_peak = 0.0f;
    for (std::size_t i = 0; i < frames; ++i) {
        const bool active = left[i] != 0.0f;
        if (active && (i == 0 || left[i - 1] == 0.0f)) ++onsets;
        if (i < tock.size()) downbeat_peak = std::max(downbeat_peak, left[i]);
        if (i >= 24000 && i < 24000 + tick.size()) {
            tick_peak = std::max(tick_peak, left[i]);
        }
    }
    CHECK(onsets == 3);
    /* Beat 0 is the bar downbeat (tock); beat 1 is a regular tick. */
    CHECK_NEAR(downbeat_peak, 0.25f, 1e-6);
    CHECK_NEAR(tick_peak, 0.125f, 1e-6);
    CHECK_NEAR(left[0], right[0], 1e-9);
    CHECK_NEAR(left[24000], right[24000], 1e-9);

    nw_audio_set_metronome(engine, false);
    std::fill(left.begin(), left.end(), 0.0f);
    std::fill(right.begin(), right.end(), 0.0f);
    nw_audio_render(engine, left.data(), right.data(),
                    static_cast<uint32_t>(frames));
    for (std::size_t i = 0; i < 64; ++i) CHECK_NEAR(left[i], 0.0f, 1e-9);

    /* 4/2 at 120 BPM is one beat per second: beats at 0, 48000, 96000.
     * Use a longer buffer so all three beats are inside the render. */
    project.time_signature_denominator = 2;
    CHECK(nw_audio_publish_project_snapshot(engine, &project));
    nw_audio_reset(engine);
    nw_audio_set_metronome(engine, true);

    const std::size_t long_frames = 150000;
    std::vector<float> long_left(long_frames, 0.0f);
    std::vector<float> long_right(long_frames, 0.0f);
    nw_audio_render(engine, long_left.data(), long_right.data(),
                    static_cast<uint32_t>(long_frames));
    CHECK(long_left[0] != 0.0f);
    CHECK(long_left[24000] == 0.0f);
    CHECK_NEAR(long_left[48000], 0.125f, 1e-6);
    CHECK_NEAR(long_left[96000], 0.125f, 1e-6);
    CHECK_NEAR(long_left[0], long_right[0], 1e-9);

    nw_audio_destroy(engine);
}

void test_metronome_excluded_from_meters() {
    const uint32_t rate = 48000;
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    std::vector<float> tick(64, 0.5f);
    std::vector<float> tock(64, 0.75f);
    CHECK(nw_audio_set_metronome_samples(engine, tick.data(),
                                         static_cast<uint32_t>(tick.size()),
                                         tock.data(),
                                         static_cast<uint32_t>(tock.size()),
                                         rate));

    NwRtProject project{};
    project.generation = 1;
    project.sample_rate = rate;
    project.tempo = 120.0;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;
    project.master_volume = 1.0f;
    CHECK(nw_audio_publish_project_snapshot(engine, &project));

    nw_audio_set_metronome(engine, true);
    nw_audio_set_playing(engine, 1);

    const std::size_t frames = 50000;
    std::vector<float> left(frames, 0.0f);
    std::vector<float> right(frames, 0.0f);
    nw_audio_render(engine, left.data(), right.data(),
                    static_cast<uint32_t>(frames));
    CHECK(left[0] > 0.0f);

    float meter_l = -1.0f;
    float meter_r = -1.0f;
    nw_audio_meters(engine, &meter_l, &meter_r);
    CHECK_NEAR(meter_l, 0.0f, 1e-6f);
    CHECK_NEAR(meter_r, 0.0f, 1e-6f);

    NwAudioSnapshot snapshot{};
    CHECK(nw_audio_snapshot(engine, &snapshot));
    CHECK_NEAR(snapshot.meter_l, 0.0f, 1e-6f);
    CHECK_NEAR(snapshot.meter_r, 0.0f, 1e-6f);

    nw_audio_destroy(engine);
}

void test_meter_peak_accumulation() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    nw_audio_set_sample_rate(engine, 48000);
    AudioBridge bridge(engine);
    ProjectModel project = basic_project();
    ClipModel clip = make_audio_clip(&project, 600, 0.0f);
    ClipSource *source = project.find_source_by_id(clip.source_id);
    CHECK(source != nullptr);
    if (source) {
        for (std::size_t i = 0; i < source->audio_left.size(); ++i) {
            source->audio_left[i] = i < 200 ? 0.2f : (i < 300 ? 0.9f : 0.1f);
        }
        generate_peaks(source->audio_left, &source->peaks);
    }
    project.tracks[0].clips.push_back(clip);
    CHECK(bridge.publish(project));

    NwAudioCommand command = make_command(NW_AUDIO_CMD_SET_PLAYING, 60000);
    command.payload.transport.playing = true;
    CHECK(nw_audio_enqueue_command(engine, &command));

    std::vector<float> left(200, 0.0f);
    std::vector<float> right(200, 0.0f);
    nw_audio_render(engine, left.data(), right.data(), 200);
    left.assign(100, 0.0f);
    right.assign(100, 0.0f);
    nw_audio_render(engine, left.data(), right.data(), 100);
    nw_audio_render(engine, left.data(), right.data(), 100);

    /* The largest peak across all three blocks survives until the UI consumes
     * it; the snapshot still reports only the most recent block. */
    float meter_l = 0.0f;
    float meter_r = 0.0f;
    nw_audio_meters(engine, &meter_l, &meter_r);
    CHECK_NEAR(meter_l, 0.9f, 1e-5f);
    CHECK_NEAR(meter_r, 0.9f, 1e-5f);

    nw_audio_meters(engine, &meter_l, &meter_r);
    CHECK_NEAR(meter_l, 0.0f, 1e-6f);
    CHECK_NEAR(meter_r, 0.0f, 1e-6f);

    NwAudioSnapshot snapshot{};
    CHECK(nw_audio_snapshot(engine, &snapshot));
    CHECK_NEAR(snapshot.meter_l, 0.1f, 1e-5f);
    CHECK_NEAR(snapshot.meter_r, 0.1f, 1e-5f);

    bridge.detach();
    nw_audio_destroy(engine);
}

void test_master_mono_fx_preserves_pan() {
    for (float pan : {-1.0f, 0.0f, 1.0f}) {
        NwAudioEngine *engine = nw_audio_create_offline();
        CHECK(engine != nullptr);
        if (!engine) return;

        AudioBridge bridge(engine);
        ProjectModel project = basic_project();
        project.tracks[0].pan = pan;
        project.tracks[0].clips.push_back(make_audio_clip(&project, 1000, 1.0f));

        FxEntry eq;
        eq.id = project.allocate_id();
        eq.plugin_uri = "https://grumpydog.dev/plugins/grumpy-equalizer";
        eq.enabled = true;
        project.master.fx_chain.push_back(eq);
        CHECK(bridge.publish(project));

        NwAudioCommand command =
            make_command(NW_AUDIO_CMD_SET_PLAYING, 30000);
        command.payload.transport.playing = true;
        CHECK(nw_audio_enqueue_command(engine, &command));

        std::vector<float> left(1000, 0.0f);
        std::vector<float> right(1000, 0.0f);
        nw_audio_render(engine, left.data(), right.data(), 1000);

        double left_sum = 0.0;
        double right_sum = 0.0;
        for (int i = 200; i < 800; ++i) {
            left_sum += left[static_cast<std::size_t>(i)] *
                        left[static_cast<std::size_t>(i)];
            right_sum += right[static_cast<std::size_t>(i)] *
                         right[static_cast<std::size_t>(i)];
        }
        const double left_rms = std::sqrt(left_sum / 600.0);
        const double right_rms = std::sqrt(right_sum / 600.0);

        if (pan < 0.0f) {
            CHECK(left_rms > 0.1);
            CHECK(right_rms < 1e-5);
        } else if (pan > 0.0f) {
            CHECK(left_rms < 1e-5);
            CHECK(right_rms > 0.1);
        } else {
            CHECK(left_rms > 0.1);
            CHECK(right_rms > 0.1);
        }

        bridge.detach();
        nw_audio_destroy(engine);
    }
}

} // namespace

int main() {
    test_transport_and_snapshot();
    test_audio_clip_mixing();
    test_loop_wrap();
    test_midi_events();
    test_loaded_project_publish();
    test_paused_flush_dispatches_panic();
    test_metronome_scheduling_and_mix();
    test_metronome_excluded_from_meters();
    test_meter_peak_accumulation();
    test_master_mono_fx_preserves_pan();

    std::cout << "phase2 checks: " << g_checks << ", failures: " << g_failures
              << '\n';
    return g_failures == 0 ? 0 : 1;
}
