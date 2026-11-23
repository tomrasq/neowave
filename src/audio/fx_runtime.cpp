#include "audio/fx_runtime.h"

#include <lilv/lilv.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/core/lv2.h>
#include <lv2/midi/midi.h>
#include <lv2/state/state.h>
#include <lv2/urid/urid.h>
#include <lv2/worker/worker.h>

#include <algorithm>
#include <memory>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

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
                                const void *) {
    return LV2_WORKER_SUCCESS;
}
LV2_Worker_Schedule worker_schedule = {nullptr, schedule_work};

LV2_Feature urid_feature = {LV2_URID__map, &urid_map};
LV2_Feature worker_feature = {LV2_WORKER__schedule, &worker_schedule};
LV2_Feature state_feature = {LV2_STATE__loadDefaultState, nullptr};
const LV2_Feature *host_features[] = {&urid_feature, &worker_feature,
                                      &state_feature, nullptr};

LilvWorld *world = nullptr;
const LilvPlugins *plugins = nullptr;

struct Urids {
    uint32_t atom_sequence = 0;
    uint32_t atom_chunk = 0;
    uint32_t midi_event = 0;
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
    return true;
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

} // namespace

struct NwFxRuntime {
    struct Plugin {
        LilvInstance *instance = nullptr;
        uint32_t atom_in_port = kNoPort;
        uint32_t atom_out_port = kNoPort;
        bool is_midi_target = false;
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
        }
        Plugin() = default;
        Plugin(Plugin &&other) noexcept { *this = std::move(other); }
        Plugin &operator=(Plugin &&other) noexcept {
            if (this == &other) return *this;
            if (instance) {
                lilv_instance_deactivate(instance);
                lilv_instance_free(instance);
            }
            instance = other.instance;
            atom_in_port = other.atom_in_port;
            atom_out_port = other.atom_out_port;
            is_midi_target = other.is_midi_target;
            audio_in[0] = other.audio_in[0];
            audio_in[1] = other.audio_in[1];
            audio_out[0] = other.audio_out[0];
            audio_out[1] = other.audio_out[1];
            control_ports = std::move(other.control_ports);
            control_values = std::move(other.control_values);
            std::memcpy(atom_in, other.atom_in, sizeof(atom_in));
            std::memcpy(atom_out, other.atom_out, sizeof(atom_out));
            other.instance = nullptr;
            return *this;
        }
        Plugin(const Plugin &) = delete;
        Plugin &operator=(const Plugin &) = delete;
    };

    std::vector<Plugin> plugins;
    /* Braces here would select the initializer_list overload and produce a
     * two-element vector, not kMaxFrames zeroes. */
    std::vector<float> in_l = std::vector<float>(kMaxFrames, 0.0f);
    std::vector<float> in_r = std::vector<float>(kMaxFrames, 0.0f);
    std::vector<float> out_l = std::vector<float>(kMaxFrames, 0.0f);
    std::vector<float> out_r = std::vector<float>(kMaxFrames, 0.0f);
    bool handles_midi = false;
    bool produces_audio = false;
    uint64_t delivered_events = 0;

    void clear_atom_in(Plugin &plugin) const {
        auto *sequence = reinterpret_cast<LV2_Atom_Sequence *>(plugin.atom_in);
        sequence->atom.type = urids.atom_sequence;
        sequence->atom.size = sizeof(LV2_Atom_Sequence_Body);
        sequence->body.unit = 0;
        sequence->body.pad = 0;
    }

    void write_atom(Plugin &plugin, const NwMidiEvent *events,
                    uint32_t count) const {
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

extern "C" NwFxRuntime *nw_fx_runtime_create(const NwFxChainSpec *spec,
                                             uint32_t sample_rate) {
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
        item.instance =
            lilv_plugin_instantiate(plugin, static_cast<double>(sample_rate),
                                    host_features);
        if (!item.instance) {
            runtime->plugins.pop_back();
            continue;
        }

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

        lilv_instance_activate(item.instance);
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

extern "C" uint64_t nw_fx_runtime_event_count(const NwFxRuntime *runtime) {
    return runtime ? runtime->delivered_events : 0;
}

extern "C" void nw_fx_runtime_process(NwFxRuntime *runtime, float *left,
                                      float *right, uint32_t frames,
                                      const NwMidiEvent *events,
                                      uint32_t event_count) {
    if (!runtime || runtime->plugins.empty() || !left || !right || frames == 0)
        return;
    if (frames > kMaxFrames) frames = static_cast<uint32_t>(kMaxFrames);
    if (runtime->handles_midi) runtime->delivered_events += event_count;

    std::copy(left, left + frames, runtime->in_l.begin());
    std::copy(right, right + frames, runtime->in_r.begin());
    std::fill(runtime->out_l.begin(), runtime->out_l.begin() + frames, 0.0f);
    std::fill(runtime->out_r.begin(), runtime->out_r.begin() + frames, 0.0f);

    float *in[2] = {runtime->in_l.data(), runtime->in_r.data()};
    float *out[2] = {runtime->out_l.data(), runtime->out_r.data()};
    bool emitted = false;

    for (NwFxRuntime::Plugin &plugin : runtime->plugins) {
        if (plugin.atom_in_port != kNoPort) {
            if (plugin.is_midi_target) {
                runtime->write_atom(plugin, events, event_count);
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

        lilv_instance_run(plugin.instance, frames);
        if (plugin.audio_out[0] >= 0) {
            emitted = true;
            if (plugin.audio_out[1] < 0) {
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
