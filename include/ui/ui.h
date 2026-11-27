#ifndef NW_UI_H
#define NW_UI_H

#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "render/renderer.h"
#include "ui/theme.h"

namespace nw {

enum class WidgetKind {
    Button,
    IconButton,
    Toggle,
    Radio,
    Slider,
    Knob,
    TextField,
    List,
    Menu,
    ScrollBar,
    Custom,
};

enum class UiLayer {
    Canvas = -100,
    Sidebar = -50,
    Backdrop = -10,
    Popup = 100,
};

/* Legacy popup surfaces: dropdown menus use the raised button colour, while
 * full panels (FX rack, dialogs) use the window colour with no 1px border. */
enum class PopupSurface {
    Dropdown,
    Panel,
};

enum class UiKey {
    Unknown = 0,
    Space = 32,
    A = 65,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Backspace = 256,
    Delete,
    Left,
    Right,
    Home,
    End,
    Enter,
    Escape,
    Tab,
};

enum UiModBits {
    kUiModCtrl = 1u << 0,
    kUiModShift = 1u << 1,
    kUiModAlt = 1u << 2,
};

struct UiInput {
    float mouse_x = 0.0f;
    float mouse_y = 0.0f;
    bool mouse_down = false;
    bool mouse_clicked = false;
    bool mouse_released = false;
    int mods = 0;
};

/* Small right-hand glyph used by list rows. Star glyphs are drawn with line
 * primitives so they do not need a new atlas entry. */
enum class ListTrailingIcon {
    None,
    Star,
    StarActive,
    Close,
};

struct Widget {
    std::string id;
    std::string label;
    std::string unit;
    std::string popup_id;
    Rect rect{};
    /* Optional viewport clip used by scrolling panels (empty = unclipped). */
    Rect clip_rect{};
    WidgetKind kind = WidgetKind::Button;
    UiLayer layer = UiLayer::Canvas;
    int order = 0;

    bool visible = true;
    bool enabled = true;
    bool seen = false;
    bool hover = false;
    bool focused = false;
    bool pressed = false;
    bool changed = false;

    bool value_bool = false;
    float value = 0.0f;
    float default_value = 0.0f;
    float min_value = 0.0f;
    float max_value = 1.0f;

    int group = -1;
    int option = -1;

    IconId icon = IconId::Menu;
    int icon_size = 16;
    Color active_color = kThemeAccent;

    /* Old-style menu rows paint no button face and align their label left. */
    bool transparent = false;
    bool align_left = false;
    /* Extra left inset for left-aligned labels, measured from the button's
     * usual 6px text margin. */
    float text_inset_x = 0.0f;
    /* Legacy labels outside panels use the medium font and dim text colour. */
    FontId font = FontId::Small;
    Color text_color = kThemeText;

    /* Legacy text-field styling: medium recessed background, centered text. */
    bool medium_bg = false;
    bool center_text = false;

    std::string text;
    std::size_t cursor = 0;
    /* 1 when on_change was caused by Enter in a text field. */
    int activation = 0;

    std::vector<std::string> items;
    /* Optional per-row icons. Empty means plain text; otherwise the vector
     * must match items so list rows can render file/folder glyphs. */
    std::vector<IconId> item_icons;
    std::vector<ListTrailingIcon> item_trailing_icons;
    std::vector<bool> item_trailing_always;
    int selected_item = -1;
    bool vertical = false;
    float scroll_min = 0.0f;
    float scroll_max = 1.0f;
    float visible_ratio = 0.25f;
    bool compact = false;
    bool vertical_slider = false;
    int precision = 2;
    /* FX faders can request logarithmic travel and integer steps. */
    bool logarithmic = false;
    float step_value = 0.0f;
    /* Knob drags are relative to the value/position captured on press. */
    float drag_start_value = 0.0f;
    bool drag_fine = false;
    /* Frame of the last value change; drives the transient slider tooltip. */
    int value_tip_frame = -1000;
    /* Pixel offset for lists. Wheel deltas apply immediately, so the visible
     * rows can start at any offset instead of snapping to whole rows. */
    float list_scroll_px = 0.0f;

    std::function<void(Widget &)> on_change;
    /* Custom widgets opt out of hit testing and paint through this callback. */
    std::function<void(Renderer &, const Rect &)> on_draw;
};

class UI {
public:
    void set_screen_rect(Rect r) { screen_rect_ = r; }
    /* Applies to widgets declared from this point on; pass an empty rect to
     * clear it. Lets scrolling sections clip their controls to their viewport. */
    void set_widget_clip(Rect r) { current_clip_ = r; }

    void begin(const UiInput &input);
    void begin(float mouse_x, float mouse_y, bool mouse_down,
               bool mouse_clicked, bool mouse_released);
    void end();

    Widget &button(const char *id, const char *label, Rect r,
                   std::function<void(Widget &)> on_change = {});
    Widget &custom(const char *id, Rect r,
                   std::function<void(Renderer &, const Rect &)> on_draw);
    Widget &icon_button(const char *id, IconId icon, Rect r,
                        std::function<void(Widget &)> on_change = {});
    Widget &toggle(const char *id, const char *label, Rect r, bool initial,
                   std::function<void(Widget &)> on_change = {});
    Widget &toggle(const char *id, const char *label, Rect r, bool initial,
                   Color active_color,
                   std::function<void(Widget &)> on_change = {});
    Widget &slider(const char *id, const char *label, Rect r,
                   float min_value, float max_value, float initial,
                   std::function<void(Widget &)> on_change = {},
                   bool compact = false, int precision = 2);
    Widget &vslider(const char *id, const char *label, Rect r,
                    float min_value, float max_value, float initial,
                    std::function<void(Widget &)> on_change = {},
                    int precision = 2, bool logarithmic = false,
                    float step_value = 0.0f);
    /* Knobs are a separate widget archetype: compact arc, relative vertical
     * drag/wheel, Shift fine control, and double-click reset. */
    Widget &knob(const char *id, const char *label, const char *unit, Rect r,
                 float min_value, float max_value, float initial,
                 float default_value,
                 std::function<void(Widget &)> on_change = {},
                 int precision = 2, bool logarithmic = false,
                 float step_value = 0.0f);
    Widget &text_field(const char *id, const char *initial, Rect r,
                       std::function<void(Widget &)> on_change = {});
    Widget &text_field(const char *id, const char *initial, Rect r, FontId font,
                       std::function<void(Widget &)> on_change = {});
    Widget &list(const char *id, const std::vector<std::string> &items,
                 int selected, Rect r,
                 std::function<void(Widget &)> on_change = {});
    Widget &list(const char *id, const std::vector<std::string> &items,
                 const std::vector<IconId> &icons, int selected, Rect r,
                 std::function<void(Widget &)> on_change = {});
    Widget &list(const char *id, const std::vector<std::string> &items,
                 const std::vector<IconId> &icons,
                 const std::vector<ListTrailingIcon> &trailing,
                 const std::vector<bool> &trailing_always, int selected,
                 Rect r, std::function<void(Widget &)> on_change = {});
    Widget &menu(const char *id, const char *label, Rect r,
                 const char *popup_id,
                 std::function<void(Widget &)> on_change = {});
    Widget &scrollbar(const char *id, Rect r, float value, float min_value,
                      float max_value, bool vertical,
                      std::function<void(Widget &)> on_change = {},
                      float visible_ratio = 0.25f);
    void radio_group(const char *group, Rect r, const char *const *labels,
                     int count, float spacing,
                     std::function<void(Widget &)> on_change = {});

    Widget *find(const char *id);
    const Widget *find(const char *id) const;

    void set_toggle(const char *id, bool value);
    void set_text(const char *id, const std::string &text);
    void set_list_scroll(const char *id, float scroll_px);
    float list_scroll(const char *id) const;
    /* Returns the visible/scrolled list row under a point, or -1. */
    int list_row_at(const char *id, float x, float y) const;
    /* Returns the row whose trailing glyph is under a point, or -1. */
    int list_trailing_at(const char *id, float x, float y) const;
    void set_radio_selected(const char *group, int selected);
    int radio_selected(const char *group) const;

    void begin_layer(UiLayer layer);
    void end_layer();
    bool begin_popup(const char *id, Rect r, bool modal = false,
                     PopupSurface surface = PopupSurface::Dropdown);
    void end_popup();

    void open_popup(const char *id, Rect r, bool modal = false,
                    PopupSurface surface = PopupSurface::Dropdown);
    void close_popup(const char *id);
    void close_top_popup();
    void close_all_popups();
    bool popup_open(const char *id) const;
    bool any_popup_open() const { return !popups_.empty(); }
    bool any_modal_popup() const;

    void bind_shortcut(const char *id, UiKey key, int mods,
                       std::function<void()> fn);
    bool key_event(UiKey key, int mods = 0, bool press = true);
    bool text_event(const char *text);
    bool wheel(float xoffset, float yoffset, int mods = 0);
    /* Knob wheel handling must run before scrollable panel handlers so a wheel
     * over a knob does not also scroll the FX parameters. */
    bool knob_wheel(float yoffset, int mods = 0);

    void focus(const char *id);
    const char *focused_id() const;
    bool text_field_focused() const;
    /* Topmost hittable widget under this frame's pointer, or nullptr. */
    const Widget *hovered_widget() const;
    bool dragging(const char *id) const;
    bool ui_dirty() const { return any_changed_; }

    void draw(Renderer &renderer) const;

private:
    struct RadioGroup {
        std::string id;
        int selected = 0;
        std::vector<std::string> option_ids;
    };

    struct Popup {
        std::string id;
        Rect rect{};
        bool modal = false;
        PopupSurface surface = PopupSurface::Dropdown;
    };

    struct Shortcut {
        std::string id;
        UiKey key = UiKey::Unknown;
        int mods = 0;
        std::function<void()> fn;
    };

    int find_index(const char *id) const;
    int find_group_index(const char *group) const;
    int find_popup_index(const char *id) const;
    Widget &add_or_update(const Widget &spec, bool reset_value);

    void process_events();
    bool set_numeric_value(Widget &widget, float value);
    void update_slider(Widget &widget, float mouse_x, float mouse_y);
    void update_knob(Widget &widget, float mouse_y);
    void update_scrollbar(Widget &widget, float mouse_x, float mouse_y);
    void activate(Widget &widget);
    void handle_text_key(Widget &widget, UiKey key, int mods);

    int hit_test(float x, float y) const;
    bool widget_hittable(const Widget &widget) const;
    static bool contains(const Rect &r, float x, float y);

    void draw_widget(Renderer &renderer, const Widget &widget) const;
    void draw_value_tip(Renderer &renderer, const Widget &widget) const;
    void draw_text_centered(Renderer &renderer, const Rect &r,
                            const char *text, Color color,
                            FontId font = FontId::Small) const;

    std::vector<Widget> widgets_;
    mutable std::vector<std::size_t> draw_order_;
    std::vector<RadioGroup> groups_;
    std::vector<Popup> popups_;
    std::vector<Shortcut> shortcuts_;

    UiLayer current_layer_ = UiLayer::Canvas;
    std::string current_popup_;
    std::vector<std::pair<UiLayer, std::string>> layer_stack_;
    int order_counter_ = 0;
    int frame_ = 0;

    Rect screen_rect_{0.0f, 0.0f, 0.0f, 0.0f};
    Rect current_clip_{0.0f, 0.0f, 0.0f, 0.0f};
    float mouse_x_ = 0.0f;
    float mouse_y_ = 0.0f;
    bool mouse_down_ = false;
    bool mouse_clicked_ = false;
    bool mouse_released_ = false;
    int mods_ = 0;

    int captured_ = -1;
    int focused_ = -1;
    int pressed_row_ = -1;
    int last_click_index_ = -1;
    std::chrono::steady_clock::time_point last_click_time_{};
    float capture_x_ = 0.0f;
    float capture_y_ = 0.0f;
    bool any_changed_ = false;
};

} // namespace nw

#endif
