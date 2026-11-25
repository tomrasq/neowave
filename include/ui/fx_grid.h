#ifndef NW_UI_FX_GRID_H
#define NW_UI_FX_GRID_H

#include <algorithm>

namespace nw {

/* The FX plugin browser keeps a fixed six-row, three-column capacity. It only
 * scrolls once all 18 cells are full, so column membership never changes while
 * the user scrolls through a longer plugin list. */
constexpr int kFxPluginItemWidth = 340;
constexpr int kFxPluginItemHeight = 26;
constexpr int kFxPluginItemGap = 5;
constexpr int kFxPluginItemPitch = kFxPluginItemHeight + kFxPluginItemGap;
constexpr int kFxPluginPanelPadding = 2;
constexpr int kFxPluginMaxColumns = 3;
constexpr int kFxPluginVisibleRows = 6;

struct FxPluginGridLayout {
    int cols = 1;
    int rows = 0;
    int max_scroll_rows = 0;
    int content_height = kFxPluginPanelPadding * 2;
};

inline int fx_plugin_min_panel_height() {
    return kFxPluginVisibleRows * kFxPluginItemHeight +
           (kFxPluginVisibleRows - 1) * kFxPluginItemGap +
           2 * kFxPluginPanelPadding;
}

inline FxPluginGridLayout fx_plugin_grid_layout(int count, int panel_width,
                                                int panel_height) {
    FxPluginGridLayout out;
    if (count <= 0 || panel_width <= 0 || panel_height <= 0) return out;

    const int inner_w = std::max(1, panel_width - 2 * kFxPluginPanelPadding);
    const int max_cols_w = std::max(1, inner_w / kFxPluginItemWidth);
    const int needed_cols =
        (count + kFxPluginVisibleRows - 1) / kFxPluginVisibleRows;
    out.cols = std::min({needed_cols, max_cols_w, kFxPluginMaxColumns});
    out.cols = std::max(1, out.cols);
    out.rows = (count + out.cols - 1) / out.cols;
    out.max_scroll_rows = std::max(0, out.rows - kFxPluginVisibleRows);
    out.content_height =
        out.rows * kFxPluginItemHeight + (out.rows - 1) * kFxPluginItemGap +
        2 * kFxPluginPanelPadding;
    return out;
}

} // namespace nw

#endif // NW_UI_FX_GRID_H
