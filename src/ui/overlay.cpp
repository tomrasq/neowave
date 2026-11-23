#include "ui/overlay.h"

#include "ui/theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace nw {

namespace {

const Color kMeterGreen   = c255(98, 236, 134);
const Color kMeterYellow  = c255(255, 205, 120);
const Color kMeterRed     = c255(242, 56, 68);

Color meter_color(float t) {
    if (t < 0.70f) return kMeterGreen;
    if (t < 0.88f) return kMeterYellow;
    return kMeterRed;
}

void draw_meter_bar(Renderer &renderer, const Rect &r, float level, float peak) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;

    renderer.rectf_rounded(r, kThemeBgDark, 1);

    const int segments = std::max(4, static_cast<int>(r.h / 14.0f));
    const float gap = 2.0f;
    const float seg_h =
        (r.h - 4.0f - static_cast<float>(segments - 1) * gap) /
        static_cast<float>(segments);
    if (seg_h <= 0.0f) return;

    for (int i = 0; i < segments; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        if (level <= t) continue;
        const float y = r.y + r.h - 2.0f -
                        static_cast<float>(i + 1) * seg_h -
                        static_cast<float>(i) * gap;
        renderer.rectf(rect(r.x + 2.0f, y, r.w - 4.0f, seg_h), meter_color(t));
    }

    const float peak_y = r.y + r.h - 2.0f -
                         std::max(0.0f, std::min(1.0f, peak)) * (r.h - 4.0f);
    renderer.rectf(rect(r.x, peak_y - 1.0f, r.w, 2.0f), kThemeTextLight);
}

void draw_needle(Renderer &renderer, const Layout &layout,
                 const Arrangement &arrangement, double loop_time) {
    const Rect &a = layout.arrange;
    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;

    const float beat = static_cast<float>(arrangement.beat_from_time(loop_time));
    const float x = a.x + (beat - arrangement.scroll_beats()) * ppb;
    if (x < a.x || x > a.x + a.w) return;

    renderer.rectf(rect(x - 4.0f, a.y, 8.0f, a.h),
                   rgba(kThemeNeedle.r, kThemeNeedle.g,
                        kThemeNeedle.b, 0.16f));
    renderer.rectf(rect(x - 1.0f, a.y, 2.0f, a.h), kThemeNeedle);

    renderer.line(x - 5.0f, layout.ruler.y + 1.0f, x,
                  layout.ruler.y + 9.0f, 2.0f, kThemeNeedle);
    renderer.line(x, layout.ruler.y + 9.0f, x + 5.0f,
                  layout.ruler.y + 1.0f, 2.0f, kThemeNeedle);
}

void draw_selection(Renderer &renderer, const OverlayState &state) {
    if (!state.selecting) return;
    const Rect r = state.selection_rect;
    renderer.rectf(rect(r.x, r.y, r.w, r.h), kThemeSelectionFill);
    renderer.rectf(rect(r.x, r.y, r.w, 1.0f), kThemeSelectionLine);
    renderer.rectf(rect(r.x, r.y + r.h - 1.0f, r.w, 1.0f), kThemeSelectionLine);
    renderer.rectf(rect(r.x, r.y, 1.0f, r.h), kThemeSelectionLine);
    renderer.rectf(rect(r.x + r.w - 1.0f, r.y, 1.0f, r.h), kThemeSelectionLine);
}

float char_width(Renderer &renderer, char ch, FontId font) {
    const char text[2] = {ch, '\0'};
    return renderer.text_width(text, font);
}

void draw_clock(Renderer &renderer, const Rect &box, double loop_time,
                bool playing) {
    const int total_ms = static_cast<int>(std::max(0.0, loop_time) * 1000.0);
    const int minutes = total_ms / 60000;
    const int seconds = (total_ms / 1000) % 60;
    const int millis = total_ms % 1000;

    char clock_buf[32];
    std::snprintf(clock_buf, sizeof(clock_buf), "%02d:%02d.%03d",
                  minutes, seconds, millis);

    const char *reference = "00:00.000";
    const FontId font = FontId::Large;
    float slots[16] = {};
    float total_width = 0.0f;
    for (int i = 0; clock_buf[i] && i < 16; ++i) {
        slots[i] = reference[i]
            ? char_width(renderer, reference[i], font)
            : char_width(renderer, clock_buf[i], font);
        total_width += slots[i];
    }

    renderer.rectf_rounded(box, kThemeBgDark, 1);
    renderer.rectf(rect(box.x, box.y + box.h - 1.0f, box.w, 1.0f),
                   kThemeShadow);

    const float text_y = box.y + std::max(4.0f, (box.h - 28.0f) * 0.5f);
    float x = box.x + std::max(4.0f, (box.w - total_width) * 0.5f);
    for (int i = 0; clock_buf[i] && i < 16; ++i) {
        const char text[2] = {clock_buf[i], '\0'};
        const float glyph_w = char_width(renderer, clock_buf[i], font);
        renderer.text(x + std::max(0.0f, (slots[i] - glyph_w) * 0.5f),
                      text_y, text, kThemeAccentLight, font);
        x += slots[i];
    }

    if (box.w > 190.0f) {
        renderer.text(box.x + box.w - 38.0f, box.y + box.h - 14.0f,
                      playing ? "PLAY" : "STOP",
                      playing ? kThemeAccentGreen : kThemeTextDim,
                      FontId::Small);
    }
}

void draw_master_meters(Renderer &renderer, const Layout &layout,
                        const OverlayState &state) {
    const Rect &m = layout.master;
    if (m.w <= 40.0f || m.h <= 10.0f) return;

    const float bar_w = std::min(180.0f, m.w * 0.28f);
    const float bar_h = 8.0f;
    const float y = m.y + m.h - bar_h - 10.0f;
    const float x = m.x + m.w - bar_w - 16.0f;

    renderer.rectf(rect(x - 6.0f, y - 5.0f, bar_w * 2.0f + 18.0f,
                        bar_h + 12.0f), kThemeBgDark);
    const float half = (bar_w - 4.0f) * 0.5f;
    renderer.rectf(rect(x, y, half, bar_h), kThemeBgMedium);
    renderer.rectf(rect(x + half + 4.0f, y, half, bar_h), kThemeBgMedium);
    renderer.rectf(rect(x, y, half * std::max(0.0f, std::min(1.0f, state.meter_l)),
                        bar_h), kMeterGreen);
    renderer.rectf(rect(x + half + 4.0f, y,
                        half * std::max(0.0f, std::min(1.0f, state.meter_r)),
                        bar_h), kMeterGreen);
}

} // namespace

Rect transport_clock_rect(const Renderer &renderer, const Layout &layout) {
    const float text_w = renderer.text_width("00:00.000", FontId::Large);
    const float w = std::max(168.0f, text_w + 32.0f);
    const float h = 40.0f;
    return rect((layout.toolbar.w - w) * 0.5f,
                (layout.toolbar.h - h) * 0.5f, w, h);
}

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

    draw_clock(renderer, transport_clock_rect(renderer, layout),
               loop_time, playing);

    renderer.scissor(layout.arrange);
    draw_selection(renderer, state);
    renderer.clear_scissor();

    draw_needle(renderer, layout, arrangement, loop_time);
    draw_master_meters(renderer, layout, state);

    const Rect &m = layout.meters;
    const float bar_w = (m.w - 20.0f) * 0.5f;
    const float bar_y = m.y + 24.0f;
    const float bar_h = m.h - 32.0f;
    if (bar_w > 2.0f && bar_h > 4.0f) {
        renderer.text(m.x + 5.0f, m.y + 7.0f, "L", kThemeText,
                      FontId::Small);
        renderer.text(m.x + bar_w + 15.0f, m.y + 7.0f, "R", kThemeText,
                      FontId::Small);
        draw_meter_bar(renderer, rect(m.x + 4.0f, bar_y, bar_w, bar_h),
                       state.meter_l, state.peak_l);
        draw_meter_bar(renderer,
                       rect(m.x + bar_w + 12.0f, bar_y, bar_w, bar_h),
                       state.meter_r, state.peak_r);
    }
}

} // namespace nw
