#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <GL/gl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "audio/engine.h"
#include "audio/project_bridge.h"
#include "editor/editor.h"
#include "io/project_io.h"
#include "model/arrangement.h"
#include "model/project.h"
#include "render/fbo_cache.h"
#include "render/renderer.h"
#include "ui/layout.h"
#include "ui/overlay.h"
#include "ui/ui.h"

namespace {

using namespace nw;

struct App {
    GLFWwindow *window = nullptr;
    NwAudioEngine *audio = nullptr;
    ProjectModel project;
    std::unique_ptr<Editor> editor;
    std::unique_ptr<AudioBridge> bridge;

    Renderer renderer;
    FboCache fbo;
    Arrangement arrangement;
    Layout layout{};
    OverlayState overlay;
    UI ui;

    int fb_width = 0;
    int fb_height = 0;
    double last_time = 0.0;
    bool prev_mouse_down = false;
    bool static_dirty = true;
    bool ruler_scrubbing = false;
    bool rubber_band_active = false;
    float rubber_start_x = 0.0f;
    float rubber_start_y = 0.0f;
    float rubber_end_x = 0.0f;
    float rubber_end_y = 0.0f;
};

struct ClipHit {
    StableId track_id = kInvalidStableId;
    StableId clip_id = kInvalidStableId;
    DragMode mode = DragMode::None;

    bool valid() const { return track_id != kInvalidStableId &&
                                clip_id != kInvalidStableId; }
};

ClipModel make_tone_clip(ProjectModel *project, double start, double duration,
                         double frequency) {
    ClipModel clip;
    clip.id = project->allocate_id();
    clip.kind = ClipKind::Audio;
    clip.start_time = start;
    clip.offset = 0.0;
    clip.duration = duration;
    clip.active_length = seconds_to_samples(duration, DEFAULT_SAMPLE_RATE);
    clip.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    clip.audio_channels = 1;
    clip.audio_left.resize(static_cast<std::size_t>(clip.active_length));

    for (std::size_t i = 0; i < clip.audio_left.size(); ++i) {
        const double phase =
            2.0 * 3.141592653589793 * frequency *
            static_cast<double>(i) / static_cast<double>(DEFAULT_SAMPLE_RATE);
        clip.audio_left[i] = static_cast<float>(0.16 * std::sin(phase));
    }
    return clip;
}

ProjectModel make_demo_project() {
    ProjectModel project;
    project.tempo = 120.0;

    const char *names[] = {"DRUMS", "BASS", "KEYS", "LEAD"};
    const double frequencies[] = {110.0, 165.0, 330.0, 523.25};
    for (int t = 0; t < 4; ++t) {
        TrackModel track;
        track.id = project.allocate_id();
        track.name = names[t];
        track.idx = t;

        track.clips.push_back(make_tone_clip(&project, 0.0, 3.8, frequencies[t]));
        track.clips.push_back(make_tone_clip(&project, 4.0, 3.8,
                                             frequencies[t] * 1.5));
        project.tracks.push_back(track);
    }
    return project;
}

App *app_from_window(GLFWwindow *window) {
    return static_cast<App *>(glfwGetWindowUserPointer(window));
}

void error_callback(int error, const char *description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
}

void apply_edit_flags(App &app, EditFlags flags) {
    if (flags == kEditNone) return;
    if (flags & kEditStaticDirty) app.static_dirty = true;
    if (flags & kEditPublishAudio) {
        std::string error;
        if (!app.bridge || !app.bridge->publish(app.project, &error)) {
            std::fprintf(stderr, "Could not republish audio snapshot: %s\n",
                         error.c_str());
        }
    }
    if (flags & kEditFlushVoices) nw_audio_flush_voices(app.audio);
}

void cancel_active_gestures(App &app) {
    if (app.editor && app.editor->dragging()) {
        app.editor->cancel_clip_drag();
        app.static_dirty = true;
    }
    app.rubber_band_active = false;
    app.ruler_scrubbing = false;
    app.overlay.selecting = false;
}

bool point_in(const Rect &r, float x, float y) {
    return x >= r.x && y <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

float clampf(float value, float low, float high) {
    return std::max(low, std::min(high, value));
}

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
    const int index = static_cast<int>(
        std::floor((cy - a.y) / app.arrangement.track_height()));
    if (index < 0 || index >= app.arrangement.track_count()) return -1;
    return index;
}

ClipHit hit_test_clip(const App &app, float x, float y) {
    ClipHit hit;
    if (!point_in(app.layout.arrange, x, y)) return hit;

    const int track_index = track_at_y(app, y, false);
    if (track_index < 0) return hit;

    const Rect &a = app.layout.arrange;
    const float ppb = app.arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return hit;

    for (int i = app.arrangement.clip_count() - 1; i >= 0; --i) {
        const Clip &clip = app.arrangement.clip(i);
        if (clip.track != track_index) continue;

        const float left = a.x +
                           (clip.start_beat - app.arrangement.scroll_beats()) * ppb;
        const float right = left + clip.length_beats * ppb;
        const float visible_left = std::max(left, a.x);
        const float visible_right = std::min(right, a.x + a.w);
        if (x < visible_left || x > visible_right) continue;

        DragMode mode = DragMode::Move;
        if (right - left > 12.0f) {
            if (x <= left + 6.0f) mode = DragMode::TrimLeft;
            else if (x >= right - 6.0f) mode = DragMode::TrimRight;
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

Rect normalized_rect(float x0, float y0, float x1, float y1) {
    return rect(std::min(x0, x1), std::min(y0, y1),
                std::fabs(x1 - x0), std::fabs(y1 - y0));
}

void finish_rubber_band(App &app) {
    if (!app.rubber_band_active) return;
    app.rubber_band_active = false;
    app.overlay.selecting = false;

    const Rect r = normalized_rect(app.rubber_start_x, app.rubber_start_y,
                                   app.rubber_end_x, app.rubber_end_y);
    if (r.w < 4.0f || r.h < 4.0f) return;

    const double start_time = time_at_x(app, r.x);
    const double end_time = time_at_x(app, r.x + r.w);
    const int first_track = track_at_y(app, r.y, true);
    const int last_track = track_at_y(app, r.y + r.h, true);
    if (first_track < 0 || last_track < 0) return;

    app.editor->clear_selection();
    for (int i = 0; i < app.arrangement.clip_count(); ++i) {
        const Clip &clip = app.arrangement.clip(i);
        if (clip.track < first_track || clip.track > last_track) continue;
        const double clip_start = app.arrangement.time_from_beat(clip.start_beat);
        const double clip_end =
            app.arrangement.time_from_beat(clip.start_beat + clip.length_beats);
        if (clip_end < start_time || clip_start > end_time) continue;
        app.editor->select_clip(app.arrangement.track_id(clip.track),
                                clip.id, true);
    }
    app.static_dirty = true;
}

void key_callback(GLFWwindow *window, int key, int scancode, int action,
                  int mods) {
    (void)scancode;
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return;

    App *app = app_from_window(window);
    if (!app || !app->audio || !app->editor) return;
    Editor &editor = *app->editor;
    const bool press = action == GLFW_PRESS;
    const bool ctrl = (mods & (GLFW_MOD_CONTROL | GLFW_MOD_SUPER)) != 0;
    const bool shift = (mods & GLFW_MOD_SHIFT) != 0;
    const bool alt = (mods & GLFW_MOD_ALT) != 0;

    if (key == GLFW_KEY_ESCAPE) {
        cancel_active_gestures(*app);
        glfwSetWindowShouldClose(window, GLFW_TRUE);
        return;
    }

    if (press && ctrl) {
        switch (key) {
        case GLFW_KEY_Z:
            cancel_active_gestures(*app);
            if (shift) apply_edit_flags(*app, editor.redo());
            else apply_edit_flags(*app, editor.undo());
            return;
        case GLFW_KEY_Y:
            cancel_active_gestures(*app);
            apply_edit_flags(*app, editor.redo());
            return;
        case GLFW_KEY_A:
            cancel_active_gestures(*app);
            editor.select_all();
            app->static_dirty = true;
            return;
        case GLFW_KEY_C:
            editor.copy_selected();
            return;
        case GLFW_KEY_X:
            cancel_active_gestures(*app);
            apply_edit_flags(*app, editor.cut_selected());
            return;
        case GLFW_KEY_V:
            cancel_active_gestures(*app);
            apply_edit_flags(*app, editor.paste(nw_audio_time(app->audio)));
            return;
        case GLFW_KEY_D:
            cancel_active_gestures(*app);
            apply_edit_flags(*app, editor.duplicate_selected());
            return;
        default:
            break;
        }
    }

    if (press) {
        switch (key) {
        case GLFW_KEY_SPACE: {
            const bool playing = nw_audio_playing(app->audio) == 0;
            nw_audio_set_playing(app->audio, playing ? 1 : 0);
            app->ui.set_toggle("play", playing);
            return;
        }
        case GLFW_KEY_R:
            nw_audio_reset(app->audio);
            return;
        case GLFW_KEY_DELETE:
        case GLFW_KEY_BACKSPACE:
            cancel_active_gestures(*app);
            apply_edit_flags(*app, editor.delete_selected());
            return;
        case GLFW_KEY_S:
            if (!ctrl) {
                cancel_active_gestures(*app);
                apply_edit_flags(*app,
                                 editor.split_selected_at(nw_audio_time(app->audio)));
            }
            return;
        case GLFW_KEY_G:
            if (!ctrl) editor.snap().enabled = !editor.snap().enabled;
            return;
        case GLFW_KEY_B:
            if (!ctrl) {
                cancel_active_gestures(*app);
                std::string error;
                const EditFlags flags = editor.bounce_selected_midi_clip(
                    nw_audio_sample_rate(app->audio), &error);
                if (!error.empty()) {
                    std::fprintf(stderr, "Bounce failed: %s\n", error.c_str());
                }
                apply_edit_flags(*app, flags);
            }
            return;
        default:
            break;
        }
    }

    if (key == GLFW_KEY_LEFT || key == GLFW_KEY_RIGHT) {
        const float direction = key == GLFW_KEY_LEFT ? -1.0f : 1.0f;
        if (alt) {
            cancel_active_gestures(*app);
            const double step = ticks_to_seconds(editor.snap().division_ticks,
                                                 editor.project().tempo);
            apply_edit_flags(*app, editor.nudge_selected(direction * step));
        } else {
            app->arrangement.set_scroll_beats(
                app->arrangement.scroll_beats() + direction);
            app->static_dirty = true;
        }
    }
}

void setup_projection(int width, int height) {
    glViewport(0, 0, width, height);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, static_cast<double>(width),
            static_cast<double>(height), 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void declare_ui(App &app) {
    UI &ui = app.ui;
    Arrangement &arr = app.arrangement;
    Editor &editor = *app.editor;
    const Rect &panel = app.layout.panel;
    const float w = panel.w - 32.0f;
    const float x = panel.x + 16.0f;
    float y = toolbar_height() + meter_height() + 24.0f;
    const float gap = 12.0f;
    const float h = 34.0f;

    const bool playing = nw_audio_playing(app.audio) != 0;

    ui.button("play", playing ? "PAUSE" : "PLAY", rect(x, y, w, h),
              [&app](Widget &) {
                  const bool next = nw_audio_playing(app.audio) == 0;
                  nw_audio_set_playing(app.audio, next ? 1 : 0);
              });
    y += h + gap;

    ui.toggle("grid", "GRID", rect(x, y, w, h), arr.grid_visible(),
              [&app](Widget &widget) {
                  app.arrangement.set_grid_visible(widget.value_bool);
                  app.static_dirty = true;
              });
    y += h + gap;

    ui.toggle("snap", "SNAP", rect(x, y, w, h), editor.snap().enabled,
              [&app](Widget &widget) {
                  app.editor->snap().enabled = widget.value_bool;
              });
    y += h + gap;

    ui.slider("zoom", "ZOOM", rect(x, y, w, 44.0f),
              10.0f, 90.0f, arr.pixels_per_beat(),
              [&app](Widget &widget) {
                  app.arrangement.set_pixels_per_beat(widget.value);
                  app.static_dirty = true;
              });
    y += 44.0f + gap;

    const char *modes[] = {"WAVE", "BLOCK", "NOTES"};
    const float spacing = w / 3.0f;
    ui.radio_group("view", rect(x, y, w, h), modes, 3, spacing,
                   [&app](Widget &) {
                       app.arrangement.set_view_mode(app.ui.radio_selected("view"));
                       app.static_dirty = true;
                   });
    y += h + gap;

    ui.button("undo", "UNDO", rect(x, y, w / 2.0f - 3.0f, h),
              [&app](Widget &) { apply_edit_flags(app, app.editor->undo()); });
    ui.button("redo", "REDO", rect(x + w / 2.0f + 3.0f, y, w / 2.0f - 3.0f, h),
              [&app](Widget &) { apply_edit_flags(app, app.editor->redo()); });
    y += h + gap;

    ui.button("duplicate", "DUPLICATE", rect(x, y, w, h),
              [&app](Widget &) {
                  apply_edit_flags(app, app.editor->duplicate_selected());
              });

    if (Widget *widget = ui.find("undo")) widget->enabled = editor.can_undo();
    if (Widget *widget = ui.find("redo")) widget->enabled = editor.can_redo();
}

void rebuild_static_layer(App &app) {
    app.arrangement.sync_from_project(app.project, app.editor->selection(),
                                      app.project.tempo);
    if (app.fbo.ok()) {
        app.fbo.begin();
        app.renderer.begin();
        draw_static_scene(app.renderer, app.arrangement, app.layout);
        app.renderer.flush();
        app.fbo.end();
    }
    app.static_dirty = false;
}

void handle_arrange_gestures(App &app, GLFWwindow *window, float mouse_x,
                             float mouse_y, bool mouse_down, bool clicked,
                             bool released) {
    Editor &editor = *app.editor;
    const bool over_ruler = point_in(app.layout.ruler, mouse_x, mouse_y);
    const bool over_arrange = point_in(app.layout.arrange, mouse_x, mouse_y);
    const bool additive =
        glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    const bool bypass_snap =
        glfwGetKey(window, GLFW_KEY_LEFT_ALT) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;

    if (clicked && over_ruler) {
        app.ruler_scrubbing = true;
        seek_to_x(app, mouse_x);
    } else if (clicked && over_arrange) {
        const ClipHit hit = hit_test_clip(app, mouse_x, mouse_y);
        if (hit.valid()) {
            editor.select_clip(hit.track_id, hit.clip_id, additive);
            app.static_dirty = true;
            editor.begin_clip_drag(hit.track_id, hit.clip_id, hit.mode,
                                   time_at_x(app, mouse_x));
        } else {
            if (!additive) {
                editor.clear_selection();
                app.static_dirty = true;
            }
            app.rubber_band_active = true;
            app.rubber_start_x = mouse_x;
            app.rubber_start_y = mouse_y;
            app.rubber_end_x = mouse_x;
            app.rubber_end_y = mouse_y;
            app.overlay.selecting = true;
            app.overlay.selection_rect = rect(mouse_x, mouse_y, 0.0f, 0.0f);
        }
    }

    if (mouse_down && app.ruler_scrubbing) seek_to_x(app, mouse_x);

    if (mouse_down && editor.dragging()) {
        if (editor.drag_clip_to(time_at_x(app, mouse_x), bypass_snap) != kEditNone) {
            app.static_dirty = true;
        }
    }

    if (mouse_down && app.rubber_band_active) {
        app.rubber_end_x = mouse_x;
        app.rubber_end_y = mouse_y;
        app.overlay.selection_rect = normalized_rect(
            app.rubber_start_x, app.rubber_start_y, mouse_x, mouse_y);
    }

    if (released) {
        if (editor.dragging()) {
            apply_edit_flags(app, editor.end_clip_drag());
        }
        finish_rubber_band(app);
        app.ruler_scrubbing = false;
    }
}

} // namespace

int main(int argc, char **argv) {
    glfwSetErrorCallback(error_callback);
    if (glfwInit() != GLFW_TRUE) {
        std::fprintf(stderr, "Failed to initialize GLFW\n");
        return EXIT_FAILURE;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

    GLFWwindow *window = glfwCreateWindow(1680, 940,
                                          "Neowave PoC - Retained UI",
                                          nullptr, nullptr);
    if (!window) {
        std::fprintf(stderr, "Failed to create GLFW window\n");
        glfwTerminate();
        return EXIT_FAILURE;
    }

    App app;
    app.window = window;
    app.audio = nw_audio_create();
    if (!app.audio) {
        std::fprintf(stderr, "Failed to create audio engine\n");
        glfwDestroyWindow(window);
        glfwTerminate();
        return EXIT_FAILURE;
    }

    if (argc > 1) {
        std::string error;
        if (load_project(argv[1], &app.project, &error)) {
            std::printf("Loaded project: %s\n", argv[1]);
        } else {
            std::fprintf(stderr, "Could not load %s: %s\n", argv[1],
                         error.c_str());
            app.project = make_demo_project();
        }
    } else {
        app.project = make_demo_project();
    }

    app.editor = std::make_unique<Editor>(&app.project);
    app.bridge = std::make_unique<AudioBridge>(app.audio);
    std::string publish_error;
    if (!app.bridge->publish(app.project, &publish_error)) {
        std::fprintf(stderr, "Could not publish audio snapshot: %s\n",
                     publish_error.c_str());
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    glfwSetWindowSizeLimits(window, 640, 360, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwSetWindowUserPointer(window, &app);
    glfwSetKeyCallback(window, key_callback);

    glfwGetFramebufferSize(window, &app.fb_width, &app.fb_height);
    if (app.fb_width <= 0) app.fb_width = 1680;
    if (app.fb_height <= 0) app.fb_height = 940;

    app.layout = compute_layout(app.fb_width, app.fb_height);
    if (!app.fbo.init(app.fb_width, app.fb_height)) {
        std::fprintf(stderr,
                     "FBO cache unavailable; falling back to full static redraw\n");
    }

    setup_projection(app.fb_width, app.fb_height);
    app.last_time = glfwGetTime();

    while (glfwWindowShouldClose(window) == GLFW_FALSE) {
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

        nw_audio_update(app.audio, dt);
        if (app.bridge) app.bridge->reclaim();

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
        const float frame_x = static_cast<float>(mouse_x) * sx;
        const float frame_y = static_cast<float>(mouse_y) * sy;

        const bool mouse_down =
            glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        const bool clicked = mouse_down && !app.prev_mouse_down;
        const bool released = !mouse_down && app.prev_mouse_down;

        app.ui.begin(frame_x, frame_y, mouse_down, clicked, released);
        declare_ui(app);
        app.ui.end();

        handle_arrange_gestures(app, window, frame_x, frame_y,
                                mouse_down, clicked, released);

        if (app.static_dirty) rebuild_static_layer(app);

        setup_projection(app.fb_width, app.fb_height);
        glClearColor(0.055f, 0.063f, 0.086f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        if (app.fbo.ok()) {
            app.fbo.draw();
        } else {
            app.renderer.begin();
            draw_static_scene(app.renderer, app.arrangement, app.layout);
            app.renderer.flush();
        }

        setup_projection(app.fb_width, app.fb_height);

        float meter_l = 0.0f;
        float meter_r = 0.0f;
        nw_audio_meters(app.audio, &meter_l, &meter_r);

        const double playhead_time = nw_audio_time(app.audio);
        const bool playing = nw_audio_playing(app.audio) != 0;

        app.renderer.begin();
        draw_overlay(app.renderer, app.layout, app.arrangement, app.overlay,
                     playhead_time, meter_l, meter_r,
                     static_cast<float>(dt), playing);
        app.ui.draw(app.renderer);
        app.renderer.flush();

        glfwSwapBuffers(window);
        app.prev_mouse_down = mouse_down;
    }

    if (app.bridge) app.bridge->unpublish();
    nw_audio_destroy(app.audio);
    app.bridge.reset();
    app.fbo.destroy();
    glfwDestroyWindow(window);
    glfwTerminate();
    return EXIT_SUCCESS;
}
