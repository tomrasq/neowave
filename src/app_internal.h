#ifndef NW_APP_INTERNAL_H
#define NW_APP_INTERNAL_H

#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include "audio/click_samples.h"
#include "audio/engine.h"
#include "audio/fx_runtime.h"
#include "audio/project_bridge.h"
#include "editor/editor.h"
#include "editor/midi_editor.h"
#include "io/app_settings.h"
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
#include "ui/wheel_acceleration.h"

namespace nw {
namespace app {

using namespace nw;
namespace fs = std::filesystem;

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

/* Host-side widget archetypes. Default keeps the legacy inference used by
 * unannotated plugins; knobs must be requested explicitly by the bundle. */
enum class FxWidgetKind {
    Default,
    Knob,
    Fader,
    HSlider,
    Radio,
    Select,
    Toggle,
    Button,
};

struct FxControlDesc {
    std::string symbol;
    std::string name;
    FxWidgetKind widget = FxWidgetKind::Default;
    std::string page = "Main";
    std::string group;
    std::string unit;
    int order = 0;
    int column = -1;
    int row = -1;
    bool hidden = false;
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
    std::vector<FileEntry> bookmarks;
    /* Bookmark paths are normalized once when loaded or changed. The UI only
     * performs set lookups against this index while drawing file rows. */
    std::unordered_set<std::string> bookmark_paths;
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

struct FileBrowserLayout {
    Rect bookmarks{};
    Rect separator{};
    Rect files{};
    Rect footer{};
};

struct FxUiState {
    bool open = false;
    bool master = false;
    StableId track = kInvalidStableId;
    /* FX panels scroll immediately in pixels, not widget rows. */
    float param_scroll_px = 0.0f;
    float plugin_scroll_px = 0.0f;
    /* Parameter content height, refreshed with the FX layout each frame. */
    float param_scroll_max_px = 0.0f;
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
    /* Raw wheel deltas are accelerated before reaching any scroll surface. */
    WheelAcceleration wheel_accel_x;
    WheelAcceleration wheel_accel_y;

    int fb_width = 0;
    int fb_height = 0;
    double last_time = 0.0;
    bool prev_mouse_down = false;
    bool ui_click_consumed = false;
    /* Set by GLFW callbacks during glfwPollEvents(); consumed by the frame loop. */
    bool ui_events_pending = false;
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

struct FxPluginGrid {
    int cols = 1;
    int rows = 0;
    int scroll_max_px = 0;
    float visible_ratio = 1.0f;
};

/* FX rack geometry: narrow vertical faders in a fixed-width card, discrete
 * controls in a right column, and a compact grid of parameter buttons. */
constexpr float kFxCellPadX = 12.0f;
constexpr float kFxControlGap = 32.0f;
constexpr float kFxButtonPadX = 12.0f;
constexpr float kFxButtonPadY = 4.0f;
constexpr float kFxButtonGap = 8.0f;
constexpr float kFxFaderWidth = 8.0f;
constexpr float kFxFaderCardWidth = 84.0f;
constexpr float kFxFaderTopMargin = 32.0f;
constexpr float kFxFaderBottomMargin = 22.0f;
constexpr float kFxFaderCardHeight = 164.0f;
constexpr float kFxFaderGap = 4.0f;
constexpr float kFxGroupGap = 16.0f;
constexpr float kFxGroupPadding = 8.0f;
constexpr float kFxGroupLabelH = 18.0f;
constexpr float kFxGroupLabelGap = 4.0f;
constexpr float kFxGroupItemGap = 8.0f;
constexpr float kFxGroupGapX = 18.0f;
constexpr float kFxGroupGapY = 18.0f;
constexpr float kFxKnobCellW = 56.0f;
constexpr float kFxKnobBodyH = 48.0f;
constexpr float kFxDiscreteCellW = 84.0f;
constexpr float kFxLabelLineH = 12.0f;
constexpr float kFxLabelGapY = 4.0f;
constexpr float kFxRegionGap = 12.0f;
constexpr float kFxChainPanelWidth = 340.0f;
constexpr float kFxChainNamePad = 20.0f;
constexpr float kFxChainMarkerWidth = kFxChainNamePad * 0.6f;

enum class FxUiControlKind {
    Fader,
    Knob,
    Toggle,
    Scale,
    Label,
    File,
};

struct FxUiGroup {
    std::string label;
    std::vector<std::size_t> items;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float label_x = 0.0f;
    float label_y = 0.0f;
    float label_w = 0.0f;
    float label_h = 0.0f;
};

struct FxUiControl {
    FxUiControlKind kind = FxUiControlKind::Label;
    const FxControlDesc *control = nullptr;
    /* The label is part of the control box: it is wrapped inside the fixed cell
     * width and contributes to pref_h/h instead of overflowing into the gap. */
    std::string label;
    std::vector<std::string> label_lines;
    float body_h = 0.0f;
    float pref_w = 0.0f;
    float pref_h = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

constexpr float kMinVolumeDb = -60.0f;

constexpr float kMaxVolumeDb = 6.0f;

/* Application-layer declarations shared by the split translation units. */
bool has_suffix(const std::string &value, const std::string &suffix);

ProjectModel make_empty_project();

App *app_from_window(GLFWwindow *window);

void apply_edit_flags(App &app, EditFlags flags);

void cancel_active_gestures(App &app);

bool point_in(const Rect &r, float x, float y);

float clampf(float value, float low, float high);

double display_time_from_snapshot(App &app, const NwAudioSnapshot &snapshot,
                                  double now);

void autoscroll_to_playhead(App &app, double display_time);

float gain_to_db(float gain);

float db_to_gain(float db);

TrackModel *find_track_model(App &app, StableId track_id);

void publish_project(App &app);

void publish_fx_edit(App &app);

void set_status(App &app, const std::string &message);

std::string format_tempo(double tempo);

void sync_metronome_samples(App &app);

bool frame_mouse_position(GLFWwindow *window, const App &app, float *out_x,
                          float *out_y);

ClipModel *find_clip_model(App &app, StableId track_id, StableId clip_id);

void apply_track_inputs(App &app);

bool start_recording(App &app);

void drain_recordings(App &app, bool publish_now);

void finish_recording(App &app);

void stop_transport(App &app);

bool midi_velocity_focused(const App &app);

bool midi_toolbar_hit(const App &app, float x, float y);

void stop_midi_preview(App &app);

void start_midi_preview(App &app);

void seek_midi_preview(App &app, int tick);

void reset_midi_preview(App &app);

void handle_midi_input_result(App &app, const MidiInputResult &result);

void handle_midi_key_result(App &app, const MidiKeyResult &result);

void commit_midi_velocity(App &app);

void close_midi_editor(App &app);

void open_midi_editor(App &app, StableId track_id, StableId clip_id);

void add_midi_clip_at_context(App &app);

void bounce_midi_context_clip(App &app);

void refresh_recent_projects(App &app);

void republish_after_load(App &app);

void save_project_now(App &app, const std::string &path);

void load_project_now(App &app, const std::string &path);

void export_mixdown_now(App &app, const std::string &path);

void open_project_popup(App &app, ProjectPopupMode mode);

void submit_project_popup(App &app);

void save_current_project(App &app);

void add_track_now(App &app);

void delete_track_now(App &app, StableId track_id);

void refresh_file_entries(App &app);

void load_file_bookmarks(App &app);

FileBrowserLayout file_browser_layout(const Rect &panel,
                                      std::size_t bookmark_count);

bool is_file_bookmarked(const App &app, const std::string &path);

void toggle_file_bookmark(App &app, const FileEntry &entry);

void remove_file_bookmark(App &app, std::size_t index);

void activate_file_bookmark(App &app, const FileEntry &entry);

void toggle_file_browser(App &app, bool chooser = false,
                         bool chooser_master = false,
                         StableId chooser_track = kInvalidStableId,
                         int chooser_fx_index = -1);

void open_file_browser_chooser(App &app, bool master, StableId track_id,
                               int fx_index);

void browse_to(App &app, const std::string &path);

bool has_wav_extension(const std::string &name);

void set_fx_path_value(App &app, StableId track_id, bool master, int index,
                       const std::string &path);

void activate_file_entry(App &app, const FileEntry &entry);

void handle_file_browser_press(App &app, float x, float y, double now);

void load_fx_plugins(App &app);

const FxPluginDesc *fx_plugin_for(const App &app, const std::string &uri);

std::string fx_plugin_name(const App &app, const FxEntry &fx);

std::vector<FxEntry> *fx_chain_for(App &app, bool master, StableId track_id);

std::vector<FxEntry> *fx_chain_for(App &app);

void add_fx(App &app, const std::string &uri);

void remove_fx(App &app, int index);

void move_fx_up(App &app, int index);

FxEntry *selected_fx(App &app);

void set_fx_port(App &app, FxEntry *fx, const FxControlDesc &control,
                 float value);

void set_track_mix(App &app, StableId track_id, const TrackMix &mix);

void set_master_volume(App &app, float db);

float beat_at_x(const App &app, float x);

double time_at_x(const App &app, float x);

int track_at_y(const App &app, float y, bool clamp_to_view);

ClipHit hit_test_clip(const App &app, float x, float y, bool additive = false);

bool detect_double_click_midi(App &app, float x, float y);

void mouse_button_callback(GLFWwindow *window, int button, int action,
                           int mods);

void window_refresh_callback(GLFWwindow *window);

void seek_to_x(App &app, float x);

double snap_time_to_grid(App &app, double seconds);

float loop_marker_x(const App &app, int marker);

int loop_marker_at(const App &app, float x, float y);

void update_loop_drag(App &app, float x);

void finish_loop_drag(App &app);

Rect normalized_rect(float x0, float y0, float x1, float y1);

void set_primary_track(App &app, StableId track_id,
                       bool clear_clips_when_same);

void finish_rubber_band(App &app);

UiKey ui_key_from_glfw(int key);

int ui_mods_from_glfw(int mods);

void bind_ui_shortcuts(App &app);

void key_callback(GLFWwindow *window, int key, int scancode, int action,
                  int mods);

void char_callback(GLFWwindow *window, unsigned int codepoint);

void setup_projection(int width, int height);

Rect project_popup_rect(const App &app);

Rect fx_rack_rect(const App &app);

Rect fx_plugins_rect(const App &app);

Rect fx_params_rect(const App &app);

void fx_scroll_params(App &app, double yoffset);

FxPluginGrid fx_plugin_grid(const App &app);

std::string fx_format_g(float value);

std::string fx_ellipsize(const Renderer &renderer, const std::string &text,
                         float max_w);

float fx_scale_button_width(const Renderer &renderer,
                            const FxScalePointDesc &point);

/* Drop group words already shown by the group heading, e.g. "Osc 1 Wave"
 * becomes "Wave" inside "Oscillator 1". */
std::string fx_display_label(const FxControlDesc &control);

std::vector<std::string> fx_wrap_label(const Renderer &renderer,
                                       const std::string &text, float max_w);

void fx_prepare_control_label(const Renderer &renderer, FxUiControl &item,
                              float width);

std::vector<FxUiControl> fx_collect_ui_controls(const Renderer &renderer,
                                                const FxPluginDesc &desc,
                                                const FxEntry &fx,
                                                float max_w,
                                                const std::string &file_label);

void fx_layout_fader_cards(std::vector<FxUiControl> &controls,
                           std::size_t begin, std::size_t end, float x0,
                           float width, float gap);

void fx_layout_discrete_controls(std::vector<FxUiControl> &controls,
                                 std::size_t begin, std::size_t end, float x0,
                                 float width, float gap);

float fx_fader_group_right(const std::vector<FxUiControl> &controls,
                           std::size_t begin, std::size_t end);

std::vector<FxUiGroup> fx_layout_grouped_controls(
    const Renderer &renderer, std::vector<FxUiControl> &controls, float width);

void draw_fx_chain_marker(Renderer &renderer, const Rect &r);

Rect ruler_scroll_button_rect(const App &app, bool right);

void scroll_ruler_page(App &app, bool right);

void declare_ui(App &app);

void rebuild_static_layer(App &app);

void handle_arrange_gestures(App &app, GLFWwindow *window, float mouse_x,
                             float mouse_y, bool mouse_down, bool clicked,
                             bool released);

void scroll_callback(GLFWwindow *window, double xoffset, double yoffset);

} // namespace app
} // namespace nw

#endif
