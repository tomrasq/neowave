#ifndef NW_UI_H
#define NW_UI_H

#include <functional>
#include <string>
#include <vector>

#include "render/renderer.h"

namespace nw {

enum class WidgetKind {
    Button,
    Toggle,
    Slider,
    Radio,
};

struct Widget {
    std::string id;
    std::string label;
    Rect rect{};
    WidgetKind kind = WidgetKind::Button;

    bool visible = true;
    bool enabled = true;
    bool hover = false;
    bool focused = false;
    bool pressed = false;
    bool changed = false;

    bool value_bool = false;
    float value = 0.0f;
    float min_value = 0.0f;
    float max_value = 1.0f;

    int group = -1;
    int option = -1;

    std::function<void(Widget &)> on_change;
};

struct RadioGroup {
    std::string id;
    int selected = 0;
    std::vector<int> options;
};

class UI {
public:
    void begin(float mouse_x, float mouse_y, bool mouse_down,
               bool mouse_clicked, bool mouse_released);
    void end();

    Widget &button(const char *id, const char *label, Rect r,
                   std::function<void(Widget &)> on_change = {});
    Widget &toggle(const char *id, const char *label, Rect r, bool initial,
                   std::function<void(Widget &)> on_change = {});
    Widget &slider(const char *id, const char *label, Rect r,
                   float min_value, float max_value, float initial,
                   std::function<void(Widget &)> on_change = {});
    void radio_group(const char *group, Rect r, const char *const *labels,
                     int count, float spacing,
                     std::function<void(Widget &)> on_change = {});

    Widget *find(const char *id);
    const Widget *find(const char *id) const;

    void set_toggle(const char *id, bool value);
    void set_radio_selected(const char *group, int selected);
    int radio_selected(const char *group) const;

    void draw(Renderer &renderer) const;

private:
    int find_index(const char *id) const;
    int find_group_index(const char *group) const;
    Widget &add_or_update(const Widget &spec, bool reset_value);

    void process_events();
    void update_slider(Widget &widget, float mouse_x);
    void activate(Widget &widget);
    static bool contains(const Rect &r, float x, float y);

    std::vector<Widget> widgets_;
    std::vector<RadioGroup> groups_;

    float mouse_x_ = 0.0f;
    float mouse_y_ = 0.0f;
    bool mouse_down_ = false;
    bool mouse_clicked_ = false;
    bool mouse_released_ = false;
    int captured_ = -1;
    int focused_ = -1;
};

} // namespace nw

#endif
