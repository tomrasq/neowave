#include "model/arrangement.h"

#include "editor/editor.h"
#include "model/project.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace nw {

namespace {

void fill(Renderer &renderer, const Rect &r, Color c) {
    renderer.rectf(r, c);
}

void hline(Renderer &renderer, float x, float y, float w, Color c,
           float thickness = 1.0f) {
    renderer.rectf(rect(x, y, w, thickness), c);
}

void vline(Renderer &renderer, float x, float y, float h, Color c,
           float thickness = 1.0f) {
    renderer.rectf(rect(x, y, thickness, h), c);
}

void draw_ruler(Renderer &renderer, const Arrangement &arrangement,
                const Layout &layout) {
    fill(renderer, layout.ruler, kThemeBgLight);
    fill(renderer, layout.corner, kThemeBgBase);
    hline(renderer, layout.ruler.x,
          layout.ruler.y + layout.ruler.h - 1.0f,
          layout.ruler.w, kThemeBgBorder);
    vline(renderer, layout.corner.x + layout.corner.w - 1.0f,
          layout.corner.y, layout.corner.h, kThemeBgBorder);

    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;
    const float seconds_per_beat =
        static_cast<float>(60.0 / std::max(1.0, arrangement.tempo()));

    const float first_beat = std::floor(arrangement.scroll_beats());
    const float last_beat =
        arrangement.scroll_beats() + layout.ruler.w / ppb + 1.0f;

    for (float beat = first_beat; beat <= last_beat; beat += 1.0f) {
        const float x = layout.ruler.x +
                        (beat - arrangement.scroll_beats()) * ppb;
        if (x < layout.ruler.x || x > layout.ruler.x + layout.ruler.w) continue;
        const bool measure =
            std::fabs(std::fmod(beat, 4.0f)) < 0.001f;

        if (measure) {
            vline(renderer, x, layout.ruler.y, 2.0f, kThemeGridMeasure, 2.0f);
            char label[32];
            std::snprintf(label, sizeof(label), "%d.1",
                          static_cast<int>(beat / 4.0f) + 1);
            renderer.text(x + 5.0f, layout.ruler.y + 2.0f, label,
                          kThemeText, FontId::Small);
            if (beat <= 0.001f) {
                renderer.text(x + 5.0f, layout.ruler.y + 19.0f, "0s",
                              kThemeTextDim, FontId::Small);
            } else {
                std::snprintf(label, sizeof(label), "%.1fs",
                              beat * seconds_per_beat);
                renderer.text(x + 5.0f, layout.ruler.y + 19.0f, label,
                              kThemeTextDim, FontId::Small);
            }
        } else {
            vline(renderer, x,
                  layout.ruler.y + layout.ruler.h * 0.7f,
                  layout.ruler.h * 0.3f, kThemeGridBeat);
        }
    }

    if (arrangement.loop_enabled() &&
        arrangement.loop_end_beat() > arrangement.loop_start_beat()) {
        float left = layout.ruler.x +
                     (arrangement.loop_start_beat() - arrangement.scroll_beats()) * ppb;
        float right = layout.ruler.x +
                      (arrangement.loop_end_beat() - arrangement.scroll_beats()) * ppb;
        left = std::max(layout.ruler.x, left);
        right = std::min(layout.ruler.x + layout.ruler.w, right);
        if (right > left) {
            fill(renderer, rect(left, layout.ruler.y, right - left,
                                layout.ruler.h), kThemeLoopShade);
            if (left > layout.ruler.x) {
                vline(renderer, left - 1.0f, layout.ruler.y, layout.ruler.h,
                      kThemeAccentBlue, 3.0f);
            }
            if (right < layout.ruler.x + layout.ruler.w) {
                vline(renderer, right - 1.0f, layout.ruler.y, layout.ruler.h,
                      kThemeAccentBlue, 3.0f);
            }
        }
    }
}

void draw_grid(Renderer &renderer, const Arrangement &arrangement,
               const Layout &layout) {
    const Rect &a = layout.arrange;
    fill(renderer, a, kThemeBgWindow);

    /* The original paints the beat grid first, then a translucent lane wash,
     * so the grid stays visible but sits behind clips and lane tint. */
    if (arrangement.grid_visible()) {
        const float ppb = arrangement.pixels_per_beat();
        if (ppb > 0.0f) {
            const float first_beat = std::floor(arrangement.scroll_beats());
            const float last_beat =
                arrangement.scroll_beats() + a.w / ppb + 1.0f;
            for (float beat = first_beat; beat <= last_beat; beat += 1.0f) {
                const float x =
                    a.x + (beat - arrangement.scroll_beats()) * ppb;
                if (x < a.x || x > a.x + a.w) continue;
                const bool measure = std::fabs(std::fmod(beat, 4.0f)) < 0.001f;
                vline(renderer, x, a.y, a.h,
                      measure ? kThemeGridMeasure : kThemeGridBeat,
                      measure ? 2.0f : 1.0f);
            }
        }
    }

    const float step = arrangement.track_height();
    const float scroll_y = arrangement.vertical_scroll();
    const int rows = arrangement.track_count();
    for (int i = 0; i < rows; ++i) {
        const float top = a.y + static_cast<float>(i) * step - scroll_y;
        const float bottom = top + step;
        if (bottom <= a.y || top >= a.y + a.h) continue;
        const float visible_top = std::max(top, a.y);
        const float visible_bottom = std::min(bottom, a.y + a.h);
        fill(renderer, rect(a.x, visible_top, a.w,
                            visible_bottom - visible_top), kThemeLane);
        if (bottom <= a.y + a.h) {
            hline(renderer, a.x, bottom - 1.0f, a.w, kThemeBgBorder);
        }
    }
}

void draw_waveform(Renderer &renderer, const Clip &clip, const Rect &r) {
    const PeakBuffer &peaks = clip.peaks;
    if (peaks.capacity() == 0) return;

    const float inner_x = r.x + 1.0f;
    const float inner_w = std::max(1.0f, r.w - 2.0f);
    const float center_y = r.y + r.h * 0.5f;
    const float amp = r.h * 0.42f;
    const std::size_t count = peaks.capacity();

    for (int px = 0; px < static_cast<int>(inner_w); ++px) {
        const std::size_t begin =
            static_cast<std::size_t>(static_cast<float>(count) *
                                     static_cast<float>(px) / inner_w);
        const std::size_t end = std::max(
            begin + 1u,
            static_cast<std::size_t>(static_cast<float>(count) *
                                     static_cast<float>(px + 1) / inner_w));
        float lo = 0.0f;
        float hi = 0.0f;
        for (std::size_t i = begin; i < end && i < count; ++i) {
            hi = std::max(hi, peaks.max_data[i]);
            lo = std::min(lo, peaks.min_data[i]);
        }
        const float top = center_y + lo * amp;
        const float height = std::max(1.0f, (hi - lo) * amp);
        renderer.rectf(rect(inner_x + static_cast<float>(px), top, 1.0f, height),
                       kThemeWaveform);
    }
}

void draw_midi_notes(Renderer &renderer, const Clip &clip, const Rect &r) {
    if (clip.notes.empty() || r.h < 16.0f) return;
    const float total_ticks =
        std::max(1.0f, clip.length_beats * static_cast<float>(NW_MIDI_PPQ));
    const float row_h = (r.h - 8.0f) / 61.0f;
    for (const MidiNote &note : clip.notes) {
        int pitch = note.pitch < 36 ? 36 : (note.pitch > 96 ? 96 : note.pitch);
        const float nx = r.x + static_cast<float>(note.start_tick) / total_ticks * r.w;
        const float nw = std::max(1.0f, static_cast<float>(note.length_tick) /
                                            total_ticks * r.w);
        const float ny = r.y + 4.0f + static_cast<float>(96 - pitch) * row_h;
        renderer.rectf(rect(nx, ny, nw, std::max(2.0f, row_h - 1.0f)),
                       kThemeAccent);
    }
}

void draw_clip_body(Renderer &renderer, const Clip &clip, const Rect &r) {
    const Color body = clip.selected ? kThemeClipSelected : kThemeClip;
    renderer.rectf(r, body);

    if (clip.kind == ClipKind::Midi) draw_midi_notes(renderer, clip, r);
    else draw_waveform(renderer, clip, r);

    if (r.w > 44.0f && r.h > 20.0f) {
        const char *label = clip.kind == ClipKind::Midi ? "MIDI" : "AUDIO";
        renderer.text(r.x + 6.0f, r.y + 4.0f, label, kThemeText, FontId::Small);
        hline(renderer, r.x + 1.0f, r.y + 19.0f, r.w - 2.0f, kThemeBgBorder);
    }

    if (r.w <= 9.0f) return;
    const Color handle =
        clip.selected ? kThemeHandleActive : kThemeClipHandle;
    for (int i = 0; i < 9; ++i) {
        const float hh = static_cast<float>(9 - i);
        renderer.rectf(rect(r.x + static_cast<float>(i),
                            r.y + r.h - hh, 1.0f, hh), handle);
        renderer.rectf(rect(r.x + r.w - 1.0f - static_cast<float>(i),
                            r.y + r.h - hh, 1.0f, hh), handle);
    }
}

void draw_clips(Renderer &renderer, const Arrangement &arrangement,
                const Layout &layout) {
    const Rect &a = layout.arrange;
    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;
    const float step = arrangement.track_height();

    for (int i = 0; i < arrangement.clip_count(); ++i) {
        const Clip &clip = arrangement.clip(i);
        if (clip.track >= arrangement.track_count()) continue;

        const float x = a.x + (clip.start_beat - arrangement.scroll_beats()) * ppb;
        const float w = clip.length_beats * ppb;
        const float y = a.y + static_cast<float>(clip.track) * step -
                        arrangement.vertical_scroll() + 4.0f;
        const float h = kTrackHeight - 8.0f;
        if (x + w < a.x || x > a.x + a.w || y + h < a.y || y > a.y + a.h) continue;

        const float cx = std::max(x, a.x);
        const float cw = std::min(x + w, a.x + a.w) - cx;
        if (cw <= 1.0f) continue;
        draw_clip_body(renderer, clip, rect(cx, y, cw, h));
    }
}

void draw_track_headers(Renderer &renderer, const Arrangement &arrangement,
                        const Layout &layout) {
    const Rect &t = layout.track_headers;
    fill(renderer, t, kThemeBgBase);
    vline(renderer, t.x + t.w - 1.0f, t.y, t.h, kThemeBgBorder);

    const float step = arrangement.track_height();
    const float scroll_y = arrangement.vertical_scroll();
    for (int i = 0; i < arrangement.track_count(); ++i) {
        const float y = t.y + static_cast<float>(i) * step - scroll_y;
        if (y + step <= t.y || y >= t.y + t.h) continue;

        std::string name = arrangement.track(i).name;
        if (name.size() > 14) name.resize(14);
        renderer.text(t.x + 10.0f, y + 9.0f, name.c_str(),
                      kThemeText, FontId::Small);
        renderer.text(t.x + 10.0f, y + 27.0f, "STEREO",
                      kThemeTextDim, FontId::Small);
        hline(renderer, t.x, y + kTrackHeight, t.w, kThemeBgBorder);
    }
}

void draw_master_strip(Renderer &renderer, const Layout &layout) {
    const Rect sidebar = rect(0.0f, layout.master.y,
                              layout.sidebar_width, layout.master.h);
    fill(renderer, sidebar, kThemeBgBase);
    hline(renderer, 0.0f, layout.master.y,
          static_cast<float>(layout.width), kThemeBgBorder);
    vline(renderer, layout.sidebar_width - 1.0f, layout.master.y,
          layout.master.h, kThemeBgBorder);

    fill(renderer, layout.master, kThemeBgMedium);
    hline(renderer, layout.master.x, layout.master.y,
          layout.master.w, kThemeBgBorder);
    vline(renderer, layout.master.x, layout.master.y,
          layout.master.h, kThemeBgBorder);

    renderer.text(12.0f, layout.master.y + 10.0f,
                  "Master", kThemeText, FontId::Small);
    renderer.text(layout.master.x + 12.0f, layout.master.y + 10.0f,
                  "MASTER", kThemeText, FontId::Medium);
    renderer.text(layout.master.x + 12.0f, layout.master.y + 34.0f,
                  "OUTPUT", kThemeTextDim, FontId::Small);

    fill(renderer, layout.hscrollbar, kThemeBgMedium);
    hline(renderer, layout.hscrollbar.x, layout.hscrollbar.y,
          layout.hscrollbar.w, kThemeBgBorder);
    hline(renderer, layout.hscrollbar.x,
          layout.hscrollbar.y + layout.hscrollbar.h - 1.0f,
          layout.hscrollbar.w, kThemeBgBorder);
}

} // namespace

Arrangement::Arrangement() = default;

const Track &Arrangement::track(int index) const {
    static const Track empty{};
    if (index < 0 || index >= track_count()) return empty;
    return tracks_[static_cast<std::size_t>(index)];
}

const Clip &Arrangement::clip(int index) const {
    static const Clip empty{};
    if (index < 0 || index >= clip_count()) return empty;
    return clips_[static_cast<std::size_t>(index)];
}

std::uint64_t Arrangement::track_id(int index) const {
    if (index < 0 || index >= track_count()) return kInvalidStableId;
    return tracks_[static_cast<std::size_t>(index)].id;
}

std::uint64_t Arrangement::clip_id(int index) const {
    if (index < 0 || index >= clip_count()) return kInvalidStableId;
    return clips_[static_cast<std::size_t>(index)].id;
}

double Arrangement::beat_from_time(double seconds) const {
    if (tempo_ <= 0.0 || seconds < 0.0) return 0.0;
    return seconds * tempo_ / 60.0;
}

double Arrangement::time_from_beat(double beat) const {
    if (tempo_ <= 0.0 || beat < 0.0) return 0.0;
    return beat * 60.0 / tempo_;
}

void Arrangement::sync_from_project(const ProjectModel &project,
                                    const EditorSelection &selection,
                                    double tempo) {
    tracks_.clear();
    clips_.clear();
    tempo_ = tempo > 0.0 ? tempo : DEFAULT_TEMPO;

    float max_end_beat = 64.0f;
    for (std::size_t t = 0; t < project.tracks.size(); ++t) {
        const TrackModel &source = project.tracks[t];
        Track view;
        view.id = source.id;
        view.name = source.name.empty()
                        ? "TRACK " + std::to_string(t + 1)
                        : source.name;
        view.color = kThemeClip;
        view.muted = source.muted;
        view.solo = source.solo;
        tracks_.push_back(view);

        for (const ClipModel &clip : source.clips) {
            Clip item;
            item.id = clip.id;
            item.track = static_cast<int>(t);
            item.kind = clip.kind;
            item.start_beat = static_cast<float>(beat_from_time(clip.start_time));
            item.length_beats = static_cast<float>(beat_from_time(clip.duration));
            item.offset_beats = static_cast<float>(beat_from_time(clip.offset));
            item.seed = static_cast<int>(clip.id & 0x7fffffffu);
            item.selected = selection.contains(clip.id);
            item.peaks = clip.peaks;
            item.peaks_r = clip.peaks_r;
            item.notes = clip.notes;
            clips_.push_back(item);
            max_end_beat = std::max(max_end_beat, item.start_beat + item.length_beats);
        }
    }

    loop_enabled_ = project.loop.enabled && project.loop.valid();
    loop_start_beat_ = static_cast<float>(beat_from_time(project.loop.left));
    loop_end_beat_ = static_cast<float>(beat_from_time(project.loop.right));

    total_beats_ = std::ceil(max_end_beat + 8.0f);
    if (scroll_beats_ > total_beats_ - 4.0f) {
        scroll_beats_ = std::max(0.0f, total_beats_ - 4.0f);
    }
}

void Arrangement::set_pixels_per_beat(float value) {
    pixels_per_beat_ = std::max(20.0f, std::min(320.0f, value));
}

float Arrangement::visible_beats(int view_width) const {
    if (pixels_per_beat_ <= 0.0f) return 4.0f;
    return std::max(1.0f, static_cast<float>(view_width) / pixels_per_beat_);
}

float Arrangement::max_scroll_beats(int view_width) const {
    return std::max(0.0f, total_beats() - visible_beats(view_width));
}

void Arrangement::set_scroll_beats(float value) {
    scroll_beats_ = std::max(0.0f, std::min(total_beats() - 4.0f, value));
}

void Arrangement::set_vertical_scroll(float value, float view_height) {
    vertical_scroll_ =
        std::max(0.0f, std::min(max_vertical_scroll(view_height), value));
}

float Arrangement::max_vertical_scroll(float view_height) const {
    return std::max(0.0f, static_cast<float>(track_count()) * track_height() -
                              view_height);
}

void Arrangement::clamp_scroll(int view_width, float view_height) {
    set_scroll_beats(std::min(scroll_beats_, max_scroll_beats(view_width)));
    set_vertical_scroll(vertical_scroll_, view_height);
}

void draw_static_scene(Renderer &renderer, const Arrangement &arrangement,
                       const Layout &layout) {
    fill(renderer, rect(0.0f, 0.0f,
                        static_cast<float>(layout.width),
                        static_cast<float>(layout.height)), kThemeBgWindow);

    fill(renderer, layout.toolbar, kThemeBgBase);
    hline(renderer, 0.0f, layout.toolbar.h - 1.0f,
          layout.toolbar.w, kThemeBgBorder);

    const float label_w = renderer.text_width("NEOWAVE", FontId::Small);
    if (layout.toolbar.w > label_w + 20.0f) {
        renderer.text(layout.toolbar.w - label_w - 12.0f, 22.0f,
                      "NEOWAVE", kThemeTextDim, FontId::Small);
    }

    draw_ruler(renderer, arrangement, layout);

    renderer.scissor(layout.arrange);
    draw_grid(renderer, arrangement, layout);
    draw_clips(renderer, arrangement, layout);
    renderer.clear_scissor();

    renderer.scissor(layout.track_headers);
    draw_track_headers(renderer, arrangement, layout);
    renderer.clear_scissor();

    draw_master_strip(renderer, layout);
}

} // namespace nw
