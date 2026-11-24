#include "io/project_io.h"

#include "core/json.h"
#include "io/wav.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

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

std::string project_label(const fs::path &folder) {
    std::string name = folder.filename().string();
    if (ends_with(name, ".nw")) name.resize(name.size() - 3);
    return name;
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

        out->push_back(std::move(fx));
    }
}

void load_clips(const JsonValue &array, ProjectModel *project, TrackModel *track,
                const fs::path &folder) {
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
        clip.wav_file = item.get_string("wav_file");

        if (!clip.wav_file.empty()) {
            WavBuffer wav;
            if (read_wav_file((folder / clip.wav_file).string(), &wav)) {
                clip.audio_sample_rate = wav.sample_rate;
                clip.audio_channels = wav.channels;

                if (clip.stereo && wav.channels >= 2) {
                    std::string split_error;
                    if (split_stereo(wav, &clip.audio_left, &clip.audio_right,
                                     &split_error)) {
                        generate_peaks(clip.audio_left, &clip.peaks);
                        generate_peaks(clip.audio_right, &clip.peaks_r);
                    }
                } else {
                    const std::size_t channels =
                        wav.channels > 0 ? static_cast<std::size_t>(wav.channels) : 1;
                    const std::size_t frames = wav.samples.size() / channels;
                    clip.audio_left.assign(wav.samples.begin(),
                                           wav.samples.begin() +
                                               static_cast<std::ptrdiff_t>(frames));
                    clip.audio_right.clear();
                    generate_peaks(clip.audio_left, &clip.peaks);
                }
            }
        }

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

JsonValue clip_to_json(const ClipModel &clip, double tempo) {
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

    result.set("kind", JsonValue::string("audio"));
    result.set("stereo", JsonValue::boolean(clip.stereo));
    result.set("wav_file", JsonValue::string(clip.wav_file));
    return result;
}

JsonValue track_to_json(const TrackModel &track, int idx, double tempo) {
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
        clips.push_back(clip_to_json(clip, tempo));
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

    JsonValue tracks = JsonValue::array();
    for (std::size_t i = 0; i < project.tracks.size(); ++i) {
        tracks.push_back(track_to_json(project.tracks[i], static_cast<int>(i),
                                       project.tempo));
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

bool write_clip_wav(const fs::path &folder, const ClipModel &clip,
                    const std::string &filename) {
    if (!clip.has_audio_data()) return true;

    std::vector<float> interleaved;
    int channels = 1;

    if (clip.stereo && !clip.audio_right.empty()) {
        const std::size_t frames = std::min(clip.audio_left.size(),
                                            clip.audio_right.size());
        interleaved.resize(frames * 2);
        for (std::size_t i = 0; i < frames; ++i) {
            interleaved[i * 2] = clip.audio_left[i];
            interleaved[i * 2 + 1] = clip.audio_right[i];
        }
        channels = 2;
    } else {
        interleaved = clip.audio_left;
    }

    return write_wav_float((folder / filename).string(), interleaved, channels,
                           DEFAULT_SAMPLE_RATE);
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
                load_clips(*clips, &result, track, folder);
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
                continue;
            }

            char filename[128];
            std::snprintf(filename, sizeof(filename), "rec_%ld_t%zu_c%zu.wav",
                          static_cast<long>(timestamp), t, c);
            clip.wav_file = filename;

            if (options.write_audio && !write_clip_wav(folder, clip, filename)) {
                if (error) *error = "could not write clip audio: " + std::string(filename);
                return false;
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
    const float master = project.master.volume;
    const float left_gain = project.master.pan > 0.0f
        ? 1.0f - project.master.pan : 1.0f;
    const float right_gain = project.master.pan < 0.0f
        ? 1.0f + project.master.pan : 1.0f;

    for (const TrackModel &track : project.tracks) {
        if (track.muted) continue;
        for (const ClipModel &clip : track.clips) {
            if (clip.kind != ClipKind::Audio || !clip.has_audio_data()) continue;
            const std::int64_t start = clip.start_samples(rate);
            const std::int64_t offset = seconds_to_samples(clip.offset, rate);
            std::int64_t length = clip.active_length;
            if (length <= 0) {
                length = seconds_to_samples(clip.duration, rate);
            }
            const float track_gain = track.volume;
            const float tl = track_gain * track.vol_l * master * left_gain;
            const float tr = track_gain * track.vol_r * master * right_gain;
            for (std::int64_t f = 0; f < length; ++f) {
                const std::int64_t timeline = start + f;
                if (timeline < 0 || timeline >= max_frame) continue;
                const std::int64_t source = offset + f;
                if (source < 0 ||
                    static_cast<std::size_t>(source) >= clip.audio_left.size()) {
                    continue;
                }
                const std::size_t index = static_cast<std::size_t>(source);
                const std::size_t out = static_cast<std::size_t>(timeline) * 2U;
                const float sample_l = clip.audio_left[index];
                const float sample_r =
                    clip.stereo && index < clip.audio_right.size()
                        ? clip.audio_right[index] : sample_l;
                interleaved[out] += sample_l * tl;
                interleaved[out + 1U] += sample_r * tr;
            }
        }
    }

    std::string path = name_or_path;
    if (!ends_with(path, ".wav")) path += ".wav";
    return write_wav_float(path, interleaved, 2, rate, error);
}

} // namespace nw
