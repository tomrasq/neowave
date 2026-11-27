#include "ui/ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace nw {

namespace {

constexpr float kListRowHeight = 22.0f;
/* Slider value tips stay up briefly after the last change, then disappear. */
constexpr int kValueTipFrames = 45;
/* Knobs use relative travel: a full 140px drag covers the full range, while a
 * wheel notch contributes a small normalized step. Shift divides both by five. */
constexpr float kKnobDragRangePx = 140.0f;
constexpr float kKnobWheelRangePx = 120.0f;
constexpr float kKnobFineFactor = 0.2f;
constexpr int kDoubleClickMs = 300;
constexpr float kPi = 3.14159265f;

/* Original Neowave controls have no border: draw_frame() paints a single
 * translucent line along the bottom edge before the control fill. */
void bottom_shadow(Renderer &renderer, const Rect &r, Color c) {
    renderer.rectf(rect(r.x, r.y + r.h - 1.0f, r.w, 1.0f), c);
}

/* Old popups cast stacked full translucent rectangles, not a 1px line. */
void soft_shadow(Renderer &renderer, const Rect &r) {
    for (int i = 5; i >= 1; --i) {
        const float spread = static_cast<float>(i);
        const float alpha = static_cast<float>(2 + (6 - i) * 3) / 255.0f;
        renderer.rectf(rect(r.x - spread, r.y - spread + 1.0f,
                            r.w + spread * 2.0f, r.h + spread * 2.0f),
                       rgba(30.0f / 255.0f, 33.0f / 255.0f,
                            44.0f / 255.0f, alpha));
    }
}

int layer_rank(UiLayer layer) {
    return static_cast<int>(layer);
}

bool same_rect(const Rect &a, const Rect &b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

/* Keep as much of a list label as fits, then append "...". text_width() is
 * monotonic in prefix length, so the binary search stays cheap for long
 * filenames. */
std::string ellipsize(const Renderer &renderer, const std::string &text,
                      float max_w) {
    if (renderer.text_width(text.c_str(), FontId::Small) <= max_w) return text;
    constexpr char kEllipsis[] = "...";
    const float ellipsis_w = renderer.text_width(kEllipsis, FontId::Small);
    if (max_w <= ellipsis_w) return kEllipsis;
    std::size_t low = 0;
    std::size_t high = text.size();
    while (low < high) {
        const std::size_t mid = low + (high - low + 1) / 2;
        if (renderer.text_width((text.substr(0, mid) + kEllipsis).c_str(),
                                FontId::Small) <= max_w) {
            low = mid;
        } else {
            high = mid - 1;
        }
    }
    if (low == 0) return kEllipsis;
    return text.substr(0, low) + kEllipsis;
}

/* Five-point star drawn from primitives; this keeps the icon atlas untouched. */
void draw_star(Renderer &renderer, const Rect &box, Color c, bool filled) {
    const float cx = box.x + box.w * 0.5f;
    const float cy = box.y + box.h * 0.5f;
    const float outer = std::min(box.w, box.h) * 0.44f;
    const float inner = outer * 0.45f;
    float px[10];
    float py[10];
    for (int i = 0; i < 10; ++i) {
        const float angle = -3.14159265f / 2.0f +
                            static_cast<float>(i) * 3.14159265f / 5.0f;
        const float radius = (i % 2 == 0) ? outer : inner;
        px[i] = cx + std::cos(angle) * radius;
        py[i] = cy + std::sin(angle) * radius;
    }
    if (filled) {
        for (int i = 0; i < 10; i += 2) {
            renderer.line(cx, cy, px[i], py[i], 2.0f, c);
        }
    }
    for (int i = 0; i < 10; ++i) {
        const int next = (i + 1) % 10;
        renderer.line(px[i], py[i], px[next], py[next], 1.5f, c);
    }
}

/* Knobs are built from many radial quads rather than a few line segments or
 * horizontal spans. Neighbouring quads share an edge, and the app requests a
 * multisampled framebuffer, so the ring and face have smooth edges without
 * adding a widget toolkit or a custom shader. */
void draw_arc(Renderer &renderer, float cx, float cy, float radius,
              float thickness, float start_angle, float sweep, Color c) {
    if (radius <= 0.0f || thickness <= 0.0f || sweep <= 0.0f) return;
    const float inner = radius - thickness * 0.5f;
    const float outer = radius + thickness * 0.5f;
    const int segments = std::max(
        32, static_cast<int>(std::ceil(radius * sweep / 1.2f)));
    const float epsilon = 0.0035f;
    for (int i = 0; i < segments; ++i) {
        float a0 = start_angle + sweep * static_cast<float>(i) /
                                     static_cast<float>(segments);
        float a1 = start_angle + sweep * static_cast<float>(i + 1) /
                                     static_cast<float>(segments);
        if (i > 0) a0 -= epsilon;
        a1 += epsilon;
        renderer.quad(cx + std::cos(a0) * inner, cy + std::sin(a0) * inner,
                      cx + std::cos(a0) * outer, cy + std::sin(a0) * outer,
                      cx + std::cos(a1) * outer, cy + std::sin(a1) * outer,
                      cx + std::cos(a1) * inner, cy + std::sin(a1) * inner, c);
    }
}

void draw_filled_circle(Renderer &renderer, float cx, float cy, float radius,
                        Color c) {
    if (radius <= 0.0f) return;
    const int segments = std::max(
        48, static_cast<int>(std::ceil(radius * 2.0f)));
    for (int i = 0; i < segments; ++i) {
        const float a0 = kPi * 2.0f * static_cast<float>(i) /
                         static_cast<float>(segments);
        const float a1 = kPi * 2.0f * static_cast<float>(i + 1) /
                         static_cast<float>(segments);
        renderer.quad(cx, cy,
                      cx + std::cos(a0) * radius, cy + std::sin(a0) * radius,
                      cx + std::cos(a1) * radius, cy + std::sin(a1) * radius,
                      cx, cy, c);
    }
}

Rect list_trailing_rect(const Rect &r, float y) {
    return rect(r.x + r.w - 22.0f, y, 18.0f, kListRowHeight);
}

/* Slider travel is defined in normalized parameter space. For logarithmic
 * FX controls the value is exponential in t, so the inverse log is required
 * to keep the thumb under the pointer; using the linear value range here made
 * the low end look stuck and then jump. */
float normalized_value(const Widget &widget, float value) {
    const float span = widget.max_value - widget.min_value;
    if (span <= 0.0f) return 0.0f;
    float t = (value - widget.min_value) / span;
    if (widget.logarithmic && widget.min_value > 0.0f &&
        widget.max_value > widget.min_value) {
        t = std::log(std::max(value, widget.min_value) /
                     widget.min_value) /
            std::log(widget.max_value / widget.min_value);
    }
    return std::max(0.0f, std::min(1.0f, t));
}

float slider_normalized(const Widget &widget) {
    return normalized_value(widget, widget.value);
}

float value_from_normalized(const Widget &widget, float t) {
    t = std::max(0.0f, std::min(1.0f, t));
    float value = widget.min_value + t * (widget.max_value - widget.min_value);
    if (widget.logarithmic && widget.min_value > 0.0f &&
        widget.max_value > widget.min_value) {
        value = widget.min_value *
                std::pow(widget.max_value / widget.min_value, t);
    }
    if (widget.step_value > 0.0f) {
        const float steps = std::round((value - widget.min_value) /
                                       widget.step_value);
        value = widget.min_value + steps * widget.step_value;
    }
    return std::max(widget.min_value, std::min(widget.max_value, value));
}

void format_slider_value(const Widget &widget, char *out, std::size_t size) {
    int precision = widget.precision;
    /* Integer Hz hides sub-hertz movement at the bottom of a logarithmic
     * frequency fader, which makes its low end appear stuck. */
    if (widget.logarithmic && precision == 0 && widget.value < 100.0f) {
        precision = 1;
    }
    char fmt[16];
    if (precision < 0) {
        std::snprintf(fmt, sizeof(fmt), "%%.%dg", -precision);
    } else {
        std::snprintf(fmt, sizeof(fmt), "%%.%df", precision);
    }
    std::snprintf(out, size, fmt, widget.value);
}

void slider_value_text(const Widget &widget, char *out, std::size_t size) {
    format_slider_value(widget, out, size);
}

struct HorizontalSliderLayout {
    float label_w = 0.0f;
    float slider_x = 0.0f;
    float slider_w = 0.0f;
    float thumb_x = 0.0f;
    float thumb_w = 8.0f;
};

HorizontalSliderLayout horizontal_slider_layout(const Widget &widget,
                                                const Renderer &renderer) {
    HorizontalSliderLayout layout;
    const Rect &r = widget.rect;
    if (!widget.label.empty()) {
        /* nw_labeled_slider() measures the label plus a 6px gap, then
         * nw_text_at_f() draws it with its own 4px inset. */
        layout.label_w = renderer.text_width(widget.label.c_str(), FontId::Small) + 10.0f;
        layout.label_w = std::min(layout.label_w, std::max(0.0f, r.w - 24.0f));
    }
    layout.slider_x = r.x;
    layout.slider_w = r.w;
    if (layout.label_w > 0.0f) {
        layout.slider_x += layout.label_w + 6.0f;
        layout.slider_w = std::max(0.0f, layout.slider_w - layout.label_w - 6.0f);
    }
    if (layout.slider_w < 8.0f) {
        layout.slider_x = r.x;
        layout.slider_w = r.w;
    }
    const float t = slider_normalized(widget);
    layout.thumb_x = layout.slider_x +
                     t * std::max(0.0f, layout.slider_w - layout.thumb_w);
    return layout;
}

} // namespace

void UI::begin(const UiInput &input) {
    ++frame_;
    mouse_x_ = input.mouse_x;
    mouse_y_ = input.mouse_y;
    mouse_down_ = input.mouse_down;
    mouse_clicked_ = input.mouse_clicked;
    mouse_released_ = input.mouse_released;
    mods_ = input.mods;

    order_counter_ = 0;
    any_changed_ = false;
    for (Widget &widget : widgets_) {
        widget.changed = false;
        widget.seen = false;
        widget.hover = false;
    }
}

void UI::begin(float mouse_x, float mouse_y, bool mouse_down,
               bool mouse_clicked, bool mouse_released) {
    UiInput input;
    input.mouse_x = mouse_x;
    input.mouse_y = mouse_y;
    input.mouse_down = mouse_down;
    input.mouse_clicked = mouse_clicked;
    input.mouse_released = mouse_released;
    begin(input);
}

void UI::end() {
    for (Widget &widget : widgets_) {
        if (!widget.seen) widget.visible = false;
    }
    process_events();
    for (std::size_t i = 0; i < widgets_.size(); ++i) {
        widgets_[i].focused = static_cast<int>(i) == focused_;
    }
}

int UI::find_index(const char *id) const {
    if (!id) return -1;
    for (std::size_t i = 0; i < widgets_.size(); ++i) {
        if (widgets_[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

int UI::find_group_index(const char *group) const {
    if (!group) return -1;
    for (std::size_t i = 0; i < groups_.size(); ++i) {
        if (groups_[i].id == group) return static_cast<int>(i);
    }
    return -1;
}

int UI::find_popup_index(const char *id) const {
    if (!id) return -1;
    for (std::size_t i = 0; i < popups_.size(); ++i) {
        if (popups_[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

Widget *UI::find(const char *id) {
    const int index = find_index(id);
    return index >= 0 ? &widgets_[static_cast<std::size_t>(index)] : nullptr;
}

const Widget *UI::find(const char *id) const {
    const int index = find_index(id);
    return index >= 0 ? &widgets_[static_cast<std::size_t>(index)] : nullptr;
}

Widget &UI::add_or_update(const Widget &spec, bool reset_value) {
    const int index = find_index(spec.id.c_str());
    Widget *widget = nullptr;
    if (index < 0) {
        widgets_.push_back(spec);
        widget = &widgets_.back();
    } else {
        widget = &widgets_[static_cast<std::size_t>(index)];
        widget->label = spec.label;
        widget->popup_id = spec.popup_id;
        widget->rect = spec.rect;
        widget->font = spec.font;
        widget->text_color = spec.text_color;
        widget->kind = spec.kind;
        widget->layer = spec.layer;
        widget->visible = spec.visible;
        widget->enabled = spec.enabled;
        widget->min_value = spec.min_value;
        widget->max_value = spec.max_value;
        widget->group = spec.group;
        widget->option = spec.option;
        widget->icon = spec.icon;
        widget->icon_size = spec.icon_size;
        widget->active_color = spec.active_color;
        widget->transparent = spec.transparent;
        widget->align_left = spec.align_left;
        widget->text_inset_x = spec.text_inset_x;
        widget->medium_bg = spec.medium_bg;
        widget->center_text = spec.center_text;
        widget->items = spec.items;
        widget->item_icons = spec.item_icons;
        widget->item_trailing_icons = spec.item_trailing_icons;
        widget->item_trailing_always = spec.item_trailing_always;
        widget->vertical = spec.vertical;
        widget->scroll_min = spec.scroll_min;
        widget->scroll_max = spec.scroll_max;
        widget->visible_ratio = spec.visible_ratio;
        widget->compact = spec.compact;
        widget->vertical_slider = spec.vertical_slider;
        widget->precision = spec.precision;
        widget->logarithmic = spec.logarithmic;
        widget->step_value = spec.step_value;
        if (reset_value) {
            widget->value_bool = spec.value_bool;
            widget->value = spec.value;
            /* Text fields re-declare every frame from the app's buffer. Keep
             * the caret where the user moved it when the text did not change;
             * only reset to the declared position on an actual text edit. */
            const bool keep_caret =
                widget->kind == WidgetKind::TextField &&
                widget->text == spec.text;
            widget->text = spec.text;
            if (!keep_caret) widget->cursor = spec.cursor;
            widget->activation = spec.activation;
            widget->selected_item = spec.selected_item;
        }
        if (spec.on_change) widget->on_change = spec.on_change;
        if (spec.on_draw) widget->on_draw = spec.on_draw;
    }
    widget->clip_rect = current_clip_;
    widget->seen = true;
    widget->order = ++order_counter_;
    return *widget;
}

Widget &UI::button(const char *id, const char *label, Rect r,
                   std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.rect = r;
    spec.kind = WidgetKind::Button;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.on_change = std::move(on_change);
    return add_or_update(spec, false);
}

Widget &UI::custom(const char *id, Rect r,
                   std::function<void(Renderer &, const Rect &)> on_draw) {
    Widget spec;
    spec.id = id ? id : "";
    spec.rect = r;
    spec.kind = WidgetKind::Custom;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.on_draw = std::move(on_draw);
    return add_or_update(spec, false);
}

Widget &UI::icon_button(const char *id, IconId icon, Rect r,
                        std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.rect = r;
    spec.kind = WidgetKind::IconButton;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.icon = icon;
    spec.icon_size = 16;
    spec.on_change = std::move(on_change);
    return add_or_update(spec, false);
}

Widget &UI::toggle(const char *id, const char *label, Rect r, bool initial,
                   std::function<void(Widget &)> on_change) {
    return toggle(id, label, r, initial, kThemeAccent, std::move(on_change));
}

Widget &UI::toggle(const char *id, const char *label, Rect r, bool initial,
                   Color active_color,
                   std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.rect = r;
    spec.kind = WidgetKind::Toggle;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.value_bool = initial;
    spec.active_color = active_color;
    spec.on_change = std::move(on_change);
    return add_or_update(spec, true);
}

Widget &UI::slider(const char *id, const char *label, Rect r,
                   float min_value, float max_value, float initial,
                   std::function<void(Widget &)> on_change,
                   bool compact, int precision) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.rect = r;
    spec.kind = WidgetKind::Slider;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.min_value = min_value;
    spec.max_value = max_value;
    spec.value = initial;
    spec.compact = compact;
    spec.precision = std::max(0, std::min(6, precision));
    spec.on_change = std::move(on_change);
    return add_or_update(spec, true);
}

Widget &UI::vslider(const char *id, const char *label, Rect r,
                    float min_value, float max_value, float initial,
                    std::function<void(Widget &)> on_change, int precision,
                    bool logarithmic, float step_value) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.rect = r;
    spec.kind = WidgetKind::Slider;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.min_value = min_value;
    spec.max_value = max_value;
    spec.value = initial;
    spec.vertical_slider = true;
    spec.precision = std::max(-6, std::min(6, precision));
    spec.logarithmic = logarithmic;
    spec.step_value = std::max(0.0f, step_value);
    spec.on_change = std::move(on_change);
    return add_or_update(spec, true);
}

Widget &UI::knob(const char *id, const char *label, const char *unit, Rect r,
                 float min_value, float max_value, float initial,
                 float default_value,
                 std::function<void(Widget &)> on_change, int precision,
                 bool logarithmic, float step_value) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.unit = unit ? unit : "";
    spec.rect = r;
    spec.kind = WidgetKind::Knob;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.min_value = min_value;
    spec.max_value = max_value;
    spec.value = initial;
    spec.default_value = default_value;
    spec.precision = std::max(-6, std::min(6, precision));
    spec.logarithmic = logarithmic;
    spec.step_value = std::max(0.0f, step_value);
    spec.on_change = std::move(on_change);
    return add_or_update(spec, true);
}

Widget &UI::text_field(const char *id, const char *initial, Rect r,
                       std::function<void(Widget &)> on_change) {
    return text_field(id, initial, r, FontId::Small, std::move(on_change));
}

Widget &UI::text_field(const char *id, const char *initial, Rect r, FontId font,
                       std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.rect = r;
    spec.kind = WidgetKind::TextField;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.font = font;
    spec.text = initial ? initial : "";
    spec.cursor = spec.text.size();
    spec.on_change = std::move(on_change);
    return add_or_update(spec, true);
}

Widget &UI::list(const char *id, const std::vector<std::string> &items,
                 int selected, Rect r,
                 std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.rect = r;
    spec.kind = WidgetKind::List;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.items = items;
    spec.selected_item = selected;
    spec.on_change = std::move(on_change);
    return add_or_update(spec, true);
}

Widget &UI::list(const char *id, const std::vector<std::string> &items,
                 const std::vector<IconId> &icons, int selected, Rect r,
                 std::function<void(Widget &)> on_change) {
    Widget &widget = list(id, items, selected, r, std::move(on_change));
    widget.item_icons = icons;
    return widget;
}

Widget &UI::list(const char *id, const std::vector<std::string> &items,
                 const std::vector<IconId> &icons,
                 const std::vector<ListTrailingIcon> &trailing,
                 const std::vector<bool> &trailing_always, int selected,
                 Rect r, std::function<void(Widget &)> on_change) {
    Widget &widget = list(id, items, icons, selected, r, std::move(on_change));
    widget.item_trailing_icons = trailing;
    widget.item_trailing_always = trailing_always;
    return widget;
}

int UI::list_row_at(const char *id, float x, float y) const {
    const Widget *widget = find(id);
    if (!widget || widget->kind != WidgetKind::List ||
        !widget_hittable(*widget) || !contains(widget->rect, x, y) ||
        (widget->clip_rect.w > 0.0f && widget->clip_rect.h > 0.0f &&
         !contains(widget->clip_rect, x, y))) {
        return -1;
    }
    const int row = static_cast<int>(std::floor(
        (y - widget->rect.y + widget->list_scroll_px) / kListRowHeight));
    if (row < 0 || row >= static_cast<int>(widget->items.size())) return -1;
    return row;
}

int UI::list_trailing_at(const char *id, float x, float y) const {
    const Widget *widget = find(id);
    if (!widget || widget->kind != WidgetKind::List ||
        widget->item_trailing_icons.size() != widget->items.size() ||
        !widget_hittable(*widget) || !contains(widget->rect, x, y) ||
        (widget->clip_rect.w > 0.0f && widget->clip_rect.h > 0.0f &&
         !contains(widget->clip_rect, x, y))) {
        return -1;
    }
    const int row = static_cast<int>(std::floor(
        (y - widget->rect.y + widget->list_scroll_px) / kListRowHeight));
    if (row < 0 || row >= static_cast<int>(widget->items.size())) return -1;
    const float row_y = widget->rect.y +
                        static_cast<float>(row) * kListRowHeight -
                        widget->list_scroll_px;
    if (widget->item_trailing_icons[static_cast<std::size_t>(row)] ==
            ListTrailingIcon::None ||
        !contains(list_trailing_rect(widget->rect, row_y), x, y)) {
        return -1;
    }
    return row;
}

Widget &UI::menu(const char *id, const char *label, Rect r,
                 const char *popup_id,
                 std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.rect = r;
    spec.kind = WidgetKind::Menu;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.popup_id = popup_id ? popup_id : "";
    spec.on_change = std::move(on_change);
    return add_or_update(spec, false);
}

Widget &UI::scrollbar(const char *id, Rect r, float value, float min_value,
                      float max_value, bool vertical,
                      std::function<void(Widget &)> on_change,
                      float visible_ratio) {
    Widget spec;
    spec.id = id ? id : "";
    spec.rect = r;
    spec.kind = WidgetKind::ScrollBar;
    spec.layer = current_layer_;
    spec.popup_id = current_popup_;
    spec.value = value;
    spec.min_value = min_value;
    spec.max_value = max_value;
    spec.vertical = vertical;
    spec.scroll_min = min_value;
    spec.scroll_max = max_value;
    spec.visible_ratio = std::max(0.05f, std::min(1.0f, visible_ratio));
    spec.on_change = std::move(on_change);
    return add_or_update(spec, true);
}

void UI::radio_group(const char *group, Rect r, const char *const *labels,
                     int count, float spacing,
                     std::function<void(Widget &)> on_change) {
    if (!group || !labels || count <= 0) return;

    int group_index = find_group_index(group);
    if (group_index < 0) {
        RadioGroup new_group;
        new_group.id = group;
        groups_.push_back(new_group);
        group_index = static_cast<int>(groups_.size()) - 1;
    }

    RadioGroup &radio = groups_[static_cast<std::size_t>(group_index)];
    radio.option_ids.clear();

    for (int i = 0; i < count; ++i) {
        const std::string option_id = std::string(group) + ":" + std::to_string(i);
        const Rect option_rect = rect(r.x + static_cast<float>(i) * spacing,
                                      r.y, std::max(8.0f, spacing - 4.0f), r.h);

        Widget spec;
        spec.id = option_id;
        spec.label = labels[i] ? labels[i] : "";
        spec.rect = option_rect;
        spec.kind = WidgetKind::Radio;
        spec.layer = current_layer_;
        spec.popup_id = current_popup_;
        spec.group = group_index;
        spec.option = i;
        spec.on_change = on_change;

        add_or_update(spec, false);
        radio.option_ids.push_back(option_id);
    }
}

void UI::set_toggle(const char *id, bool value) {
    Widget *widget = find(id);
    if (widget) widget->value_bool = value;
}

void UI::set_text(const char *id, const std::string &text) {
    Widget *widget = find(id);
    if (!widget) return;
    widget->text = text;
    widget->cursor = std::min(widget->cursor, text.size());
}

void UI::set_list_scroll(const char *id, float scroll_px) {
    Widget *widget = find(id);
    if (widget) widget->list_scroll_px = std::max(0.0f, scroll_px);
}

float UI::list_scroll(const char *id) const {
    const Widget *widget = find(id);
    return widget ? widget->list_scroll_px : 0.0f;
}

void UI::set_radio_selected(const char *group, int selected) {
    const int group_index = find_group_index(group);
    if (group_index < 0) return;
    RadioGroup &radio = groups_[static_cast<std::size_t>(group_index)];
    if (radio.option_ids.empty()) return;
    radio.selected = std::max(
        0, std::min(selected, static_cast<int>(radio.option_ids.size()) - 1));
}

int UI::radio_selected(const char *group) const {
    const int group_index = find_group_index(group);
    return group_index >= 0 ? groups_[static_cast<std::size_t>(group_index)].selected : 0;
}

void UI::begin_layer(UiLayer layer) {
    layer_stack_.push_back({current_layer_, current_popup_});
    current_layer_ = layer;
}

void UI::end_layer() {
    if (layer_stack_.empty()) return;
    const std::pair<UiLayer, std::string> previous = layer_stack_.back();
    layer_stack_.pop_back();
    current_layer_ = previous.first;
    current_popup_ = previous.second;
}

bool UI::begin_popup(const char *id, Rect r, bool modal,
                     PopupSurface surface) {
    if (!id || !*id) return false;
    const int index = find_popup_index(id);
    if (index >= 0) {
        /* Preserve width/x set by the widget's click handler (e.g. UI::menu
         * uses widget.rect.w so the dropdown matches the button width exactly).
         * Position and height follow the current layout so callers can add a
         * gap below a button or grow the popup with its content. */
        Popup &popup = popups_[static_cast<std::size_t>(index)];
        popup.rect.y = r.y;
        popup.rect.h = r.h;
        popup.modal = popup.modal || modal;
        if (surface == PopupSurface::Panel) popup.surface = surface;
    } else {
        open_popup(id, r, modal, surface);
    }
    begin_layer(UiLayer::Popup);
    current_popup_ = id;
    return true;
}

void UI::end_popup() {
    end_layer();
}

void UI::open_popup(const char *id, Rect r, bool modal,
                    PopupSurface surface) {
    if (!id || !*id) return;
    const int index = find_popup_index(id);
    if (index >= 0) {
        Popup &popup = popups_[static_cast<std::size_t>(index)];
        popup.rect = r;
        popup.modal = popup.modal || modal;
        if (surface == PopupSurface::Panel) popup.surface = surface;
        popups_.push_back(popup);
        popups_.erase(popups_.begin() + index);
        return;
    }
    popups_.push_back({id, r, modal, surface});
}

void UI::close_popup(const char *id) {
    const int index = find_popup_index(id);
    if (index < 0) return;
    popups_.erase(popups_.begin() + index);
    for (Widget &widget : widgets_) {
        if (widget.popup_id == id) {
            widget.visible = false;
            widget.pressed = false;
        }
    }
    if (focused_ >= 0 && focused_ < static_cast<int>(widgets_.size()) &&
        widgets_[static_cast<std::size_t>(focused_)].popup_id == id) {
        focused_ = -1;
    }
}

void UI::close_top_popup() {
    if (popups_.empty()) return;
    close_popup(popups_.back().id.c_str());
}

void UI::close_all_popups() {
    while (!popups_.empty()) close_popup(popups_.back().id.c_str());
}

bool UI::popup_open(const char *id) const {
    return find_popup_index(id) >= 0;
}

bool UI::any_modal_popup() const {
    for (const Popup &popup : popups_) {
        if (popup.modal) return true;
    }
    return false;
}

void UI::bind_shortcut(const char *id, UiKey key, int mods,
                       std::function<void()> fn) {
    if (!id || !*id) return;
    for (Shortcut &shortcut : shortcuts_) {
        if (shortcut.id == id) {
            shortcut.key = key;
            shortcut.mods = mods;
            shortcut.fn = std::move(fn);
            return;
        }
    }
    shortcuts_.push_back({id, key, mods, std::move(fn)});
}

bool UI::key_event(UiKey key, int mods, bool press) {
    if (!press) return false;

    if (focused_ >= 0 && focused_ < static_cast<int>(widgets_.size())) {
        Widget &widget = widgets_[static_cast<std::size_t>(focused_)];
        if (widget.visible && widget.enabled &&
            widget.kind == WidgetKind::TextField) {
            handle_text_key(widget, key, mods);
            return true;
        }
    }

    if (any_modal_popup()) return false;

    for (const Shortcut &shortcut : shortcuts_) {
        if (shortcut.key == key && shortcut.mods == mods && shortcut.fn) {
            shortcut.fn();
            return true;
        }
    }
    return false;
}

bool UI::text_event(const char *text) {
    if (!text || !*text) return false;
    if (focused_ < 0 || focused_ >= static_cast<int>(widgets_.size())) return false;
    Widget &widget = widgets_[static_cast<std::size_t>(focused_)];
    if (!widget.visible || !widget.enabled ||
        widget.kind != WidgetKind::TextField) return false;

    for (const char *p = text; *p; ++p) {
        if (static_cast<unsigned char>(*p) < 32) continue;
        widget.text.insert(widget.cursor, 1, *p);
        ++widget.cursor;
    }
    widget.changed = true;
    widget.activation = 0;
    any_changed_ = true;
    if (widget.on_change) widget.on_change(widget);
    return true;
}

bool UI::knob_wheel(float yoffset, int mods) {
    if (yoffset == 0.0f) return false;
    for (std::size_t i = widgets_.size(); i-- > 0;) {
        Widget &widget = widgets_[i];
        if (widget.kind != WidgetKind::Knob || !widget_hittable(widget) ||
            !contains(widget.rect, mouse_x_, mouse_y_) ||
            (widget.clip_rect.w > 0.0f && widget.clip_rect.h > 0.0f &&
             !contains(widget.clip_rect, mouse_x_, mouse_y_))) {
            continue;
        }
        const float fine = (mods & kUiModShift) ? kKnobFineFactor : 1.0f;
        const float t = slider_normalized(widget) +
                        yoffset * fine / kKnobWheelRangePx;
        set_numeric_value(widget, value_from_normalized(widget, t));
        return true;
    }
    return false;
}

bool UI::wheel(float xoffset, float yoffset, int mods) {
    (void)xoffset;
    if (yoffset == 0.0f) return false;
    if (knob_wheel(yoffset, mods)) return true;

    for (std::size_t i = widgets_.size(); i-- > 0;) {
        Widget &widget = widgets_[i];
        if (widget.kind != WidgetKind::List || !widget_hittable(widget) ||
            !contains(widget.rect, mouse_x_, mouse_y_) ||
            (widget.clip_rect.w > 0.0f && widget.clip_rect.h > 0.0f &&
             !contains(widget.clip_rect, mouse_x_, mouse_y_))) {
            continue;
        }
        const float content_h =
            static_cast<float>(widget.items.size()) * kListRowHeight;
        const float max_scroll = std::max(0.0f, content_h - widget.rect.h);
        /* Input callbacks pass accelerated pixels. Wheel-up (positive) moves
         * toward earlier content, without row snapping or visual easing. */
        const float delta = -static_cast<float>(yoffset);
        const float next = std::max(
            0.0f, std::min(widget.list_scroll_px + delta, max_scroll));
        if (next == widget.list_scroll_px) return true;
        widget.list_scroll_px = next;
        return true;
    }
    return false;
}

void UI::focus(const char *id) {
    const int index = find_index(id);
    focused_ = index;
}

const char *UI::focused_id() const {
    if (focused_ < 0 || focused_ >= static_cast<int>(widgets_.size())) return nullptr;
    return widgets_[static_cast<std::size_t>(focused_)].id.c_str();
}

bool UI::text_field_focused() const {
    if (focused_ < 0 || focused_ >= static_cast<int>(widgets_.size())) return false;
    const Widget &widget = widgets_[static_cast<std::size_t>(focused_)];
    return widget.visible && widget.enabled &&
           widget.kind == WidgetKind::TextField;
}

const Widget *UI::hovered_widget() const {
    for (const Widget &widget : widgets_) {
        if (widget.hover) return &widget;
    }
    return nullptr;
}

bool UI::dragging(const char *id) const {
    if (captured_ < 0 || captured_ >= static_cast<int>(widgets_.size())) return false;
    return !id || widgets_[static_cast<std::size_t>(captured_)].id == id;
}

void UI::handle_text_key(Widget &widget, UiKey key, int mods) {
    (void)mods;
    const std::size_t size = widget.text.size();
    switch (key) {
    case UiKey::Backspace:
        if (widget.cursor > 0) {
            widget.text.erase(widget.cursor - 1, 1);
            --widget.cursor;
            widget.changed = true;
            widget.activation = 0;
            any_changed_ = true;
            if (widget.on_change) widget.on_change(widget);
        }
        break;
    case UiKey::Delete:
        if (widget.cursor < size) {
            widget.text.erase(widget.cursor, 1);
            widget.changed = true;
            widget.activation = 0;
            any_changed_ = true;
            if (widget.on_change) widget.on_change(widget);
        }
        break;
    case UiKey::Left:
        if (widget.cursor > 0) --widget.cursor;
        break;
    case UiKey::Right:
        if (widget.cursor < size) ++widget.cursor;
        break;
    case UiKey::Home:
        widget.cursor = 0;
        break;
    case UiKey::End:
        widget.cursor = size;
        break;
    case UiKey::Enter:
        widget.changed = true;
        widget.activation = 1;
        any_changed_ = true;
        if (widget.on_change) widget.on_change(widget);
        break;
    case UiKey::Escape:
        focus(nullptr);
        break;
    default:
        break;
    }
}

bool UI::contains(const Rect &r, float x, float y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

bool UI::widget_hittable(const Widget &widget) const {
    if (!widget.visible || !widget.enabled) return false;
    if (!widget.popup_id.empty()) {
        const bool open = popup_open(widget.popup_id.c_str());
        /* A menu owns its popup id but must stay clickable while closed so the
         * first press can open it. Other popup children require their owner. */
        if (widget.kind != WidgetKind::Menu && !open) return false;
        if (open && (popups_.empty() || popups_.back().id != widget.popup_id)) {
            return false;
        }
    }
    if (any_modal_popup() && widget.layer != UiLayer::Popup) return false;
    return true;
}

int UI::hit_test(float x, float y) const {
    int best = -1;
    for (std::size_t i = 0; i < widgets_.size(); ++i) {
        const Widget &widget = widgets_[i];
        if (widget.kind == WidgetKind::Custom) continue;
        if (!widget_hittable(widget)) continue;
        if (!contains(widget.rect, x, y)) continue;
        if (widget.clip_rect.w > 0.0f && widget.clip_rect.h > 0.0f &&
            !contains(widget.clip_rect, x, y)) continue;
        if (best < 0) {
            best = static_cast<int>(i);
            continue;
        }
        const Widget &current = widgets_[static_cast<std::size_t>(best)];
        const int best_rank = layer_rank(current.layer);
        const int rank = layer_rank(widget.layer);
        if (rank > best_rank || (rank == best_rank && widget.order > current.order)) {
            best = static_cast<int>(i);
        }
    }
    return best;
}

bool UI::set_numeric_value(Widget &widget, float value) {
    if (widget.max_value <= widget.min_value) return false;
    float next = std::max(widget.min_value, std::min(widget.max_value, value));
    if (widget.step_value > 0.0f) {
        const float steps = std::round((next - widget.min_value) /
                                       widget.step_value);
        next = widget.min_value + steps * widget.step_value;
        next = std::max(widget.min_value, std::min(widget.max_value, next));
    }
    if (std::fabs(next - widget.value) < 0.0001f) return false;
    widget.value = next;
    widget.changed = true;
    widget.value_tip_frame = frame_;
    any_changed_ = true;
    if (widget.on_change) widget.on_change(widget);
    return true;
}

void UI::update_slider(Widget &widget, float mouse_x, float mouse_y) {
    if (widget.max_value <= widget.min_value) return;
    float t = 0.0f;
    if (widget.vertical_slider) {
        const float span = widget.rect.h > 1.0f ? widget.rect.h : 1.0f;
        t = 1.0f - (mouse_y - widget.rect.y) / span;
    } else {
        const float span = widget.rect.w > 1.0f ? widget.rect.w : 1.0f;
        t = (mouse_x - widget.rect.x) / span;
    }
    set_numeric_value(widget, value_from_normalized(widget, t));
}

void UI::update_knob(Widget &widget, float mouse_y) {
    if (widget.max_value <= widget.min_value) return;
    const float fine = widget.drag_fine ? kKnobFineFactor : 1.0f;
    const float pixels = capture_y_ - mouse_y;
    const float start_t = normalized_value(widget, widget.drag_start_value);
    const float t = start_t + pixels * fine / kKnobDragRangePx;
    set_numeric_value(widget, value_from_normalized(widget, t));
}

void UI::update_scrollbar(Widget &widget, float mouse_x, float mouse_y) {
    if (widget.max_value <= widget.min_value) return;
    float t = 0.0f;
    if (widget.vertical) {
        const float span = widget.rect.h > 1.0f ? widget.rect.h : 1.0f;
        t = (mouse_y - widget.rect.y) / span;
    } else {
        const float span = widget.rect.w > 1.0f ? widget.rect.w : 1.0f;
        t = (mouse_x - widget.rect.x) / span;
    }
    t = std::max(0.0f, std::min(1.0f, t));
    const float next =
        widget.min_value + t * (widget.max_value - widget.min_value);
    if (std::fabs(next - widget.value) < 0.0001f) return;
    widget.value = next;
    widget.changed = true;
    any_changed_ = true;
    if (widget.on_change) widget.on_change(widget);
}

void UI::activate(Widget &widget) {
    widget.changed = true;
    any_changed_ = true;

    switch (widget.kind) {
    case WidgetKind::Toggle:
        widget.value_bool = !widget.value_bool;
        break;
    case WidgetKind::Radio:
        if (widget.group >= 0 &&
            static_cast<std::size_t>(widget.group) < groups_.size()) {
            groups_[static_cast<std::size_t>(widget.group)].selected = widget.option;
        }
        break;
    case WidgetKind::Menu:
        if (!widget.popup_id.empty()) {
            const bool was_open = popup_open(widget.popup_id.c_str());
            close_popup(widget.popup_id.c_str());
            if (!was_open) {
                open_popup(widget.popup_id.c_str(),
                           rect(widget.rect.x, widget.rect.y + widget.rect.h,
                                widget.rect.w, 120.0f), false);
            }
        }
        break;
    case WidgetKind::List:
        if (widget.selected_item >= 0) {
            widget.changed = true;
        }
        break;
    case WidgetKind::Button:
    case WidgetKind::IconButton:
    case WidgetKind::Slider:
    case WidgetKind::Knob:
    case WidgetKind::TextField:
    case WidgetKind::ScrollBar:
    case WidgetKind::Custom:
        break;
    }

    if (widget.on_change) widget.on_change(widget);
}

void UI::process_events() {
    int hover_index = -1;
    if (captured_ >= 0 && captured_ < static_cast<int>(widgets_.size()) &&
        widgets_[static_cast<std::size_t>(captured_)].visible) {
        hover_index = captured_;
    } else {
        hover_index = hit_test(mouse_x_, mouse_y_);
    }

    for (std::size_t i = 0; i < widgets_.size(); ++i) {
        widgets_[i].hover = static_cast<int>(i) == hover_index;
    }

    if (mouse_clicked_ && hover_index < 0) {
        /* A click on empty space leaves text editing: without this the tempo
         * field keeps its cleared buffer and never restores the old value. */
        focus(nullptr);
        if (!popups_.empty() && !any_modal_popup()) {
            close_top_popup();
            return;
        }
    }

    if (mouse_clicked_ && hover_index >= 0) {
        Widget &widget = widgets_[static_cast<std::size_t>(hover_index)];
        focused_ = hover_index;
        widget.pressed = true;
        capture_x_ = mouse_x_;
        capture_y_ = mouse_y_;

        const auto now = std::chrono::steady_clock::now();
        const bool double_click =
            hover_index == last_click_index_ &&
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now - last_click_time_).count() < kDoubleClickMs;
        last_click_index_ = hover_index;
        last_click_time_ = now;

        switch (widget.kind) {
        case WidgetKind::Knob:
            if (double_click) {
                set_numeric_value(widget, widget.default_value);
            } else {
                captured_ = hover_index;
                widget.drag_start_value = widget.value;
                widget.drag_fine = (mods_ & kUiModShift) != 0;
            }
            break;
        case WidgetKind::Slider:
        case WidgetKind::ScrollBar:
            captured_ = hover_index;
            if (widget.kind == WidgetKind::Slider) {
                update_slider(widget, mouse_x_, mouse_y_);
            } else {
                update_scrollbar(widget, mouse_x_, mouse_y_);
            }
            break;
        case WidgetKind::List: {
            /* Capture the list so the release uses pressed_row_. Without this
             * the generic release path activates the list with its stale
             * selected_item and the clicked row is never reported. */
            captured_ = hover_index;
            const int rows = static_cast<int>(widget.items.size());
            const int row = static_cast<int>(std::floor(
                (mouse_y_ - widget.rect.y + widget.list_scroll_px) /
                kListRowHeight));
            pressed_row_ = row >= 0 && row < rows ? row : -1;
            break;
        }
        case WidgetKind::TextField: {
            const float t = widget.rect.w > 1.0f
                ? (mouse_x_ - widget.rect.x) / widget.rect.w : 0.0f;
            widget.cursor = static_cast<std::size_t>(std::max(
                0.0f, std::min(static_cast<float>(widget.text.size()),
                               t * static_cast<float>(widget.text.size()) + 0.5f)));
            break;
        }
        case WidgetKind::Button:
        case WidgetKind::IconButton:
        case WidgetKind::Toggle:
        case WidgetKind::Radio:
        case WidgetKind::Menu:
        case WidgetKind::Custom:
            break;
        }
    } else if (mouse_down_ && captured_ >= 0 &&
               captured_ < static_cast<int>(widgets_.size())) {
        Widget &widget = widgets_[static_cast<std::size_t>(captured_)];
        if (widget.kind == WidgetKind::Slider) {
            update_slider(widget, mouse_x_, mouse_y_);
        } else if (widget.kind == WidgetKind::Knob) {
            update_knob(widget, mouse_y_);
        } else if (widget.kind == WidgetKind::ScrollBar) {
            update_scrollbar(widget, mouse_x_, mouse_y_);
        }
    }

    if (mouse_released_) {
        const int pressed_index = captured_ >= 0 ? captured_ : -1;
        if (pressed_index >= 0) {
            Widget &widget = widgets_[static_cast<std::size_t>(pressed_index)];
            if (widget.kind == WidgetKind::List && pressed_row_ >= 0) {
                widget.selected_item = pressed_row_;
                activate(widget);
            } else if (widget.kind != WidgetKind::Slider &&
                       widget.kind != WidgetKind::Knob &&
                       widget.kind != WidgetKind::ScrollBar &&
                       contains(widget.rect, mouse_x_, mouse_y_)) {
                activate(widget);
            }
            widget.pressed = false;
        } else {
            for (Widget &widget : widgets_) {
                if (!widget.pressed) continue;
                widget.pressed = false;
                if (contains(widget.rect, mouse_x_, mouse_y_)) activate(widget);
            }
        }
        captured_ = -1;
        pressed_row_ = -1;
    }

    if (!mouse_down_) {
        for (Widget &widget : widgets_) widget.pressed = false;
    }
}

void UI::draw_text_centered(Renderer &renderer, const Rect &r,
                            const char *text, Color color, FontId font) const {
    if (!text || !*text) return;
    const float tw = renderer.text_width(text, font);
    const float th = renderer.text_height(font);
    renderer.text(r.x + (r.w - tw) * 0.5f,
                  r.y + (r.h - th) * 0.5f, text, color, font);
}

void UI::draw_widget(Renderer &renderer, const Widget &widget) const {
    const Rect &r = widget.rect;
    if (r.w <= 0.0f || r.h <= 0.0f) return;

    switch (widget.kind) {
    case WidgetKind::Custom:
        if (widget.on_draw) widget.on_draw(renderer, r);
        break;

    case WidgetKind::Button:
    case WidgetKind::Menu: {
        if (widget.transparent) {
            if (widget.pressed) renderer.rectf_rounded(r, kThemeButtonActive, kUiCornerRadius);
            else if (widget.hover) renderer.rectf_rounded(r, kThemeDropdownHover, kUiCornerRadius);
        } else {
            Color bg = kThemeButton;
            if (widget.pressed) bg = kThemeButtonActive;
            else if (widget.hover) bg = kThemeButtonLight;
            bottom_shadow(renderer, r, kThemeShadow);
            renderer.rectf_rounded(r, bg, kUiCornerRadius);
        }
        if (widget.align_left) {
            renderer.text(r.x + 6.0f + widget.text_inset_x,
                          r.y + (r.h - renderer.text_height(widget.font)) * 0.5f,
                          widget.label.c_str(), widget.text_color, widget.font);
        } else {
            draw_text_centered(renderer, r, widget.label.c_str(),
                               widget.text_color, widget.font);
        }
        if (widget.kind == WidgetKind::Menu && r.w > 26.0f) {
            renderer.rectf(rect(r.x + r.w - 14.0f, r.y + r.h * 0.5f - 2.0f,
                                6.0f, 2.0f), kThemeTextDim);
        }
        break;
    }

    case WidgetKind::IconButton: {
        Color bg = kThemeButton;
        if (widget.pressed) bg = kThemeButtonActive;
        else if (widget.hover) bg = kThemeButtonLight;
        if (widget.value_bool) bg = widget.active_color;
        if (!widget.value_bool) bottom_shadow(renderer, r, kThemeShadow);
        renderer.rectf_rounded(r, bg, kUiCornerRadius);
        const float size = static_cast<float>(widget.icon_size);
        renderer.icon(widget.icon,
                      rect(r.x + (r.w - size) * 0.5f,
                           r.y + (r.h - size) * 0.5f, size, size),
                      kThemeText);
        break;
    }

    case WidgetKind::Toggle: {
        Color bg = kThemeButton;
        if (widget.value_bool) bg = widget.active_color;
        else if (widget.pressed) bg = kThemeButtonActive;
        else if (widget.hover) bg = kThemeButtonLight;
        if (!widget.value_bool) bottom_shadow(renderer, r, kThemeShadow);
        renderer.rectf_rounded(r, bg, kUiCornerRadius);
        draw_text_centered(renderer, r, widget.label.c_str(), kThemeText);
        break;
    }

    case WidgetKind::Radio: {
        Color bg = kThemeButton;
        if (widget.pressed) bg = kThemeButtonActive;
        else if (widget.hover) bg = kThemeButtonLight;
        bottom_shadow(renderer, r, kThemeShadow);
        renderer.rectf(r, bg);

        const Rect box = rect(r.x + 7.0f, r.y + (r.h - 12.0f) * 0.5f,
                              12.0f, 12.0f);
        renderer.rectf_rounded(box, kThemeBgMedium, 1);
        bottom_shadow(renderer, box, kThemeShadow);
        const bool selected =
            widget.group >= 0 &&
            static_cast<std::size_t>(widget.group) < groups_.size() &&
            groups_[static_cast<std::size_t>(widget.group)].selected == widget.option;
        if (selected) {
            renderer.rectf(rect(box.x + 3.0f, box.y + 3.0f, 6.0f, 6.0f),
                           kThemeAccentBlue);
        }
        renderer.text(r.x + 24.0f, r.y + (r.h - renderer.text_height()) * 0.5f,
                      widget.label.c_str(), kThemeText, FontId::Small);
        break;
    }

    case WidgetKind::Slider: {
        char value_buf[48];
        format_slider_value(widget, value_buf, sizeof(value_buf));

        const float t = slider_normalized(widget);

        if (widget.vertical_slider) {
            bottom_shadow(renderer, r, kThemeShadow);
            renderer.rectf(r, kThemeBgMedium);
            const float thumb_h = std::min(10.0f, std::max(4.0f, r.h * 0.12f));
            const float travel = std::max(0.0f, r.h - thumb_h);
            const float thumb_y = r.y + (1.0f - t) * travel;
            renderer.rectf(rect(r.x, thumb_y + thumb_h * 0.5f, r.w,
                                std::max(0.0f, r.y + r.h - thumb_y -
                                                thumb_h * 0.5f)),
                           kThemeSliderFill);
            renderer.rectf(rect(r.x - 1.0f, thumb_y, r.w + 2.0f, thumb_h),
                           kThemeSliderThumb);
            if (r.w >= 18.0f) {
                const float tw = renderer.text_width(value_buf, FontId::Small);
                renderer.text(r.x + (r.w - tw) * 0.5f,
                              r.y + (r.h - renderer.text_height(FontId::Small)) * 0.5f,
                              value_buf, kThemeTextLight, FontId::Small);
            } else {
                const float tw = renderer.text_width(value_buf, FontId::Small);
                renderer.text(r.x + (r.w - tw) * 0.5f, r.y - 17.0f,
                              value_buf, kThemeText, FontId::Small);
            }
            if (!widget.label.empty() && r.h > 40.0f) {
                const float lw = renderer.text_width(widget.label.c_str(), FontId::Small);
                renderer.text(r.x + (r.w - lw) * 0.5f, r.y + r.h + 4.0f,
                              widget.label.c_str(), kThemeText, FontId::Small);
            }
            break;
        }

        const float text_y =
            r.y + (r.h - renderer.text_height(FontId::Small)) * 0.5f;
        float label_w = 0.0f;
        if (!widget.label.empty()) {
            /* nw_labeled_slider() measures the label plus a 6px gap, then
             * nw_text_at_f() draws it with its own 4px inset. */
            label_w = renderer.text_width(widget.label.c_str(), FontId::Small) + 10.0f;
            label_w = std::min(label_w, std::max(0.0f, r.w - 24.0f));
            renderer.text(r.x + 4.0f, text_y, widget.label.c_str(),
                          kThemeText, FontId::Small);
        }
        float slider_x = r.x;
        float slider_w = r.w;
        if (label_w > 0.0f) {
            slider_x += label_w + 6.0f;
            slider_w = std::max(0.0f, slider_w - label_w - 6.0f);
        }
        if (slider_w < 8.0f) {
            slider_x = r.x;
            slider_w = r.w;
        }

        bottom_shadow(renderer, rect(slider_x, r.y, slider_w, r.h),
                      kThemeShadow);
        renderer.rectf(rect(slider_x, r.y, slider_w, r.h), kThemeBgMedium);

        const float thumb_w = 8.0f;
        const float travel = std::max(0.0f, slider_w - thumb_w);
        const float thumb_x = slider_x + t * travel;
        if (thumb_x > slider_x) {
            renderer.rectf(rect(slider_x, r.y, thumb_x - slider_x, r.h),
                           kThemeSliderFill);
        }
        renderer.rectf(rect(thumb_x, r.y - 1.0f, thumb_w, r.h + 2.0f),
                       kThemeSliderThumb);

        /* The transient value tip is painted in a final overlay pass so later
         * sliders cannot cover it. */
        break;
    }

    case WidgetKind::Knob: {
        /* Ableton-style device knob: dark circular body, blue value ring, and
         * a short pale pointer. The ring is a 270-degree arc with its gap at
         * the bottom, matching the device strips users already know. */
        const float cx = r.x + r.w * 0.5f;
        const float cy = r.y + r.h * 0.5f;
        const float radius = std::min(r.w, r.h) * 0.42f;
        if (radius <= 1.0f) break;
        const float start_angle = kPi * 0.75f;
        const float sweep = kPi * 1.5f;
        const float t = slider_normalized(widget);
        const Color ring_bg = rgba(0.42f, 0.45f, 0.53f, 1.0f);
        const Color ring_fg = rgba(0.27f, 0.55f, 0.92f, 1.0f);
        draw_arc(renderer, cx, cy, radius, 3.0f, start_angle, sweep, ring_bg);
        if (t > 0.0f) {
            draw_arc(renderer, cx, cy, radius, 3.5f, start_angle,
                     sweep * t, ring_fg);
        }

        const float face_r = radius * 0.72f;
        draw_filled_circle(renderer, cx, cy, face_r,
                           rgba(0.22f, 0.24f, 0.29f, 1.0f));
        draw_filled_circle(renderer, cx, cy, face_r * 0.86f,
                           rgba(0.29f, 0.31f, 0.37f, 1.0f));
        const float pointer_angle = start_angle + sweep * t;
        renderer.line(cx + std::cos(pointer_angle) * face_r * 0.28f,
                      cy + std::sin(pointer_angle) * face_r * 0.28f,
                      cx + std::cos(pointer_angle) * face_r * 0.86f,
                      cy + std::sin(pointer_angle) * face_r * 0.86f,
                      2.0f, kThemeTextLight);

        if (!widget.label.empty()) {
            const float label_w =
                renderer.text_width(widget.label.c_str(), FontId::Small);
            renderer.text(r.x + (r.w - label_w) * 0.5f, r.y + r.h + 3.0f,
                          widget.label.c_str(), kThemeTextDim, FontId::Small);
        }
        break;
    }

    case WidgetKind::TextField: {
        Color bg = kThemeButton;
        if (widget.focused) bg = kThemeButtonLight;
        else if (widget.hover) bg = widget.medium_bg ? kThemeBgLight : kThemeButtonLight;
        else if (widget.medium_bg) bg = kThemeBgMedium;
        bottom_shadow(renderer, r, kThemeShadow);
        renderer.rectf_rounded(r, bg, kUiCornerRadius);
        const FontId font = widget.font;
        const float text_w = renderer.text_width(widget.text.c_str(), font);
        const float text_x = widget.center_text
            ? r.x + std::max(0.0f, (r.w - text_w) * 0.5f)
            : r.x + 6.0f;
        renderer.text(text_x, r.y + (r.h - renderer.text_height(font)) * 0.5f,
                      widget.text.c_str(), widget.text_color, font);
        if (widget.focused) {
            const std::string prefix = widget.text.substr(0, widget.cursor);
            const float caret_x = text_x +
                renderer.text_width(prefix.c_str(), font);
            renderer.rectf(rect(caret_x, r.y + 5.0f, 1.0f, r.h - 10.0f),
                           kThemeAccentBlue);
        }
        break;
    }

    case WidgetKind::List: {
        renderer.rectf(r, kThemeDropdownBg);
        const float row_h = kListRowHeight;
        const float scroll_px = std::max(0.0f, widget.list_scroll_px);
        const int first_row = static_cast<int>(std::floor(scroll_px / row_h));
        const float row_offset = scroll_px - static_cast<float>(first_row) * row_h;
        renderer.scissor(r);
        for (std::size_t i = static_cast<std::size_t>(std::max(0, first_row));
             i < widget.items.size(); ++i) {
            const float y = r.y - row_offset * row_h +
                            static_cast<float>(static_cast<int>(i) - first_row) * row_h;
            if (y + row_h > r.y + r.h) break;
            Color row_bg = rgba(0.0f, 0.0f, 0.0f, 0.0f);
            const int row = static_cast<int>(i);
            bool row_hovered = false;
            if (row == widget.selected_item) row_bg = kThemeDropdownFocus;
            else if (row == pressed_row_ && widget.pressed) row_bg = kThemeDropdownHover;
            else if (widget.hover &&
                     contains(rect(r.x, y, r.w, row_h), mouse_x_, mouse_y_)) {
                row_bg = kThemeDropdownHover;
            }
            row_hovered = widget.hover &&
                          contains(rect(r.x, y, r.w, row_h), mouse_x_, mouse_y_);
            if (row_bg.a > 0.0f) renderer.rectf(rect(r.x + 1.0f, y, r.w - 2.0f, row_h), row_bg);
            float text_x = r.x + 8.0f;
            if (widget.item_icons.size() == widget.items.size()) {
                const Color icon_color =
                    row == widget.selected_item ? kThemeText : kThemeTextDim;
                renderer.icon(widget.item_icons[i],
                              rect(r.x + 4.0f,
                                   y + (row_h - 16.0f) * 0.5f, 16.0f, 16.0f),
                              icon_color);
                text_x = r.x + 24.0f;
            }
            const bool has_trailing =
                widget.item_trailing_icons.size() == widget.items.size() &&
                widget.item_trailing_icons[i] != ListTrailingIcon::None;
            const float text_limit =
                r.x + r.w - 6.0f - text_x - (has_trailing ? 26.0f : 0.0f);
            const std::string label =
                ellipsize(renderer, widget.items[i], std::max(0.0f, text_limit));
            renderer.text(text_x, y + (row_h - renderer.text_height()) * 0.5f,
                          label.c_str(), kThemeText, FontId::Small);
            if (!has_trailing) continue;
            const bool always =
                i < widget.item_trailing_always.size() &&
                widget.item_trailing_always[i];
            if (!always && !row_hovered) continue;
            const Rect box = list_trailing_rect(r, y);
            const ListTrailingIcon trailing = widget.item_trailing_icons[i];
            if (trailing == ListTrailingIcon::Close) {
                renderer.icon(IconId::Close, box, kThemeTextDim);
            } else if (trailing == ListTrailingIcon::StarActive) {
                draw_star(renderer, box, kThemeAccentBlue, true);
            } else {
                draw_star(renderer, box, kThemeTextDim, false);
            }
        }
        renderer.clear_scissor();
        break;
    }

    case WidgetKind::ScrollBar: {
        /* Legacy scrollbars use the same square frames as every container:
         * recessed base, darker thumb, no rounding or hover tint. */
        renderer.rectf(r, kThemeBgMedium);
        const float span = widget.max_value - widget.min_value;
        const float t = span > 0.0f
            ? std::max(0.0f, std::min(1.0f,
                (widget.value - widget.min_value) / span)) : 0.0f;
        if (widget.vertical) {
            const float thumb_h = std::max(8.0f, r.h * widget.visible_ratio);
            const float y = r.y + (r.h - thumb_h) * t;
            renderer.rectf(rect(r.x, y, r.w, thumb_h), kThemeBgBorder);
        } else {
            const float thumb_w = std::max(8.0f, r.w * widget.visible_ratio);
            const float x = r.x + (r.w - thumb_w) * t;
            renderer.rectf(rect(x, r.y, thumb_w, r.h), kThemeBgBorder);
        }
        break;
    }
    }
}

void UI::draw_value_tip(Renderer &renderer, const Widget &widget) const {
    if (!widget.pressed &&
        frame_ - widget.value_tip_frame >= kValueTipFrames) return;

    char value_buf[48];
    slider_value_text(widget, value_buf, sizeof(value_buf));
    std::string readout = value_buf;
    if (!widget.unit.empty()) readout += widget.unit;

    if (widget.kind == WidgetKind::Knob) {
        const Rect &r = widget.rect;
        const FontId tip_font = FontId::Mono;
        const float tip_w = renderer.text_width(readout.c_str(), tip_font) + 12.0f;
        const float tip_h = renderer.text_height(tip_font) + 8.0f;
        float tip_x = r.x + (r.w - tip_w) * 0.5f;
        float tip_y = r.y - tip_h - 3.0f;
        if (screen_rect_.w > 0.0f) {
            tip_x = std::max(screen_rect_.x,
                             std::min(tip_x,
                                      screen_rect_.x + screen_rect_.w - tip_w));
        }
        if (screen_rect_.h > 0.0f && tip_y < screen_rect_.y) {
            tip_y = r.y + r.h + 18.0f;
        }
        const Rect tip = rect(tip_x, tip_y, tip_w, tip_h);
        const Color tip_bg = rgba(kThemeBgDark.r, kThemeBgDark.g,
                                  kThemeBgDark.b, 0.8f);
        renderer.rectf_rounded(tip, tip_bg, kUiCornerRadius);
        renderer.text(tip_x + 6.0f, tip_y + 4.0f, readout.c_str(),
                      kThemeTextLight, tip_font);
        return;
    }

    if (widget.kind != WidgetKind::Slider || widget.vertical_slider) return;
    const HorizontalSliderLayout layout =
        horizontal_slider_layout(widget, renderer);

    const Rect &r = widget.rect;
    const FontId tip_font = FontId::Mono;
    const float tip_w = renderer.text_width(value_buf, tip_font) + 12.0f;
    const float tip_h = renderer.text_height(tip_font) + 8.0f;
    float tip_x = layout.thumb_x + layout.thumb_w * 0.5f - tip_w * 0.5f;
    float tip_y = r.y + r.h + 4.0f;
    if (screen_rect_.w > 0.0f) {
        tip_x = std::max(screen_rect_.x,
                         std::min(tip_x,
                                  screen_rect_.x + screen_rect_.w - tip_w));
    }
    if (screen_rect_.h > 0.0f &&
        tip_y + tip_h > screen_rect_.y + screen_rect_.h) {
        tip_y = r.y - tip_h - 4.0f;
    }

    /* One translucent dark plate with the same 1px corner treatment as the
     * other controls; the mono readout sits directly on top of it. */
    const Rect tip = rect(tip_x, tip_y, tip_w, tip_h);
    const Color tip_bg = rgba(kThemeBgDark.r, kThemeBgDark.g,
                              kThemeBgDark.b, 0.8f);
    renderer.rectf_rounded(tip, tip_bg, kUiCornerRadius);
    renderer.text(tip_x + 6.0f, tip_y + 4.0f, value_buf,
                  kThemeTextLight, tip_font);
}

void UI::draw(Renderer &renderer) const {
    draw_order_.clear();
    draw_order_.reserve(widgets_.size());
    for (std::size_t i = 0; i < widgets_.size(); ++i) draw_order_.push_back(i);
    std::stable_sort(draw_order_.begin(), draw_order_.end(),
                     [this](std::size_t a, std::size_t b) {
        const Widget &wa = widgets_[a];
        const Widget &wb = widgets_[b];
        if (wa.layer != wb.layer) return layer_rank(wa.layer) < layer_rank(wb.layer);
        return wa.order < wb.order;
    });

    /* Lower layers paint first so they cannot cover a popup's background.
     * Scrolling panels tag their controls with a clip rect so rows scrolled
     * out of the viewport cannot paint over the ruler or transport. */
    Rect active_clip{};
    bool clipped = false;
    for (std::size_t index : draw_order_) {
        const Widget &widget = widgets_[index];
        if (!widget.visible || widget.layer == UiLayer::Popup) continue;
        if (clipped && !same_rect(widget.clip_rect, active_clip)) {
            renderer.clear_scissor();
            clipped = false;
        }
        if (!clipped && widget.clip_rect.w > 0.0f && widget.clip_rect.h > 0.0f) {
            renderer.scissor(widget.clip_rect);
            active_clip = widget.clip_rect;
            clipped = true;
        }
        draw_widget(renderer, widget);
        /* List rows manage their own scissor; restore the panel clip. */
        if (clipped && widget.kind == WidgetKind::List) {
            renderer.scissor(active_clip);
        }
    }
    if (clipped) renderer.clear_scissor();

    if (any_modal_popup() && screen_rect_.w > 0.0f && screen_rect_.h > 0.0f) {
        renderer.rectf(screen_rect_, kThemeBackdrop);
    }

    for (const Popup &popup : popups_) {
        if (popup.rect.w <= 0.0f || popup.rect.h <= 0.0f) continue;
        soft_shadow(renderer, popup.rect);
        if (popup.surface == PopupSurface::Panel) {
            renderer.rectf(popup.rect, kThemeBgWindow);
        } else {
            renderer.rectf(popup.rect, kThemeDropdownBg);
        }
    }

    /* Popup children can be clipped too (scrolling parameter panels). Apply the
     * same scissor as the lower layers so full-size widget geometry is preserved
     * while out-of-view controls stop painting. */
    Rect popup_clip{};
    bool popup_clipped = false;
    for (std::size_t index : draw_order_) {
        const Widget &widget = widgets_[index];
        if (!widget.visible || widget.layer != UiLayer::Popup) continue;
        if (popup_clipped && !same_rect(widget.clip_rect, popup_clip)) {
            renderer.clear_scissor();
            popup_clipped = false;
        }
        if (!popup_clipped && widget.clip_rect.w > 0.0f &&
            widget.clip_rect.h > 0.0f) {
            renderer.scissor(widget.clip_rect);
            popup_clip = widget.clip_rect;
            popup_clipped = true;
        }
        draw_widget(renderer, widget);
        if (popup_clipped && widget.kind == WidgetKind::List) {
            renderer.scissor(popup_clip);
        }
    }
    if (popup_clipped) renderer.clear_scissor();

    /* Value tips paint last so adjacent sliders cannot obscure them. Modal
     * popups keep their backdrop free of floating readouts. */
    if (!any_modal_popup()) {
        for (std::size_t index : draw_order_) {
            const Widget &widget = widgets_[index];
            if (!widget.visible || widget.layer == UiLayer::Popup) continue;
            draw_value_tip(renderer, widget);
        }
    }
}

} // namespace nw
