#include "editor/editor.h"
#include "model/arrangement.h"
#include "ui/layout.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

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
                           std::string(#actual) + " ~= " + #expected +              \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

ProjectModel make_test_project() {
    ProjectModel project;
    project.tempo = 120.0;
    project.loop.enabled = true;
    project.loop.left = 1.0;
    project.loop.right = 3.0;

    for (int i = 0; i < 4; ++i) {
        TrackModel track;
        track.id = project.allocate_id();
        track.idx = i;
        track.name = "TRACK " + std::to_string(i + 1);

        ClipModel clip;
        clip.id = project.allocate_id();
        clip.start_time = 0.0;
        clip.duration = 8.0;
        clip.active_length = 8 * DEFAULT_SAMPLE_RATE;
        track.clips.push_back(clip);
        project.tracks.push_back(track);
    }
    return project;
}

void test_arrangement_sync_and_loop() {
    ProjectModel project = make_test_project();
    EditorSelection selection;
    selection.primary_track_id = project.tracks.front().id;
    selection.primary_clip_id = project.tracks.front().clips.front().id;
    selection.add(selection.primary_clip_id);

    Arrangement arrangement;
    arrangement.sync_from_project(project, selection, project.tempo);

    CHECK_EQ(arrangement.track_count(), 4);
    CHECK_EQ(arrangement.clip_count(), 4);
    CHECK_EQ(arrangement.track_id(0), project.tracks[0].id);
    CHECK_EQ(arrangement.clip_id(0), project.tracks[0].clips[0].id);
    CHECK(arrangement.clip(0).selected);
    CHECK(!arrangement.clip(1).selected);
    CHECK_NEAR(arrangement.beat_from_time(1.0), 2.0, 0.0001);
    CHECK_NEAR(arrangement.time_from_beat(6.0), 3.0, 0.0001);

    CHECK(arrangement.loop_enabled());
    CHECK_NEAR(arrangement.loop_start_beat(), 2.0, 0.0001);
    CHECK_NEAR(arrangement.loop_end_beat(), 6.0, 0.0001);

    project.loop.enabled = false;
    arrangement.sync_from_project(project, selection, project.tempo);
    CHECK(!arrangement.loop_enabled());
}

void test_track_geometry_and_time_signature() {
    ProjectModel project = make_test_project();
    project.time_signature_numerator = 3;
    project.tracks[1].collapsed = true;
    EditorSelection selection;
    selection.primary_track_id = project.tracks[1].id;

    Arrangement arrangement;
    arrangement.sync_from_project(project, selection, project.tempo);

    CHECK_EQ(arrangement.time_signature_numerator(), 3);
    CHECK(arrangement.track_collapsed(1));
    CHECK(!arrangement.track_collapsed(0));
    CHECK_EQ(arrangement.track_height(), 148);
    CHECK_NEAR(arrangement.track_height(0), 148.0f, 0.001f);
    CHECK_NEAR(arrangement.track_height(1), kTrackCollapsedHeight, 0.001f);
    CHECK_NEAR(arrangement.track_top(0), 0.0f, 0.001f);
    CHECK_NEAR(arrangement.track_top(1), 152.0f, 0.001f);
    CHECK_NEAR(arrangement.track_bottom(1), 228.0f, 0.001f);
    CHECK_NEAR(arrangement.track_top(2), 232.0f, 0.001f);
    CHECK_NEAR(arrangement.tracks_height(), 536.0f, 0.001f);
    CHECK(arrangement.track(1).selected);
}

void test_scroll_bounds() {
    ProjectModel project = make_test_project();
    EditorSelection selection;
    Arrangement arrangement;
    arrangement.sync_from_project(project, selection, project.tempo);

    const float view_width = 500.0f;
    const float view_height = 200.0f;
    /* Track rows include 4px spacing below each track, collapsed or not. */
    CHECK_NEAR(arrangement.max_vertical_scroll(view_height), 408.0f, 0.001f);
    arrangement.set_vertical_scroll(-20.0f, view_height);
    CHECK_NEAR(arrangement.vertical_scroll(), 0.0f, 0.001f);
    arrangement.set_vertical_scroll(1000.0f, view_height);
    CHECK_NEAR(arrangement.vertical_scroll(), 408.0f, 0.001f);

    arrangement.set_pixels_per_beat(50.0f);
    CHECK_NEAR(arrangement.visible_beats(static_cast<int>(view_width)), 10.0f,
               0.001f);
    arrangement.set_scroll_beats(999.0f);
    CHECK_NEAR(arrangement.scroll_beats(), 60.0f, 0.001f);

    arrangement.clamp_scroll(static_cast<int>(view_width), view_height);
    /* Legacy scroll bounds follow project content (24 beats here), not the
     * full 64-beat grid extent. */
    CHECK_NEAR(arrangement.scroll_beats(), 14.0f, 0.001f);
    CHECK_NEAR(arrangement.vertical_scroll(), 408.0f, 0.001f);
}

void test_clamp_rect() {
    const Rect bounds = rect(260.0f, 100.0f, 400.0f, 300.0f);

    const Rect inside = clamp_rect(rect(300.0f, 140.0f, 100.0f, 80.0f), bounds);
    CHECK_NEAR(inside.x, 300.0f, 0.001f);
    CHECK_NEAR(inside.y, 140.0f, 0.001f);
    CHECK_NEAR(inside.w, 100.0f, 0.001f);
    CHECK_NEAR(inside.h, 80.0f, 0.001f);

    const Rect partial = clamp_rect(rect(200.0f, 60.0f, 300.0f, 200.0f), bounds);
    CHECK_NEAR(partial.x, 260.0f, 0.001f);
    CHECK_NEAR(partial.y, 100.0f, 0.001f);
    CHECK_NEAR(partial.w, 240.0f, 0.001f);
    CHECK_NEAR(partial.h, 160.0f, 0.001f);

    const Rect outside = clamp_rect(rect(50.0f, 50.0f, 40.0f, 40.0f), bounds);
    CHECK_NEAR(outside.w, 0.0f, 0.001f);
    CHECK_NEAR(outside.h, 0.0f, 0.001f);
}

void test_smooth_scroll() {
    ProjectModel project = make_test_project();
    EditorSelection selection;
    Arrangement arrangement;
    arrangement.sync_from_project(project, selection, project.tempo);
    arrangement.set_pixels_per_beat(50.0f);

    const int view_width = 500;
    const float view_height = 200.0f;
    arrangement.set_scroll_beats(0.0f);
    arrangement.set_vertical_scroll(0.0f, view_height);

    /* Wheel input queues a target; the visible offset only moves on update. */
    arrangement.add_scroll_beats_smooth(10.0f);
    arrangement.add_vertical_scroll_smooth(100.0f, view_height);
    CHECK_NEAR(arrangement.scroll_beats(), 0.0f, 0.001f);
    CHECK_NEAR(arrangement.vertical_scroll(), 0.0f, 0.001f);

    CHECK(arrangement.update_smooth_scroll(view_width, view_height));
    CHECK(arrangement.scroll_beats() > 0.0f);
    CHECK(arrangement.scroll_beats() < 10.0f);
    CHECK(arrangement.vertical_scroll() > 0.0f);
    CHECK(arrangement.vertical_scroll() < 100.0f);

    for (int i = 0; i < 32; ++i) {
        arrangement.update_smooth_scroll(view_width, view_height);
    }
    CHECK_NEAR(arrangement.scroll_beats(), 10.0f, 0.001f);
    CHECK_NEAR(arrangement.vertical_scroll(), 100.0f, 0.001f);
}

void test_zoom_anchor_math() {
    Arrangement arrangement;
    ProjectModel project = make_test_project();
    EditorSelection selection;
    arrangement.sync_from_project(project, selection, project.tempo);
    arrangement.set_pixels_per_beat(100.0f);
    arrangement.set_scroll_beats(2.0f);

    const float local_x = 300.0f;
    const float next_ppb = 150.0f;
    const double anchor_beat = 2.0 + static_cast<double>(local_x / 100.0f);
    const float expected_scroll =
        static_cast<float>(anchor_beat - static_cast<double>(local_x / next_ppb));

    arrangement.set_pixels_per_beat(next_ppb);
    arrangement.set_scroll_beats(expected_scroll);
    CHECK_NEAR(arrangement.pixels_per_beat(), 150.0f, 0.001f);
    CHECK_NEAR(arrangement.scroll_beats(), expected_scroll, 0.001f);

    const double resolved_beat =
        arrangement.scroll_beats() + static_cast<double>(local_x / next_ppb);
    CHECK_NEAR(resolved_beat, 5.0, 0.001f);
}

void test_midi_note_view_follows_absolute_ticks() {
    Clip clip;
    clip.kind = ClipKind::Midi;
    clip.length_beats = 2.0f;

    MidiNote note;
    note.start_tick = NW_MIDI_PPQ;
    note.length_tick = NW_MIDI_PPQ / 2;
    note.pitch = 60;
    clip.notes.push_back(note);

    const Rect short_clip = rect(200.0f, 40.0f, 200.0f, 148.0f);
    const Rect before = midi_note_rect(clip, note, 200.0f, 100.0f, short_clip);
    CHECK_NEAR(before.x, 300.0, 0.001);
    CHECK_NEAR(before.w, 50.0, 0.001);

    /* Stretching the clip does not move or resize its notes. */
    clip.length_beats = 4.0f;
    const Rect long_clip = rect(200.0f, 40.0f, 400.0f, 148.0f);
    const Rect after = midi_note_rect(clip, note, 200.0f, 100.0f, long_clip);
    CHECK_NEAR(after.x, 300.0, 0.001);
    CHECK_NEAR(after.w, 50.0, 0.001);

    /* Right trim hides notes beyond the edge and clips partial notes. */
    const Rect hidden = midi_note_rect(
        clip, note, 200.0f, 100.0f, rect(200.0f, 40.0f, 75.0f, 148.0f));
    CHECK_EQ(hidden.w, 0.0);
    const Rect partial = midi_note_rect(
        clip, note, 200.0f, 100.0f, rect(200.0f, 40.0f, 125.0f, 148.0f));
    CHECK_NEAR(partial.x, 300.0, 0.001);
    CHECK_NEAR(partial.w, 25.0, 0.001);

    /* Left trim shifts the source window, never the stored note ticks. */
    clip.offset_beats = 0.5f;
    const Rect shifted = midi_note_rect(clip, note, 200.0f, 100.0f, long_clip);
    CHECK_NEAR(shifted.x, 250.0, 0.001);

    MidiNote early = note;
    early.start_tick = 0;
    early.length_tick = NW_MIDI_PPQ / 4;
    const Rect before_source =
        midi_note_rect(clip, early, 200.0f, 100.0f, long_clip);
    CHECK_EQ(before_source.w, 0.0);
}

void test_clip_handles_and_contiguous_margin() {
    const ClipHandleRects handles = clip_handle_rects(rect(100.0f, 40.0f, 80.0f, 60.0f));
    CHECK(handles.valid);
    CHECK_NEAR(handles.left.x, 100.0f, 0.001f);
    CHECK_NEAR(handles.left.y, 40.0f, 0.001f);
    CHECK_NEAR(handles.left.w, 2.0f, 0.001f);
    CHECK_NEAR(handles.left.h, 60.0f, 0.001f);
    CHECK_NEAR(handles.right.x, 178.0f, 0.001f);
    CHECK_NEAR(handles.right.w, 2.0f, 0.001f);
    CHECK_NEAR(handles.right.h, 60.0f, 0.001f);
    CHECK(!clip_handle_rects(rect(0.0f, 0.0f, 4.0f, 60.0f)).valid);

    ProjectModel project;
    project.tempo = 120.0;
    TrackModel track;
    track.id = project.allocate_id();
    for (int i = 0; i < 3; ++i) {
        ClipModel clip;
        clip.id = project.allocate_id();
        clip.start_time = i == 0 ? 0.0 : (i == 1 ? 2.0 : 5.0);
        clip.duration = 2.0;
        track.clips.push_back(clip);
    }
    project.tracks.push_back(track);

    Arrangement arrangement;
    EditorSelection selection;
    arrangement.sync_from_project(project, selection, project.tempo);
    CHECK(arrangement.clip_has_contiguous_next(0));
    CHECK(!arrangement.clip_has_contiguous_next(1));
    CHECK(!arrangement.clip_has_contiguous_next(2));
}

} // namespace

int main() {
    test_arrangement_sync_and_loop();
    test_track_geometry_and_time_signature();
    test_scroll_bounds();
    test_smooth_scroll();
    test_clamp_rect();
    test_zoom_anchor_math();
    test_midi_note_view_follows_absolute_ticks();
    test_clip_handles_and_contiguous_margin();

    std::cout << "phase6: " << g_checks << " checks, " << g_failures
              << " failures\n";
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
