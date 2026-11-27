#include "render/renderer.h"

#include "render/assets.h"

#include <GL/gl.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

namespace nw {

namespace {

const unsigned char SPACE_[7]  = {0,0,0,0,0,0,0};
const unsigned char A_[7]      = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11};
const unsigned char B_[7]      = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E};
const unsigned char C_[7]      = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E};
const unsigned char D_[7]      = {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E};
const unsigned char E_[7]      = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F};
const unsigned char F_[7]      = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10};
const unsigned char G_[7]      = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F};
const unsigned char H_[7]      = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11};
const unsigned char I_[7]      = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E};
const unsigned char J_[7]      = {0x07,0x02,0x02,0x02,0x12,0x12,0x0C};
const unsigned char K_[7]      = {0x11,0x12,0x14,0x18,0x14,0x12,0x11};
const unsigned char L_[7]      = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F};
const unsigned char M_[7]      = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11};
const unsigned char N_[7]      = {0x11,0x19,0x15,0x13,0x11,0x11,0x11};
const unsigned char O_[7]      = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E};
const unsigned char P_[7]      = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10};
const unsigned char Q_[7]      = {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D};
const unsigned char R_[7]      = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11};
const unsigned char S_[7]      = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E};
const unsigned char T_[7]      = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04};
const unsigned char U_[7]      = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E};
const unsigned char V_[7]      = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04};
const unsigned char W_[7]      = {0x11,0x11,0x11,0x15,0x15,0x1B,0x11};
const unsigned char X_[7]      = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11};
const unsigned char Y_[7]      = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04};
const unsigned char Z_[7]      = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F};

const unsigned char N0_[7] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E};
const unsigned char N1_[7] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E};
const unsigned char N2_[7] = {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F};
const unsigned char N3_[7] = {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E};
const unsigned char N4_[7] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02};
const unsigned char N5_[7] = {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E};
const unsigned char N6_[7] = {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E};
const unsigned char N7_[7] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08};
const unsigned char N8_[7] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E};
const unsigned char N9_[7] = {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C};

const unsigned char COLON_[7]  = {0x00,0x04,0x04,0x00,0x04,0x04,0x00};
const unsigned char DOT_[7]    = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C};
const unsigned char MINUS_[7]  = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
const unsigned char PLUS_[7]   = {0x00,0x04,0x04,0x1F,0x04,0x04,0x00};
const unsigned char SLASH_[7]  = {0x01,0x02,0x02,0x04,0x08,0x08,0x10};
const unsigned char PCT_[7]    = {0x19,0x19,0x02,0x04,0x08,0x13,0x13};
const unsigned char LPAREN_[7] = {0x02,0x04,0x08,0x08,0x08,0x04,0x02};
const unsigned char RPAREN_[7] = {0x08,0x04,0x02,0x02,0x02,0x04,0x08};

const unsigned char *glyph_rows(unsigned char c) {
    if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
    switch (c) {
    case 'A': return A_; case 'B': return B_; case 'C': return C_; case 'D': return D_;
    case 'E': return E_; case 'F': return F_; case 'G': return G_; case 'H': return H_;
    case 'I': return I_; case 'J': return J_; case 'K': return K_; case 'L': return L_;
    case 'M': return M_; case 'N': return N_; case 'O': return O_; case 'P': return P_;
    case 'Q': return Q_; case 'R': return R_; case 'S': return S_; case 'T': return T_;
    case 'U': return U_; case 'V': return V_; case 'W': return W_; case 'X': return X_;
    case 'Y': return Y_; case 'Z': return Z_;
    case '0': return N0_; case '1': return N1_; case '2': return N2_; case '3': return N3_;
    case '4': return N4_; case '5': return N5_; case '6': return N6_; case '7': return N7_;
    case '8': return N8_; case '9': return N9_;
    case ':': return COLON_; case '.': return DOT_; case '-': return MINUS_;
    case '+': return PLUS_; case '/': return SLASH_; case '%': return PCT_;
    case '(': return LPAREN_; case ')': return RPAREN_;
    default: return SPACE_;
    }
}

constexpr int kFontAtlasSize = 512;

struct IconUv {
    float u0, v0, u1, v1;
};

const IconUv kIconUvs[24] = {
    {0.0f, 0.0f, 0.0f, 0.0f},
    {0.000000f, 0.000000f, 0.125000f, 0.125000f},
    {0.125000f, 0.000000f, 0.250000f, 0.125000f},
    {0.250000f, 0.000000f, 0.375000f, 0.125000f},
    {0.375000f, 0.000000f, 0.500000f, 0.125000f},
    {0.0f, 0.0f, 0.0f, 0.0f},
    {0.500000f, 0.000000f, 0.625000f, 0.125000f},
    {0.625000f, 0.000000f, 0.750000f, 0.125000f},
    {0.750000f, 0.000000f, 0.875000f, 0.125000f},
    {0.875000f, 0.000000f, 1.000000f, 0.125000f},
    {0.000000f, 0.125000f, 0.125000f, 0.250000f},
    {0.125000f, 0.125000f, 0.250000f, 0.250000f},
    {0.250000f, 0.125000f, 0.375000f, 0.250000f},
    {0.375000f, 0.125000f, 0.500000f, 0.250000f},
    {0.500000f, 0.125000f, 0.625000f, 0.250000f},
    {0.625000f, 0.125000f, 0.750000f, 0.250000f},
    {0.750000f, 0.125000f, 0.875000f, 0.250000f},
    {0.875000f, 0.125000f, 1.000000f, 0.250000f},
    {0.000000f, 0.250000f, 0.125000f, 0.375000f},
    {0.125000f, 0.250000f, 0.250000f, 0.375000f},
    {0.250000f, 0.250000f, 0.375000f, 0.375000f},
    {0.375000f, 0.250000f, 0.500000f, 0.375000f},
    {0.500000f, 0.250000f, 0.625000f, 0.375000f},
    {0.625000f, 0.250000f, 0.750000f, 0.375000f},
};

} // namespace

struct Renderer::FontData {
    unsigned int texture = 0;
    float ascent = 0.0f;
    int size = 0;
    stbtt_bakedchar cdata[96];
};

Renderer::Renderer() {
    fonts_.resize(7);
    batches_.reserve(32);
}

Renderer::~Renderer() {
    cleanup();
}

void Renderer::cleanup() {
    if (icon_texture_) {
        glDeleteTextures(1, &icon_texture_);
        icon_texture_ = 0;
    }
    for (std::shared_ptr<FontData> &font : fonts_) {
        if (font && font->texture) {
            glDeleteTextures(1, &font->texture);
            font->texture = 0;
        }
        font.reset();
    }
    fonts_.clear();
    font_sources_.clear();
    batches_.clear();
    fonts_ready_ = false;
}

bool Renderer::init_fonts(std::string *error) {
    cleanup();
    fonts_.resize(8);

    std::vector<unsigned char> sans_data;
    if (!read_asset("Inter_24pt-Regular.ttf", &sans_data, error)) return false;

    struct FontSpec {
        FontId id;
        const char *path;
        int size;
    };
    const FontSpec specs[] = {
        {FontId::Tiny, "Inter_24pt-Regular.ttf", 13},
        {FontId::Small, "Inter_24pt-Regular.ttf", 16},
        {FontId::SmallButton, "Inter_24pt-Regular.ttf", 15},
        {FontId::Medium, "Inter_24pt-Regular.ttf", 20},
        {FontId::Large, "Inter_24pt-Regular.ttf", 32},
        {FontId::MonoClock, "JetBrainsMono-Regular.ttf", 26},
    };

    for (const FontSpec &spec : specs) {
        std::vector<unsigned char> bytes;
        if (!read_asset(spec.path, &bytes, error)) return false;

        std::vector<unsigned char> bitmap(kFontAtlasSize * kFontAtlasSize);
        auto font = std::make_shared<FontData>();
        const int packed = stbtt_BakeFontBitmap(
            bytes.data(), 0, static_cast<float>(spec.size),
            bitmap.data(), kFontAtlasSize, kFontAtlasSize, 32, 96,
            font->cdata);
        if (packed <= 0) {
            if (error) *error = std::string("could not bake ") + spec.path;
            return false;
        }

        glGenTextures(1, &font->texture);
        glBindTexture(GL_TEXTURE_2D, font->texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, kFontAtlasSize, kFontAtlasSize,
                     0, GL_ALPHA, GL_UNSIGNED_BYTE, bitmap.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
        glBindTexture(GL_TEXTURE_2D, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

        stbtt_fontinfo info;
        if (stbtt_InitFont(&info, bytes.data(), 0)) {
            int ascent = 0;
            int descent = 0;
            int gap = 0;
            stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
            font->ascent = static_cast<float>(ascent) *
                           stbtt_ScaleForPixelHeight(&info,
                                                     static_cast<float>(spec.size));
        } else {
            font->ascent = static_cast<float>(spec.size) * 0.8f;
        }
        font->size = spec.size;
        font_sources_.push_back(std::move(bytes));
        fonts_[static_cast<std::size_t>(spec.id)] = std::move(font);
    }

    std::vector<unsigned char> mono_data;
    std::string mono_error;
    if (!read_asset("JetBrainsMono-Regular.ttf", &mono_data, &mono_error)) {
        mono_data = sans_data;
        if (error) *error = mono_error + "; using Inter for mono readouts";
    }
    {
        std::vector<unsigned char> bitmap(kFontAtlasSize * kFontAtlasSize);
        auto font = std::make_shared<FontData>();
        const int packed = stbtt_BakeFontBitmap(
            mono_data.data(), 0, 16.0f, bitmap.data(),
            kFontAtlasSize, kFontAtlasSize, 32, 96, font->cdata);
        if (packed <= 0) {
            if (error) *error = "could not bake mono font";
            return false;
        }

        glGenTextures(1, &font->texture);
        glBindTexture(GL_TEXTURE_2D, font->texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, kFontAtlasSize, kFontAtlasSize,
                     0, GL_ALPHA, GL_UNSIGNED_BYTE, bitmap.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
        glBindTexture(GL_TEXTURE_2D, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

        stbtt_fontinfo info;
        if (stbtt_InitFont(&info, mono_data.data(), 0)) {
            int ascent = 0;
            int descent = 0;
            int gap = 0;
            stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
            font->ascent = static_cast<float>(ascent) *
                           stbtt_ScaleForPixelHeight(&info, 16.0f);
        } else {
            font->ascent = 12.8f;
        }
        font->size = 16;
        font_sources_.push_back(std::move(mono_data));
        fonts_[static_cast<std::size_t>(FontId::Mono)] = std::move(font);
    }

    fonts_ready_ = true;

    std::vector<unsigned char> atlas;
    std::string icon_error;
    if (read_asset("icon_atlas.rgba", &atlas, &icon_error)) {
        if (atlas.size() == kFontAtlasSize * kFontAtlasSize * 4) {
            glGenTextures(1, &icon_texture_);
            glBindTexture(GL_TEXTURE_2D, icon_texture_);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kFontAtlasSize,
                         kFontAtlasSize, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         atlas.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
            glBindTexture(GL_TEXTURE_2D, 0);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        } else if (error) {
            *error = icon_error + "; unexpected icon atlas size";
        }
    } else if (error) {
        *error = icon_error;
    }

    return true;
}

void Renderer::begin() {
    batches_.clear();
    current_texture_ = 0;
}

void Renderer::append(const Vertex &vertex) {
    if (batches_.empty() || batches_.back().texture != current_texture_) {
        Batch batch;
        batch.texture = current_texture_;
        batch.vertices.reserve(4096);
        batches_.push_back(std::move(batch));
    }
    batches_.back().vertices.push_back(vertex);
}

void Renderer::rectf(const Rect &r, Color c) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    const float x0 = r.x, y0 = r.y;
    const float x1 = r.x + r.w, y1 = r.y + r.h;

    append({x0, y0, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
    append({x1, y0, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
    append({x1, y1, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
    append({x0, y1, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
}

void Renderer::rectf_rounded(const Rect &r, Color c, int radius) {
    if (radius < 1 || r.w < 3.0f || r.h < 3.0f) {
        rectf(r, c);
        return;
    }
    if (r.w < static_cast<float>(2 * radius + 1) ||
        r.h < static_cast<float>(2 * radius + 1)) {
        rectf(r, c);
        return;
    }
    const float rad = static_cast<float>(radius);
    /* Tile non-overlapping strips. Overlapping translucent quads would
     * blend twice across the middle and leave a visible darker band. */
    rectf(rect(r.x + rad, r.y, r.w - 2.0f * rad, r.h), c);
    rectf(rect(r.x, r.y + rad, rad, r.h - 2.0f * rad), c);
    rectf(rect(r.x + r.w - rad, r.y + rad, rad, r.h - 2.0f * rad), c);
}

void Renderer::gradient_v(const Rect &r, Color top, Color bottom) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    const int slices = std::max(1, static_cast<int>(std::ceil(r.h)));
    for (int i = 0; i < slices; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(slices);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(slices);
        const float t = (t0 + t1) * 0.5f;
        const Color c = rgba(top.r + (bottom.r - top.r) * t,
                             top.g + (bottom.g - top.g) * t,
                             top.b + (bottom.b - top.b) * t,
                             top.a + (bottom.a - top.a) * t);
        rectf(rect(r.x, r.y + r.h * t0, r.w, r.h * (t1 - t0) + 0.5f), c);
    }
}

void Renderer::quad(float x0, float y0, float x1, float y1,
                    float x2, float y2, float x3, float y3, Color c) {
    append({x0, y0, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
    append({x1, y1, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
    append({x2, y2, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
    append({x3, y3, 0.0f, 0.0f, c.r, c.g, c.b, c.a});
}

void Renderer::line(float x0, float y0, float x1, float y1,
                    float thickness, Color c) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0.0001f || thickness <= 0.0f) return;

    const float nx = (-dy / len) * (thickness * 0.5f);
    const float ny = ( dx / len) * (thickness * 0.5f);

    quad(x0 + nx, y0 + ny, x1 + nx, y1 + ny,
         x1 - nx, y1 - ny, x0 - nx, y0 - ny, c);
}

void Renderer::glyph(float x, float y, char ch, Color c) {
    const unsigned char *rows = glyph_rows(static_cast<unsigned char>(ch));
    for (int ry = 0; ry < 7; ++ry) {
        const unsigned char bits = rows[ry];
        for (int rx = 0; rx < 5; ++rx) {
            if (bits & (1u << (4 - rx))) {
                rectf(rect(x + static_cast<float>(rx), y + static_cast<float>(ry),
                           1.0f, 1.0f), c);
            }
        }
    }
}

void Renderer::bitmap_text(float x, float y, const char *str, Color c) {
    for (const char *p = str; *p; ++p) {
        glyph(x, y, *p, c);
        x += 6.0f;
    }
}

void Renderer::textured_text(float x, float y, const char *str, Color c,
                             const FontData &font) {
    if (!font.texture) {
        bitmap_text(x, y, str, c);
        return;
    }

    const float baseline = y + font.ascent;
    const unsigned int previous_texture = current_texture_;
    current_texture_ = font.texture;

    for (const char *p = str; *p; ++p) {
        unsigned char ch = static_cast<unsigned char>(*p);
        if (ch < 32 || ch > 127) ch = '?';
        const stbtt_bakedchar &bc = font.cdata[ch - 32];

        const float x0 = x + bc.xoff;
        const float y0 = baseline + bc.yoff;
        const float x1 = x0 + (bc.x1 - bc.x0);
        const float y1 = y0 + (bc.y1 - bc.y0);
        const float u0 = bc.x0 / static_cast<float>(kFontAtlasSize);
        const float v0 = bc.y0 / static_cast<float>(kFontAtlasSize);
        const float u1 = bc.x1 / static_cast<float>(kFontAtlasSize);
        const float v1 = bc.y1 / static_cast<float>(kFontAtlasSize);

        append({x0, y0, u0, v0, c.r, c.g, c.b, c.a});
        append({x1, y0, u1, v0, c.r, c.g, c.b, c.a});
        append({x1, y1, u1, v1, c.r, c.g, c.b, c.a});
        append({x0, y1, u0, v1, c.r, c.g, c.b, c.a});

        x += bc.xadvance;
    }
    current_texture_ = previous_texture;
}

void Renderer::text(float x, float y, const char *str, Color c, FontId font) {
    if (!str || !*str) return;
    if (font == FontId::Bitmap || !fonts_ready_) {
        bitmap_text(x, y, str, c);
        return;
    }
    const std::size_t index = static_cast<std::size_t>(font);
    if (index >= fonts_.size() || !fonts_[index]) {
        bitmap_text(x, y, str, c);
        return;
    }
    textured_text(x, y, str, c, *fonts_[index]);
}

float Renderer::text_width(const char *str, FontId font) const {
    if (!str) return 0.0f;
    if (font == FontId::Bitmap || !fonts_ready_) {
        return static_cast<float>(std::strlen(str)) * 6.0f;
    }
    const std::size_t index = static_cast<std::size_t>(font);
    if (index >= fonts_.size() || !fonts_[index]) {
        return static_cast<float>(std::strlen(str)) * 6.0f;
    }
    const FontData &data = *fonts_[index];
    float width = 0.0f;
    for (const char *p = str; *p; ++p) {
        unsigned char ch = static_cast<unsigned char>(*p);
        if (ch < 32 || ch > 127) ch = '?';
        width += data.cdata[ch - 32].xadvance;
    }
    return width;
}

float Renderer::text_height(FontId font) const {
    if (font == FontId::Bitmap || !fonts_ready_) return 7.0f;
    const std::size_t index = static_cast<std::size_t>(font);
    if (index >= fonts_.size() || !fonts_[index]) return 7.0f;
    return static_cast<float>(fonts_[index]->size);
}

void Renderer::icon(IconId id, const Rect &r, Color c) {
    const int index = static_cast<int>(id);
    if (index <= 0 || index >= 24) return;
    if (!icon_texture_) {
        rectf(rect(r.x + r.w * 0.25f, r.y + r.h * 0.25f,
                   r.w * 0.5f, r.h * 0.5f), c);
        return;
    }

    const IconUv &uv = kIconUvs[index];
    if (uv.u1 <= uv.u0 || uv.v1 <= uv.v0) return;

    const float glyph = r.w < r.h ? r.w : r.h;
    const float half = glyph * 64.0f / 24.0f * 0.5f;
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f;
    const float x0 = cx - half;
    const float x1 = cx + half;
    const float y0 = cy - half;
    const float y1 = cy + half;

    const unsigned int previous_texture = current_texture_;
    current_texture_ = icon_texture_;
    append({x0, y0, uv.u0, uv.v0, c.r, c.g, c.b, c.a});
    append({x1, y0, uv.u1, uv.v0, c.r, c.g, c.b, c.a});
    append({x1, y1, uv.u1, uv.v1, c.r, c.g, c.b, c.a});
    append({x0, y1, uv.u0, uv.v1, c.r, c.g, c.b, c.a});
    current_texture_ = previous_texture;
}

void Renderer::scissor(const Rect &r) {
    flush();
    GLint viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    const int x = std::max(viewport[0], static_cast<int>(r.x));
    const int y = std::max(viewport[1], viewport[3] - static_cast<int>(r.y + r.h));
    const int x1 = std::min(viewport[0] + viewport[2], static_cast<int>(r.x + r.w));
    const int y1 = std::min(viewport[3] - static_cast<int>(r.y),
                            viewport[1] + viewport[3]);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, std::max(0, x1 - x), std::max(0, y1 - y));
}

void Renderer::clear_scissor() {
    flush();
    glDisable(GL_SCISSOR_TEST);
}

void Renderer::flush() {
    if (batches_.empty()) return;

    /* Static layers and the live overlay both use the legacy palette's
     * translucent colors, so keep blending explicit for every batch. */
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);

    for (const Batch &batch : batches_) {
        if (batch.vertices.empty()) continue;

        if (batch.texture) {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, batch.texture);
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex),
                              reinterpret_cast<const void *>(&batch.vertices[0].u));
        } else {
            glDisable(GL_TEXTURE_2D);
        }

        glVertexPointer(2, GL_FLOAT, sizeof(Vertex),
                        reinterpret_cast<const void *>(&batch.vertices[0].x));
        glColorPointer(4, GL_FLOAT, sizeof(Vertex),
                       reinterpret_cast<const void *>(&batch.vertices[0].r));
        glDrawArrays(GL_QUADS, 0, static_cast<GLsizei>(batch.vertices.size()));

        if (batch.texture) {
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        }
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    batches_.clear();
    current_texture_ = 0;
}

} // namespace nw
