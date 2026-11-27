#include "io/project_io.h"

#include "audio/engine.h"
#include "audio/project_bridge.h"
#include "core/json.h"
#include "io/wav.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <unordered_set>

namespace fs = std::filesystem;

namespace nw {

namespace {

std::string expand_home(const std::string &path) {
    if (path.empty() || path[0] != '~') return path;
    if (path.size() > 1 && path[1] != '/') return path;

    const char *home = std::getenv("HOME");
    if (!home) return path;
    return std::string(home) + path.substr(1);
}

bool ends_with(const std::string &value, const std::string &suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/* Neowave owns a narrow filename namespace inside a project folder: the legacy
 * per-clip recordings and the current per-source recordings. Anything else in
 * the folder may be a user file and must be left alone. */
bool all_digits(const std::string &text) {
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](unsigned char ch) {
               return std::isdigit(ch) != 0;
           });
}

bool is_generated_recording(const std::string &name) {
    constexpr std::size_t kPrefixLength = 4; // "rec_"
    constexpr std::size_t kSuffixLength = 4; // ".wav"
    if (name.size() <= kPrefixLength + kSuffixLength ||
        name.compare(0, kPrefixLength, "rec_") != 0 ||
        !ends_with(name, ".wav")) {
        return false;
    }
    const std::string core =
        name.substr(kPrefixLength, name.size() - kPrefixLength - kSuffixLength);

    const std::size_t source_sep = core.find("_s");
    if (source_sep != std::string::npos) {
        return all_digits(core.substr(0, source_sep)) &&
               all_digits(core.substr(source_sep + 2));
    }
    const std::size_t track_sep = core.find("_t");
    if (track_sep == std::string::npos) return false;
    const std::size_t clip_sep = core.find("_c", track_sep + 2);
    if (clip_sep == std::string::npos) return false;
    return all_digits(core.substr(0, track_sep)) &&
           all_digits(core.substr(track_sep + 2, clip_sep - track_sep - 2)) &&
           all_digits(core.substr(clip_sep + 2));
}

void remove_orphaned_recordings(
    const fs::path &folder,
    const std::unordered_set<std::string> &referenced) {
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; it != end; it.increment(ec)) {
        if (ec) break;
        const std::string name = it->path().filename().string();
        if (referenced.count(name) != 0 || !is_generated_recording(name)) continue;
        if (!it->is_regular_file(ec)) {
            ec.clear();
            continue;
        }
        fs::remove(it->path(), ec);
        ec.clear();
    }
}

std::string project_label(const fs::path &folder) {
    std::string name = folder.filename().string();
    if (ends_with(name, ".nw")) name.resize(name.size() - 3);
    return name;
}

/* The Grumpy Equalizer used to store band controls as a 0..2 multiplier with
 * 1.0 = flat. It now uses -12..12 dB with 0.0 = flat, so migrate old projects
 * linearly to keep the saved tone unchanged. */
void migrate_legacy_eq_bands(FxEntry &fx) {
    constexpr const char *kEqUri =
        "https://grumpydog.dev/plugins/grumpy-equalizer";
    if (fx.plugin_uri != kEqUri) return;
    for (FxPort &port : fx.ports) {
        if (port.symbol.compare(0, 4, "band") != 0) continue;
        const float db = (port.value - 1.0f) * 12.0f;
        port.value = std::max(-12.0f, std::min(12.0f, db));
    }
}

void load_fx_chain(const JsonValue &array, ProjectModel *project,
                   std::vector<FxEntry> *out) {
    if (!project || !out) return;
    for (const JsonValue &item : array.items()) {
        const std::string plugin_uri = item.get_string("plugin_uri");
        if (plugin_uri.empty()) continue;

        FxEntry fx;
        fx.id = project->allocate_id();
        fx.plugin_uri = plugin_uri;
        fx.enabled = item.get_bool("enabled", false);

        const JsonValue *ports = item.find("ports");
        if (ports && ports->is_object()) {
            for (const auto &field : ports->fields()) {
                if (field.first == "__ATOM_PATH__") {
                    if (field.second.is_string()) {
                        fx.atom_path = uri_decode_path(field.second.string_value());
                    }
                } else if (field.second.is_number()) {
                    FxPort port;
                    port.symbol = field.first;
                    port.value = field.second.number_value();
                    fx.ports.push_back(std::move(port));
                }
            }
        }

        if (project->version < 4) migrate_legacy_eq_bands(fx);
        out->push_back(std::move(fx));
    }
}

ClipSource load_audio_source(const JsonValue &item, const fs::path &folder) {
    ClipSource source;
    source.id = static_cast<StableId>(item.get_number("id", 0.0));
    source.wav_file = item.get_string("wav_file");
    source.stereo = item.get_bool("stereo", false);
    source.audio_sample_rate = item.get_int("sample_rate", DEFAULT_SAMPLE_RATE);
    source.audio_channels = item.get_int("channels", 1);

    if (source.wav_file.empty()) return source;
    WavBuffer wav;
    if (!read_wav_file((folder / source.wav_file).string(), &wav)) return source;

    if (wav.sample_rate > 0) source.audio_sample_rate = wav.sample_rate;
    if (wav.channels > 0) source.audio_channels = wav.channels;
    if (source.stereo && wav.channels >= 2) {
        std::string split_error;
        if (split_stereo(wav, &source.audio_left, &source.audio_right,
                         &split_error)) {
            generate_peaks(source.audio_left, &source.peaks);
            generate_peaks(source.audio_right, &source.peaks_r);
        }
    } else {
        const std::size_t channels =
            wav.channels > 0 ? static_cast<std::size_t>(wav.channels) : 1;
        const std::size_t frames = wav.samples.size() / channels;
        source.audio_left.assign(wav.samples.begin(),
                                 wav.samples.begin() +
                                     static_cast<std::ptrdiff_t>(frames));
        source.audio_right.clear();
        generate_peaks(source.audio_left, &source.peaks);
    }
    return source;
}

void load_sources(const JsonValue &array, ProjectModel *project,
                  const fs::path &folder) {
    if (!project) return;
    for (const JsonValue &item : array.items()) {
        const ClipSource source = load_audio_source(item, folder);
        if (source.id != kInvalidStableId && project->find_source_by_id(source.id)) {
            continue;
        }
        project->add_clip_source(source);
    }
}

void load_clips(const JsonValue &array, ProjectModel *project, TrackModel *track,
                const fs::path &folder, bool has_source_table) {
    if (!project || !track) return;

    for (const JsonValue &item : array.items()) {
        if (track->clips.size() >= static_cast<std::size_t>(MAX_TRACK_CLIPS)) break;

        ClipModel clip;
        clip.id = project->allocate_id();
        clip.legacy_id = static_cast<int>(track->clips.size());
        clip.start_time = item.get_number("start_time", 0.0);
        clip.offset = item.get_number("offset", 0.0);
        clip.duration = item.get_number("duration", 0.0);
        /* The old loader recomputes active_length from duration at the current
         * JACK rate after reading the JSON value. */
        clip.active_length = seconds_to_samples(clip.duration, DEFAULT_SAMPLE_RATE);

        const std::string kind = item.get_string("kind");
        if (kind == "midi") {
            clip.kind = ClipKind::Midi;
            clip.length_ticks = item.get_int(
                "length_ticks", seconds_to_ticks(clip.duration, project->tempo));

            const JsonValue *notes = item.find("notes");
            if (notes && notes->is_array()) {
                for (const JsonValue &note_value : notes->items()) {
                    if (clip.notes.size() >= static_cast<std::size_t>(MAX_MIDI_NOTES)) break;
                    MidiNote note;
                    note.start_tick = note_value.get_int("start", 0);
                    note.length_tick = note_value.get_int("length", 0);
                    note.pitch = note_value.get_int("pitch", 0);
                    note.velocity = note_value.get_int("velocity", 100);
                    if (note.velocity <= 0) note.velocity = 100;
                    note.id = project->allocate_id();
                    clip.notes.push_back(note);
                }
            }

            track->clips.push_back(std::move(clip));
            continue;
        }

        clip.kind = ClipKind::Audio;
        clip.stereo = item.get_bool("stereo", false);

        StableId source_id = kInvalidStableId;
        if (has_source_table) {
            source_id = static_cast<StableId>(item.get_number("source_id", 0.0));
        }
        ClipSource *source = project->find_source_by_id(source_id);
        if (!source) {
            /* Legacy project: each clip carried its own WAV reference. Import
             * it once into the shared pool so old files gain the same reuse. */
            JsonValue legacy = JsonValue::object();
            legacy.set("id", JsonValue::number(0.0));
            legacy.set("wav_file", JsonValue::string(item.get_string("wav_file")));
            legacy.set("stereo", JsonValue::boolean(clip.stereo));
            legacy.set("sample_rate",
                       JsonValue::number(DEFAULT_SAMPLE_RATE));
            legacy.set("channels", JsonValue::number(1.0));
            source = project->add_clip_source(load_audio_source(legacy, folder));
        }
        clip.source_id = source->id;
        clip.stereo = source->stereo;

        track->clips.push_back(std::move(clip));
    }
}

JsonValue fx_to_json(const FxEntry &fx) {
    JsonValue result = JsonValue::object();
    result.set("plugin_uri", JsonValue::string(fx.plugin_uri));
    result.set("enabled", JsonValue::boolean(fx.enabled));

    JsonValue ports = JsonValue::object();
    for (const FxPort &port : fx.ports) {
        ports.set(port.symbol, JsonValue::number(port.value));
    }
    if (!fx.atom_path.empty()) {
        ports.set("__ATOM_PATH__", JsonValue::string(uri_encode_path(fx.atom_path)));
    }
    result.set("ports", std::move(ports));
    return result;
}

JsonValue fx_chain_to_json(const std::vector<FxEntry> &chain) {
    JsonValue result = JsonValue::array();
    for (const FxEntry &fx : chain) {
        result.push_back(fx_to_json(fx));
    }
    return result;
}

JsonValue notes_to_json(const ClipModel &clip) {
    JsonValue result = JsonValue::array();
    for (const MidiNote &note : clip.notes) {
        JsonValue item = JsonValue::object();
        item.set("start", JsonValue::number(note.start_tick));
        item.set("length", JsonValue::number(note.length_tick));
        item.set("pitch", JsonValue::number(note.pitch));
        item.set("velocity", JsonValue::number(note.velocity));
        result.push_back(std::move(item));
    }
    return result;
}

JsonValue clip_to_json(const ClipModel &clip, const ProjectModel &project,
                       double tempo) {
    JsonValue result = JsonValue::object();
    result.set("id", JsonValue::number(clip.legacy_id));
    result.set("start_time", JsonValue::number(clip.start_time));
    result.set("offset", JsonValue::number(clip.offset));
    result.set("duration", JsonValue::number(clip.duration));
    result.set("active_length", JsonValue::number(clip.active_length));

    if (clip.kind == ClipKind::Midi) {
        result.set("kind", JsonValue::string("midi"));
        result.set("length_ticks",
                   JsonValue::number(seconds_to_ticks(clip.duration, tempo)));
        result.set("notes", notes_to_json(clip));
        return result;
    }

    const ClipSource *source = project.find_source_by_id(clip.source_id);
    result.set("kind", JsonValue::string("audio"));
    result.set("stereo", JsonValue::boolean(clip.stereo));
    result.set("source_id", JsonValue::number(
                                static_cast<double>(clip.source_id)));
    /* Kept for readers of the previous format: they still find one WAV per
     * clip, while v3 readers use source_id to share the pool entry. */
    if (source) {
        result.set("wav_file", JsonValue::string(source->wav_file));
    }
    return result;
}

JsonValue source_to_json(const ClipSource &source) {
    JsonValue result = JsonValue::object();
    result.set("id", JsonValue::number(static_cast<double>(source.id)));
    result.set("wav_file", JsonValue::string(source.wav_file));
    result.set("stereo", JsonValue::boolean(source.stereo));
    result.set("sample_rate", JsonValue::number(source.audio_sample_rate));
    result.set("channels", JsonValue::number(source.audio_channels));
    return result;
}

JsonValue track_to_json(const TrackModel &track, int idx,
                        const ProjectModel &project, double tempo) {
    JsonValue result = JsonValue::object();
    result.set("idx", JsonValue::number(idx));
    result.set("name", JsonValue::string(track.name));
    result.set("volume", JsonValue::number(track.volume));
    result.set("pan", JsonValue::number(track.pan));
    result.set("vol_l", JsonValue::number(track.vol_l));
    result.set("vol_r", JsonValue::number(track.vol_r));
    result.set("muted", JsonValue::boolean(track.muted));
    result.set("solo", JsonValue::boolean(track.solo));
    result.set("collapsed", JsonValue::boolean(track.collapsed));
    result.set("record_armed", JsonValue::boolean(track.record_armed));

    if (!track.input_source_name.empty() &&
        track.input_source_name != "<Select Input>") {
        result.set("input_source_name", JsonValue::string(track.input_source_name));
    }

    JsonValue clips = JsonValue::array();
    for (const ClipModel &clip : track.clips) {
        clips.push_back(clip_to_json(clip, project, tempo));
    }
    result.set("clips", std::move(clips));
    result.set("fx_chain", fx_chain_to_json(track.fx_chain));
    return result;
}

JsonValue loop_to_json(const LoopRegion &loop) {
    JsonValue result = JsonValue::object();
    result.set("enabled", JsonValue::boolean(loop.enabled));
    result.set("left", JsonValue::number(loop.left));
    result.set("right", JsonValue::number(loop.right));
    return result;
}

JsonValue project_to_json(const ProjectModel &project) {
    JsonValue root = JsonValue::object();
    root.set("version", JsonValue::number(PROJECT_FORMAT_VERSION));
    root.set("tempo", JsonValue::number(project.tempo));
    root.set("time_signature_numerator",
             JsonValue::number(project.time_signature_numerator));
    root.set("time_signature_denominator",
             JsonValue::number(project.time_signature_denominator));
    root.set("loop", loop_to_json(project.loop));

    JsonValue sources = JsonValue::array();
    for (const ClipSource &source : project.clip_sources) {
        sources.push_back(source_to_json(source));
    }
    root.set("sources", std::move(sources));

    JsonValue tracks = JsonValue::array();
    for (std::size_t i = 0; i < project.tracks.size(); ++i) {
        tracks.push_back(track_to_json(project.tracks[i], static_cast<int>(i),
                                       project, project.tempo));
    }
    root.set("tracks", std::move(tracks));

    JsonValue master = JsonValue::object();
    master.set("volume", JsonValue::number(project.master.volume));
    master.set("fx_chain", fx_chain_to_json(project.master.fx_chain));
    root.set("master", std::move(master));
    return root;
}

std::vector<std::string> &session_recent_projects() {
    static std::vector<std::string> projects;
    return projects;
}

std::time_t folder_mtime(const fs::path &folder) {
    std::error_code ec;
    const auto stamp = fs::last_write_time(folder / "project.json", ec);
    if (ec) return 0;
    const auto seconds =
        std::chrono::time_point_cast<std::chrono::seconds>(stamp);
    return static_cast<std::time_t>(
        seconds.time_since_epoch().count());
}

bool write_source_wav(const fs::path &folder, const ClipSource &source,
                      const std::string &filename) {
    if (!source.has_audio_data()) return true;

    std::vector<float> interleaved;
    int channels = 1;

    if (source.stereo && !source.audio_right.empty()) {
        const std::size_t frames = std::min(source.audio_left.size(),
                                            source.audio_right.size());
        interleaved.resize(frames * 2);
        for (std::size_t i = 0; i < frames; ++i) {
            interleaved[i * 2] = source.audio_left[i];
            interleaved[i * 2 + 1] = source.audio_right[i];
        }
        channels = 2;
    } else {
        interleaved = source.audio_left;
    }

    return write_wav_float((folder / filename).string(), interleaved, channels,
                           source.audio_sample_rate > 0
                               ? source.audio_sample_rate
                               : DEFAULT_SAMPLE_RATE);
}

} // namespace

std::string resolve_project_folder(const std::string &name_or_path,
                                   bool require_exists, std::string *error) {
    if (name_or_path.empty()) {
        if (error) *error = "empty project name";
        return {};
    }

    std::string expanded = expand_home(name_or_path);
    if (!ends_with(expanded, ".nw")) expanded += ".nw";

    std::error_code ec;
    fs::path candidate(expanded);
    if (fs::exists(candidate, ec)) {
        const fs::path canonical = fs::canonical(candidate, ec);
        if (!ec) return canonical.string();
    }
    if (require_exists) {
        if (error) *error = "project folder does not exist: " + expanded;
        return {};
    }

    candidate = fs::absolute(candidate, ec).lexically_normal();
    if (ec) {
        if (error) *error = "could not resolve project folder: " + expanded;
        return {};
    }
    return candidate.string();
}

bool load_project(const std::string &name_or_path, ProjectModel *out,
                  std::string *error) {
    if (!out) {
        if (error) *error = "null project output";
        return false;
    }

    const std::string folder_string =
        resolve_project_folder(name_or_path, true, error);
    if (folder_string.empty()) return false;
    const fs::path folder(folder_string);

    JsonValue root;
    const std::string json_path = (folder / "project.json").string();
    if (!JsonValue::parse_file(json_path, &root, error)) return false;

    ProjectModel result;
    result.version = root.find("version") ? root.get_int("version", 1) : 1;
    result.tempo = root.get_number("tempo", DEFAULT_TEMPO);
    result.time_signature_numerator =
        root.get_int("time_signature_numerator", DEFAULT_TIME_SIGNATURE_NUMERATOR);
    result.time_signature_denominator =
        root.get_int("time_signature_denominator", DEFAULT_TIME_SIGNATURE_DENOMINATOR);

    const JsonValue *loop = root.find("loop");
    if (loop && loop->is_object()) {
        const JsonValue *left = loop->find("left");
        const JsonValue *right = loop->find("right");
        if (left && right) {
            const double l = left->number_value();
            const double r = right->number_value();
            if (l >= 0.0 && r > l) {
                result.loop.left = l;
                result.loop.right = r;
                result.loop.enabled = loop->get_bool("enabled", false);
            }
        }
    }

    const JsonValue *sources = root.find("sources");
    const bool has_source_table = sources && sources->is_array();
    if (has_source_table) load_sources(*sources, &result, folder);

    const JsonValue *tracks = root.find("tracks");
    if (tracks && tracks->is_array()) {
        for (const JsonValue &track_value : tracks->items()) {
            const int idx = track_value.get_int("idx", 0);
            TrackModel *track = result.ensure_track_index(idx);
            if (!track) continue;

            if (const JsonValue *value = track_value.find("name")) {
                track->name = value->string_value();
            }
            if (const JsonValue *value = track_value.find("volume")) {
                track->volume = static_cast<float>(value->number_value(1.0));
            }
            if (const JsonValue *value = track_value.find("pan")) {
                track->pan = static_cast<float>(value->number_value());
            }
            if (const JsonValue *value = track_value.find("vol_l")) {
                track->vol_l = static_cast<float>(value->number_value(1.0));
            }
            if (const JsonValue *value = track_value.find("vol_r")) {
                track->vol_r = static_cast<float>(value->number_value(1.0));
            }
            if (const JsonValue *value = track_value.find("muted")) {
                track->muted = value->bool_value();
            }
            if (const JsonValue *value = track_value.find("solo")) {
                track->solo = value->bool_value();
            }
            if (const JsonValue *value = track_value.find("collapsed")) {
                track->collapsed = value->bool_value();
            }
            if (const JsonValue *value = track_value.find("record_armed")) {
                track->record_armed = value->bool_value();
            }
            if (const JsonValue *value = track_value.find("input_source_name")) {
                const std::string source = value->string_value();
                if (source != "<Select Input>") track->input_source_name = source;
            }

            const JsonValue *clips = track_value.find("clips");
            if (clips && clips->is_array()) {
                load_clips(*clips, &result, track, folder, has_source_table);
            }

            const JsonValue *fx_chain = track_value.find("fx_chain");
            if (fx_chain && fx_chain->is_array()) {
                load_fx_chain(*fx_chain, &result, &track->fx_chain);
            }
        }
    }

    if (const JsonValue *master = root.find("master"); master && master->is_object()) {
        if (const JsonValue *value = master->find("volume")) {
            result.master.volume = static_cast<float>(value->number_value(1.0));
        }
        const JsonValue *fx_chain = master->find("fx_chain");
        if (fx_chain && fx_chain->is_array()) {
            load_fx_chain(*fx_chain, &result, &result.master.fx_chain);
        }
    }

    result.folder_path = folder.string();
    result.name = project_label(folder);
    result.has_unsaved_changes = false;
    result.normalize_indices();

    *out = std::move(result);
    return true;
}

bool save_project(const ProjectModel &project, const std::string &name_or_path,
                  const SaveOptions &options, std::string *error) {
    std::string folder_string =
        resolve_project_folder(name_or_path, false, error);
    if (folder_string.empty()) return false;
    const fs::path folder(folder_string);

    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) {
        if (error) *error = "could not create project folder: " + folder_string;
        return false;
    }

    const std::time_t timestamp =
        options.timestamp != 0 ? options.timestamp : std::time(nullptr);
    ProjectModel saved = project;
    saved.prune_unused_sources();

    /* One WAV per shared source, not one per instance: pasting a clip ten
     * times writes ten JSON placements but a single audio file. */
    for (std::size_t s = 0; s < saved.clip_sources.size(); ++s) {
        ClipSource &source = saved.clip_sources[s];
        char filename[128];
        std::snprintf(filename, sizeof(filename), "rec_%ld_s%zu.wav",
                      static_cast<long>(timestamp), s);
        source.wav_file = filename;
        if (options.write_audio && !write_source_wav(folder, source, filename)) {
            if (error) *error = "could not write source audio: " + std::string(filename);
            return false;
        }
    }

    for (std::size_t t = 0; t < saved.tracks.size(); ++t) {
        TrackModel &track = saved.tracks[t];
        track.idx = static_cast<int>(t);
        track.input_source_name =
            track.input_source_name == "<Select Input>" ? "" : track.input_source_name;

        for (std::size_t c = 0; c < track.clips.size(); ++c) {
            ClipModel &clip = track.clips[c];
            clip.legacy_id = static_cast<int>(c);
            if (clip.kind == ClipKind::Midi) {
                clip.length_ticks = seconds_to_ticks(clip.duration, saved.tempo);
            }
        }
    }

    saved.folder_path = folder.string();
    saved.name = project_label(folder);
    saved.has_unsaved_changes = false;

    const JsonValue root = project_to_json(saved);
    const std::string json_path = (folder / "project.json").string();
    std::ofstream file(json_path, std::ios::binary | std::ios::trunc);
    if (!file) {
        if (error) *error = "could not write project file: " + json_path;
        return false;
    }
    file << root.dump() << '\n';
    if (!file) {
        if (error) *error = "failed while writing project file: " + json_path;
        return false;
    }
    file.close();

    if (options.write_audio) {
        /* The old writer left one WAV per clip, and repeated saves stacked up
         * more files. Once the new source-based project is safely on disk,
         * drop generated recordings that no source references. */
        std::unordered_set<std::string> referenced;
        for (const ClipSource &source : saved.clip_sources) {
            if (!source.wav_file.empty()) referenced.insert(source.wav_file);
        }
        remove_orphaned_recordings(folder, referenced);
    }
    return true;
}

void remember_project(const std::string &path) {
    if (path.empty()) return;
    std::error_code ec;
    std::string canonical = path;
    if (fs::exists(path, ec)) {
        const fs::path resolved = fs::canonical(path, ec);
        if (!ec) canonical = resolved.string();
    }

    std::vector<std::string> &projects = session_recent_projects();
    projects.erase(std::remove(projects.begin(), projects.end(), canonical),
                   projects.end());
    projects.insert(projects.begin(), canonical);
    if (projects.size() > 16) projects.resize(16);
}

std::vector<RecentProject> recent_projects(std::size_t limit) {
    std::vector<RecentProject> result;
    auto add = [&](const fs::path &folder) {
        std::error_code ec;
        if (!fs::is_directory(folder, ec) ||
            !fs::exists(folder / "project.json", ec)) {
            return;
        }
        const std::string path_string = folder.string();
        if (std::any_of(result.begin(), result.end(),
                        [&](const RecentProject &item) {
                            return item.path == path_string;
                        })) {
            return;
        }
        RecentProject item;
        item.path = path_string;
        item.label = project_label(folder);
        item.modified = folder_mtime(folder);
        result.push_back(std::move(item));
    };

    std::vector<fs::path> scan_roots;
    for (const std::string &path : session_recent_projects()) {
        add(path);
        scan_roots.push_back(fs::path(path).parent_path());
    }
    scan_roots.push_back(fs::current_path());

    for (const fs::path &root : scan_roots) {
        std::error_code ec;
        if (root.empty() || !fs::is_directory(root, ec)) continue;
        for (const auto &entry : fs::directory_iterator(root, ec)) {
            if (!entry.is_directory()) continue;
            const std::string name = entry.path().filename().string();
            if (ends_with(name, ".nw")) add(entry.path());
        }
        if (ec) break;
    }

    std::sort(result.begin(), result.end(),
              [](const RecentProject &a, const RecentProject &b) {
                  if (a.modified != b.modified) return a.modified > b.modified;
                  return a.label < b.label;
              });
    if (result.size() > limit) result.resize(limit);
    return result;
}

bool export_mixdown(const ProjectModel &project,
                    const std::string &name_or_path,
                    std::string *error) {
    if (name_or_path.empty()) {
        if (error) *error = "empty export path";
        return false;
    }

    const int rate = DEFAULT_SAMPLE_RATE;
    std::int64_t max_frame = 0;
    for (const TrackModel &track : project.tracks) {
        for (const ClipModel &clip : track.clips) {
            const std::int64_t start = clip.start_samples(rate);
            std::int64_t length = clip.active_length;
            if (length <= 0) {
                length = seconds_to_samples(clip.duration, rate);
            }
            if (start >= 0 && length > 0) {
                max_frame = std::max(max_frame, start + length);
            }
        }
    }
    if (max_frame <= 0) {
        if (error) *error = "project has no audio to export";
        return false;
    }

    std::vector<float> interleaved(
        static_cast<std::size_t>(max_frame) * 2U, 0.0f);

    /* Render with the same offline engine used for MIDI bounce. The old manual
     * sum ignored MIDI clips and every LV2 effect; the engine reproduces the
     * normal mix path (instruments, track/master FX, fades, gain and pan). */
    ProjectModel render_project = project;
    render_project.loop.enabled = false; /* export the whole arrangement */
    for (TrackModel &track : render_project.tracks) {
        for (ClipModel &clip : track.clips) {
            if (clip.kind == ClipKind::Audio && clip.active_length <= 0) {
                clip.active_length = seconds_to_samples(clip.duration, rate);
            }
        }
    }

    NwAudioEngine *engine = nw_audio_create_offline();
    if (!engine) {
        if (error) *error = "could not create offline mixdown engine";
        return false;
    }
    nw_audio_set_sample_rate(engine, static_cast<std::uint32_t>(rate));
    float prime[1] = {0.0f};
    nw_audio_render(engine, prime, prime, 0); /* apply the rate command */

    AudioBridge bridge(engine);
    std::string publish_error;
    if (!bridge.publish(render_project, &publish_error)) {
        if (error) {
            *error = publish_error.empty() ? "could not publish mixdown project"
                                           : publish_error;
        }
        nw_audio_destroy(engine);
        return false;
    }

    nw_audio_set_time(engine, 0.0);
    nw_audio_set_playing(engine, 1);
    nw_audio_render(engine, prime, prime, 0); /* apply transport commands */

    /* The soundfont LV2 plugin applies MIDI events at the start of each run()
     * block rather than at their sample offsets. 512-frame export blocks shift
     * short bass notes audibly; 256 matches the normal live JACK period. */
    constexpr std::uint32_t kRenderBlock = 256;
    std::vector<float> block_l(kRenderBlock, 0.0f);
    std::vector<float> block_r(kRenderBlock, 0.0f);
    for (std::int64_t done = 0; done < max_frame;) {
        const std::uint32_t frames = static_cast<std::uint32_t>(
            std::min<std::int64_t>(kRenderBlock, max_frame - done));
        nw_audio_render(engine, block_l.data(), block_r.data(), frames);
        for (std::uint32_t f = 0; f < frames; ++f) {
            const std::size_t out =
                static_cast<std::size_t>(done + static_cast<std::int64_t>(f)) * 2U;
            interleaved[out] = block_l[f];
            interleaved[out + 1U] = block_r[f];
        }
        done += frames;
    }

    bridge.unpublish();
    nw_audio_destroy(engine);

    std::string path = name_or_path;
    if (!ends_with(path, ".wav")) path += ".wav";
    /* Export PCM rather than 32-bit float: external converters such as the
     * flac CLI reject WAV format tag 3. The internal per-clip WAV files stay
     * float because Neowave reads them back itself. */
    return write_wav_pcm24(path, interleaved.data(), interleaved.size() / 2U,
                           2, rate, error);
}

} // namespace nw
