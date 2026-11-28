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
    /* The strip spans the window; the meter column shares its right edge. */
    fill(renderer, rect(layout.ruler.x, layout.ruler.y,
                        static_cast<float>(layout.width) - layout.ruler.x,
                        layout.ruler.h), kThemeBgLight);
    fill(renderer, layout.corner, kThemeBgBase);

    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;
    const int numerator = std::max(1, arrangement.time_signature_numerator());
    const float seconds_per_beat =
        static_cast<float>(60.0 / std::max(1.0, arrangement.tempo()));

    const float first_beat = std::floor(arrangement.scroll_beats());
    const float last_beat =
        arrangement.scroll_beats() + layout.ruler.w / ppb + 1.0f;

    for (float beat = first_beat; beat <= last_beat; beat += 1.0f) {
        const float x = std::floor(
            layout.ruler.x + (beat - arrangement.scroll_beats()) * ppb);
        if (x < layout.ruler.x || x > layout.ruler.x + layout.ruler.w) continue;
        const int index = static_cast<int>(beat);
        const bool measure = index % numerator == 0;

        if (measure) {
            vline(renderer, x, layout.ruler.y, layout.ruler.h,
                  kThemeGridMeasure, 2.0f);
            char label[32];
            std::snprintf(label, sizeof(label), "%d.1",
                          index / numerator + 1);
            /* nw_text_at_f() adds a 4px left inset and vertically centers
             * text inside the legacy label rectangle (y + 2, 18px tall,
             * 16px font), so the ink starts at x + 8 and y + 3. */
            renderer.text(x + 8.0f, layout.ruler.y + 3.0f, label,
                          kThemeText, FontId::Small);
            if (beat <= 0.001f) {
                renderer.text(x + 8.0f, layout.ruler.y + 20.0f, "0s",
                              kThemeTextDim, FontId::Small);
            } else {
                std::snprintf(label, sizeof(label), "%.1fs",
                              beat * seconds_per_beat);
                renderer.text(x + 8.0f, layout.ruler.y + 20.0f, label,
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

    /* The original paints the grid per lane: an empty arrangement has no
     * visible grid, and a translucent lane wash sits above the grid lines. */
    const float ppb = arrangement.pixels_per_beat();
    const int numerator = std::max(1, arrangement.time_signature_numerator());
    const float first_beat = std::floor(arrangement.scroll_beats());
    const float last_beat = arrangement.scroll_beats() + a.w / ppb + 1.0f;
    const float scroll_y = arrangement.vertical_scroll();

    for (int i = 0; i < arrangement.track_count(); ++i) {
        const float top = a.y + arrangement.track_top(i) - scroll_y;
        const float bottom = a.y + arrangement.track_bottom(i) - scroll_y;
        if (bottom <= a.y || top >= a.y + a.h) continue;
        const float visible_top = std::max(top, a.y);
        const float visible_bottom = std::min(bottom, a.y + a.h);

        if (arrangement.grid_visible() && ppb > 0.0f) {
            for (float beat = first_beat; beat <= last_beat; beat += 1.0f) {
                const float x = std::floor(
                    a.x + (beat - arrangement.scroll_beats()) * ppb);
                if (x < a.x || x > a.x + a.w) continue;
                const bool measure = static_cast<int>(beat) % numerator == 0;
                vline(renderer, x, visible_top, visible_bottom - visible_top,
                      measure ? kThemeGridMeasure : kThemeGridBeat,
                      measure ? 2.0f : 1.0f);
            }
        }
        fill(renderer, rect(a.x, visible_top, a.w,
                            visible_bottom - visible_top), kThemeLane);
    }
}

void draw_waveform(Renderer &renderer, const Clip &clip,
                   const Arrangement &arrangement, float x_start,
                   const Rect &r) {
    const PeakBuffer &peaks = clip.peaks;
    const std::size_t count = peaks.capacity();
    if (count == 0 || r.w <= 0.0f) return;

    const float ppb = arrangement.pixels_per_beat();
    const double rate = clip.sample_rate > 0
                            ? static_cast<double>(clip.sample_rate)
                            : static_cast<double>(DEFAULT_SAMPLE_RATE);
    const double seconds_per_beat = 60.0 / std::max(1.0, arrangement.tempo());
    const double peaks_per_beat =
        rate / static_cast<double>(PEAK_BLOCK_SIZE) * seconds_per_beat;
    if (peaks_per_beat <= 0.0) return;

    /* Peaks are indexed from the start of the source audio, so the clip's
     * offset selects the first block and shifts the screen origin left. */
    long long start_idx = static_cast<long long>(
        std::floor(static_cast<double>(clip.offset_beats) * peaks_per_beat));
    const long long visible = static_cast<long long>(
                                  std::ceil(static_cast<double>(
                                      clip.length_beats) * peaks_per_beat)) + 2;
    long long end_idx = start_idx + visible;
    if (start_idx < 0) start_idx = 0;
    if (end_idx > static_cast<long long>(count))
        end_idx = static_cast<long long>(count);
    if (start_idx >= end_idx) return;

    const double x_origin = static_cast<double>(x_start) -
                            static_cast<double>(clip.offset_beats) * ppb;
    const double px_per_peak = ppb / peaks_per_beat;
    const int body_left = static_cast<int>(std::floor(r.x));
    const int body_right = static_cast<int>(std::floor(r.x + r.w));
    const float center_y = r.y + r.h * 0.5f;
    const float amp = r.h * 0.45f;

    int current_px = -10000;
    float max_v = 0.0f;
    float min_v = 0.0f;
    for (long long k = start_idx; k <= end_idx; ++k) {
        const double raw_x = x_origin + static_cast<double>(k) * px_per_peak;
        int px = static_cast<int>(std::floor(raw_x));
        if (k == start_idx && px < body_left) px = body_left;

        if (px != current_px && current_px >= body_left) {
            const float top = center_y + min_v;
            const float height = std::max(1.0f, max_v - min_v);
            renderer.rectf(rect(static_cast<float>(current_px),
                                std::floor(top), 1.0f,
                                std::ceil(height)), kThemeWaveform);
        }
        if (px > body_right) break;

        if (px >= body_left) {
            float v_max = 0.0f;
            float v_min = 0.0f;
            if (k < end_idx) {
                const std::size_t index = static_cast<std::size_t>(k);
                v_max = peaks.max_data[index] * amp;
                v_min = peaks.min_data[index] * amp;
            }
            if (px != current_px) {
                current_px = px;
                max_v = v_max;
                min_v = v_min;
            } else {
                max_v = std::max(max_v, v_max);
                min_v = std::min(min_v, v_min);
            }
        }
    }
}

void draw_midi_notes(Renderer &renderer, const Clip &clip,
                     const Arrangement &arrangement, float x_start,
                     const Rect &r) {
    if (clip.notes.empty() || r.h < 16.0f) return;
    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;

    /* Notes keep absolute tick positions; the clip edge and source offset only
     * decide which part of a note is visible. */
    const float row_h = (r.h - 12.0f) / 61.0f;
    for (const MidiNote &note : clip.notes) {
        const Rect note_r = midi_note_rect(clip, note, x_start, ppb, r);
        if (note_r.w <= 0.0f) continue;
        const int pitch =
            note.pitch < 36 ? 36 : (note.pitch > 96 ? 96 : note.pitch);
        const float ny = r.y + 4.0f + static_cast<float>(96 - pitch) * row_h;
        renderer.rectf(rect(std::floor(note_r.x), std::floor(ny),
                            std::max(1.0f, std::floor(note_r.w)),
                            std::max(1.0f, std::floor(row_h))),
                       kThemeAccent);
    }
}

void draw_clip_body(Renderer &renderer, const Clip &clip,
                    const Arrangement &arrangement, float x_start,
                    const Rect &r) {
    const Color body = clip.selected ? kThemeClipSelected : kThemeClip;
    renderer.rectf(r, body);

    if (clip.kind == ClipKind::Midi) {
        draw_midi_notes(renderer, clip, arrangement, x_start, r);
    } else {
        draw_waveform(renderer, clip, arrangement, x_start, r);
    }

    /* Live has no visible resize widget: the clip edge is the affordance.
     * A quiet outline keeps adjacent and selected clips legible. */
    const Color border = clip.selected ? kThemeClipBorderSelected
                                       : kThemeClipBorder;
    const float bottom = r.y + r.h - 1.0f;
    const float right = r.x + r.w - 1.0f;
    hline(renderer, r.x, r.y, r.w, border);
    hline(renderer, r.x, bottom, r.w, border);
    vline(renderer, r.x, r.y, r.h, border);
    vline(renderer, right, r.y, r.h, border);
}

void draw_clips(Renderer &renderer, const Arrangement &arrangement,
                const Layout &layout) {
    const Rect &a = layout.arrange;
    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;
    const float scroll_y = arrangement.vertical_scroll();

    for (int i = 0; i < arrangement.clip_count(); ++i) {
        const Clip &clip = arrangement.clip(i);
        if (clip.track >= arrangement.track_count()) continue;

        const float x_raw =
            a.x + (clip.start_beat - arrangement.scroll_beats()) * ppb;
        const float x = std::floor(x_raw);
        /* Clips that touch on the timeline keep a 1px sliver of lane between
         * them so their border edges stay visually distinct. */
        const float gap = arrangement.clip_has_contiguous_next(i) ? 1.0f : 0.0f;
        const float right = std::floor(x_raw + clip.length_beats * ppb) - gap;
        const float w = right - x;
        const float y = std::floor(a.y + arrangement.track_top(clip.track) -
                                   scroll_y);
        const float h = arrangement.track_height(clip.track);
        if (x + w < a.x || x > a.x + a.w || y + h < a.y || y > a.y + a.h) {
            continue;
        }

        const float cx = std::max(x, a.x);
        const float cw = std::min(x + w, a.x + a.w) - cx;
        if (cw <= 1.0f) continue;
        draw_clip_body(renderer, clip, arrangement, x_raw,
                       rect(cx, y, cw, h));
    }
}

void draw_track_headers(Renderer &renderer, const Arrangement &arrangement,
                        const Layout &layout) {
    const Rect &t = layout.track_headers;
    fill(renderer, t, kThemeBgBase);

    const float scroll_y = arrangement.vertical_scroll();
    for (int i = 0; i < arrangement.track_count(); ++i) {
        const float y = t.y + arrangement.track_top(i) - scroll_y;
        const float h = arrangement.track_height(i);
        if (y + h <= t.y || y >= t.y + t.h) continue;

        bool has_selected_clip = false;
        for (int c = 0; c < arrangement.clip_count() && !has_selected_clip; ++c) {
            const Clip &clip = arrangement.clip(c);
            has_selected_clip = clip.track == i && clip.selected;
        }
        const Color bg = arrangement.track(i).selected || has_selected_clip
                             ? kThemeBgLight : kThemeBgBase;
        const float visible_top = std::max(y, t.y);
        const float visible_bottom = std::min(y + h, t.y + t.h);
        fill(renderer, rect(t.x, visible_top, t.w,
                            visible_bottom - visible_top), bg);

        std::string name = arrangement.track(i).name;
        if (name.size() > 14) name.resize(14);
        /* Vertically center the title with the header button row
         * (kTrackHeaderTopOffset + kTrackHeaderButtonSize / 2), matching
         * the delete/FX/solo/mute/arm buttons drawn in src/main.cpp. */
        const float title_y =
            y + kTrackHeaderTopOffset + kTrackHeaderButtonSize * 0.5f -
            renderer.text_height(FontId::Small) * 0.5f;
        renderer.text(t.x + 44.0f, title_y, name.c_str(), kThemeText,
                      FontId::Small);
    }
}

void draw_master_strip(Renderer &renderer, const Layout &layout) {
    const Rect sidebar = rect(0.0f, layout.master.y,
                              layout.sidebar_width, layout.master.h);
    fill(renderer, sidebar, kThemeBgBase);

    fill(renderer, layout.master, kThemeBgMedium);
    hline(renderer, 0.0f, layout.master.y,
          static_cast<float>(layout.width), kThemeBgBorder, 2.0f);

    /* nw_text_at_f() insets legacy labels 4px horizontally and centers
     * 16px text in a 22px box. */
    renderer.text(16.0f, layout.master.y + 11.0f,
                  "Master", kThemeText, FontId::Small);

    fill(renderer, layout.hscrollbar, kThemeBgMedium);
    hline(renderer, layout.hscrollbar.x, layout.hscrollbar.y - 2.0f,
          layout.hscrollbar.w, kThemeBgBorder, 2.0f);
}

} // namespace

Rect midi_note_rect(const Clip &clip, const MidiNote &note, float clip_x,
                    float ppb, const Rect &clip_rect) {
    if (ppb <= 0.0f || clip_rect.w <= 0.0f) return rect(0.0f, 0.0f, 0.0f, 0.0f);

    const float ticks_per_beat = static_cast<float>(NW_MIDI_PPQ);
    const float source_x = clip_x - clip.offset_beats * ppb;
    const float start =
        source_x + static_cast<float>(note.start_tick) / ticks_per_beat * ppb;
    const float natural_w =
        static_cast<float>(note.length_tick) / ticks_per_beat * ppb;
    const float end = start + std::max(1.0f, natural_w);
    const float visible_left = std::max(start, clip_rect.x);
    const float visible_right = std::min(end, clip_rect.x + clip_rect.w);
    if (visible_right <= visible_left) {
        return rect(0.0f, 0.0f, 0.0f, 0.0f);
    }
    return rect(visible_left, clip_rect.y, visible_right - visible_left,
                clip_rect.h);
}

ClipHandleRects clip_handle_rects(const Rect &clip_rect) {
    ClipHandleRects out;
    if (clip_rect.w <= 4.0f || clip_rect.h <= 0.0f) return out;

    /* Invisible 2px strips hugging the drawn border. They span the full clip
     * height like Live's edge affordance rather than a separate handle. */
    constexpr float kEdgeWidth = 2.0f;
    const float left = std::floor(clip_rect.x);
    const float right = std::floor(clip_rect.x + clip_rect.w) - 1.0f;

    out.left = rect(left, clip_rect.y, kEdgeWidth, clip_rect.h);
    out.right = rect(right - kEdgeWidth + 1.0f, clip_rect.y, kEdgeWidth,
                     clip_rect.h);
    out.valid = true;
    return out;
}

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

bool Arrangement::clip_has_contiguous_next(int index) const {
    if (index < 0 || index >= clip_count()) return false;
    const Clip &current = clips_[static_cast<std::size_t>(index)];
    const float end = current.start_beat + current.length_beats;
    for (int i = 0; i < clip_count(); ++i) {
        if (i == index) continue;
        const Clip &other = clips_[static_cast<std::size_t>(i)];
        if (other.track != current.track) continue;
        if (std::fabs(other.start_beat - end) <= 1e-4f) return true;
    }
    return false;
}

bool Arrangement::track_collapsed(int index) const {
    if (index < 0 || index >= track_count()) return false;
    return tracks_[static_cast<std::size_t>(index)].collapsed;
}

float Arrangement::track_height(int index) const {
    return track_collapsed(index) ? kTrackCollapsedHeight : kTrackHeight;
}

float Arrangement::track_top(int index) const {
    float top = 0.0f;
    for (int i = 0; i < index && i < track_count(); ++i) {
        top += track_height(i) + kTrackSpacing;
    }
    return top;
}

float Arrangement::track_bottom(int index) const {
    return track_top(index) + track_height(index);
}

float Arrangement::tracks_height() const {
    return track_top(track_count());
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
    time_signature_numerator_ = std::max(1, project.time_signature_numerator);

    float max_end_beat = 0.0f;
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
        view.collapsed = source.collapsed;
        view.selected = selection.primary_track_id != kInvalidStableId &&
                        source.id == selection.primary_track_id;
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
            const ClipSource *audio = project.source_for(clip);
            item.sample_rate = audio && audio->audio_sample_rate > 0
                                   ? audio->audio_sample_rate
                                   : DEFAULT_SAMPLE_RATE;
            item.selected = selection.contains(clip.id);
            if (audio) {
                item.peaks = audio->peaks;
                item.peaks_r = audio->peaks_r;
            } else {
                item.peaks.clear();
                item.peaks_r.clear();
            }
            item.notes = clip.notes;
            clips_.push_back(item);
            max_end_beat = std::max(max_end_beat, item.start_beat + item.length_beats);
        }
    }

    const bool loop_saved = project.loop.valid();
    loop_enabled_ = project.loop.enabled && loop_saved;
    loop_start_beat_ = static_cast<float>(beat_from_time(project.loop.left));
    loop_end_beat_ = static_cast<float>(beat_from_time(project.loop.right));
    /* Loop markers are editable content even when the loop is currently
     * disabled. Include the saved right edge so its handle can be scrolled
     * into view without the scroll range changing when the loop is toggled. */
    if (loop_saved) {
        max_end_beat = std::max(max_end_beat, loop_end_beat_);
    }

    content_beats_ = std::max(8.0f, std::ceil(max_end_beat + 8.0f));
    total_beats_ = std::max(64.0f, content_beats_);
    hscroll_.set_bounds(0.0f, total_beats_ - 4.0f);
}

void Arrangement::set_pixels_per_beat(float value) {
    pixels_per_beat_ = std::max(20.0f, std::min(320.0f, value));
}

float Arrangement::visible_beats(int view_width) const {
    if (pixels_per_beat_ <= 0.0f) return 4.0f;
    return std::max(1.0f, static_cast<float>(view_width) / pixels_per_beat_);
}

float Arrangement::max_scroll_beats(int view_width) const {
    return std::max(0.0f, content_beats() - visible_beats(view_width));
}

void Arrangement::set_scroll_beats(float value) {
    hscroll_.set_bounds(0.0f, total_beats() - 4.0f);
    hscroll_.set(value);
}

void Arrangement::add_scroll_beats(float delta) {
    hscroll_.set_bounds(0.0f, total_beats() - 4.0f);
    hscroll_.add(delta);
}

void Arrangement::set_vertical_scroll(float value, float view_height) {
    vscroll_.set_bounds(0.0f, max_vertical_scroll(view_height));
    vscroll_.set(value);
}

void Arrangement::add_vertical_scroll(float delta, float view_height) {
    vscroll_.set_bounds(0.0f, max_vertical_scroll(view_height));
    vscroll_.add(delta);
}

float Arrangement::max_vertical_scroll(float view_height) const {
    return std::max(0.0f, tracks_height() - view_height);
}

void Arrangement::clamp_scroll(int view_width, float view_height) {
    hscroll_.set_bounds(0.0f, max_scroll_beats(view_width));
    vscroll_.set_bounds(0.0f, max_vertical_scroll(view_height));
}

void draw_static_scene(Renderer &renderer, const Arrangement &arrangement,
                       const Layout &layout) {
    fill(renderer, rect(0.0f, 0.0f,
                        static_cast<float>(layout.width),
                        static_cast<float>(layout.height)), kThemeBgWindow);

    fill(renderer, layout.toolbar, kThemeBgBase);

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
