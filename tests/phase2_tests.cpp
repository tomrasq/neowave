#include "audio/engine.h"
#include "audio/project_bridge.h"
#include "audio/protocol.h"
#include "io/project_io.h"
#include "model/project.h"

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
    clip.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    clip.audio_left.assign(frames, value);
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

} // namespace

int main() {
    test_transport_and_snapshot();
    test_audio_clip_mixing();
    test_loop_wrap();
    test_midi_events();
    test_loaded_project_publish();
    test_paused_flush_dispatches_panic();

    std::cout << "phase2 checks: " << g_checks << ", failures: " << g_failures
              << '\n';
    return g_failures == 0 ? 0 : 1;
}
