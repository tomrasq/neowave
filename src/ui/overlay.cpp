#include "ui/overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace nw {

namespace {

const Color kNeedle       = rgba(1.000f, 0.400f, 0.320f);
const Color kNeedleGlow   = rgba(1.000f, 0.400f, 0.320f, 0.18f);
const Color kSelection    = rgba(0.250f, 0.560f, 0.950f);
const Color kSelectionBg  = rgba(0.250f, 0.560f, 0.950f, 0.16f);
const Color kText         = rgba(0.900f, 0.920f, 0.960f);
const Color kTextDim      = rgba(0.560f, 0.600f, 0.670f);
const Color kMeterTrack   = rgba(0.030f, 0.040f, 0.060f);
const Color kMeterGreen   = rgba(0.250f, 0.820f, 0.420f);
const Color kMeterYellow  = rgba(0.950f, 0.780f, 0.220f);
const Color kMeterRed     = rgba(0.950f, 0.300f, 0.260f);

Color meter_color(int segment, int count) {
    const float t = static_cast<float>(segment) / static_cast<float>(count);
    if (t < 0.70f) return kMeterGreen;
    if (t < 0.88f) return kMeterYellow;
    return kMeterRed;
}

void draw_meter_bar(Renderer &renderer, const Rect &r, float level, float peak) {
    const int segments = 14;
    const float gap = 2.0f;
    const float seg_h = (r.h - static_cast<float>(segments - 1) * gap) /
                        static_cast<float>(segments);

    renderer.rectf(r, kMeterTrack);

    for (int i = 0; i < segments; ++i) {
        const float threshold = static_cast<float>(i) / static_cast<float>(segments);
        const float y = r.y + r.h - static_cast<float>(i + 1) * seg_h -
                        static_cast<float>(i) * gap;
        if (level > threshold) {
            renderer.rectf(rect(r.x, y, r.w, seg_h), meter_color(i, segments));
        }
    }

    const float peak_y = r.y + r.h -
                         std::max(0.0f, std::min(1.0f, peak)) * r.h;
    renderer.rectf(rect(r.x - 2.0f, peak_y - 1.0f, r.w + 4.0f, 2.0f), kText);
}

void draw_needle(Renderer &renderer, const Layout &layout,
                 const Arrangement &arrangement, double loop_time) {
    const Rect &a = layout.arrange;
    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;

    const float beat = static_cast<float>(arrangement.beat_from_time(loop_time));
    const float x = a.x + (beat - arrangement.scroll_beats()) * ppb;
    if (x < a.x || x > a.x + a.w) return;

    renderer.rectf(rect(x - 6.0f, a.y, 12.0f, a.h), kNeedleGlow);
    renderer.rectf(rect(x - 1.0f, a.y, 2.0f, a.h), kNeedle);

    renderer.line(x - 5.0f, a.y + 1.0f, x, a.y + 9.0f, 2.0f, kNeedle);
    renderer.line(x, a.y + 9.0f, x + 5.0f, a.y + 1.0f, 2.0f, kNeedle);
}

void draw_selection(Renderer &renderer, const OverlayState &state) {
    if (!state.selecting) return;
    const Rect r = state.selection_rect;
    renderer.rectf(r, kSelectionBg);
    renderer.rectf(rect(r.x, r.y, r.w, 1.0f), kSelection);
    renderer.rectf(rect(r.x, r.y + r.h - 1.0f, r.w, 1.0f), kSelection);
    renderer.rectf(rect(r.x, r.y, 1.0f, r.h), kSelection);
    renderer.rectf(rect(r.x + r.w - 1.0f, r.y, 1.0f, r.h), kSelection);
}

void draw_clock(Renderer &renderer, const Layout &layout,
                double loop_time, bool playing) {
    const int total_cs = static_cast<int>(loop_time * 100.0);
    const int minutes = total_cs / 6000;
    const int seconds = (total_cs / 100) % 60;
    const int centis = total_cs % 100;

    char clock_buf[32];
    std::snprintf(clock_buf, sizeof(clock_buf), "%02d:%02d:%02d",
                  minutes, seconds, centis);

    const float x = layout.panel.x + 14.0f;
    renderer.text(x, 18.0f, clock_buf, kText, 2);
    renderer.text(x + 150.0f, 24.0f, playing ? "PLAY" : "STOP", kTextDim, 1);
}

} // namespace

void draw_overlay(Renderer &renderer, const Layout &layout,
                  const Arrangement &arrangement, OverlayState &state,
                  double loop_time, float meter_l, float meter_r,
                  float dt, bool playing) {
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.1f) dt = 0.1f;

    const float follow = 1.0f - std::exp(-dt * 18.0f);
    state.meter_l += (meter_l - state.meter_l) * follow;
    state.meter_r += (meter_r - state.meter_r) * follow;

    state.peak_l = meter_l > state.peak_l ? meter_l : state.peak_l - dt * 0.45f;
    state.peak_r = meter_r > state.peak_r ? meter_r : state.peak_r - dt * 0.45f;
    state.peak_l = std::max(0.0f, state.peak_l);
    state.peak_r = std::max(0.0f, state.peak_r);

    draw_selection(renderer, state);
    draw_needle(renderer, layout, arrangement, loop_time);
    draw_clock(renderer, layout, loop_time, playing);

    const Rect &m = layout.meters;
    const float bar_w = (m.w - 42.0f) * 0.5f;
    const float bar_y = m.y + 26.0f;
    const float bar_h = m.h - 38.0f;

    renderer.text(m.x + 8.0f, m.y + 8.0f, "L", kTextDim, 1);
    renderer.text(m.x + bar_w + 26.0f, m.y + 8.0f, "R", kTextDim, 1);

    draw_meter_bar(renderer,
                   rect(m.x + 8.0f, bar_y, bar_w, bar_h),
                   state.meter_l, state.peak_l);
    draw_meter_bar(renderer,
                   rect(m.x + bar_w + 26.0f, bar_y, bar_w, bar_h),
                   state.meter_r, state.peak_r);
}

} // namespace nw
