#include "app_internal.h"

namespace nw {
namespace app {

float beat_at_x(const App &app, float x) {
    const float ppb = app.arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return app.arrangement.scroll_beats();
    const float beat = app.arrangement.scroll_beats() +
                       (x - app.layout.arrange.x) / ppb;
    return clampf(beat, 0.0f, app.arrangement.total_beats());
}

double time_at_x(const App &app, float x) {
    return app.arrangement.time_from_beat(beat_at_x(app, x));
}

int track_at_y(const App &app, float y, bool clamp_to_view) {
    const Rect &a = app.layout.arrange;
    if (!clamp_to_view && (y < a.y || y > a.y + a.h)) return -1;
    const float cy = clamp_to_view ? clampf(y, a.y, a.y + a.h - 1.0f) : y;
    const float local_y = cy - a.y + app.arrangement.vertical_scroll();

    const int count = app.arrangement.track_count();
    for (int i = 0; i < count; ++i) {
        const float top = app.arrangement.track_top(i);
        const float bottom = app.arrangement.track_bottom(i);
        if (local_y >= top && local_y < bottom) return i;
        /* The four-pixel inter-track gap belongs to the row above it. */
        if (local_y < top) return i > 0 ? i - 1 : 0;
    }
    if (clamp_to_view && count > 0) return count - 1;
    return -1;
}

ClipHit hit_test_clip(const App &app, float x, float y, bool additive) {
    ClipHit hit;
    if (!point_in(app.layout.arrange, x, y)) return hit;

    const int track_index = track_at_y(app, y, false);
    if (track_index < 0) return hit;

    const Rect &a = app.layout.arrange;
    const float ppb = app.arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return hit;

    const EditorSelection &selection = app.editor->selection();
    const std::size_t selected_count = selection.clip_ids.size();

    for (int i = app.arrangement.clip_count() - 1; i >= 0; --i) {
        const Clip &clip = app.arrangement.clip(i);
        if (clip.track != track_index) continue;

        const float raw_left = a.x +
                               (clip.start_beat - app.arrangement.scroll_beats()) * ppb;
        const float raw_right = raw_left + clip.length_beats * ppb;
        const float gap = app.arrangement.clip_has_contiguous_next(i) ? 1.0f : 0.0f;
        const float left = std::max(std::floor(raw_left), a.x);
        const float right = std::min(std::floor(raw_right) - gap, a.x + a.w);
        if (x < left || x > right) continue;

        DragMode mode = DragMode::Move;
        /* Trimming is limited to the subtle border edges, and only when the
         * click will leave precisely one clip selected. Ordinary clicks
         * anywhere else on a clip are always moves. */
        const bool clicked_selected = selection.contains(clip.id);
        const std::size_t effective_count =
            clicked_selected ? selected_count
                             : (additive ? selected_count + 1 : 1);
        const float clip_y =
            std::floor(a.y + app.arrangement.track_top(track_index) -
                       app.arrangement.vertical_scroll());
        const Rect clip_rect =
            rect(left, clip_y, right - left,
                 app.arrangement.track_height(track_index));
        const ClipHandleRects handles = clip_handle_rects(clip_rect);
        if (handles.valid && effective_count == 1) {
            if (point_in(handles.left, x, y)) mode = DragMode::TrimLeft;
            else if (point_in(handles.right, x, y)) mode = DragMode::TrimRight;
        }

        hit.track_id = app.arrangement.track_id(track_index);
        hit.clip_id = clip.id;
        hit.mode = mode;
        return hit;
    }
    return hit;
}

void seek_to_x(App &app, float x) {
    nw_audio_set_time(app.audio, time_at_x(app, x));
}

double snap_time_to_grid(App &app, double seconds) {
    const double tempo = std::max(1.0, app.arrangement.tempo());
    const double sixteenth = 15.0 / tempo;
    return std::max(0.0, std::round(seconds / sixteenth) * sixteenth);
}

float loop_marker_x(const App &app, int marker) {
    const double seconds = marker == 1 ? app.project.loop.left
                                       : app.project.loop.right;
    const float beat = static_cast<float>(app.arrangement.beat_from_time(seconds));
    return app.layout.ruler.x +
           (beat - app.arrangement.scroll_beats()) *
               app.arrangement.pixels_per_beat();
}

int loop_marker_at(const App &app, float x, float y) {
    if (!point_in(app.layout.ruler, x, y) || !app.project.loop.valid() ||
        !app.project.loop.enabled) {
        return 0;
    }
    if (std::fabs(x - loop_marker_x(app, 1)) <= 8.0f) return 1;
    if (std::fabs(x - loop_marker_x(app, 2)) <= 8.0f) return 2;
    return 0;
}

void update_loop_drag(App &app, float x) {
    if (app.loop_drag_marker == 0) return;
    const double snapped = snap_time_to_grid(app, time_at_x(app, x));
    constexpr double kMinLoopLength = 0.125;
    LoopRegion next = app.loop_drag_original;
    if (app.loop_drag_marker == 1) {
        next.left = std::min(snapped, next.right - kMinLoopLength);
        next.left = std::max(0.0, next.left);
    } else {
        next.right = std::max(snapped, next.left + kMinLoopLength);
    }
    app.loop_drag_preview = next;
    app.project.loop = next;
    app.static_dirty = true;
}

void finish_loop_drag(App &app) {
    if (app.loop_drag_marker == 0) return;
    const LoopRegion final_region = app.loop_drag_preview;
    const LoopRegion original_region = app.loop_drag_original;
    app.project.loop = original_region;
    app.loop_drag_marker = 0;
    if (final_region.left != original_region.left ||
        final_region.right != original_region.right ||
        final_region.enabled != original_region.enabled) {
        apply_edit_flags(app, app.editor->set_loop(final_region));
    } else {
        app.static_dirty = true;
    }
}

Rect normalized_rect(float x0, float y0, float x1, float y1) {
    return rect(std::min(x0, x1), std::min(y0, y1),
                std::fabs(x1 - x0), std::fabs(y1 - y0));
}

/* Legacy sidebar click keeps clip selection when the same track is clicked
 * again; a plain arrangement click clears clips but keeps the track. */
void set_primary_track(App &app, StableId track_id,
                       bool clear_clips_when_same) {
    EditorSelection &selection = app.editor->selection();
    const bool same = selection.primary_track_id == track_id;
    if (same && !clear_clips_when_same) return;
    if (same && selection.primary_clip_id == kInvalidStableId &&
        selection.clip_ids.empty()) {
        return;
    }
    app.editor->clear_selection();
    selection.primary_track_id = track_id;
    app.static_dirty = true;
}

void finish_rubber_band(App &app) {
    if (!app.rubber_band_pressed) return;
    const bool dragged = app.rubber_band_dragging;
    const bool additive = app.rubber_additive;
    app.rubber_band_pressed = false;
    app.rubber_band_dragging = false;
    app.overlay.selecting = false;

    if (!dragged) {
        if (!additive) {
            const int track_index = track_at_y(app, app.rubber_start_y, false);
            if (track_index >= 0) {
                set_primary_track(app, app.arrangement.track_id(track_index),
                                  true);
            }
        }
        return;
    }

    const Rect r = clamp_rect(
        normalized_rect(app.rubber_start_x, app.rubber_start_y,
                        app.rubber_end_x, app.rubber_end_y),
        app.layout.arrange);
    if (r.w < 4.0f || r.h < 4.0f) return;

    const double start_time = time_at_x(app, r.x);
    const double end_time = time_at_x(app, r.x + r.w);
    const int first_track = track_at_y(app, r.y, true);
    const int last_track = track_at_y(app, r.y + r.h, true);
    if (first_track < 0 || last_track < 0) return;

    if (!additive) app.editor->clear_selection();

    bool have_primary = false;
    StableId primary_track = kInvalidStableId;
    StableId primary_clip = kInvalidStableId;
    for (int i = 0; i < app.arrangement.clip_count(); ++i) {
        const Clip &clip = app.arrangement.clip(i);
        if (clip.track < first_track || clip.track > last_track) continue;
        const double clip_start = app.arrangement.time_from_beat(clip.start_beat);
        const double clip_end =
            app.arrangement.time_from_beat(clip.start_beat + clip.length_beats);
        if (clip_end < start_time || clip_start > end_time) continue;

        const StableId track_id = app.arrangement.track_id(clip.track);
        app.editor->select_clip(track_id, clip.id, true);
        if (!have_primary) {
            primary_track = track_id;
            primary_clip = clip.id;
            have_primary = true;
        }
    }
    if (have_primary) {
        app.editor->select_clip(primary_track, primary_clip, true);
    }
    app.static_dirty = true;
}

Rect ruler_scroll_button_rect(const App &app, bool right) {
    constexpr float kButton = 28.0f;
    const float y = app.layout.ruler.y + 6.0f;
    if (!right) {
        return rect(app.layout.ruler.x - kButton - 10.0f, y,
                    kButton, kButton);
    }
    return rect(app.layout.toolbar.w - 10.0f - kButton, y,
                kButton, kButton);
}

void scroll_ruler_page(App &app, bool right) {
    const float page = app.arrangement.visible_beats(
                           static_cast<int>(app.layout.ruler.w)) *
                       0.5f;
    const float direction = right ? 1.0f : -1.0f;
    app.arrangement.set_scroll_beats(app.arrangement.scroll_beats() +
                                     direction * page);
    app.arrangement.clamp_scroll(static_cast<int>(app.layout.arrange.w),
                                 app.layout.arrange.h);
    app.static_dirty = true;
}

void handle_arrange_gestures(App &app, GLFWwindow *window, float mouse_x,
                             float mouse_y, bool mouse_down, bool clicked,
                             bool released) {
    Editor &editor = *app.editor;
    const bool over_ruler_button =
        point_in(ruler_scroll_button_rect(app, false), mouse_x, mouse_y) ||
        point_in(ruler_scroll_button_rect(app, true), mouse_x, mouse_y);
    const bool over_ruler =
        !over_ruler_button && point_in(app.layout.ruler, mouse_x, mouse_y);
    const bool over_arrange = point_in(app.layout.arrange, mouse_x, mouse_y);
    const bool additive =
        glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    const bool bypass_snap =
        glfwGetKey(window, GLFW_KEY_LEFT_ALT) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;

    if (clicked && over_ruler) {
        const int marker = loop_marker_at(app, mouse_x, mouse_y);
        if (marker != 0) {
            app.loop_drag_marker = marker;
            app.loop_drag_original = app.project.loop;
            app.loop_drag_preview = app.project.loop;
        } else {
            app.ruler_scrubbing = true;
            seek_to_x(app, mouse_x);
        }
    } else if (clicked && over_arrange) {
        if (detect_double_click_midi(app, mouse_x, mouse_y)) return;
        const ClipHit hit = hit_test_clip(app, mouse_x, mouse_y, additive);
        if (hit.valid()) {
            editor.select_or_focus_clip(hit.track_id, hit.clip_id, additive);
            app.static_dirty = true;
            editor.begin_clip_drag(hit.track_id, hit.clip_id, hit.mode,
                                   time_at_x(app, mouse_x));
        } else {
            app.rubber_band_pressed = true;
            app.rubber_band_dragging = false;
            app.rubber_additive = additive;
            app.rubber_start_x = mouse_x;
            app.rubber_start_y = mouse_y;
            app.rubber_end_x = mouse_x;
            app.rubber_end_y = mouse_y;
            app.overlay.selecting = false;
            app.overlay.selection_rect = rect(mouse_x, mouse_y, 0.0f, 0.0f);
        }
    }

    if (mouse_down && app.ruler_scrubbing) seek_to_x(app, mouse_x);

    if (mouse_down && app.loop_drag_marker != 0) {
        update_loop_drag(app, mouse_x);
    }

    if (mouse_down && editor.dragging()) {
        if (editor.drag_clip_to(time_at_x(app, mouse_x), bypass_snap) != kEditNone) {
            app.static_dirty = true;
        }
    }

    if (mouse_down && app.rubber_band_pressed) {
        const float dx = mouse_x - app.rubber_start_x;
        const float dy = mouse_y - app.rubber_start_y;
        if (!app.rubber_band_dragging && dx * dx + dy * dy >= 9.0f) {
            app.rubber_band_dragging = true;
        }
        if (app.rubber_band_dragging) {
            const Rect &a = app.layout.arrange;
            app.rubber_end_x = clampf(mouse_x, a.x, a.x + a.w);
            app.rubber_end_y = clampf(mouse_y, a.y, a.y + a.h);
            app.overlay.selection_rect = clamp_rect(
                normalized_rect(app.rubber_start_x, app.rubber_start_y,
                                app.rubber_end_x, app.rubber_end_y),
                a);
            app.overlay.selecting = app.overlay.selection_rect.w > 0.0f &&
                                    app.overlay.selection_rect.h > 0.0f;
        }
    }

    if (released) {
        if (editor.dragging()) {
            apply_edit_flags(app, editor.end_clip_drag());
        }
        finish_rubber_band(app);
        finish_loop_drag(app);
        app.ruler_scrubbing = false;
    }
}

} // namespace app
} // namespace nw
