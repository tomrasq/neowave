#include "audio/fx_runtime.h"

#include <lilv/lilv.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/forge.h>
#include <lv2/atom/util.h>
#include <lv2/core/lv2.h>
#include <lv2/midi/midi.h>
#include <lv2/patch/patch.h>
#include <lv2/port-props/port-props.h>
#include <lv2/state/state.h>
#include <lv2/urid/urid.h>
#include <lv2/worker/worker.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>

namespace {

constexpr std::size_t kMaxFrames = 8192;
constexpr std::size_t kAtomInCapacity = 4096;
constexpr std::size_t kAtomOutCapacity = 1024;
constexpr uint32_t kNoPort = std::numeric_limits<uint32_t>::max();

/* One process-wide URID table. Every URI used by the RT path is mapped during
 * host init, so map() below is a lock-free read-only lookup in the callback. */
constexpr std::size_t kMaxUrids = 1024;
char *urid_table[kMaxUrids] = {};
std::size_t urid_count = 0;

uint32_t map_uri(const char *uri) {
    if (!uri) return 0;
    for (std::size_t i = 0; i < urid_count; ++i) {
        if (std::strcmp(urid_table[i], uri) == 0) {
            return static_cast<uint32_t>(i + 1);
        }
    }
    if (urid_count >= kMaxUrids) return 0;
    urid_table[urid_count] = ::strdup(uri);
    return static_cast<uint32_t>(++urid_count);
}

LV2_URID_Map urid_map = {nullptr, [](LV2_URID_Map_Handle, const char *uri) {
                             return map_uri(uri);
                         }};

LV2_Worker_Status schedule_work(LV2_Worker_Schedule_Handle, uint32_t,
                                const void *);
LV2_Worker_Status host_worker_respond(LV2_Worker_Respond_Handle, uint32_t,
                                      const void *);

LV2_Feature urid_feature = {LV2_URID__map, &urid_map};
LV2_Feature state_feature = {LV2_STATE__loadDefaultState, nullptr};

LilvWorld *world = nullptr;
const LilvPlugins *plugins = nullptr;

struct Urids {
    uint32_t atom_sequence = 0;
    uint32_t atom_chunk = 0;
    uint32_t midi_event = 0;
    uint32_t patch_set = 0;
    uint32_t patch_property = 0;
    uint32_t patch_value = 0;
} urids;

bool ensure_host() {
    if (world) return true;
    world = lilv_world_new();
    if (!world) return false;
    lilv_world_load_all(world);
    plugins = lilv_world_get_all_plugins(world);

    urids.atom_sequence =
        map_uri("http://lv2plug.in/ns/ext/atom#Sequence");
    urids.atom_chunk = map_uri("http://lv2plug.in/ns/ext/atom#Chunk");
    urids.midi_event = map_uri("http://lv2plug.in/ns/ext/midi#MidiEvent");
    urids.patch_set = map_uri(LV2_PATCH__Set);
    urids.patch_property = map_uri(LV2_PATCH__property);
    urids.patch_value = map_uri(LV2_PATCH__value);
    return true;
}

std::string writable_property_uri(const LilvPlugin *plugin) {
    if (!plugin || !world) return {};
    LilvNode *patch_writable = lilv_new_uri(world, LV2_PATCH__writable);
    if (!patch_writable) return {};

    std::string result;
    LilvNodes *properties = lilv_plugin_get_value(plugin, patch_writable);
    if (properties) {
        LILV_FOREACH(nodes, i, properties) {
            const LilvNode *property = lilv_nodes_get(properties, i);
            if (!property || !lilv_node_is_uri(property)) continue;
            const char *uri = lilv_node_as_uri(property);
            if (uri) {
                result = uri;
                break;
            }
        }
        lilv_nodes_free(properties);
    }
    lilv_node_free(patch_writable);
    return result;
}

void copy_local_path(const LilvPlugin *plugin, char *out, std::size_t size) {
    out[0] = '\0';
    if (!plugin) return;
    const LilvNode *bundle = lilv_plugin_get_bundle_uri(plugin);
    const char *uri = bundle ? lilv_node_as_uri(bundle) : nullptr;
    if (!uri) return;
    char *path = lilv_file_uri_parse(uri, nullptr);
    if (!path) return;
    std::snprintf(out, size, "%s", path);
    lilv_free(path);
}

float control_default(const LilvPlugin *plugin, const LilvPort *port) {
    LilvNode *def = nullptr;
    LilvNode *min = nullptr;
    LilvNode *max = nullptr;
    lilv_port_get_range(plugin, port, &def, &min, &max);
    float value = 0.0f;
    if (def && lilv_node_is_float(def)) value = lilv_node_as_float(def);
    if (def) lilv_node_free(def);
    if (min) lilv_node_free(min);
    if (max) lilv_node_free(max);
    return value;
}

/* For nodes owned by a plugin/port (URI, port symbol): borrowed, do not free. */
void copy_node_text(const LilvNode *node, char *out, std::size_t size) {
    out[0] = '\0';
    if (!node || size == 0) return;
    const char *text = lilv_node_as_string(node);
    if (text) std::snprintf(out, size, "%s", text);
}

/* For lilv_plugin_get_name()/author_name() and lilv_port_get_name(), whose
 * returned nodes must be freed by the caller. */
void copy_owned_node_text(LilvNode *node, char *out, std::size_t size) {
    copy_node_text(node, out, size);
    if (node) lilv_node_free(node);
}

float port_number(const LilvNode *node, float fallback) {
    if (!node) return fallback;
    if (lilv_node_is_float(node)) return lilv_node_as_float(node);
    if (lilv_node_is_int(node)) return static_cast<float>(lilv_node_as_int(node));
    return fallback;
}

float control_start_value(const LilvNode *def, const LilvNode *min) {
    if (def) return port_number(def, 0.0f);
    return port_number(min, 0.0f);
}

constexpr char kNwUiPrefix[] = "urn:neowave:ui:";

/* Presentation properties are optional and live outside the LV2 ABI. lilv_port_get()
 * returns an owned node, so callers must free it after reading. */
LilvNode *nw_annotation(const LilvPlugin *plugin, const LilvPort *port,
                        const char *property) {
    if (!world || !plugin || !port || !property) return nullptr;
    const std::string uri = std::string(kNwUiPrefix) + property;
    LilvNode *predicate = lilv_new_uri(world, uri.c_str());
    if (!predicate) return nullptr;
    LilvNode *value = lilv_port_get(plugin, port, predicate);
    lilv_node_free(predicate);
    return value;
}

void copy_annotation_text(const LilvNode *node, char *out, std::size_t size) {
    out[0] = '\0';
    if (!node || size == 0) return;
    if (!lilv_node_is_string(node) && !lilv_node_is_uri(node)) return;
    copy_node_text(node, out, size);
}

/* Only the documented widget names are accepted; unknown values are ignored so
 * a bundle from a newer host cannot force this one into an unknown widget. */
bool annotation_widget(const LilvNode *node, char *out, std::size_t size) {
    out[0] = '\0';
    if (!node || !lilv_node_is_uri(node) || size == 0) return false;
    const char *uri = lilv_node_as_uri(node);
    const std::size_t prefix_len = sizeof(kNwUiPrefix) - 1;
    if (!uri || std::strncmp(uri, kNwUiPrefix, prefix_len) != 0) return false;
    const char *kind = uri + prefix_len;
    static const char *const known[] = {"knob", "fader", "hslider", "radio",
                                        "select", "toggle", "button"};
    bool found = false;
    for (const char *name : known) {
        if (std::strcmp(kind, name) == 0) {
            found = true;
            break;
        }
    }
    if (!found) return false;
    std::snprintf(out, size, "%s", kind);
    return true;
}

int annotation_int(const LilvNode *node, int fallback, int min_value,
                   int max_value) {
    if (!node) return fallback;
    int value = fallback;
    if (lilv_node_is_int(node)) {
        value = lilv_node_as_int(node);
    } else if (lilv_node_is_float(node)) {
        value = static_cast<int>(std::lround(lilv_node_as_float(node)));
    } else {
        return fallback;
    }
    return std::max(min_value, std::min(max_value, value));
}

bool annotation_bool(const LilvNode *node, bool fallback) {
    if (!node || !lilv_node_is_bool(node)) return fallback;
    return lilv_node_as_bool(node);
}

void set_error(char *error, uint32_t size, const char *message) {
    if (error && size > 0) std::snprintf(error, size, "%s", message);
}

} // namespace

extern "C" uint32_t nw_fx_enumerate_plugins(NwFxPluginInfo **out,
                                            char *error,
                                            uint32_t error_size) {
    if (out) *out = nullptr;
    if (!ensure_host() || !plugins) {
        set_error(error, error_size, "LV2 host unavailable");
        return 0;
    }
    const uint32_t count = static_cast<uint32_t>(lilv_plugins_size(plugins));
    if (count == 0 || !out) return 0;

    NwFxPluginInfo *info = new NwFxPluginInfo[count]();
    *out = info;
    LilvNode *input_port = lilv_new_uri(world, LV2_CORE__InputPort);
    LilvNode *output_port = lilv_new_uri(world, LV2_CORE__OutputPort);
    LilvNode *audio_port = lilv_new_uri(world, LV2_CORE__AudioPort);
    LilvNode *control_port = lilv_new_uri(world, LV2_CORE__ControlPort);
    LilvNode *atom_port = lilv_new_uri(world, LV2_ATOM__AtomPort);
    LilvNode *midi_event = lilv_new_uri(world, LV2_MIDI__MidiEvent);
    LilvNode *trigger_prop = lilv_new_uri(world, "http://lv2plug.in/ns/lv2core#trigger");
    LilvNode *toggled_class = lilv_new_uri(world, LV2_CORE__toggled);
    LilvNode *integer_class = lilv_new_uri(world, LV2_CORE__integer);
    LilvNode *log_prop = lilv_new_uri(world, LV2_PORT_PROPS__logarithmic);

    uint32_t written = 0;
    for (LilvIter *it = lilv_plugins_begin(plugins);
         !lilv_plugins_is_end(plugins, it); it = lilv_plugins_next(plugins, it)) {
        const LilvPlugin *plugin = lilv_plugins_get(plugins, it);
        if (!plugin) continue;
        NwFxPluginInfo &item = info[written];
        copy_node_text(lilv_plugin_get_uri(plugin), item.uri, sizeof(item.uri));
        copy_owned_node_text(lilv_plugin_get_name(plugin), item.name,
                             sizeof(item.name));
        copy_owned_node_text(lilv_plugin_get_author_name(plugin), item.author,
                             sizeof(item.author));
        copy_local_path(plugin, item.path, sizeof(item.path));
        item.accepts_path = !writable_property_uri(plugin).empty();
        if (item.uri[0] == '\0') continue;

        uint32_t control_count = 0;
        for (uint32_t p = 0; p < lilv_plugin_get_num_ports(plugin); ++p) {
            const LilvPort *port = lilv_plugin_get_port_by_index(plugin, p);
            if (!port) continue;
            if (audio_port && output_port &&
                lilv_port_is_a(plugin, port, audio_port) &&
                lilv_port_is_a(plugin, port, output_port)) {
                item.has_audio_output = true;
            }
            if (atom_port && input_port &&
                lilv_port_is_a(plugin, port, atom_port) &&
                lilv_port_is_a(plugin, port, input_port) && midi_event &&
                lilv_port_supports_event(plugin, port, midi_event)) {
                item.handles_midi = true;
            }
            if (control_port && input_port &&
                lilv_port_is_a(plugin, port, control_port) &&
                lilv_port_is_a(plugin, port, input_port)) {
                ++control_count;
            }
        }
        if (control_count > 0) {
            item.controls = new NwFxControlInfo[control_count]();
        }
        item.control_count = control_count;

        uint32_t control_index = 0;
        for (uint32_t p = 0; p < lilv_plugin_get_num_ports(plugin) &&
                              control_index < control_count; ++p) {
            const LilvPort *port = lilv_plugin_get_port_by_index(plugin, p);
            if (!port || !control_port || !input_port ||
                !lilv_port_is_a(plugin, port, control_port) ||
                !lilv_port_is_a(plugin, port, input_port)) {
                continue;
            }
            NwFxControlInfo &control = item.controls[control_index++];
            copy_node_text(lilv_port_get_symbol(plugin, port), control.symbol,
                           sizeof(control.symbol));
            copy_owned_node_text(lilv_port_get_name(plugin, port), control.name,
                                 sizeof(control.name));

            using OwnedNode = std::unique_ptr<LilvNode, void (*)(LilvNode *)>;
            OwnedNode widget(nw_annotation(plugin, port, "widget"),
                             lilv_node_free);
            OwnedNode page(nw_annotation(plugin, port, "page"), lilv_node_free);
            OwnedNode group(nw_annotation(plugin, port, "group"), lilv_node_free);
            OwnedNode unit(nw_annotation(plugin, port, "unit"), lilv_node_free);
            OwnedNode order(nw_annotation(plugin, port, "order"), lilv_node_free);
            OwnedNode column(nw_annotation(plugin, port, "column"),
                             lilv_node_free);
            OwnedNode row(nw_annotation(plugin, port, "row"), lilv_node_free);
            OwnedNode hidden(nw_annotation(plugin, port, "hidden"),
                             lilv_node_free);
            annotation_widget(widget.get(), control.widget,
                              sizeof(control.widget));
            copy_annotation_text(page.get(), control.page, sizeof(control.page));
            copy_annotation_text(group.get(), control.group, sizeof(control.group));
            copy_annotation_text(unit.get(), control.unit, sizeof(control.unit));
            control.order = annotation_int(order.get(), 0, -1000000, 1000000);
            control.column = annotation_int(column.get(), -1, -1, 1000000);
            control.row = annotation_int(row.get(), -1, -1, 1000000);
            control.hidden = annotation_bool(hidden.get(), false);

            LilvNode *def = nullptr;
            LilvNode *min = nullptr;
            LilvNode *max = nullptr;
            lilv_port_get_range(plugin, port, &def, &min, &max);
            control.default_value = control_start_value(def, min);
            control.min_value = port_number(min, 0.0f);
            control.max_value = port_number(max, control.min_value + 1.0f);
            if (control.max_value <= control.min_value) {
                control.max_value = control.min_value + 1.0f;
            }
            control.is_trigger =
                trigger_prop && lilv_port_has_property(plugin, port, trigger_prop);
            control.is_toggled =
                toggled_class && lilv_port_is_a(plugin, port, toggled_class);
            control.is_logarithmic =
                log_prop && lilv_port_has_property(plugin, port, log_prop);
            control.step_value = integer_class &&
                                         lilv_port_is_a(plugin, port, integer_class)
                                     ? 1.0f
                                     : 0.0f;

            LilvScalePoints *scale_points = lilv_port_get_scale_points(plugin, port);
            if (scale_points) {
                for (LilvIter *sp_it = lilv_scale_points_begin(scale_points);
                     !lilv_scale_points_is_end(scale_points, sp_it) &&
                     control.scale_point_count < NW_FX_MAX_SCALE_POINTS;
                     sp_it = lilv_scale_points_next(scale_points, sp_it)) {
                    const LilvScalePoint *point =
                        lilv_scale_points_get(scale_points, sp_it);
                    const LilvNode *value = lilv_scale_point_get_value(point);
                    const LilvNode *label = lilv_scale_point_get_label(point);
                    NwFxScalePoint &dst =
                        control.scale_points[control.scale_point_count++];
                    dst.value = value ? lilv_node_as_float(value) : 0.0f;
                    if (label && lilv_node_as_string(label)) {
                        std::snprintf(dst.label, sizeof(dst.label), "%s",
                                      lilv_node_as_string(label));
                    } else if (value) {
                        std::snprintf(dst.label, sizeof(dst.label), "%g",
                                      static_cast<double>(lilv_node_as_float(value)));
                    } else {
                        dst.label[0] = '\0';
                    }
                }
                lilv_scale_points_free(scale_points);
            }

            if (def) lilv_node_free(def);
            if (min) lilv_node_free(min);
            if (max) lilv_node_free(max);
        }
        ++written;
    }

    lilv_node_free(input_port);
    lilv_node_free(output_port);
    lilv_node_free(audio_port);
    lilv_node_free(control_port);
    lilv_node_free(atom_port);
    lilv_node_free(midi_event);
    lilv_node_free(trigger_prop);
    lilv_node_free(toggled_class);
    lilv_node_free(integer_class);
    lilv_node_free(log_prop);
    return written;
}

extern "C" void nw_fx_plugin_info_clear(NwFxPluginInfo *info, uint32_t count) {
    if (!info) return;
    for (uint32_t i = 0; i < count; ++i) delete[] info[i].controls;
    delete[] info;
}

struct NwFxRuntime {
    struct Plugin {
        LilvInstance *instance = nullptr;
        /* Mono master FX run as an independent L/R pair so a mono plugin does
         * not fold the stereo bus and erase track panning. */
        LilvInstance *instance_r = nullptr;
        bool dual_mono = false;
        uint32_t atom_in_port = kNoPort;
        uint32_t atom_out_port = kNoPort;
        uint32_t property_urid = 0;
        uint64_t id = 0;
        bool is_midi_target = false;
        std::string atom_path;
        /* LV2 worker support: cached worker interface and per-plugin schedule
         * handle so the host can run non-RT worker jobs (e.g. IR loading for
         * convolver plugins) without modifying the plugin. */
        const LV2_Worker_Interface *worker_iface = nullptr;
        LV2_Worker_Schedule worker_schedule = {nullptr, schedule_work};
        NwFxRuntime *runtime_owner = nullptr;
        /* Set once the patch:Set path atom has been sent; reset when the path
         * changes (a new runtime/plugin is created). */
        bool path_sent = false;
        int audio_in[2] = {-1, -1};
        int audio_out[2] = {-1, -1};
        std::vector<uint32_t> control_ports;
        std::vector<float> control_values;

        alignas(8) uint8_t atom_in[kAtomInCapacity] = {};
        alignas(8) uint8_t atom_out[kAtomOutCapacity] = {};

        ~Plugin() {
            if (instance) {
                lilv_instance_deactivate(instance);
                lilv_instance_free(instance);
            }
            if (instance_r) {
                lilv_instance_deactivate(instance_r);
                lilv_instance_free(instance_r);
            }
        }
        Plugin() = default;
        Plugin(Plugin &&other) noexcept { *this = std::move(other); }
        Plugin &operator=(Plugin &&other) noexcept {
            if (this == &other) return *this;
            if (instance) {
                lilv_instance_deactivate(instance);
                lilv_instance_free(instance);
            }
            if (instance_r) {
                lilv_instance_deactivate(instance_r);
                lilv_instance_free(instance_r);
            }
            instance = other.instance;
            instance_r = other.instance_r;
            dual_mono = other.dual_mono;
            atom_in_port = other.atom_in_port;
            atom_out_port = other.atom_out_port;
            property_urid = other.property_urid;
            worker_iface = other.worker_iface;
            worker_schedule = {this, schedule_work};
            runtime_owner = other.runtime_owner;
            is_midi_target = other.is_midi_target;
            atom_path = std::move(other.atom_path);
            path_sent = other.path_sent;
            audio_in[0] = other.audio_in[0];
            audio_in[1] = other.audio_in[1];
            audio_out[0] = other.audio_out[0];
            audio_out[1] = other.audio_out[1];
            control_ports = std::move(other.control_ports);
            control_values = std::move(other.control_values);
            std::memcpy(atom_in, other.atom_in, sizeof(atom_in));
            std::memcpy(atom_out, other.atom_out, sizeof(atom_out));
            other.instance = nullptr;
            other.instance_r = nullptr;
            other.dual_mono = false;
            other.worker_iface = nullptr;
            other.worker_schedule = {nullptr, schedule_work};
            other.runtime_owner = nullptr;
            other.path_sent = false;
            return *this;
        }
        Plugin(const Plugin &) = delete;
        Plugin &operator=(const Plugin &) = delete;
    };

    /* Host-side LV2 worker. Runs plugin worker jobs (e.g. IR loading) on a
     * background thread so run() never blocks on file I/O. */
    struct WorkItem {
        LV2_Handle instance = nullptr;
        const LV2_Worker_Interface *iface = nullptr;
        uint32_t size = 0;
        std::vector<uint8_t> data;
    };

    struct Worker {
        std::thread thread;
        std::mutex mutex;
        std::condition_variable cond;
        std::queue<WorkItem> queue;
        bool running = true;

        Worker() : thread([this] { run(); }) {}
        ~Worker() {
            {
                std::lock_guard<std::mutex> lock(mutex);
                running = false;
            }
            cond.notify_all();
            if (thread.joinable()) thread.join();
        }

        void schedule(LV2_Handle instance, const LV2_Worker_Interface *iface,
                      uint32_t size, const void *data) {
            WorkItem item;
            item.instance = instance;
            item.iface = iface;
            item.size = size;
            if (data && size > 0) {
                item.data.assign(static_cast<const uint8_t *>(data),
                                 static_cast<const uint8_t *>(data) + size);
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                queue.push(std::move(item));
            }
            cond.notify_one();
        }

        void run() {
            while (true) {
                WorkItem item;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    cond.wait(lock, [this] {
                        return !running || !queue.empty();
                    });
                    if (!running && queue.empty()) return;
                    item = std::move(queue.front());
                    queue.pop();
                }
                if (item.iface && item.iface->work) {
                    item.iface->work(item.instance, host_worker_respond, nullptr,
                                     item.size,
                                     item.data.empty() ? nullptr
                                                       : item.data.data());
                }
            }
        }
    };

    std::vector<Plugin> plugins;
    /* Declared after plugins so the worker thread is joined before plugin
     * instances (and their LV2 handles) are freed. */
    Worker worker;
    /* Braces here would select the initializer_list overload and produce a
     * two-element vector, not kMaxFrames zeroes. */
    std::vector<float> in_l = std::vector<float>(kMaxFrames, 0.0f);
    std::vector<float> in_r = std::vector<float>(kMaxFrames, 0.0f);
    std::vector<float> out_l = std::vector<float>(kMaxFrames, 0.0f);
    std::vector<float> out_r = std::vector<float>(kMaxFrames, 0.0f);
    bool handles_midi = false;
    bool produces_audio = false;

    void clear_atom_in(Plugin &plugin) const {
        auto *sequence = reinterpret_cast<LV2_Atom_Sequence *>(plugin.atom_in);
        sequence->atom.type = urids.atom_sequence;
        sequence->atom.size = sizeof(LV2_Atom_Sequence_Body);
        sequence->body.unit = 0;
        sequence->body.pad = 0;
    }

    bool append_path_atom(Plugin &plugin, uint32_t *offset) const {
        if (!plugin.property_urid || plugin.atom_path.empty() || !offset) {
            return false;
        }

        LV2_Atom_Forge forge;
        lv2_atom_forge_init(&forge, &urid_map);
        lv2_atom_forge_set_buffer(&forge, plugin.atom_in, kAtomInCapacity);
        forge.offset = *offset;

        if (!lv2_atom_forge_frame_time(&forge, 0)) return false;
        LV2_Atom_Forge_Frame object;
        if (!lv2_atom_forge_object(&forge, &object, 0, urids.patch_set)) {
            return false;
        }
        lv2_atom_forge_key(&forge, urids.patch_property);
        lv2_atom_forge_urid(&forge, plugin.property_urid);
        lv2_atom_forge_key(&forge, urids.patch_value);
        lv2_atom_forge_path(&forge, plugin.atom_path.c_str(),
                            static_cast<uint32_t>(plugin.atom_path.size()));
        lv2_atom_forge_pop(&forge, &object);

        *offset = forge.offset;
        return true;
    }

    void write_atom(Plugin &plugin, const NwMidiEvent *events, uint32_t count,
                    bool send_path) const {
        clear_atom_in(plugin);

        uint8_t *base = plugin.atom_in;
        uint32_t offset = sizeof(LV2_Atom_Sequence);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t event_size =
                sizeof(LV2_Atom_Event) + lv2_atom_pad_size(3);
            if (offset + event_size > kAtomInCapacity) break;
            auto *event = reinterpret_cast<LV2_Atom_Event *>(base + offset);
            event->time.frames = events[i].frame;
            event->body.size = 3;
            event->body.type = urids.midi_event;
            uint8_t *message = reinterpret_cast<uint8_t *>(event + 1);
            message[0] = events[i].status;
            message[1] = events[i].pitch;
            message[2] = events[i].velocity;
            std::memset(message + 3, 0, lv2_atom_pad_size(3) - 3);
            offset += event_size;
        }
        if (send_path) append_path_atom(plugin, &offset);
        reinterpret_cast<LV2_Atom_Sequence *>(plugin.atom_in)->atom.size =
            offset - sizeof(LV2_Atom);
    }

    void prepare_atom_out(Plugin &plugin) const {
        if (plugin.atom_out_port == kNoPort) return;
        auto *atom = reinterpret_cast<LV2_Atom *>(plugin.atom_out);
        atom->size = kAtomOutCapacity - sizeof(LV2_Atom);
        atom->type = urids.atom_chunk;
    }
};

namespace {

LV2_Worker_Status schedule_work(LV2_Worker_Schedule_Handle handle, uint32_t size,
                                const void *data) {
    NwFxRuntime::Plugin *plugin = static_cast<NwFxRuntime::Plugin *>(handle);
    if (!plugin || !plugin->runtime_owner || !plugin->worker_iface) {
        return LV2_WORKER_ERR_UNKNOWN;
    }
    plugin->runtime_owner->worker.schedule(lilv_instance_get_handle(plugin->instance),
                                           plugin->worker_iface, size, data);
    return LV2_WORKER_SUCCESS;
}

LV2_Worker_Status host_worker_respond(LV2_Worker_Respond_Handle, uint32_t,
                                      const void *) {
    return LV2_WORKER_SUCCESS;
}

} // namespace

extern "C" NwFxRuntime *nw_fx_runtime_create(const NwFxChainSpec *spec,
                                             uint32_t sample_rate,
                                             bool stereo_bus) {
    if (!spec || !ensure_host() || !plugins || sample_rate == 0) return nullptr;

    auto runtime = std::unique_ptr<NwFxRuntime>(new NwFxRuntime());
    /* Plugin objects own inline atom buffers whose addresses are bound to LV2
     * ports, so they must never be relocated after instantiation. */
    runtime->plugins.reserve(spec->count);
    LilvNode *input_port = lilv_new_uri(world, LV2_CORE__InputPort);
    LilvNode *output_port = lilv_new_uri(world, LV2_CORE__OutputPort);
    LilvNode *audio_port = lilv_new_uri(world, LV2_CORE__AudioPort);
    LilvNode *control_port = lilv_new_uri(world, LV2_CORE__ControlPort);
    LilvNode *atom_port = lilv_new_uri(world, LV2_ATOM__AtomPort);
    LilvNode *midi_event = lilv_new_uri(world, LV2_MIDI__MidiEvent);

    for (uint32_t s = 0; s < spec->count; ++s) {
        const NwFxSpec &entry = spec->entries[s];
        if (!entry.plugin_uri) continue;

        LilvNode *uri = lilv_new_uri(world, entry.plugin_uri);
        const LilvPlugin *plugin =
            uri ? lilv_plugins_get_by_uri(plugins, uri) : nullptr;
        if (uri) lilv_node_free(uri);
        if (!plugin) continue;

        runtime->plugins.emplace_back();
        NwFxRuntime::Plugin &item = runtime->plugins.back();
        item.id = entry.id;
        item.atom_path = entry.atom_path ? entry.atom_path : "";
        const std::string property = writable_property_uri(plugin);
        if (!property.empty()) item.property_urid = map_uri(property.c_str());
        item.worker_schedule.handle = &item;
        LV2_Feature worker_feature = {LV2_WORKER__schedule, &item.worker_schedule};
        const LV2_Feature *plugin_features[] = {&urid_feature, &worker_feature,
                                                &state_feature, nullptr};
        item.instance =
            lilv_plugin_instantiate(plugin, static_cast<double>(sample_rate),
                                    plugin_features);
        if (!item.instance) {
            runtime->plugins.pop_back();
            continue;
        }
        item.worker_iface = (const LV2_Worker_Interface *)
            lilv_instance_get_extension_data(item.instance, LV2_WORKER__interface);
        item.runtime_owner = runtime.get();

        std::vector<std::pair<uint32_t, float>> controls;
        const uint32_t port_count = lilv_plugin_get_num_ports(plugin);
        for (uint32_t p = 0; p < port_count; ++p) {
            const LilvPort *port = lilv_plugin_get_port_by_index(plugin, p);
            if (!port) continue;

            if (atom_port && lilv_port_is_a(plugin, port, atom_port)) {
                if (input_port && lilv_port_is_a(plugin, port, input_port)) {
                    item.atom_in_port = p;
                    if (midi_event &&
                        lilv_port_supports_event(plugin, port, midi_event)) {
                        item.is_midi_target = true;
                        runtime->handles_midi = true;
                    }
                } else if (output_port &&
                           lilv_port_is_a(plugin, port, output_port)) {
                    item.atom_out_port = p;
                }
                continue;
            }

            if (control_port && input_port &&
                lilv_port_is_a(plugin, port, control_port) &&
                lilv_port_is_a(plugin, port, input_port)) {
                const LilvNode *symbol_node = lilv_port_get_symbol(plugin, port);
                const char *symbol =
                    symbol_node ? lilv_node_as_string(symbol_node) : nullptr;
                float value = control_default(plugin, port);
                for (uint32_t c = 0; c < entry.port_count; ++c) {
                    if (entry.port_symbols[c] && symbol &&
                        std::strcmp(entry.port_symbols[c], symbol) == 0) {
                        value = entry.port_values[c];
                        break;
                    }
                }
                controls.emplace_back(p, value);
                continue;
            }

            if (audio_port && lilv_port_is_a(plugin, port, audio_port)) {
                if (input_port && lilv_port_is_a(plugin, port, input_port)) {
                    if (item.audio_in[0] < 0)
                        item.audio_in[0] = static_cast<int>(p);
                    else if (item.audio_in[1] < 0)
                        item.audio_in[1] = static_cast<int>(p);
                } else if (output_port &&
                           lilv_port_is_a(plugin, port, output_port)) {
                    if (item.audio_out[0] < 0)
                        item.audio_out[0] = static_cast<int>(p);
                    else if (item.audio_out[1] < 0)
                        item.audio_out[1] = static_cast<int>(p);
                }
            }
        }

        /* Control port locations must outlive run(), so keep values in the
         * plugin item and bind those addresses below. */
        for (const auto &control : controls) {
            item.control_ports.push_back(control.first);
            item.control_values.push_back(control.second);
        }

        auto *sequence = reinterpret_cast<LV2_Atom_Sequence *>(item.atom_in);
        std::memset(item.atom_in, 0, sizeof(item.atom_in));
        sequence->atom.type = urids.atom_sequence;
        sequence->atom.size = sizeof(LV2_Atom_Sequence_Body);
        runtime->prepare_atom_out(item);

        for (int c = 0; c < 2; ++c) {
            if (item.audio_in[c] >= 0) {
                lilv_instance_connect_port(item.instance, item.audio_in[c],
                                           c == 0 ? runtime->in_l.data()
                                                  : runtime->in_r.data());
            }
            if (item.audio_out[c] >= 0) {
                lilv_instance_connect_port(item.instance, item.audio_out[c],
                                           c == 0 ? runtime->out_l.data()
                                                  : runtime->out_r.data());
                runtime->produces_audio = true;
            }
        }
        if (item.atom_in_port != kNoPort) {
            lilv_instance_connect_port(item.instance, item.atom_in_port,
                                       item.atom_in);
        }
        if (item.atom_out_port != kNoPort) {
            lilv_instance_connect_port(item.instance, item.atom_out_port,
                                       item.atom_out);
        }
        /* Rebind controls to storage owned by the plugin item. */
        for (std::size_t c = 0; c < item.control_ports.size(); ++c) {
            lilv_instance_connect_port(
                item.instance, item.control_ports[c],
                &item.control_values[c]);
        }

        /* A mono plugin on a stereo master bus would otherwise read only the
         * left channel and duplicate it to the right, erasing track panning.
         * Give each channel its own DSP state. Worker plugins are excluded:
         * their schedule handle is bound to the primary instance. */
        const bool mono_audio =
            item.audio_in[0] >= 0 && item.audio_out[0] >= 0 &&
            item.audio_in[1] < 0 && item.audio_out[1] < 0;
        if (stereo_bus && !item.worker_iface && mono_audio) {
            item.instance_r = lilv_plugin_instantiate(
                plugin, static_cast<double>(sample_rate), plugin_features);
            if (item.instance_r) {
                item.dual_mono = true;
                lilv_instance_connect_port(item.instance_r, item.audio_in[0],
                                           runtime->in_r.data());
                lilv_instance_connect_port(item.instance_r, item.audio_out[0],
                                           runtime->out_r.data());
                if (item.atom_in_port != kNoPort) {
                    lilv_instance_connect_port(item.instance_r,
                                               item.atom_in_port,
                                               item.atom_in);
                }
                if (item.atom_out_port != kNoPort) {
                    lilv_instance_connect_port(item.instance_r,
                                               item.atom_out_port,
                                               item.atom_out);
                }
                for (std::size_t c = 0; c < item.control_ports.size(); ++c) {
                    lilv_instance_connect_port(item.instance_r,
                                               item.control_ports[c],
                                               &item.control_values[c]);
                }
            }
        }

        lilv_instance_activate(item.instance);
        if (item.instance_r) lilv_instance_activate(item.instance_r);
    }

    lilv_node_free(input_port);
    lilv_node_free(output_port);
    lilv_node_free(audio_port);
    lilv_node_free(control_port);
    lilv_node_free(atom_port);
    lilv_node_free(midi_event);

    if (runtime->plugins.empty()) return nullptr;
    return runtime.release();
}

extern "C" void nw_fx_runtime_destroy(NwFxRuntime *runtime) { delete runtime; }

extern "C" bool nw_fx_runtime_handles_midi(const NwFxRuntime *runtime) {
    return runtime && runtime->handles_midi;
}

extern "C" bool nw_fx_runtime_set_port(NwFxRuntime *runtime, uint64_t fx_id,
                                       uint32_t port_index, float value) {
    if (!runtime) return false;
    for (NwFxRuntime::Plugin &plugin : runtime->plugins) {
        if (plugin.id != fx_id) continue;
        if (port_index >= plugin.control_values.size()) return false;
        /* control_values is bound directly to the LV2 control port, so a
         * plain store here is picked up by the next run() on the audio
         * thread. No allocation, no locking, real-time safe. */
        plugin.control_values[port_index] = value;
        return true;
    }
    return false;
}

extern "C" void nw_fx_runtime_reset(NwFxRuntime *runtime) {
    if (!runtime) return;
    for (NwFxRuntime::Plugin &plugin : runtime->plugins) {
        /* activate() is where the host's plugins clear their DSP history
         * (convolver partitions/FIFOs, chorus delay lines). Re-invoking it
         * here is allocation-free for those plugins and safe from the audio
         * thread because run() is not executing concurrently. */
        lilv_instance_activate(plugin.instance);
        if (plugin.instance_r) lilv_instance_activate(plugin.instance_r);
    }
}

extern "C" void nw_fx_runtime_process(NwFxRuntime *runtime, float *left,
                                      float *right, uint32_t frames,
                                      const NwMidiEvent *events,
                                      uint32_t event_count) {
    if (!runtime || runtime->plugins.empty() || !left || !right || frames == 0)
        return;
    if (frames > kMaxFrames) frames = static_cast<uint32_t>(kMaxFrames);
    std::copy(left, left + frames, runtime->in_l.begin());
    std::copy(right, right + frames, runtime->in_r.begin());
    std::fill(runtime->out_l.begin(), runtime->out_l.begin() + frames, 0.0f);
    std::fill(runtime->out_r.begin(), runtime->out_r.begin() + frames, 0.0f);

    float *in[2] = {runtime->in_l.data(), runtime->in_r.data()};
    float *out[2] = {runtime->out_l.data(), runtime->out_r.data()};
    bool emitted = false;

    for (NwFxRuntime::Plugin &plugin : runtime->plugins) {
        if (plugin.atom_in_port != kNoPort) {
            /* Send a patch:Set Path atom only once. Re-sending it every block
             * makes asynchronous plugins (e.g. soundfont) queue a fresh full
             * SoundFont load for every render block. */
            const bool send_path = !plugin.path_sent &&
                                   plugin.property_urid != 0 &&
                                   !plugin.atom_path.empty();
            if (plugin.is_midi_target) {
                runtime->write_atom(plugin, events, event_count, send_path);
                if (send_path) plugin.path_sent = true;
            } else if (send_path) {
                runtime->write_atom(plugin, nullptr, 0, true);
                plugin.path_sent = true;
            } else {
                runtime->clear_atom_in(plugin);
            }
        }
        runtime->prepare_atom_out(plugin);

        if (plugin.audio_in[0] >= 0) {
            lilv_instance_connect_port(plugin.instance, plugin.audio_in[0],
                                       in[0]);
        }
        if (plugin.audio_in[1] >= 0) {
            lilv_instance_connect_port(plugin.instance, plugin.audio_in[1],
                                       in[1]);
        }
        if (plugin.audio_out[0] >= 0) {
            lilv_instance_connect_port(plugin.instance, plugin.audio_out[0],
                                       out[0]);
        }
        if (plugin.audio_out[1] >= 0) {
            lilv_instance_connect_port(plugin.instance, plugin.audio_out[1],
                                       out[1]);
        }
        if (plugin.dual_mono && plugin.instance_r) {
            lilv_instance_connect_port(plugin.instance_r, plugin.audio_in[0],
                                       in[1]);
            lilv_instance_connect_port(plugin.instance_r, plugin.audio_out[0],
                                       out[1]);
        }

        lilv_instance_run(plugin.instance, frames);
        if (plugin.dual_mono && plugin.instance_r) {
            lilv_instance_run(plugin.instance_r, frames);
        }
        if (plugin.audio_out[0] >= 0) {
            emitted = true;
            if (plugin.audio_out[1] < 0 && !plugin.dual_mono) {
                std::copy(out[0], out[0] + frames, out[1]);
            }
        }

        std::swap(in[0], out[0]);
        std::swap(in[1], out[1]);
        std::fill(out[0], out[0] + frames, 0.0f);
        std::fill(out[1], out[1] + frames, 0.0f);
    }

    if (emitted) {
        std::copy(in[0], in[0] + frames, left);
        std::copy(in[1], in[1] + frames, right);
    }
}
