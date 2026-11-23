#include "render/renderer.h"

#include <GL/gl.h>
#include <cctype>
#include <cmath>
#include <cstring>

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

} // namespace

Renderer::Renderer() {
    vertices_.reserve(64 * 1024);
}

void Renderer::begin() {
    vertices_.clear();
}

void Renderer::rectf(const Rect &r, Color c) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    const float x0 = r.x, y0 = r.y;
    const float x1 = r.x + r.w, y1 = r.y + r.h;

    vertices_.push_back({x0, y0, c.r, c.g, c.b, c.a});
    vertices_.push_back({x1, y0, c.r, c.g, c.b, c.a});
    vertices_.push_back({x1, y1, c.r, c.g, c.b, c.a});
    vertices_.push_back({x0, y1, c.r, c.g, c.b, c.a});
}

void Renderer::line(float x0, float y0, float x1, float y1, float thickness, Color c) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0.0001f || thickness <= 0.0f) return;

    const float nx = (-dy / len) * (thickness * 0.5f);
    const float ny = ( dx / len) * (thickness * 0.5f);

    vertices_.push_back({x0 + nx, y0 + ny, c.r, c.g, c.b, c.a});
    vertices_.push_back({x1 + nx, y1 + ny, c.r, c.g, c.b, c.a});
    vertices_.push_back({x1 - nx, y1 - ny, c.r, c.g, c.b, c.a});
    vertices_.push_back({x0 - nx, y0 - ny, c.r, c.g, c.b, c.a});
}

void Renderer::glyph(float x, float y, char ch, Color c, int scale) {
    if (scale < 1) scale = 1;
    const unsigned char *rows = glyph_rows(static_cast<unsigned char>(ch));
    for (int ry = 0; ry < 7; ++ry) {
        unsigned char bits = rows[ry];
        for (int rx = 0; rx < 5; ++rx) {
            if (bits & (1u << (4 - rx))) {
                rectf(rect(x + rx * scale, y + ry * scale, scale, scale), c);
            }
        }
    }
}

void Renderer::text(float x, float y, const char *str, Color c, int scale) {
    if (!str) return;
    const float step = 6.0f * static_cast<float>(scale);
    for (const char *p = str; *p; ++p) {
        glyph(x, y, *p, c, scale);
        x += step;
    }
}

void Renderer::flush() {
    if (vertices_.empty()) return;

    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);

    glVertexPointer(2, GL_FLOAT, sizeof(Vertex),
                    reinterpret_cast<const void *>(&vertices_[0].x));
    glColorPointer(4, GL_FLOAT, sizeof(Vertex),
                   reinterpret_cast<const void *>(&vertices_[0].r));

    glDrawArrays(GL_QUADS, 0, static_cast<GLsizei>(vertices_.size()));

    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
}

} // namespace nw
