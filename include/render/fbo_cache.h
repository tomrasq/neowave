#ifndef NW_FBO_CACHE_H
#define NW_FBO_CACHE_H

namespace nw {
class Color;

class FboCache {
public:
    FboCache();
    ~FboCache();

    bool init(int width, int height);
    void resize(int width, int height);
    void destroy();
    bool ok() const { return ok_; }

    void begin();
    void end();
    void draw();

    int width() const { return width_; }
    int height() const { return height_; }

private:
    bool load_extensions();

    bool ok_ = false;
    int width_ = 0;
    int height_ = 0;

    unsigned int fbo_ = 0;
    unsigned int texture_ = 0;
    unsigned int fbo_target_ = 0;
    unsigned int color_attachment_ = 0;
    unsigned int framebuffer_complete_ = 0;
    unsigned int framebuffer_binding_ = 0;
    int prev_fbo_ = 0;

    void (*gen_framebuffers_)(int, unsigned int *) = nullptr;
    void (*delete_framebuffers_)(int, const unsigned int *) = nullptr;
    void (*bind_framebuffer_)(unsigned int, unsigned int) = nullptr;
    void (*framebuffer_texture_2d_)(unsigned int, unsigned int, unsigned int,
                                    unsigned int, int) = nullptr;
    unsigned int (*check_framebuffer_status_)(unsigned int) = nullptr;
};

} // namespace nw

#endif
