#include "ui/layout.h"

#include <algorithm>

namespace nw {

Layout compute_layout(int width, int height) {
    Layout layout;
    layout.width = width;
    layout.height = height;

    const float w = static_cast<float>(width);
    const float h = static_cast<float>(height);
    const float sidebar = std::min(kSidebarWidth, w * 0.45f);
    const float meter_w = std::min(kMasterMeterWidth, w * 0.09f);
    layout.sidebar_width = sidebar;

    const float transport_h = kTransportHeight;
    const float ruler_h = kTimelineHeight;
    const float content_y = transport_h + ruler_h;

    const float scroll_y = h - kHScrollbarHeight - kHScrollbarMargin;
    const float master_y = scroll_y - kMasterStripMargin - kMasterStripHeight;
    const float arrange_bottom = master_y - kMasterStripMargin;
    const float content_h = std::max(0.0f, arrange_bottom - content_y);
    const float content_w = std::max(0.0f, w - sidebar);
    /* The ruler stops at the meter column, but the arrangement, master strip
     * and scrollbar run to the window edge underneath the meter overlay. */
    const float ruler_w = std::max(0.0f, content_w - meter_w);

    layout.toolbar = rect(0.0f, 0.0f, w, transport_h);
    layout.corner = rect(0.0f, transport_h, sidebar, ruler_h);
    layout.ruler = rect(sidebar, transport_h, ruler_w, ruler_h);
    layout.track_headers = rect(0.0f, content_y, sidebar, content_h);
    layout.arrange = rect(sidebar, content_y, content_w, content_h);
    layout.master = rect(sidebar, master_y, content_w, kMasterStripHeight);
    layout.hscrollbar = rect(sidebar, scroll_y, content_w, kHScrollbarHeight);
    /* The meter panel starts directly below the ruler and stops at the pinned
     * master strip, including the small gutter above it. */
    layout.meters =
        rect(w - meter_w, content_y, meter_w, std::max(0.0f, master_y - content_y));

    /* The original file browser opens as a right-hand popup rather than a
     * permanently docked panel. The rect is kept here for that popup. */
    layout.file_browser = rect(std::max(0.0f, w - kFileBrowserWidth),
                               transport_h,
                               std::min(kFileBrowserWidth, w),
                               std::max(0.0f, h - transport_h));
    layout.panel = layout.master;

    return layout;
}

TrackControlLayout track_control_layout(const Rect &headers, float row_y,
                                        float track_height, bool collapsed) {
    TrackControlLayout result;
    if (headers.w < 150.0f) return result;

    const float control_x = headers.x + kTrackSidebarInset;
    const float control_w = headers.w - 2.0f * kTrackSidebarInset;
    const float visible_bottom = headers.y + headers.h;
    /* Anchor controls to the full strip, not to the visible remainder of a
     * partially clipped strip at the bottom of the viewport. */
    const float track_bottom = row_y + track_height;

    const float pan_y = track_bottom - kTrackPanBottomOffset;
    result.show_pan = !collapsed && track_height >= 110.0f &&
                      pan_y >= headers.y &&
                      pan_y + kTrackControlSliderHeight <= visible_bottom;
    if (result.show_pan) {
        result.pan = rect(control_x, pan_y, control_w,
                          kTrackControlSliderHeight);
    }

    const float vol_y = track_bottom - kTrackVolBottomOffset;
    const float min_height = collapsed ? 60.0f : 110.0f;
    result.show_vol = track_height >= min_height && vol_y >= headers.y &&
                      vol_y + kTrackControlSliderHeight <= visible_bottom;
    if (result.show_vol) {
        result.vol = rect(control_x, vol_y, control_w,
                          kTrackControlSliderHeight);
    }
    return result;
}

Rect clamp_rect(const Rect &r, const Rect &bounds) {
    const float x0 = std::max(bounds.x, r.x);
    const float y0 = std::max(bounds.y, r.y);
    const float x1 = std::min(bounds.x + bounds.w, r.x + r.w);
    const float y1 = std::min(bounds.y + bounds.h, r.y + r.h);
    if (x1 <= x0 || y1 <= y0) return rect(x0, y0, 0.0f, 0.0f);
    return rect(x0, y0, x1 - x0, y1 - y0);
}

} // namespace nw
