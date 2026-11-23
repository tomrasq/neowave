#include "render/fbo_cache.h"

#include "ui/theme.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <GL/gl.h>

#include <cstring>

#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_FRAMEBUFFER_EXT
#define GL_FRAMEBUFFER_EXT 0x8D40
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_COLOR_ATTACHMENT0_EXT
#define GL_COLOR_ATTACHMENT0_EXT 0x8CE0
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE_EXT
#define GL_FRAMEBUFFER_COMPLETE_EXT 0x8CD5
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_FRAMEBUFFER_BINDING_EXT
#define GL_FRAMEBUFFER_BINDING_EXT 0x8CA6
#endif

namespace nw {

using GenFramebuffersFn     = void (APIENTRY *)(int, unsigned int *);
using DeleteFramebuffersFn  = void (APIENTRY *)(int, const unsigned int *);
using BindFramebufferFn     = void (APIENTRY *)(unsigned int, unsigned int);
using FramebufferTextureFn  = void (APIENTRY *)(unsigned int, unsigned int,
                                                unsigned int, unsigned int, int);
using CheckFramebufferFn    = unsigned int (APIENTRY *)(unsigned int);

FboCache::FboCache() = default;

FboCache::~FboCache() {
    destroy();
}

bool FboCache::load_extensions() {
    const char *exts = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    if (!exts) return false;

    bool arb = std::strstr(exts, "GL_ARB_framebuffer_object") != nullptr;
    bool ext = std::strstr(exts, "GL_EXT_framebuffer_object") != nullptr;
    if (!arb && !ext) return false;

    if (arb) {
        fbo_target_           = GL_FRAMEBUFFER;
        color_attachment_     = GL_COLOR_ATTACHMENT0;
        framebuffer_complete_ = GL_FRAMEBUFFER_COMPLETE;
        framebuffer_binding_  = GL_FRAMEBUFFER_BINDING;

        gen_framebuffers_ =
            reinterpret_cast<GenFramebuffersFn>(glfwGetProcAddress("glGenFramebuffers"));
        delete_framebuffers_ =
            reinterpret_cast<DeleteFramebuffersFn>(glfwGetProcAddress("glDeleteFramebuffers"));
        bind_framebuffer_ =
            reinterpret_cast<BindFramebufferFn>(glfwGetProcAddress("glBindFramebuffer"));
        framebuffer_texture_2d_ =
            reinterpret_cast<FramebufferTextureFn>(glfwGetProcAddress("glFramebufferTexture2D"));
        check_framebuffer_status_ =
            reinterpret_cast<CheckFramebufferFn>(glfwGetProcAddress("glCheckFramebufferStatus"));
    } else {
        fbo_target_           = GL_FRAMEBUFFER_EXT;
        color_attachment_     = GL_COLOR_ATTACHMENT0_EXT;
        framebuffer_complete_ = GL_FRAMEBUFFER_COMPLETE_EXT;
        framebuffer_binding_  = GL_FRAMEBUFFER_BINDING_EXT;

        gen_framebuffers_ =
            reinterpret_cast<GenFramebuffersFn>(glfwGetProcAddress("glGenFramebuffersEXT"));
        delete_framebuffers_ =
            reinterpret_cast<DeleteFramebuffersFn>(glfwGetProcAddress("glDeleteFramebuffersEXT"));
        bind_framebuffer_ =
            reinterpret_cast<BindFramebufferFn>(glfwGetProcAddress("glBindFramebufferEXT"));
        framebuffer_texture_2d_ =
            reinterpret_cast<FramebufferTextureFn>(glfwGetProcAddress("glFramebufferTexture2DEXT"));
        check_framebuffer_status_ =
            reinterpret_cast<CheckFramebufferFn>(glfwGetProcAddress("glCheckFramebufferStatusEXT"));
    }

    return gen_framebuffers_ && delete_framebuffers_ && bind_framebuffer_ &&
           framebuffer_texture_2d_ && check_framebuffer_status_;
}

bool FboCache::init(int width, int height) {
    destroy();
    if (width <= 0 || height <= 0) return false;
    if (!load_extensions()) return false;

    width_ = width;
    height_ = height;

    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width_, height_, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    gen_framebuffers_(1, &fbo_);
    bind_framebuffer_(fbo_target_, fbo_);
    framebuffer_texture_2d_(fbo_target_, color_attachment_,
                            GL_TEXTURE_2D, texture_, 0);

    unsigned int status = check_framebuffer_status_(fbo_target_);
    bind_framebuffer_(fbo_target_, 0);

    if (status != framebuffer_complete_) {
        destroy();
        return false;
    }

    ok_ = true;
    return true;
}

void FboCache::resize(int width, int height) {
    if (!ok_ || (width == width_ && height == height_)) return;
    init(width, height);
}

void FboCache::destroy() {
    if (fbo_ && delete_framebuffers_) {
        bind_framebuffer_(fbo_target_, 0);
        delete_framebuffers_(1, &fbo_);
    }
    if (texture_) glDeleteTextures(1, &texture_);

    fbo_ = 0;
    texture_ = 0;
    ok_ = false;
    width_ = 0;
    height_ = 0;
}

void FboCache::begin() {
    if (!ok_) return;

    glGetIntegerv(static_cast<GLenum>(framebuffer_binding_), &prev_fbo_);

    glPushAttrib(GL_VIEWPORT_BIT | GL_TRANSFORM_BIT | GL_ENABLE_BIT |
                 GL_COLOR_BUFFER_BIT | GL_SCISSOR_BIT);

    bind_framebuffer_(fbo_target_, fbo_);
    glViewport(0, 0, width_, height_);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, width_, height_, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    glDisable(GL_SCISSOR_TEST);
    glClearColor(kThemeBgWindow.r, kThemeBgWindow.g,
                 kThemeBgWindow.b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void FboCache::end() {
    if (!ok_) return;

    glDisable(GL_SCISSOR_TEST);
    bind_framebuffer_(fbo_target_, static_cast<unsigned int>(prev_fbo_));
    glPopAttrib();
}

void FboCache::draw() {
    if (!ok_) return;

    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_TEXTURE_BIT |
                 GL_TRANSFORM_BIT | GL_VIEWPORT_BIT);

    bind_framebuffer_(fbo_target_, 0);
    glViewport(0, 0, width_, height_);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, width_, height_, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);

    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);

    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 1.0f); glVertex2f(0.0f, 0.0f);
    glTexCoord2f(1.0f, 1.0f); glVertex2f(static_cast<float>(width_), 0.0f);
    glTexCoord2f(1.0f, 0.0f); glVertex2f(static_cast<float>(width_), static_cast<float>(height_));
    glTexCoord2f(0.0f, 0.0f); glVertex2f(0.0f, static_cast<float>(height_));
    glEnd();

    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);

    glPopAttrib();
}

} // namespace nw
