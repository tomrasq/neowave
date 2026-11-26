#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <GL/gl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "audio/click_samples.h"
#include "audio/engine.h"
#include "audio/fx_runtime.h"
#include "audio/project_bridge.h"
#include "core/perf.h"
#include "editor/editor.h"
#include "editor/midi_editor.h"
#include "io/project_io.h"
#include "io/wav.h"
#include "model/arrangement.h"
#include "model/project.h"
#include "render/assets.h"
#include "render/fbo_cache.h"
#include "render/renderer.h"
#include "ui/fx_grid.h"
#include "ui/layout.h"
#include "ui/overlay.h"
#include "ui/theme.h"
#include "ui/ui.h"

namespace {

using namespace nw;

namespace fs = std::filesystem;

bool has_suffix(const std::string &value, const std::string &suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/* Same fixed-rate easing as the legacy smooth scrollers: wheel input moves a
 * target and the visible offset closes 25% of the gap each frame. */
float ease_scroll_value(float value, float target) {
    const float delta = target - value;
    if (std::fabs(delta) < 0.05f) return target;
    return value + delta * 0.25f;
}

enum class ProjectPopupMode {
    None,
    Save,
    Open,
    Export,
};

struct FxScalePointDesc {
    float value = 0.0f;
    std::string label;
};

struct FxControlDesc {
    std::string symbol;
    std::string name;
    float min_value = 0.0f;
    float max_value = 1.0f;
    float default_value = 0.0f;
    bool trigger = false;
    bool toggled = false;
    bool logarithmic = false;
    float step_value = 0.0f;
    std::vector<FxScalePointDesc> scale_points;
};

struct FxPluginDesc {
    std::string uri;
    std::string name;
    std::string author;
    bool has_audio_output = false;
    bool handles_midi = false;
    bool accepts_path = false;
    std::vector<FxControlDesc> controls;
};

struct FileEntry {
    std::string name;
    std::string path;
    bool is_dir = false;
};

struct FileBrowserState {
    bool open = false;
    std::string path;
    std::string typed_path;
    std::vector<FileEntry> entries;
    std::string selected;
    std::string status;
    double last_click_time = 0.0;
    std::string last_click_path;
    bool focus_path_pending = false;
    bool chooser = false;
    bool chooser_master = false;
    StableId chooser_track = kInvalidStableId;
    int chooser_fx_index = -1;
};

struct FxUiState {
    bool open = false;
    bool master = false;
    StableId track = kInvalidStableId;
    /* FX panels scroll their contents in pixels, not widget rows. */
    float param_scroll_px = 0.0f;
    float plugin_scroll_px = 0.0f;
    /* Wheel targets; the visible offsets above ease toward these values. */
    float param_scroll_target_px = 0.0f;
    float plugin_scroll_target_px = 0.0f;
};

struct RecordingClipRef {
    StableId track_id = kInvalidStableId;
    StableId clip_id = kInvalidStableId;
    uint32_t sample_rate = 0;
};

struct MidiUiState {
    StableId context_track_id = kInvalidStableId;
    StableId context_clip_id = kInvalidStableId;
    double context_time = 0.0;
    float context_x = 0.0f;
    float context_y = 0.0f;
    double last_click_time = -1.0;
    StableId last_click_track_id = kInvalidStableId;
    StableId last_click_clip_id = kInvalidStableId;
    std::string velocity_buffer = "100";
    bool velocity_focused = false;
    bool input_blocked_until_release = false;
    double preview_seek_until = 0.0;
    int last_preview_seek_tick = -1;
};

struct App {
    GLFWwindow *window = nullptr;
    NwAudioEngine *audio = nullptr;
    ProjectModel project;
    std::unique_ptr<Editor> editor;
    std::unique_ptr<MidiEditor> midi;
    std::unique_ptr<AudioBridge> bridge;

    Renderer renderer;
    FboCache fbo;
    Arrangement arrangement;
    Layout layout{};
    OverlayState overlay;
    UI ui;

    int fb_width = 0;
    int fb_height = 0;
    double last_time = 0.0;
    unsigned long frame = 0;
    bool prev_mouse_down = false;
    bool ui_click_consumed = false;
    bool static_dirty = true;

    /* Display clock: extrapolate between audio snapshot publications so the
     * needle moves on the UI's wall clock instead of stepping per JACK block. */
    NwAudioSnapshot clock_snapshot{};
    bool clock_primed = false;
    bool clock_playing = false;
    double clock_base_time = 0.0;
    double clock_base_wall = 0.0;
    double display_time = 0.0;
    /* Set when the audio clock jumps back to the loop point; the frame loop
     * uses it to bring the arrangement back into view. */
    bool loop_wrap_pending = false;
    std::vector<std::pair<float, float>> test_clicks;
    bool recording = false;
    std::vector<RecordingClipRef> recording_clips;
    std::vector<float> record_scratch_l;
    std::vector<float> record_scratch_r;
    double last_record_publish = 0.0;
    double last_input_refresh = 0.0;
    bool ruler_scrubbing = false;
    bool rubber_band_pressed = false;
    bool rubber_band_dragging = false;
    bool rubber_additive = false;
    float rubber_start_x = 0.0f;
    float rubber_start_y = 0.0f;
    float rubber_end_x = 0.0f;
    float rubber_end_y = 0.0f;

    int loop_drag_marker = 0;
    LoopRegion loop_drag_original{};
    LoopRegion loop_drag_preview{};

    ProjectPopupMode project_popup = ProjectPopupMode::None;
    std::string project_popup_buffer;
    bool project_popup_focus_pending = false;
    std::vector<RecentProject> recents;
    FileBrowserState files;
    FxUiState fx;
    MidiUiState midi_ui;
    std::vector<FxPluginDesc> plugins;
    bool metronome = true;
    std::string tempo_text;
    bool tempo_editing = false;
    bool tempo_was_focused = false;
    uint32_t metronome_sample_rate = 0;
    std::string status;
    double status_until = 0.0;
    StableId delete_track_id = kInvalidStableId;
};

struct ClipHit {
    StableId track_id = kInvalidStableId;
    StableId clip_id = kInvalidStableId;
    DragMode mode = DragMode::None;

    bool valid() const { return track_id != kInvalidStableId &&
                                clip_id != kInvalidStableId; }
};

ClipModel make_tone_clip(ProjectModel *project, double start, double duration,
                         double frequency) {
    ClipSource source;
    source.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    source.audio_channels = 1;
    source.audio_left.resize(static_cast<std::size_t>(
        seconds_to_samples(duration, DEFAULT_SAMPLE_RATE)));

    for (std::size_t i = 0; i < source.audio_left.size(); ++i) {
        const double phase =
            2.0 * 3.141592653589793 * frequency *
            static_cast<double>(i) / static_cast<double>(DEFAULT_SAMPLE_RATE);
        source.audio_left[i] = static_cast<float>(0.16 * std::sin(phase));
    }
    generate_peaks(source.audio_left, &source.peaks);

    ClipModel clip;
    clip.id = project->allocate_id();
    clip.kind = ClipKind::Audio;
    clip.start_time = start;
    clip.offset = 0.0;
    clip.duration = duration;
    clip.active_length = static_cast<std::int64_t>(source.audio_left.size());
    clip.source_id = project->add_clip_source(source)->id;
    return clip;
}

ClipModel make_demo_midi_clip(ProjectModel *project, double start,
                              double duration) {
    ClipModel clip;
    clip.id = project->allocate_id();
    clip.kind = ClipKind::Midi;
    clip.start_time = start;
    clip.offset = 0.0;
    clip.duration = duration;
    clip.active_length = seconds_to_samples(duration, DEFAULT_SAMPLE_RATE);
    clip.length_ticks = seconds_to_ticks(duration, project->tempo);

    const int pitches[] = {60, 64, 67, 64};
    for (int i = 0; i < 4; ++i) {
        MidiNote note;
        note.id = project->allocate_id();
        note.start_tick = i * (NW_MIDI_PPQ / 2);
        note.length_tick = NW_MIDI_PPQ / 2 - 60;
        note.pitch = pitches[i];
        note.velocity = 90 + i;
        clip.notes.push_back(note);
    }
    return clip;
}

ProjectModel make_empty_project() {
    return ProjectModel{};
}

void populate_demo_project(ProjectModel &project) {
    if (!project.tracks.empty()) return;
    project.loop.enabled = true;
    project.loop.left = 0.0;
    project.loop.right = 8.0;

    const char *names[] = {"DRUMS", "BASS", "KEYS", "LEAD"};
    const double frequencies[] = {110.0, 165.0, 330.0, 523.25};
    for (int t = 0; t < 4; ++t) {
        TrackModel track;
        track.id = project.allocate_id();
        track.name = names[t];
        track.idx = t;

        track.clips.push_back(make_tone_clip(&project, 0.0, 3.8, frequencies[t]));
        track.clips.push_back(make_tone_clip(&project, 4.0, 3.8,
                                             frequencies[t] * 1.5));
        if (t == 2) {
            track.clips.push_back(make_demo_midi_clip(&project, 8.0, 4.0));
        }
        project.tracks.push_back(track);
    }
}

App *app_from_window(GLFWwindow *window) {
    return static_cast<App *>(glfwGetWindowUserPointer(window));
}

void error_callback(int error, const char *description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
}

void publish_project(App &app);
void close_midi_editor(App &app);

void apply_edit_flags(App &app, EditFlags flags) {
    if (flags == kEditNone) return;
    if (flags & kEditStaticDirty) app.static_dirty = true;
    if (flags & kEditPublishAudio) {
        std::string error;
        if (!app.bridge || !app.bridge->publish(app.project, &error)) {
            std::fprintf(stderr, "Could not republish audio snapshot: %s\n",
                         error.c_str());
        }
    }
    if (flags & kEditFlushVoices) nw_audio_flush_voices(app.audio);
}

void cancel_active_gestures(App &app) {
    if (app.editor && app.editor->dragging()) {
        app.editor->cancel_clip_drag();
        app.static_dirty = true;
    }
    if (app.loop_drag_marker != 0) {
        app.project.loop = app.loop_drag_original;
        app.loop_drag_marker = 0;
        publish_project(app);
    }
    app.rubber_band_pressed = false;
    app.rubber_band_dragging = false;
    app.ruler_scrubbing = false;
    app.overlay.selecting = false;
}

bool point_in(const Rect &r, float x, float y) {
    return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

float clampf(float value, float low, float high) {
    return std::max(low, std::min(high, value));
}

/* The audio engine publishes a snapshot once per render period. Extrapolating
 * from that snapshot on the UI's wall clock removes the visible stepping that
 * made the needle feel slow, without adding easing or touching the audio thread.
 * Large disagreements are treated as seeks, loop wraps, or stalls and snap. */
double display_time_from_snapshot(App &app, const NwAudioSnapshot &snapshot,
                                  double now) {
    const bool playing = snapshot.playing;
    const bool was_playing = app.clock_playing;
    const bool changed = !app.clock_primed ||
                         playing != app.clock_playing ||
                         snapshot.generation != app.clock_snapshot.generation ||
                         snapshot.transport_frame != app.clock_snapshot.transport_frame;

    if (changed) {
        double predicted = app.clock_base_time;
        if (app.clock_primed && was_playing) {
            predicted += now - app.clock_base_wall;
        }
        if (predicted < 0.0) predicted = 0.0;

        const double observed = snapshot.transport_time;
        const bool large_jump = std::fabs(observed - predicted) > 0.25;
        const bool out_of_sync = observed < predicted - 0.02 ||
                                 observed > predicted + 0.02;
        /* A backward jump that lands on the loop start is a real wrap, not a
         * ruler seek. Queue a view reset so the needle stays on screen. */
        if (app.clock_primed && was_playing && playing &&
            observed < predicted - 0.05 && app.project.loop.enabled &&
            std::fabs(observed - app.project.loop.left) <= 0.25) {
            app.loop_wrap_pending = true;
        }
        if (!app.clock_primed || playing != was_playing || large_jump ||
            out_of_sync || !playing) {
            app.clock_base_time = observed;
            app.clock_base_wall = now;
        }
        app.clock_snapshot = snapshot;
        app.clock_primed = true;
        app.clock_playing = playing;
    }

    double result = app.clock_base_time;
    if (playing) result += now - app.clock_base_wall;
    result = std::max(0.0, result);
    app.display_time = result;
    return result;
}

/* Page the timeline instead of nudging it every frame: one scroll event moves
 * the needle from the 95% edge back to 70%, mirroring the legacy behaviour
 * while keeping the cached static FBO valid for many frames at a time. */
void autoscroll_to_playhead(App &app, double display_time) {
    const Rect &a = app.layout.arrange;
    const float ppb = app.arrangement.pixels_per_beat();
    const float visible = app.arrangement.visible_beats(static_cast<int>(a.w));
    if (ppb <= 0.0f || visible <= 0.0f || a.w <= 0.0f) return;

    const float beat = static_cast<float>(app.arrangement.beat_from_time(display_time));
    const float needle_x = a.x + (beat - app.arrangement.scroll_beats()) * ppb;
    if (needle_x <= a.x + a.w * 0.95f) return;

    const float target = beat - visible * 0.70f;
    if (target <= app.arrangement.scroll_beats()) return;
    app.arrangement.set_scroll_beats(target);
    app.arrangement.clamp_scroll(static_cast<int>(a.w), a.h);
    app.static_dirty = true;
}

constexpr float kMinVolumeDb = -60.0f;
constexpr float kMaxVolumeDb = 6.0f;

float gain_to_db(float gain) {
    if (!(gain > 0.0f)) return kMinVolumeDb;
    const float db = 20.0f * std::log10(gain);
    return clampf(db, kMinVolumeDb, kMaxVolumeDb);
}

float db_to_gain(float db) {
    if (db <= kMinVolumeDb) return 0.0f;
    return std::pow(10.0f, clampf(db, kMinVolumeDb, kMaxVolumeDb) / 20.0f);
}

TrackModel *find_track_model(App &app, StableId track_id) {
    for (TrackModel &track : app.project.tracks) {
        if (track.id == track_id) return &track;
    }
    return nullptr;
}

void publish_project(App &app) {
    std::string error;
    if (app.bridge && !app.bridge->publish(app.project, &error)) {
        std::fprintf(stderr, "Could not publish audio snapshot: %s\n",
                     error.c_str());
    }
    app.static_dirty = true;
}

void publish_fx_edit(App &app) {
    app.project.has_unsaved_changes = true;
    publish_project(app);
}

void set_status(App &app, const std::string &message) {
    app.status = message;
    app.status_until = glfwGetTime() + 4.0;
}

std::string format_tempo(double tempo) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.3f", tempo);
    return buffer;
}

void sync_metronome_samples(App &app) {
    const uint32_t rate = nw_audio_sample_rate(app.audio);
    if (rate == 0 || rate == app.metronome_sample_rate) return;

    std::vector<float> tick;
    std::vector<float> tock;
    std::string error;
    if (!load_metronome_click(asset_path("tick.wav"), rate, &tick, &error) ||
        !load_metronome_click(asset_path("tock.wav"), rate, &tock, &error)) {
        return;
    }
    if (!nw_audio_set_metronome_samples(app.audio, tick.data(),
                                        static_cast<uint32_t>(tick.size()),
                                        tock.data(),
                                        static_cast<uint32_t>(tock.size()),
                                        rate)) {
        return;
    }
    app.metronome_sample_rate = rate;
}

bool frame_mouse_position(GLFWwindow *window, const App &app, float *out_x,
                          float *out_y) {
    if (!window || !out_x || !out_y) return false;
    int window_width = 0;
    int window_height = 0;
    glfwGetWindowSize(window, &window_width, &window_height);
    double mouse_x = 0.0;
    double mouse_y = 0.0;
    glfwGetCursorPos(window, &mouse_x, &mouse_y);
    const float sx = window_width > 0
        ? static_cast<float>(app.fb_width) / static_cast<float>(window_width)
        : 1.0f;
    const float sy = window_height > 0
        ? static_cast<float>(app.fb_height) / static_cast<float>(window_height)
        : 1.0f;
    *out_x = static_cast<float>(mouse_x) * sx;
    *out_y = static_cast<float>(mouse_y) * sy;
    return true;
}

ClipModel *find_clip_model(App &app, StableId track_id, StableId clip_id) {
    TrackModel *track = find_track_model(app, track_id);
    if (!track) return nullptr;
    for (ClipModel &clip : track->clips) {
        if (clip.id == clip_id) return &clip;
    }
    return nullptr;
}

void apply_track_inputs(App &app) {
    nw_audio_refresh_input_ports(app.audio);
    for (const TrackModel &track : app.project.tracks) {
        const bool unselected = track.input_source_name.empty() ||
                                track.input_source_name == "<Select Input>";
        nw_audio_set_track_input(app.audio, track.id,
                                 unselected ? nullptr
                                            : track.input_source_name.c_str());
    }
}

bool start_recording(App &app) {
    if (app.recording) return false;

    std::vector<TrackModel *> targets;
    for (TrackModel &track : app.project.tracks) {
        if (track.record_armed) targets.push_back(&track);
    }
    if (targets.empty()) {
        TrackModel *fallback = nullptr;
        if (app.editor) {
            fallback = find_track_model(app,
                                        app.editor->selection().primary_track_id);
        }
        if (!fallback && !app.project.tracks.empty()) {
            fallback = &app.project.tracks.front();
        }
        if (fallback) {
            fallback->record_armed = true;
            targets.push_back(fallback);
        }
    }
    if (targets.empty()) return false;

    std::vector<uint64_t> ids;
    ids.reserve(targets.size());
    for (TrackModel *track : targets) ids.push_back(track->id);
    if (!nw_audio_prepare_capture(app.audio, ids.data(),
                                  static_cast<uint32_t>(ids.size()))) {
        return false;
    }

    const uint32_t rate = nw_audio_sample_rate(app.audio);
    const double start = nw_audio_time(app.audio);
    app.recording_clips.clear();
    for (TrackModel *track : targets) {
        ClipSource source;
        source.stereo = true;
        source.audio_sample_rate = static_cast<int>(rate);
        source.audio_channels = 2;

        ClipModel clip;
        clip.id = app.project.allocate_id();
        clip.kind = ClipKind::Audio;
        clip.stereo = true;
        clip.start_time = start;
        clip.offset = 0.0;
        clip.duration = 0.0;
        clip.active_length = 0;
        clip.source_id = app.project.add_clip_source(source)->id;
        track->clips.push_back(clip);
        if (app.editor) app.editor->select_clip(track->id, clip.id, false);
        app.recording_clips.push_back({track->id, clip.id, rate});
    }

    app.recording = true;
    app.last_record_publish = glfwGetTime();
    publish_project(app);
    nw_audio_set_recording(app.audio, 1);
    nw_audio_set_playing(app.audio, 1);
    set_status(app, "Recording");
    return true;
}

void drain_recordings(App &app, bool publish_now) {
    if (app.recording_clips.empty()) return;

    constexpr std::size_t kChunkFrames = 8192u;
    if (app.record_scratch_l.size() < kChunkFrames) {
        app.record_scratch_l.resize(kChunkFrames);
        app.record_scratch_r.resize(kChunkFrames);
    }

    bool changed = false;
    for (const RecordingClipRef &ref : app.recording_clips) {
        ClipModel *clip = find_clip_model(app, ref.track_id, ref.clip_id);
        if (!clip) continue;
        ClipSource *source = app.project.find_source_by_id(clip->source_id);
        if (!source) continue;
        bool clip_changed = false;
        for (;;) {
            const uint32_t frames = nw_audio_read_capture(
                app.audio, ref.track_id, app.record_scratch_l.data(),
                app.record_scratch_r.data(),
                static_cast<uint32_t>(kChunkFrames));
            if (frames == 0) break;
            source->audio_left.insert(source->audio_left.end(),
                                      app.record_scratch_l.begin(),
                                      app.record_scratch_l.begin() + frames);
            source->audio_right.insert(source->audio_right.end(),
                                       app.record_scratch_r.begin(),
                                       app.record_scratch_r.begin() + frames);
            clip_changed = true;
        }
        if (!clip_changed) continue;
        changed = true;
        const std::int64_t frames =
            static_cast<std::int64_t>(source->audio_left.size());
        const double rate = ref.sample_rate > 0
                                ? static_cast<double>(ref.sample_rate)
                                : static_cast<double>(DEFAULT_SAMPLE_RATE);
        clip->active_length = frames;
        clip->duration = static_cast<double>(frames) / rate;
        clip->stereo = true;
        source->stereo = true;
        source->audio_channels = 2;
        if (publish_now) {
            generate_peaks(source->audio_left, &source->peaks);
            generate_peaks(source->audio_right, &source->peaks_r);
        }
    }

    if (!changed) return;
    app.static_dirty = true;
    if (publish_now) {
        publish_project(app);
        app.last_record_publish = glfwGetTime();
    }
}

void finish_recording(App &app) {
    if (!app.recording && app.recording_clips.empty()) return;

    nw_audio_set_recording(app.audio, 0);
    /* Wait until the render callback has consumed the stop command before
     * draining, so the final tail is not captured after the last read. */
    for (int i = 0; i < 200 && nw_audio_recording(app.audio); ++i) {
        if (nw_audio_using_jack(app.audio)) {
            std::this_thread::yield();
        } else {
            nw_audio_update(app.audio, 0.0);
        }
    }

    app.recording = false;
    drain_recordings(app, true);
    app.recording_clips.clear();
    publish_project(app);
    set_status(app, "Recording stopped");
}

/* Stop rewinds the transport and brings the arrangement back to the start so
 * the needle stays visible instead of being left behind off-screen. */
void stop_transport(App &app) {
    if (app.recording) finish_recording(app);
    nw_audio_set_playing(app.audio, 0);
    nw_audio_reset(app.audio);
    app.arrangement.set_scroll_beats(0.0f);
    app.static_dirty = true;
}

bool midi_velocity_focused(const App &app) {
    const char *id = app.ui.focused_id();
    return id && std::strcmp(id, "midi.velocity") == 0;
}

bool midi_toolbar_hit(const App &app, float x, float y) {
    if (!app.midi || !app.midi->is_open()) return false;
    const MidiToolbarRects r = midi_toolbar_layout(app.midi->window_rect());
    return point_in(r.select, x, y) || point_in(r.pencil, x, y) ||
           point_in(r.snap, x, y) || point_in(r.play, x, y) ||
           point_in(r.stop, x, y) || point_in(r.velocity, x, y) ||
           point_in(r.grid, x, y) || point_in(r.close, x, y);
}

void stop_midi_preview(App &app) {
    if (!app.midi || !app.midi->is_open() || !app.midi->preview_on()) return;
    app.midi->set_preview_on(false);
    app.midi_ui.last_preview_seek_tick = -1;
    nw_audio_set_midi_preview(app.audio, false, 0, 0, 0);
}

void start_midi_preview(App &app) {
    if (!app.midi || !app.midi->is_open()) return;
    const ClipModel *clip =
        find_clip_model(app, app.midi->track_id(), app.midi->clip_id());
    if (!clip || clip->kind != ClipKind::Midi) return;

    const int tick = app.midi->playhead_tick();
    app.midi->set_preview_on(true);
    app.midi_ui.last_preview_seek_tick = tick;
    app.midi_ui.preview_seek_until = glfwGetTime() + 0.10;
    nw_audio_set_midi_preview(app.audio, true, app.midi->track_id(),
                              app.midi->clip_id(), tick);
}

void seek_midi_preview(App &app, int tick) {
    if (!app.midi || !app.midi->preview_on()) return;
    app.midi_ui.preview_seek_until = glfwGetTime() + 0.10;
    if (tick == app.midi_ui.last_preview_seek_tick) return;
    app.midi_ui.last_preview_seek_tick = tick;
    nw_audio_seek_midi_preview(app.audio, tick);
}

/* A note edit must reset preview-held voices even when the ruler needle has
 * not moved, so bypass the duplicate-seek suppression used by ruler drags. */
void reset_midi_preview(App &app) {
    if (!app.midi || !app.midi->preview_on()) return;
    app.midi_ui.last_preview_seek_tick = -1;
    seek_midi_preview(app, app.midi->playhead_tick());
}

void handle_midi_input_result(App &app, const MidiInputResult &result) {
    if (result.flags != kEditNone) {
        apply_edit_flags(app, result.flags);
        reset_midi_preview(app);
    }
    if (result.seek_preview) seek_midi_preview(app, result.seek_tick);
}

void handle_midi_key_result(App &app, const MidiKeyResult &result) {
    if (result.flags != kEditNone) {
        apply_edit_flags(app, result.flags);
        reset_midi_preview(app);
    }
    if (result.stop_preview) stop_midi_preview(app);
    if (result.close) close_midi_editor(app);
}

void commit_midi_velocity(App &app) {
    if (!app.midi || !app.midi->is_open() || !app.midi->has_selection()) return;
    app.midi->set_velocity_text(app.midi_ui.velocity_buffer);
    const EditFlags flags = app.midi->commit_velocity();
    app.midi_ui.velocity_buffer = app.midi->velocity_text();
    app.ui.set_text("midi.velocity", app.midi_ui.velocity_buffer);
    if (flags == kEditNone) return;
    apply_edit_flags(app, flags);
    reset_midi_preview(app);
}

void close_midi_editor(App &app) {
    if (app.midi && app.midi->is_open()) {
        stop_midi_preview(app);
        app.midi->close();
    }
    app.ui.close_popup("midi.editor");
    app.midi_ui.velocity_focused = false;
    app.midi_ui.input_blocked_until_release = false;
    app.midi_ui.last_preview_seek_tick = -1;
    app.midi_ui.velocity_buffer = "100";
}

void open_midi_editor(App &app, StableId track_id, StableId clip_id) {
    if (!app.midi) return;
    close_midi_editor(app);
    if (!app.midi->open(track_id, clip_id)) {
        set_status(app, "Only MIDI clips can be edited here");
        return;
    }
    app.midi->layout(app.fb_width, app.fb_height);
    app.midi_ui.velocity_buffer = app.midi->velocity_text();
    app.midi_ui.input_blocked_until_release = true;
    app.midi_ui.preview_seek_until = glfwGetTime() + 0.10;
    app.ui.close_all_popups();
    app.ui.open_popup("midi.editor",
                      rect(0.0f, 0.0f,
                           static_cast<float>(app.fb_width),
                           static_cast<float>(app.fb_height)),
                      true);
}

void add_midi_clip_at_context(App &app) {
    const StableId track_id = app.midi_ui.context_track_id;
    if (find_track_model(app, track_id) == nullptr) {
        app.ui.close_popup("midi.context");
        return;
    }

    const int beats_per_bar = app.project.time_signature_numerator > 0
        ? app.project.time_signature_numerator : 4;
    const double bar_length = bar_seconds(beats_per_bar, app.project.tempo);
    const double start = std::floor(app.midi_ui.context_time / bar_length) *
                         bar_length;

    ClipModel clip;
    clip.id = app.project.allocate_id();
    clip.kind = ClipKind::Midi;
    clip.start_time = start;
    clip.offset = 0.0;
    clip.duration = bar_length;
    clip.active_length = seconds_to_samples(bar_length,
                                            static_cast<int>(nw_audio_sample_rate(app.audio)));
    clip.length_ticks = bar_ticks(beats_per_bar);

    std::string error;
    apply_edit_flags(app, app.editor->add_clip(track_id, clip, &error));
    app.ui.close_popup("midi.context");
    if (!error.empty()) set_status(app, "Add MIDI clip failed: " + error);
    else set_status(app, "Added MIDI clip");
}

void bounce_midi_context_clip(App &app) {
    const StableId track_id = app.midi_ui.context_track_id;
    const StableId clip_id = app.midi_ui.context_clip_id;
    ClipModel *clip = find_clip_model(app, track_id, clip_id);
    app.ui.close_popup("midi.context");
    if (!clip || clip->kind != ClipKind::Midi) return;

    app.editor->select_clip(track_id, clip_id, false);
    stop_midi_preview(app);
    std::string error;
    const EditFlags flags = app.editor->bounce_selected_midi_clip(
        nw_audio_sample_rate(app.audio), &error);
    apply_edit_flags(app, flags);
    if (!error.empty()) set_status(app, "Bounce failed: " + error);
    else set_status(app, "MIDI clip bounced to audio");
}

void refresh_recent_projects(App &app) {
    app.recents = recent_projects(6);
}

void republish_after_load(App &app) {
    close_midi_editor(app);
    nw_audio_reset(app.audio);
    publish_project(app);
    apply_track_inputs(app);
    if (app.bridge) app.bridge->clear_fx_cache();
    app.ui.close_all_popups();
    app.overlay.selecting = false;
    app.overlay.selection_rect = rect(0.0f, 0.0f, 0.0f, 0.0f);
    app.files.status.clear();
    app.fx.open = false;
    refresh_recent_projects(app);
}

void save_project_now(App &app, const std::string &path) {
    std::string error;
    if (!save_project(app.project, path, SaveOptions(), &error)) {
        set_status(app, "Save failed: " + error);
        return;
    }
    app.project.folder_path = resolve_project_folder(path, true);
    app.project.name = fs::path(app.project.folder_path).filename().string();
    if (has_suffix(app.project.name, ".nw")) {
        app.project.name.resize(app.project.name.size() - 3);
    }
    app.project.has_unsaved_changes = false;
    remember_project(app.project.folder_path);
    refresh_recent_projects(app);
    set_status(app, "Project saved: " + app.project.name);
}

void load_project_now(App &app, const std::string &path) {
    if (app.recording) finish_recording(app);
    ProjectModel loaded;
    std::string error;
    if (!load_project(path, &loaded, &error)) {
        set_status(app, "Open failed: " + error);
        return;
    }
    app.project = std::move(loaded);
    app.editor = std::make_unique<Editor>(&app.project);
    app.editor->clear_history();
    republish_after_load(app);
    remember_project(app.project.folder_path);
    set_status(app, "Project opened: " + app.project.name);
}

void export_mixdown_now(App &app, const std::string &path) {
    std::string error;
    if (!export_mixdown(app.project, path, &error)) {
        set_status(app, "Export failed: " + error);
        return;
    }
    set_status(app, "Mixdown exported: " + path);
}

void open_project_popup(App &app, ProjectPopupMode mode) {
    app.project_popup = mode;
    app.project_popup_buffer.clear();
    app.project_popup_focus_pending = true;
    app.ui.close_all_popups();
    if (mode == ProjectPopupMode::Open) refresh_recent_projects(app);
}

void submit_project_popup(App &app) {
    const std::string path = app.project_popup_buffer;
    const ProjectPopupMode mode = app.project_popup;
    app.project_popup = ProjectPopupMode::None;
    app.ui.close_popup("project.popup");
    if (path.empty()) return;

    switch (mode) {
    case ProjectPopupMode::Save:
        save_project_now(app, path);
        break;
    case ProjectPopupMode::Open:
        load_project_now(app, path);
        break;
    case ProjectPopupMode::Export:
        export_mixdown_now(app, path);
        break;
    default:
        break;
    }
}

void save_current_project(App &app) {
    if (!app.project.folder_path.empty()) {
        save_project_now(app, app.project.folder_path);
    } else {
        open_project_popup(app, ProjectPopupMode::Save);
    }
}

void add_track_now(App &app) {
    if (app.project.tracks.size() >= static_cast<std::size_t>(MAX_TRACKS)) {
        set_status(app, "Maximum track count reached");
        return;
    }
    TrackModel track;
    track.id = app.project.allocate_id();
    track.idx = static_cast<int>(app.project.tracks.size());
    track.name = "TRACK " + std::to_string(app.project.tracks.size() + 1);
    apply_edit_flags(app, app.editor->add_track(track));
    /* Legacy add_new_track() makes the new strip the primary selection. */
    EditorSelection &selection = app.editor->selection();
    selection.clear();
    selection.primary_track_id = track.id;
    app.static_dirty = true;
}

void delete_track_now(App &app, StableId track_id) {
    TrackModel *track = find_track_model(app, track_id);
    const std::string name = track ? track->name : "track";
    std::string error;
    apply_edit_flags(app, app.editor->remove_track(track_id, &error));
    app.ui.close_popup("delete.track");
    if (!error.empty()) set_status(app, "Delete failed: " + error);
    else set_status(app, "Deleted " + name);
}

void refresh_file_entries(App &app) {
    FileBrowserState &fb = app.files;
    fb.entries.clear();
    fb.selected.clear();
    fb.last_click_time = 0.0;
    fb.last_click_path.clear();
    fb.status.clear();
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(fb.path, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.empty() || name[0] == '.') continue;
        const bool is_dir = entry.is_directory(ec);
        if (!is_dir && !entry.is_regular_file(ec)) continue;
        fb.entries.push_back({name, entry.path().string(), is_dir});
    }
    std::sort(fb.entries.begin(), fb.entries.end(),
              [](const FileEntry &a, const FileEntry &b) {
                  if (a.is_dir != b.is_dir) return a.is_dir;
                  std::string la(a.name);
                  std::string lb(b.name);
                  std::transform(la.begin(), la.end(), la.begin(), ::tolower);
                  std::transform(lb.begin(), lb.end(), lb.begin(), ::tolower);
                  return la < lb;
              });
    if (ec) fb.status = "Cannot open folder";
    fb.typed_path = fb.path;
}

void toggle_file_browser(App &app, bool chooser = false,
                         bool chooser_master = false,
                         StableId chooser_track = kInvalidStableId,
                         int chooser_fx_index = -1) {
    FileBrowserState &fb = app.files;
    fb.open = !fb.open || (chooser != fb.chooser);
    fb.chooser = chooser;
    fb.chooser_master = chooser_master;
    fb.chooser_track = chooser_track;
    fb.chooser_fx_index = chooser_fx_index;
    if (fb.open) {
        if (fb.path.empty()) {
            fb.path = fs::current_path().string();
        }
        fb.selected.clear();
        fb.last_click_time = 0.0;
        fb.last_click_path.clear();
        fb.focus_path_pending = true;
        refresh_file_entries(app);
    }
}

void open_file_browser_chooser(App &app, bool master, StableId track_id,
                               int fx_index) {
    FileBrowserState &fb = app.files;
    fb.open = true;
    fb.chooser = true;
    fb.chooser_master = master;
    fb.chooser_track = track_id;
    fb.chooser_fx_index = fx_index;
    if (fb.path.empty()) fb.path = fs::current_path().string();
    fb.selected.clear();
    fb.last_click_time = 0.0;
    fb.last_click_path.clear();
    fb.focus_path_pending = true;
    refresh_file_entries(app);
}

void browse_to(App &app, const std::string &path) {
    std::error_code ec;
    fs::path candidate(path);
    if (!candidate.is_absolute()) candidate = fs::path(app.files.path) / candidate;
    candidate = fs::weakly_canonical(candidate, ec);
    if (ec || !fs::is_directory(candidate, ec)) {
        app.files.status = "Folder not found";
        return;
    }
    app.files.path = candidate.string();
    refresh_file_entries(app);
}

bool has_wav_extension(const std::string &name) {
    if (name.size() < 4) return false;
    const std::string suffix = name.substr(name.size() - 4);
    return suffix == ".wav" || suffix == ".WAV";
}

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

void activate_file_entry(App &app, const FileEntry &entry) {
    FileBrowserState &fb = app.files;
    if (entry.is_dir) {
        browse_to(app, entry.path);
        return;
    }

    if (fb.chooser) {
        set_fx_path_value(app, fb.chooser_track, fb.chooser_master,
                          fb.chooser_fx_index, entry.path);
        fb.status = "Selected " + entry.name;
        fb.open = false;
        fb.chooser = false;
        set_status(app, "File path selected: " + entry.name);
        return;
    }

    if (!has_wav_extension(entry.name)) {
        fb.status = "Only .wav files can be inserted";
        return;
    }
    if (app.project.tracks.empty()) {
        fb.status = "Add a track first";
        return;
    }
    const EditorSelection &selection = app.editor->selection();
    StableId track_id = selection.primary_track_id;
    TrackModel *track = find_track_model(app, track_id);
    if (!track) {
        track = &app.project.tracks.front();
        track_id = track->id;
    }

    WavBuffer wav;
    std::string error;
    if (!read_wav_file(entry.path, &wav, &error)) {
        fb.status = "Could not load " + entry.name;
        return;
    }
    ClipModel clip;
    if (!build_wav_import_clip(wav, static_cast<int>(nw_audio_sample_rate(app.audio)),
                               nw_audio_time(app.audio), entry.name,
                               &app.project, &clip, &error)) {
        fb.status = error.empty() ? "Could not import WAV" : error;
        return;
    }
    apply_edit_flags(app, app.editor->add_clip(track_id, clip, &error));
    if (!error.empty()) {
        fb.status = error;
        return;
    }
    fb.status = "Inserted " + entry.name;
    set_status(app, fb.status);
}

/* Double-click activation runs on the left-button press event rather than on
 * UI release. Polled press/release edges can collapse into one frame, which
 * makes a quick double-click look like a single click. */
void handle_file_browser_press(App &app, float x, float y, double now) {
    if (!app.files.open) return;
    if (point_in(app.layout.file_browser, x, y)) {
        app.ui_click_consumed = true;
    }
    if (app.midi && app.midi->is_open()) return;

    const int row = app.ui.list_row_at("file.browser.list", x, y);
    if (row < 0 || static_cast<std::size_t>(row) >= app.files.entries.size()) {
        return;
    }
    const FileEntry entry =
        app.files.entries[static_cast<std::size_t>(row)];
    const bool again =
        app.files.last_click_path == entry.path &&
        now - app.files.last_click_time <= 0.4;

    app.files.selected = entry.path;
    if (again) {
        app.files.last_click_time = 0.0;
        app.files.last_click_path.clear();
        activate_file_entry(app, entry);
        return;
    }
    app.files.last_click_time = now;
    app.files.last_click_path = entry.path;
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
    if (error[0]) std::fprintf(stderr, "LV2 scan: %s\n", error);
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

float beat_at_x(const App &app, float x) {
    const float ppb = app.arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return app.arrangement.scroll_beats();
    const float beat = app.arrangement.scroll_beats() +
                       (x - app.layout.arrange.x) / ppb;
    return clampf(beat, 0.0f, app.arrangement.total_beats());
}

double time_at_x(const App &app, float x) {
    return app.arrangement.time_from_beat(beat_at_x(app, x));
}

int track_at_y(const App &app, float y, bool clamp_to_view) {
    const Rect &a = app.layout.arrange;
    if (!clamp_to_view && (y < a.y || y > a.y + a.h)) return -1;
    const float cy = clamp_to_view ? clampf(y, a.y, a.y + a.h - 1.0f) : y;
    const float local_y = cy - a.y + app.arrangement.vertical_scroll();

    const int count = app.arrangement.track_count();
    for (int i = 0; i < count; ++i) {
        const float top = app.arrangement.track_top(i);
        const float bottom = app.arrangement.track_bottom(i);
        if (local_y >= top && local_y < bottom) return i;
        /* The four-pixel inter-track gap belongs to the row above it. */
        if (local_y < top) return i > 0 ? i - 1 : 0;
    }
    if (clamp_to_view && count > 0) return count - 1;
    return -1;
}

ClipHit hit_test_clip(const App &app, float x, float y, bool additive = false) {
    ClipHit hit;
    if (!point_in(app.layout.arrange, x, y)) return hit;

    const int track_index = track_at_y(app, y, false);
    if (track_index < 0) return hit;

    const Rect &a = app.layout.arrange;
    const float ppb = app.arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return hit;

    const EditorSelection &selection = app.editor->selection();
    const std::size_t selected_count = selection.clip_ids.size();

    for (int i = app.arrangement.clip_count() - 1; i >= 0; --i) {
        const Clip &clip = app.arrangement.clip(i);
        if (clip.track != track_index) continue;

        const float raw_left = a.x +
                               (clip.start_beat - app.arrangement.scroll_beats()) * ppb;
        const float raw_right = raw_left + clip.length_beats * ppb;
        const float gap = app.arrangement.clip_has_contiguous_next(i) ? 1.0f : 0.0f;
        const float left = std::max(std::floor(raw_left), a.x);
        const float right = std::min(std::floor(raw_right) - gap, a.x + a.w);
        if (x < left || x > right) continue;

        DragMode mode = DragMode::Move;
        /* Trimming is limited to the subtle border edges, and only when the
         * click will leave precisely one clip selected. Ordinary clicks
         * anywhere else on a clip are always moves. */
        const bool clicked_selected = selection.contains(clip.id);
        const std::size_t effective_count =
            clicked_selected ? selected_count
                             : (additive ? selected_count + 1 : 1);
        const float clip_y =
            std::floor(a.y + app.arrangement.track_top(track_index) -
                       app.arrangement.vertical_scroll());
        const Rect clip_rect =
            rect(left, clip_y, right - left,
                 app.arrangement.track_height(track_index));
        const ClipHandleRects handles = clip_handle_rects(clip_rect);
        if (handles.valid && effective_count == 1) {
            if (point_in(handles.left, x, y)) mode = DragMode::TrimLeft;
            else if (point_in(handles.right, x, y)) mode = DragMode::TrimRight;
        }

        hit.track_id = app.arrangement.track_id(track_index);
        hit.clip_id = clip.id;
        hit.mode = mode;
        return hit;
    }
    return hit;
}

bool detect_double_click_midi(App &app, float x, float y) {
    if (app.midi && app.midi->is_open()) return false;
    const ClipHit hit = hit_test_clip(app, x, y);
    if (!hit.valid()) return false;
    const ClipModel *clip = find_clip_model(app, hit.track_id, hit.clip_id);
    if (!clip || clip->kind != ClipKind::Midi) return false;

    const double now = glfwGetTime();
    const bool again =
        app.midi_ui.last_click_track_id == hit.track_id &&
        app.midi_ui.last_click_clip_id == hit.clip_id &&
        now - app.midi_ui.last_click_time <= 0.35;
    app.midi_ui.last_click_time = now;
    app.midi_ui.last_click_track_id = hit.track_id;
    app.midi_ui.last_click_clip_id = hit.clip_id;
    if (!again) return false;

    app.midi_ui.last_click_track_id = kInvalidStableId;
    app.midi_ui.last_click_clip_id = kInvalidStableId;
    open_midi_editor(app, hit.track_id, hit.clip_id);
    return true;
}

void mouse_button_callback(GLFWwindow *window, int button, int action,
                           int mods) {
    (void)mods;
    App *app = app_from_window(window);
    if (!app) return;

    if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
        float x = 0.0f;
        float y = 0.0f;
        if (frame_mouse_position(window, *app, &x, &y)) {
            handle_file_browser_press(*app, x, y, glfwGetTime());
        }
        return;
    }

    if (button != GLFW_MOUSE_BUTTON_RIGHT || action != GLFW_PRESS) return;
    if (app->midi && app->midi->is_open()) return;

    float x = 0.0f;
    float y = 0.0f;
    if (!frame_mouse_position(window, *app, &x, &y)) return;
    const Widget *hovered = app->ui.hovered_widget();
    if (app->ui.any_popup_open() ||
        (hovered && point_in(hovered->rect, x, y)) ||
        (app->files.open && point_in(app->layout.file_browser, x, y))) {
        return;
    }
    if (!point_in(app->layout.arrange, x, y) ||
        track_at_y(*app, y, false) < 0) {
        app->ui.close_popup("midi.context");
        return;
    }

    const ClipHit hit = hit_test_clip(*app, x, y);
    const int track_index = track_at_y(*app, y, false);
    app->midi_ui.context_track_id = track_index >= 0
        ? app->arrangement.track_id(track_index) : kInvalidStableId;
    app->midi_ui.context_clip_id = kInvalidStableId;
    if (hit.valid()) {
        ClipModel *clip = find_clip_model(*app, hit.track_id, hit.clip_id);
        if (clip && clip->kind == ClipKind::Midi) {
            app->midi_ui.context_track_id = hit.track_id;
            app->midi_ui.context_clip_id = hit.clip_id;
            app->editor->select_clip(hit.track_id, hit.clip_id, false);
            app->static_dirty = true;
        }
    }
    app->midi_ui.context_time = time_at_x(*app, x);
    app->midi_ui.context_x = x;
    app->midi_ui.context_y = y;
    app->ui.close_all_popups();
    app->ui.open_popup("midi.context", rect(x, y, 190.0f, 84.0f), false);
}

void seek_to_x(App &app, float x) {
    nw_audio_set_time(app.audio, time_at_x(app, x));
}

double snap_time_to_grid(App &app, double seconds) {
    const double tempo = std::max(1.0, app.arrangement.tempo());
    const double sixteenth = 15.0 / tempo;
    return std::max(0.0, std::round(seconds / sixteenth) * sixteenth);
}

float loop_marker_x(const App &app, int marker) {
    const double seconds = marker == 1 ? app.project.loop.left
                                       : app.project.loop.right;
    const float beat = static_cast<float>(app.arrangement.beat_from_time(seconds));
    return app.layout.ruler.x +
           (beat - app.arrangement.scroll_beats()) *
               app.arrangement.pixels_per_beat();
}

int loop_marker_at(const App &app, float x, float y) {
    if (!point_in(app.layout.ruler, x, y) || !app.project.loop.valid() ||
        !app.project.loop.enabled) {
        return 0;
    }
    if (std::fabs(x - loop_marker_x(app, 1)) <= 8.0f) return 1;
    if (std::fabs(x - loop_marker_x(app, 2)) <= 8.0f) return 2;
    return 0;
}

void update_loop_drag(App &app, float x) {
    if (app.loop_drag_marker == 0) return;
    const double snapped = snap_time_to_grid(app, time_at_x(app, x));
    constexpr double kMinLoopLength = 0.125;
    LoopRegion next = app.loop_drag_original;
    if (app.loop_drag_marker == 1) {
        next.left = std::min(snapped, next.right - kMinLoopLength);
        next.left = std::max(0.0, next.left);
    } else {
        next.right = std::max(snapped, next.left + kMinLoopLength);
    }
    app.loop_drag_preview = next;
    app.project.loop = next;
    app.static_dirty = true;
}

void finish_loop_drag(App &app) {
    if (app.loop_drag_marker == 0) return;
    const LoopRegion final_region = app.loop_drag_preview;
    const LoopRegion original_region = app.loop_drag_original;
    app.project.loop = original_region;
    app.loop_drag_marker = 0;
    if (final_region.left != original_region.left ||
        final_region.right != original_region.right ||
        final_region.enabled != original_region.enabled) {
        apply_edit_flags(app, app.editor->set_loop(final_region));
    } else {
        app.static_dirty = true;
    }
}

Rect normalized_rect(float x0, float y0, float x1, float y1) {
    return rect(std::min(x0, x1), std::min(y0, y1),
                std::fabs(x1 - x0), std::fabs(y1 - y0));
}

/* Legacy sidebar click keeps clip selection when the same track is clicked
 * again; a plain arrangement click clears clips but keeps the track. */
void set_primary_track(App &app, StableId track_id,
                       bool clear_clips_when_same) {
    EditorSelection &selection = app.editor->selection();
    const bool same = selection.primary_track_id == track_id;
    if (same && !clear_clips_when_same) return;
    if (same && selection.primary_clip_id == kInvalidStableId &&
        selection.clip_ids.empty()) {
        return;
    }
    app.editor->clear_selection();
    selection.primary_track_id = track_id;
    app.static_dirty = true;
}

void finish_rubber_band(App &app) {
    if (!app.rubber_band_pressed) return;
    const bool dragged = app.rubber_band_dragging;
    const bool additive = app.rubber_additive;
    app.rubber_band_pressed = false;
    app.rubber_band_dragging = false;
    app.overlay.selecting = false;

    if (!dragged) {
        if (!additive) {
            const int track_index = track_at_y(app, app.rubber_start_y, false);
            if (track_index >= 0) {
                set_primary_track(app, app.arrangement.track_id(track_index),
                                  true);
            }
        }
        return;
    }

    const Rect r = clamp_rect(
        normalized_rect(app.rubber_start_x, app.rubber_start_y,
                        app.rubber_end_x, app.rubber_end_y),
        app.layout.arrange);
    if (r.w < 4.0f || r.h < 4.0f) return;

    const double start_time = time_at_x(app, r.x);
    const double end_time = time_at_x(app, r.x + r.w);
    const int first_track = track_at_y(app, r.y, true);
    const int last_track = track_at_y(app, r.y + r.h, true);
    if (first_track < 0 || last_track < 0) return;

    if (!additive) app.editor->clear_selection();

    bool have_primary = false;
    StableId primary_track = kInvalidStableId;
    StableId primary_clip = kInvalidStableId;
    for (int i = 0; i < app.arrangement.clip_count(); ++i) {
        const Clip &clip = app.arrangement.clip(i);
        if (clip.track < first_track || clip.track > last_track) continue;
        const double clip_start = app.arrangement.time_from_beat(clip.start_beat);
        const double clip_end =
            app.arrangement.time_from_beat(clip.start_beat + clip.length_beats);
        if (clip_end < start_time || clip_start > end_time) continue;

        const StableId track_id = app.arrangement.track_id(clip.track);
        app.editor->select_clip(track_id, clip.id, true);
        if (!have_primary) {
            primary_track = track_id;
            primary_clip = clip.id;
            have_primary = true;
        }
    }
    if (have_primary) {
        app.editor->select_clip(primary_track, primary_clip, true);
    }
    app.static_dirty = true;
}

UiKey ui_key_from_glfw(int key) {
    switch (key) {
    case GLFW_KEY_SPACE: return UiKey::Space;
    case GLFW_KEY_BACKSPACE: return UiKey::Backspace;
    case GLFW_KEY_DELETE: return UiKey::Delete;
    case GLFW_KEY_LEFT: return UiKey::Left;
    case GLFW_KEY_RIGHT: return UiKey::Right;
    case GLFW_KEY_HOME: return UiKey::Home;
    case GLFW_KEY_END: return UiKey::End;
    case GLFW_KEY_ENTER:
    case GLFW_KEY_KP_ENTER: return UiKey::Enter;
    case GLFW_KEY_ESCAPE: return UiKey::Escape;
    case GLFW_KEY_TAB: return UiKey::Tab;
    default: break;
    }
    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
        return static_cast<UiKey>(key);
    }
    return UiKey::Unknown;
}

int ui_mods_from_glfw(int mods) {
    int result = 0;
    if (mods & (GLFW_MOD_CONTROL | GLFW_MOD_SUPER)) result |= kUiModCtrl;
    if (mods & GLFW_MOD_SHIFT) result |= kUiModShift;
    if (mods & GLFW_MOD_ALT) result |= kUiModAlt;
    return result;
}

void bind_ui_shortcuts(App &app) {
    UI &ui = app.ui;
    const int ctrl = kUiModCtrl;
    const int ctrl_shift = kUiModCtrl | kUiModShift;

    ui.bind_shortcut("transport.play", UiKey::Space, 0, [&app]() {
        const bool playing = nw_audio_playing(app.audio) == 0;
        nw_audio_set_playing(app.audio, playing ? 1 : 0);
    });
    ui.bind_shortcut("transport.reset", UiKey::R, 0,
                     [&app]() { stop_transport(app); });
    ui.bind_shortcut("ui.close_popup", UiKey::Escape, 0,
                     [&app]() { app.ui.close_top_popup(); });
    ui.bind_shortcut("project.save", UiKey::S, ctrl,
                     [&app]() { save_current_project(app); });
    ui.bind_shortcut("project.open", UiKey::O, ctrl,
                     [&app]() { open_project_popup(app, ProjectPopupMode::Open); });
    ui.bind_shortcut("edit.undo", UiKey::Z, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->undo());
    });
    ui.bind_shortcut("edit.redo", UiKey::Z, ctrl_shift, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->redo());
    });
    ui.bind_shortcut("edit.redo.y", UiKey::Y, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->redo());
    });
    ui.bind_shortcut("edit.select_all", UiKey::A, ctrl, [&app]() {
        cancel_active_gestures(app);
        app.editor->select_all();
        app.static_dirty = true;
    });
    ui.bind_shortcut("edit.copy", UiKey::C, ctrl,
                     [&app]() { app.editor->copy_selected(); });
    ui.bind_shortcut("edit.cut", UiKey::X, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->cut_selected());
    });
    ui.bind_shortcut("edit.paste", UiKey::V, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->paste(nw_audio_time(app.audio)));
    });
    ui.bind_shortcut("edit.duplicate", UiKey::D, ctrl, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->duplicate_selected());
    });
    auto delete_selected = [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app, app.editor->delete_selected());
    };
    ui.bind_shortcut("edit.delete", UiKey::Delete, 0, delete_selected);
    ui.bind_shortcut("edit.backspace", UiKey::Backspace, 0, delete_selected);
    ui.bind_shortcut("edit.split", UiKey::S, 0, [&app]() {
        cancel_active_gestures(app);
        apply_edit_flags(app,
                         app.editor->split_selected_at(nw_audio_time(app.audio)));
    });
    ui.bind_shortcut("edit.snap", UiKey::G, 0, [&app]() {
        app.editor->snap().enabled = !app.editor->snap().enabled;
    });
    ui.bind_shortcut("view.grid", UiKey::G, kUiModShift, [&app]() {
        app.arrangement.set_grid_visible(!app.arrangement.grid_visible());
        app.static_dirty = true;
    });
    ui.bind_shortcut("edit.bounce", UiKey::B, 0, [&app]() {
        cancel_active_gestures(app);
        std::string error;
        const EditFlags flags = app.editor->bounce_selected_midi_clip(
            nw_audio_sample_rate(app.audio), &error);
        if (!error.empty()) {
            std::fprintf(stderr, "Bounce failed: %s\n", error.c_str());
        }
        apply_edit_flags(app, flags);
    });
}

void key_callback(GLFWwindow *window, int key, int scancode, int action,
                  int mods) {
    (void)scancode;
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return;

    App *app = app_from_window(window);
    if (!app || !app->audio || !app->editor) return;
    const bool alt = (mods & GLFW_MOD_ALT) != 0;

    /* The MIDI editor owns keys while open. Text editing remains delegated to
     * the UI so the velocity field still accepts Backspace/arrows/Enter. */
    if (app->midi && app->midi->is_open() && action == GLFW_PRESS) {
        const UiKey midi_key = ui_key_from_glfw(key);
        const int midi_mods = ui_mods_from_glfw(mods);
        const bool text_focused = midi_velocity_focused(*app);
        if (midi_key != UiKey::Unknown) {
            const MidiKeyResult result =
                app->midi->key(midi_key, midi_mods, text_focused);
            if (result.consumed) {
                handle_midi_key_result(*app, result);
                return;
            }
            if (text_focused &&
                app->ui.key_event(midi_key, midi_mods, true)) {
                return;
            }
        }
        return;
    }

    if (key == GLFW_KEY_ESCAPE) {
        if (app->ui.any_popup_open()) {
            app->ui.close_top_popup();
            return;
        }
        cancel_active_gestures(*app);
        glfwSetWindowShouldClose(window, GLFW_TRUE);
        return;
    }

    const UiKey ui_key = ui_key_from_glfw(key);
    if (ui_key != UiKey::Unknown &&
        app->ui.key_event(ui_key, ui_mods_from_glfw(mods),
                          action == GLFW_PRESS)) {
        return;
    }

    if (key == GLFW_KEY_LEFT || key == GLFW_KEY_RIGHT) {
        const float direction = key == GLFW_KEY_LEFT ? -1.0f : 1.0f;
        if (alt) {
            cancel_active_gestures(*app);
            const double step = ticks_to_seconds(
                app->editor->snap().division_ticks,
                app->editor->project().tempo);
            apply_edit_flags(*app, app->editor->nudge_selected(direction * step));
        } else {
            app->arrangement.set_scroll_beats(
                app->arrangement.scroll_beats() + direction);
            app->static_dirty = true;
        }
    }
}

void char_callback(GLFWwindow *window, unsigned int codepoint) {
    App *app = app_from_window(window);
    if (!app) return;
    if (codepoint > 127) return;
    const char text[2] = {static_cast<char>(codepoint), '\0'};
    app->ui.text_event(text);
}

void setup_projection(int width, int height) {
    glViewport(0, 0, width, height);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, static_cast<double>(width),
            static_cast<double>(height), 0.0, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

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

Rect fx_rack_rect(const App &app) {
    /* Width follows the legacy 64% rule; height gets two extra percent so the
     * taller fader cards and wider section margins still fit comfortably. */
    const int width = app.fb_width * 64 / 100;
    const int height = width * 72 / 100;
    return rect(static_cast<float>((app.fb_width - width) / 2),
                static_cast<float>((app.fb_height - height) / 2),
                static_cast<float>(width), static_cast<float>(height));
}

Rect fx_plugins_rect(const App &app) {
    const Rect rack = fx_rack_rect(app);
    const Rect body = rect(rack.x + 6.0f, rack.y + 6.0f,
                           rack.w - 12.0f, rack.h - 12.0f);
    /* Grow the browser when needed so six plugin rows fit without a
     * scrollbar; it may then take more than the legacy 24% of the rack. */
    const float plugins_h = std::max(
        static_cast<float>(static_cast<int>(rack.h) * 24 / 100),
        static_cast<float>(fx_plugin_min_panel_height()));
    const float plugins_y = body.y + body.h - 4.0f - plugins_h;
    return rect(body.x + 4.0f, plugins_y, body.w - 8.0f, plugins_h);
}

struct FxPluginGrid {
    int cols = 1;
    int rows = 0;
    int scroll_max_px = 0;
    float visible_ratio = 1.0f;
};

FxPluginGrid fx_plugin_grid(const App &app) {
    const Rect outer = fx_plugins_rect(app);
    const FxPluginGridLayout layout = fx_plugin_grid_layout(
        static_cast<int>(app.plugins.size()), static_cast<int>(outer.w),
        static_cast<int>(outer.h));

    FxPluginGrid grid;
    grid.cols = layout.cols;
    grid.rows = layout.rows;
    /* Scrolling only moves the pixels; the column-major index mapping below
     * stays fixed so a plugin never changes column while scrolling. */
    grid.scroll_max_px = std::max(
        0, layout.content_height - static_cast<int>(outer.h));
    grid.visible_ratio = layout.content_height > 0
        ? static_cast<float>(outer.h) /
              static_cast<float>(layout.content_height)
        : 1.0f;
    return grid;
}

/* FX rack geometry: narrow vertical faders in a fixed-width card, discrete
 * controls piled to their right instead of sharing the fader grid. */
constexpr float kFxCellPadX = 12.0f;
constexpr float kFxControlGap = 32.0f;
constexpr float kFxButtonPadX = 12.0f;
constexpr float kFxButtonPadY = 4.0f;
constexpr float kFxButtonGap = 8.0f;
constexpr float kFxFaderWidth = 8.0f;
constexpr float kFxFaderCardWidth = 84.0f;
constexpr float kFxFaderTopMargin = 18.0f;
constexpr float kFxFaderBottomMargin = 22.0f;
/* Card height = slider height (124) + both label margins (18 + 22). */
constexpr float kFxFaderCardHeight = 164.0f;
constexpr float kFxFaderGap = 4.0f;
constexpr float kFxGroupGap = 16.0f;
constexpr float kFxChainNamePad = 20.0f;
constexpr float kFxChainMarkerWidth = kFxChainNamePad * 0.6f;

enum class FxUiControlKind {
    Fader,
    Toggle,
    Scale,
    Label,
    File,
};

struct FxUiControl {
    FxUiControlKind kind = FxUiControlKind::Label;
    const FxControlDesc *control = nullptr;
    float pref_w = 0.0f;
    float pref_h = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

std::string fx_format_g(float value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g", static_cast<double>(value));
    return buf;
}

/* Legacy nw_ellipsize(): keep as much of the caption as fits, then "...". */
std::string fx_ellipsize(const Renderer &renderer, const std::string &text,
                         float max_w) {
    if (renderer.text_width(text.c_str(), FontId::Small) <= max_w) return text;
    constexpr char kEllipsis[] = "...";
    const float ellipsis_w =
        renderer.text_width(kEllipsis, FontId::Small);
    if (max_w <= ellipsis_w) return kEllipsis;
    std::string candidate = text;
    while (!candidate.empty()) {
        candidate.pop_back();
        const std::string with_ellipsis = candidate + kEllipsis;
        if (renderer.text_width(with_ellipsis.c_str(), FontId::Small) <= max_w) {
            return with_ellipsis;
        }
    }
    return kEllipsis;
}

/* Legacy panels clip their children to the panel body. The retained UI has no
 * per-widget scissor, so clip the declared rects at the panel bounds instead. */
Rect fx_clip_to_panel(Rect r, const Rect &panel) {
    const float left = std::max(r.x, panel.x);
    const float top = std::max(r.y, panel.y);
    const float right = std::min(r.x + r.w, panel.x + panel.w);
    const float bottom = std::min(r.y + r.h, panel.y + panel.h);
    if (right <= left || bottom <= top) return rect(0.0f, 0.0f, 0.0f, 0.0f);
    return rect(left, top, right - left, bottom - top);
}

float fx_scale_button_width(const Renderer &renderer,
                            const FxScalePointDesc &point) {
    return renderer.text_width(point.label.c_str(), FontId::Small) +
           2.0f * kFxButtonPadX;
}

std::vector<FxUiControl> fx_collect_ui_controls(const Renderer &renderer,
                                                const FxPluginDesc &desc,
                                                const FxEntry &fx,
                                                float max_w,
                                                const std::string &file_label) {
    std::vector<FxUiControl> controls;
    controls.reserve(desc.controls.size() + 1);

    auto value_for = [&fx](const FxControlDesc &control) {
        for (const FxPort &port : fx.ports) {
            if (port.symbol == control.symbol) return static_cast<float>(port.value);
        }
        return control.default_value;
    };

    const float button_h =
        renderer.text_height(FontId::Small) + 2.0f * kFxButtonPadY;
    for (const FxControlDesc &control : desc.controls) {
        FxUiControl item;
        item.control = &control;

        if (!control.scale_points.empty()) {
            item.kind = FxUiControlKind::Scale;
            const std::string current =
                control.name + ": " + fx_format_g(value_for(control));
            float widest = renderer.text_width(current.c_str(), FontId::Small);
            for (const FxScalePointDesc &point : control.scale_points) {
                widest = std::max(widest, fx_scale_button_width(renderer, point));
            }
            item.pref_w = widest;
            const std::size_t count = control.scale_points.size();
            item.pref_h = 20.0f + static_cast<float>(count) * button_h +
                          std::max<std::size_t>(0, count - 1) * kFxButtonGap;
        } else if (control.toggled || control.trigger) {
            item.kind = FxUiControlKind::Toggle;
            item.pref_w = renderer.text_width(control.name.c_str(), FontId::Small) +
                          24.0f + 2.0f * kFxCellPadX;
            item.pref_h = 24.0f + 2.0f * kFxButtonPadY;
        } else if (control.max_value > control.min_value) {
            item.kind = FxUiControlKind::Fader;
            item.pref_w = kFxFaderCardWidth;
            item.pref_h = kFxFaderCardHeight;
        } else {
            item.kind = FxUiControlKind::Label;
            item.pref_w = renderer.text_width(control.name.c_str(), FontId::Small) +
                          2.0f * kFxCellPadX;
            item.pref_h = 20.0f + 2.0f * kFxButtonPadY;
        }
        item.pref_w = std::min(item.pref_w, max_w);
        controls.push_back(item);
    }

    if (desc.accepts_path && !file_label.empty()) {
        FxUiControl file;
        file.kind = FxUiControlKind::File;
        file.pref_w = renderer.text_width(file_label.c_str(), FontId::Small) +
                      2.0f * kFxButtonPadX;
        file.pref_w = std::min(file.pref_w, max_w);
        file.pref_h = 28.0f + 2.0f * kFxButtonPadY;
        controls.push_back(file);
    }

    std::stable_partition(controls.begin(), controls.end(),
                          [](const FxUiControl &item) {
                              return item.kind == FxUiControlKind::Fader;
                          });
    return controls;
}

void fx_layout_fader_cards(std::vector<FxUiControl> &controls,
                           std::size_t begin, std::size_t end, float x0,
                           float width, float gap) {
    float x = x0;
    float y = 0.0f;
    for (std::size_t i = begin; i < end; ++i) {
        FxUiControl &item = controls[i];
        if (x > x0 && x + item.pref_w > x0 + width) {
            x = x0;
            y += kFxFaderCardHeight + gap;
        }
        item.x = x;
        item.y = y;
        item.w = std::min(item.pref_w, width);
        item.h = kFxFaderCardHeight;
        x += item.w + gap;
    }
}

void fx_layout_discrete_controls(std::vector<FxUiControl> &controls,
                                 std::size_t begin, std::size_t end, float x0,
                                 float width, float gap) {
    float x = x0;
    float y = 0.0f;
    float row_h = 0.0f;
    for (std::size_t i = begin; i < end; ++i) {
        FxUiControl &item = controls[i];
        if (x > x0 && x + item.pref_w > x0 + width) {
            x = x0;
            y += row_h + gap;
            row_h = 0.0f;
        }
        item.x = x;
        item.y = y;
        item.w = std::min(item.pref_w, width);
        item.h = item.pref_h;
        row_h = std::max(row_h, item.h);
        x += item.w + gap;
    }
}

/* Flat right-pointing marker for the selected FX chain entry. It sits inside
 * the name's left padding, so active and inactive names share one origin. */
void draw_fx_chain_marker(Renderer &renderer, const Rect &r) {
    const float width = std::min(r.w, kFxChainMarkerWidth);
    const float height = std::min(r.h, 14.0f);
    const float center_y = r.y + r.h * 0.5f;
    const int columns = std::max(1, static_cast<int>(std::floor(width)));
    for (int column = 0; column < columns; ++column) {
        const float taper =
            1.0f - static_cast<float>(column) / static_cast<float>(columns);
        const float half_h = std::max(0.5f, taper * height * 0.5f);
        renderer.rectf(rect(std::floor(r.x) + static_cast<float>(column),
                            std::floor(center_y - half_h), 1.0f,
                            std::max(1.0f, std::ceil(half_h * 2.0f))),
                       kThemeAccentBlue);
    }
}

Rect ruler_scroll_button_rect(const App &app, bool right) {
    constexpr float kButton = 28.0f;
    const float y = app.layout.ruler.y + 6.0f;
    if (!right) {
        return rect(app.layout.ruler.x - kButton - 10.0f, y,
                    kButton, kButton);
    }
    return rect(app.layout.toolbar.w - 10.0f - kButton, y,
                kButton, kButton);
}

void scroll_ruler_page(App &app, bool right) {
    const float page = app.arrangement.visible_beats(
                           static_cast<int>(app.layout.ruler.w)) *
                       0.5f;
    const float direction = right ? 1.0f : -1.0f;
    app.arrangement.set_scroll_beats(app.arrangement.scroll_beats() +
                                     direction * page);
    app.arrangement.clamp_scroll(static_cast<int>(app.layout.arrange.w),
                                 app.layout.arrange.h);
    app.static_dirty = true;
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
                          app.fx.param_scroll_target_px = 0.0f;
                          app.fx.plugin_scroll_target_px = 0.0f;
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
            std::vector<std::string> input_sources = input_source_base;
            if (display != "<Select Input>" &&
                std::find(input_sources.begin(), input_sources.end(), display) ==
                    input_sources.end()) {
                input_sources.insert(input_sources.begin() + 1, display);
            }
            ui.menu(input_id.c_str(), display.c_str(),
                    rect(sidebar_x, row_y + kTrackInputTopOffset,
                         sidebar_w - 2.0f * kTrackSidebarInset, 28.0f),
                    input_popup.c_str());

            if (ui.popup_open(input_popup.c_str())) {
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
        /* Pan and Vol share one measured label column, so both faders start
         * at the same x. Drawing labels separately keeps them aligned with the
         * delete and collapse buttons without making the label clickable. */
        const float track_label_w =
            std::max(app.renderer.text_width("Pan", FontId::Small),
                     app.renderer.text_width("Vol", FontId::Small)) +
            kTrackSliderLabelGap;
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
                      app.fx.param_scroll_target_px = 0.0f;
                      app.fx.plugin_scroll_target_px = 0.0f;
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

        std::vector<std::string> names;
        std::vector<IconId> icons;
        names.reserve(app.files.entries.size());
        icons.reserve(app.files.entries.size());
        int selected_index = -1;
        for (std::size_t i = 0; i < app.files.entries.size(); ++i) {
            const FileEntry &entry = app.files.entries[i];
            names.push_back(entry.name);
            icons.push_back(entry.is_dir
                                ? IconId::Folder
                                : (has_wav_extension(entry.name) ? IconId::Wave
                                                                 : IconId::File));
            if (entry.path == app.files.selected) {
                selected_index = static_cast<int>(i);
            }
        }
        if (names.empty()) names.push_back("(empty folder)");
        ui.list("file.browser.list", names, icons, selected_index,
                rect(panel.x + 4.0f, panel.y + 36.0f,
                     panel.w - 8.0f, std::max(40.0f, panel.h - 62.0f)));

        const char *footer = app.files.status.empty()
            ? (app.files.chooser ? "Double-click a file to select"
                                 : "Double-click a .wav to insert")
            : app.files.status.c_str();
        ui.button("file.browser.status", footer,
                  rect(panel.x + 4.0f, panel.y + panel.h - 22.0f,
                       panel.w - 8.0f, 18.0f));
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
             * below the labels before the panels start. */
            const float section_label_y = body.y + 42.0f;
            const float top_y = section_label_y + 26.0f;
            const float panel_h = std::max(60.0f, plugins_y - top_y - 26.0f);
            const float chain_w = 340.0f;
            const Rect chain_rect = rect(body.x + 4.0f, top_y, chain_w, panel_h);
            const Rect params_rect = rect(body.x + chain_w + 10.0f, top_y,
                                          std::max(120.0f, body.w - chain_w - 14.0f),
                                          panel_h);
            const Rect plugins_rect = rect(body.x + 4.0f, plugins_y,
                                           body.w - 8.0f, plugins_h);

            Widget &chain_bg = ui.button("fx.rack.chain.bg", "", chain_rect);
            chain_bg.enabled = false;
            chain_bg.transparent = true;
            Widget &params_bg = ui.button("fx.rack.params.bg", "", params_rect);
            params_bg.enabled = false;
            params_bg.transparent = true;
            Widget &plugins_bg = ui.button("fx.rack.plugins.bg", "", plugins_rect);
            plugins_bg.enabled = false;
            plugins_bg.transparent = true;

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
                const Rect name_area = rect(chain_rect.x + 38.0f, row_y,
                                            chain_rect.w - 112.0f, 24.0f);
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
                               rect(chain_rect.x + chain_rect.w - 70.0f, row_y,
                                    26.0f, 24.0f),
                               [&app, i](Widget &) { move_fx_up(app, static_cast<int>(i)); });
                ui.icon_button(("fx.remove." + key).c_str(), IconId::Close,
                               rect(chain_rect.x + chain_rect.w - 38.0f, row_y,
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
                std::size_t fader_end = 0;
                while (fader_end < controls.size() &&
                       controls[fader_end].kind == FxUiControlKind::Fader) {
                    ++fader_end;
                }
                const bool has_discrete = fader_end < controls.size();
                const float fader_area = fader_end > 0 && has_discrete
                    ? static_cast<float>(static_cast<int>(avail_w) * 70 / 100)
                    : avail_w;
                fx_layout_fader_cards(controls, 0, fader_end, 0.0f, fader_area,
                                      kFxFaderGap);
                if (has_discrete) {
                    fx_layout_discrete_controls(
                        controls, fader_end, controls.size(),
                        fader_area + kFxGroupGap,
                        std::max(40.0f, avail_w - fader_area - kFxGroupGap),
                        kFxControlGap);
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
                app.fx.param_scroll_px = std::max(
                    0.0f, std::min(app.fx.param_scroll_px, param_scroll_max));
                app.fx.param_scroll_target_px = std::max(
                    0.0f, std::min(app.fx.param_scroll_target_px,
                                   param_scroll_max));

                /* The legacy panel adds its 6px container padding before the
                 * 12px cell padding used by the control collector. Its scroll
                 * offset then shifts all controls inside the panel. */
                const float origin_x = params_rect.x + 6.0f;
                const float origin_y = params_rect.y + 6.0f -
                                       app.fx.param_scroll_px;
                const std::string id_prefix =
                    "fx.param." +
                    std::to_string(app.fx.master ? 0 : app.fx.track) + "." +
                    std::to_string(selected_index) + ".";
                const float scale_button_h =
                    app.renderer.text_height(FontId::Small) + 2.0f * kFxButtonPadY;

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
                            origin_x + item.x + (item.w - kFxFaderWidth) * 0.5f;
                        const float track_y =
                            origin_y + item.y + kFxFaderTopMargin;
                        const float track_h =
                            item.h - kFxFaderTopMargin - kFxFaderBottomMargin;
                        const Rect track = fx_clip_to_panel(
                            rect(track_x, track_y, kFxFaderWidth, track_h),
                            params_rect);
                        if (track.w <= 0.0f || track.h <= 0.0f) break;
                        const int precision = control->logarithmic ? 0 : -3;
                        const std::string caption = fx_ellipsize(
                            app.renderer, control->name,
                            kFxFaderCardWidth - 4.0f);
                        ui.vslider(
                            id.c_str(), caption.c_str(),
                            track,
                            control->min_value, control->max_value, current,
                            [&app, fx, control](Widget &widget) {
                                set_fx_port(app, fx, *control, widget.value);
                            },
                            precision, control->logarithmic,
                            control->step_value);
                        break;
                    }
                    case FxUiControlKind::Toggle: {
                        const float current =
                            port_value_for(*control, control->default_value);
                        const Rect box = fx_clip_to_panel(
                            rect(origin_x + item.x, origin_y + item.y,
                                 item.w, 24.0f),
                            params_rect);
                        if (box.w <= 0.0f || box.h <= 0.0f) break;
                        ui.toggle(
                            id.c_str(), control->name.c_str(),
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
                        const Rect caption = fx_clip_to_panel(
                            rect(origin_x + item.x, origin_y + item.y,
                                 item.w, 18.0f),
                            params_rect);
                        if (caption.w > 0.0f && caption.h > 0.0f) {
                            add_dim_label(
                                (id + ".value").c_str(),
                                (control->name + ": " + fx_format_g(current)).c_str(),
                                caption, FontId::Small);
                        }
                        float width = 0.0f;
                        for (const FxScalePointDesc &point : control->scale_points) {
                            width = std::max(width,
                                             fx_scale_button_width(app.renderer, point));
                        }
                        width = std::max(kFxFaderWidth,
                                         std::min(width, item.w - 4.0f));
                        float y = origin_y + item.y + 20.0f;
                        for (const FxScalePointDesc &point : control->scale_points) {
                            const Rect box = fx_clip_to_panel(
                                rect(origin_x + item.x, y, width,
                                     scale_button_h),
                                params_rect);
                            if (box.w > 0.0f && box.h > 0.0f) {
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
                            }
                            y += scale_button_h + kFxButtonGap;
                        }
                        break;
                    }
                    case FxUiControlKind::Label: {
                        const Rect box = fx_clip_to_panel(
                            rect(origin_x + item.x, origin_y + item.y,
                                 item.w, 20.0f),
                            params_rect);
                        if (box.w > 0.0f && box.h > 0.0f) {
                            add_dim_label(id.c_str(), control->name.c_str(), box);
                        }
                        break;
                    }
                    case FxUiControlKind::File: {
                        const Rect box = fx_clip_to_panel(
                            rect(origin_x + item.x, origin_y + item.y,
                                 item.w, 28.0f),
                            params_rect);
                        if (box.w <= 0.0f || box.h <= 0.0f) break;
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

                if (param_scroll_max > 0.0f) {
                    ui.scrollbar(
                        "fx.params.scroll",
                        rect(params_rect.x + params_rect.w - 12.0f,
                             params_rect.y, 12.0f, params_rect.h),
                        app.fx.param_scroll_px, 0.0f, param_scroll_max, true,
                        [&app](Widget &widget) {
                            app.fx.param_scroll_px = widget.value;
                            app.fx.param_scroll_target_px = widget.value;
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
            app.fx.plugin_scroll_target_px = std::max(
                0.0f, std::min(app.fx.plugin_scroll_target_px,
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
                        const Rect box = fx_clip_to_panel(
                            rect(plugins_inner.x +
                                     static_cast<float>(col) * static_cast<float>(kFxPluginItemWidth + kFxPluginItemGap),
                                 plugins_inner.y -
                                     app.fx.plugin_scroll_px +
                                     static_cast<float>(row) *
                                          static_cast<float>(kFxPluginItemPitch),
                                 static_cast<float>(kFxPluginItemWidth),
                                  static_cast<float>(kFxPluginItemHeight)),
                            plugins_rect);
                        if (box.w <= 0.0f || box.h <= 0.0f) continue;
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

                if (plugin_grid.scroll_max_px > 0) {
                    ui.scrollbar(
                        "fx.plugins.scroll",
                        rect(plugins_rect.x + plugins_rect.w - 12.0f,
                             plugins_rect.y, 12.0f, plugins_rect.h),
                        app.fx.plugin_scroll_px, 0.0f,
                        static_cast<float>(plugin_grid.scroll_max_px), true,
                        [&app](Widget &widget) {
                            app.fx.plugin_scroll_px = widget.value;
                            app.fx.plugin_scroll_target_px = widget.value;
                        },
                        plugin_grid.visible_ratio);
                }
            }
        }
        ui.end_popup();
    }

    if (!app.status.empty() && glfwGetTime() < app.status_until) {
        const float width = std::min(520.0f, toolbar.w - 40.0f);
        ui.button("status.toast", app.status.c_str(),
                  rect(toolbar.w * 0.5f - width * 0.5f,
                       toolbar.h + 8.0f, width, 26.0f));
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

void rebuild_static_layer(App &app) {
    app.arrangement.sync_from_project(app.project, app.editor->selection(),
                                      app.project.tempo);
    app.arrangement.clamp_scroll(static_cast<int>(app.layout.arrange.w),
                                 app.layout.arrange.h);
    if (app.fbo.ok()) {
        app.fbo.begin();
        app.renderer.begin();
        draw_static_scene(app.renderer, app.arrangement, app.layout);
        app.renderer.flush();
        app.fbo.end();
    }
    app.static_dirty = false;
}

void handle_arrange_gestures(App &app, GLFWwindow *window, float mouse_x,
                             float mouse_y, bool mouse_down, bool clicked,
                             bool released) {
    Editor &editor = *app.editor;
    const bool over_ruler_button =
        point_in(ruler_scroll_button_rect(app, false), mouse_x, mouse_y) ||
        point_in(ruler_scroll_button_rect(app, true), mouse_x, mouse_y);
    const bool over_ruler =
        !over_ruler_button && point_in(app.layout.ruler, mouse_x, mouse_y);
    const bool over_arrange = point_in(app.layout.arrange, mouse_x, mouse_y);
    const bool additive =
        glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    const bool bypass_snap =
        glfwGetKey(window, GLFW_KEY_LEFT_ALT) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;

    if (clicked && over_ruler) {
        const int marker = loop_marker_at(app, mouse_x, mouse_y);
        if (marker != 0) {
            app.loop_drag_marker = marker;
            app.loop_drag_original = app.project.loop;
            app.loop_drag_preview = app.project.loop;
        } else {
            app.ruler_scrubbing = true;
            seek_to_x(app, mouse_x);
        }
    } else if (clicked && over_arrange) {
        if (detect_double_click_midi(app, mouse_x, mouse_y)) return;
        const ClipHit hit = hit_test_clip(app, mouse_x, mouse_y, additive);
        if (hit.valid()) {
            editor.select_or_focus_clip(hit.track_id, hit.clip_id, additive);
            app.static_dirty = true;
            editor.begin_clip_drag(hit.track_id, hit.clip_id, hit.mode,
                                   time_at_x(app, mouse_x));
        } else {
            app.rubber_band_pressed = true;
            app.rubber_band_dragging = false;
            app.rubber_additive = additive;
            app.rubber_start_x = mouse_x;
            app.rubber_start_y = mouse_y;
            app.rubber_end_x = mouse_x;
            app.rubber_end_y = mouse_y;
            app.overlay.selecting = false;
            app.overlay.selection_rect = rect(mouse_x, mouse_y, 0.0f, 0.0f);
        }
    }

    if (mouse_down && app.ruler_scrubbing) seek_to_x(app, mouse_x);

    if (mouse_down && app.loop_drag_marker != 0) {
        update_loop_drag(app, mouse_x);
    }

    if (mouse_down && editor.dragging()) {
        if (editor.drag_clip_to(time_at_x(app, mouse_x), bypass_snap) != kEditNone) {
            app.static_dirty = true;
        }
    }

    if (mouse_down && app.rubber_band_pressed) {
        const float dx = mouse_x - app.rubber_start_x;
        const float dy = mouse_y - app.rubber_start_y;
        if (!app.rubber_band_dragging && dx * dx + dy * dy >= 9.0f) {
            app.rubber_band_dragging = true;
        }
        if (app.rubber_band_dragging) {
            const Rect &a = app.layout.arrange;
            app.rubber_end_x = clampf(mouse_x, a.x, a.x + a.w);
            app.rubber_end_y = clampf(mouse_y, a.y, a.y + a.h);
            app.overlay.selection_rect = clamp_rect(
                normalized_rect(app.rubber_start_x, app.rubber_start_y,
                                app.rubber_end_x, app.rubber_end_y),
                a);
            app.overlay.selecting = app.overlay.selection_rect.w > 0.0f &&
                                    app.overlay.selection_rect.h > 0.0f;
        }
    }

    if (released) {
        if (editor.dragging()) {
            apply_edit_flags(app, editor.end_clip_drag());
        }
        finish_rubber_band(app);
        finish_loop_drag(app);
        app.ruler_scrubbing = false;
    }
}

void scroll_callback(GLFWwindow *window, double xoffset, double yoffset) {
    App *app = app_from_window(window);
    if (!app) return;

    float fx = 0.0f;
    float fy = 0.0f;
    frame_mouse_position(window, *app, &fx, &fy);

    /* All scrollable surfaces use natural wheel direction: wheel-up moves
     * toward earlier content. The FX panel itself scrolls in pixels, as in
     * the legacy microui container. */
    if (app->ui.popup_open("fx.rack") &&
        point_in(fx_plugins_rect(*app), fx, fy)) {
        const FxPluginGrid grid = fx_plugin_grid(*app);
        const float delta = yoffset > 0.0 ? -4.0f
                            : (yoffset < 0.0 ? 4.0f : 0.0f);
        app->fx.plugin_scroll_target_px = std::max(
            0.0f, std::min(app->fx.plugin_scroll_target_px + delta,
                           static_cast<float>(grid.scroll_max_px)));
        return;
    }

    if (app->midi && app->midi->is_open()) {
        const bool shift =
            glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
            glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
        app->midi->wheel(yoffset, shift);
        return;
    }

    if (app->ui.wheel(xoffset, yoffset)) return;
    if (!app->editor || app->ui.any_popup_open()) return;

    const Rect &a = app->layout.arrange;
    const bool over_time_surface =
        point_in(a, fx, fy) || point_in(app->layout.ruler, fx, fy) ||
        point_in(app->layout.track_headers, fx, fy);
    if (!over_time_surface) return;

    Arrangement &arr = app->arrangement;
    const bool zoom =
        glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
        glfwGetKey(window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
    if (zoom && (yoffset != 0.0 || xoffset != 0.0)) {
        /* Legacy zoom is a fixed 3% per wheel notch (no acceleration) and
         * wheel-up zooms in. Keep the beat under the pointer anchored. */
        const double amount = yoffset != 0.0 ? yoffset : xoffset;
        const float local_x = clampf(fx - a.x, 0.0f, a.w);
        const double anchor_beat =
            arr.scroll_beats() + static_cast<double>(local_x / arr.pixels_per_beat());
        const float factor = amount > 0.0 ? 1.03f : 1.0f / 1.03f;
        arr.set_pixels_per_beat(arr.pixels_per_beat() * factor);
        const double new_scroll =
            anchor_beat - static_cast<double>(local_x / arr.pixels_per_beat());
        arr.set_scroll_beats(static_cast<float>(new_scroll));
    } else if (xoffset != 0.0 ||
               ((glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                 glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS) &&
                yoffset != 0.0)) {
        const float units = xoffset != 0.0 ? static_cast<float>(xoffset)
                                           : static_cast<float>(yoffset);
        const float pan = units * 40.0f / arr.pixels_per_beat();
        arr.add_scroll_beats_smooth(-pan);
    } else if (yoffset != 0.0 &&
               (point_in(a, fx, fy) ||
                point_in(app->layout.track_headers, fx, fy))) {
        arr.add_vertical_scroll_smooth(
            -static_cast<float>(yoffset) * arr.track_height(0) * 0.5f, a.h);
    } else {
        return;
    }

    arr.clamp_scroll(static_cast<int>(a.w), a.h);
    app->static_dirty = true;
}

void write_ppm_screenshot(const char *path, int width, int height) {
    if (!path || path[0] == '\0' || width <= 0 || height <= 0) return;

    std::vector<unsigned char> pixels(
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());

    FILE *file = std::fopen(path, "wb");
    if (!file) {
        std::fprintf(stderr, "Could not write screenshot: %s\n", path);
        return;
    }
    std::fprintf(file, "P6\n%d %d\n255\n", width, height);
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 3u;
    for (int y = height - 1; y >= 0; --y) {
        std::fwrite(pixels.data() + static_cast<std::size_t>(y) * row_bytes,
                    1, row_bytes, file);
    }
    std::fclose(file);
}

} // namespace

int main(int argc, char **argv) {
    glfwSetErrorCallback(error_callback);
    if (glfwInit() != GLFW_TRUE) {
        std::fprintf(stderr, "Failed to initialize GLFW\n");
        return EXIT_FAILURE;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

    GLFWwindow *window = glfwCreateWindow(1680, 940,
                                          "Neowave - Retained UI",
                                          nullptr, nullptr);
    if (!window) {
        std::fprintf(stderr, "Failed to create GLFW window\n");
        glfwTerminate();
        return EXIT_FAILURE;
    }

    App app;
    app.window = window;
    app.audio = nw_audio_create();
    if (!app.audio) {
        std::fprintf(stderr, "Failed to create audio engine\n");
        glfwDestroyWindow(window);
        glfwTerminate();
        return EXIT_FAILURE;
    }

    if (argc > 1) {
        std::string error;
        if (load_project(argv[1], &app.project, &error)) {
            std::printf("Loaded project: %s\n", argv[1]);
        } else {
            std::fprintf(stderr, "Could not load %s: %s\n", argv[1],
                         error.c_str());
            app.project = make_empty_project();
        }
    } else {
        app.project = make_empty_project();
    }
    if (std::getenv("NEOWAVE_TEST_DEMO")) populate_demo_project(app.project);

    app.editor = std::make_unique<Editor>(&app.project);
    app.midi = std::make_unique<MidiEditor>(&app.project);
    app.bridge = std::make_unique<AudioBridge>(app.audio);
    std::string publish_error;
    if (!app.bridge->publish(app.project, &publish_error)) {
        std::fprintf(stderr, "Could not publish audio snapshot: %s\n",
                     publish_error.c_str());
    }
    app.tempo_text = format_tempo(app.project.tempo);
    sync_metronome_samples(app);
    nw_audio_set_metronome(app.audio, app.metronome);
    apply_track_inputs(app);
    bind_ui_shortcuts(app);
    load_fx_plugins(app);
    refresh_recent_projects(app);

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    glfwSetWindowSizeLimits(window, 640, 360, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwSetWindowUserPointer(window, &app);
    glfwSetKeyCallback(window, key_callback);
    glfwSetCharCallback(window, char_callback);
    glfwSetMouseButtonCallback(window, mouse_button_callback);
    glfwSetScrollCallback(window, scroll_callback);

    std::string asset_error;
    if (!app.renderer.init_fonts(&asset_error)) {
        std::fprintf(stderr,
                     "Theme fonts unavailable (%s); using bitmap fallback\n",
                     asset_error.c_str());
    } else if (!asset_error.empty()) {
        std::fprintf(stderr, "Theme asset warning: %s\n", asset_error.c_str());
    }

    glfwGetFramebufferSize(window, &app.fb_width, &app.fb_height);
    if (app.fb_width <= 0) app.fb_width = 1680;
    if (app.fb_height <= 0) app.fb_height = 940;

    app.layout = compute_layout(app.fb_width, app.fb_height);
    if (!app.fbo.init(app.fb_width, app.fb_height)) {
        std::fprintf(stderr,
                     "FBO cache unavailable; falling back to full static redraw\n");
    }

    setup_projection(app.fb_width, app.fb_height);
    app.last_time = glfwGetTime();

    /* Legacy-compatible debug hooks. They run after the layout is valid so
     * popups and preset MIDI edits can use real frame coordinates. */
    if (const char *tracks = std::getenv("NEOWAVE_TEST_TRACKS")) {
        const int count = std::atoi(tracks);
        for (int i = 0; i < count && i < MAX_TRACKS; ++i) add_track_now(app);
    }

    if (const char *fx = std::getenv("NEOWAVE_TEST_FX")) {
        if (app.project.tracks.empty()) add_track_now(app);
        if (!app.project.tracks.empty()) {
            app.fx.open = true;
            app.fx.master = false;
            app.fx.track = app.project.tracks.front().id;
            app.fx.param_scroll_px = 0.0f;
            app.fx.plugin_scroll_px = 0.0f;
            app.fx.param_scroll_target_px = 0.0f;
            app.fx.plugin_scroll_target_px = 0.0f;
            const std::string uri =
                std::strcmp(fx, "polysynth") == 0
                    ? "https://grumpydog.dev/plugins/polysynth" : fx;
            add_fx(app, uri);
            std::vector<FxEntry> *chain =
                fx_chain_for(app, false, app.fx.track);
            if (chain && !chain->empty()) {
                chain->front().enabled = true;
                find_track_model(app, app.fx.track)->selected_fx_index = 0;
                publish_project(app);
            }
            app.ui.close_all_popups();
            app.ui.open_popup("fx.rack", fx_rack_rect(app), true, PopupSurface::Panel);
        }
    }

    if (const char *midi_mode = std::getenv("NEOWAVE_TEST_MIDI")) {
        StableId track_id = kInvalidStableId;
        StableId clip_id = kInvalidStableId;
        for (const TrackModel &track : app.project.tracks) {
            for (const ClipModel &clip : track.clips) {
                if (clip.kind == ClipKind::Midi) {
                    track_id = track.id;
                    clip_id = clip.id;
                    break;
                }
            }
            if (clip_id != kInvalidStableId) break;
        }
        if (clip_id == kInvalidStableId && !app.project.tracks.empty()) {
            ClipModel clip = make_demo_midi_clip(&app.project, 0.0, 4.0);
            clip_id = clip.id;
            track_id = app.project.tracks.front().id;
            std::string error;
            apply_edit_flags(app, app.editor->add_clip(track_id, clip, &error));
            if (!error.empty()) {
                std::fprintf(stderr, "MIDI test clip failed: %s\n", error.c_str());
            }
        }
        if (clip_id != kInvalidStableId) {
            app.midi_ui.context_track_id = track_id;
            app.midi_ui.context_clip_id = clip_id;
            app.midi_ui.context_time = 0.0;
            if (std::strcmp(midi_mode, "menu") == 0) {
                const float x = static_cast<float>(app.fb_width) * 0.35f;
                const float y = static_cast<float>(app.fb_height) * 0.45f;
                app.midi_ui.context_x = x;
                app.midi_ui.context_y = y;
                app.ui.open_popup("midi.context",
                                  rect(x, y, 190.0f, 84.0f), false);
            } else if (std::strcmp(midi_mode, "bounce") == 0) {
                bounce_midi_context_clip(app);
            } else {
                open_midi_editor(app, track_id, clip_id);
                if (std::getenv("NEOWAVE_TEST_PREVIEW")) {
                    start_midi_preview(app);
                }
                if (const char *seek = std::getenv("NEOWAVE_TEST_SEEK")) {
                    float sx = 0.0f;
                    float sy = 0.0f;
                    if (std::sscanf(seek, "%f,%f", &sx, &sy) == 2) {
                        handle_midi_input_result(app, app.midi->mouse_down(sx, sy));
                        handle_midi_input_result(app, app.midi->mouse_up(sx, sy));
                    }
                }
                if (const char *hover = std::getenv("NEOWAVE_TEST_HOVER")) {
                    float hx = 0.0f;
                    float hy = 0.0f;
                    if (std::sscanf(hover, "%f,%f", &hx, &hy) == 2) {
                        handle_midi_input_result(app, app.midi->mouse_move(hx, hy));
                        glfwSetCursorPos(window, hx, hy);
                    }
                }
            }
        }
    }

    if (const char *clicks = std::getenv("NEOWAVE_TEST_CLICK")) {
        float v[16] = {};
        const int n = std::sscanf(clicks,
                                  "%f,%f,%f,%f,%f,%f,%f,%f,"
                                  "%f,%f,%f,%f,%f,%f,%f,%f",
                                  &v[0], &v[1], &v[2], &v[3],
                                  &v[4], &v[5], &v[6], &v[7],
                                  &v[8], &v[9], &v[10], &v[11],
                                  &v[12], &v[13], &v[14], &v[15]);
        const int pairs = std::min(n / 2, 8);
        app.test_clicks.reserve(static_cast<std::size_t>(pairs));
        for (int i = 0; i < pairs; ++i) {
            app.test_clicks.emplace_back(v[i * 2], v[i * 2 + 1]);
        }
    }

    if (std::getenv("NEOWAVE_TEST_FILES")) toggle_file_browser(app);

    const char *screenshot_path = std::getenv("NEOWAVE_SCREENSHOT");
    const char *screenshot_frame_env = std::getenv("NEOWAVE_SCREENSHOT_FRAME");
    const unsigned long screenshot_frame = screenshot_frame_env
        ? static_cast<unsigned long>(std::max(0, std::atoi(screenshot_frame_env)))
        : 3UL;
    if (screenshot_path) {
        /* Screenshot runs must not inherit hover state from the desktop
         * cursor position left over from earlier interactive sessions. */
        glfwSetCursorPos(window, 0.0, 0.0);
    }

    while (glfwWindowShouldClose(window) == GLFW_FALSE) {
        app.ui_click_consumed = false;
        glfwPollEvents();
        ++app.frame;

        bool synthetic_click = false;
        bool synthetic_press = false;
        float synthetic_x = 0.0f;
        float synthetic_y = 0.0f;
        bool synthetic_down = false;
        for (std::size_t i = 0; i < app.test_clicks.size(); ++i) {
            const unsigned long press_frame = 8UL +
                static_cast<unsigned long>(i) * 12UL;
            const unsigned long release_frame = press_frame + 2UL;
            if (app.frame < press_frame || app.frame > release_frame) continue;
            synthetic_click = true;
            synthetic_press = app.frame == press_frame;
            synthetic_x = app.test_clicks[i].first;
            synthetic_y = app.test_clicks[i].second;
            synthetic_down = app.frame < release_frame;
            break;
        }

        int fb_width = 0;
        int fb_height = 0;
        glfwGetFramebufferSize(window, &fb_width, &fb_height);
        if (fb_width <= 0 || fb_height <= 0) continue;

        if (fb_width != app.fb_width || fb_height != app.fb_height) {
            app.fb_width = fb_width;
            app.fb_height = fb_height;
            app.fbo.resize(fb_width, fb_height);
            app.layout = compute_layout(fb_width, fb_height);
            setup_projection(fb_width, fb_height);
            app.static_dirty = true;
        }

        const double now = glfwGetTime();
        double dt = now - app.last_time;
        app.last_time = now;
        if (dt < 0.0) dt = 0.0;
        if (dt > 0.1) dt = 0.1;

        if (synthetic_press) {
            handle_file_browser_press(app, synthetic_x, synthetic_y, now);
        }

        nw::perf_begin_sample();
        sync_metronome_samples(app);
        nw_audio_update(app.audio, dt);
        if (app.bridge) app.bridge->reclaim();
        nw::perf_end_sample("publish");

        if (now - app.last_input_refresh >= 1.0) {
            nw_audio_refresh_input_ports(app.audio);
            app.last_input_refresh = now;
        }
        if (app.recording) {
            const bool publish_record =
                now - app.last_record_publish >= 0.2;
            drain_recordings(app, publish_record);
        }

        nw::perf_begin_sample();
        if (app.midi && app.midi->is_open()) {
            app.midi->layout(app.fb_width, app.fb_height);
            app.midi->ease_scroll();
        }
        nw::perf_end_sample("midi_editor");

        NwAudioSnapshot snapshot{};
        nw_audio_snapshot(app.audio, &snapshot);
        const bool playing = snapshot.playing;
        const double playhead_time =
            display_time_from_snapshot(app, snapshot, now);
        if (app.loop_wrap_pending) {
            app.loop_wrap_pending = false;
            const float beat = static_cast<float>(
                app.arrangement.beat_from_time(app.project.loop.left));
            app.arrangement.set_scroll_beats(std::max(0.0f, beat));
            app.static_dirty = true;
        }

        int window_width = 0;
        int window_height = 0;
        glfwGetWindowSize(window, &window_width, &window_height);
        const float sx = window_width > 0
            ? static_cast<float>(app.fb_width) / static_cast<float>(window_width)
            : 1.0f;
        const float sy = window_height > 0
            ? static_cast<float>(app.fb_height) / static_cast<float>(window_height)
            : 1.0f;

        double mouse_x = 0.0;
        double mouse_y = 0.0;
        glfwGetCursorPos(window, &mouse_x, &mouse_y);
        float frame_x = static_cast<float>(mouse_x) * sx;
        float frame_y = static_cast<float>(mouse_y) * sy;
        if (synthetic_click) {
            frame_x = synthetic_x;
            frame_y = synthetic_y;
        }

        bool mouse_down =
            glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        if (synthetic_click) mouse_down = synthetic_down;
        const bool clicked = mouse_down && !app.prev_mouse_down;
        const bool released = !mouse_down && app.prev_mouse_down;
        const bool popup_open_at_press = app.ui.any_popup_open();

        const bool was_velocity_focused = midi_velocity_focused(app);

        if (app.midi && app.midi->is_open()) {
            if (app.midi_ui.input_blocked_until_release) {
                if (released) app.midi_ui.input_blocked_until_release = false;
            } else {
                const bool over_toolbar =
                    midi_toolbar_hit(app, frame_x, frame_y);
                MidiInputResult input;
                if (released) {
                    input = app.midi->mouse_up(frame_x, frame_y);
                } else if (clicked) {
                    if (!over_toolbar) {
                        input = app.midi->mouse_down(frame_x, frame_y);
                    }
                } else if (!over_toolbar) {
                    input = app.midi->mouse_move(frame_x, frame_y);
                }
                handle_midi_input_result(app, input);
            }
        }

        /* Ease queued wheel targets before layout/hit testing so the visible
         * scroll position matches what the user sees. */
        const bool arrangement_easing = app.arrangement.update_smooth_scroll(
            static_cast<int>(app.layout.arrange.w), app.layout.arrange.h);
        app.fx.param_scroll_px = ease_scroll_value(
            app.fx.param_scroll_px, app.fx.param_scroll_target_px);
        app.fx.plugin_scroll_px = ease_scroll_value(
            app.fx.plugin_scroll_px, app.fx.plugin_scroll_target_px);
        if (arrangement_easing) app.static_dirty = true;

        nw::perf_begin_sample();
        app.ui.begin(frame_x, frame_y, mouse_down, clicked, released);
        declare_ui(app);
        app.ui.end();

        if (app.midi && app.midi->is_open()) {
            if (was_velocity_focused && !midi_velocity_focused(app)) {
                commit_midi_velocity(app);
            }
            app.midi_ui.velocity_focused = midi_velocity_focused(app);
            if (app.midi->preview_on() && now >= app.midi_ui.preview_seek_until) {
                app.midi->set_playhead_tick(
                    nw_audio_preview_tick(app.audio));
            }
        } else {
            app.midi_ui.velocity_focused = false;
        }
        nw::perf_end_sample("ui");

        const bool in_file_browser =
            app.files.open && point_in(app.layout.file_browser, frame_x, frame_y);
        const bool click_consumed =
            app.ui_click_consumed || popup_open_at_press ||
            app.ui.any_popup_open() || in_file_browser ||
            app.ui.hovered_widget() != nullptr;

        if (clicked && !click_consumed &&
            point_in(app.layout.track_headers, frame_x, frame_y)) {
            const int track_index = track_at_y(app, frame_y, false);
            if (track_index >= 0) {
                set_primary_track(app, app.arrangement.track_id(track_index),
                                  false);
            }
        }

        handle_arrange_gestures(app, window, frame_x, frame_y, mouse_down,
                                clicked && !click_consumed, released);
        if (!app.ui.any_popup_open() && playing && !app.editor->dragging() &&
            !app.ruler_scrubbing) {
            autoscroll_to_playhead(app, playhead_time);
        }

        nw::perf_begin_sample();
        if (app.static_dirty) rebuild_static_layer(app);
        nw::perf_end_sample("static_rebuild");

        setup_projection(app.fb_width, app.fb_height);
        glClearColor(kThemeBgWindow.r, kThemeBgWindow.g,
                     kThemeBgWindow.b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        if (app.fbo.ok()) {
            app.fbo.draw();
        } else {
            app.renderer.begin();
            draw_static_scene(app.renderer, app.arrangement, app.layout);
            app.renderer.flush();
        }

        setup_projection(app.fb_width, app.fb_height);

        float meter_l = 0.0f;
        float meter_r = 0.0f;
        nw_audio_meters(app.audio, &meter_l, &meter_r);

        nw::perf_begin_sample();
        app.renderer.begin();
        draw_overlay(app.renderer, app.layout, app.arrangement, app.overlay,
                     playhead_time, meter_l, meter_r,
                     static_cast<float>(dt), playing);
        app.ui.draw(app.renderer);
        app.renderer.flush();
        nw::perf_end_sample("frame");

        if (screenshot_path && app.frame == screenshot_frame) {
            write_ppm_screenshot(screenshot_path, app.fb_width, app.fb_height);
        }

        glfwSwapBuffers(window);
        app.prev_mouse_down = mouse_down;
    }

    if (app.recording) finish_recording(app);
    if (app.midi && app.midi->is_open()) stop_midi_preview(app);
    if (app.bridge) app.bridge->unpublish();
    nw_audio_destroy(app.audio);
    app.bridge.reset();
    app.fbo.destroy();
    app.renderer.cleanup();
    nw::perf_dump();
    glfwDestroyWindow(window);
    glfwTerminate();
    return EXIT_SUCCESS;
}
