#include "app_internal.h"

namespace nw {
namespace app {

bool midi_velocity_focused(const App &app) {
    const char *id = app.ui.focused_id();
    return id && std::strcmp(id, "midi.velocity") == 0;
}

bool midi_toolbar_hit(const App &app, float x, float y) {
    if (!app.midi || !app.midi->is_open()) return false;
    const MidiToolbarRects r = midi_toolbar_layout(app.midi->window_rect());
    return point_in(r.select, x, y) || point_in(r.pencil, x, y) ||
           point_in(r.snap, x, y) || point_in(r.play, x, y) ||
           point_in(r.stop, x, y) || point_in(r.velocity, x, y) ||
           point_in(r.grid, x, y) || point_in(r.close, x, y);
}

void stop_midi_preview(App &app) {
    if (!app.midi || !app.midi->is_open() || !app.midi->preview_on()) return;
    app.midi->set_preview_on(false);
    app.midi_ui.last_preview_seek_tick = -1;
    nw_audio_set_midi_preview(app.audio, false, 0, 0, 0);
}

void start_midi_preview(App &app) {
    if (!app.midi || !app.midi->is_open()) return;
    const ClipModel *clip =
        find_clip_model(app, app.midi->track_id(), app.midi->clip_id());
    if (!clip || clip->kind != ClipKind::Midi) return;

    const int tick = app.midi->playhead_tick();
    app.midi->set_preview_on(true);
    app.midi_ui.last_preview_seek_tick = tick;
    app.midi_ui.preview_seek_until = glfwGetTime() + 0.10;
    nw_audio_set_midi_preview(app.audio, true, app.midi->track_id(),
                              app.midi->clip_id(), tick);
}

void seek_midi_preview(App &app, int tick) {
    if (!app.midi || !app.midi->preview_on()) return;
    app.midi_ui.preview_seek_until = glfwGetTime() + 0.10;
    if (tick == app.midi_ui.last_preview_seek_tick) return;
    app.midi_ui.last_preview_seek_tick = tick;
    nw_audio_seek_midi_preview(app.audio, tick);
}

/* A note edit must reset preview-held voices even when the ruler needle has
 * not moved, so bypass the duplicate-seek suppression used by ruler drags. */
void reset_midi_preview(App &app) {
    if (!app.midi || !app.midi->preview_on()) return;
    app.midi_ui.last_preview_seek_tick = -1;
    seek_midi_preview(app, app.midi->playhead_tick());
}

void handle_midi_input_result(App &app, const MidiInputResult &result) {
    if (result.flags != kEditNone) {
        apply_edit_flags(app, result.flags);
        reset_midi_preview(app);
    }
    if (result.seek_preview) seek_midi_preview(app, result.seek_tick);
    if (result.audition && app.midi && app.audio) {
        nw_audio_audition_note(app.audio, app.midi->track_id(),
                               result.audition_pitch, 100);
    }
}

void handle_midi_key_result(App &app, const MidiKeyResult &result) {
    if (result.flags != kEditNone) {
        apply_edit_flags(app, result.flags);
        reset_midi_preview(app);
    }
    if (result.stop_preview) stop_midi_preview(app);
    if (result.close) close_midi_editor(app);
}

void commit_midi_velocity(App &app) {
    if (!app.midi || !app.midi->is_open() || !app.midi->has_selection()) return;
    app.midi->set_velocity_text(app.midi_ui.velocity_buffer);
    const EditFlags flags = app.midi->commit_velocity();
    app.midi_ui.velocity_buffer = app.midi->velocity_text();
    app.ui.set_text("midi.velocity", app.midi_ui.velocity_buffer);
    if (flags == kEditNone) return;
    apply_edit_flags(app, flags);
    reset_midi_preview(app);
}

void close_midi_editor(App &app) {
    if (app.midi && app.midi->is_open()) {
        stop_midi_preview(app);
        app.midi->close();
    }
    app.ui.close_popup("midi.editor");
    app.midi_ui.velocity_focused = false;
    app.midi_ui.input_blocked_until_release = false;
    app.midi_ui.last_preview_seek_tick = -1;
    app.midi_ui.velocity_buffer = "100";
}

void open_midi_editor(App &app, StableId track_id, StableId clip_id) {
    if (!app.midi) return;
    close_midi_editor(app);
    if (!app.midi->open(track_id, clip_id)) {
        set_status(app, "Only MIDI clips can be edited here");
        return;
    }
    app.midi->layout(app.fb_width, app.fb_height);
    app.midi_ui.velocity_buffer = app.midi->velocity_text();
    app.midi_ui.input_blocked_until_release = true;
    app.midi_ui.preview_seek_until = glfwGetTime() + 0.10;
    app.ui.close_all_popups();
    app.ui.open_popup("midi.editor",
                      rect(0.0f, 0.0f,
                           static_cast<float>(app.fb_width),
                           static_cast<float>(app.fb_height)),
                      true);
}

void add_midi_clip_at_context(App &app) {
    const StableId track_id = app.midi_ui.context_track_id;
    if (find_track_model(app, track_id) == nullptr) {
        app.ui.close_popup("midi.context");
        return;
    }

    const int beats_per_bar = app.project.time_signature_numerator > 0
        ? app.project.time_signature_numerator : 4;
    const double bar_length = bar_seconds(beats_per_bar, app.project.tempo);
    const double start = std::floor(app.midi_ui.context_time / bar_length) *
                         bar_length;

    ClipModel clip;
    clip.id = app.project.allocate_id();
    clip.kind = ClipKind::Midi;
    clip.start_time = start;
    clip.offset = 0.0;
    clip.duration = bar_length;
    clip.active_length = seconds_to_samples(bar_length,
                                            static_cast<int>(nw_audio_sample_rate(app.audio)));
    clip.length_ticks = bar_ticks(beats_per_bar);

    std::string error;
    apply_edit_flags(app, app.editor->add_clip(track_id, clip, &error));
    app.ui.close_popup("midi.context");
    if (!error.empty()) set_status(app, "Add MIDI clip failed: " + error);
    else set_status(app, "Added MIDI clip");
}

void bounce_midi_context_clip(App &app) {
    const StableId track_id = app.midi_ui.context_track_id;
    const StableId clip_id = app.midi_ui.context_clip_id;
    ClipModel *clip = find_clip_model(app, track_id, clip_id);
    app.ui.close_popup("midi.context");
    if (!clip || clip->kind != ClipKind::Midi) return;

    app.editor->select_clip(track_id, clip_id, false);
    stop_midi_preview(app);
    std::string error;
    const EditFlags flags = app.editor->bounce_selected_midi_clip(
        nw_audio_sample_rate(app.audio), &error);
    apply_edit_flags(app, flags);
    if (!error.empty()) set_status(app, "Bounce failed: " + error);
    else set_status(app, "MIDI clip bounced to audio");
}

bool detect_double_click_midi(App &app, float x, float y) {
    if (app.midi && app.midi->is_open()) return false;
    /* Callbacks run on every GLFW press, including two taps that land inside
     * one rendered frame. Mirror the frame loop's click-consumption rules so a
     * press over a widget or popup never reaches the arrangement. */
    if (app.ui.any_popup_open() || app.ui.hovered_widget() != nullptr) return false;
    if (app.files.open && point_in(app.layout.file_browser, x, y)) return false;

    const ClipHit hit = hit_test_clip(app, x, y);
    if (!hit.valid()) return false;
    const ClipModel *clip = find_clip_model(app, hit.track_id, hit.clip_id);
    if (!clip || clip->kind != ClipKind::Midi) return false;

    const double now = glfwGetTime();
    const bool again =
        app.midi_ui.last_click_track_id == hit.track_id &&
        app.midi_ui.last_click_clip_id == hit.clip_id &&
        now - app.midi_ui.last_click_time <= 0.50;
    app.midi_ui.last_click_time = now;
    app.midi_ui.last_click_track_id = hit.track_id;
    app.midi_ui.last_click_clip_id = hit.clip_id;
    if (!again) return false;

    app.midi_ui.last_click_track_id = kInvalidStableId;
    app.midi_ui.last_click_clip_id = kInvalidStableId;
    /* The first press may have started a clip drag before this press arrived. */
    cancel_active_gestures(app);
    open_midi_editor(app, hit.track_id, hit.clip_id);
    return true;
}

} // namespace app
} // namespace nw
