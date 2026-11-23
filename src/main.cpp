#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <GL/gl.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "audio/engine.h"
#include "audio/project_bridge.h"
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
};

ProjectModel make_demo_project() {
    ProjectModel project;
    project.tempo = 120.0;

    TrackModel track;
    track.id = project.allocate_id();
    track.name = "DEMO";

    ClipModel clip;
    clip.id = project.allocate_id();
    clip.kind = ClipKind::Audio;
    clip.start_time = 0.0;
    clip.offset = 0.0;
    clip.duration = 2.0;
    clip.active_length = DEFAULT_SAMPLE_RATE * 2;
    clip.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    clip.audio_channels = 1;
    clip.audio_left.resize(static_cast<std::size_t>(clip.active_length));

    for (std::size_t i = 0; i < clip.audio_left.size(); ++i) {
        const double phase = 2.0 * 3.141592653589793 *
                             (220.0 * static_cast<double>(i) /
                              static_cast<double>(DEFAULT_SAMPLE_RATE));
        clip.audio_left[i] = static_cast<float>(0.2 * std::sin(phase));
    }

    track.clips.push_back(clip);
    project.tracks.push_back(track);
    return project;
}

App *app_from_window(GLFWwindow *window) {
    return static_cast<App *>(glfwGetWindowUserPointer(window));
}

void error_callback(int error, const char *description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
}

void key_callback(GLFWwindow *window, int key, int scancode, int action, int mods) {
    (void)scancode;
    (void)mods;
    if (action != GLFW_PRESS) return;

    App *app = app_from_window(window);
    if (!app || !app->audio) return;

    switch (key) {
    case GLFW_KEY_ESCAPE:
        glfwSetWindowShouldClose(window, GLFW_TRUE);
        break;

    case GLFW_KEY_SPACE: {
        const bool playing = nw_audio_playing(app->audio) == 0;
        nw_audio_set_playing(app->audio, playing ? 1 : 0);
        app->ui.set_toggle("play", playing);
        break;
    }

    case GLFW_KEY_R:
        nw_audio_reset(app->audio);
        break;

    case GLFW_KEY_LEFT:
        app->arrangement.set_scroll_beats(app->arrangement.scroll_beats() - 1.0f);
        app->static_dirty = true;
        break;

    case GLFW_KEY_RIGHT:
        app->arrangement.set_scroll_beats(app->arrangement.scroll_beats() + 1.0f);
        app->static_dirty = true;
        break;

    default:
        break;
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
}

void rebuild_static_layer(App &app) {
    if (app.fbo.ok()) {
        app.fbo.begin();
        app.renderer.begin();
        draw_static_scene(app.renderer, app.arrangement, app.layout);
        app.renderer.flush();
        app.fbo.end();
    }
    app.static_dirty = false;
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

        const bool mouse_down =
            glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        const bool clicked = mouse_down && !app.prev_mouse_down;
        const bool released = !mouse_down && app.prev_mouse_down;

        app.ui.begin(static_cast<float>(mouse_x) * sx,
                     static_cast<float>(mouse_y) * sy,
                     mouse_down, clicked, released);
        declare_ui(app);
        app.ui.end();

        if (app.static_dirty) {
            rebuild_static_layer(app);
        }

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

        const double loop_time = nw_audio_time(app.audio);
        const double wrapped_time = loop_time - std::floor(loop_time / 32.0) * 32.0;
        const bool playing = nw_audio_playing(app.audio) != 0;

        app.renderer.begin();
        draw_overlay(app.renderer, app.layout, app.arrangement, app.overlay,
                     wrapped_time, meter_l, meter_r,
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
