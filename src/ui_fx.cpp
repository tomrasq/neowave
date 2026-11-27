#include "app_internal.h"

namespace nw {
namespace app {

Rect fx_rack_rect(const App &app) {
    /* Width follows the legacy 64% rule; height gets two extra percent so the
     * taller fader cards and wider section margins still fit comfortably. */
    const int width = app.fb_width * 64 / 100;
    const int height = width * 74 / 100;
    return rect(static_cast<float>((app.fb_width - width) / 2),
                static_cast<float>((app.fb_height - height) / 2),
                static_cast<float>(width), static_cast<float>(height));
}

Rect fx_plugins_rect(const App &app) {
    const Rect rack = fx_rack_rect(app);
    const Rect body = rect(rack.x + 6.0f, rack.y + 6.0f,
                           rack.w - 12.0f, rack.h - 12.0f);
    /* Grow the browser when needed so six plugin rows fit without a
     * scrollbar; it may then take more than the legacy 24% of the rack. */
    const float plugins_h = std::max(
        static_cast<float>(static_cast<int>(rack.h) * 24 / 100),
        static_cast<float>(fx_plugin_min_panel_height()));
    const float plugins_y = body.y + body.h - 4.0f - plugins_h;
    return rect(body.x + 4.0f, plugins_y, body.w - 8.0f, plugins_h);
}

FxPluginGrid fx_plugin_grid(const App &app) {
    const Rect outer = fx_plugins_rect(app);
    const FxPluginGridLayout layout = fx_plugin_grid_layout(
        static_cast<int>(app.plugins.size()), static_cast<int>(outer.w),
        static_cast<int>(outer.h));

    FxPluginGrid grid;
    grid.cols = layout.cols;
    grid.rows = layout.rows;
    /* Scrolling only moves the pixels; the column-major index mapping below
     * stays fixed so a plugin never changes column while scrolling. */
    grid.scroll_max_px = std::max(
        0, layout.content_height - static_cast<int>(outer.h));
    grid.visible_ratio = layout.content_height > 0
        ? static_cast<float>(outer.h) /
              static_cast<float>(layout.content_height)
        : 1.0f;
    return grid;
}

Rect fx_params_rect(const App &app) {
    const Rect rack = fx_rack_rect(app);
    const Rect body = rect(rack.x + 6.0f, rack.y + 6.0f,
                           rack.w - 12.0f, rack.h - 12.0f);
    const Rect plugins = fx_plugins_rect(app);
    const float section_label_y = body.y + 42.0f;
    const float top_y = section_label_y + 26.0f;
    const float panel_h = std::max(
        60.0f, plugins.y - top_y - 19.5f - kFxRegionGap);
    return rect(body.x + 4.0f + kFxChainPanelWidth + kFxRegionGap, top_y,
                std::max(120.0f, body.w - 8.0f - kFxChainPanelWidth -
                                      kFxRegionGap),
                panel_h);
}

void fx_scroll_params(App &app, double wheel_pixels) {
    if (wheel_pixels == 0.0) return;
    /* The callback has already accelerated the raw device delta. Wheel-up
     * (positive) moves toward earlier content; apply it on this event. */
    const float delta = -static_cast<float>(wheel_pixels);
    app.fx.param_scroll_px = std::max(
        0.0f, std::min(app.fx.param_scroll_px + delta,
                       app.fx.param_scroll_max_px));
}

std::string fx_format_g(float value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g", static_cast<double>(value));
    return buf;
}

/* Legacy nw_ellipsize(): keep as much of the caption as fits, then "...". */
std::string fx_ellipsize(const Renderer &renderer, const std::string &text,
                         float max_w) {
    if (renderer.text_width(text.c_str(), FontId::Small) <= max_w) return text;
    constexpr char kEllipsis[] = "...";
    const float ellipsis_w =
        renderer.text_width(kEllipsis, FontId::Small);
    if (max_w <= ellipsis_w) return kEllipsis;
    /* text_width() is monotonic in prefix length, so a binary search keeps
     * this cheap for long plugin names without changing the visible result. */
    std::size_t low = 0;
    std::size_t high = text.size();
    while (low < high) {
        const std::size_t mid = low + (high - low + 1) / 2;
        std::string candidate = text.substr(0, mid) + kEllipsis;
        if (renderer.text_width(candidate.c_str(), FontId::Small) <= max_w) {
            low = mid;
        } else {
            high = mid - 1;
        }
    }
    if (low == 0) return kEllipsis;
    return text.substr(0, low) + kEllipsis;
}

float fx_scale_button_width(const Renderer &renderer,
                            const FxScalePointDesc &point) {
    return renderer.text_width(point.label.c_str(), FontId::Small) +
           2.0f * kFxButtonPadX;
}

std::vector<FxUiControl> fx_collect_ui_controls(const Renderer &renderer,
                                                const FxPluginDesc &desc,
                                                const FxEntry &fx,
                                                float max_w,
                                                const std::string &file_label) {
    std::vector<FxUiControl> controls;
    controls.reserve(desc.controls.size() + 1);

    auto value_for = [&fx](const FxControlDesc &control) {
        for (const FxPort &port : fx.ports) {
            if (port.symbol == control.symbol) return static_cast<float>(port.value);
        }
        return control.default_value;
    };

    const float button_h =
        renderer.text_height(FontId::Small) + 2.0f * kFxButtonPadY;
    for (const FxControlDesc &control : desc.controls) {
        FxUiControl item;
        item.control = &control;

        if (!control.scale_points.empty()) {
            item.kind = FxUiControlKind::Scale;
            const std::string current =
                control.name + ": " + fx_format_g(value_for(control));
            float widest = renderer.text_width(current.c_str(), FontId::Small);
            for (const FxScalePointDesc &point : control.scale_points) {
                widest = std::max(widest, fx_scale_button_width(renderer, point));
            }
            item.pref_w = widest;
            const std::size_t count = control.scale_points.size();
            item.pref_h = 20.0f + static_cast<float>(count) * button_h +
                          std::max<std::size_t>(0, count - 1) * kFxButtonGap;
        } else if (control.toggled || control.trigger) {
            item.kind = FxUiControlKind::Toggle;
            item.pref_w = renderer.text_width(control.name.c_str(), FontId::Small) +
                          24.0f + 2.0f * kFxCellPadX;
            item.pref_h = 24.0f + 2.0f * kFxButtonPadY;
        } else if (control.max_value > control.min_value) {
            item.kind = FxUiControlKind::Fader;
            item.pref_w = kFxFaderCardWidth;
            item.pref_h = kFxFaderCardHeight;
        } else {
            item.kind = FxUiControlKind::Label;
            item.pref_w = renderer.text_width(control.name.c_str(), FontId::Small) +
                          2.0f * kFxCellPadX;
            item.pref_h = 20.0f + 2.0f * kFxButtonPadY;
        }
        item.pref_w = std::min(item.pref_w, max_w);
        controls.push_back(item);
    }

    if (desc.accepts_path && !file_label.empty()) {
        FxUiControl file;
        file.kind = FxUiControlKind::File;
        file.pref_w = renderer.text_width(file_label.c_str(), FontId::Small) +
                      2.0f * kFxButtonPadX + 48.0f;
        file.pref_w = std::min(file.pref_w, max_w);
        file.pref_h = 28.0f + 2.0f * kFxButtonPadY;
        controls.push_back(file);
    }

    std::stable_partition(controls.begin(), controls.end(),
                          [](const FxUiControl &item) {
                              return item.kind == FxUiControlKind::Fader;
                          });
    return controls;
}

void fx_layout_fader_cards(std::vector<FxUiControl> &controls,
                           std::size_t begin, std::size_t end, float x0,
                           float width, float gap) {
    float x = x0;
    float y = 0.0f;
    for (std::size_t i = begin; i < end; ++i) {
        FxUiControl &item = controls[i];
        if (x > x0 && x + item.pref_w > x0 + width) {
            x = x0;
            y += kFxFaderCardHeight + gap;
        }
        item.x = x;
        item.y = y;
        item.w = std::min(item.pref_w, width);
        item.h = kFxFaderCardHeight;
        x += item.w + gap;
    }
}

float fx_fader_group_right(const std::vector<FxUiControl> &controls,
                           std::size_t begin, std::size_t end) {
    float right = 0.0f;
    for (std::size_t i = begin; i < end; ++i) {
        right = std::max(right, controls[i].x + controls[i].w);
    }
    return right;
}

void fx_layout_discrete_controls(std::vector<FxUiControl> &controls,
                                 std::size_t begin, std::size_t end, float x0,
                                 float width, float gap) {
    float x = x0;
    float y = 0.0f;
    float row_h = 0.0f;
    for (std::size_t i = begin; i < end; ++i) {
        FxUiControl &item = controls[i];
        if (x > x0 && x + item.pref_w > x0 + width) {
            x = x0;
            y += row_h + gap;
            row_h = 0.0f;
        }
        item.x = x;
        item.y = y;
        item.w = std::min(item.pref_w, width);
        item.h = item.pref_h;
        row_h = std::max(row_h, item.h);
        x += item.w + gap;
    }
}

/* Flat right-pointing marker for the selected FX chain entry. It sits inside
 * the name's left padding, so active and inactive names share one origin. */
void draw_fx_chain_marker(Renderer &renderer, const Rect &r) {
    const float width = std::min(r.w, kFxChainMarkerWidth);
    const float height = std::min(r.h, 14.0f);
    const float center_y = r.y + r.h * 0.5f;
    const int columns = std::max(1, static_cast<int>(std::floor(width)));
    for (int column = 0; column < columns; ++column) {
        const float taper =
            1.0f - static_cast<float>(column) / static_cast<float>(columns);
        const float half_h = std::max(0.5f, taper * height * 0.5f);
        renderer.rectf(rect(std::floor(r.x) + static_cast<float>(column),
                            std::floor(center_y - half_h), 1.0f,
                            std::max(1.0f, std::ceil(half_h * 2.0f))),
                       kThemeAccentBlue);
    }
}

} // namespace app
} // namespace nw
