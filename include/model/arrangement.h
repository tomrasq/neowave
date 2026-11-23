#ifndef NW_ARRANGEMENT_H
#define NW_ARRANGEMENT_H

#include <string>
#include <vector>

#include "render/renderer.h"
#include "ui/layout.h"

namespace nw {

struct Track {
    std::string name;
    Color color{};
};

struct Clip {
    int track = 0;
    float start_beat = 0.0f;
    float length_beats = 4.0f;
    int seed = 0;
};

class Arrangement {
public:
    Arrangement();

    int track_count() const { return static_cast<int>(tracks_.size()); }
    const Track &track(int index) const;
    int clip_count() const { return static_cast<int>(clips_.size()); }
    const Clip &clip(int index) const;

    float pixels_per_beat() const { return pixels_per_beat_; }
    void set_pixels_per_beat(float value);

    float scroll_beats() const { return scroll_beats_; }
    void set_scroll_beats(float value);

    bool grid_visible() const { return grid_visible_; }
    void set_grid_visible(bool value) { grid_visible_ = value; }

    int view_mode() const { return view_mode_; }
    void set_view_mode(int value) { view_mode_ = value; }

    float total_beats() const { return 64.0f; }
    float track_height() const { return 66.0f; }

private:
    std::vector<Track> tracks_;
    std::vector<Clip> clips_;
    float pixels_per_beat_ = 36.0f;
    float scroll_beats_ = 0.0f;
    bool grid_visible_ = true;
    int view_mode_ = 0;
};

void draw_static_scene(Renderer &renderer, const Arrangement &arrangement,
                       const Layout &layout);

} // namespace nw

#endif
