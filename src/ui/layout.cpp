#include "ui/layout.h"

#include <algorithm>

namespace nw {

Layout compute_layout(int width, int height) {
    Layout layout;
    layout.width = width;
    layout.height = height;

    layout.header_width = std::min(176.0f, static_cast<float>(width) * 0.24f);
    layout.panel_width = std::min(260.0f, static_cast<float>(width) * 0.30f);

    const float toolbar_h = toolbar_height();
    const float ruler_h = ruler_height();
    const float content_y = toolbar_h + ruler_h;
    const float content_h = std::max(0.0f, static_cast<float>(height) - content_y);
    const float arrange_w = std::max(1.0f, static_cast<float>(width) -
                                           layout.header_width -
                                           layout.panel_width);

    layout.toolbar = rect(0.0f, 0.0f, static_cast<float>(width), toolbar_h);
    layout.corner = rect(0.0f, toolbar_h, layout.header_width, ruler_h);
    layout.ruler = rect(layout.header_width, toolbar_h, arrange_w, ruler_h);
    layout.track_headers = rect(0.0f, content_y, layout.header_width, content_h);
    layout.arrange = rect(layout.header_width, content_y, arrange_w, content_h);
    layout.panel = rect(static_cast<float>(width) - layout.panel_width,
                        toolbar_h,
                        layout.panel_width,
                        content_h);
    layout.meters = rect(layout.panel.x + 14.0f,
                         toolbar_h + 14.0f,
                         layout.panel.w - 28.0f,
                         meter_height());

    return layout;
}

} // namespace nw
