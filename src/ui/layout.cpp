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
    layout.meters = rect(w - meter_w, content_y, meter_w, content_h);

    /* The original file browser opens as a right-hand popup rather than a
     * permanently docked panel. The rect is kept here for that popup. */
    layout.file_browser = rect(std::max(0.0f, w - kFileBrowserWidth),
                               transport_h,
                               std::min(kFileBrowserWidth, w),
                               std::max(0.0f, h - transport_h));
    layout.panel = layout.master;

    return layout;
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
