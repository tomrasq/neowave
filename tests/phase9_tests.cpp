#include "audio/engine.h"
#include "audio/project_bridge.h"
#include "audio/protocol.h"
#include "core/json.h"
#include "editor/editor.h"
#include "editor/midi_editor.h"
#include "io/project_io.h"
#include "io/wav.h"
#include "model/project.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;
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
        if (!(std::fabs(a_ - e_) <= t_)) {                                          \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " ~= " + #expected +              \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

constexpr EditFlags kGeometryFlags = kEditStaticDirty | kEditPublishAudio;
constexpr EditFlags kStructuralFlags =
    kEditStaticDirty | kEditPublishAudio | kEditFlushVoices;
constexpr EditFlags kNoteEditFlags = kEditStaticDirty | kEditPublishAudio;

/* Matches the fixed scratch size in src/audio/engine.c. Keep in sync when
 * changing the engine; the test verifies absolute event frames across chunks. */
constexpr std::uint32_t kMaxRenderFrames = 8192u;

struct TempDir {
    fs::path path;

    TempDir() {
        path = fs::path("/tmp/opencode") /
               ("neowave-phase9-" + std::to_string(static_cast<long>(::getpid())));
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
        CHECK(!ec);
    }

    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }

    fs::path child(const std::string &name) const { return path / name; }
};

std::string old_projects_root() {
    const char *env = std::getenv("NW_OLD_PROJECTS");
    return env ? std::string(env) : std::string("/home/tomrasq/dev/neowave.old");
}

std::string old_project(const std::string &name) {
    return (fs::path(old_projects_root()) / name).string();
}

bool write_text_file(const fs::path &path, const std::string &text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file << text;
    return static_cast<bool>(file);
}

std::uintmax_t directory_size(const fs::path &path) {
    std::error_code ec;
    std::uintmax_t total = 0;
    for (const auto &entry : fs::directory_iterator(path, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        total += entry.file_size(ec);
    }
    return total;
}

bool near(double a, double b, double epsilon = 1e-9) {
    return std::fabs(a - b) <= epsilon;
}

std::string folder_of(const TempDir &temp, const std::string &name) {
    return temp.child(name + ".nw").string();
}

std::string json_of(const TempDir &temp, const std::string &name) {
    return temp.child(name + ".nw").string() + "/project.json";
}

SaveOptions fixed_save_options(bool write_audio) {
    SaveOptions options;
    options.timestamp = 1234567890;
    options.write_audio = write_audio;
    return options;
}

/* ------------------------------------------------------------------ *
 * Project snapshot used by the undo/redo regression test.
 * ------------------------------------------------------------------ */

struct NoteState {
    StableId id = kInvalidStableId;
    int start_tick = 0;
    int length_tick = 0;
    int pitch = 0;
    int velocity = 0;
};

struct ClipState {
    StableId id = kInvalidStableId;
    ClipKind kind = ClipKind::Audio;
    double start_time = 0.0;
    double offset = 0.0;
    double duration = 0.0;
    std::int64_t active_length = 0;
    int length_ticks = 0;
    std::vector<NoteState> notes;
};

struct TrackState {
    StableId id = kInvalidStableId;
    int idx = 0;
    std::string name;
    float volume = 1.0f;
    float pan = 0.0f;
    bool muted = false;
    bool solo = false;
    std::vector<ClipState> clips;
};

struct ProjectState {
    double tempo = 0.0;
    LoopRegion loop;
    float master_volume = 1.0f;
    float master_pan = 0.0f;
    std::vector<TrackState> tracks;
};

NoteState note_state(const MidiNote &note) {
    NoteState state;
    state.id = note.id;
    state.start_tick = note.start_tick;
    state.length_tick = note.length_tick;
    state.pitch = note.pitch;
    state.velocity = note.velocity;
    return state;
}

ClipState clip_state(const ClipModel &clip) {
    ClipState state;
    state.id = clip.id;
    state.kind = clip.kind;
    state.start_time = clip.start_time;
    state.offset = clip.offset;
    state.duration = clip.duration;
    state.active_length = clip.active_length;
    state.length_ticks = clip.length_ticks;
    for (const MidiNote &note : clip.notes) state.notes.push_back(note_state(note));
    return state;
}

ProjectState project_state(const ProjectModel &project) {
    ProjectState state;
    state.tempo = project.tempo;
    state.loop = project.loop;
    state.master_volume = project.master.volume;
    state.master_pan = project.master.pan;
    for (const TrackModel &track : project.tracks) {
        TrackState saved;
        saved.id = track.id;
        saved.idx = track.idx;
        saved.name = track.name;
        saved.volume = track.volume;
        saved.pan = track.pan;
        saved.muted = track.muted;
        saved.solo = track.solo;
        for (const ClipModel &clip : track.clips) saved.clips.push_back(clip_state(clip));
        state.tracks.push_back(std::move(saved));
    }
    return state;
}

bool same_state(const ProjectState &a, const ProjectState &b) {
    if (!near(a.tempo, b.tempo)) return false;
    if (a.loop.enabled != b.loop.enabled || !near(a.loop.left, b.loop.left) ||
        !near(a.loop.right, b.loop.right)) {
        return false;
    }
    if (!near(a.master_volume, b.master_volume) ||
        !near(a.master_pan, b.master_pan)) {
        return false;
    }
    if (a.tracks.size() != b.tracks.size()) return false;
    for (std::size_t t = 0; t < a.tracks.size(); ++t) {
        const TrackState &x = a.tracks[t];
        const TrackState &y = b.tracks[t];
        if (x.id != y.id || x.idx != y.idx || x.name != y.name ||
            !near(x.volume, y.volume) || !near(x.pan, y.pan) ||
            x.muted != y.muted || x.solo != y.solo ||
            x.clips.size() != y.clips.size()) {
            return false;
        }
        for (std::size_t c = 0; c < x.clips.size(); ++c) {
            const ClipState &p = x.clips[c];
            const ClipState &q = y.clips[c];
            if (p.id != q.id || p.kind != q.kind ||
                !near(p.start_time, q.start_time) || !near(p.offset, q.offset) ||
                !near(p.duration, q.duration) ||
                p.active_length != q.active_length ||
                p.length_ticks != q.length_ticks ||
                p.notes.size() != q.notes.size()) {
                return false;
            }
            for (std::size_t n = 0; n < p.notes.size(); ++n) {
                const NoteState &u = p.notes[n];
                const NoteState &v = q.notes[n];
                if (u.id != v.id || u.start_tick != v.start_tick ||
                    u.length_tick != v.length_tick || u.pitch != v.pitch ||
                    u.velocity != v.velocity) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool has_clip(const ProjectModel &project, StableId clip_id) {
    for (const TrackModel &track : project.tracks) {
        for (const ClipModel &clip : track.clips) {
            if (clip.id == clip_id) return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ *
 * 1. Project load/save round trips.
 * ------------------------------------------------------------------ */

ProjectModel make_roundtrip_project() {
    ProjectModel project;
    project.tempo = 120.0;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;
    project.loop.enabled = true;
    project.loop.left = 1.0;
    project.loop.right = 5.0;
    project.master.volume = 0.85f;
    /* Master pan is intentionally 0: the old v2 format does not serialize it. */

    FxEntry master_fx;
    master_fx.id = project.allocate_id();
    master_fx.plugin_uri = "urn:neowave:test:master";
    master_fx.enabled = true;
    master_fx.atom_path = "/srv/My IRs/master.wav";
    master_fx.ports.push_back(FxPort{"gain", 0.4});
    project.master.fx_chain.push_back(master_fx);

    TrackModel audio_track;
    audio_track.id = project.allocate_id();
    audio_track.idx = 0;
    audio_track.name = "DRUMS";
    audio_track.volume = 0.9f;
    audio_track.vol_l = 0.95f;
    audio_track.vol_r = 1.0f;
    audio_track.pan = -0.2f;
    audio_track.muted = false;
    audio_track.solo = true;
    audio_track.collapsed = true;
    audio_track.record_armed = true;
    audio_track.input_source_name = "system:capture_1";

    ClipModel audio;
    audio.id = project.allocate_id();
    audio.legacy_id = 0;
    audio.kind = ClipKind::Audio;
    audio.stereo = true;
    audio.start_time = 1.0;
    audio.offset = 0.25;
    audio.duration = 0.02;
    audio.active_length = 960;

    ClipSource audio_source;
    audio_source.wav_file = "roundtrip.wav";
    audio_source.stereo = true;
    audio_source.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    audio_source.audio_channels = 2;
    audio_source.audio_left.resize(960);
    audio_source.audio_right.resize(960);
    for (std::size_t i = 0; i < audio_source.audio_left.size(); ++i) {
        audio_source.audio_left[i] = static_cast<float>(i % 31) / 64.0f;
        audio_source.audio_right[i] = -audio_source.audio_left[i];
    }
    generate_peaks(audio_source.audio_left, &audio_source.peaks);
    generate_peaks(audio_source.audio_right, &audio_source.peaks_r);
    audio.source_id = project.add_clip_source(audio_source)->id;
    audio_track.clips.push_back(audio);

    FxEntry track_fx;
    track_fx.id = project.allocate_id();
    track_fx.plugin_uri = "urn:neowave:test:reverb";
    track_fx.enabled = true;
    track_fx.atom_path = "/srv/My IRs/room.wav";
    track_fx.ports.push_back(FxPort{"room_size", 0.6});
    track_fx.ports.push_back(FxPort{"damping", 0.25});
    audio_track.fx_chain.push_back(track_fx);
    project.tracks.push_back(audio_track);

    TrackModel midi_track;
    midi_track.id = project.allocate_id();
    midi_track.idx = 1;
    midi_track.name = "KEYS";
    midi_track.volume = 0.8f;

    ClipModel midi;
    midi.id = project.allocate_id();
    midi.legacy_id = 0;
    midi.kind = ClipKind::Midi;
    midi.start_time = 2.0;
    midi.offset = 0.0;
    midi.duration = 2.0;
    midi.active_length = seconds_to_samples(2.0, DEFAULT_SAMPLE_RATE);
    midi.length_ticks = seconds_to_ticks(2.0, project.tempo);

    MidiNote first;
    first.id = project.allocate_id();
    first.start_tick = 0;
    first.length_tick = 480;
    first.pitch = 60;
    first.velocity = 100;
    MidiNote second;
    second.id = project.allocate_id();
    second.start_tick = 960;
    second.length_tick = 240;
    second.pitch = 64;
    second.velocity = 77;
    midi.notes.push_back(first);
    midi.notes.push_back(second);
    midi_track.clips.push_back(midi);
    project.tracks.push_back(midi_track);

    return project;
}

bool same_fx(const FxEntry &a, const FxEntry &b) {
    if (a.plugin_uri != b.plugin_uri || a.enabled != b.enabled ||
        a.atom_path != b.atom_path || a.ports.size() != b.ports.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.ports.size(); ++i) {
        if (a.ports[i].symbol != b.ports[i].symbol ||
            !near(a.ports[i].value, b.ports[i].value, 1e-9)) {
            return false;
        }
    }
    return true;
}

void verify_round_trip(const ProjectModel &before, const ProjectModel &after,
                       bool compare_audio) {
    CHECK_EQ(after.tempo, before.tempo);
    CHECK_EQ(after.time_signature_numerator, before.time_signature_numerator);
    CHECK_EQ(after.time_signature_denominator, before.time_signature_denominator);
    CHECK_EQ(after.loop.enabled, before.loop.enabled);
    CHECK_NEAR(after.loop.left, before.loop.left, 1e-9);
    CHECK_NEAR(after.loop.right, before.loop.right, 1e-9);
    CHECK_NEAR(after.master.volume, before.master.volume, 1e-6);
    CHECK_EQ(after.master.fx_chain.size(), before.master.fx_chain.size());
    for (std::size_t i = 0; i < before.master.fx_chain.size() &&
                            i < after.master.fx_chain.size(); ++i) {
        CHECK(same_fx(before.master.fx_chain[i], after.master.fx_chain[i]));
    }

    CHECK_EQ(after.tracks.size(), before.tracks.size());
    for (std::size_t t = 0; t < before.tracks.size() && t < after.tracks.size();
         ++t) {
        const TrackModel &a = before.tracks[t];
        const TrackModel &b = after.tracks[t];
        /* Old fixtures can use sparse idx values; a save normalizes them. */
        if (compare_audio) CHECK_EQ(b.idx, a.idx);
        CHECK(b.name == a.name);
        CHECK_NEAR(b.volume, a.volume, 1e-6);
        CHECK_NEAR(b.vol_l, a.vol_l, 1e-6);
        CHECK_NEAR(b.vol_r, a.vol_r, 1e-6);
        CHECK_NEAR(b.pan, a.pan, 1e-6);
        CHECK_EQ(b.muted, a.muted);
        CHECK_EQ(b.solo, a.solo);
        CHECK_EQ(b.collapsed, a.collapsed);
        CHECK_EQ(b.record_armed, a.record_armed);
        CHECK(b.input_source_name == a.input_source_name);
        CHECK_EQ(b.fx_chain.size(), a.fx_chain.size());
        for (std::size_t i = 0; i < a.fx_chain.size() && i < b.fx_chain.size();
             ++i) {
            CHECK(same_fx(a.fx_chain[i], b.fx_chain[i]));
            CHECK(a.fx_chain[i].id != kInvalidStableId);
            CHECK(b.fx_chain[i].id != kInvalidStableId);
        }

        CHECK_EQ(b.clips.size(), a.clips.size());
        for (std::size_t c = 0; c < a.clips.size() && c < b.clips.size(); ++c) {
            const ClipModel &x = a.clips[c];
            const ClipModel &y = b.clips[c];
            CHECK_EQ(y.kind, x.kind);
            CHECK_NEAR(y.start_time, x.start_time, 1e-6);
            CHECK_NEAR(y.offset, x.offset, 1e-6);
            CHECK_NEAR(y.duration, x.duration, 1e-6);
            CHECK_EQ(y.active_length, x.active_length);
            if (x.kind == ClipKind::Midi) {
                CHECK_EQ(y.length_ticks, x.length_ticks);
            } else {
                CHECK_EQ(y.stereo, x.stereo);
                const ClipSource *source_x =
                    before.find_source_by_id(x.source_id);
                const ClipSource *source_y =
                    after.find_source_by_id(y.source_id);
                CHECK(source_x != nullptr);
                CHECK(source_y != nullptr);
                if (source_y) CHECK(!source_y->wav_file.empty());
                if (compare_audio && source_x && source_y) {
                    CHECK_EQ(source_y->frame_count(), source_x->frame_count());
                    CHECK_EQ(source_y->audio_sample_rate,
                             source_x->audio_sample_rate);
                    for (std::size_t i = 0;
                         i < source_x->audio_left.size() &&
                         i < source_y->audio_left.size(); ++i) {
                        CHECK_NEAR(source_y->audio_left[i],
                                   source_x->audio_left[i], 1e-6);
                    }
                    for (std::size_t i = 0;
                         i < source_x->audio_right.size() &&
                         i < source_y->audio_right.size(); ++i) {
                        CHECK_NEAR(source_y->audio_right[i],
                                   source_x->audio_right[i], 1e-6);
                    }
                }
            }
            CHECK_EQ(y.notes.size(), x.notes.size());
            for (std::size_t n = 0; n < x.notes.size() && n < y.notes.size();
                 ++n) {
                CHECK_EQ(y.notes[n].start_tick, x.notes[n].start_tick);
                CHECK_EQ(y.notes[n].length_tick, x.notes[n].length_tick);
                CHECK_EQ(y.notes[n].pitch, x.notes[n].pitch);
                CHECK_EQ(y.notes[n].velocity, x.notes[n].velocity);
                CHECK(y.notes[n].id != kInvalidStableId);
            }
        }
    }
}

void verify_ids(const ProjectModel &a, const ProjectModel &b) {
    CHECK_EQ(a.tracks.size(), b.tracks.size());
    for (std::size_t t = 0; t < a.tracks.size() && t < b.tracks.size(); ++t) {
        CHECK_EQ(a.tracks[t].id, b.tracks[t].id);
        CHECK_EQ(a.tracks[t].fx_chain.size(), b.tracks[t].fx_chain.size());
        for (std::size_t f = 0; f < a.tracks[t].fx_chain.size() &&
                                f < b.tracks[t].fx_chain.size(); ++f) {
            CHECK_EQ(a.tracks[t].fx_chain[f].id, b.tracks[t].fx_chain[f].id);
        }
        CHECK_EQ(a.tracks[t].clips.size(), b.tracks[t].clips.size());
        for (std::size_t c = 0; c < a.tracks[t].clips.size() &&
                                c < b.tracks[t].clips.size(); ++c) {
            CHECK_EQ(a.tracks[t].clips[c].id, b.tracks[t].clips[c].id);
            CHECK_EQ(a.tracks[t].clips[c].notes.size(),
                     b.tracks[t].clips[c].notes.size());
            for (std::size_t n = 0; n < a.tracks[t].clips[c].notes.size() &&
                                    n < b.tracks[t].clips[c].notes.size(); ++n) {
                CHECK_EQ(a.tracks[t].clips[c].notes[n].id,
                         b.tracks[t].clips[c].notes[n].id);
            }
        }
    }
    CHECK_EQ(a.master.fx_chain.size(), b.master.fx_chain.size());
    for (std::size_t f = 0; f < a.master.fx_chain.size() &&
                            f < b.master.fx_chain.size(); ++f) {
        CHECK_EQ(a.master.fx_chain[f].id, b.master.fx_chain[f].id);
    }
}

void check_ids_valid(const ProjectModel &project) {
    std::vector<StableId> ids;
    for (const TrackModel &track : project.tracks) {
        ids.push_back(track.id);
        for (const ClipModel &clip : track.clips) {
            ids.push_back(clip.id);
            for (const MidiNote &note : clip.notes) ids.push_back(note.id);
            for (const FxEntry &fx : track.fx_chain) ids.push_back(fx.id);
        }
    }
    for (const FxEntry &fx : project.master.fx_chain) ids.push_back(fx.id);
    CHECK(!ids.empty());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        CHECK(ids[i] != kInvalidStableId);
        for (std::size_t j = 0; j < i; ++j) CHECK(ids[j] != ids[i]);
    }
}

void run_roundtrip(const TempDir &temp, const std::string &name,
                   const ProjectModel &original, bool write_audio) {
    std::string error;
    const std::string folder = folder_of(temp, name + "-1");
    CHECK(save_project(original, folder, fixed_save_options(write_audio), &error));
    CHECK(error.empty());

    ProjectModel reloaded;
    CHECK(load_project(folder, &reloaded, &error));
    CHECK(error.empty());
    CHECK_EQ(reloaded.version, PROJECT_FORMAT_VERSION);
    check_ids_valid(reloaded);
    verify_round_trip(original, reloaded, write_audio);

    /* A second save/reload must reproduce every stable ID exactly. This also
     * covers old v1 fixtures whose sparse track indices change ID allocation
     * on the first import. */
    const std::string folder2 = folder_of(temp, name + "-2");
    CHECK(save_project(reloaded, folder2, fixed_save_options(write_audio), &error));
    ProjectModel reloaded2;
    CHECK(load_project(folder2, &reloaded2, &error));
    check_ids_valid(reloaded2);
    verify_round_trip(reloaded, reloaded2, write_audio);
    verify_ids(reloaded, reloaded2);
}

void test_project_roundtrip(TempDir &temp) {
    const ProjectModel synthetic = make_roundtrip_project();
    check_ids_valid(synthetic);
    run_roundtrip(temp, "synthetic", synthetic, true);

    const char *fixtures[] = {"midi-test.nw", "funk-110.nw", "better-days.nw"};
    /* Large legacy folders are skipped: loading them is already covered by
     * phase1-tests, and this suite stays deterministic and quick. Point
     * NW_OLD_PROJECTS at a trimmed copy to include them here. */
    constexpr std::uintmax_t kMaxFixtureBytes = 128u * 1024u * 1024u;
    bool any_loaded = false;
    for (const char *fixture : fixtures) {
        const fs::path path = old_project(fixture);
        std::error_code ec;
        if (!fs::exists(path, ec)) {
            std::cout << "phase9: fixture not found, skipping " << path << '\n';
            continue;
        }
        if (directory_size(path) > kMaxFixtureBytes) {
            std::cout << "phase9: fixture too large, skipping " << path << '\n';
            continue;
        }
        ProjectModel project;
        std::string error;
        CHECK(load_project(path.string(), &project, &error));
        CHECK(error.empty());
        check_ids_valid(project);
        any_loaded = true;
        const std::string name =
            std::string(fixture).substr(0, std::string(fixture).size() - 3);
        run_roundtrip(temp, name, project, false);
    }
    (void)any_loaded; // fixtures are optional; the synthetic project always runs
}

/* ------------------------------------------------------------------ *
 * 2. JSON v1/v2 compatibility.
 * ------------------------------------------------------------------ */

void test_json_v1_v2(TempDir &temp) {
    const std::string v1_json =
        R"json({"loop":{"enabled":true,"left":1.5,"right":3.0},)json"
        R"json("tracks":[{"idx":0,"name":"V1","volume":0.75,"pan":-0.25,)json"
        R"json("clips":[{"kind":"midi","start_time":0.0,"offset":0.0,)json"
        R"json("duration":2.0,"length_ticks":1920,)json"
        R"json("notes":[{"start":0,"length":480,"pitch":60,"velocity":0},)json"
        R"json({"start":960,"length":240,"pitch":64,"velocity":90}]}],)json"
        R"json("fx_chain":[]}]})json";

    const fs::path v1_folder = temp.child("v1.nw");
    CHECK(fs::create_directories(v1_folder));
    CHECK(write_text_file(v1_folder / "project.json", v1_json));

    ProjectModel v1;
    std::string error;
    CHECK(load_project(v1_folder.string(), &v1, &error));
    CHECK(error.empty());
    CHECK_EQ(v1.version, 1);
    CHECK_NEAR(v1.tempo, DEFAULT_TEMPO, 1e-9);
    CHECK_EQ(v1.time_signature_numerator, DEFAULT_TIME_SIGNATURE_NUMERATOR);
    CHECK_EQ(v1.time_signature_denominator, DEFAULT_TIME_SIGNATURE_DENOMINATOR);
    CHECK(v1.loop.enabled);
    CHECK_NEAR(v1.loop.left, 1.5, 1e-9);
    CHECK_NEAR(v1.loop.right, 3.0, 1e-9);
    CHECK_EQ(v1.tracks.size(), 1);
    CHECK_NEAR(v1.master.volume, 1.0f, 1e-6);
    if (!v1.tracks.empty()) {
        CHECK(v1.tracks[0].name == "V1");
        CHECK_NEAR(v1.tracks[0].volume, 0.75f, 1e-6);
        CHECK_EQ(v1.tracks[0].clips.size(), 1);
        if (!v1.tracks[0].clips.empty()) {
            const ClipModel &clip = v1.tracks[0].clips[0];
            CHECK_EQ(clip.kind, ClipKind::Midi);
            CHECK_EQ(clip.length_ticks, 1920);
            CHECK_EQ(clip.notes.size(), 2);
            if (clip.notes.size() == 2) {
                /* Velocity <= 0 in old files falls back to the default. */
                CHECK_EQ(clip.notes[0].velocity, 100);
                CHECK_EQ(clip.notes[1].velocity, 90);
                CHECK(clip.notes[0].id != clip.notes[1].id);
            }
        }
    }

    const std::string v1_saved = folder_of(temp, "v1-saved");
    CHECK(save_project(v1, v1_saved, fixed_save_options(false), &error));
    JsonValue saved_v1;
    CHECK(JsonValue::parse_file(json_of(temp, "v1-saved"), &saved_v1, &error));
    CHECK_EQ(saved_v1.get_int("version", -1), PROJECT_FORMAT_VERSION);
    ProjectModel v1_resaved;
    CHECK(load_project(v1_saved, &v1_resaved, &error));
    CHECK_EQ(v1_resaved.version, PROJECT_FORMAT_VERSION);

    const std::string v2_json =
        R"json({"version":2,"tempo":96,"time_signature_numerator":7,)json"
        R"json("time_signature_denominator":8,)json"
        R"json("loop":{"enabled":false,"left":0,"right":0},)json"
        R"json("tracks":[{"idx":0,"name":"V2","volume":1.0,"pan":0.0,)json"
        R"json("clips":[],"fx_chain":[)json"
        R"json({"plugin_uri":"urn:lv2:reverb","enabled":true,"ports":{)json"
        R"json("__ATOM_PATH__":"/srv/My IRs/room.wav","room_size":0.6,)json"
        R"json("damping":0.25}}]}],)json"
        R"json("master":{"volume":0.8,"fx_chain":[)json"
        R"json({"plugin_uri":"urn:lv2:master","enabled":false,"ports":{)json"
        R"json("__ATOM_PATH__":"/srv/Master IR.wav","gain":0.9}}]}})json";

    const fs::path v2_folder = temp.child("v2.nw");
    CHECK(fs::create_directories(v2_folder));
    CHECK(write_text_file(v2_folder / "project.json", v2_json));

    ProjectModel v2;
    error.clear();
    CHECK(load_project(v2_folder.string(), &v2, &error));
    CHECK(error.empty());
    CHECK_EQ(v2.version, 2);
    CHECK_NEAR(v2.tempo, 96.0, 1e-9);
    CHECK_EQ(v2.time_signature_numerator, 7);
    CHECK_EQ(v2.time_signature_denominator, 8);
    CHECK_EQ(v2.tracks.size(), 1);
    CHECK_NEAR(v2.master.volume, 0.8f, 1e-6);
    CHECK_EQ(v2.master.fx_chain.size(), 1);
    CHECK(v2.master.fx_chain[0].atom_path == "/srv/Master IR.wav");
    if (!v2.tracks.empty()) {
        CHECK_EQ(v2.tracks[0].fx_chain.size(), 1);
        if (!v2.tracks[0].fx_chain.empty()) {
            const FxEntry &fx = v2.tracks[0].fx_chain[0];
            CHECK(fx.plugin_uri == "urn:lv2:reverb");
            CHECK(fx.enabled);
            CHECK(fx.atom_path == "/srv/My IRs/room.wav");
            CHECK_EQ(fx.ports.size(), 2);
            bool have_size = false;
            bool have_damping = false;
            for (const FxPort &port : fx.ports) {
                if (port.symbol == "room_size") {
                    have_size = true;
                    CHECK_NEAR(port.value, 0.6, 1e-9);
                }
                if (port.symbol == "damping") {
                    have_damping = true;
                    CHECK_NEAR(port.value, 0.25, 1e-9);
                }
            }
            CHECK(have_size);
            CHECK(have_damping);
        }
    }

    const std::string v2_saved = folder_of(temp, "v2-saved");
    CHECK(save_project(v2, v2_saved, fixed_save_options(false), &error));
    JsonValue saved_v2;
    CHECK(JsonValue::parse_file(json_of(temp, "v2-saved"), &saved_v2, &error));
    CHECK_EQ(saved_v2.get_int("version", -1), PROJECT_FORMAT_VERSION);
    const JsonValue *tracks = saved_v2.find("tracks");
    CHECK(tracks && tracks->is_array());
    if (tracks && tracks->is_array() && !tracks->items().empty()) {
        const JsonValue *chain = tracks->items()[0].find("fx_chain");
        CHECK(chain && chain->is_array());
        if (chain && chain->is_array() && !chain->items().empty()) {
            const JsonValue *ports = chain->items()[0].find("ports");
            CHECK(ports != nullptr);
            if (ports) {
                CHECK(ports->get_string("__ATOM_PATH__") ==
                      uri_encode_path("/srv/My IRs/room.wav"));
                CHECK(ports->get_string("__ATOM_PATH__").find("%20") !=
                      std::string::npos);
            }
        }
    }
    ProjectModel v2_reloaded;
    CHECK(load_project(v2_saved, &v2_reloaded, &error));
    CHECK_EQ(v2_reloaded.version, PROJECT_FORMAT_VERSION);
    CHECK_EQ(v2_reloaded.tracks.size(), v2.tracks.size());
    if (!v2_reloaded.tracks.empty() && !v2_reloaded.tracks[0].fx_chain.empty()) {
        CHECK(v2_reloaded.tracks[0].fx_chain[0].atom_path ==
              "/srv/My IRs/room.wav");
    }

    const fs::path invalid = temp.child("invalid.nw");
    CHECK(fs::create_directories(invalid));
    CHECK(write_text_file(invalid / "project.json", "{\"version\":2,\"tracks\":[}"));
    ProjectModel rejected;
    error.clear();
    CHECK(!load_project(invalid.string(), &rejected, &error));
    CHECK(!error.empty());
    JsonValue broken;
    CHECK(!JsonValue::parse("{\"a\":", &broken, &error));
    CHECK(!error.empty());
    CHECK(!load_project(temp.child("missing.nw").string(), &rejected, &error));
}

/* ------------------------------------------------------------------ *
 * 3. WAV export correctness.
 * ------------------------------------------------------------------ */

void test_wav_export(TempDir &temp) {
    ProjectModel project;
    project.tempo = 120.0;
    project.master.volume = 0.75f;
    project.master.pan = 0.0f;

    const std::size_t kFramesA = 512;
    const std::size_t kFramesB = 256;
    const std::int64_t kStartB = 256;
    const std::int64_t kMutedStart = 1024;
    const std::int64_t kMutedFrames = 128;
    const std::size_t kTotalFrames =
        static_cast<std::size_t>(kMutedStart + kMutedFrames);

    TrackModel a;
    a.id = project.allocate_id();
    a.volume = 0.5f;
    a.vol_l = 1.0f;
    a.vol_r = 1.0f;
    ClipModel clip_a;
    clip_a.id = project.allocate_id();
    clip_a.kind = ClipKind::Audio;
    clip_a.stereo = true;
    clip_a.start_time = 0.0;
    clip_a.duration = static_cast<double>(kFramesA) / DEFAULT_SAMPLE_RATE;
    clip_a.active_length = static_cast<std::int64_t>(kFramesA);

    ClipSource source_a;
    source_a.wav_file = "export-a.wav";
    source_a.stereo = true;
    source_a.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    source_a.audio_channels = 2;
    source_a.audio_left.resize(kFramesA);
    source_a.audio_right.resize(kFramesA);
    for (std::size_t i = 0; i < kFramesA; ++i) {
        /* Values are exact binary fractions so the 32-bit float writer is
         * lossless; the tolerance only guards future writer changes. */
        source_a.audio_left[i] = static_cast<float>(i % 17) / 32.0f;
        source_a.audio_right[i] = -source_a.audio_left[i] * 0.5f;
    }
    generate_peaks(source_a.audio_left, &source_a.peaks);
    generate_peaks(source_a.audio_right, &source_a.peaks_r);
    clip_a.source_id = project.add_clip_source(source_a)->id;
    a.clips.push_back(clip_a);
    project.tracks.push_back(a);

    TrackModel b;
    b.id = project.allocate_id();
    b.volume = 1.0f;
    ClipModel clip_b;
    clip_b.id = project.allocate_id();
    clip_b.kind = ClipKind::Audio;
    clip_b.stereo = false;
    clip_b.start_time = static_cast<double>(kStartB) / DEFAULT_SAMPLE_RATE;
    clip_b.duration = static_cast<double>(kFramesB) / DEFAULT_SAMPLE_RATE;
    clip_b.active_length = static_cast<std::int64_t>(kFramesB);

    ClipSource source_b;
    source_b.wav_file = "export-b.wav";
    source_b.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    source_b.audio_channels = 1;
    source_b.audio_left.resize(kFramesB, 0.125f);
    generate_peaks(source_b.audio_left, &source_b.peaks);
    clip_b.source_id = project.add_clip_source(source_b)->id;
    b.clips.push_back(clip_b);
    project.tracks.push_back(b);

    TrackModel muted;
    muted.id = project.allocate_id();
    muted.muted = true;
    ClipModel clip_muted;
    clip_muted.id = project.allocate_id();
    clip_muted.kind = ClipKind::Audio;
    clip_muted.start_time =
        static_cast<double>(kMutedStart) / DEFAULT_SAMPLE_RATE;
    clip_muted.duration =
        static_cast<double>(kMutedFrames) / DEFAULT_SAMPLE_RATE;
    clip_muted.active_length = kMutedFrames;

    ClipSource source_muted;
    source_muted.wav_file = "export-muted.wav";
    source_muted.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    source_muted.audio_channels = 1;
    source_muted.audio_left.assign(static_cast<std::size_t>(kMutedFrames), 1.0f);
    generate_peaks(source_muted.audio_left, &source_muted.peaks);
    clip_muted.source_id = project.add_clip_source(source_muted)->id;
    muted.clips.push_back(clip_muted);
    project.tracks.push_back(muted);

    const fs::path wav_path = temp.child("mix.wav");
    std::string error;
    CHECK(export_mixdown(project, wav_path.string(), &error));
    CHECK(error.empty());
    CHECK(fs::exists(wav_path));

    char header[12] = {0};
    std::ifstream raw(wav_path, std::ios::binary);
    CHECK(raw.read(header, sizeof(header)).good());
    CHECK(std::string(header, 4) == "RIFF");
    CHECK(std::string(header + 8, 4) == "WAVE");

    WavBuffer wav;
    CHECK(read_wav_file(wav_path.string(), &wav, &error));
    CHECK(error.empty());
    CHECK_EQ(wav.channels, 2);
    CHECK_EQ(wav.sample_rate, DEFAULT_SAMPLE_RATE);
    CHECK_EQ(wav.bits_per_sample, 32);
    CHECK_EQ(wav.format_tag, 3);
    CHECK_EQ(wav.frame_count(), kTotalFrames);
    CHECK_EQ(wav.samples.size(), kTotalFrames * 2);

    const ClipSource *export_a = project.find_source_by_id(clip_a.source_id);
    const ClipSource *export_b = project.find_source_by_id(clip_b.source_id);
    CHECK(export_a != nullptr);
    CHECK(export_b != nullptr);
    if (export_a && export_b) {
        for (std::size_t frame = 0; frame < kTotalFrames; ++frame) {
            float expected_l = 0.0f;
            float expected_r = 0.0f;
            if (frame < kFramesA) {
                expected_l += export_a->audio_left[frame] * a.volume;
                expected_r += export_a->audio_right[frame] * a.volume;
            }
            if (frame >= static_cast<std::size_t>(kStartB) &&
                frame < static_cast<std::size_t>(kStartB + kFramesB)) {
                expected_l += export_b->audio_left[frame - kStartB] * b.volume;
                expected_r += export_b->audio_left[frame - kStartB] * b.volume;
            }
            expected_l *= project.master.volume;
            expected_r *= project.master.volume;
            CHECK_NEAR(wav.samples[frame * 2], expected_l, 1e-6);
            CHECK_NEAR(wav.samples[frame * 2 + 1], expected_r, 1e-6);
        }
    }

    ProjectModel empty;
    error.clear();
    CHECK(!export_mixdown(empty, temp.child("empty.wav").string(), &error));
    CHECK(!error.empty());
}

/* ------------------------------------------------------------------ *
 * 4. MIDI timing across render chunks and sample rates.
 * ------------------------------------------------------------------ */

struct CapturedEvent {
    std::uint32_t frame = 0;
    std::uint8_t status = 0;
    std::uint8_t pitch = 0;
    std::uint8_t velocity = 0;
};

struct MidiCapture {
    std::vector<CapturedEvent> events;
};

void capture_midi(void *user, std::uint32_t frame, std::uint8_t status,
                  std::uint8_t pitch, std::uint8_t velocity) {
    static_cast<MidiCapture *>(user)->events.push_back(
        {frame, status, pitch, velocity});
}

int count_status(const MidiCapture &capture, std::uint8_t status) {
    int count = 0;
    for (const CapturedEvent &event : capture.events) {
        if (event.status == status) ++count;
    }
    return count;
}

bool has_event(const MidiCapture &capture, std::uint8_t status,
               std::uint8_t pitch, std::uint32_t frame) {
    for (const CapturedEvent &event : capture.events) {
        if (event.status == status && event.pitch == pitch &&
            event.frame == frame) {
            return true;
        }
    }
    return false;
}

void run_midi_timing(std::uint32_t rate) {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    nw_audio_set_sample_rate(engine, rate);
    float warmup[8] = {0};
    nw_audio_render(engine, warmup, warmup, 8);
    CHECK_EQ(nw_audio_sample_rate(engine), rate);

    AudioBridge bridge(engine);
    ProjectModel project;
    project.tempo = 120.0;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;

    TrackModel track;
    track.id = project.allocate_id();
    ClipModel clip;
    clip.id = project.allocate_id();
    clip.kind = ClipKind::Midi;
    clip.start_time = 0.0;
    clip.duration = 2.0;
    clip.active_length = seconds_to_samples(2.0, static_cast<int>(rate));
    clip.length_ticks = seconds_to_ticks(2.0, project.tempo);
    const int ticks[] = {0, 240, 960, 1920};
    const int pitches[] = {60, 62, 64, 66};
    for (std::size_t i = 0; i < 4; ++i) {
        MidiNote note;
        note.id = project.allocate_id();
        note.start_tick = ticks[i];
        note.length_tick = 240;
        note.pitch = pitches[i];
        note.velocity = 100;
        clip.notes.push_back(note);
    }
    track.clips.push_back(clip);
    project.tracks.push_back(track);
    std::string error;
    CHECK(bridge.publish(project, &error));
    CHECK(error.empty());

    nw_audio_set_playing(engine, 1);
    nw_audio_render(engine, nullptr, nullptr, 0); // consume start panic

    MidiCapture capture;
    nw_audio_set_midi_sink(engine, capture_midi, &capture);

    /* Eight engine scratch chunks: event frames must remain absolute. */
    const std::uint32_t total = kMaxRenderFrames * 8u;
    std::vector<float> left(total, 0.0f);
    std::vector<float> right(total, 0.0f);
    nw_audio_render(engine, left.data(), right.data(), total);

    NwAudioSnapshot snapshot{};
    CHECK(nw_audio_snapshot(engine, &snapshot));
    CHECK_EQ(snapshot.transport_frame, total);
    CHECK_NEAR(nw_audio_time(engine),
               static_cast<double>(total) / static_cast<double>(rate), 1e-9);

    CHECK_EQ(count_status(capture, 0x90), 4);
    CHECK_EQ(count_status(capture, 0x80), 4);
    for (std::size_t i = 0; i < 4; ++i) {
        const std::uint32_t expected =
            static_cast<std::uint32_t>(ticks_to_samples(
                ticks[i], project.tempo, static_cast<int>(rate)));
        CHECK(has_event(capture, 0x90, static_cast<std::uint8_t>(pitches[i]),
                        expected));
        /* The core adds a rounded note length to the rounded note-on frame. */
        const std::uint32_t off_frame = static_cast<std::uint32_t>(
            ticks_to_samples(ticks[i], project.tempo, static_cast<int>(rate)) +
            ticks_to_samples(240, project.tempo, static_cast<int>(rate)));
        CHECK(has_event(capture, 0x80, static_cast<std::uint8_t>(pitches[i]),
                        off_frame));
    }
    CHECK(has_event(capture, 0x90, static_cast<std::uint8_t>(pitches[0]), 0));

    /* Explicit rate-specific values make the regression obvious in failures. */
    if (rate == 44100u) {
        CHECK(has_event(capture, 0x90, 62, 5513));
        CHECK(has_event(capture, 0x90, 64, 22050));
        CHECK(has_event(capture, 0x90, 66, 44100));
        CHECK(has_event(capture, 0x80, 60, 5513));
        CHECK(has_event(capture, 0x80, 62, 11026));
    } else {
        CHECK(has_event(capture, 0x90, 62, 6000));
        CHECK(has_event(capture, 0x90, 64, 24000));
        CHECK(has_event(capture, 0x90, 66, 48000));
        CHECK(has_event(capture, 0x80, 60, 6000));
        CHECK(has_event(capture, 0x80, 62, 12000));
    }

    nw_audio_set_midi_sink(engine, nullptr, nullptr);
    bridge.unpublish();
    nw_audio_destroy(engine);
}

void test_midi_timing() {
    run_midi_timing(44100u);
    run_midi_timing(48000u);
}

/* ------------------------------------------------------------------ *
 * 5. Undo/redo sequences.
 * ------------------------------------------------------------------ */

struct UndoFixture {
    ProjectModel project;
    Editor editor{&project};
    StableId track_a = kInvalidStableId;
    StableId track_b = kInvalidStableId;
    StableId clip_a = kInvalidStableId;
    StableId clip_b = kInvalidStableId;
    StableId clip_c = kInvalidStableId;

    UndoFixture() {
        project.tempo = 120.0;

        TrackModel a;
        a.id = project.allocate_id();
        a.name = "A";
        track_a = a.id;

        ClipModel first;
        first.id = project.allocate_id();
        first.kind = ClipKind::Audio;
        first.start_time = 1.0;
        first.duration = 4.0;
        first.offset = 0.0;
        first.active_length = seconds_to_samples(4.0, DEFAULT_SAMPLE_RATE);

        ClipSource source_a;
        source_a.wav_file = "undo-a.wav";
        source_a.audio_sample_rate = DEFAULT_SAMPLE_RATE;
        source_a.audio_channels = 1;
        source_a.audio_left.assign(static_cast<std::size_t>(first.active_length),
                                   0.1f);
        generate_peaks(source_a.audio_left, &source_a.peaks);
        first.source_id = project.add_clip_source(source_a)->id;
        clip_a = first.id;
        a.clips.push_back(first);

        ClipModel second;
        second.id = project.allocate_id();
        second.kind = ClipKind::Midi;
        second.start_time = 6.0;
        second.duration = 2.0;
        second.offset = 0.0;
        second.active_length = seconds_to_samples(2.0, DEFAULT_SAMPLE_RATE);
        second.length_ticks = seconds_to_ticks(2.0, project.tempo);
        MidiNote note;
        note.id = project.allocate_id();
        note.start_tick = 0;
        note.length_tick = 480;
        note.pitch = 60;
        note.velocity = 100;
        second.notes.push_back(note);
        clip_b = second.id;
        a.clips.push_back(second);
        project.tracks.push_back(a);

        TrackModel b;
        b.id = project.allocate_id();
        b.name = "B";
        track_b = b.id;
        ClipModel third;
        third.id = project.allocate_id();
        third.kind = ClipKind::Audio;
        third.start_time = 0.0;
        third.duration = 3.0;
        third.active_length = seconds_to_samples(3.0, DEFAULT_SAMPLE_RATE);

        ClipSource source_c;
        source_c.wav_file = "undo-c.wav";
        source_c.audio_sample_rate = DEFAULT_SAMPLE_RATE;
        source_c.audio_channels = 1;
        source_c.audio_left.assign(static_cast<std::size_t>(third.active_length),
                                   0.2f);
        generate_peaks(source_c.audio_left, &source_c.peaks);
        third.source_id = project.add_clip_source(source_c)->id;
        clip_c = third.id;
        b.clips.push_back(third);
        project.tracks.push_back(b);
    }
};

void check_editor_flags(EditFlags flags, EditFlags expected) {
    CHECK_EQ(flags, expected);
    CHECK((flags & kEditStaticDirty) != 0);
    CHECK((flags & kEditPublishAudio) != 0);
}

void test_editor_history() {
    UndoFixture f;
    std::vector<ProjectState> states;
    std::vector<EditFlags> flags;
    states.push_back(project_state(f.project));

    auto commit = [&](EditFlags result, EditFlags expected) {
        check_editor_flags(result, expected);
        flags.push_back(expected);
        states.push_back(project_state(f.project));
    };

    CHECK(f.editor.select_clip(f.track_a, f.clip_a, false));
    commit(f.editor.nudge_selected(0.6), kGeometryFlags);

    CHECK(f.editor.begin_clip_drag(f.track_a, f.clip_a, DragMode::Move, 1.6));
    CHECK_EQ(f.editor.drag_clip_to(3.35), kGeometryFlags);
    commit(f.editor.end_clip_drag(), kGeometryFlags);

    CHECK(f.editor.select_clip(f.track_a, f.clip_b, false));
    commit(f.editor.split_selected_at(7.0), kStructuralFlags);
    const StableId right_id = f.editor.selection().primary_clip_id;
    CHECK(right_id != f.clip_b);
    CHECK(has_clip(f.project, right_id));

    commit(f.editor.duplicate_selected(), kStructuralFlags);
    const StableId duplicate_id = f.editor.selection().primary_clip_id;
    CHECK(duplicate_id != right_id);
    CHECK(has_clip(f.project, duplicate_id));

    CHECK_EQ(f.editor.copy_selected(), kEditNone);
    CHECK(!f.editor.clipboard().empty());
    commit(f.editor.cut_selected(), kStructuralFlags);
    CHECK(!has_clip(f.project, duplicate_id));
    CHECK_EQ(f.editor.undo_depth(), 5);

    /* Interleave a short undo/redo excursion in the middle of the sequence. */
    CHECK(f.editor.undo() == kStructuralFlags);
    CHECK(same_state(project_state(f.project), states[4]));
    CHECK(f.editor.redo() == kStructuralFlags);
    CHECK(same_state(project_state(f.project), states[5]));

    commit(f.editor.paste(12.0), kStructuralFlags);
    const StableId pasted_id = f.editor.selection().primary_clip_id;
    CHECK(pasted_id != duplicate_id);
    CHECK(has_clip(f.project, pasted_id));

    commit(f.editor.delete_selected(), kStructuralFlags);
    CHECK(!has_clip(f.project, pasted_id));

    TrackMix mix = track_mix_of(f.project.tracks[0]);
    mix.volume = 0.6f;
    mix.pan = 0.2f;
    mix.muted = true;
    commit(f.editor.set_track_mix(f.track_a, mix), kGeometryFlags);

    MasterMix master = master_mix_of(f.project.master);
    master.volume = 0.8f;
    master.pan = -0.1f;
    commit(f.editor.set_master_mix(master), kGeometryFlags);

    LoopRegion loop;
    loop.enabled = true;
    loop.left = 1.0;
    loop.right = 5.0;
    commit(f.editor.set_loop(loop), kGeometryFlags);
    commit(f.editor.set_tempo(140.0), kGeometryFlags);

    TrackModel extra;
    extra.id = f.project.allocate_id();
    extra.name = "EXTRA";
    commit(f.editor.add_track(extra), kStructuralFlags);
    commit(f.editor.remove_track(extra.id), kStructuralFlags);

    CHECK(f.editor.select_clip(f.track_a, f.clip_a, false));
    commit(f.editor.nudge_selected(0.25), kGeometryFlags);

    const std::size_t count = flags.size();
    CHECK_EQ(count, 14);
    for (std::size_t i = count; i > 0; --i) {
        CHECK_EQ(f.editor.undo(), flags[i - 1]);
        CHECK(same_state(project_state(f.project), states[i - 1]));
    }
    CHECK(!f.editor.can_undo());
    CHECK(same_state(project_state(f.project), states[0]));
    CHECK(has_clip(f.project, f.clip_a));
    CHECK(has_clip(f.project, f.clip_b));
    CHECK(has_clip(f.project, f.clip_c));
    CHECK(!has_clip(f.project, right_id));
    CHECK(!has_clip(f.project, duplicate_id));
    CHECK(!has_clip(f.project, pasted_id));

    for (std::size_t i = 1; i <= count; ++i) {
        CHECK_EQ(f.editor.redo(), flags[i - 1]);
        CHECK(same_state(project_state(f.project), states[i]));
    }
    CHECK(!f.editor.can_redo());
    CHECK(has_clip(f.project, right_id));
    /* Both transient IDs were removed by cut/delete in the committed state. */
    CHECK(!has_clip(f.project, duplicate_id));
    CHECK(!has_clip(f.project, pasted_id));

    CHECK(f.editor.undo() != kEditNone);
    CHECK(f.editor.can_redo());
    const ProjectState before_new_edit = project_state(f.project);
    CHECK(f.editor.select_clip(f.track_a, f.clip_a, false));
    const EditFlags new_flags = f.editor.nudge_selected(0.5);
    check_editor_flags(new_flags, kGeometryFlags);
    CHECK(!f.editor.can_redo());
    CHECK_EQ(f.editor.undo_depth(), count);
    CHECK(!same_state(before_new_edit, project_state(f.project)));
}

void test_midi_editor_history() {
    ProjectModel project;
    project.tempo = 120.0;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;

    TrackModel track;
    track.id = project.allocate_id();
    track.name = "KEYS";

    ClipModel clip;
    clip.id = project.allocate_id();
    clip.kind = ClipKind::Midi;
    clip.start_time = 0.0;
    clip.duration = 4.0;
    clip.active_length = seconds_to_samples(4.0, DEFAULT_SAMPLE_RATE);
    clip.length_ticks = seconds_to_ticks(4.0, project.tempo);

    const int starts[] = {0, 480, 960};
    const int pitches[] = {60, 64, 67};
    std::vector<StableId> original_ids;
    for (std::size_t i = 0; i < 3; ++i) {
        MidiNote note;
        note.id = project.allocate_id();
        note.start_tick = starts[i];
        note.length_tick = 240;
        note.pitch = pitches[i];
        note.velocity = 100;
        original_ids.push_back(note.id);
        clip.notes.push_back(note);
    }
    track.clips.push_back(clip);
    project.tracks.push_back(track);

    Editor arrangement_editor(&project);
    MidiEditor editor(&project);
    CHECK(editor.open(track.id, clip.id));
    editor.layout(1680, 940);

    editor.set_tool(MidiTool::Pencil);
    MidiInputResult input =
        editor.mouse_down(editor.x_of_tick(720), editor.y_of_pitch(62));
    check_editor_flags(input.flags, kNoteEditFlags);
    editor.mouse_up(editor.x_of_tick(720), editor.y_of_pitch(62));
    CHECK_EQ(editor.selection().size(), 1);
    const StableId new_id = editor.selection().front();
    CHECK(new_id != kInvalidStableId);
    const MidiNote *added = editor.note_by_id(new_id);
    CHECK(added != nullptr);
    if (added) {
        CHECK_EQ(added->start_tick, 720);
        CHECK_EQ(added->pitch, 62);
    }

    editor.set_tool(MidiTool::Select);
    added = editor.note_by_id(new_id);
    CHECK(added != nullptr);
    const float y = editor.y_of_pitch(62) + 8.0f;
    editor.mouse_down(editor.x_of_tick(added->start_tick) + 8.0f, y);
    const MidiInputResult move = editor.mouse_move(
        editor.x_of_tick(added->start_tick + 480) + 8.0f, y);
    check_editor_flags(move.flags, kNoteEditFlags);
    editor.mouse_up(editor.x_of_tick(added->start_tick + 480) + 8.0f, y);
    CHECK(editor.note_by_id(new_id) != nullptr);
    CHECK_EQ(editor.note_by_id(new_id)->start_tick, 1200);

    editor.set_velocity_text("88");
    CHECK_EQ(editor.commit_velocity(), kNoteEditFlags);
    CHECK(editor.note_by_id(new_id) != nullptr);
    CHECK_EQ(editor.note_by_id(new_id)->velocity, 88);

    CHECK_EQ(editor.copy_selection(), kEditNone);
    CHECK_EQ(editor.delete_selection(), kNoteEditFlags);
    CHECK(editor.note_by_id(new_id) == nullptr);
    CHECK(editor.can_undo());
    CHECK(!arrangement_editor.can_undo());

    CHECK_EQ(editor.undo(), kNoteEditFlags);
    CHECK(editor.note_by_id(new_id) != nullptr);
    CHECK_EQ(editor.note_by_id(new_id)->start_tick, 1200);
    CHECK_EQ(editor.note_by_id(new_id)->velocity, 88);
    CHECK(editor.can_redo());

    CHECK_EQ(editor.redo(), kNoteEditFlags);
    CHECK(editor.note_by_id(new_id) == nullptr);
    CHECK_EQ(editor.undo(), kNoteEditFlags);
    CHECK(editor.note_by_id(new_id) != nullptr);
    CHECK(editor.can_redo());

    editor.set_tool(MidiTool::Pencil);
    input = editor.mouse_down(editor.x_of_tick(1440), editor.y_of_pitch(69));
    check_editor_flags(input.flags, kNoteEditFlags);
    editor.mouse_up(editor.x_of_tick(1440), editor.y_of_pitch(69));
    CHECK(!editor.can_redo());
    CHECK(editor.note_by_id(new_id) != nullptr);
    for (const StableId id : original_ids) {
        CHECK(editor.note_by_id(id) != nullptr);
    }
    CHECK(!arrangement_editor.can_undo());
    editor.close();
}

void test_audio_recording_capture() {
    NwAudioEngine *engine = nw_audio_create_offline();
    CHECK(engine != nullptr);
    if (!engine) return;

    nw_audio_set_sample_rate(engine, 48000);
    float warmup[8] = {0};
    nw_audio_render(engine, warmup, warmup, 8);

    AudioBridge bridge(engine);
    ProjectModel project;
    project.tempo = 120.0;
    project.time_signature_numerator = 4;
    project.time_signature_denominator = 4;

    constexpr std::size_t kFrames = 4096;
    TrackModel source_track;
    source_track.id = project.allocate_id();
    ClipModel source_clip;
    source_clip.id = project.allocate_id();
    source_clip.kind = ClipKind::Audio;
    source_clip.start_time = 0.0;
    source_clip.duration = static_cast<double>(kFrames) / 48000.0;
    source_clip.active_length = static_cast<std::int64_t>(kFrames);

    ClipSource source_data;
    source_data.wav_file = "recording-source.wav";
    source_data.audio_sample_rate = 48000;
    source_data.audio_channels = 1;
    source_data.audio_left.resize(kFrames);
    for (std::size_t i = 0; i < kFrames; ++i) {
        source_data.audio_left[i] =
            0.25f * std::sin(2.0 * 3.141592653589793 * 220.0 *
                             static_cast<double>(i) / 48000.0);
    }
    generate_peaks(source_data.audio_left, &source_data.peaks);
    source_clip.source_id = project.add_clip_source(source_data)->id;
    source_track.clips.push_back(source_clip);
    project.tracks.push_back(source_track);

    TrackModel record_track;
    record_track.id = project.allocate_id();
    record_track.record_armed = true;
    project.tracks.push_back(record_track);

    std::string error;
    CHECK(bridge.publish(project, &error));
    CHECK(error.empty());

    const uint64_t ids[] = {record_track.id};
    CHECK(nw_audio_prepare_capture(engine, ids, 1));
    nw_audio_set_recording(engine, 1);
    nw_audio_render(engine, nullptr, nullptr, 0);
    CHECK(nw_audio_recording(engine));
    nw_audio_set_playing(engine, 1);
    nw_audio_render(engine, nullptr, nullptr, 0);

    std::vector<float> rendered_l(kFrames, 0.0f);
    std::vector<float> rendered_r(kFrames, 0.0f);
    nw_audio_render(engine, rendered_l.data(), rendered_r.data(),
                    static_cast<std::uint32_t>(kFrames));

    std::vector<float> captured_l(kFrames, 0.0f);
    std::vector<float> captured_r(kFrames, 0.0f);
    const std::uint32_t captured = nw_audio_read_capture(
        engine, record_track.id, captured_l.data(), captured_r.data(),
        static_cast<std::uint32_t>(kFrames));
    CHECK_EQ(captured, kFrames);
    CHECK_NEAR(captured_l[128], rendered_l[128], 1e-6);
    CHECK_NEAR(captured_r[128], rendered_r[128], 1e-6);
    CHECK(captured_l[128] != 0.0f);

    nw_audio_set_recording(engine, 0);
    nw_audio_render(engine, nullptr, nullptr, 0);
    CHECK(!nw_audio_recording(engine));

    bridge.unpublish();
    nw_audio_destroy(engine);
}

} // namespace

int main() {
    TempDir temp;
    test_project_roundtrip(temp);
    test_json_v1_v2(temp);
    test_wav_export(temp);
    test_midi_timing();
    test_audio_recording_capture();
    test_editor_history();
    test_midi_editor_history();

    std::cout << "phase9: " << g_checks << " checks, " << g_failures
              << " failures\n";
    return g_failures == 0 ? 0 : 1;
}
