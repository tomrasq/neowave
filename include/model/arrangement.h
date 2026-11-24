#ifndef NW_ARRANGEMENT_H
#define NW_ARRANGEMENT_H

#include <cstdint>
#include <string>
#include <vector>

#include "model/project.h"
#include "render/renderer.h"
#include "ui/layout.h"
#include "ui/smooth_scroll.h"

namespace nw {

struct ProjectModel;
struct EditorSelection;

struct Track {
    std::uint64_t id = 0;
    std::string name;
    Color color{};
    bool muted = false;
    bool solo = false;
    bool collapsed = false;
    bool selected = false;
};

struct Clip {
    std::uint64_t id = 0;
    int track = 0;
    ClipKind kind = ClipKind::Audio;
    float start_beat = 0.0f;
    float length_beats = 4.0f;
    float offset_beats = 0.0f;
    int seed = 0;
    int sample_rate = DEFAULT_SAMPLE_RATE;
    bool selected = false;

    /* Copied from the immutable project model when the static layer is built,
     * so cached waveform drawing never touches model memory from the UI. */
    PeakBuffer peaks;
    PeakBuffer peaks_r;
    std::vector<MidiNote> notes;
};

/* Narrow strips along the clip's subtle border. They are hit-test zones only;
 * drawing uses a 1px outline rather than a visible handle widget. */
struct ClipHandleRects {
    Rect left{};
    Rect right{};
    bool valid = false;
};
ClipHandleRects clip_handle_rects(const Rect &clip_rect);
/* Visible portion of a note. Note timing is absolute (ticks from the source
 * start); clip length/offset only decide which part of the note is drawn. */
Rect midi_note_rect(const Clip &clip, const MidiNote &note, float clip_x,
                    float ppb, const Rect &clip_rect);

class Arrangement {
public:
    Arrangement();

    int track_count() const { return static_cast<int>(tracks_.size()); }
    const Track &track(int index) const;
    int clip_count() const { return static_cast<int>(clips_.size()); }
    const Clip &clip(int index) const;
    std::uint64_t track_id(int index) const;
    std::uint64_t clip_id(int index) const;
    /* True when another clip on the same track starts exactly at this clip's
     * end, so drawing can leave a 1px visual gap. */
    bool clip_has_contiguous_next(int index) const;

    void sync_from_project(const ProjectModel &project,
                           const EditorSelection &selection, double tempo);

    double tempo() const { return tempo_; }
    double beat_from_time(double seconds) const;
    double time_from_beat(double beat) const;

    float pixels_per_beat() const { return pixels_per_beat_; }
    void set_pixels_per_beat(float value);

    float scroll_beats() const { return hscroll_.value; }
    void set_scroll_beats(float value);
    /* Wheel input queues a target so the visible scroll eases into place. */
    void add_scroll_beats_smooth(float delta);
    float visible_beats(int view_width) const;
    float max_scroll_beats(int view_width) const;
    float vertical_scroll() const { return vscroll_.value; }
    void set_vertical_scroll(float value, float view_height);
    void add_vertical_scroll_smooth(float delta, float view_height);
    float max_vertical_scroll(float view_height) const;
    void clamp_scroll(int view_width, float view_height);
    /* Returns true while either axis is still easing toward its target. */
    bool update_smooth_scroll(int view_width, float view_height);

    bool grid_visible() const { return grid_visible_; }
    void set_grid_visible(bool value) { grid_visible_ = value; }

    bool loop_enabled() const { return loop_enabled_; }
    float loop_start_beat() const { return loop_start_beat_; }
    float loop_end_beat() const { return loop_end_beat_; }

    int view_mode() const { return view_mode_; }
    void set_view_mode(int value) { view_mode_ = value; }

    float total_beats() const { return total_beats_; }
    /* Timeline length used for scroll bounds: the legacy app sizes the
     * scrollbar from project content, while the grid still spans the view. */
    float content_beats() const { return content_beats_; }
    int time_signature_numerator() const { return time_signature_numerator_; }

    /* Kept for compatibility: the default, uncollapsed track height. */
    float track_height() const { return kTrackHeight; }
    bool track_collapsed(int index) const;
    float track_height(int index) const;
    /* Vertical offsets relative to the top of the arrange viewport. */
    float track_top(int index) const;
    float track_bottom(int index) const;
    float tracks_height() const;

private:
    std::vector<Track> tracks_;
    std::vector<Clip> clips_;
    double tempo_ = DEFAULT_TEMPO;
    int time_signature_numerator_ = DEFAULT_TIME_SIGNATURE_NUMERATOR;
    float total_beats_ = 64.0f;
    float content_beats_ = 8.0f;
    /* Legacy defaults: 200 px/s at 0.3 zoom and 110 BPM. */
    float pixels_per_beat_ = 32.727272f;
    SmoothScroll hscroll_;
    SmoothScroll vscroll_;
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
