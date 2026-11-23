#ifndef NW_RENDERER_H
#define NW_RENDERER_H

#include <cstddef>
#include <vector>

namespace nw {

struct Color {
    float r, g, b, a;
};

inline Color rgba(float r, float g, float b, float a = 1.0f) {
    return Color{r, g, b, a};
}

struct Rect {
    float x, y, w, h;
};

inline Rect rect(float x, float y, float w, float h) {
    return Rect{x, y, w, h};
}

class Renderer {
public:
    Renderer();

    void begin();
    void flush();

    void rectf(const Rect &r, Color c);
    void line(float x0, float y0, float x1, float y1, float thickness, Color c);
    void text(float x, float y, const char *str, Color c, int scale = 2);

    int lastVertexCount() const { return static_cast<int>(vertices_.size()); }

private:
    struct Vertex {
        float x, y;
        float r, g, b, a;
    };

    void glyph(float x, float y, char ch, Color c, int scale);

    std::vector<Vertex> vertices_;
};

} // namespace nw

#endif
