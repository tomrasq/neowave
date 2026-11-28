#include "app_internal.h"

namespace nw {
namespace app {

void window_refresh_callback(GLFWwindow *window) {
    App *app = app_from_window(window);
    if (!app) return;
    /* The window manager can invalidate the contents when the window is
     * unmapped and remapped (e.g. on a workspace switch). Idle frames are
     * skipped otherwise, so request one repaint without a mouse event. */
    app->ui_events_pending = true;
}

void mouse_button_callback(GLFWwindow *window, int button, int action,
                           int mods) {
    (void)mods;
    App *app = app_from_window(window);
    if (!app) return;
    app->ui_events_pending = true;

    if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
        float x = 0.0f;
        float y = 0.0f;
        if (frame_mouse_position(window, *app, &x, &y)) {
            handle_file_browser_press(*app, x, y, glfwGetTime());
            /* Detect on the press event itself: two fast taps can both happen
             * between frames, and the polled per-frame click would only see
             * one of them. */
            detect_double_click_midi(*app, x, y);
        }
        return;
    }

    if (button != GLFW_MOUSE_BUTTON_RIGHT || action != GLFW_PRESS) return;
    if (app->midi && app->midi->is_open()) return;

    float x = 0.0f;
    float y = 0.0f;
    if (!frame_mouse_position(window, *app, &x, &y)) return;
    const Widget *hovered = app->ui.hovered_widget();
    if (app->ui.any_popup_open() ||
        (hovered && point_in(hovered->rect, x, y)) ||
        (app->files.open && point_in(app->layout.file_browser, x, y))) {
        return;
    }
    if (!point_in(app->layout.arrange, x, y) ||
        track_at_y(*app, y, false) < 0) {
        app->ui.close_popup("midi.context");
        return;
    }

    const ClipHit hit = hit_test_clip(*app, x, y);
    const int track_index = track_at_y(*app, y, false);
    app->midi_ui.context_track_id = track_index >= 0
        ? app->arrangement.track_id(track_index) : kInvalidStableId;
    app->midi_ui.context_clip_id = kInvalidStableId;
    if (hit.valid()) {
        ClipModel *clip = find_clip_model(*app, hit.track_id, hit.clip_id);
        if (clip && clip->kind == ClipKind::Midi) {
            app->midi_ui.context_track_id = hit.track_id;
            app->midi_ui.context_clip_id = hit.clip_id;
            app->editor->select_clip(hit.track_id, hit.clip_id, false);
            app->static_dirty = true;
        }
    }
    app->midi_ui.context_time = time_at_x(*app, x);
    app->midi_ui.context_x = x;
    app->midi_ui.context_y = y;
    app->ui.close_all_popups();
    app->ui.open_popup("midi.context", rect(x, y, 190.0f, 84.0f), false);
}

UiKey ui_key_from_glfw(int key) {
    switch (key) {
    case GLFW_KEY_SPACE: return UiKey::Space;
    case GLFW_KEY_BACKSPACE: return UiKey::Backspace;
    case GLFW_KEY_DELETE: return UiKey::Delete;
    case GLFW_KEY_LEFT: return UiKey::Left;
    case GLFW_KEY_RIGHT: return UiKey::Right;
    case GLFW_KEY_HOME: return UiKey::Home;
    case GLFW_KEY_END: return UiKey::End;
    case GLFW_KEY_ENTER:
    case GLFW_KEY_KP_ENTER: return UiKey::Enter;
    case GLFW_KEY_ESCAPE: return UiKey::Escape;
    case GLFW_KEY_TAB: return UiKey::Tab;
    default: break;
    }
    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
        return static_cast<UiKey>(key);
    }
    return UiKey::Unknown;
}

int ui_mods_from_glfw(int mods) {
    int result = 0;
    if (mods & (GLFW_MOD_CONTROL | GLFW_MOD_SUPER)) result |= kUiModCtrl;
    if (mods & GLFW_MOD_SHIFT) result |= kUiModShift;
    if (mods & GLFW_MOD_ALT) result |= kUiModAlt;
    return result;
}

void bind_ui_shortcuts(App &app) {
    UI &ui = app.ui;
    const int ctrl = kUiModCtrl;
    const int ctrl_shift = kUiModCtrl | kUiModShift;

    ui.bind_shortcut("transport.play", UiKey::Space, 0, [&app]() {
        const bool playing = nw_audio_playing(app.audio) == 0;
        nw_audio_set_playing(app.audio, playing ? 1 : 0);
    });
    ui.bind_shortcut("transport.reset", UiKey::R, 0,
                     [&app]() { stop_transport(app); });
    ui.bind_shortcut("ui.close_popup", UiKey::Escape, 0,
                     [&app]() { app.ui.close_top_popup(); });
    ui.bind_shortcut("project.save", UiKey::S, ctrl,
                     [&app]() { save_current_project(app); });
    ui.bind_shortcut("project.open", UiKey::O, ctrl,
                     [&app]() { open_project_popup(app, ProjectPopupMode::Open); });
    ui.bind_shortcut("edit.undo", UiKey::Z, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->undo());
    });
    ui.bind_shortcut("edit.redo", UiKey::Z, ctrl_shift, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->redo());
    });
    ui.bind_shortcut("edit.redo.y", UiKey::Y, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->redo());
    });
    ui.bind_shortcut("edit.select_all", UiKey::A, ctrl, [&app]() {
        cancel_active_gestures(app);
        app.editor->select_all();
        app.static_dirty = true;
    });
    ui.bind_shortcut("edit.copy", UiKey::C, ctrl,
                     [&app]() { app.editor->copy_selected(); });
    ui.bind_shortcut("edit.cut", UiKey::X, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->cut_selected());
    });
    ui.bind_shortcut("edit.paste", UiKey::V, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->paste(nw_audio_time(app.audio)));
    });
    ui.bind_shortcut("edit.duplicate", UiKey::D, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->duplicate_selected());
    });
    auto delete_selected = [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->delete_selected());
    };
    ui.bind_shortcut("edit.delete", UiKey::Delete, 0, delete_selected);
    ui.bind_shortcut("edit.backspace", UiKey::Backspace, 0, delete_selected);
    ui.bind_shortcut("edit.split", UiKey::S, 0, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app,
                         app.editor->split_selected_at(nw_audio_time(app.audio)));
    });
    ui.bind_shortcut("edit.snap", UiKey::G, 0, [&app]() {
        app.editor->snap().enabled = !app.editor->snap().enabled;
    });
    ui.bind_shortcut("view.grid", UiKey::G, kUiModShift, [&app]() {
        app.arrangement.set_grid_visible(!app.arrangement.grid_visible());
        app.static_dirty = true;
    });
    ui.bind_shortcut("edit.bounce", UiKey::B, 0, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->bounce_selected_midi_clip(
                                  nw_audio_sample_rate(app.audio)));
    });
}

void key_callback(GLFWwindow *window, int key, int scancode, int action,
                  int mods) {
    (void)scancode;
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return;

    App *app = app_from_window(window);
    if (!app || !app->audio || !app->editor) return;
    app->ui_events_pending = true;
    const bool alt = (mods & GLFW_MOD_ALT) != 0;

    /* The MIDI editor owns keys while open. Text editing remains delegated to
     * the UI so the velocity field still accepts Backspace/arrows/Enter. */
    if (app->midi && app->midi->is_open() && action == GLFW_PRESS) {
        const UiKey midi_key = ui_key_from_glfw(key);
        const int midi_mods = ui_mods_from_glfw(mods);
        const bool text_focused = midi_velocity_focused(*app);
        if (midi_key != UiKey::Unknown) {
            const MidiKeyResult result =
                app->midi->key(midi_key, midi_mods, text_focused);
            if (result.consumed) {
                handle_midi_key_result(*app, result);
                return;
            }
            if (text_focused &&
                app->ui.key_event(midi_key, midi_mods, true)) {
                return;
            }
        }
        /* Unhandled editor keys fall through to the normal shortcuts, so
         * Space keeps toggling transport play/stop while the editor is open. */
    }

    if (key == GLFW_KEY_ESCAPE) {
        /* Let a focused text field consume Escape to cancel its edit before
         * the global popup/quit handling runs. */
        if (action == GLFW_PRESS && app->ui.text_field_focused()) {
            app->ui.key_event(UiKey::Escape, ui_mods_from_glfw(mods), true);
            return;
        }
        if (app->ui.any_popup_open()) {
            app->ui.close_top_popup();
            return;
        }
        cancel_active_gestures(*app);
        glfwSetWindowShouldClose(window, GLFW_TRUE);
        return;
    }

    const UiKey ui_key = ui_key_from_glfw(key);
    if (ui_key != UiKey::Unknown &&
        app->ui.key_event(ui_key, ui_mods_from_glfw(mods),
                          action == GLFW_PRESS)) {
        return;
    }

    if (key == GLFW_KEY_LEFT || key == GLFW_KEY_RIGHT) {
        const float direction = key == GLFW_KEY_LEFT ? -1.0f : 1.0f;
        if (alt) {
            cancel_active_gestures(*app);
            const double step = ticks_to_seconds(
                app->editor->snap().division_ticks,
                app->editor->project().tempo);
            apply_edit_flags(*app, app->editor->nudge_selected(direction * step));
        } else {
            app->arrangement.set_scroll_beats(
                app->arrangement.scroll_beats() + direction);
            app->static_dirty = true;
        }
    }
}

void char_callback(GLFWwindow *window, unsigned int codepoint) {
    App *app = app_from_window(window);
    if (!app) return;
    app->ui_events_pending = true;
    if (codepoint > 127) return;
    const char text[2] = {static_cast<char>(codepoint), '\0'};
    app->ui.text_event(text);
}

void scroll_callback(GLFWwindow *window, double xoffset, double yoffset) {
    App *app = app_from_window(window);
    if (!app) return;
    app->ui_events_pending = true;

    float fx = 0.0f;
    float fy = 0.0f;
    frame_mouse_position(window, *app, &fx, &fy);

    /* Input acceleration turns repeated device deltas into more pixels without
     * adding visual easing. Each accelerated value is applied immediately. */
    const double now = glfwGetTime();
    const float wheel_x =
        app->wheel_accel_x.step(static_cast<float>(xoffset), now);
    const float wheel_y =
        app->wheel_accel_y.step(static_cast<float>(yoffset), now);
    const bool shift_down =
        glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    const int wheel_mods = shift_down ? kUiModShift : 0;

    /* A wheel over a knob adjusts that knob; it must not also scroll the FX
     * parameter panel underneath it. */
    if (app->ui.knob_wheel(wheel_y, wheel_mods)) return;

    /* All scrollable surfaces use natural wheel direction: wheel-up moves
     * toward earlier content. */
    if (app->ui.popup_open("fx.rack") &&
        point_in(fx_params_rect(*app), fx, fy)) {
        fx_scroll_params(*app, wheel_y);
        return;
    }

    if (app->ui.popup_open("fx.rack") &&
        point_in(fx_plugins_rect(*app), fx, fy)) {
        const FxPluginGrid grid = fx_plugin_grid(*app);
        const float delta = -wheel_y;
        app->fx.plugin_scroll_px = std::max(
            0.0f, std::min(app->fx.plugin_scroll_px + delta,
                           static_cast<float>(grid.scroll_max_px)));
        return;
    }

    if (app->midi && app->midi->is_open()) {
        app->midi->wheel(wheel_y, shift_down);
        return;
    }

    if (app->ui.wheel(wheel_x, wheel_y, wheel_mods)) return;
    if (!app->editor || app->ui.any_popup_open()) return;

    const Rect &a = app->layout.arrange;
    const bool over_time_surface =
        point_in(a, fx, fy) || point_in(app->layout.ruler, fx, fy) ||
        point_in(app->layout.track_headers, fx, fy);
    if (!over_time_surface) return;

    Arrangement &arr = app->arrangement;
    const bool zoom =
        glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
    if (zoom && (yoffset != 0.0 || xoffset != 0.0)) {
        /* Legacy zoom is a fixed 3% per wheel notch (no acceleration) and
         * wheel-up zooms in. Keep the beat under the pointer anchored. */
        const double amount = yoffset != 0.0 ? yoffset : xoffset;
        const float local_x = clampf(fx - a.x, 0.0f, a.w);
        const double anchor_beat =
            arr.scroll_beats() + static_cast<double>(local_x / arr.pixels_per_beat());
        const float factor = amount > 0.0 ? 1.03f : 1.0f / 1.03f;
        arr.set_pixels_per_beat(arr.pixels_per_beat() * factor);
        const double new_scroll =
            anchor_beat - static_cast<double>(local_x / arr.pixels_per_beat());
        arr.set_scroll_beats(static_cast<float>(new_scroll));
    } else if (xoffset != 0.0 ||
               ((glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                 glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS) &&
                yoffset != 0.0)) {
        const float units = wheel_x != 0.0f ? wheel_x : wheel_y;
        const float pan = units / arr.pixels_per_beat();
        arr.add_scroll_beats(-pan);
    } else if (wheel_y != 0.0f &&
               (point_in(a, fx, fy) ||
                point_in(app->layout.track_headers, fx, fy))) {
        arr.add_vertical_scroll(-wheel_y, a.h);
    } else {
        return;
    }

    arr.clamp_scroll(static_cast<int>(a.w), a.h);
    app->static_dirty = true;
}

} // namespace app
} // namespace nw
