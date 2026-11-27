#include "app_internal.h"

#include <cctype>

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

namespace {

std::string fx_lower(std::string value) {
    for (char &ch : value) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return value;
}

std::vector<std::string> fx_words(const std::string &text) {
    std::vector<std::string> words;
    std::size_t index = 0;
    while (index < text.size()) {
        while (index < text.size() &&
               std::isspace(static_cast<unsigned char>(text[index]))) {
            ++index;
        }
        const std::size_t start = index;
        while (index < text.size() &&
               !std::isspace(static_cast<unsigned char>(text[index]))) {
            ++index;
        }
        if (index > start) words.push_back(text.substr(start, index - start));
    }
    return words;
}

bool fx_same_word(const std::string &a, const std::string &b) {
    const std::string left = fx_lower(a);
    const std::string right = fx_lower(b);
    if (left == right) return true;
    /* The plugin abbreviates "Oscillator" as "Osc" in port names. */
    return (left == "osc" && right == "oscillator") ||
           (left == "oscillator" && right == "osc");
}

} // namespace

std::string fx_display_label(const FxControlDesc &control) {
    const std::vector<std::string> group = fx_words(control.group);
    const std::vector<std::string> name = fx_words(control.name);
    if (group.empty() || name.empty()) return control.name;

    std::size_t matched = 0;
    while (matched < group.size() && matched < name.size() &&
           fx_same_word(name[matched], group[matched])) {
        ++matched;
    }
    if (matched == 0) return control.name;
    /* "Velocity to Amp" inside "Velocity" should read "Amp", not "to Amp". */
    if (matched < name.size() && fx_lower(name[matched]) == "to") ++matched;
    if (matched >= name.size()) return control.name;

    std::string result;
    for (std::size_t i = matched; i < name.size(); ++i) {
        if (!result.empty()) result += ' ';
        result += name[i];
    }
    return result.empty() ? control.name : result;
}

std::vector<std::string> fx_wrap_label(const Renderer &renderer,
                                       const std::string &text,
                                       float max_w) {
    max_w = std::max(8.0f, max_w);
    std::vector<std::string> lines;
    const std::vector<std::string> words = fx_words(text);
    std::string current;

    auto push_word = [&](const std::string &word) {
        if (renderer.text_width(word.c_str(), FontId::Small) <= max_w) {
            current = word;
            return;
        }
        /* Never ellipsize: split a word that cannot fit a fixed cell. */
        for (char ch : word) {
            const std::string candidate = current.empty()
                ? std::string(1, ch) : current + ch;
            if (!current.empty() &&
                renderer.text_width(candidate.c_str(), FontId::Small) > max_w) {
                lines.push_back(current);
                current.clear();
            }
            current += ch;
        }
    };

    for (const std::string &word : words) {
        if (current.empty()) {
            push_word(word);
            continue;
        }
        const std::string candidate = current + " " + word;
        if (renderer.text_width(candidate.c_str(), FontId::Small) <= max_w) {
            current = candidate;
        } else {
            lines.push_back(current);
            current.clear();
            push_word(word);
        }
    }
    if (!current.empty()) lines.push_back(current);
    if (lines.empty()) lines.push_back(text);
    return lines;
}

void fx_prepare_control_label(const Renderer &renderer, FxUiControl &item,
                              float width) {
    const bool external =
        item.kind == FxUiControlKind::Knob ||
        item.kind == FxUiControlKind::Fader ||
        item.kind == FxUiControlKind::Scale ||
        item.kind == FxUiControlKind::Label;
    if (!external) {
        item.label_lines.clear();
        item.h = item.body_h;
        item.pref_h = item.h;
        return;
    }
    item.label_lines =
        fx_wrap_label(renderer, item.label, std::max(16.0f, width - 4.0f));
    const float label_h =
        static_cast<float>(item.label_lines.size()) * kFxLabelLineH;
    item.h = item.body_h + kFxLabelGapY + label_h;
    item.pref_h = item.h;
}

std::vector<FxUiControl> fx_collect_ui_controls(const Renderer &renderer,
                                                const FxPluginDesc &desc,
                                                const FxEntry &fx,
                                                float max_w,
                                                const std::string &file_label) {
    (void)fx;
    std::vector<FxUiControl> controls;
    controls.reserve(desc.controls.size() + 1);

    const float button_h =
        renderer.text_height(FontId::Small) + 2.0f * kFxButtonPadY;
    const float fader_track_h = kFxFaderCardHeight - kFxFaderTopMargin -
                                kFxFaderBottomMargin;
    for (const FxControlDesc &control : desc.controls) {
        if (control.hidden) continue;
        FxUiControl item;
        item.control = &control;
        item.label = fx_display_label(control);

        switch (control.widget) {
        case FxWidgetKind::Knob:
            item.kind = FxUiControlKind::Knob;
            item.pref_w = kFxKnobCellW;
            item.body_h = kFxKnobBodyH;
            break;
        case FxWidgetKind::Fader:
        case FxWidgetKind::HSlider:
            item.kind = FxUiControlKind::Fader;
            item.pref_w = kFxFaderCardWidth;
            item.body_h = kFxFaderTopMargin + fader_track_h;
            break;
        case FxWidgetKind::Toggle:
        case FxWidgetKind::Button:
            item.kind = FxUiControlKind::Toggle;
            item.pref_w = renderer.text_width(item.label.c_str(), FontId::Small) +
                          24.0f + 2.0f * kFxCellPadX;
            item.body_h = 24.0f + 2.0f * kFxButtonPadY;
            break;
        case FxWidgetKind::Radio:
        case FxWidgetKind::Select:
            item.kind = FxUiControlKind::Scale;
            {
                float widest = kFxDiscreteCellW;
                for (const FxScalePointDesc &point : control.scale_points) {
                    widest = std::max(widest,
                                      fx_scale_button_width(renderer, point));
                }
                item.pref_w = widest;
                const std::size_t count = control.scale_points.size();
                item.body_h = static_cast<float>(count) * button_h +
                              std::max<std::size_t>(0, count - 1) * kFxButtonGap;
            }
            break;
        case FxWidgetKind::Default:
            if (!control.scale_points.empty()) {
                item.kind = FxUiControlKind::Scale;
                float widest = kFxDiscreteCellW;
                for (const FxScalePointDesc &point : control.scale_points) {
                    widest = std::max(widest,
                                      fx_scale_button_width(renderer, point));
                }
                item.pref_w = widest;
                const std::size_t count = control.scale_points.size();
                item.body_h = static_cast<float>(count) * button_h +
                              std::max<std::size_t>(0, count - 1) * kFxButtonGap;
            } else if (control.toggled || control.trigger) {
                item.kind = FxUiControlKind::Toggle;
                item.pref_w =
                    renderer.text_width(item.label.c_str(), FontId::Small) +
                    24.0f + 2.0f * kFxCellPadX;
                item.body_h = 24.0f + 2.0f * kFxButtonPadY;
            } else if (control.max_value > control.min_value) {
                item.kind = FxUiControlKind::Fader;
                item.pref_w = kFxFaderCardWidth;
                item.body_h = kFxFaderTopMargin + fader_track_h;
            } else {
                item.kind = FxUiControlKind::Label;
                item.pref_w =
                    renderer.text_width(item.label.c_str(), FontId::Small) +
                    2.0f * kFxCellPadX;
                item.body_h = 0.0f;
            }
            break;
        }
        item.pref_w = std::min(item.pref_w, max_w);
        fx_prepare_control_label(renderer, item, item.pref_w);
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

    return controls;
}

void fx_layout_fader_cards(std::vector<FxUiControl> &controls,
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

std::vector<FxUiGroup> fx_layout_grouped_controls(const Renderer &renderer,
                                                  std::vector<FxUiControl> &controls,
                                                  float width) {
    std::vector<FxUiGroup> groups;
    for (std::size_t i = 0; i < controls.size(); ++i) {
        const FxControlDesc *control = controls[i].control;
        const std::string label = control ? control->group : std::string();
        std::size_t group_index = groups.size();
        for (std::size_t g = 0; g < groups.size(); ++g) {
            if (groups[g].label == label) {
                group_index = g;
                break;
            }
        }
        if (group_index == groups.size()) {
            FxUiGroup group;
            group.label = label;
            groups.push_back(std::move(group));
        }
        groups[group_index].items.push_back(i);
    }

    /* Device-style balance: continuous controls are the first column and
     * discrete controls the second. A group with only one kind becomes a
     * compact grid of at most two columns. nw:order stays authoritative inside
     * each kind, with column/row as a secondary pin. */
    auto region_rank = [](FxUiControlKind kind) {
        switch (kind) {
        case FxUiControlKind::Knob:
        case FxUiControlKind::Fader:
            return 0;
        case FxUiControlKind::Scale:
        case FxUiControlKind::Toggle:
            return 1;
        case FxUiControlKind::Label:
        case FxUiControlKind::File:
            return 2;
        }
        return 2;
    };
    for (FxUiGroup &group : groups) {
        std::stable_sort(group.items.begin(), group.items.end(),
                         [&controls, region_rank](std::size_t a,
                                                  std::size_t b) {
            const int rank_a = region_rank(controls[a].kind);
            const int rank_b = region_rank(controls[b].kind);
            if (rank_a != rank_b) return rank_a < rank_b;
            const FxControlDesc *ca = controls[a].control;
            const FxControlDesc *cb = controls[b].control;
            const int order_a = ca ? ca->order : 0;
            const int order_b = cb ? cb->order : 0;
            if (order_a != order_b) return order_a < order_b;
            const int row_a = ca && ca->row >= 0 ? ca->row : 1000000;
            const int row_b = cb && cb->row >= 0 ? cb->row : 1000000;
            if (row_a != row_b) return row_a < row_b;
            const int column_a = ca && ca->column >= 0 ? ca->column : 1000000;
            const int column_b = cb && cb->column >= 0 ? cb->column : 1000000;
            if (column_a != column_b) return column_a < column_b;
            return a < b;
        });
    }

    const float max_w = std::max(40.0f, width);
    const float top = kFxGroupLabelH + kFxGroupLabelGap + kFxGroupPadding;
    auto widest_pref = [&controls](const std::vector<std::size_t> &items) {
        float widest = 0.0f;
        for (std::size_t index : items) {
            widest = std::max(widest, controls[index].pref_w);
        }
        return std::max(1.0f, widest);
    };
    auto sized_width = [&](float content_w, float label_w) {
        return std::min(max_w,
                        std::max(label_w,
                                 content_w + 2.0f * kFxGroupPadding));
    };
    auto prepare_column = [&](const std::vector<std::size_t> &items,
                              float column_w, float *row_h = nullptr) {
        for (std::size_t index : items) {
            FxUiControl &item = controls[index];
            item.w = column_w;
            fx_prepare_control_label(renderer, item, column_w);
            if (row_h) *row_h = std::max(*row_h, item.h);
        }
    };

    for (FxUiGroup &group : groups) {
        std::vector<std::size_t> continuous;
        std::vector<std::size_t> other;
        for (std::size_t index : group.items) {
            if (region_rank(controls[index].kind) == 0) continuous.push_back(index);
            else other.push_back(index);
        }

        /* The heading is painted with FontId::Medium; measuring it with Small
         * let long labels overflow into the next group's margin. */
        const float label_w =
            renderer.text_width(group.label.c_str(), FontId::Medium) +
            2.0f * kFxGroupPadding;

        if (continuous.empty() || other.empty()) {
            const std::vector<std::size_t> &items =
                continuous.empty() ? other : continuous;
            const float column_w = widest_pref(items);
            const float two_col_w =
                column_w * 2.0f + kFxGroupItemGap + 2.0f * kFxGroupPadding;
            const int columns = two_col_w <= max_w + 0.5f ? 2 : 1;
            group.w = sized_width(
                columns == 2
                    ? column_w * 2.0f + kFxGroupItemGap
                    : column_w,
                label_w);

            float row_h = 0.0f;
            prepare_column(items, column_w, &row_h);
            const std::size_t rows = columns == 2
                ? (items.size() + 1) / 2 : items.size();
            const float block_w = columns == 2
                ? column_w * 2.0f + kFxGroupItemGap : column_w;
            const float block_x =
                std::max(kFxGroupPadding, (group.w - block_w) * 0.5f);
            for (std::size_t i = 0; i < items.size(); ++i) {
                FxUiControl &item = controls[items[i]];
                int column = 0;
                const std::size_t row = columns == 2 ? i / 2 : i;
                if (columns == 2) column = static_cast<int>(i % 2);
                float x = block_x + static_cast<float>(column) *
                                        (column_w + kFxGroupItemGap);
                /* Center an unpaired final cell instead of leaving a lopsided
                 * gap on one side of the row. */
                if (columns == 2 && items.size() % 2 == 1 &&
                    i + 1 == items.size()) {
                    x = (group.w - column_w) * 0.5f;
                }
                item.x = x;
                item.y = top + static_cast<float>(row) *
                                   (row_h + kFxGroupItemGap);
            }
            group.h = top + static_cast<float>(rows) * row_h +
                      (rows > 0 ? static_cast<float>(rows - 1) *
                                      kFxGroupItemGap : 0.0f) +
                      kFxGroupPadding;
            continue;
        }

        const float left_w = widest_pref(continuous);
        const float right_w = widest_pref(other);
        const float content_w = left_w + kFxGroupItemGap + right_w;
        const bool two_columns =
            content_w + 2.0f * kFxGroupPadding <= max_w + 0.5f;
        if (two_columns) {
            group.w = sized_width(content_w, label_w);
        } else {
            group.w = sized_width(std::max(left_w, right_w), label_w);
        }

        if (two_columns) {
            prepare_column(continuous, left_w);
            prepare_column(other, right_w);
            const float block_w = content_w;
            const float block_x =
                std::max(kFxGroupPadding, (group.w - block_w) * 0.5f);
            const float right_x = block_x + left_w + kFxGroupItemGap;
            float left_h = 0.0f;
            float right_h = 0.0f;
            for (std::size_t index : continuous) {
                FxUiControl &item = controls[index];
                item.x = block_x;
                item.y = top + left_h;
                left_h += item.h + kFxGroupItemGap;
            }
            for (std::size_t index : other) {
                FxUiControl &item = controls[index];
                item.x = right_x;
                item.y = top + right_h;
                right_h += item.h + kFxGroupItemGap;
            }
            group.h = top +
                      std::max(left_h - kFxGroupItemGap,
                               right_h - kFxGroupItemGap) +
                      kFxGroupPadding;
        } else {
            const float column_w = std::max(left_w, right_w);
            prepare_column(continuous, column_w);
            prepare_column(other, column_w);
            float cursor = 0.0f;
            for (std::size_t index : continuous) {
                FxUiControl &item = controls[index];
                item.x = kFxGroupPadding;
                item.y = top + cursor;
                cursor += item.h + kFxGroupItemGap;
            }
            cursor += kFxGroupItemGap;
            for (std::size_t index : other) {
                FxUiControl &item = controls[index];
                item.x = kFxGroupPadding;
                item.y = top + cursor;
                cursor += item.h + kFxGroupItemGap;
            }
            group.h = top + cursor - kFxGroupItemGap * 2.0f +
                      kFxGroupPadding;
        }
    }

    float x = 0.0f;
    float y = 0.0f;
    float row_h = 0.0f;
    for (FxUiGroup &group : groups) {
        if (x > 0.0f && x + group.w > max_w) {
            x = 0.0f;
            y += row_h + kFxGroupGapY;
            row_h = 0.0f;
        }
        group.x = x;
        group.y = y;
        group.label_x = x;
        group.label_y = y;
        group.label_w = group.w;
        group.label_h = kFxGroupLabelH;
        for (std::size_t index : group.items) {
            controls[index].x += x;
            controls[index].y += y;
        }
        row_h = std::max(row_h, group.h);
        x += group.w + kFxGroupGapX;
    }
    return groups;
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
