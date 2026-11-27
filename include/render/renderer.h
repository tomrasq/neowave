#ifndef NW_RENDERER_H
#define NW_RENDERER_H

#include <cstddef>
#include <memory>
#include <string>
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

enum class FontId {
    Bitmap,
    Tiny,
    Small,
    /* One step below Small for compact controls such as track headers. */
    SmallButton,
    Medium,
    Large,
    Mono,
    /* Slightly larger JetBrains Mono for the transport clock readout. */
    MonoClock,
};

enum class IconId {
    Close = 1,
    Check = 2,
    Collapsed = 3,
    Expanded = 4,
    Play = 6,
    Stop = 7,
    Record = 8,
    AddTrack = 9,
    Metronome = 10,
    Menu = 11,
    ArrowLeft = 12,
    ArrowRight = 13,
    ArrowUp = 14,
    Fx = 15,
    Files = 16,
    Folder = 17,
    File = 18,
    Wave = 19,
    Loop = 20,
    Select = 21,
    Pencil = 22,
    Snap = 23,
};

class Renderer {
public:
    Renderer();
    ~Renderer();

    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;

    /* Must be called once after an OpenGL context is current. Falls back to
     * the built-in bitmap font and no icons when assets are unavailable. */
    bool init_fonts(std::string *error = nullptr);
    void cleanup();
    bool fonts_ready() const { return fonts_ready_; }
    bool icons_ready() const { return icon_texture_ != 0; }

    void begin();
    void flush();

    void rectf(const Rect &r, Color c);
    void rectf_rounded(const Rect &r, Color c, int radius = 1);
    void gradient_v(const Rect &r, Color top, Color bottom);
    void quad(float x0, float y0, float x1, float y1,
              float x2, float y2, float x3, float y3, Color c);
    void line(float x0, float y0, float x1, float y1, float thickness, Color c);

    void text(float x, float y, const char *str, Color c,
              FontId font = FontId::Small);
    float text_width(const char *str, FontId font = FontId::Small) const;
    float text_height(FontId font = FontId::Small) const;

    void icon(IconId id, const Rect &r, Color c);

    /* Scissor calls flush pending geometry so the clip applies immediately. */
    void scissor(const Rect &r);
    void clear_scissor();

private:
    struct Vertex {
        float x, y;
        float u, v;
        float r, g, b, a;
    };

    struct Batch {
        unsigned int texture = 0;
        std::vector<Vertex> vertices;
    };

    struct FontData;

    void append(const Vertex &vertex);
    void glyph(float x, float y, char ch, Color c);
    void bitmap_text(float x, float y, const char *str, Color c);
    void textured_text(float x, float y, const char *str, Color c,
                       const FontData &font);

    std::vector<Batch> batches_;
    unsigned int current_texture_ = 0;

    std::vector<std::shared_ptr<FontData>> fonts_;
    std::vector<std::vector<unsigned char>> font_sources_;
    unsigned int icon_texture_ = 0;
    bool fonts_ready_ = false;
};

} // namespace nw

#endif
