#include "app_internal.h"

#include <GL/gl.h>

namespace nw {
namespace app {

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
    glEnable(GL_MULTISAMPLE);
}

void rebuild_static_layer(App &app) {
    app.arrangement.sync_from_project(app.project, app.editor->selection(),
                                      app.project.tempo);
    app.arrangement.clamp_scroll(static_cast<int>(app.layout.arrange.w),
                                 app.layout.arrange.h);
    if (app.fbo.ok()) {
        app.fbo.begin();
        app.renderer.begin();
        draw_static_scene(app.renderer, app.arrangement, app.layout);
        app.renderer.flush();
        app.fbo.end();
    }
    app.static_dirty = false;
}

} // namespace app
} // namespace nw
