#include "app_internal.h"

namespace nw {
namespace app {

Rect project_popup_rect(const App &app) {
    const std::size_t recent_rows =
        app.project_popup == ProjectPopupMode::Open
            ? std::min<std::size_t>(6, std::max<std::size_t>(1, app.recents.size()))
            : 0;
    const float height =
        recent_rows > 0
            ? 76.0f + static_cast<float>(recent_rows) * 26.0f + 8.0f + 26.0f + 12.0f
            : 130.0f;
    return rect(static_cast<float>(app.fb_width) * 0.5f - 210.0f,
                static_cast<float>(app.fb_height) * 0.5f - height * 0.5f,
                420.0f, height);
}

void declare_ui(App &app) {
    UI &ui = app.ui;
    Arrangement &arr = app.arrangement;
    const Rect &toolbar = app.layout.toolbar;
    const Rect &master = app.layout.master;

    ui.set_screen_rect(rect(0.0f, 0.0f,
                            static_cast<float>(app.fb_width),
                            static_cast<float>(app.fb_height)));

    const Rect &headers = app.layout.track_headers;
    const float sidebar_w = headers.w;
    /* Pan and Vol share one measured label column, so both faders start at
     * the same x. The two strings are constant for the whole frame. */
    const float track_label_w =
        std::max(app.renderer.text_width("Pan", FontId::Small),
                 app.renderer.text_width("Vol", FontId::Small)) +
        kTrackSliderLabelGap;
    std::vector<std::string> input_source_base = {"<Select Input>"};
    const uint32_t jack_input_count = nw_audio_input_port_count(app.audio);
    if (jack_input_count > 0) {
        for (uint32_t p = 0; p < jack_input_count; ++p) {
            if (const char *name = nw_audio_input_port_name(app.audio, p)) {
                input_source_base.emplace_back(name);
            }
        }
    } else {
        /* Keep the familiar labels when no JACK server is available; capture
         * falls back to the rendered mix in that mode. */
        input_source_base.insert(input_source_base.end(),
                                 {"Input 1", "Input 2", "Input 3", "Bus 1"});
    }

    ui.begin_layer(UiLayer::Sidebar);
    /* Scrolled track rows must not paint their controls into the ruler or
     * transport above the header viewport. */
    ui.set_widget_clip(headers);
    for (int i = 0; i < arr.track_count(); ++i) {
        const StableId track_id = arr.track_id(i);
        const float row_h_full = arr.track_height(i);
        const float row_y = headers.y + arr.track_top(i) -
                            arr.vertical_scroll();
        if (row_y + row_h_full <= headers.y ||
            row_y >= headers.y + headers.h) continue;
        const float row_h =
            std::min(row_h_full, headers.y + headers.h - row_y);
        if (row_h < 24.0f) continue;
        const bool collapsed = arr.track_collapsed(i);

        TrackModel *track = find_track_model(app, track_id);
        if (!track) continue;

        const std::string key = std::to_string(track_id);
        const std::string fx_id = "track.fx.open." + key;
        const std::string delete_id = "track.delete." + key;
        const std::string solo_id = "track.solo." + key;
        const std::string mute_id = "track.mute." + key;
        const std::string arm_id = "track.arm." + key;
        const std::string input_id = "track.input." + key;
        const std::string input_popup = "track.input.popup." + key;
        const std::string input_list_id = "track.input.list." + key;
        const std::string pan_id = "track.pan." + key;
        const std::string vol_id = "track.vol." + key;
        const std::string collapse_id = "track.collapse." + key;

        const float sidebar_x = headers.x + kTrackSidebarInset;
        /* All five header buttons share one size and one row so they line up
         * with the vertically centered track title. */
        const float button_size = kTrackHeaderButtonSize;
        const float button_gap = 6.0f;
        const float button_w = button_size * 4.0f + button_gap * 3.0f;
        const float button_x = headers.x + sidebar_w - kTrackSidebarInset -
                               button_w;
        const float button_y = row_y + kTrackHeaderTopOffset;

        ui.icon_button(collapse_id.c_str(),
                       collapsed ? IconId::Expanded : IconId::Collapsed,
                       rect(sidebar_x, row_y + row_h - kTrackCollapseInset,
                            12.0f, 12.0f),
                       [&app, track_id](Widget &) {
                           TrackModel *model = find_track_model(app, track_id);
                           if (!model) return;
                           model->collapsed = !model->collapsed;
                           publish_project(app);
                       });
        if (Widget *widget = ui.find(collapse_id.c_str())) {
            widget->icon_size = 10;
        }

        if (sidebar_w >= 150.0f) {
            ui.button(fx_id.c_str(), "FX",
                      rect(button_x, button_y, button_size, button_size),
                      [&app, track_id](Widget &) {
                          app.fx.open = true;
                          app.fx.master = false;
                          app.fx.track = track_id;
                          app.fx.param_scroll_px = 0.0f;
                          app.fx.plugin_scroll_px = 0.0f;
                          app.ui.close_all_popups();
                          app.ui.open_popup("fx.rack", fx_rack_rect(app), true, PopupSurface::Panel);
                      });
            if (Widget *widget = ui.find(fx_id.c_str())) {
                widget->font = FontId::SmallButton;
            }
            ui.toggle(solo_id.c_str(), "S",
                      rect(button_x + button_size + button_gap, button_y,
                           button_size, button_size),
                      track->solo, kThemeSoloActive,
                      [&app, track_id](Widget &widget) {
                          TrackModel *model = find_track_model(app, track_id);
                          if (!model) return;
                          TrackMix mix = track_mix_of(*model);
                          mix.solo = widget.value_bool;
                          set_track_mix(app, track_id, mix);
                      });
            if (Widget *widget = ui.find(solo_id.c_str())) {
                widget->font = FontId::SmallButton;
            }
            ui.toggle(mute_id.c_str(), "M",
                      rect(button_x + (button_size + button_gap) * 2.0f,
                           button_y, button_size, button_size),
                      track->muted, kThemeMuteActive,
                      [&app, track_id](Widget &widget) {
                          TrackModel *model = find_track_model(app, track_id);
                          if (!model) return;
                          TrackMix mix = track_mix_of(*model);
                          mix.muted = widget.value_bool;
                          set_track_mix(app, track_id, mix);
                      });
            if (Widget *widget = ui.find(mute_id.c_str())) {
                widget->font = FontId::SmallButton;
            }
            ui.icon_button(arm_id.c_str(), IconId::Record,
                           rect(button_x + (button_size + button_gap) * 3.0f,
                                button_y, button_size, button_size),
                           [&app, track_id](Widget &) {
                               TrackModel *model = find_track_model(app, track_id);
                               if (!model) return;
                               model->record_armed = !model->record_armed;
                               publish_project(app);
                           });
            if (Widget *widget = ui.find(arm_id.c_str())) {
                widget->value_bool = track->record_armed;
                widget->active_color = kThemeAccentRed;
                widget->icon_size = 9;
            }
            ui.icon_button(
                delete_id.c_str(), IconId::Close,
                rect(sidebar_x, button_y, button_size, button_size),
                [&app, track_id](Widget &) {
                    app.delete_track_id = track_id;
                    app.ui.close_all_popups();
                    app.ui.open_popup(
                        "delete.track",
                        rect(static_cast<float>(app.fb_width) * 0.5f - 180.0f,
                             static_cast<float>(app.fb_height) * 0.5f - 60.0f,
                             360.0f, 120.0f),
                        true);
                });
            if (Widget *widget = ui.find(delete_id.c_str())) {
                widget->icon_size = 12;
            }
        }

        if (!collapsed && row_h >= 80.0f && sidebar_w >= 150.0f) {
            const std::string display = track->input_source_name.empty()
                ? "<Select Input>" : track->input_source_name;
            ui.menu(input_id.c_str(), display.c_str(),
                    rect(sidebar_x, row_y + kTrackInputTopOffset,
                         sidebar_w - 2.0f * kTrackSidebarInset, 28.0f),
                    input_popup.c_str());

            if (ui.popup_open(input_popup.c_str())) {
                std::vector<std::string> input_sources = input_source_base;
                if (display != "<Select Input>" &&
                    std::find(input_sources.begin(), input_sources.end(),
                              display) == input_sources.end()) {
                    input_sources.insert(input_sources.begin() + 1, display);
                }
                /* begin_popup preserves the width from UI::menu's click
                 * handler (widget.rect.w) so the dropdown matches the button
                 * exactly, but updates the height to grow with content. */
                constexpr float kRowH = 22.0f; /* matches kListRowHeight */
                const float list_h = static_cast<float>(input_sources.size()) * kRowH;
                /* Leave the same 4px gap below the selector as the original
                 * UI so the popup's soft shadow does not overlap the button. */
                const float popup_y = row_y + kTrackInputTopOffset + 32.0f;
                ui.begin_popup(input_popup.c_str(),
                               rect(sidebar_x, popup_y,
                                    sidebar_w - 2.0f * kTrackSidebarInset,
                                    list_h + 8.0f));
                int selected = -1;
                for (std::size_t s = 0; s < input_sources.size(); ++s) {
                    if (input_sources[s] == display) selected = static_cast<int>(s);
                }
                /* Fill the popup interior edge-to-edge: an inset list makes
                 * the dropdown narrower than the selector button above and
                 * leaves its own soft shadow visibly wider than the menu. */
                ui.list(input_list_id.c_str(), input_sources, selected,
                        rect(sidebar_x + 1.0f, popup_y + 1.0f,
                             sidebar_w - 2.0f * kTrackSidebarInset - 2.0f,
                             list_h),
                        [&app, track_id, input_popup, input_sources](Widget &widget) {
                            if (widget.selected_item >= 0 &&
                                static_cast<std::size_t>(widget.selected_item) <
                                    input_sources.size()) {
                                const std::string &source =
                                    input_sources[static_cast<std::size_t>(
                                        widget.selected_item)];
                                TrackModel *model = find_track_model(app, track_id);
                                if (model) {
                                    model->input_source_name = source;
                                    nw_audio_set_track_input(
                                        app.audio, track_id,
                                        source == "<Select Input>"
                                            ? nullptr : source.c_str());
                                    publish_project(app);
                                }
                            }
                            app.ui.close_popup(input_popup.c_str());
                        });
                ui.end_popup();
            }
        }

        const TrackControlLayout controls =
            track_control_layout(headers, row_y, row_h_full, collapsed);
        /* Drawing labels separately keeps them aligned with the delete and
         * collapse buttons without making the label clickable. */
        const float control_right = sidebar_x + sidebar_w -
                                    2.0f * kTrackSidebarInset;
        auto declare_track_label = [&ui](const std::string &id,
                                         const char *text, const Rect &r) {
            ui.custom(id.c_str(), r, [text](Renderer &renderer,
                                            const Rect &label_rect) {
                renderer.text(label_rect.x,
                              label_rect.y +
                                  (label_rect.h -
                                   renderer.text_height(FontId::Small)) *
                                      0.5f,
                              text, kThemeText, FontId::Small);
            });
        };

        if (controls.show_pan) {
            declare_track_label("track.pan.label." + key, "Pan",
                                rect(sidebar_x, controls.pan.y,
                                     track_label_w, controls.pan.h));
            const float slider_x = sidebar_x + track_label_w;
            ui.slider(pan_id.c_str(), "",
                      rect(slider_x, controls.pan.y,
                           std::max(0.0f, control_right - slider_x),
                           controls.pan.h),
                      -1.0f, 1.0f, track->pan,
                      [&app, track_id](Widget &widget) {
                          TrackModel *model = find_track_model(app, track_id);
                          if (!model) return;
                          TrackMix mix = track_mix_of(*model);
                          mix.pan = widget.value;
                          set_track_mix(app, track_id, mix);
                      }, true, 2);
        }
        if (controls.show_vol) {
            declare_track_label("track.vol.label." + key, "Vol",
                                rect(sidebar_x, controls.vol.y,
                                     track_label_w, controls.vol.h));
            const float slider_x = sidebar_x + track_label_w;
            ui.slider(vol_id.c_str(), "",
                      rect(slider_x, controls.vol.y,
                           std::max(0.0f, control_right - slider_x),
                           controls.vol.h),
                      kMinVolumeDb, kMaxVolumeDb, gain_to_db(track->volume),
                      [&app, track_id](Widget &widget) {
                          TrackModel *model = find_track_model(app, track_id);
                          if (!model) return;
                          TrackMix mix = track_mix_of(*model);
                          mix.volume = db_to_gain(widget.value);
                          set_track_mix(app, track_id, mix);
                      }, true, 1);
        }
    }
    ui.set_widget_clip(Rect{});

    const std::string master_fx_id = "master.fx.open";
    const std::string master_vol_id = "master.volume";
    if (sidebar_w >= 150.0f) {
        ui.button(master_fx_id.c_str(), "FX",
                  rect(headers.x + sidebar_w - 36.0f, master.y + 8.0f,
                       24.0f, 24.0f),
                  [&app](Widget &) {
                      app.fx.open = true;
                      app.fx.master = true;
                      app.fx.track = kInvalidStableId;
                      app.fx.param_scroll_px = 0.0f;
                      app.fx.plugin_scroll_px = 0.0f;
                      app.ui.close_all_popups();
                      app.ui.open_popup("fx.rack", fx_rack_rect(app), true, PopupSurface::Panel);
                  });
        ui.slider(master_vol_id.c_str(), "Vol",
                  rect(headers.x + 12.0f, master.y + master.h - 26.0f,
                       sidebar_w - 24.0f, 14.0f),
                  kMinVolumeDb, kMaxVolumeDb,
                  gain_to_db(app.project.master.volume),
                  [&app](Widget &widget) {
                      set_master_volume(app, widget.value);
                  }, true, 1);
    }

    const Rect &hs = app.layout.hscrollbar;
    const float scroll_max = arr.max_scroll_beats(static_cast<int>(hs.w));
    const float visible_ratio = arr.content_beats() > 0.0f
        ? arr.visible_beats(static_cast<int>(hs.w)) / arr.content_beats()
        : 1.0f;
    ui.scrollbar("arrange.hscroll", hs, arr.scroll_beats(), 0.0f, scroll_max,
                 false,
                 [&app](Widget &widget) {
                     app.arrangement.set_scroll_beats(widget.value);
                     app.static_dirty = true;
                 }, visible_ratio);
    ui.end_layer();

    const bool playing = nw_audio_playing(app.audio) != 0;
    const float button_y = toolbar.y + 10.0f;
    const float button_h = 40.0f;
    constexpr float kMediaIcon = 14.0f;
    constexpr float kControlIcon = 20.0f;
    constexpr float kStandardIcon = 16.0f;

    auto add_transport_icon = [&](const char *id, IconId icon, float ix,
                                  float iw, float glyph, bool active,
                                  Color active_color,
                                  std::function<void(Widget &)> on_change) {
        ui.icon_button(id, icon, rect(ix, button_y, iw, button_h),
                       std::move(on_change));
        if (Widget *widget = ui.find(id)) {
            widget->value_bool = active;
            widget->active_color = active_color;
            widget->icon_size = static_cast<int>(glyph);
        }
    };

    add_transport_icon("app.menu", IconId::Menu, 10.0f, 40.0f,
                       kControlIcon, ui.popup_open("app.menu"),
                       c255(225, 230, 242, 128), [&app](Widget &) {
                           const bool was_open = app.ui.popup_open("app.menu");
                           app.ui.close_all_popups();
                           if (!was_open) {
                               app.ui.open_popup("app.menu",
                                                 rect(10.0f, 54.0f,
                                                      190.0f, 218.0f),
                                                 false);
                           }
                       });

    const float gap = 4.0f;
    const float wide = 76.0f;
    const float small = 60.0f;
    float x = 66.0f;
    add_transport_icon("transport.play", IconId::Play, x, wide,
                       kMediaIcon, playing, kThemeAccentGreen,
                       [&app](Widget &) {
                           const bool next = nw_audio_playing(app.audio) == 0;
                           nw_audio_set_playing(app.audio, next ? 1 : 0);
                       });
    add_transport_icon("transport.loop", IconId::Loop, x + wide + gap,
                       wide, kStandardIcon, app.project.loop.enabled,
                       kThemeAccentBlue, [&app](Widget &) {
                           LoopRegion next = app.project.loop;
                           next.enabled = !app.project.loop.enabled;
                           if (next.enabled && !(next.right > next.left)) {
                               const double visible =
                                   app.arrangement.time_from_beat(
                                       app.arrangement.scroll_beats());
                               next.left = std::max(0.0, visible);
                               next.right = next.left + 4.0;
                           }
                           apply_edit_flags(app, app.editor->set_loop(next));
                       });
    add_transport_icon("transport.stop", IconId::Stop,
                       x + 2.0f * (wide + gap), wide, kMediaIcon, false,
                       kThemeAccent, [&app](Widget &) { stop_transport(app); });
    add_transport_icon("transport.record", IconId::Record,
                       x + 3.0f * (wide + gap), wide, kMediaIcon,
                       app.recording, kThemeAccentRed, [&app](Widget &) {
                           if (app.recording) {
                               finish_recording(app);
                           } else {
                               start_recording(app);
                           }
                       });
    const float add_track_x = x + 4.0f * (wide + gap) + 12.0f;
    const float metronome_x = add_track_x + small + gap;
    const float tempo_x = metronome_x + small + gap;
    add_transport_icon("track.add", IconId::AddTrack, add_track_x, small,
                       kControlIcon, false, kThemeAccentGreen,
                       [&app](Widget &) { add_track_now(app); });
    add_transport_icon("transport.metronome", IconId::Metronome,
                       metronome_x, small, kControlIcon, app.metronome,
                       kThemeAccent, [&app](Widget &) {
                           app.metronome = !app.metronome;
                           nw_audio_set_metronome(app.audio, app.metronome);
                       });

    const Widget *previous_tempo = ui.find("transport.tempo");
    const bool tempo_focused = previous_tempo && previous_tempo->focused;
    if (!tempo_focused) {
        app.tempo_text = format_tempo(app.project.tempo);
        app.tempo_editing = false;
    } else if (!app.tempo_was_focused && !app.tempo_editing) {
        /* The original cleared the tempo box on focus gain. Doing it here,
         * before the field is redeclared, keeps the first typed character. */
        app.tempo_text.clear();
        app.tempo_editing = true;
    }
    app.tempo_was_focused = tempo_focused;
    if (!app.tempo_editing && app.tempo_text.empty()) {
        app.tempo_text = format_tempo(app.project.tempo);
    }

    Widget &tempo_widget = ui.text_field(
        "transport.tempo", app.tempo_text.c_str(),
        rect(tempo_x, button_y, 90.0f, button_h), FontId::Medium,
        [&app](Widget &widget) {
            if (widget.activation == 1) {
                const double tempo =
                    std::strtod(app.tempo_text.c_str(), nullptr);
                if (tempo > 0.0) {
                    apply_edit_flags(app, app.editor->set_tempo(tempo));
                }
                app.tempo_text = format_tempo(app.project.tempo);
                app.tempo_editing = false;
                widget.text = app.tempo_text;
                widget.cursor = widget.text.size();
                widget.activation = 0;
                return;
            }
            app.tempo_text = widget.text;
        });
    tempo_widget.medium_bg = true;
    tempo_widget.center_text = true;

    add_transport_icon("transport.snap", IconId::Snap,
                       toolbar.w - 96.0f, 40.0f, kControlIcon,
                       app.editor->snap().enabled, kThemeAccentBlue,
                       [&app](Widget &) {
                           app.editor->snap().enabled =
                               !app.editor->snap().enabled;
                       });
    add_transport_icon("files.toggle", IconId::Files,
                       toolbar.w - 50.0f, 40.0f, kStandardIcon,
                       app.files.open, kThemeAccentBlue,
                       [&app](Widget &) { toggle_file_browser(app); });

    ui.icon_button("ruler.scroll.left", IconId::ArrowLeft,
                   ruler_scroll_button_rect(app, false), [&app](Widget &) {
                       scroll_ruler_page(app, false);
                   });
    ui.icon_button("ruler.scroll.right", IconId::ArrowRight,
                   ruler_scroll_button_rect(app, true), [&app](Widget &) {
                       scroll_ruler_page(app, true);
                   });
    if (Widget *widget = ui.find("ruler.scroll.left")) {
        widget->icon_size = 16;
        widget->value_bool = true;
        widget->active_color = c255(214, 220, 234);
    }
    if (Widget *widget = ui.find("ruler.scroll.right")) {
        widget->icon_size = 16;
        widget->value_bool = true;
        widget->active_color = c255(214, 220, 234);
    }

    if (ui.popup_open("app.menu")) {
        const Rect menu = rect(10.0f, 54.0f, 190.0f, 218.0f);
        ui.begin_popup("app.menu", menu);
        ui.custom("app.menu.bg", menu, [](Renderer &renderer, const Rect &r) {
            renderer.rectf(r, kThemeDropdownBg);
        });
        const char *labels[] = {
            "Save Project", "Save Project As...", "Open Project",
            "Export Mixdown", "Undo", "Redo", "Exit",
        };
        for (int i = 0; i < 7; ++i) {
            const std::string id = "menu.item." + std::to_string(i);
            ui.button(id.c_str(), labels[i],
                      rect(menu.x + 6.0f, menu.y + 6.0f + 30.0f * i,
                           menu.w - 12.0f, 26.0f),
                      [&app, i](Widget &) {
                          app.ui.close_popup("app.menu");
                          switch (i) {
                          case 0: save_current_project(app); break;
                          case 1:
                              open_project_popup(app, ProjectPopupMode::Save);
                              break;
                          case 2:
                              open_project_popup(app, ProjectPopupMode::Open);
                              break;
                          case 3:
                              open_project_popup(app, ProjectPopupMode::Export);
                              break;
                          case 4:
                              cancel_active_gestures(app);
                              apply_edit_flags(app, app.editor->undo());
                              break;
                          case 5:
                              cancel_active_gestures(app);
                              apply_edit_flags(app, app.editor->redo());
                              break;
                          case 6:
                              if (app.window) {
                                  glfwSetWindowShouldClose(app.window, GLFW_TRUE);
                              }
                              break;
                          default: break;
                          }
                      });
            if (Widget *widget = ui.find(id.c_str())) {
                widget->transparent = true;
                widget->align_left = true;
                if (i == 4) widget->enabled = app.editor->can_undo();
                if (i == 5) widget->enabled = app.editor->can_redo();
            }
        }
        ui.end_popup();
    }

    if (app.project_popup != ProjectPopupMode::None) {
        const Rect popup = project_popup_rect(app);
        ui.begin_popup("project.popup", popup, true);
        const char *title =
            app.project_popup == ProjectPopupMode::Save ? "Save Project As:"
            : app.project_popup == ProjectPopupMode::Open ? "Open Project:"
                                                          : "Export Mixdown To:";
        ui.button("project.popup.title", title,
                  rect(popup.x + 6.0f, popup.y + 8.0f,
                       popup.w - 12.0f, 24.0f));
        if (Widget *widget = ui.find("project.popup.title")) widget->enabled = false;

        ui.text_field("project.popup.text", app.project_popup_buffer.c_str(),
                      rect(popup.x + 6.0f, popup.y + 34.0f,
                           popup.w - 12.0f, 30.0f),
                      [&app](Widget &widget) {
                          app.project_popup_buffer = widget.text;
                          if (widget.activation == 1) submit_project_popup(app);
                      });

        const float rows = app.project_popup == ProjectPopupMode::Open
            ? static_cast<float>(std::min<std::size_t>(
                  6, std::max<std::size_t>(1, app.recents.size())))
            : 0.0f;
        if (rows > 0.0f) {
            std::vector<std::string> labels;
            labels.reserve(app.recents.size());
            for (const RecentProject &recent : app.recents) {
                labels.push_back(recent.label + "  -  " + recent.path);
            }
            if (labels.empty()) labels.push_back("No recent projects found.");
            ui.list("project.popup.recents", labels, -1,
                    rect(popup.x + 6.0f, popup.y + 76.0f,
                         popup.w - 12.0f, rows * 26.0f - 4.0f),
                    [&app](Widget &widget) {
                        if (widget.selected_item < 0 ||
                            app.recents.empty()) return;
                        const std::size_t index =
                            static_cast<std::size_t>(widget.selected_item);
                        if (index >= app.recents.size()) return;
                        app.project_popup_buffer = app.recents[index].path;
                        submit_project_popup(app);
                    });
        }

        const float buttons_y = popup.y + popup.h - 38.0f;
        ui.button("project.popup.cancel", "CANCEL",
                  rect(popup.x + popup.w * 0.5f - 94.0f, buttons_y, 90.0f, 26.0f),
                  [&app](Widget &) {
                      app.project_popup = ProjectPopupMode::None;
                      app.ui.close_popup("project.popup");
                  });
        ui.button("project.popup.ok", "OK",
                  rect(popup.x + popup.w * 0.5f + 4.0f, buttons_y, 90.0f, 26.0f),
                  [&app](Widget &) { submit_project_popup(app); });
        ui.end_popup();

        if (app.project_popup_focus_pending) {
            ui.focus("project.popup.text");
            app.project_popup_focus_pending = false;
        }
    }

    if (ui.popup_open("delete.track")) {
        const Rect popup = rect(static_cast<float>(app.fb_width) * 0.5f - 180.0f,
                                static_cast<float>(app.fb_height) * 0.5f - 60.0f,
                                360.0f, 120.0f);
        ui.begin_popup("delete.track", popup, true);
        TrackModel *track = find_track_model(app, app.delete_track_id);
        const std::string label = "Delete " +
            (track ? track->name : std::string("track")) + "?";
        ui.button("delete.track.label", label.c_str(),
                  rect(popup.x + 12.0f, popup.y + 14.0f,
                       popup.w - 24.0f, 26.0f));
        if (Widget *widget = ui.find("delete.track.label")) widget->enabled = false;
        ui.button("delete.track.cancel", "CANCEL",
                  rect(popup.x + 76.0f, popup.y + 74.0f, 90.0f, 26.0f),
                  [&app](Widget &) { app.ui.close_popup("delete.track"); });
        ui.button("delete.track.ok", "DELETE",
                  rect(popup.x + 194.0f, popup.y + 74.0f, 90.0f, 26.0f),
                  [&app](Widget &) { delete_track_now(app, app.delete_track_id); });
        ui.end_popup();
    }

    if (app.files.open) {
        /* A chooser is opened from a modal FX popup, so it has to live in the
         * popup layer to stay above that popup's backdrop and remain clickable. */
        ui.begin_layer(app.files.chooser ? UiLayer::Popup : UiLayer::Sidebar);
        const Rect panel = app.layout.file_browser;
        Widget &background = ui.button("file.browser.bg", "", panel);
        background.enabled = false;

        ui.icon_button("file.browser.up", IconId::ArrowUp,
                       rect(panel.x + 4.0f, panel.y + 4.0f, 28.0f, 28.0f),
                       [&app](Widget &) {
                           fs::path parent = fs::path(app.files.path).parent_path();
                           if (!parent.empty()) browse_to(app, parent.string());
                       });
        ui.text_field("file.browser.path", app.files.typed_path.c_str(),
                      rect(panel.x + 36.0f, panel.y + 4.0f,
                           panel.w - 112.0f, 28.0f),
                      [&app](Widget &widget) {
                          app.files.typed_path = widget.text;
                          if (widget.activation == 1) {
                              browse_to(app, app.files.typed_path);
                          }
                      });
        ui.button("file.browser.go", "GO",
                  rect(panel.x + panel.w - 72.0f, panel.y + 4.0f,
                       32.0f, 28.0f),
                  [&app](Widget &) { browse_to(app, app.files.typed_path); });
        ui.icon_button("file.browser.close", IconId::Close,
                       rect(panel.x + panel.w - 36.0f, panel.y + 4.0f,
                            28.0f, 28.0f),
                       [&app](Widget &) {
                           app.files.open = false;
                           app.files.chooser = false;
                       });

        const FileBrowserLayout layout =
            file_browser_layout(panel, app.files.bookmarks.size());

        std::vector<std::string> bookmark_names;
        std::vector<IconId> bookmark_icons;
        std::vector<ListTrailingIcon> bookmark_trailing;
        std::vector<bool> bookmark_trailing_always;
        bookmark_names.reserve(app.files.bookmarks.size());
        bookmark_icons.reserve(app.files.bookmarks.size());
        bookmark_trailing.reserve(app.files.bookmarks.size());
        bookmark_trailing_always.reserve(app.files.bookmarks.size());
        for (const FileEntry &entry : app.files.bookmarks) {
            bookmark_names.push_back(entry.name);
            bookmark_icons.push_back(
                entry.is_dir ? IconId::Folder
                             : (has_wav_extension(entry.name) ? IconId::Wave
                                                              : IconId::File));
            bookmark_trailing.push_back(ListTrailingIcon::Close);
            bookmark_trailing_always.push_back(false);
        }
        if (bookmark_names.empty()) bookmark_names.push_back("(no bookmarks)");
        ui.list("file.browser.bookmarks", bookmark_names, bookmark_icons,
                bookmark_trailing, bookmark_trailing_always, -1,
                layout.bookmarks);
        if (Widget *widget = ui.find("file.browser.bookmarks")) {
            if (app.files.bookmarks.empty()) widget->enabled = false;
        }

        ui.custom("file.browser.separator", layout.separator,
                  [](Renderer &renderer, const Rect &r) {
                      renderer.rectf(r, kThemeBgBorder);
                  });

        std::vector<std::string> names;
        std::vector<IconId> icons;
        std::vector<ListTrailingIcon> trailing;
        std::vector<bool> trailing_always;
        names.reserve(app.files.entries.size());
        icons.reserve(app.files.entries.size());
        trailing.reserve(app.files.entries.size());
        trailing_always.reserve(app.files.entries.size());
        int selected_index = -1;
        for (std::size_t i = 0; i < app.files.entries.size(); ++i) {
            const FileEntry &entry = app.files.entries[i];
            names.push_back(entry.name);
            icons.push_back(entry.is_dir
                                ? IconId::Folder
                                : (has_wav_extension(entry.name) ? IconId::Wave
                                                                 : IconId::File));
            const bool bookmarked = is_file_bookmarked(app, entry.path);
            trailing.push_back(bookmarked ? ListTrailingIcon::StarActive
                                          : ListTrailingIcon::Star);
            trailing_always.push_back(bookmarked);
            if (entry.path == app.files.selected) {
                selected_index = static_cast<int>(i);
            }
        }
        if (names.empty()) names.push_back("(empty folder)");
        ui.list("file.browser.list", names, icons, trailing, trailing_always,
                selected_index, layout.files);

        const char *footer = app.files.status.empty()
            ? (app.files.chooser ? "Double-click a file to select"
                                 : "Double-click a .wav to insert")
            : app.files.status.c_str();
        ui.button("file.browser.status", footer, layout.footer);
        if (Widget *widget = ui.find("file.browser.status")) widget->enabled = false;
        if (app.files.focus_path_pending) {
            ui.focus("file.browser.path");
            app.files.focus_path_pending = false;
        }
        ui.end_layer();
    }

    if (ui.popup_open("fx.rack")) {
        const Rect rack = fx_rack_rect(app);
        ui.begin_popup("fx.rack", rack, true, PopupSurface::Panel);
        std::vector<FxEntry> *chain = fx_chain_for(app);
        if (!chain) {
            app.fx.open = false;
            app.ui.close_popup("fx.rack");
        } else {
            const Rect body = rect(rack.x + 6.0f, rack.y + 6.0f,
                                   rack.w - 12.0f, rack.h - 12.0f);
            const Rect header = rect(body.x + 4.0f, body.y + 4.0f,
                                     body.w - 8.0f, 26.0f);
            const std::string title = app.fx.master
                ? "FX Rack - Master"
                : "FX Rack - Track " +
                      std::to_string([&]() {
                          for (std::size_t i = 0; i < app.project.tracks.size(); ++i) {
                              if (app.project.tracks[i].id == app.fx.track) return i + 1;
                          }
                          return std::size_t(1);
                      }());
            ui.button("fx.rack.title", title.c_str(),
                      rect(header.x + 2.0f, header.y,
                           header.w - 86.0f, header.h));
            if (Widget *widget = ui.find("fx.rack.title")) {
                widget->enabled = false;
                widget->transparent = true;
                widget->align_left = true;
                widget->font = FontId::Medium;
                widget->text_color = kThemeText;
            }
            ui.button("fx.rack.close", "Close",
                      rect(header.x + header.w - 76.0f, header.y,
                           76.0f, header.h),
                      [&app](Widget &) {
                          app.fx.open = false;
                          app.ui.close_popup("fx.rack");
                      });
            if (Widget *widget = ui.find("fx.rack.close")) {
                widget->font = FontId::Medium;
            }

            const Rect browser_rect = fx_plugins_rect(app);
            const float plugins_h = browser_rect.h;
            const float plugins_y = browser_rect.y;
            /* Header, 12px gap, 18px section labels, then an 8px bottom margin
             * below the labels before the panels start. Regions are kept apart
             * by a 12px gutter so their faint fills read as separate panels. */
            const float section_label_y = body.y + 42.0f;
            const float top_y = section_label_y + 26.0f;
            /* The plugin section label sits 19.5px above its panel; leave a
             * full gap between that label and the bottom of the upper panels. */
            const float panel_h = std::max(
                60.0f, plugins_y - top_y - 19.5f - kFxRegionGap);
            const Rect chain_rect = rect(body.x + 4.0f, top_y,
                                         kFxChainPanelWidth, panel_h);
            const Rect params_rect = fx_params_rect(app);
            const Rect plugins_rect = rect(body.x + 4.0f, plugins_y,
                                           body.w - 8.0f, plugins_h);

            auto add_region_bg = [&ui](const char *id, Rect r) {
                Widget &bg = ui.custom(
                    id, r, [](Renderer &renderer, const Rect &region) {
                        renderer.rectf(region, kThemeFxRegion);
                    });
                bg.enabled = false;
            };
            add_region_bg("fx.rack.chain.bg", chain_rect);
            add_region_bg("fx.rack.params.bg", params_rect);
            add_region_bg("fx.rack.plugins.bg", plugins_rect);

            auto add_dim_label = [&ui](const char *id, const char *text,
                                       Rect label_rect,
                                       FontId font = FontId::Medium) {
                ui.button(id, text, label_rect);
                if (Widget *widget = ui.find(id)) {
                    widget->enabled = false;
                    widget->transparent = true;
                    widget->align_left = true;
                    widget->font = font;
                    widget->text_color = kThemeTextDim;
                }
            };
            auto add_wrapped_label = [&add_dim_label](
                const std::string &id, const std::vector<std::string> &lines,
                float x, float y, float w) {
                for (std::size_t line = 0; line < lines.size(); ++line) {
                    add_dim_label(
                        (id + ".line." + std::to_string(line)).c_str(),
                        lines[line].c_str(),
                        rect(x, y + static_cast<float>(line) * kFxLabelLineH,
                             w, kFxLabelLineH),
                        FontId::Small);
                }
            };
            char chain_label[64];
            std::snprintf(chain_label, sizeof(chain_label), "FX CHAIN (%zu/%d)",
                          chain->size(), MAX_TRACK_FX);
            add_dim_label("fx.rack.chain.label", chain_label,
                          rect(chain_rect.x + 2.0f, section_label_y,
                               chain_rect.w - 2.0f, 18.0f));
            add_dim_label("fx.rack.params.label", "PARAMETERS",
                          rect(params_rect.x + 2.0f, section_label_y,
                               params_rect.w - 2.0f, 18.0f));
            add_dim_label("fx.rack.plugins.label",
                          "AVAILABLE PLUGINS - CLICK TO ADD",
                          rect(plugins_rect.x + 2.0f, plugins_rect.y - 19.5f,
                               plugins_rect.w - 2.0f, 18.0f));

            if (chain->empty()) {
                ui.button("fx.rack.chain.empty", "Chain is empty.",
                          rect(chain_rect.x + 8.0f, chain_rect.y + 8.0f,
                               chain_rect.w - 16.0f, 24.0f));
                if (Widget *widget = ui.find("fx.rack.chain.empty")) {
                    widget->enabled = false;
                    widget->font = FontId::Medium;
                    widget->text_color = kThemeTextDim;
                }
            }
            for (std::size_t i = 0; i < chain->size() && i < MAX_TRACK_FX; ++i) {
                const std::string key = std::to_string(app.fx.master ? 0 : app.fx.track) +
                                        "." + std::to_string(i);
                FxEntry &fx = (*chain)[i];
                const float row_y = chain_rect.y + 4.0f + static_cast<float>(i) * 30.0f;
                if (row_y + 26.0f > chain_rect.y + chain_rect.h) break;

                ui.toggle(("fx.enable." + key).c_str(), "ON",
                          rect(chain_rect.x + 4.0f, row_y, 30.0f, 24.0f),
                          fx.enabled, kThemeAccentGreen,
                          [&app, &fx](Widget &widget) {
                              fx.enabled = widget.value_bool;
                              publish_fx_edit(app);
                          });
                const TrackModel *selected_track =
                    app.fx.master ? nullptr : find_track_model(app, app.fx.track);
                const int current_index = app.fx.master
                    ? app.project.master.selected_fx_index
                    : (selected_track ? selected_track->selected_fx_index : -1);
                const bool selected = current_index == static_cast<int>(i);
                /* The ON toggle sits 4px inside the left edge; give the title
                 * and trailing arrows the same inset on the right. */
                const Rect name_area = rect(chain_rect.x + 38.0f, row_y,
                                            chain_rect.w - 104.0f, 24.0f);
                const std::string fx_label = fx_plugin_name(app, fx);
                ui.button(("fx.select." + key).c_str(), fx_label.c_str(),
                          name_area,
                          [&app, i](Widget &) {
                              if (!app.fx.master) {
                                  TrackModel *track = find_track_model(app, app.fx.track);
                                  if (track) track->selected_fx_index = static_cast<int>(i);
                              } else {
                                  app.project.master.selected_fx_index = static_cast<int>(i);
                              }
                          });
                if (Widget *widget = ui.find(("fx.select." + key).c_str())) {
                    widget->align_left = true;
                    widget->text_inset_x = kFxChainNamePad - 6.0f;
                }
                /* Draw the marker after the button so it sits inside the
                 * title's white area, within its 20px left padding. */
                if (selected) {
                    const float marker_x =
                        name_area.x + (kFxChainNamePad - kFxChainMarkerWidth) * 0.5f;
                    ui.custom(("fx.marker." + key).c_str(),
                              rect(marker_x, row_y, kFxChainMarkerWidth, 24.0f),
                              [](Renderer &renderer, const Rect &r) {
                                  draw_fx_chain_marker(renderer, r);
                              });
                }
                ui.icon_button(("fx.up." + key).c_str(), IconId::ArrowUp,
                               rect(chain_rect.x + chain_rect.w - 62.0f, row_y,
                                    26.0f, 24.0f),
                               [&app, i](Widget &) { move_fx_up(app, static_cast<int>(i)); });
                ui.icon_button(("fx.remove." + key).c_str(), IconId::Close,
                               rect(chain_rect.x + chain_rect.w - 30.0f, row_y,
                                    26.0f, 24.0f),
                               [&app, i](Widget &) { remove_fx(app, static_cast<int>(i)); });
            }

            FxEntry *fx = selected_fx(app);
            if (!fx) {
                ui.button("fx.params.empty", "No plugin selected yet.",
                          rect(params_rect.x + 8.0f, params_rect.y + 8.0f,
                               params_rect.w - 16.0f, 24.0f));
                if (Widget *widget = ui.find("fx.params.empty")) {
                    widget->enabled = false;
                    widget->font = FontId::Medium;
                    widget->text_color = kThemeTextDim;
                }
            } else {
                const FxPluginDesc *desc = fx_plugin_for(app, fx->plugin_uri);
                const int selected_index = app.fx.master
                    ? app.project.master.selected_fx_index
                    : (find_track_model(app, app.fx.track)
                           ? find_track_model(app, app.fx.track)->selected_fx_index
                           : -1);
                auto port_value_for = [fx](const FxControlDesc &control,
                                           float fallback) {
                    for (const FxPort &port : fx->ports) {
                        if (port.symbol == control.symbol) {
                            return static_cast<float>(port.value);
                        }
                    }
                    return fallback;
                };
                std::string file_label;
                if (desc && desc->accepts_path) {
                    file_label = fx->atom_path.empty()
                        ? "Select file..."
                        : fs::path(fx->atom_path).filename().string();
                }

                const float avail_w =
                    std::max(80.0f, params_rect.w - 2.0f * kFxCellPadX);
                std::vector<FxUiControl> controls;
                if (desc) {
                    controls = fx_collect_ui_controls(app.renderer, *desc, *fx,
                                                      avail_w, file_label);
                }
                bool grouped = false;
                if (desc) {
                    for (const FxControlDesc &control : desc->controls) {
                        if (!control.hidden &&
                            (!control.group.empty() ||
                             control.widget != FxWidgetKind::Default)) {
                            grouped = true;
                            break;
                        }
                    }
                }
                std::vector<FxUiGroup> groups;
                if (grouped) {
                    groups = fx_layout_grouped_controls(app.renderer, controls,
                                                        avail_w);
                } else {
                    std::stable_partition(
                        controls.begin(), controls.end(),
                        [](const FxUiControl &item) {
                            return item.kind == FxUiControlKind::Fader;
                        });
                    std::size_t fader_end = 0;
                    while (fader_end < controls.size() &&
                           controls[fader_end].kind == FxUiControlKind::Fader) {
                        ++fader_end;
                    }
                    const bool has_discrete = fader_end < controls.size();
                    const float fader_area = fader_end > 0 && has_discrete
                        ? static_cast<float>(static_cast<int>(avail_w) * 70 / 100)
                        : avail_w;
                    fx_layout_fader_cards(controls, 0, fader_end, 0.0f,
                                          fader_area, kFxFaderGap);
                    /* Use the widest fader row, not the last card: faders can
                     * wrap onto several rows, and the final row may be short. */
                    const float fader_group_right =
                        fx_fader_group_right(controls, 0, fader_end);
                    if (has_discrete) {
                        const float discrete_x =
                            fader_group_right + kFxGroupGap;
                        fx_layout_discrete_controls(
                            controls, fader_end, controls.size(), discrete_x,
                            std::max(40.0f, avail_w - discrete_x),
                            kFxControlGap);
                    }
                }

                float param_content_h = 0.0f;
                for (const FxUiControl &item : controls) {
                    param_content_h = std::max(param_content_h,
                                               item.y + item.h);
                }
                /* Microui's content size includes trailing layout spacing and
                 * container padding that the fixed-card layout does not declare.
                 * The offset reproduces the frozen build's scrollbar proportions. */
                const float param_scroll_content_h = param_content_h + 71.0f;
                const float param_scroll_max =
                    std::max(0.0f, param_scroll_content_h - params_rect.h);
                app.fx.param_scroll_max_px = param_scroll_max;
                app.fx.param_scroll_px = std::max(
                    0.0f, std::min(app.fx.param_scroll_px, param_scroll_max));

                /* Keep an 8px gutter between the region fill and its controls;
                 * the scroll offset then shifts them inside the panel. Widgets
                 * keep their full geometry; only painting is clipped, so a
                 * fader's value/label stay attached while scrolling. */
                const float origin_x = params_rect.x + 8.0f;
                const float origin_y = params_rect.y + 8.0f -
                                       app.fx.param_scroll_px;
                ui.set_widget_clip(params_rect);
                const std::string id_prefix =
                    "fx.param." +
                    std::to_string(app.fx.master ? 0 : app.fx.track) + "." +
                    std::to_string(selected_index) + ".";
                const float scale_button_h =
                    app.renderer.text_height(FontId::Small) + 2.0f * kFxButtonPadY;

                /* Every annotated group label is drawn, including groups that
                 * contain only one control. Labels are disabled widgets, so they
                 * never steal clicks or wheel events from the controls. */
                for (std::size_t g = 0; g < groups.size(); ++g) {
                    const FxUiGroup &group = groups[g];
                    if (group.label.empty()) continue;
                    const std::string label_id =
                        id_prefix + "group." + std::to_string(g) + "." +
                        group.label;
                    add_dim_label(
                        label_id.c_str(), group.label.c_str(),
                        rect(origin_x + group.label_x,
                             origin_y + group.label_y,
                             group.label_w, group.label_h),
                        FontId::Medium);
                }

                for (std::size_t i = 0; i < controls.size(); ++i) {
                    const FxUiControl &item = controls[i];
                    const FxControlDesc *control = item.control;
                    const std::string id =
                        id_prefix + std::to_string(i) + "." +
                        (control ? control->symbol : "file");

                    switch (item.kind) {
                    case FxUiControlKind::Fader: {
                        const float current =
                            port_value_for(*control, control->default_value);
                        const float track_x =
                            origin_x + item.x + (item.w - kFxFaderWidth) * 0.5f -
                            10.0f;
                        const float track_y =
                            origin_y + item.y + kFxFaderTopMargin;
                        const float track_h = kFxFaderCardHeight -
                                              kFxFaderTopMargin -
                                              kFxFaderBottomMargin;
                        const Rect track =
                            rect(track_x, track_y, kFxFaderWidth, track_h);
                        const int precision = control->logarithmic ? 0 : -3;
                        ui.vslider(
                            id.c_str(), "",
                            track,
                            control->min_value, control->max_value, current,
                            [&app, fx, control](Widget &widget) {
                                set_fx_port(app, fx, *control, widget.value);
                            },
                            precision, control->logarithmic,
                            control->step_value);
                        add_wrapped_label(
                            id + ".label", item.label_lines,
                            origin_x + item.x,
                            track_y + track_h + kFxLabelGapY, item.w);
                        break;
                    }
                    case FxUiControlKind::Knob: {
                        const float current =
                            port_value_for(*control, control->default_value);
                        const float diameter =
                            std::min(kFxKnobCellW - 8.0f, item.w - 4.0f);
                        const Rect box =
                            rect(origin_x + item.x +
                                     (item.w - diameter) * 0.5f,
                                 origin_y + item.y, diameter, diameter);
                        ui.knob(
                            id.c_str(), "",
                            control->unit.c_str(), box,
                            control->min_value, control->max_value, current,
                            control->default_value,
                            [&app, fx, control](Widget &widget) {
                                set_fx_port(app, fx, *control, widget.value);
                            },
                            -3, control->logarithmic, control->step_value);
                        add_wrapped_label(
                            id + ".label", item.label_lines,
                            origin_x + item.x,
                            origin_y + item.y + diameter + kFxLabelGapY,
                            item.w);
                        break;
                    }
                    case FxUiControlKind::Toggle: {
                        const float current =
                            port_value_for(*control, control->default_value);
                        const Rect box =
                            rect(origin_x + item.x, origin_y + item.y,
                                 item.w, 24.0f);
                        ui.toggle(
                            id.c_str(), item.label.c_str(),
                            box,
                            current > 0.5f, kThemeAccent,
                            [&app, fx, control](Widget &widget) {
                                set_fx_port(app, fx, *control,
                                            widget.value_bool ? 1.0f : 0.0f);
                            });
                        break;
                    }
                    case FxUiControlKind::Scale: {
                        const float current =
                            port_value_for(*control, control->default_value);
                        const float label_h = static_cast<float>(
                            item.label_lines.size()) * kFxLabelLineH;
                        add_wrapped_label(
                            id + ".label", item.label_lines,
                            origin_x + item.x, origin_y + item.y, item.w);
                        float width = 0.0f;
                        for (const FxScalePointDesc &point : control->scale_points) {
                            width = std::max(width,
                                             fx_scale_button_width(app.renderer, point));
                        }
                        width = std::max(kFxFaderWidth,
                                         std::min(width, item.w - 4.0f));
                        float y = origin_y + item.y + label_h + kFxLabelGapY;
                        for (const FxScalePointDesc &point : control->scale_points) {
                            const Rect box =
                                rect(origin_x + item.x, y, width,
                                     scale_button_h);
                            const float value = point.value;
                            const bool active =
                                std::fabs(current - value) < 1e-4f;
                            ui.toggle(
                                (id + "." + fx_format_g(value)).c_str(),
                                point.label.c_str(),
                                box,
                                active, kThemeAccent,
                                [&app, fx, control, value](Widget &) {
                                    set_fx_port(app, fx, *control, value);
                                });
                            y += scale_button_h + kFxButtonGap;
                        }
                        break;
                    }
                    case FxUiControlKind::Label: {
                        add_wrapped_label(
                            id, item.label_lines,
                            origin_x + item.x, origin_y + item.y, item.w);
                        break;
                    }
                    case FxUiControlKind::File: {
                        /* Line up with the value labels painted just above the
                         * faders (track top minus the 17px readout offset). */
                        const float file_y = origin_y + item.y +
                                             kFxFaderTopMargin - 17.0f;
                        const Rect box =
                            rect(origin_x + item.x, file_y, item.w, 28.0f);
                        /* Truncate the IR file name with 8px side padding so
                         * long paths fit inside the button. */
                        const float text_pad = 16.0f; /* 8px on each side */
                        const float prefix_w =
                            app.renderer.text_width("FILE: ", FontId::Small);
                        const float max_file_w =
                            std::max(0.0f, box.w - text_pad - prefix_w);
                        const std::string truncated =
                            fx_ellipsize(app.renderer, file_label, max_file_w);
                        ui.button(
                            id.c_str(), ("FILE: " + truncated).c_str(),
                            box,
                            [&app, selected_index](Widget &) {
                                open_file_browser_chooser(
                                    app, app.fx.master, app.fx.track,
                                    selected_index);
                            });
                        break;
                    }
                    }
                }
                ui.set_widget_clip(Rect{});

                if (param_scroll_max > 0.0f) {
                    ui.scrollbar(
                        "fx.params.scroll",
                        rect(params_rect.x + params_rect.w - 12.0f,
                             params_rect.y, 12.0f, params_rect.h),
                        app.fx.param_scroll_px, 0.0f, param_scroll_max, true,
                        [&app](Widget &widget) {
                            app.fx.param_scroll_px = widget.value;
                        },
                        param_scroll_content_h > 0.0f
                            ? params_rect.h / param_scroll_content_h : 1.0f);
                }
            }

            /* The plugin browser uses a smaller inset than the other FX
             * panels so six 26px rows fit without a scrollbar. */
            const Rect plugins_inner = rect(
                plugins_rect.x + static_cast<float>(kFxPluginPanelPadding),
                plugins_rect.y + static_cast<float>(kFxPluginPanelPadding),
                plugins_rect.w - 2.0f * static_cast<float>(kFxPluginPanelPadding),
                plugins_rect.h - 2.0f * static_cast<float>(kFxPluginPanelPadding));
            const FxPluginGrid plugin_grid = fx_plugin_grid(app);
            app.fx.plugin_scroll_px = std::max(
                0.0f, std::min(app.fx.plugin_scroll_px,
                               static_cast<float>(plugin_grid.scroll_max_px)));

            if (app.plugins.empty()) {
                ui.button("fx.plugins.empty", "No LV2 plugins found.",
                          rect(plugins_inner.x + 4.0f, plugins_inner.y + 4.0f,
                               plugins_inner.w - 8.0f, 24.0f));
                if (Widget *widget = ui.find("fx.plugins.empty")) {
                    widget->enabled = false;
                    widget->font = FontId::Medium;
                    widget->text_color = kThemeTextDim;
                }
            } else {
                ui.set_widget_clip(plugins_rect);
                for (int row = 0; row < plugin_grid.rows; ++row) {
                    for (int col = 0; col < plugin_grid.cols; ++col) {
                        const int index = col * plugin_grid.rows + row;
                        if (index < 0 ||
                            static_cast<std::size_t>(index) >= app.plugins.size()) {
                            continue;
                        }
                        const FxPluginDesc &plugin =
                            app.plugins[static_cast<std::size_t>(index)];
                        const std::string &label = plugin.name;
                        const std::string id = "fx.plugin." +
                                               std::to_string(index);
                        const Rect box =
                            rect(plugins_inner.x +
                                     static_cast<float>(col) * static_cast<float>(kFxPluginItemWidth + kFxPluginItemGap),
                                 plugins_inner.y -
                                     app.fx.plugin_scroll_px +
                                     static_cast<float>(row) *
                                          static_cast<float>(kFxPluginItemPitch),
                                 static_cast<float>(kFxPluginItemWidth),
                                  static_cast<float>(kFxPluginItemHeight));
                        ui.button(
                            id.c_str(), label.c_str(), box,
                            [&app, index](Widget &) {
                                add_fx(app,
                                       app.plugins[
                                           static_cast<std::size_t>(index)].uri);
                            });
                        if (Widget *widget = ui.find(id.c_str())) {
                            widget->align_left = true;
                        }
                    }
                }
                ui.set_widget_clip(Rect{});

                if (plugin_grid.scroll_max_px > 0) {
                    ui.scrollbar(
                        "fx.plugins.scroll",
                        rect(plugins_rect.x + plugins_rect.w - 12.0f,
                             plugins_rect.y, 12.0f, plugins_rect.h),
                        app.fx.plugin_scroll_px, 0.0f,
                        static_cast<float>(plugin_grid.scroll_max_px), true,
                        [&app](Widget &widget) {
                            app.fx.plugin_scroll_px = widget.value;
                        },
                        plugin_grid.visible_ratio);
                }
            }
        }
        ui.end_popup();
    }

    if (!app.status.empty() && glfwGetTime() < app.status_until) {
        const float max_width = toolbar.w - 40.0f;
        ui.custom("status.toast",
                  rect(toolbar.w * 0.5f - max_width * 0.5f,
                       toolbar.h + 8.0f, max_width, 26.0f),
                  [&app, max_width](Renderer &renderer, const Rect &area) {
                      const FontId font = FontId::Small;
                      const float text_w =
                          renderer.text_width(app.status.c_str(), font);
                      const float box_w = std::min(max_width, text_w + 20.0f);
                      const float box_h = renderer.text_height(font) + 12.0f;
                      const Rect box = rect(
                          area.x + (area.w - box_w) * 0.5f, area.y,
                          box_w, box_h);
                      renderer.rectf_rounded(box, kThemeToastBg,
                                             kUiCornerRadius);
                      renderer.text(box.x + 10.0f, box.y + 6.0f,
                                    app.status.c_str(), kThemeTextLight, font);
                  });
        if (Widget *widget = ui.find("status.toast")) widget->enabled = false;
    }

    if (ui.popup_open("midi.context") &&
        (!app.midi || !app.midi->is_open())) {
        const float popup_w = 190.0f;
        const float popup_h = 84.0f;
        const Rect popup = rect(
            clampf(app.midi_ui.context_x, 0.0f,
                   static_cast<float>(app.fb_width) - popup_w),
            clampf(app.midi_ui.context_y, 0.0f,
                   static_cast<float>(app.fb_height) - popup_h),
            popup_w, popup_h);
        ui.begin_popup("midi.context", popup);
        ui.button("midi.context.add", "Add MIDI Clip",
                  rect(popup.x + 4.0f, popup.y + 4.0f,
                       popup.w - 8.0f, 32.0f),
                  [&app](Widget &) { add_midi_clip_at_context(app); });
        ui.button("midi.context.bounce", "Bounce Clip",
                  rect(popup.x + 4.0f, popup.y + 42.0f,
                       popup.w - 8.0f, 32.0f),
                  [&app](Widget &) { bounce_midi_context_clip(app); });
        const ClipModel *context_clip =
            find_clip_model(app, app.midi_ui.context_track_id,
                            app.midi_ui.context_clip_id);
        if (Widget *widget = ui.find("midi.context.bounce")) {
            widget->enabled = context_clip &&
                              context_clip->kind == ClipKind::Midi;
        }
        ui.end_popup();
    }

    if (app.midi && app.midi->is_open() &&
        ui.popup_open("midi.editor")) {
        MidiEditor &midi_editor = *app.midi;
        const Rect screen = rect(0.0f, 0.0f,
                                 static_cast<float>(app.fb_width),
                                 static_cast<float>(app.fb_height));
        ui.begin_popup("midi.editor", screen, true);
        ui.custom("midi.canvas", screen, [&app](Renderer &renderer,
                                               const Rect &bounds) {
            if (app.midi) draw_midi_editor(renderer, *app.midi, bounds);
        });

        const MidiToolbarRects toolbar =
            midi_toolbar_layout(midi_editor.window_rect());
        ui.icon_button("midi.select", IconId::Select, toolbar.select,
                       [&app](Widget &) {
                           if (app.midi) app.midi->set_tool(MidiTool::Select);
                       });
        ui.icon_button("midi.pencil", IconId::Pencil, toolbar.pencil,
                       [&app](Widget &) {
                           if (app.midi) app.midi->set_tool(MidiTool::Pencil);
                       });
        ui.icon_button("midi.snap", IconId::Snap, toolbar.snap,
                       [&app](Widget &) {
                           if (app.midi) app.midi->toggle_snap();
                       });
        ui.icon_button("midi.play", IconId::Play, toolbar.play,
                       [&app](Widget &) {
                           if (app.midi && !app.midi->preview_on()) {
                               start_midi_preview(app);
                           }
                       });
        ui.icon_button("midi.stop", IconId::Stop, toolbar.stop,
                       [&app](Widget &) { stop_midi_preview(app); });
        ui.text_field("midi.velocity", app.midi_ui.velocity_buffer.c_str(),
                      toolbar.velocity, [&app](Widget &widget) {
                          app.midi_ui.velocity_buffer = widget.text;
                          if (widget.activation == 1) {
                              commit_midi_velocity(app);
                          }
                      });
        const bool grid_16 = midi_editor.grid_div() == 4;
        ui.button("midi.grid", grid_16 ? "Grid 1/16" : "Grid 1/8",
                  toolbar.grid, [&app](Widget &) {
                      if (app.midi) app.midi->toggle_grid();
                  });
        ui.button("midi.close", "CLOSE", toolbar.close,
                  [&app](Widget &) { close_midi_editor(app); });

        if (Widget *widget = ui.find("midi.select")) {
            widget->value_bool = midi_editor.tool() == MidiTool::Select;
            widget->active_color = kThemeAccentBlue;
            widget->icon_size = 14;
        }
        if (Widget *widget = ui.find("midi.pencil")) {
            widget->value_bool = midi_editor.tool() == MidiTool::Pencil;
            widget->active_color = kThemeAccentBlue;
            widget->icon_size = 14;
        }
        if (Widget *widget = ui.find("midi.snap")) {
            widget->value_bool = midi_editor.snap();
            widget->active_color = kThemeAccentBlue;
            widget->icon_size = 14;
        }
        if (Widget *widget = ui.find("midi.play")) {
            widget->enabled = !midi_editor.preview_on();
            widget->icon_size = 14;
        }
        if (Widget *widget = ui.find("midi.stop")) {
            widget->enabled = midi_editor.preview_on();
            widget->icon_size = 14;
        }
        ui.end_popup();
    }
}

} // namespace app
} // namespace nw
