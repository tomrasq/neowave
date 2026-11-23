#include "ui/ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace nw {

namespace {

const Color kWidgetBg       = rgba(0.120f, 0.145f, 0.190f);
const Color kWidgetHover    = rgba(0.175f, 0.210f, 0.270f);
const Color kWidgetPressed  = rgba(0.090f, 0.110f, 0.150f);
const Color kWidgetBorder   = rgba(0.270f, 0.310f, 0.380f);
const Color kWidgetFocus    = rgba(0.250f, 0.560f, 0.950f);
const Color kText           = rgba(0.880f, 0.900f, 0.940f);
const Color kTextDim        = rgba(0.560f, 0.600f, 0.670f);
const Color kAccent         = rgba(0.220f, 0.560f, 0.940f);
const Color kTrack          = rgba(0.070f, 0.085f, 0.115f);
const Color kKnob           = rgba(0.780f, 0.820f, 0.880f);

float text_width(const char *str, int scale) {
    if (!str) return 0.0f;
    return static_cast<float>(std::strlen(str)) * 6.0f * static_cast<float>(scale);
}

void border(Renderer &renderer, const Rect &r, Color c, float t = 1.0f) {
    renderer.rectf(rect(r.x, r.y, r.w, t), c);
    renderer.rectf(rect(r.x, r.y + r.h - t, r.w, t), c);
    renderer.rectf(rect(r.x, r.y, t, r.h), c);
    renderer.rectf(rect(r.x + r.w - t, r.y, t, r.h), c);
}

} // namespace

void UI::begin(float mouse_x, float mouse_y, bool mouse_down,
               bool mouse_clicked, bool mouse_released) {
    mouse_x_ = mouse_x;
    mouse_y_ = mouse_y;
    mouse_down_ = mouse_down;
    mouse_clicked_ = mouse_clicked;
    mouse_released_ = mouse_released;

    for (Widget &widget : widgets_) {
        widget.changed = false;
    }
}

void UI::end() {
    process_events();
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
    if (index < 0) {
        widgets_.push_back(spec);
        return widgets_.back();
    }

    Widget &widget = widgets_[static_cast<std::size_t>(index)];
    widget.label = spec.label;
    widget.rect = spec.rect;
    widget.kind = spec.kind;
    widget.visible = spec.visible;
    widget.enabled = spec.enabled;
    widget.min_value = spec.min_value;
    widget.max_value = spec.max_value;
    widget.group = spec.group;
    widget.option = spec.option;

    if (reset_value) {
        widget.value_bool = spec.value_bool;
        widget.value = spec.value;
    }
    if (spec.on_change) {
        widget.on_change = spec.on_change;
    }
    return widget;
}

Widget &UI::button(const char *id, const char *label, Rect r,
                   std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.rect = r;
    spec.kind = WidgetKind::Button;
    spec.on_change = std::move(on_change);
    return add_or_update(spec, false);
}

Widget &UI::toggle(const char *id, const char *label, Rect r, bool initial,
                   std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.rect = r;
    spec.kind = WidgetKind::Toggle;
    spec.value_bool = initial;
    spec.on_change = std::move(on_change);
    return add_or_update(spec, true);
}

Widget &UI::slider(const char *id, const char *label, Rect r,
                   float min_value, float max_value, float initial,
                   std::function<void(Widget &)> on_change) {
    Widget spec;
    spec.id = id ? id : "";
    spec.label = label ? label : "";
    spec.rect = r;
    spec.kind = WidgetKind::Slider;
    spec.min_value = min_value;
    spec.max_value = max_value;
    spec.value = initial;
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
        new_group.selected = 0;
        groups_.push_back(new_group);
        group_index = static_cast<int>(groups_.size()) - 1;
    }

    RadioGroup &radio = groups_[static_cast<std::size_t>(group_index)];
    radio.options.clear();

    for (int i = 0; i < count; ++i) {
        char id_buf[128];
        std::snprintf(id_buf, sizeof(id_buf), "%s:%d", group, i);

        Rect option_rect = rect(r.x + static_cast<float>(i) * spacing,
                                r.y,
                                spacing - 6.0f,
                                r.h);

        Widget spec;
        spec.id = id_buf;
        spec.label = labels[i] ? labels[i] : "";
        spec.rect = option_rect;
        spec.kind = WidgetKind::Radio;
        spec.group = group_index;
        spec.option = i;
        spec.on_change = on_change;

        Widget &widget = add_or_update(spec, false);
        radio.options.push_back(static_cast<int>(&widget - widgets_.data()));
    }
}

void UI::set_toggle(const char *id, bool value) {
    Widget *widget = find(id);
    if (widget) widget->value_bool = value;
}

void UI::set_radio_selected(const char *group, int selected) {
    const int group_index = find_group_index(group);
    if (group_index < 0) return;
    RadioGroup &radio = groups_[static_cast<std::size_t>(group_index)];
    if (radio.options.empty()) return;
    radio.selected = std::max(0, std::min(selected,
                                          static_cast<int>(radio.options.size()) - 1));
}

int UI::radio_selected(const char *group) const {
    const int group_index = find_group_index(group);
    return group_index >= 0 ? groups_[static_cast<std::size_t>(group_index)].selected : 0;
}

bool UI::contains(const Rect &r, float x, float y) {
    return x >= r.x && y >= r.y && x <= r.x + r.w && y <= r.y + r.h;
}

void UI::update_slider(Widget &widget, float mouse_x) {
    if (widget.max_value <= widget.min_value) return;

    const float span = widget.rect.w > 1.0f ? widget.rect.w : 1.0f;
    float t = (mouse_x - widget.rect.x) / span;
    t = std::max(0.0f, std::min(1.0f, t));

    const float next = widget.min_value + t * (widget.max_value - widget.min_value);
    if (std::fabs(next - widget.value) < 0.0001f) return;

    widget.value = next;
    widget.changed = true;
    if (widget.on_change) widget.on_change(widget);
}

void UI::activate(Widget &widget) {
    widget.changed = true;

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
    case WidgetKind::Button:
    case WidgetKind::Slider:
        break;
    }

    if (widget.on_change) widget.on_change(widget);
}

void UI::process_events() {
    int hover_index = -1;

    if (captured_ >= 0 && static_cast<std::size_t>(captured_) < widgets_.size()) {
        hover_index = captured_;
    } else {
        for (int i = static_cast<int>(widgets_.size()) - 1; i >= 0; --i) {
            const Widget &widget = widgets_[static_cast<std::size_t>(i)];
            if (!widget.visible || !widget.enabled) continue;
            if (contains(widget.rect, mouse_x_, mouse_y_)) {
                hover_index = i;
                break;
            }
        }
    }

    for (std::size_t i = 0; i < widgets_.size(); ++i) {
        widgets_[i].hover = static_cast<int>(i) == hover_index;
    }

    if (mouse_clicked_ && hover_index >= 0) {
        Widget &widget = widgets_[static_cast<std::size_t>(hover_index)];
        focused_ = hover_index;
        widget.pressed = true;

        if (widget.kind == WidgetKind::Slider) {
            captured_ = hover_index;
            update_slider(widget, mouse_x_);
        }
    } else if (mouse_down_ && captured_ >= 0 &&
               static_cast<std::size_t>(captured_) < widgets_.size()) {
        Widget &widget = widgets_[static_cast<std::size_t>(captured_)];
        if (widget.kind == WidgetKind::Slider) {
            update_slider(widget, mouse_x_);
        }
    }

    if (mouse_released_) {
        int pressed_index = captured_ >= 0 ? captured_ : -1;
        if (pressed_index < 0) {
            for (std::size_t i = 0; i < widgets_.size(); ++i) {
                if (widgets_[i].pressed) {
                    pressed_index = static_cast<int>(i);
                    break;
                }
            }
        }

        if (pressed_index >= 0) {
            Widget &widget = widgets_[static_cast<std::size_t>(pressed_index)];
            if (widget.kind != WidgetKind::Slider &&
                contains(widget.rect, mouse_x_, mouse_y_)) {
                activate(widget);
            }
            widget.pressed = false;
        }

        captured_ = -1;
    }

    if (!mouse_down_) {
        for (Widget &widget : widgets_) {
            widget.pressed = false;
        }
    }

    for (std::size_t i = 0; i < widgets_.size(); ++i) {
        widgets_[i].focused = static_cast<int>(i) == focused_;
    }
}

void UI::draw(Renderer &renderer) const {
    for (const Widget &widget : widgets_) {
        if (!widget.visible) continue;

        const Rect &r = widget.rect;
        Color bg = kWidgetBg;
        if (widget.pressed) bg = kWidgetPressed;
        else if (widget.hover) bg = kWidgetHover;

        switch (widget.kind) {
        case WidgetKind::Button: {
            renderer.rectf(r, bg);
            border(renderer, r, widget.focused ? kWidgetFocus : kWidgetBorder);
            const float tw = text_width(widget.label.c_str(), 1);
            renderer.text(r.x + (r.w - tw) * 0.5f,
                          r.y + (r.h - 7.0f) * 0.5f,
                          widget.label.c_str(), kText, 1);
            break;
        }

        case WidgetKind::Toggle: {
            renderer.rectf(r, bg);
            border(renderer, r, widget.focused ? kWidgetFocus : kWidgetBorder);

            const Rect box = rect(r.x + 8.0f, r.y + (r.h - 16.0f) * 0.5f, 16.0f, 16.0f);
            renderer.rectf(box, kTrack);
            border(renderer, box, kWidgetBorder);
            if (widget.value_bool) {
                renderer.rectf(rect(box.x + 4.0f, box.y + 4.0f, 8.0f, 8.0f), kAccent);
            }

            renderer.text(r.x + 32.0f, r.y + (r.h - 7.0f) * 0.5f,
                          widget.label.c_str(), kText, 1);
            break;
        }

        case WidgetKind::Slider: {
            renderer.rectf(r, bg);
            border(renderer, r, widget.focused ? kWidgetFocus : kWidgetBorder);

            renderer.text(r.x + 8.0f, r.y + 5.0f, widget.label.c_str(), kTextDim, 1);

            char value_buf[32];
            std::snprintf(value_buf, sizeof(value_buf), "%.0f", widget.value);
            const float vw = text_width(value_buf, 1);
            renderer.text(r.x + r.w - vw - 8.0f, r.y + 5.0f, value_buf, kText, 1);

            const Rect track = rect(r.x + 8.0f, r.y + r.h - 11.0f, r.w - 16.0f, 5.0f);
            renderer.rectf(track, kTrack);

            const float span = widget.max_value - widget.min_value;
            const float t = span > 0.0f
                ? std::max(0.0f, std::min(1.0f, (widget.value - widget.min_value) / span))
                : 0.0f;
            renderer.rectf(rect(track.x, track.y, track.w * t, track.h), kAccent);

            const float knob_x = track.x + track.w * t - 5.0f;
            renderer.rectf(rect(knob_x, track.y - 5.0f, 10.0f, 15.0f), kKnob);
            break;
        }

        case WidgetKind::Radio: {
            const bool selected = widget.group >= 0 &&
                static_cast<std::size_t>(widget.group) < groups_.size() &&
                groups_[static_cast<std::size_t>(widget.group)].selected == widget.option;

            renderer.rectf(r, bg);
            border(renderer, r, widget.focused ? kWidgetFocus : kWidgetBorder);

            const Rect box = rect(r.x + 7.0f, r.y + (r.h - 14.0f) * 0.5f, 14.0f, 14.0f);
            renderer.rectf(box, kTrack);
            border(renderer, box, kWidgetBorder);
            if (selected) {
                renderer.rectf(rect(box.x + 4.0f, box.y + 4.0f, 6.0f, 6.0f), kAccent);
            }

            renderer.text(r.x + 28.0f, r.y + (r.h - 7.0f) * 0.5f,
                          widget.label.c_str(), kText, 1);
            break;
        }
        }
    }
}

} // namespace nw
