#ifndef NW_ARRANGEMENT_H
#define NW_ARRANGEMENT_H

#include <cstdint>
#include <string>
#include <vector>

#include "model/project.h"
#include "render/renderer.h"
#include "ui/layout.h"

namespace nw {

struct ProjectModel;
struct EditorSelection;

struct Track {
    std::uint64_t id = 0;
    std::string name;
    Color color{};
    bool muted = false;
    bool solo = false;
};

struct Clip {
    std::uint64_t id = 0;
    int track = 0;
    ClipKind kind = ClipKind::Audio;
    float start_beat = 0.0f;
    float length_beats = 4.0f;
    float offset_beats = 0.0f;
    int seed = 0;
    bool selected = false;

    /* Copied from the immutable project model when the static layer is built,
     * so cached waveform drawing never touches model memory from the UI. */
    PeakBuffer peaks;
    PeakBuffer peaks_r;
    std::vector<MidiNote> notes;
};

class Arrangement {
public:
    Arrangement();

    int track_count() const { return static_cast<int>(tracks_.size()); }
    const Track &track(int index) const;
    int clip_count() const { return static_cast<int>(clips_.size()); }
    const Clip &clip(int index) const;
    std::uint64_t track_id(int index) const;
    std::uint64_t clip_id(int index) const;

    void sync_from_project(const ProjectModel &project,
                           const EditorSelection &selection, double tempo);

    double tempo() const { return tempo_; }
    double beat_from_time(double seconds) const;
    double time_from_beat(double beat) const;

    float pixels_per_beat() const { return pixels_per_beat_; }
    void set_pixels_per_beat(float value);

    float scroll_beats() const { return scroll_beats_; }
    void set_scroll_beats(float value);
    float visible_beats(int view_width) const;
    float max_scroll_beats(int view_width) const;
    float vertical_scroll() const { return vertical_scroll_; }
    void set_vertical_scroll(float value, float view_height);
    float max_vertical_scroll(float view_height) const;
    void clamp_scroll(int view_width, float view_height);

    bool grid_visible() const { return grid_visible_; }
    void set_grid_visible(bool value) { grid_visible_ = value; }

    bool loop_enabled() const { return loop_enabled_; }
    float loop_start_beat() const { return loop_start_beat_; }
    float loop_end_beat() const { return loop_end_beat_; }

    int view_mode() const { return view_mode_; }
    void set_view_mode(int value) { view_mode_ = value; }

    float total_beats() const { return total_beats_; }
    float track_height() const { return kTrackHeight; }

private:
    std::vector<Track> tracks_;
    std::vector<Clip> clips_;
    double tempo_ = DEFAULT_TEMPO;
    float total_beats_ = 64.0f;
    float pixels_per_beat_ = 100.0f;
    float scroll_beats_ = 0.0f;
    float vertical_scroll_ = 0.0f;
    bool loop_enabled_ = false;
    float loop_start_beat_ = 0.0f;
    float loop_end_beat_ = 0.0f;
    bool grid_visible_ = true;
    int view_mode_ = 0;
};

void draw_static_scene(Renderer &renderer, const Arrangement &arrangement,
                       const Layout &layout);

} // namespace nw

#endif
