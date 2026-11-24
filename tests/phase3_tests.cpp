#include "editor/editor.h"

#include <cmath>
#include <cstdint>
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

#define CHECK_NEAR(actual, expected, epsilon)                                       \
    do {                                                                            \
        ++g_checks;                                                                 \
        const double a_ = static_cast<double>(actual);                              \
        const double e_ = static_cast<double>(expected);                            \
        if (!(std::fabs(a_ - e_) <= (epsilon))) {                                   \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " == " + #expected +             \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

struct Fixture {
    ProjectModel project;
    Editor editor{&project};
    StableId track_a = kInvalidStableId;
    StableId track_b = kInvalidStableId;

    Fixture() {
        project.tempo = 120.0;

        TrackModel a;
        a.id = project.allocate_id();
        a.name = "A";
        track_a = a.id;

        TrackModel b;
        b.id = project.allocate_id();
        b.name = "B";
        track_b = b.id;

        project.tracks.push_back(a);
        project.tracks.push_back(b);
    }

    ClipModel &add_clip(StableId track_id, double start, double duration,
                        double offset = 0.0, ClipKind kind = ClipKind::Audio) {
        TrackModel *track = nullptr;
        for (TrackModel &candidate : project.tracks) {
            if (candidate.id == track_id) track = &candidate;
        }
        CHECK(track != nullptr);
        ClipModel clip;
        clip.id = project.allocate_id();
        clip.kind = kind;
        clip.start_time = start;
        clip.offset = offset;
        clip.duration = duration;
        clip.active_length = seconds_to_samples(duration, DEFAULT_SAMPLE_RATE);
        clip.length_ticks = seconds_to_ticks(duration, project.tempo);

        ClipSource source;
        source.wav_file = "fixture.wav";
        source.audio_sample_rate = DEFAULT_SAMPLE_RATE;
        source.audio_channels = 1;
        source.audio_left.assign(static_cast<std::size_t>(clip.active_length),
                                 0.1f);
        generate_peaks(source.audio_left, &source.peaks);
        clip.source_id = project.add_clip_source(source)->id;
        track->clips.push_back(clip);
        return track->clips.back();
    }

    ClipModel *find_clip(StableId clip_id) {
        for (TrackModel &track : project.tracks) {
            for (ClipModel &clip : track.clips) {
                if (clip.id == clip_id) return &clip;
            }
        }
        return nullptr;
    }
};

void test_move_snap_and_history() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 1.0, 2.0);
    CHECK(f.editor.select_clip(f.track_a, clip.id, false));

    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id, DragMode::Move, 1.1));
    const EditFlags flags = f.editor.drag_clip_to(2.35);
    CHECK((flags & kEditStaticDirty) != 0);
    CHECK((flags & kEditPublishAudio) != 0);
    CHECK((flags & kEditFlushVoices) == 0);
    CHECK(f.editor.end_clip_drag() != kEditNone);

    CHECK_NEAR(clip.start_time, 2.25, 1e-9);
    CHECK(f.editor.can_undo());
    CHECK(f.editor.undo() != kEditNone);
    CHECK_NEAR(clip.start_time, 1.0, 1e-9);
    CHECK(f.editor.can_redo());
    CHECK(f.editor.redo() != kEditNone);
    CHECK_NEAR(clip.start_time, 2.25, 1e-9);
}

void test_trim_left_and_min_duration() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 2.0, 3.0, 0.5);

    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id, DragMode::TrimLeft, 2.2));
    f.editor.drag_clip_to(2.7);
    CHECK_NEAR(clip.start_time, 2.5, 1e-9);
    CHECK_NEAR(clip.offset, 1.0, 1e-9);
    CHECK_NEAR(clip.duration, 2.5, 1e-9);
    CHECK(clip.active_length == seconds_to_samples(2.5, DEFAULT_SAMPLE_RATE));
    f.editor.end_clip_drag();

    f.editor.clear_history();
    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id, DragMode::TrimLeft, 2.7));
    f.editor.drag_clip_to(-10.0);
    CHECK_NEAR(clip.start_time, 1.5, 1e-9);
    CHECK_NEAR(clip.offset, 0.0, 1e-9);
    CHECK_NEAR(clip.duration, 3.5, 1e-9);
    f.editor.end_clip_drag();

    f.editor.undo();
    CHECK_NEAR(clip.start_time, 2.5, 1e-9);
    CHECK_NEAR(clip.offset, 1.0, 1e-9);
}

void test_multi_clip_move_clamps_at_zero() {
    Fixture f;
    ClipModel &a = f.add_clip(f.track_a, 0.2, 1.0);
    ClipModel &b = f.add_clip(f.track_b, 1.0, 1.0);

    CHECK(f.editor.select_clip(f.track_a, a.id, false));
    CHECK(f.editor.select_clip(f.track_b, b.id, true));
    CHECK(f.editor.selection().clip_ids.size() == 2);

    CHECK(f.editor.begin_clip_drag(f.track_b, b.id, DragMode::Move, 1.1));
    f.editor.drag_clip_to(-10.0);
    CHECK_NEAR(a.start_time, 0.0, 1e-9);
    CHECK_NEAR(b.start_time, 0.8, 1e-9);
    CHECK(f.editor.end_clip_drag() != kEditNone);
    CHECK(f.editor.undo_depth() == 1);

    f.editor.undo();
    CHECK_NEAR(a.start_time, 0.2, 1e-9);
    CHECK_NEAR(b.start_time, 1.0, 1e-9);
}

void test_split_copy_paste_and_cut() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 1.0, 4.0, 0.5, ClipKind::Midi);
    const StableId original_id = clip.id;
    CHECK(f.editor.select_clip(f.track_a, original_id, false));

    CHECK(f.editor.split_selected_at(2.5) != kEditNone);
    CHECK(f.project.tracks[0].clips.size() == 2);
    ClipModel *left = f.find_clip(original_id);
    CHECK(left != nullptr);
    CHECK_NEAR(left->duration, 1.5, 1e-9);
    ClipModel *right = f.find_clip(f.editor.selection().primary_clip_id);
    CHECK(right != nullptr);
    CHECK_NEAR(right->start_time, 2.5, 1e-9);
    CHECK_NEAR(right->offset, 2.0, 1e-9);
    CHECK_NEAR(right->duration, 2.5, 1e-9);

    f.editor.undo();
    CHECK(f.project.tracks[0].clips.size() == 1);
    left = f.find_clip(original_id);
    CHECK(left != nullptr);
    CHECK_NEAR(left->duration, 4.0, 1e-9);
    f.editor.redo();
    CHECK(f.project.tracks[0].clips.size() == 2);

    CHECK(f.editor.copy_selected() == kEditNone);
    CHECK(!f.editor.clipboard().empty());
    CHECK(f.editor.paste(6.0) != kEditNone);
    CHECK(f.project.tracks[0].clips.size() == 3);
    ClipModel *pasted = f.find_clip(f.editor.selection().primary_clip_id);
    CHECK(pasted != nullptr);
    CHECK_NEAR(pasted->start_time, 6.0, 1e-9);

    CHECK((f.editor.cut_selected() & kEditFlushVoices) != 0);
    CHECK(f.project.tracks[0].clips.size() == 2);
    CHECK(f.editor.selection().primary_clip_id == kInvalidStableId);
}

void test_mix_loop_and_tempo_history() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 0.0, 1.0);

    TrackMix mix;
    mix.volume = 0.5f;
    mix.pan = 0.25f;
    mix.muted = true;
    CHECK(f.editor.set_track_mix(f.track_a, mix) != kEditNone);
    CHECK_NEAR(f.project.tracks[0].volume, 0.5f, 1e-6f);
    CHECK_NEAR(f.project.tracks[0].vol_l, 0.75f, 1e-6f);
    CHECK_NEAR(f.project.tracks[0].vol_r, 1.0f, 1e-6f);
    CHECK(f.project.tracks[0].muted);

    LoopRegion loop;
    loop.enabled = true;
    loop.left = 1.0;
    loop.right = 3.0;
    CHECK((f.editor.set_loop(loop) & kEditPublishAudio) != 0);
    CHECK(f.editor.set_tempo(90.0) != kEditNone);
    CHECK_NEAR(f.project.tempo, 90.0, 1e-9);

    f.editor.undo();
    CHECK_NEAR(f.project.tempo, 120.0, 1e-9);
    f.editor.undo();
    CHECK(!f.project.loop.enabled);
    f.editor.undo();
    CHECK(!f.project.tracks[0].muted);
    CHECK_NEAR(f.project.tracks[0].volume, 1.0f, 1e-6f);
    CHECK(clip.id != kInvalidStableId);
}

void test_no_op_drag_does_not_add_history() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 1.0, 2.0);
    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id, DragMode::Move, 1.0));
    f.editor.drag_clip_to(1.0);
    CHECK(f.editor.end_clip_drag() == kEditNone);
    CHECK(f.editor.undo_depth() == 0);
}

void test_trim_right_respects_source_length() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 1.0, 2.0);

    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id,
                                   DragMode::TrimRight, 3.0));
    f.editor.drag_clip_to(20.0);
    CHECK_NEAR(clip.duration, 2.0, 1e-9);
    f.editor.end_clip_drag();
    CHECK(f.editor.undo_depth() == 0);

    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id,
                                   DragMode::TrimRight, 3.0));
    f.editor.drag_clip_to(2.5);
    CHECK_NEAR(clip.duration, 1.5, 1e-9);
    CHECK(f.editor.end_clip_drag() != kEditNone);
    CHECK(f.editor.undo_depth() == 1);
    f.editor.undo();
    CHECK_NEAR(clip.duration, 2.0, 1e-9);
}

void test_nudge_selected_uses_stable_ids() {
    Fixture f;
    ClipModel &a = f.add_clip(f.track_a, 1.0, 1.0);
    ClipModel &b = f.add_clip(f.track_b, 2.0, 1.0);
    CHECK(f.editor.select_clip(f.track_a, a.id, false));
    CHECK(f.editor.select_clip(f.track_b, b.id, true));

    CHECK((f.editor.nudge_selected(0.25) & kEditPublishAudio) != 0);
    CHECK_NEAR(a.start_time, 1.25, 1e-9);
    CHECK_NEAR(b.start_time, 2.25, 1e-9);

    f.editor.undo();
    CHECK_NEAR(a.start_time, 1.0, 1e-9);
    CHECK_NEAR(b.start_time, 2.0, 1e-9);
}

void test_non_primary_multi_drag_uses_clicked_anchor() {
    Fixture f;
    f.editor.snap().enabled = false;
    ClipModel &a = f.add_clip(f.track_a, 1.0, 1.0);
    ClipModel &b = f.add_clip(f.track_b, 2.0, 1.0);
    CHECK(f.editor.select_clip(f.track_a, a.id, false));
    CHECK(f.editor.select_clip(f.track_b, b.id, true));
    CHECK(f.editor.selection().primary_clip_id == b.id);

    CHECK(f.editor.begin_clip_drag(f.track_a, a.id, DragMode::Move, 1.5));
    f.editor.drag_clip_to(2.5);
    CHECK_NEAR(a.start_time, 2.0, 1e-9);
    CHECK_NEAR(b.start_time, 3.0, 1e-9);
    f.editor.end_clip_drag();

    f.editor.undo();
    CHECK_NEAR(a.start_time, 1.0, 1e-9);
    CHECK_NEAR(b.start_time, 2.0, 1e-9);
}

void test_grouped_duplicate_shares_one_new_group() {
    Fixture f;
    ClipModel &a = f.add_clip(f.track_a, 1.0, 1.0);
    ClipModel &b = f.add_clip(f.track_b, 2.0, 1.0);
    a.group_id = 101;
    b.group_id = 101;
    const StableId a_id = a.id;
    const StableId b_id = b.id;

    CHECK(f.editor.select_clip(f.track_a, a_id, false));
    CHECK(f.editor.selection().clip_ids.size() == 2);
    CHECK((f.editor.duplicate_selected() & kEditFlushVoices) != 0);
    CHECK(f.project.tracks[0].clips.size() == 2);
    CHECK(f.project.tracks[1].clips.size() == 2);

    const ClipModel &dup_a = f.project.tracks[0].clips[1];
    const ClipModel &dup_b = f.project.tracks[1].clips[1];
    CHECK(dup_a.id != a_id);
    CHECK(dup_b.id != b_id);
    CHECK(dup_a.group_id != 0);
    CHECK(dup_a.group_id == dup_b.group_id);
    CHECK(dup_a.group_id != 101);

    f.editor.undo();
    CHECK(f.project.tracks[0].clips.size() == 1);
    CHECK(f.project.tracks[1].clips.size() == 1);
    CHECK(f.find_clip(a_id)->group_id == 101);
    CHECK(f.find_clip(b_id)->group_id == 101);
}

void test_midi_split_partitions_notes() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 0.0, 4.0, 0.0, ClipKind::Midi);
    const StableId original_id = clip.id;
    clip.notes.push_back(MidiNote{0, 960, 60, 100});
    clip.notes.push_back(MidiNote{960, 1920, 62, 100});
    clip.notes.push_back(MidiNote{3840, 960, 64, 100});

    CHECK(f.editor.select_clip(f.track_a, original_id, false));
    CHECK(f.editor.split_selected_at(1.0) != kEditNone);
    CHECK(f.project.tracks[0].clips.size() == 2);

    ClipModel *left = f.find_clip(original_id);
    CHECK(left != nullptr);
    CHECK(left->notes.size() == 2);
    CHECK(left->notes[0].start_tick == 0 && left->notes[0].length_tick == 960);
    CHECK(left->notes[1].start_tick == 960 && left->notes[1].length_tick == 960);

    ClipModel *right = f.find_clip(f.editor.selection().primary_clip_id);
    CHECK(right != nullptr);
    CHECK(right->id != original_id);
    CHECK(right->notes.size() == 2);
    CHECK(right->notes[0].start_tick == 1920 &&
          right->notes[0].length_tick == 960);
    CHECK(right->notes[0].pitch == 62);
    CHECK(right->notes[1].start_tick == 3840 &&
          right->notes[1].length_tick == 960);

    f.editor.undo();
    left = f.find_clip(original_id);
    CHECK(left != nullptr);
    CHECK(left->notes.size() == 3);
    CHECK(left->notes[1].start_tick == 960 &&
          left->notes[1].length_tick == 1920);
}

void test_click_does_not_snap_offgrid_clip() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 1.01, 1.0);

    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id, DragMode::Move, 1.01));
    f.editor.drag_clip_to(1.01);
    CHECK_NEAR(clip.start_time, 1.01, 1e-9);
    CHECK(f.editor.end_clip_drag() == kEditNone);
    CHECK(f.editor.undo_depth() == 0);
}

void test_select_or_focus_keeps_multiselection() {
    Fixture f;
    ClipModel &a = f.add_clip(f.track_a, 1.0, 1.0);
    ClipModel &b = f.add_clip(f.track_b, 2.0, 1.0);

    CHECK(f.editor.select_clip(f.track_a, a.id, false));
    CHECK(f.editor.select_clip(f.track_b, b.id, true));
    CHECK(f.editor.selection().clip_ids.size() == 2);

    /* Clicking an already-selected clip must not collapse the selection. */
    CHECK(f.editor.select_or_focus_clip(f.track_a, a.id, false));
    CHECK(f.editor.selection().clip_ids.size() == 2);
    CHECK(f.editor.selection().primary_clip_id == a.id);
    CHECK(a.selected);
    CHECK(b.selected);

    CHECK(f.editor.begin_clip_drag(f.track_a, a.id, DragMode::Move, 1.5));
    f.editor.drag_clip_to(2.5);
    CHECK_NEAR(a.start_time, 2.0, 1e-9);
    CHECK_NEAR(b.start_time, 3.0, 1e-9);
    f.editor.end_clip_drag();
}

void test_paste_respects_snap_setting() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 1.0, 1.0);
    CHECK(f.editor.select_clip(f.track_a, clip.id, false));
    f.editor.copy_selected();

    /* 6.1 s at 120 BPM is a 1/16 note off the grid; snap rounds to 6.125 s. */
    CHECK(f.editor.paste(6.1) != kEditNone);
    ClipModel *snapped = f.find_clip(f.editor.selection().primary_clip_id);
    CHECK(snapped != nullptr);
    if (snapped) CHECK_NEAR(snapped->start_time, 6.125, 1e-9);

    f.editor.snap().enabled = false;
    CHECK(f.editor.paste(6.1) != kEditNone);
    ClipModel *exact = f.find_clip(f.editor.selection().primary_clip_id);
    CHECK(exact != nullptr);
    if (exact) CHECK_NEAR(exact->start_time, 6.1, 1e-9);
}

void test_midi_trim_can_stretch_after_shrink() {
    Fixture f;
    ClipModel &clip = f.add_clip(f.track_a, 1.0, 2.0, 0.0, ClipKind::Midi);

    MidiNote first;
    first.start_tick = NW_MIDI_PPQ;
    first.length_tick = NW_MIDI_PPQ / 2;
    first.pitch = 60;
    first.id = f.project.allocate_id();
    clip.notes.push_back(first);
    MidiNote second = first;
    second.start_tick = NW_MIDI_PPQ * 3;
    second.pitch = 64;
    second.id = f.project.allocate_id();
    clip.notes.push_back(second);

    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id,
                                   DragMode::TrimRight, 3.0));
    f.editor.drag_clip_to(2.0);
    CHECK_NEAR(clip.duration, 1.0, 1e-9);
    f.editor.end_clip_drag();

    /* A shrunken MIDI clip must remain stretchable; its length_ticks follows
     * duration and must not become a hard source limit. */
    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id,
                                   DragMode::TrimRight, 2.0));
    f.editor.drag_clip_to(4.0);
    CHECK_NEAR(clip.duration, 3.0, 1e-9);
    CHECK(clip.length_ticks > seconds_to_ticks(2.5, f.project.tempo));
    f.editor.end_clip_drag();

    /* Left trimming changes the source window, not the note pattern. */
    CHECK(f.editor.begin_clip_drag(f.track_a, clip.id,
                                   DragMode::TrimLeft, 1.0));
    f.editor.drag_clip_to(1.5);
    CHECK_NEAR(clip.start_time, 1.5, 1e-9);
    CHECK_NEAR(clip.offset, 0.5, 1e-9);
    f.editor.end_clip_drag();

    CHECK(clip.notes.size() == 2);
    CHECK(clip.notes[0].start_tick == first.start_tick);
    CHECK(clip.notes[0].length_tick == first.length_tick);
    CHECK(clip.notes[0].pitch == first.pitch);
    CHECK(clip.notes[0].id == first.id);
    CHECK(clip.notes[1].start_tick == second.start_tick);
    CHECK(clip.notes[1].length_tick == second.length_tick);
    CHECK(clip.notes[1].pitch == second.pitch);
    CHECK(clip.notes[1].id == second.id);
}

} // namespace

int main() {
    test_move_snap_and_history();
    test_trim_left_and_min_duration();
    test_multi_clip_move_clamps_at_zero();
    test_split_copy_paste_and_cut();
    test_mix_loop_and_tempo_history();
    test_no_op_drag_does_not_add_history();
    test_trim_right_respects_source_length();
    test_nudge_selected_uses_stable_ids();
    test_non_primary_multi_drag_uses_clicked_anchor();
    test_click_does_not_snap_offgrid_clip();
    test_select_or_focus_keeps_multiselection();
    test_paste_respects_snap_setting();
    test_midi_trim_can_stretch_after_shrink();
    test_grouped_duplicate_shares_one_new_group();
    test_midi_split_partitions_notes();

    std::cout << "phase3 checks: " << g_checks << ", failures: " << g_failures
              << '\n';
    return g_failures == 0 ? 0 : 1;
}
