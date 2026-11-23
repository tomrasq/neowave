#ifndef NW_LAYOUT_H
#define NW_LAYOUT_H

#include "render/renderer.h"
#include "ui/theme.h"

namespace nw {

inline float toolbar_height() { return kTransportHeight; }
inline float ruler_height() { return kTimelineHeight; }
inline float meter_height() { return kMasterStripHeight; }

struct Layout {
    int width = 0;
    int height = 0;
    float sidebar_width = kSidebarWidth;

    Rect toolbar{};
    Rect corner{};
    Rect ruler{};
    Rect track_headers{};
    Rect arrange{};
    Rect panel{};
    Rect meters{};
    Rect master{};
    Rect hscrollbar{};
    Rect file_browser{};
};

Layout compute_layout(int width, int height);
Rect clamp_rect(const Rect &r, const Rect &bounds);

} // namespace nw

#endif
