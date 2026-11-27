#include "app_internal.h"

namespace nw {
namespace app {

namespace {

FxWidgetKind fx_widget_kind(const char *name) {
    if (!name || !*name) return FxWidgetKind::Default;
    if (std::strcmp(name, "knob") == 0) return FxWidgetKind::Knob;
    if (std::strcmp(name, "fader") == 0) return FxWidgetKind::Fader;
    if (std::strcmp(name, "hslider") == 0) return FxWidgetKind::HSlider;
    if (std::strcmp(name, "radio") == 0) return FxWidgetKind::Radio;
    if (std::strcmp(name, "select") == 0) return FxWidgetKind::Select;
    if (std::strcmp(name, "toggle") == 0) return FxWidgetKind::Toggle;
    if (std::strcmp(name, "button") == 0) return FxWidgetKind::Button;
    return FxWidgetKind::Default;
}

} // namespace

void set_fx_path_value(App &app, StableId track_id, bool master, int index,
                       const std::string &path) {
    std::vector<FxEntry> *chain =
        master ? &app.project.master.fx_chain : nullptr;
    if (!master) {
        TrackModel *track = find_track_model(app, track_id);
        if (track) chain = &track->fx_chain;
    }
    if (!chain || index < 0 || index >= static_cast<int>(chain->size())) return;
    (*chain)[static_cast<std::size_t>(index)].atom_path = path;
    publish_fx_edit(app);
}

void load_fx_plugins(App &app) {
    NwFxPluginInfo *infos = nullptr;
    char error[256] = {};
    const uint32_t count = nw_fx_enumerate_plugins(&infos, error, sizeof(error));
    app.plugins.clear();
    app.plugins.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        FxPluginDesc desc;
        desc.uri = infos[i].uri;
        desc.name = infos[i].name[0] ? infos[i].name : desc.uri;
        desc.author = infos[i].author;
        desc.has_audio_output = infos[i].has_audio_output;
        desc.handles_midi = infos[i].handles_midi;
        desc.accepts_path = infos[i].accepts_path;
        desc.controls.reserve(infos[i].control_count);
        for (uint32_t c = 0; c < infos[i].control_count; ++c) {
            const NwFxControlInfo &info = infos[i].controls[c];
            FxControlDesc control;
            control.symbol = info.symbol;
            control.name = info.name[0] ? info.name : info.symbol;
            control.widget = fx_widget_kind(info.widget);
            control.page = info.page[0] ? info.page : "Main";
            control.group = info.group;
            control.unit = info.unit;
            control.order = info.order;
            control.column = info.column;
            control.row = info.row;
            control.hidden = info.hidden;
            control.min_value = info.min_value;
            control.max_value = info.max_value;
            control.default_value = info.default_value;
            control.trigger = info.is_trigger;
            control.toggled = info.is_toggled;
            control.logarithmic = info.is_logarithmic;
            control.step_value = info.step_value;
            control.scale_points.reserve(info.scale_point_count);
            for (uint32_t p = 0; p < info.scale_point_count; ++p) {
                control.scale_points.push_back(
                    {info.scale_points[p].value, info.scale_points[p].label});
            }
            desc.controls.push_back(std::move(control));
        }
        app.plugins.push_back(std::move(desc));
    }
    nw_fx_plugin_info_clear(infos, count);
}

const FxPluginDesc *fx_plugin_for(const App &app, const std::string &uri) {
    for (const FxPluginDesc &plugin : app.plugins) {
        if (plugin.uri == uri) return &plugin;
    }
    return nullptr;
}

std::string fx_plugin_name(const App &app, const FxEntry &fx) {
    const FxPluginDesc *plugin = fx_plugin_for(app, fx.plugin_uri);
    if (plugin && !plugin->name.empty()) return plugin->name;
    return fx.plugin_uri.empty() ? "<Unnamed plugin>" : fx.plugin_uri;
}

std::vector<FxEntry> *fx_chain_for(App &app, bool master, StableId track_id) {
    if (master) return &app.project.master.fx_chain;
    TrackModel *track = find_track_model(app, track_id);
    return track ? &track->fx_chain : nullptr;
}

std::vector<FxEntry> *fx_chain_for(App &app) {
    return fx_chain_for(app, app.fx.master, app.fx.track);
}

void add_fx(App &app, const std::string &uri) {
    std::vector<FxEntry> *chain = fx_chain_for(app);
    if (!chain || uri.empty()) return;
    if (chain->size() >= static_cast<std::size_t>(MAX_TRACK_FX)) {
        set_status(app, "FX chain is full");
        return;
    }
    FxEntry fx;
    fx.id = app.project.allocate_id();
    fx.plugin_uri = uri;
    fx.enabled = false;
    const FxPluginDesc *desc = fx_plugin_for(app, uri);
    if (desc) {
        for (const FxControlDesc &control : desc->controls) {
            fx.ports.push_back({control.symbol, control.default_value});
        }
    }
    chain->push_back(std::move(fx));
    if (app.fx.master) {
        app.project.master.selected_fx_index = static_cast<int>(chain->size()) - 1;
    } else {
        TrackModel *track = find_track_model(app, app.fx.track);
        if (track) track->selected_fx_index = static_cast<int>(chain->size()) - 1;
    }
    publish_fx_edit(app);
    set_status(app, "Added " + fx_plugin_name(app, chain->back()));
}

void remove_fx(App &app, int index) {
    std::vector<FxEntry> *chain = fx_chain_for(app);
    if (!chain || index < 0 || index >= static_cast<int>(chain->size())) return;
    chain->erase(chain->begin() + index);
    if (app.fx.master) {
        app.project.master.selected_fx_index =
            std::min(app.project.master.selected_fx_index,
                     static_cast<int>(chain->size()) - 1);
    } else {
        TrackModel *track = find_track_model(app, app.fx.track);
        if (track) {
            track->selected_fx_index =
                std::min(track->selected_fx_index,
                         static_cast<int>(chain->size()) - 1);
        }
    }
    publish_fx_edit(app);
}

void move_fx_up(App &app, int index) {
    std::vector<FxEntry> *chain = fx_chain_for(app);
    if (!chain || index <= 0 || index >= static_cast<int>(chain->size())) return;
    std::swap((*chain)[static_cast<std::size_t>(index) - 1],
              (*chain)[static_cast<std::size_t>(index)]);
    if (app.fx.master) {
        int &selected = app.project.master.selected_fx_index;
        if (selected == index) selected = index - 1;
        else if (selected == index - 1) selected = index;
    } else {
        TrackModel *track = find_track_model(app, app.fx.track);
        if (track && track->selected_fx_index == index) {
            track->selected_fx_index = index - 1;
        } else if (track && track->selected_fx_index == index - 1) {
            track->selected_fx_index = index;
        }
    }
    publish_fx_edit(app);
}

FxEntry *selected_fx(App &app) {
    std::vector<FxEntry> *chain = fx_chain_for(app);
    if (!chain || chain->empty()) return nullptr;
    int index = app.fx.master ? app.project.master.selected_fx_index
                              : -1;
    if (!app.fx.master) {
        TrackModel *track = find_track_model(app, app.fx.track);
        if (track) index = track->selected_fx_index;
    }
    if (index < 0 || index >= static_cast<int>(chain->size())) return nullptr;
    return &(*chain)[static_cast<std::size_t>(index)];
}

void set_fx_port(App &app, FxEntry *fx, const FxControlDesc &control,
                 float value) {
    if (!fx || !app.audio) return;
    bool found = false;
    for (FxPort &port : fx->ports) {
        if (port.symbol == control.symbol) {
            port.value = value;
            found = true;
            break;
        }
    }
    if (!found) fx->ports.push_back({control.symbol, value});

    app.project.has_unsaved_changes = true;

    /* Locate the control port index. The enumeration order of input control
     * ports matches the order the runtime bound them to control_values, so
     * this index addresses the right LV2 port on the audio thread. */
    uint32_t port_index = static_cast<uint32_t>(-1);
    if (const FxPluginDesc *desc = fx_plugin_for(app, fx->plugin_uri)) {
        for (uint32_t i = 0; i < static_cast<uint32_t>(desc->controls.size());
             ++i) {
            if (desc->controls[i].symbol == control.symbol) {
                port_index = i;
                break;
            }
        }
    }
    if (port_index == static_cast<uint32_t>(-1)) return;

    /* Push the port change to the audio thread via a lock-free command instead
     * of republishing the whole project snapshot. Republishing would destroy
     * and recreate the LV2 instance (forcing a convolver IR reload and gapping
     * the audio on every slider move). The live instance is preserved. */
    NwAudioCommand command = {};
    command.kind = NW_AUDIO_CMD_SET_FX_PORT;
    /* target_id == 0 (kInvalidStableId) names the master FX chain. */
    command.target_id = app.fx.master ? 0 : app.fx.track;
    command.payload.fx_port.fx_id = fx->id;
    command.payload.fx_port.port_index = port_index;
    command.payload.fx_port.value = value;
    nw_audio_enqueue_command(app.audio, &command);
}

void set_track_mix(App &app, StableId track_id, const TrackMix &mix) {
    apply_edit_flags(app, app.editor->set_track_mix(track_id, mix));
}

void set_master_volume(App &app, float db) {
    MasterMix mix = master_mix_of(app.project.master);
    mix.volume = db_to_gain(db);
    apply_edit_flags(app, app.editor->set_master_mix(mix));
}

} // namespace app
} // namespace nw
