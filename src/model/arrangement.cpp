#include "model/arrangement.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace nw {

namespace {

const Color kBg            = rgba(0.055f, 0.063f, 0.086f);
const Color kChrome        = rgba(0.078f, 0.090f, 0.120f);
const Color kChromeLight   = rgba(0.105f, 0.122f, 0.160f);
const Color kLine          = rgba(0.160f, 0.180f, 0.220f);
const Color kLineStrong    = rgba(0.230f, 0.260f, 0.315f);
const Color kText          = rgba(0.880f, 0.900f, 0.940f);
const Color kTextDim       = rgba(0.560f, 0.600f, 0.670f);
const Color kClipBorder    = rgba(0.030f, 0.040f, 0.060f);

float pseudo_random(int seed, int index) {
    std::uint32_t x = static_cast<std::uint32_t>(seed) * 747796405u +
                      static_cast<std::uint32_t>(index) * 2891336453u;
    x ^= x >> 16;
    x *= 2246822519u;
    x ^= x >> 13;
    return static_cast<float>(x & 0xffu) / 255.0f;
}

void fill(Renderer &renderer, const Rect &r, Color c) {
    renderer.rectf(r, c);
}

void hline(Renderer &renderer, float x, float y, float w, Color c, float thickness = 1.0f) {
    renderer.rectf(rect(x, y, w, thickness), c);
}

void vline(Renderer &renderer, float x, float y, float h, Color c, float thickness = 1.0f) {
    renderer.rectf(rect(x, y, thickness, h), c);
}

void draw_ruler(Renderer &renderer, const Arrangement &arrangement, const Layout &layout) {
    fill(renderer, layout.ruler, kChromeLight);
    hline(renderer, layout.ruler.x, layout.ruler.y + layout.ruler.h - 1.0f,
          layout.ruler.w, kLineStrong);

    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;

    const float first_beat = std::floor(arrangement.scroll_beats());
    const float last_beat = arrangement.scroll_beats() + layout.ruler.w / ppb + 1.0f;

    for (float beat = first_beat; beat <= last_beat; beat += 1.0f) {
        const float x = layout.ruler.x +
                        (beat - arrangement.scroll_beats()) * ppb;
        if (x < layout.ruler.x || x > layout.ruler.x + layout.ruler.w) continue;

        const bool is_bar = std::fabs(std::fmod(beat, 4.0f)) < 0.001f;
        const float h = is_bar ? 12.0f : 6.0f;
        vline(renderer, x, layout.ruler.y + layout.ruler.h - h, h,
              is_bar ? kTextDim : kLine);

        if (is_bar) {
            char label[16];
            std::snprintf(label, sizeof(label), "%d", static_cast<int>(beat / 4.0f) + 1);
            renderer.text(x + 3.0f, layout.ruler.y + 4.0f, label, kTextDim, 1);
        }
    }
}

void draw_grid(Renderer &renderer, const Arrangement &arrangement, const Layout &layout) {
    const Rect &a = layout.arrange;
    const float track_h = arrangement.track_height();
    const int visible_tracks = static_cast<int>(std::ceil(a.h / track_h)) + 1;

    for (int i = 0; i < visible_tracks; ++i) {
        const float y = a.y + static_cast<float>(i) * track_h;
        const Color row = (i & 1) ? kChrome : kBg;
        fill(renderer, rect(a.x, y, a.w, track_h), row);
        hline(renderer, a.x, y, a.w, kLine);
    }

    if (!arrangement.grid_visible()) return;

    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;

    const float first_beat = std::floor(arrangement.scroll_beats());
    const float last_beat = arrangement.scroll_beats() + a.w / ppb + 1.0f;

    for (float beat = first_beat; beat <= last_beat; beat += 1.0f) {
        const float x = a.x + (beat - arrangement.scroll_beats()) * ppb;
        if (x < a.x || x > a.x + a.w) continue;

        const bool is_bar = std::fabs(std::fmod(beat, 4.0f)) < 0.001f;
        vline(renderer, x, a.y, a.h, is_bar ? kLineStrong : kLine, 1.0f);
    }
}

void draw_clip_body(Renderer &renderer, const Clip &clip, const Color &color,
                    const Rect &r, int view_mode) {
    fill(renderer, r, color);
    hline(renderer, r.x, r.y, r.w, kClipBorder);
    hline(renderer, r.x, r.y + r.h - 1.0f, r.w, kClipBorder);
    vline(renderer, r.x, r.y, r.h, kClipBorder);
    vline(renderer, r.x + r.w - 1.0f, r.y, r.h, kClipBorder);

    const Color stripe = rgba(color.r * 1.25f, color.g * 1.25f, color.b * 1.25f);
    fill(renderer, rect(r.x + 1.0f, r.y + 1.0f, r.w - 2.0f, 3.0f), stripe);

    const float inner_x = r.x + 5.0f;
    const float inner_y = r.y + 8.0f;
    const float inner_w = r.w - 10.0f;
    const float inner_h = r.h - 14.0f;
    if (inner_w <= 2.0f || inner_h <= 2.0f) return;

    if (view_mode == 1) {
        for (int i = 0; i < 5; ++i) {
            const float seg_x = inner_x + static_cast<float>(i) * (inner_w / 5.0f) + 2.0f;
            const float seg_w = inner_w / 5.0f - 5.0f;
            fill(renderer, rect(seg_x, inner_y + 4.0f, seg_w, inner_h - 8.0f),
                 rgba(0.030f, 0.040f, 0.060f, 0.35f));
        }
        return;
    }

    if (view_mode == 2) {
        for (int i = 0; i < 8; ++i) {
            const float row_h = inner_h / 8.0f;
            const float offset = pseudo_random(clip.seed, i) * inner_w * 0.45f;
            const float width = inner_w * (0.15f + pseudo_random(clip.seed, i + 31) * 0.40f);
            fill(renderer,
                 rect(inner_x + offset,
                      inner_y + static_cast<float>(i) * row_h + 1.0f,
                      width,
                      std::max(2.0f, row_h - 2.0f)),
                 rgba(0.030f, 0.040f, 0.060f, 0.45f));
        }
        return;
    }

    const float center_y = inner_y + inner_h * 0.5f;
    const float step = 4.0f;
    for (float x = inner_x; x + step <= inner_x + inner_w; x += step) {
        const int index = static_cast<int>((x - inner_x) / step);
        const float v = pseudo_random(clip.seed, index);
        const float amp = (0.18f + v * 0.82f) * (inner_h * 0.5f);
        fill(renderer, rect(x, center_y - amp, 2.0f, amp * 2.0f),
             rgba(0.030f, 0.040f, 0.060f, 0.42f));
    }
}

void draw_clips(Renderer &renderer, const Arrangement &arrangement, const Layout &layout) {
    const Rect &a = layout.arrange;
    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;

    const float track_h = arrangement.track_height();

    for (int i = 0; i < arrangement.clip_count(); ++i) {
        const Clip &clip = arrangement.clip(i);
        if (clip.track >= arrangement.track_count()) continue;

        const float x = a.x + (clip.start_beat - arrangement.scroll_beats()) * ppb;
        const float w = clip.length_beats * ppb;
        const float y = a.y + static_cast<float>(clip.track) * track_h + 6.0f;
        const float h = track_h - 12.0f;

        if (x + w < a.x || x > a.x + a.w || y + h < a.y || y > a.y + a.h) continue;

        const float cx = std::max(x, a.x);
        const float cw = std::min(x + w, a.x + a.w) - cx;
        if (cw <= 1.0f) continue;

        const Rect clip_rect = rect(cx, y, cw, h);
        const Color color = arrangement.track(clip.track).color;
        draw_clip_body(renderer, clip, color, clip_rect, arrangement.view_mode());
    }
}

void draw_track_headers(Renderer &renderer, const Arrangement &arrangement,
                        const Layout &layout) {
    const Rect &t = layout.track_headers;
    fill(renderer, t, kChrome);
    vline(renderer, t.x + t.w - 1.0f, t.y, t.h, kLineStrong);

    const float track_h = arrangement.track_height();
    for (int i = 0; i < arrangement.track_count(); ++i) {
        const float y = t.y + static_cast<float>(i) * track_h;
        if (y > t.y + t.h) break;

        if (i & 1) {
            fill(renderer, rect(t.x, y, t.w, track_h), kChromeLight);
        }

        fill(renderer, rect(t.x + 10.0f, y + 14.0f, 8.0f, 8.0f),
             arrangement.track(i).color);
        renderer.text(t.x + 28.0f, y + 11.0f,
                      arrangement.track(i).name.c_str(), kText, 1);
        renderer.text(t.x + 28.0f, y + 30.0f, "STEREO", kTextDim, 1);

        hline(renderer, t.x, y + track_h - 1.0f, t.w, kLine);
    }
}

void draw_panel(Renderer &renderer, const Layout &layout) {
    fill(renderer, layout.panel, kChrome);
    vline(renderer, layout.panel.x, layout.panel.y, layout.panel.h, kLineStrong);

    const Rect &m = layout.meters;
    fill(renderer, m, kBg);
    vline(renderer, m.x, m.y, m.h, kLine);
    vline(renderer, m.x + m.w - 1.0f, m.y, m.h, kLine);
    hline(renderer, m.x, m.y, m.w, kLine);
    hline(renderer, m.x, m.y + m.h - 1.0f, m.w, kLine);

    renderer.text(layout.panel.x + 16.0f, layout.panel.y + 16.0f,
                  "METERS", kTextDim, 1);
    renderer.text(layout.panel.x + 16.0f,
                  layout.panel.y + meter_height() + 8.0f,
                  "DISPLAY", kTextDim, 1);
}

} // namespace

Arrangement::Arrangement() {
    tracks_.push_back({"DRUMS", rgba(0.850f, 0.430f, 0.260f)});
    tracks_.push_back({"BASS",  rgba(0.300f, 0.680f, 0.470f)});
    tracks_.push_back({"KEYS",  rgba(0.400f, 0.580f, 0.900f)});
    tracks_.push_back({"PAD",   rgba(0.680f, 0.430f, 0.850f)});
    tracks_.push_back({"LEAD",  rgba(0.900f, 0.700f, 0.300f)});
    tracks_.push_back({"FX",    rgba(0.350f, 0.720f, 0.800f)});

    const float starts[10] = {0.0f, 8.0f, 4.0f, 16.0f, 12.0f,
                              24.0f, 20.0f, 32.0f, 28.0f, 40.0f};
    const float lengths[10] = {7.5f, 7.5f, 7.5f, 7.5f, 11.5f,
                               7.5f, 11.5f, 7.5f, 11.5f, 15.5f};

    for (int i = 0; i < 10; ++i) {
        clips_.push_back({i % 6, starts[i], lengths[i], 100 + i * 17});
    }
}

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

void Arrangement::set_pixels_per_beat(float value) {
    pixels_per_beat_ = std::max(8.0f, std::min(160.0f, value));
}

void Arrangement::set_scroll_beats(float value) {
    scroll_beats_ = std::max(0.0f, std::min(total_beats() - 4.0f, value));
}

void draw_static_scene(Renderer &renderer, const Arrangement &arrangement,
                       const Layout &layout) {
    fill(renderer, rect(0.0f, 0.0f,
                        static_cast<float>(layout.width),
                        static_cast<float>(layout.height)), kBg);

    fill(renderer, layout.toolbar, kChrome);
    hline(renderer, 0.0f, layout.toolbar.h - 1.0f, layout.toolbar.w, kLineStrong);

    fill(renderer, layout.corner, kChromeLight);
    hline(renderer, layout.corner.x, layout.corner.y + layout.corner.h - 1.0f,
          layout.corner.w, kLineStrong);
    vline(renderer, layout.corner.x + layout.corner.w - 1.0f,
          layout.corner.y, layout.corner.h, kLineStrong);

    renderer.text(14.0f, 20.0f, "NEOWAVE POC", kText, 2);
    renderer.text(180.0f, 24.0f, "RETAINED UI / CACHED ARRANGEMENT", kTextDim, 1);

    draw_ruler(renderer, arrangement, layout);
    draw_grid(renderer, arrangement, layout);
    draw_clips(renderer, arrangement, layout);
    draw_track_headers(renderer, arrangement, layout);
    draw_panel(renderer, layout);
}

} // namespace nw
