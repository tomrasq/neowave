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

struct TrackControlLayout {
    Rect pan{};
    Rect vol{};
    bool show_pan = false;
    bool show_vol = false;
};

Layout compute_layout(int width, int height);
TrackControlLayout track_control_layout(const Rect &headers, float row_y,
                                        float track_height, bool collapsed);
Rect clamp_rect(const Rect &r, const Rect &bounds);

} // namespace nw

#endif
