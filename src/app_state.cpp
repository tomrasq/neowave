#include "app_internal.h"

namespace nw {
namespace app {

bool has_suffix(const std::string &value, const std::string &suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/* Same fixed-rate easing as the legacy smooth scrollers: wheel input moves a
 * target and the visible offset closes 25% of the gap each frame. */
float ease_scroll_value(float value, float target) {
    const float delta = target - value;
    if (std::fabs(delta) < 0.05f) return target;
    return value + delta * 0.25f;
}

ProjectModel make_empty_project() {
    return ProjectModel{};
}

App *app_from_window(GLFWwindow *window) {
    return static_cast<App *>(glfwGetWindowUserPointer(window));
}

void apply_edit_flags(App &app, EditFlags flags) {
    if (flags == kEditNone) return;
    if (flags & kEditStaticDirty) app.static_dirty = true;
    if (flags & kEditPublishAudio) {
        if (app.bridge) app.bridge->publish(app.project);
    }
    if (flags & kEditFlushVoices) nw_audio_flush_voices(app.audio);
}

void cancel_active_gestures(App &app) {
    if (app.editor && app.editor->dragging()) {
        app.editor->cancel_clip_drag();
        app.static_dirty = true;
    }
    if (app.loop_drag_marker != 0) {
        app.project.loop = app.loop_drag_original;
        app.loop_drag_marker = 0;
        publish_project(app);
    }
    app.rubber_band_pressed = false;
    app.rubber_band_dragging = false;
    app.ruler_scrubbing = false;
    app.overlay.selecting = false;
}

bool point_in(const Rect &r, float x, float y) {
    return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

float clampf(float value, float low, float high) {
    return std::max(low, std::min(high, value));
}

/* The audio engine publishes a snapshot once per render period. Extrapolating
 * from that snapshot on the UI's wall clock removes the visible stepping that
 * made the needle feel slow, without adding easing or touching the audio thread.
 * Large disagreements are treated as seeks, loop wraps, or stalls and snap. */
double display_time_from_snapshot(App &app, const NwAudioSnapshot &snapshot,
                                  double now) {
    const bool playing = snapshot.playing;
    const bool was_playing = app.clock_playing;
    const bool changed = !app.clock_primed ||
                         playing != app.clock_playing ||
                         snapshot.generation != app.clock_snapshot.generation ||
                         snapshot.transport_frame != app.clock_snapshot.transport_frame;

    if (changed) {
        double predicted = app.clock_base_time;
        if (app.clock_primed && was_playing) {
            predicted += now - app.clock_base_wall;
        }
        if (predicted < 0.0) predicted = 0.0;

        const double observed = snapshot.transport_time;
        const bool large_jump = std::fabs(observed - predicted) > 0.25;
        const bool out_of_sync = observed < predicted - 0.02 ||
                                 observed > predicted + 0.02;
        /* A backward jump that lands on the loop start is a real wrap, not a
         * ruler seek. Queue a view reset so the needle stays on screen. */
        if (app.clock_primed && was_playing && playing &&
            observed < predicted - 0.05 && app.project.loop.enabled &&
            std::fabs(observed - app.project.loop.left) <= 0.25) {
            app.loop_wrap_pending = true;
        }
        if (!app.clock_primed || playing != was_playing || large_jump ||
            out_of_sync || !playing) {
            app.clock_base_time = observed;
            app.clock_base_wall = now;
        }
        app.clock_snapshot = snapshot;
        app.clock_primed = true;
        app.clock_playing = playing;
    }

    double result = app.clock_base_time;
    if (playing) result += now - app.clock_base_wall;
    result = std::max(0.0, result);
    app.display_time = result;
    return result;
}

/* Page the timeline instead of nudging it every frame: one scroll event moves
 * the needle from the 95% edge back to 70%, mirroring the legacy behaviour
 * while keeping the cached static FBO valid for many frames at a time. */
void autoscroll_to_playhead(App &app, double display_time) {
    const Rect &a = app.layout.arrange;
    const float ppb = app.arrangement.pixels_per_beat();
    const float visible = app.arrangement.visible_beats(static_cast<int>(a.w));
    if (ppb <= 0.0f || visible <= 0.0f || a.w <= 0.0f) return;

    const float beat = static_cast<float>(app.arrangement.beat_from_time(display_time));
    const float needle_x = a.x + (beat - app.arrangement.scroll_beats()) * ppb;
    if (needle_x <= a.x + a.w * 0.95f) return;

    const float target = beat - visible * 0.70f;
    if (target <= app.arrangement.scroll_beats()) return;
    app.arrangement.set_scroll_beats(target);
    app.arrangement.clamp_scroll(static_cast<int>(a.w), a.h);
    app.static_dirty = true;
}

float gain_to_db(float gain) {
    if (!(gain > 0.0f)) return kMinVolumeDb;
    const float db = 20.0f * std::log10(gain);
    return clampf(db, kMinVolumeDb, kMaxVolumeDb);
}

float db_to_gain(float db) {
    if (db <= kMinVolumeDb) return 0.0f;
    return std::pow(10.0f, clampf(db, kMinVolumeDb, kMaxVolumeDb) / 20.0f);
}

TrackModel *find_track_model(App &app, StableId track_id) {
    for (TrackModel &track : app.project.tracks) {
        if (track.id == track_id) return &track;
    }
    return nullptr;
}

void publish_project(App &app) {
    if (app.bridge) app.bridge->publish(app.project);
    app.static_dirty = true;
}

void publish_fx_edit(App &app) {
    app.project.has_unsaved_changes = true;
    publish_project(app);
}

void set_status(App &app, const std::string &message) {
    app.status = message;
    app.status_until = glfwGetTime() + 4.0;
}

std::string format_tempo(double tempo) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.3f", tempo);
    return buffer;
}

bool frame_mouse_position(GLFWwindow *window, const App &app, float *out_x,
                          float *out_y) {
    if (!window || !out_x || !out_y) return false;
    int window_width = 0;
    int window_height = 0;
    glfwGetWindowSize(window, &window_width, &window_height);
    double mouse_x = 0.0;
    double mouse_y = 0.0;
    glfwGetCursorPos(window, &mouse_x, &mouse_y);
    const float sx = window_width > 0
        ? static_cast<float>(app.fb_width) / static_cast<float>(window_width)
        : 1.0f;
    const float sy = window_height > 0
        ? static_cast<float>(app.fb_height) / static_cast<float>(window_height)
        : 1.0f;
    *out_x = static_cast<float>(mouse_x) * sx;
    *out_y = static_cast<float>(mouse_y) * sy;
    return true;
}

ClipModel *find_clip_model(App &app, StableId track_id, StableId clip_id) {
    TrackModel *track = find_track_model(app, track_id);
    if (!track) return nullptr;
    for (ClipModel &clip : track->clips) {
        if (clip.id == clip_id) return &clip;
    }
    return nullptr;
}

} // namespace app
} // namespace nw
