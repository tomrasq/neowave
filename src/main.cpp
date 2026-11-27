#include "app_internal.h"

#include <GL/gl.h>

#include <chrono>
#include <thread>

using namespace nw::app;

int main(int argc, char **argv) {
    if (glfwInit() != GLFW_TRUE) {
        return EXIT_FAILURE;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

    GLFWwindow *window = glfwCreateWindow(1680, 940,
                                          "Neowave - Retained UI",
                                          nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return EXIT_FAILURE;
    }

    App app;
    app.window = window;
    app.audio = nw_audio_create();
    if (!app.audio) {
        glfwDestroyWindow(window);
        glfwTerminate();
        return EXIT_FAILURE;
    }

    if (argc > 1) {
        if (!load_project(argv[1], &app.project, nullptr)) {
            app.project = make_empty_project();
        }
    } else {
        app.project = make_empty_project();
    }

    app.editor = std::make_unique<Editor>(&app.project);
    app.midi = std::make_unique<MidiEditor>(&app.project);
    app.bridge = std::make_unique<AudioBridge>(app.audio);
    app.bridge->publish(app.project);
    app.tempo_text = format_tempo(app.project.tempo);
    sync_metronome_samples(app);
    nw_audio_set_metronome(app.audio, app.metronome);
    apply_track_inputs(app);
    bind_ui_shortcuts(app);
    load_fx_plugins(app);
    refresh_recent_projects(app);
    load_file_bookmarks(app);

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    glfwSetWindowSizeLimits(window, 640, 360, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwSetWindowUserPointer(window, &app);
    glfwSetKeyCallback(window, key_callback);
    glfwSetCharCallback(window, char_callback);
    glfwSetMouseButtonCallback(window, mouse_button_callback);
    glfwSetScrollCallback(window, scroll_callback);

    app.renderer.init_fonts();

    glfwGetFramebufferSize(window, &app.fb_width, &app.fb_height);
    if (app.fb_width <= 0) app.fb_width = 1680;
    if (app.fb_height <= 0) app.fb_height = 940;

    app.layout = compute_layout(app.fb_width, app.fb_height);
    app.fbo.init(app.fb_width, app.fb_height);

    setup_projection(app.fb_width, app.fb_height);
    app.last_time = glfwGetTime();

    /* UI presentation is capped separately from audio/event polling. The main
     * loop still runs every iteration so input stays responsive, but the full
     * UI/GL frame is only produced when something visible actually changed. */
    constexpr double kMaxUiFps = 60.0;
    constexpr double kFrameInterval = 1.0 / kMaxUiFps;
    constexpr double kIdlePollInterval = 0.016;
    double last_present_time = app.last_time;
    double next_present_time = 0.0;
    bool have_present_state = false;
    bool ui_dirty_pending = false;
    double last_mouse_x = 0.0;
    double last_mouse_y = 0.0;
    bool last_mouse_down = false;
    bool last_playing = false;
    bool last_popup_open = false;
    bool last_midi_open = false;
    bool last_files_open = false;
    bool last_recording = false;
    double last_playhead_time = 0.0;
    float last_meter_l = 0.0f;
    float last_meter_r = 0.0f;
    float last_param_scroll_px = app.fx.param_scroll_px;
    float last_plugin_scroll_px = app.fx.plugin_scroll_px;

    while (glfwWindowShouldClose(window) == GLFW_FALSE) {
        app.ui_click_consumed = false;
        glfwPollEvents();

        int fb_width = 0;
        int fb_height = 0;
        glfwGetFramebufferSize(window, &fb_width, &fb_height);
        if (fb_width <= 0 || fb_height <= 0) continue;

        if (fb_width != app.fb_width || fb_height != app.fb_height) {
            app.fb_width = fb_width;
            app.fb_height = fb_height;
            app.fbo.resize(fb_width, fb_height);
            app.layout = compute_layout(fb_width, fb_height);
            setup_projection(fb_width, fb_height);
            app.static_dirty = true;
        }

        const double now = glfwGetTime();
        double dt = now - app.last_time;
        app.last_time = now;
        if (dt < 0.0) dt = 0.0;
        if (dt > 0.1) dt = 0.1;

        sync_metronome_samples(app);
        nw_audio_update(app.audio, dt);
        if (app.bridge) app.bridge->reclaim();

        if (now - app.last_input_refresh >= 1.0) {
            nw_audio_refresh_input_ports(app.audio);
            app.last_input_refresh = now;
        }
        if (app.recording) {
            const bool publish_record =
                now - app.last_record_publish >= 0.2;
            drain_recordings(app, publish_record);
        }

        NwAudioSnapshot snapshot{};
        nw_audio_snapshot(app.audio, &snapshot);
        const bool playing = snapshot.playing;
        const double playhead_time =
            display_time_from_snapshot(app, snapshot, now);
        if (app.loop_wrap_pending) {
            app.loop_wrap_pending = false;
            const float beat = static_cast<float>(
                app.arrangement.beat_from_time(app.project.loop.left));
            app.arrangement.set_scroll_beats(std::max(0.0f, beat));
            app.static_dirty = true;
        }

        int window_width = 0;
        int window_height = 0;
        glfwGetWindowSize(window, &window_width, &window_height);
        const float sx = window_width > 0
            ? static_cast<float>(app.fb_width) / static_cast<float>(window_width)
            : 1.0f;
        const float sy = window_height > 0
            ? static_cast<float>(app.fb_height) / static_cast<float>(window_height)
            : 1.0f;

        double mouse_x = 0.0;
        double mouse_y = 0.0;
        glfwGetCursorPos(window, &mouse_x, &mouse_y);
        float frame_x = static_cast<float>(mouse_x) * sx;
        float frame_y = static_cast<float>(mouse_y) * sy;

        const bool mouse_down =
            glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        const bool mouse_changed = mouse_x != last_mouse_x ||
            mouse_y != last_mouse_y || mouse_down != last_mouse_down;
        const bool fx_easing =
            std::fabs(app.fx.param_scroll_px -
                      app.fx.param_scroll_target_px) > 0.01f ||
            std::fabs(app.fx.plugin_scroll_px -
                      app.fx.plugin_scroll_target_px) > 0.01f;
        const bool process_ui = !have_present_state || app.ui_events_pending ||
            app.static_dirty || mouse_changed || playing != last_playing ||
            app.recording != last_recording || app.loop_wrap_pending ||
            (app.midi && app.midi->preview_on()) || fx_easing;

        if (process_ui) {
            /* Key/char callbacks mutate the focused text field before the next
             * begin() clears UI::any_changed_. Remember the event here so the
             * edited text and caret are presented without needing mouse motion. */
            if (app.ui_events_pending) ui_dirty_pending = true;
            app.ui_events_pending = false;

            if (app.midi && app.midi->is_open()) {
                app.midi->layout(app.fb_width, app.fb_height);
                app.midi->ease_scroll();
            }

            const bool clicked = mouse_down && !app.prev_mouse_down;
            const bool released = !mouse_down && app.prev_mouse_down;
            const bool popup_open_at_press = app.ui.any_popup_open();
            const bool was_velocity_focused = midi_velocity_focused(app);

            if (app.midi && app.midi->is_open()) {
                if (app.midi_ui.input_blocked_until_release) {
                    if (released) app.midi_ui.input_blocked_until_release = false;
                } else {
                    const bool over_toolbar =
                        midi_toolbar_hit(app, frame_x, frame_y);
                    MidiInputResult input;
                    if (released) {
                        input = app.midi->mouse_up(frame_x, frame_y);
                    } else if (clicked) {
                        if (!over_toolbar) {
                            input = app.midi->mouse_down(frame_x, frame_y);
                        }
                    } else if (!over_toolbar) {
                        input = app.midi->mouse_move(frame_x, frame_y);
                    }
                    handle_midi_input_result(app, input);
                }
            }

            /* Ease queued wheel targets before layout/hit testing so the visible
             * scroll position matches what the user sees. */
            const bool arrangement_easing = app.arrangement.update_smooth_scroll(
                static_cast<int>(app.layout.arrange.w), app.layout.arrange.h);
            app.fx.param_scroll_px = ease_scroll_value(
                app.fx.param_scroll_px, app.fx.param_scroll_target_px);
            app.fx.plugin_scroll_px = ease_scroll_value(
                app.fx.plugin_scroll_px, app.fx.plugin_scroll_target_px);
            if (arrangement_easing) app.static_dirty = true;

            /* declare_ui() reads track rows/count from app.arrangement, which is
             * synced from the project by rebuild_static_layer(). Do that first
             * so widgets match the current project state. */
            if (app.static_dirty) {
                rebuild_static_layer(app);
                ui_dirty_pending = true;
            }

            app.ui.begin(frame_x, frame_y, mouse_down, clicked, released);
            declare_ui(app);
            app.ui.end();
            if (app.ui.ui_dirty()) ui_dirty_pending = true;
            if (released || app.files.open != last_files_open) {
                /* Widget activation runs inside UI::process_events(), after
                 * declare_ui() already built this frame's widgets. Any release
                 * can change UI structure (add/delete track, toggle browser,
                 * open a popup, ...) so re-declare with input disabled to make
                 * the new widgets visible in this frame. Otherwise they stay
                 * blank until a mouse move forces another declare pass. */
                if (app.static_dirty) {
                    rebuild_static_layer(app);
                    ui_dirty_pending = true;
                }
                app.ui.begin(frame_x, frame_y, false, false, false);
                declare_ui(app);
                app.ui.end();
                ui_dirty_pending = true;
            }

            if (app.midi && app.midi->is_open()) {
                if (was_velocity_focused && !midi_velocity_focused(app)) {
                    commit_midi_velocity(app);
                }
                app.midi_ui.velocity_focused = midi_velocity_focused(app);
                if (app.midi->preview_on() &&
                    now >= app.midi_ui.preview_seek_until) {
                    app.midi->set_playhead_tick(
                        nw_audio_preview_tick(app.audio));
                }
            } else {
                app.midi_ui.velocity_focused = false;
            }

            const bool in_file_browser =
                app.files.open &&
                point_in(app.layout.file_browser, frame_x, frame_y);
            const bool click_consumed =
                app.ui_click_consumed || popup_open_at_press ||
                app.ui.any_popup_open() || in_file_browser ||
                app.ui.hovered_widget() != nullptr;

            if (clicked && !click_consumed &&
                point_in(app.layout.track_headers, frame_x, frame_y)) {
                const int track_index = track_at_y(app, frame_y, false);
                if (track_index >= 0) {
                    set_primary_track(app,
                                      app.arrangement.track_id(track_index),
                                      false);
                }
            }

            handle_arrange_gestures(app, window, frame_x, frame_y, mouse_down,
                                    clicked && !click_consumed, released);
            /* A MIDI editor opened by this gesture arrives after declare_ui();
             * declare once more with input disabled so its canvas is present
             * in this frame instead of a blank popup overlay. */
            if (app.midi && app.midi->is_open() &&
                app.ui.popup_open("midi.editor") &&
                app.ui.find("midi.canvas") == nullptr) {
                app.ui.begin(frame_x, frame_y, false, false, false);
                declare_ui(app);
                app.ui.end();
                ui_dirty_pending = true;
            }
            if (!app.ui.any_popup_open() && playing &&
                !app.editor->dragging() && !app.ruler_scrubbing) {
                autoscroll_to_playhead(app, playhead_time);
            }
        }

        float meter_l = 0.0f;
        float meter_r = 0.0f;
        nw_audio_meters(app.audio, &meter_l, &meter_r);

        const bool popup_open = app.ui.any_popup_open();
        const bool midi_open = app.midi && app.midi->is_open();
        const bool midi_preview =
            app.midi && app.midi->preview_on();
        const bool overlay_holding =
            app.overlay.peak_l > 0.0f || app.overlay.peak_r > 0.0f ||
            app.overlay.clip_hold_l > 0.0f || app.overlay.clip_hold_r > 0.0f;

        bool needs_frame = !have_present_state || app.static_dirty ||
            ui_dirty_pending || mouse_x != last_mouse_x ||
            mouse_y != last_mouse_y || mouse_down != last_mouse_down ||
            playing != last_playing || popup_open != last_popup_open ||
            midi_open != last_midi_open || app.files.open != last_files_open ||
            app.recording != last_recording || midi_preview ||
            overlay_holding || app.overlay.selecting ||
            std::fabs(playhead_time - last_playhead_time) > 1e-6 ||
            std::fabs(meter_l - last_meter_l) > 0.001f ||
            std::fabs(meter_r - last_meter_r) > 0.001f ||
            std::fabs(app.fx.param_scroll_px - last_param_scroll_px) > 0.01f ||
            std::fabs(app.fx.plugin_scroll_px - last_plugin_scroll_px) > 0.01f;

        /* Render immediately when the UI changed this frame, even if the 60fps
         * presentation cap hasn't elapsed. Otherwise a click that toggles UI
         * state (e.g. opening the file browser) waits for the next tick and
         * only appears after the user moves the mouse. */
        if (!needs_frame || (now < next_present_time && !ui_dirty_pending)) {
            const double wake_time = needs_frame ? next_present_time
                                                 : now + kIdlePollInterval;
            if (wake_time > now) {
                const auto microseconds = static_cast<long>(
                    (wake_time - now) * 1000000.0);
                std::this_thread::sleep_for(
                    std::chrono::microseconds(microseconds));
            }
            app.prev_mouse_down = mouse_down;
            continue;
        }

        /* The cached FBO is an opaque full-window blit, so clearing the default
         * framebuffer first would just overwrite the same pixels twice. */
        if (!app.fbo.ok()) {
            glClearColor(kThemeBgWindow.r, kThemeBgWindow.g,
                         kThemeBgWindow.b, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            app.renderer.begin();
            draw_static_scene(app.renderer, app.arrangement, app.layout);
            app.renderer.flush();
        } else {
            app.fbo.draw();
        }

        setup_projection(app.fb_width, app.fb_height);

        double draw_dt = now - last_present_time;
        if (draw_dt < 0.0) draw_dt = 0.0;
        if (draw_dt > 0.1) draw_dt = 0.1;
        app.renderer.begin();
        draw_overlay(app.renderer, app.layout, app.arrangement, app.overlay,
                     playhead_time, meter_l, meter_r,
                     static_cast<float>(draw_dt), playing);
        app.ui.draw(app.renderer);
        app.renderer.flush();

        glfwSwapBuffers(window);

        last_present_time = now;
        next_present_time = now + kFrameInterval;
        have_present_state = true;
        last_mouse_x = mouse_x;
        last_mouse_y = mouse_y;
        last_mouse_down = mouse_down;
        last_playing = playing;
        last_popup_open = popup_open;
        last_midi_open = midi_open;
        last_files_open = app.files.open;
        last_recording = app.recording;
        last_playhead_time = playhead_time;
        last_meter_l = meter_l;
        last_meter_r = meter_r;
        last_param_scroll_px = app.fx.param_scroll_px;
        last_plugin_scroll_px = app.fx.plugin_scroll_px;
        ui_dirty_pending = false;
        app.prev_mouse_down = mouse_down;
    }

    if (app.recording) finish_recording(app);
    if (app.midi && app.midi->is_open()) stop_midi_preview(app);
    if (app.bridge) app.bridge->unpublish();
    nw_audio_destroy(app.audio);
    app.bridge.reset();
    app.fbo.destroy();
    app.renderer.cleanup();
    glfwDestroyWindow(window);
    glfwTerminate();
    return EXIT_SUCCESS;
}
