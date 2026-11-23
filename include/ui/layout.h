#ifndef NW_LAYOUT_H
#define NW_LAYOUT_H

#include "render/renderer.h"

namespace nw {

inline float toolbar_height() { return 56.0f; }
inline float ruler_height() { return 28.0f; }
inline float meter_height() { return 120.0f; }

struct Layout {
    int width = 0;
    int height = 0;
    float header_width = 176.0f;
    float panel_width = 260.0f;

    Rect toolbar{};
    Rect corner{};
    Rect ruler{};
    Rect track_headers{};
    Rect arrange{};
    Rect panel{};
    Rect meters{};
};

Layout compute_layout(int width, int height);

} // namespace nw

#endif
