#include "render/assets.h"
#include "ui/fx_grid.h"
#include "ui/layout.h"
#include "ui/theme.h"
#include "ui/ui.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace nw;

namespace {

int g_failures = 0;
int g_checks = 0;

void report_failure(const char *file, int line, const std::string &message) {
    std::cerr << "FAIL " << file << ':' << line << ": " << message << '\n';
    ++g_failures;
}

#define CHECK(condition)                                                            \
    do {                                                                            \
        ++g_checks;                                                                 \
        if (!(condition)) {                                                         \
            report_failure(__FILE__, __LINE__, #condition);                         \
        }                                                                           \
    } while (0)

#define CHECK_EQ(actual, expected)                                                  \
    do {                                                                            \
        ++g_checks;                                                                 \
        const long long a_ = static_cast<long long>(actual);                        \
        const long long e_ = static_cast<long long>(expected);                      \
        if (a_ != e_) {                                                             \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " == " + #expected +              \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

#define CHECK_NEAR(actual, expected, tolerance)                                      \
    do {                                                                            \
        ++g_checks;                                                                 \
        const double a_ = static_cast<double>(actual);                              \
        const double e_ = static_cast<double>(expected);                            \
        const double t_ = static_cast<double>(tolerance);                           \
        if (std::fabs(a_ - e_) > t_) {                                              \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " ~= " + #expected +              \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

void test_theme_constants() {
    CHECK_NEAR(kThemeBgWindow.r, 189.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeBgWindow.g, 195.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeBgWindow.b, 218.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeBgDark.a, 235.0f / 255.0f, 0.0001f);
    /* The meter panel is a touch lighter and more translucent than the
     * trough, so dark readouts stay legible without a backing box. */
    CHECK(kThemeMeterPanel.r > kThemeMeterTrough.r);
    CHECK(kThemeMeterPanel.g > kThemeMeterTrough.g);
    CHECK(kThemeMeterPanel.b > kThemeMeterTrough.b);
    CHECK_NEAR(kThemeMeterPanel.r, 113.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeMeterPanel.g, 124.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeMeterPanel.b, 158.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeMeterPanel.a, 163.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeMeterTrough.r, kThemeMeterClipIdle.r, 0.0001f);
    CHECK_NEAR(kThemeMeterTrough.g, kThemeMeterClipIdle.g, 0.0001f);
    CHECK_NEAR(kThemeMeterTrough.b, kThemeMeterClipIdle.b, 0.0001f);
    CHECK(kThemeMeterClipIdle.r != kThemeAccentRed.r ||
          kThemeMeterClipIdle.g != kThemeAccentRed.g ||
          kThemeMeterClipIdle.b != kThemeAccentRed.b);
    CHECK(kThemeMeterText.r < kThemeText.r);
    CHECK(kThemeMeterText.g < kThemeText.g);
    CHECK(kThemeMeterText.b < kThemeText.b);
    CHECK_NEAR(kThemeMeterText.r, 18.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeMeterText.g, 20.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeMeterText.b, 30.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kThemeNeedle.r, 220.0f / 255.0f, 0.0001f);
    CHECK_NEAR(kTransportHeight, 60.0f, 0.0001f);
    CHECK_NEAR(kTimelineHeight, 40.0f, 0.0001f);
    CHECK_NEAR(kTrackHeight, 148.0f, 0.0001f);
    CHECK_NEAR(kTrackControlSliderHeight, 8.0f, 0.0001f);
    CHECK_NEAR(kTrackSidebarInset, 12.0f, 0.0001f);
    CHECK_NEAR(kTrackCollapseInset, 16.0f, 0.0001f);
    CHECK_NEAR(kTrackInputTopOffset, 44.0f, 0.0001f);
    CHECK_NEAR(kTrackSliderLabelGap, 8.0f, 0.0001f);
    CHECK_NEAR(kTrackPanBottomOffset, 56.0f, 0.0001f);
    CHECK_NEAR(kTrackVolBottomOffset, 34.0f, 0.0001f);
    CHECK_NEAR(kSidebarWidth, 260.0f, 0.0001f);
    CHECK_NEAR(kBasePixelsPerSecond, 200.0f, 0.0001f);
}

void test_layout() {
    const Layout big = compute_layout(1680, 940);
    CHECK_EQ(big.width, 1680);
    CHECK_EQ(big.height, 940);
    CHECK_NEAR(big.sidebar_width, 260.0f, 0.001f);
    CHECK_NEAR(big.toolbar.w, 1680.0f, 0.001f);
    CHECK_NEAR(big.toolbar.h, 60.0f, 0.001f);
    CHECK_NEAR(big.corner.w, 260.0f, 0.001f);
    CHECK_NEAR(big.ruler.x, 260.0f, 0.001f);
    CHECK_NEAR(big.ruler.y, 60.0f, 0.001f);
    CHECK_NEAR(big.ruler.w, 1356.0f, 0.001f);
    CHECK_NEAR(big.arrange.x, 260.0f, 0.001f);
    CHECK_NEAR(big.arrange.y, 100.0f, 0.001f);
    /* Arrangement extends under the meter overlay; the ruler stops before it. */
    CHECK_NEAR(big.arrange.w, 1420.0f, 0.001f);
    CHECK_NEAR(big.arrange.h, 726.0f, 0.001f);
    CHECK_NEAR(big.master.w, 1420.0f, 0.001f);
    CHECK_NEAR(big.hscrollbar.w, 1420.0f, 0.001f);
    CHECK_NEAR(big.master.y, 830.0f, 0.001f);
    CHECK_NEAR(big.master.h, 88.0f, 0.001f);
    CHECK_NEAR(big.hscrollbar.y, 922.0f, 0.001f);
    CHECK_NEAR(big.hscrollbar.h, 14.0f, 0.001f);
    CHECK_NEAR(big.meters.x, 1616.0f, 0.001f);
    CHECK_NEAR(big.meters.w, 64.0f, 0.001f);
    /* The meter panel starts below the ruler and stops at the master strip. */
    CHECK_NEAR(big.meters.y, big.ruler.y + big.ruler.h, 0.001f);
    CHECK_NEAR(big.meters.y + big.meters.h, big.master.y, 0.001f);

    const Layout small = compute_layout(640, 360);
    CHECK_EQ(small.width, 640);
    CHECK_EQ(small.height, 360);
    CHECK_NEAR(small.toolbar.h, 60.0f, 0.001f);
    CHECK_NEAR(small.ruler.h, 40.0f, 0.001f);
    CHECK_NEAR(small.ruler.w, 322.4f, 0.001f);
    CHECK_NEAR(small.arrange.w, 380.0f, 0.001f);
    CHECK_NEAR(small.arrange.h, 146.0f, 0.001f);
    CHECK(small.ruler.x + small.ruler.w <= small.arrange.x + small.arrange.w);
    CHECK(small.meters.x >= 0.0f && small.meters.y >= 0.0f);
    CHECK(small.master.y >= 0.0f && small.hscrollbar.y >= 0.0f);
    CHECK_NEAR(small.master.y, 250.0f, 0.001f);
    CHECK_NEAR(small.hscrollbar.y, 342.0f, 0.001f);
    CHECK_NEAR(small.meters.x, 582.4f, 0.001f);
    CHECK_NEAR(small.meters.y, small.ruler.y + small.ruler.h, 0.001f);
    CHECK_NEAR(small.meters.y + small.meters.h, small.master.y, 0.001f);
}

void test_track_control_layout() {
    const Rect headers = rect(0.0f, 100.0f, 260.0f, 600.0f);
    const TrackControlLayout normal =
        track_control_layout(headers, 100.0f, kTrackHeight, false);
    CHECK(normal.show_pan);
    CHECK(normal.show_vol);
    CHECK_NEAR(normal.pan.y, 192.0f, 0.001f);
    CHECK_NEAR(normal.vol.y, 214.0f, 0.001f);
    CHECK_NEAR(normal.pan.h, kTrackControlSliderHeight, 0.001f);
    CHECK_NEAR(normal.vol.h, kTrackControlSliderHeight, 0.001f);

    /* A strip clipped 10px at the bottom keeps controls anchored to its full
     * height; the old code lifted them by the clipped amount. */
    const float bottom_y = headers.y + headers.h - kTrackHeight + 10.0f;
    const TrackControlLayout bottom =
        track_control_layout(headers, bottom_y, kTrackHeight, false);
    CHECK(bottom.show_pan);
    CHECK(bottom.show_vol);
    CHECK_NEAR(bottom.pan.y, 654.0f, 0.001f);
    CHECK_NEAR(bottom.vol.y, 676.0f, 0.001f);
    CHECK(bottom.pan.y > 648.0f);
    CHECK(bottom.vol.y > 670.0f);

    const float far_bottom_y = headers.y + headers.h - kTrackHeight + 40.0f;
    const TrackControlLayout far_bottom =
        track_control_layout(headers, far_bottom_y, kTrackHeight, false);
    CHECK(far_bottom.show_pan);
    CHECK(!far_bottom.show_vol);

    const TrackControlLayout collapsed =
        track_control_layout(headers, 100.0f, kTrackCollapsedHeight, true);
    CHECK(!collapsed.show_pan);
    CHECK(collapsed.show_vol);
    CHECK_NEAR(collapsed.vol.y, 142.0f, 0.001f);

    const TrackControlLayout narrow = track_control_layout(
        rect(0.0f, 100.0f, 140.0f, 600.0f), 100.0f, kTrackHeight, false);
    CHECK(!narrow.show_pan);
    CHECK(!narrow.show_vol);
}

struct ClickState {
    bool clicked = false;
    int toggles = 0;
    int list_selections = 0;
};

void declare_click_ui(UI &ui, ClickState &state, std::string &text) {
    ui.set_screen_rect(rect(0.0f, 0.0f, 800.0f, 600.0f));
    ui.begin(100.0f, 100.0f, false, false, false);

    ui.icon_button("play", IconId::Play, rect(20.0f, 20.0f, 32.0f, 32.0f));
    ui.toggle("grid", "GRID", rect(20.0f, 60.0f, 100.0f, 28.0f), state.clicked,
              [&state](Widget &widget) {
                  state.clicked = widget.value_bool;
                  ++state.toggles;
              });
    ui.text_field("name", text.c_str(), rect(20.0f, 100.0f, 180.0f, 28.0f),
                  [&text](Widget &widget) { text = widget.text; });
    ui.list("items", {"ALPHA", "BETA", "GAMMA"}, state.clicked ? 1 : 0,
            rect(220.0f, 20.0f, 140.0f, 66.0f),
            [&state](Widget &) { ++state.list_selections; });
    ui.scrollbar("zoom", rect(20.0f, 140.0f, 180.0f, 14.0f), 0.0f, 0.0f,
                 100.0f, false);
    ui.end();
}

void test_ui_focus_and_dirty() {
    UI ui;
    ClickState state;
    std::string text = "ABC";

    declare_click_ui(ui, state, text);
    CHECK(ui.find("play") != nullptr);
    CHECK(ui.find("grid") != nullptr);
    CHECK(ui.find("name") != nullptr);
    CHECK(!ui.ui_dirty());

    UiInput press;
    press.mouse_x = 70.0f;
    press.mouse_y = 74.0f;
    press.mouse_clicked = true;
    press.mouse_down = true;
    ui.inject_mouse(press);

    ui.begin(0.0f, 0.0f, false, false, false);
    ui.icon_button("play", IconId::Play, rect(20.0f, 20.0f, 32.0f, 32.0f));
    ui.toggle("grid", "GRID", rect(20.0f, 60.0f, 100.0f, 28.0f), state.clicked,
              [&state](Widget &widget) {
                  state.clicked = widget.value_bool;
                  ++state.toggles;
              });
    ui.text_field("name", text.c_str(), rect(20.0f, 100.0f, 180.0f, 28.0f),
                  [&text](Widget &widget) { text = widget.text; });
    ui.list("items", {"ALPHA", "BETA", "GAMMA"}, 0,
            rect(220.0f, 20.0f, 140.0f, 66.0f),
            [&state](Widget &) { ++state.list_selections; });
    ui.scrollbar("zoom", rect(20.0f, 140.0f, 180.0f, 14.0f), 0.0f, 0.0f,
                 100.0f, false);
    ui.end();

    CHECK(!ui.dragging("grid"));
    CHECK(std::string(ui.focused_id()) == "grid");

    UiInput release = press;
    release.mouse_x = 70.0f;
    release.mouse_y = 74.0f;
    release.mouse_clicked = false;
    release.mouse_down = false;
    release.mouse_released = true;
    ui.inject_mouse(release);

    ui.begin(0.0f, 0.0f, false, false, false);
    ui.icon_button("play", IconId::Play, rect(20.0f, 20.0f, 32.0f, 32.0f));
    ui.toggle("grid", "GRID", rect(20.0f, 60.0f, 100.0f, 28.0f), state.clicked,
              [&state](Widget &widget) {
                  state.clicked = widget.value_bool;
                  ++state.toggles;
              });
    ui.text_field("name", text.c_str(), rect(20.0f, 100.0f, 180.0f, 28.0f),
                  [&text](Widget &widget) { text = widget.text; });
    ui.list("items", {"ALPHA", "BETA", "GAMMA"}, 0,
            rect(220.0f, 20.0f, 140.0f, 66.0f),
            [&state](Widget &) { ++state.list_selections; });
    ui.scrollbar("zoom", rect(20.0f, 140.0f, 180.0f, 14.0f), 0.0f, 0.0f,
                 100.0f, false);
    ui.end();

    CHECK(state.clicked);
    CHECK_EQ(state.toggles, 1);
    CHECK(ui.ui_dirty());
    CHECK(!ui.dragging("grid"));
    CHECK(ui.find("grid")->value_bool);
}

void test_ui_text_input() {
    UI ui;
    ClickState state;
    std::string text = "ABC";
    declare_click_ui(ui, state, text);

    ui.focus("name");
    CHECK(std::string(ui.focused_id()) == "name");
    CHECK(ui.inject_text("D"));
    CHECK(text == "ABCD");

    ui.inject_key(UiKey::Left);
    CHECK(ui.inject_text("X"));
    CHECK(text == "ABCXD");

    ui.inject_key(UiKey::Backspace);
    CHECK(text == "ABCD");

    ui.inject_key(UiKey::End);
    CHECK(ui.inject_text("!"));
    CHECK(text == "ABCD!");
}

void test_ui_popups_and_shortcuts() {
    UI ui;
    int shortcut_count = 0;
    bool modal_closed = false;

    ui.set_screen_rect(rect(0.0f, 0.0f, 800.0f, 600.0f));
    ui.bind_shortcut("accept", UiKey::Enter, 0,
                     [&shortcut_count]() { ++shortcut_count; });
    ui.bind_shortcut("escape", UiKey::Escape, kUiModCtrl,
                     [&modal_closed]() { modal_closed = true; });

    ui.begin(0.0f, 0.0f, false, false, false);
    ui.button("open", "OPEN", rect(10.0f, 10.0f, 80.0f, 24.0f),
              [&ui](Widget &) { ui.open_popup("menu", rect(10.0f, 40.0f, 150.0f, 90.0f)); });
    ui.end();

    CHECK(!ui.popup_open("menu"));
    CHECK(ui.inject_key(UiKey::Enter));
    CHECK_EQ(shortcut_count, 1);

    ui.begin(0.0f, 0.0f, false, false, false);
    ui.button("open", "OPEN", rect(10.0f, 10.0f, 80.0f, 24.0f));
    ui.end();
    Widget *open = ui.find("open");
    CHECK(open != nullptr);
    open->on_change(*open);
    CHECK(ui.popup_open("menu"));

    ui.begin(0.0f, 0.0f, false, false, false);
    CHECK(ui.begin_popup("menu", rect(10.0f, 40.0f, 150.0f, 90.0f)));
    ui.button("menu.item", "ITEM", rect(16.0f, 46.0f, 120.0f, 24.0f));
    ui.end_popup();
    ui.end();

    CHECK(ui.find("menu.item") != nullptr);
    CHECK(ui.find("menu.item")->visible);

    ui.close_top_popup();
    CHECK(!ui.popup_open("menu"));

    /* A menu owns its popup id, but the selector itself must remain
     * hittable while the popup is closed. */
    ui.begin(50.0f, 20.0f, true, true, false);
    ui.menu("input", "Input", rect(10.0f, 10.0f, 80.0f, 24.0f),
            "input.popup");
    ui.end();
    ui.begin(50.0f, 20.0f, false, false, true);
    ui.menu("input", "Input", rect(10.0f, 10.0f, 80.0f, 24.0f),
            "input.popup");
    ui.end();
    CHECK(ui.popup_open("input.popup"));

    ui.close_top_popup();
    CHECK(!ui.popup_open("input.popup"));

    ui.open_popup("modal", rect(0.0f, 0.0f, 200.0f, 200.0f), true);
    CHECK(ui.any_modal_popup());
    ui.close_popup("modal");
    CHECK(!ui.any_modal_popup());

    CHECK(ui.inject_key(UiKey::Escape, kUiModCtrl));
    CHECK(modal_closed);
}

void test_ui_slider_drag() {
    UI ui;
    float zoom = 10.0f;

    auto declare = [&ui, &zoom]() {
        ui.begin(0.0f, 0.0f, false, false, false);
        ui.slider("zoom", "ZOOM", rect(0.0f, 0.0f, 100.0f, 20.0f), 0.0f,
                  100.0f, zoom, [&zoom](Widget &widget) { zoom = widget.value; });
        ui.end();
    };

    declare();
    CHECK_NEAR(zoom, 10.0f, 0.001f);

    UiInput press;
    press.mouse_x = 50.0f;
    press.mouse_y = 10.0f;
    press.mouse_down = true;
    press.mouse_clicked = true;
    ui.inject_mouse(press);
    declare();
    CHECK(ui.dragging("zoom"));
    CHECK_NEAR(zoom, 50.0f, 0.001f);

    UiInput drag = press;
    drag.mouse_clicked = false;
    drag.mouse_x = 80.0f;
    ui.inject_mouse(drag);
    declare();
    CHECK_NEAR(zoom, 80.0f, 0.001f);

    UiInput release = drag;
    release.mouse_down = false;
    release.mouse_released = true;
    ui.inject_mouse(release);
    declare();
    CHECK(!ui.dragging("zoom"));
    CHECK_NEAR(zoom, 80.0f, 0.001f);
}

void test_ui_compact_widgets() {
    UI ui;

    ui.begin(0.0f, 0.0f, false, false, false);
    ui.slider("volume", "Vol", rect(0.0f, 0.0f, 200.0f, 20.0f), -60.0f, 6.0f,
              0.0f, std::function<void(Widget &)>{}, true, 1);
    ui.scrollbar("scroll", rect(0.0f, 30.0f, 200.0f, 14.0f), 0.0f, 0.0f,
                 100.0f, false, std::function<void(Widget &)>{}, 0.4f);
    ui.end();

    const Widget *volume = ui.find("volume");
    const Widget *scroll = ui.find("scroll");
    CHECK(volume != nullptr);
    CHECK(scroll != nullptr);
    CHECK(volume->compact);
    CHECK_EQ(volume->precision, 1);
    CHECK_NEAR(scroll->visible_ratio, 0.4f, 0.0001f);

    ui.begin(0.0f, 0.0f, false, false, false);
    ui.scrollbar("scroll", rect(0.0f, 30.0f, 200.0f, 14.0f), 0.0f, 0.0f,
                 100.0f, false, std::function<void(Widget &)>{}, 5.0f);
    ui.end();
    CHECK_NEAR(ui.find("scroll")->visible_ratio, 1.0f, 0.0001f);
}

void test_ui_list_selection() {
    UI ui;
    int selected = 0;
    int selections = 0;
    auto declare = [&]() {
        ui.set_screen_rect(rect(0.0f, 0.0f, 800.0f, 600.0f));
        ui.list("items", {"ALPHA", "BETA", "GAMMA"}, selected,
                rect(220.0f, 20.0f, 140.0f, 66.0f),
                [&](Widget &widget) {
                    selected = widget.selected_item;
                    ++selections;
                });
        ui.end();
    };

    ui.begin(0.0f, 0.0f, false, false, false);
    declare();
    CHECK_EQ(selected, 0);
    CHECK_EQ(selections, 0);

    UiInput press;
    press.mouse_x = 230.0f;
    /* Second row: the list starts at y=20 with 22px rows. */
    press.mouse_y = 43.0f;
    press.mouse_clicked = true;
    press.mouse_down = true;
    ui.inject_mouse(press);
    ui.begin(0.0f, 0.0f, false, false, false);
    declare();
    CHECK(ui.dragging("items"));

    UiInput release = press;
    release.mouse_clicked = false;
    release.mouse_down = false;
    release.mouse_released = true;
    ui.inject_mouse(release);
    ui.begin(0.0f, 0.0f, false, false, false);
    declare();

    CHECK_EQ(selected, 1);
    CHECK_EQ(selections, 1);
    CHECK(!ui.dragging("items"));
}

void test_ui_list_icons() {
    UI ui;
    ui.begin(0.0f, 0.0f, false, false, false);
    ui.list("icons", {"ONE", "TWO"},
            {IconId::Folder, IconId::Wave}, 0,
            rect(20.0f, 20.0f, 140.0f, 66.0f));
    ui.end();

    const Widget *widget = ui.find("icons");
    CHECK(widget != nullptr);
    CHECK_EQ(widget->item_icons.size(), 2);
    CHECK(widget->item_icons[0] == IconId::Folder);
    CHECK(widget->item_icons[1] == IconId::Wave);
}

void test_ui_list_row_at() {
    UI ui;
    ui.begin(0.0f, 0.0f, false, false, false);
    ui.list("rows", {"A", "B", "C"}, 0,
            rect(20.0f, 20.0f, 140.0f, 66.0f));
    ui.end();

    CHECK_EQ(ui.list_row_at("rows", 30.0f, 25.0f), 0);
    CHECK_EQ(ui.list_row_at("rows", 30.0f, 47.0f), 1);
    CHECK_EQ(ui.list_row_at("rows", 30.0f, 70.0f), 2);
    CHECK_EQ(ui.list_row_at("rows", 30.0f, 86.0f), -1);
    CHECK_EQ(ui.list_row_at("rows", 10.0f, 25.0f), -1);
    CHECK_EQ(ui.list_row_at("missing", 30.0f, 25.0f), -1);
}

void test_ui_hovered_widget() {
    UI ui;
    ui.begin(50.0f, 30.0f, false, false, false);
    ui.button("hit", "HIT", rect(20.0f, 20.0f, 100.0f, 30.0f));
    ui.end();

    const Widget *hovered = ui.hovered_widget();
    CHECK(hovered != nullptr);
    CHECK(hovered && std::string(hovered->id) == "hit");

    UI away;
    away.begin(300.0f, 300.0f, false, false, false);
    away.button("hit", "HIT", rect(20.0f, 20.0f, 100.0f, 30.0f));
    away.end();
    CHECK(away.hovered_widget() == nullptr);
}

void test_ui_text_field_font() {
    UI ui;

    ui.begin(0.0f, 0.0f, false, false, false);
    ui.text_field("tempo", "120.000", rect(20.0f, 20.0f, 90.0f, 28.0f));
    ui.end();
    CHECK(ui.find("tempo") != nullptr);
    CHECK(ui.find("tempo")->font == FontId::Small);

    /* The font-aware overload must reach the existing widget on update, not
     * just on first declaration. The tempo field uses it for a slightly larger
     * display font. */
    ui.begin(0.0f, 0.0f, false, false, false);
    ui.text_field("tempo", "120.000", rect(20.0f, 20.0f, 90.0f, 28.0f),
                  FontId::Medium);
    ui.end();
    CHECK(ui.find("tempo")->font == FontId::Medium);
}

void test_fx_plugin_grid_capacity() {
    const int wide = 1200;
    const int tall = fx_plugin_min_panel_height() + 20;

    const FxPluginGridLayout twelve = fx_plugin_grid_layout(12, wide, tall);
    CHECK_EQ(twelve.cols, 2);
    CHECK_EQ(twelve.rows, 6);
    CHECK_EQ(twelve.max_scroll_rows, 0);
    CHECK(twelve.content_height <= tall);

    const FxPluginGridLayout eighteen = fx_plugin_grid_layout(18, wide, tall);
    CHECK_EQ(eighteen.cols, 3);
    CHECK_EQ(eighteen.rows, 6);
    CHECK_EQ(eighteen.max_scroll_rows, 0);
    CHECK(eighteen.content_height <= tall);

    const FxPluginGridLayout nineteen = fx_plugin_grid_layout(19, wide, tall);
    CHECK_EQ(nineteen.cols, 3);
    CHECK_EQ(nineteen.rows, 7);
    CHECK_EQ(nineteen.max_scroll_rows, 1);
    CHECK(nineteen.content_height > tall);
}

void test_asset_resolution() {
    CHECK(!asset_root().empty());
    CHECK(asset_exists("icon_atlas.rgba"));
    std::vector<unsigned char> bytes;
    CHECK(read_asset("Inter_24pt-Regular.ttf", &bytes));
    CHECK(bytes.size() > 1024u);
}

} // namespace

int main() {
    test_theme_constants();
    test_layout();
    test_track_control_layout();
    test_ui_focus_and_dirty();
    test_ui_list_selection();
    test_ui_list_icons();
    test_ui_list_row_at();
    test_ui_hovered_widget();
    test_ui_text_input();
    test_ui_text_field_font();
    test_ui_popups_and_shortcuts();
    test_ui_slider_drag();
    test_ui_compact_widgets();
    test_fx_plugin_grid_capacity();
    test_asset_resolution();

    std::cout << "phase5: " << g_checks << " checks, " << g_failures
              << " failures\n";
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
