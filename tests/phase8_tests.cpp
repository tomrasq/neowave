#include "audio/engine.h"
#include "audio/project_bridge.h"
#include "editor/midi_editor.h"
#include "io/project_io.h"
#include "model/project.h"
#include "ui/ui.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <vector>

using namespace nw;

namespace fs = std::filesystem;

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
        const double a_ = static_cast<double>(actual);                               \
        const double e_ = static_cast<double>(expected);                             \
        const double t_ = static_cast<double>(tolerance);                            \
        if (std::fabs(a_ - e_) > t_) {                                               \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " ~= " + #expected +              \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

struct MidiCapture {
    std::vector<uint8_t> statuses;
    std::vector<uint8_t> pitches;
};

void capture_midi(void *user, uint32_t, uint8_t status, uint8_t pitch,
                  uint8_t) {
    MidiCapture *capture = static_cast<MidiCapture *>(user);
    capture->statuses.push_back(status);
    capture->pitches.push_back(pitch);
}

bool has_note_on(const MidiCapture &capture, uint8_t pitch) {
    for (std::size_t i = 0; i < capture.statuses.size(); ++i) {
        if ((capture.statuses[i] & 0xf0) == 0x90 &&
            capture.pitches[i] == pitch) {
            return true;
        }
    }
    return false;
}

MidiNote make_note(ProjectModel *project, int start, int length, int pitch,
                   int velocity) {
    MidiNote note;
    note.id = project->allocate_id();
    note.start_tick = start;
    note.length_tick = length;
    note.pitch = pitch;
    note.velocity = velocity;
    return note;
}

struct MidiFixture {
    ProjectModel project;
    StableId track_id = kInvalidStableId;
    StableId clip_id = kInvalidStableId;
    StableId note_a = kInvalidStableId;
    StableId note_b = kInvalidStableId;
    MidiEditor editor{&project};

    MidiFixture() {
        project.tempo = 120.0;
        project.time_signature_numerator = 4;
        project.time_signature_denominator = 4;

        TrackModel track;
        track.id = project.allocate_id();
        track.name = "KEYS";

        ClipModel clip;
        clip.id = project.allocate_id();
        clip.kind = ClipKind::Midi;
        clip.start_time = 0.0;
        clip.offset = 0.0;
        clip.duration = 4.0;
        clip.active_length = seconds_to_samples(4.0, DEFAULT_SAMPLE_RATE);
        clip.length_ticks = seconds_to_ticks(4.0, project.tempo);

        MidiNote first = make_note(&project, 0, 480, 60, 100);
        MidiNote second = make_note(&project, 960, 240, 64, 80);
        note_a = first.id;
        note_b = second.id;
        clip.notes.push_back(first);
        clip.notes.push_back(second);

        track.clips.push_back(clip);
        track_id = track.id;
        clip_id = clip.id;
        project.tracks.push_back(track);

        CHECK(editor.open(track_id, clip_id));
        editor.layout(1680, 940);
    }

    ClipModel &clip() {
        for (TrackModel &track : project.tracks) {
            if (track.id != track_id) continue;
            for (ClipModel &candidate : track.clips) {
                if (candidate.id == clip_id) return candidate;
            }
        }
        CHECK(false);
        static ClipModel empty;
        return empty;
    }
};

bool rects_overlap(const Rect &a, const Rect &b) {
    return a.x < b.x + b.w && a.x + a.w > b.x &&
           a.y < b.y + b.h && a.y + a.h > b.y;
}

void test_stable_note_ids_and_serialization() {
    const fs::path root = fs::path("/tmp/opencode") / "neowave-phase8-tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    CHECK(!ec);

    ProjectModel project;
    project.tempo = 120.0;
    TrackModel track;
    track.id = project.allocate_id();
    ClipModel clip;
    clip.id = project.allocate_id();
    clip.kind = ClipKind::Midi;
    clip.duration = 2.0;
    clip.length_ticks = seconds_to_ticks(2.0, project.tempo);
    clip.notes.push_back(make_note(&project, 0, 240, 60, 100));
    clip.notes[0].id = kInvalidStableId;
    clip.notes.push_back(make_note(&project, 480, 240, 64, 90));
    clip.notes[1].id = kInvalidStableId;
    track.clips.push_back(clip);
    project.tracks.push_back(track);

    const fs::path folder = root / "ids.nw";
    std::string error;
    SaveOptions options;
    options.timestamp = 123456;
    options.write_audio = false;
    CHECK(save_project(project, folder.string(), options, &error));
    CHECK(error.empty());

    ProjectModel loaded;
    CHECK(load_project(folder.string(), &loaded, &error));
    CHECK(error.empty());
    CHECK_EQ(loaded.tracks.size(), 1);
    CHECK_EQ(loaded.tracks[0].clips.size(), 1);
    const std::vector<MidiNote> &notes = loaded.tracks[0].clips[0].notes;
    CHECK_EQ(notes.size(), 2);
    CHECK(notes[0].id != kInvalidStableId);
    CHECK(notes[1].id != kInvalidStableId);
    CHECK(notes[0].id != notes[1].id);

    MidiEditor editor(&loaded);
    CHECK(editor.open(loaded.tracks[0].id, loaded.tracks[0].clips[0].id));
    CHECK_EQ(editor.note_by_id(notes[0].id)->pitch, 60);
    CHECK_EQ(editor.note_by_id(notes[1].id)->pitch, 64);
    editor.close();

    loaded.tracks[0].clips[0].notes[0].id = kInvalidStableId;
    CHECK(editor.open(loaded.tracks[0].id, loaded.tracks[0].clips[0].id));
    const StableId repaired = loaded.tracks[0].clips[0].notes[0].id;
    CHECK(repaired != kInvalidStableId);
    CHECK(repaired != loaded.tracks[0].clips[0].notes[1].id);
    editor.close();

    fs::remove_all(root, ec);
}

void test_coordinates_ruler_and_toolbar() {
    MidiFixture f;
    MidiEditor &e = f.editor;

    CHECK_NEAR(e.window_rect().x, 12.0f, 1e-6f);
    CHECK_NEAR(e.window_rect().y, 12.0f, 1e-6f);
    CHECK_NEAR(e.window_rect().w, 1656.0f, 1e-6f);
    CHECK_NEAR(e.window_rect().h, 916.0f, 1e-6f);
    CHECK_NEAR(e.grid_rect().x, 84.0f, 1e-6f);
    CHECK_NEAR(e.grid_rect().y, 92.0f, 1e-6f);
    CHECK_NEAR(e.ruler_rect().h, kMidiRulerHeight, 1e-6f);

    CHECK_EQ(e.clip_tick_count(), seconds_to_ticks(4.0, 120.0));
    CHECK_EQ(e.beats_per_bar(), 4);
    CHECK_EQ(e.grid_ticks(), NW_MIDI_PPQ / 4);

    CHECK_NEAR(e.x_of_tick(0), e.grid_rect().x, 1e-6f);
    CHECK_EQ(e.pitch_at_y(e.y_of_pitch(kMidiMinPitch)), kMidiMinPitch);
    CHECK_EQ(e.pitch_at_y(e.y_of_pitch(60)), 60);
    CHECK_EQ(e.pitch_at_y(e.y_of_pitch(kMidiMaxPitch)), kMidiMaxPitch);
    CHECK_EQ(e.pitch_at_y(e.y_of_pitch(kMidiMinPitch - 12)), kMidiMinPitch);
    CHECK_EQ(e.pitch_at_y(e.y_of_pitch(kMidiMaxPitch + 12)), kMidiMaxPitch);
    CHECK_EQ(e.tick_at_x(e.x_of_tick(480)), 480);

    e.toggle_grid();
    CHECK_EQ(e.grid_div(), 8);
    CHECK_EQ(e.grid_ticks(), NW_MIDI_PPQ / 8);
    e.toggle_snap();
    CHECK(!e.snap());
    CHECK_EQ(e.tick_at_x(e.x_of_tick(123)), 123);

    char name[16];
    midi_note_name(36, name, sizeof(name));
    CHECK(std::string(name) == "C2");
    midi_note_name(60, name, sizeof(name));
    CHECK(std::string(name) == "C4");
    midi_note_name(96, name, sizeof(name));
    CHECK(std::string(name) == "C7");

    const Rect min_window = rect(12.0f, 12.0f, 616.0f, 336.0f);
    const MidiToolbarRects t = midi_toolbar_layout(min_window);
    const Rect controls[] = {t.select, t.pencil, t.snap, t.play,
                             t.stop, t.velocity, t.grid, t.close};
    for (const Rect &control : controls) {
        CHECK(control.x >= min_window.x);
        CHECK(control.y >= min_window.y);
        CHECK(control.x + control.w <= min_window.x + min_window.w);
        CHECK(control.y + control.h <= min_window.y + min_window.h);
        for (const Rect &other : controls) {
            if (&control == &other) continue;
            CHECK(!rects_overlap(control, other));
        }
    }
}

void test_pencil_move_resize_and_history() {
    MidiFixture f;
    MidiEditor &e = f.editor;
    const std::size_t initial = f.clip().notes.size();

    e.set_tool(MidiTool::Pencil);
    MidiInputResult result = e.mouse_down(e.x_of_tick(480),
                                          e.y_of_pitch(60));
    CHECK(result.consumed);
    CHECK((result.flags & kEditStaticDirty) != 0);
    CHECK((result.flags & kEditPublishAudio) != 0);
    CHECK((result.flags & kEditFlushVoices) == 0);
    CHECK_EQ(f.clip().notes.size(), initial + 1);
    CHECK_EQ(e.selection().size(), 1);

    const StableId id = e.selection().front();
    const MidiNote *note = e.note_by_id(id);
    CHECK(note != nullptr);
    CHECK_EQ(note->start_tick, 480);
    CHECK_EQ(note->length_tick, 240);
    CHECK_EQ(note->pitch, 60);

    result = e.mouse_move(e.x_of_tick(960), e.y_of_pitch(60));
    CHECK((result.flags & kEditPublishAudio) != 0);
    CHECK_EQ(e.note_by_id(id)->length_tick, 480);
    e.mouse_up(e.x_of_tick(960), e.y_of_pitch(60));

    e.set_tool(MidiTool::Select);
    e.mouse_down(e.x_of_tick(480) + 10.0f, e.y_of_pitch(60) + 8.0f);
    e.mouse_move(e.x_of_tick(1440) + 10.0f, e.y_of_pitch(61) + 8.0f);
    note = e.note_by_id(id);
    CHECK_EQ(note->start_tick, 1440);
    CHECK_EQ(note->pitch, 61);
    CHECK_EQ(note->length_tick, 480);
    e.mouse_up(e.x_of_tick(1440), e.y_of_pitch(61));

    note = e.note_by_id(id);
    const float edge = e.x_of_tick(note->start_tick + note->length_tick) - 2.0f;
    const float resize_target =
        e.x_of_tick(note->start_tick + note->length_tick + 240) - 2.0f;
    e.mouse_down(edge, e.y_of_pitch(note->pitch) + 8.0f);
    e.mouse_move(resize_target, e.y_of_pitch(note->pitch) + 8.0f);
    CHECK_EQ(e.note_by_id(id)->length_tick, 720);
    e.mouse_up(resize_target, e.y_of_pitch(note->pitch) + 8.0f);

    CHECK(e.can_undo());
    CHECK(e.undo() != kEditNone);
    CHECK_EQ(e.note_by_id(id)->length_tick, 480);
    CHECK(e.can_redo());
    CHECK(e.redo() != kEditNone);
    CHECK_EQ(e.note_by_id(id)->length_tick, 720);

    const MidiKeyResult select_all = e.key(UiKey::A, kUiModCtrl, false);
    CHECK(select_all.consumed);
    CHECK_EQ(e.selection().size(), f.clip().notes.size());

    const MidiNote *anchor = e.note_by_id(id);
    const float resize_x =
        e.x_of_tick(anchor->start_tick + anchor->length_tick) - 2.0f;
    const float multi_target =
        e.x_of_tick(anchor->start_tick + anchor->length_tick + 240) - 2.0f;
    const float resize_y = e.y_of_pitch(anchor->pitch) + 8.0f;
    const int old_a = e.note_by_id(f.note_a)->length_tick;
    const int old_b = e.note_by_id(id)->length_tick;
    e.mouse_down(resize_x, resize_y);
    e.mouse_move(multi_target, resize_y);
    CHECK_EQ(e.note_by_id(f.note_a)->length_tick, old_a + 240);
    CHECK_EQ(e.note_by_id(id)->length_tick, old_b + 240);
    e.mouse_up(multi_target, resize_y);
}

void test_band_velocity_clipboard_and_keys() {
    MidiFixture f;
    MidiEditor &e = f.editor;

    e.mouse_down(e.x_of_tick(40), e.y_of_pitch(68));
    e.mouse_move(e.x_of_tick(1200), e.y_of_pitch(58));
    e.mouse_up(e.x_of_tick(1200), e.y_of_pitch(58));
    CHECK_EQ(e.selection().size(), 2);
    CHECK(e.is_selected(f.note_a));
    CHECK(e.is_selected(f.note_b));

    e.set_velocity_text("200");
    CHECK(e.commit_velocity() != kEditNone);
    CHECK_EQ(e.note_by_id(f.note_a)->velocity, 127);
    CHECK_EQ(e.note_by_id(f.note_b)->velocity, 127);
    CHECK(e.velocity_text() == "127");
    e.set_velocity_text("-4");
    e.commit_velocity();
    CHECK_EQ(e.note_by_id(f.note_a)->velocity, 1);
    e.set_velocity_text("abc");
    e.commit_velocity();
    CHECK_EQ(e.note_by_id(f.note_b)->velocity, 1);

    MidiKeyResult key = e.key(UiKey::Escape, 0, true);
    CHECK(key.consumed);
    CHECK(key.close);
    CHECK(key.stop_preview);
    key = e.key(UiKey::Z, kUiModCtrl, true);
    CHECK(!key.consumed);
    key = e.key(UiKey::Delete, 0, true);
    CHECK(!key.consumed);

    key = e.key(UiKey::A, kUiModCtrl, false);
    CHECK(key.consumed);
    CHECK_EQ(e.selection().size(), 2);
    key = e.key(UiKey::C, kUiModCtrl, false);
    CHECK(key.consumed);
    key = e.key(UiKey::Delete, 0, false);
    CHECK(key.consumed);
    CHECK((key.flags & kEditPublishAudio) != 0);
    CHECK(f.clip().notes.empty());

    key = e.key(UiKey::Z, kUiModCtrl, false);
    CHECK(key.consumed);
    CHECK_EQ(f.clip().notes.size(), 2);
    CHECK(e.note_by_id(f.note_a) != nullptr);
    key = e.key(UiKey::Y, kUiModCtrl, false);
    CHECK(key.consumed);
    CHECK(f.clip().notes.empty());

    e.set_velocity_text("100");
    e.set_playhead_tick(0);
    key = e.key(UiKey::V, kUiModCtrl, false);
    CHECK(key.consumed);
    CHECK_EQ(f.clip().notes.size(), 2);
    CHECK(e.note_by_id(f.note_a) == nullptr);
    CHECK(e.note_by_id(f.note_b) == nullptr);
}

void test_preview_isolation_and_seek() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    ProjectModel project;
    project.tempo = 120.0;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;

    TrackModel track;
    track.id = project.allocate_id();
    track.muted = true;

    ClipModel clip;
    clip.id = project.allocate_id();
    clip.kind = ClipKind::Midi;
    clip.start_time = 0.0;
    clip.duration = 4.0;
    clip.active_length = seconds_to_samples(4.0, DEFAULT_SAMPLE_RATE);
    clip.length_ticks = seconds_to_ticks(4.0, project.tempo);
    clip.notes.push_back(make_note(&project, 0, 960, 60, 100));
    clip.notes.push_back(make_note(&project, 960, 960, 64, 90));
    track.clips.push_back(clip);
    project.tracks.push_back(track);

    AudioBridge bridge(engine);
    CHECK(bridge.publish(project));

    MidiCapture capture;
    nw_audio_set_midi_sink(engine, capture_midi, &capture);
    nw_audio_set_playing(engine, 1);

    std::vector<float> left(4800, 0.0f);
    std::vector<float> right(4800, 0.0f);
    nw_audio_set_midi_preview(engine, true, track.id, clip.id, 0);
    nw_audio_render(engine, left.data(), right.data(),
                    static_cast<uint32_t>(left.size()));

    CHECK(nw_audio_preview_active(engine));
    CHECK_EQ(nw_audio_playing(engine), 1);
    const double preview_time = nw_audio_time(engine);
    CHECK_NEAR(preview_time, 0.0, 1e-9);
    CHECK(has_note_on(capture, 60));
    const int advanced = nw_audio_preview_tick(engine);
    CHECK_NEAR(advanced, 192, 6);

    nw_audio_seek_midi_preview(engine, 0);
    nw_audio_render(engine, left.data(), right.data(), 256);
    CHECK_NEAR(nw_audio_preview_tick(engine), 10, 6);
    CHECK_NEAR(nw_audio_time(engine), preview_time, 1e-9);

    const std::size_t before_stop = capture.statuses.size();
    nw_audio_set_midi_preview(engine, false, 0, 0, 0);
    nw_audio_render(engine, left.data(), right.data(), 256);
    CHECK(!nw_audio_preview_active(engine));
    CHECK(capture.statuses.size() > before_stop);
    CHECK_EQ(nw_audio_playing(engine), 1);
    CHECK(nw_audio_time(engine) >= preview_time);

    bridge.unpublish();
    nw_audio_destroy(engine);
}

} // namespace

int main() {
    test_stable_note_ids_and_serialization();
    test_coordinates_ruler_and_toolbar();
    test_pencil_move_resize_and_history();
    test_band_velocity_clipboard_and_keys();
    test_preview_isolation_and_seek();

    std::cout << "phase8: " << g_checks << " checks, " << g_failures
              << " failures\n";
    return g_failures == 0 ? 0 : 1;
}
