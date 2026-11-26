#include "ui/overlay.h"

#include "ui/theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace nw {

namespace {

constexpr float kMeterWidth = 16.0f;
constexpr float kMeterClipWidth = 16.0f;
constexpr float kMeterMaxHeight = 480.0f;
constexpr float kMeterPadding = 4.0f;
constexpr float kMeterBarGap = 6.0f;
constexpr float kMeterClipHeight = 4.0f;
constexpr float kReadoutGap = 8.0f;
constexpr float kClipHoldSeconds = 1.5f;

float linear_to_db(float linear) {
    if (linear <= 0.00001f) return -60.0f;
    const float db = 20.0f * std::log10(linear);
    if (db < -60.0f) return -60.0f;
    return db;
}

float db_to_normalized(float db) {
    if (db <= -60.0f) return 0.0f;
    if (db >= 0.0f) return 1.0f;
    return (db + 60.0f) / 60.0f;
}

Color lerp_color(Color a, Color b, float t) {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    return rgba(a.r + t * (b.r - a.r),
                a.g + t * (b.g - a.g),
                a.b + t * (b.b - a.b));
}

void draw_meter_bar(Renderer &renderer, float x, float y, float h,
                    float level) {
    if (h <= 0.0f) return;

    renderer.rectf(rect(x, y, kMeterWidth, h), kThemeMeterTrough);
    const float fill = db_to_normalized(linear_to_db(level));
    if (fill <= 0.001f) return;

    const Color bottom = c255(0, 255, 77);
    const Color mid1 = c255(204, 255, 77);
    const Color mid2 = c255(255, 128, 77);
    const Color top = c255(255, 0, 77);

    const float bottom_y = y + h;
    const float active_top = bottom_y - h * fill;
    const int slices = static_cast<int>(h * fill);
    for (int i = 0; i < slices; ++i) {
        const float sy = active_top + static_cast<float>(i);
        const float t = (bottom_y - sy) / h;
        Color color;
        if (t <= 0.70f) {
            color = lerp_color(bottom, mid1, t / 0.70f);
        } else if (t <= 0.90f) {
            color = lerp_color(mid1, mid2, (t - 0.70f) / 0.20f);
        } else {
            color = lerp_color(mid2, top, (t - 0.90f) / 0.10f);
        }
        renderer.rectf(rect(x, std::floor(sy), kMeterWidth, 1.0f), color);
    }
}

/* Readouts sit in the header above the bar. Each label is aligned to the
 * inner edge of its clip box: the left label ends at the left box's right
 * edge, and the right label starts at the right box's left edge. */
void draw_meter_readout(Renderer &renderer, float label_edge_x,
                        float clip_center_x, float label_y,
                        const char *label, bool clipped, bool label_right) {
    const float label_h = renderer.text_height(FontId::Tiny);
    const float clip_y = label_y + label_h + kReadoutGap;

    const float label_w = renderer.text_width(label, FontId::Tiny);
    const float label_x = label_right ? label_edge_x - label_w : label_edge_x;
    renderer.text(label_x, label_y, label, kThemeMeterText, FontId::Tiny);
    renderer.rectf(rect(clip_center_x - kMeterClipWidth * 0.5f, clip_y,
                        kMeterClipWidth, kMeterClipHeight),
                   clipped ? kThemeAccentRed : kThemeMeterClipIdle);
}

void draw_needle(Renderer &renderer, const Layout &layout,
                 const Arrangement &arrangement, double loop_time) {
    const Rect &a = layout.arrange;
    const float ppb = arrangement.pixels_per_beat();
    if (ppb <= 0.0f) return;

    const float beat = static_cast<float>(arrangement.beat_from_time(loop_time));
    const float needle_x = a.x + (beat - arrangement.scroll_beats()) * ppb;
    if (needle_x < a.x || needle_x > a.x + a.w) return;

    const int x = static_cast<int>(needle_x) + 1;
    renderer.scissor(a);
    renderer.rectf(rect(static_cast<float>(x - 1), a.y, 2.0f, a.h),
                   kThemeNeedle);
    for (int i = 0; i < 10; ++i) {
        const int w = 10 - i;
        renderer.rectf(rect(static_cast<float>(x - w / 2), a.y + i,
                            static_cast<float>(w), 1.0f), kThemeNeedle);
    }
    renderer.clear_scissor();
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
    const FontId font = FontId::MonoClock;
    /* The legacy clock lays each character in an integer-width slot from
     * the same reference reading, then centres the block in the box. */
    float slots[16] = {};
    float total_width = 0.0f;
    for (int i = 0; clock_buf[i] && i < 16; ++i) {
        const char ch = reference[i] ? reference[i] : clock_buf[i];
        slots[i] = std::floor(char_width(renderer, ch, font) + 0.5f);
        total_width += slots[i];
    }

    renderer.rectf(box, kThemeClockBg);

    const float text_y =
        box.y + (box.h - renderer.text_height(font)) * 0.5f;
    float x = box.x + std::floor((box.w - total_width) * 0.5f) + 1.0f;
    for (int i = 0; clock_buf[i] && i < 16; ++i) {
        const char text[2] = {clock_buf[i], '\0'};
        const float glyph_w = char_width(renderer, clock_buf[i], font);
        renderer.text(x + std::floor((slots[i] - glyph_w) * 0.5f),
                      text_y, text, kThemeClockText, font);
        x += slots[i];
    }

    if (box.w > 190.0f) {
        renderer.text(box.x + box.w - 38.0f, box.y + box.h - 14.0f,
                      playing ? "PLAY" : "STOP",
                      playing ? kThemeClockPlay : kThemeTextDim,
                      FontId::Small);
    }
}

void draw_master_meters(Renderer &renderer, const Layout &layout,
                        const OverlayState &state) {
    const Rect &m = layout.meters;
    if (m.w <= 0.0f || m.h <= 0.0f) return;

    /* The panel fills the whole meter column, from below the ruler down to
     * (but not over) the pinned master strip. */
    renderer.rectf(m, kThemeMeterPanel);

    const float pair_w = kMeterWidth * 2.0f + kMeterBarGap;
    const float pair_x = m.x + (m.w - pair_w) * 0.5f;
    const float bar_l = pair_x;
    const float bar_r = pair_x + kMeterWidth + kMeterBarGap;

    /* Anchor the readouts to the bar: 8px from label to clip box, then 8px
     * from the clip box to the top of the meter column. */
    const float label_h = renderer.text_height(FontId::Tiny);
    const float min_top = m.y + kMeterPadding + label_h +
                          kReadoutGap + kMeterClipHeight + kReadoutGap;
    const float bar_bottom = m.y + m.h - kMeterPadding;
    if (bar_bottom <= min_top) return;

    const float h = std::max(1.0f, std::min(kMeterMaxHeight,
                                            bar_bottom - min_top));
    const float bar_y = bar_bottom - h;
    const float clip_y = bar_y - kReadoutGap - kMeterClipHeight;
    const float label_y = clip_y - kReadoutGap - label_h;

    draw_meter_bar(renderer, bar_l, bar_y, h, state.meter_l);
    draw_meter_bar(renderer, bar_r, bar_y, h, state.meter_r);

    char level_l[16];
    char level_r[16];
    std::snprintf(level_l, sizeof(level_l), "%.1f",
                  linear_to_db(state.meter_l));
    std::snprintf(level_r, sizeof(level_r), "%.1f",
                  linear_to_db(state.meter_r));

    draw_meter_readout(renderer, bar_l + kMeterWidth,
                       bar_l + kMeterWidth * 0.5f, label_y,
                       level_l, state.clip_hold_l > 0.0f, true);
    draw_meter_readout(renderer, bar_r, bar_r + kMeterWidth * 0.5f, label_y,
                       level_r, state.clip_hold_r > 0.0f, false);
}

void update_meter_state(OverlayState &state, float meter_l, float meter_r,
                        float dt) {
    const float release = std::exp(-7.0f * dt);
    state.meter_l = meter_l > state.meter_l ? meter_l : state.meter_l * release;
    state.meter_r = meter_r > state.meter_r ? meter_r : state.meter_r * release;

    state.peak_l = meter_l > state.peak_l ? meter_l : state.peak_l - dt * 0.45f;
    state.peak_r = meter_r > state.peak_r ? meter_r : state.peak_r - dt * 0.45f;
    state.peak_l = std::max(0.0f, state.peak_l);
    state.peak_r = std::max(0.0f, state.peak_r);

    if (meter_l > 1.0f) {
        const float db = linear_to_db(meter_l);
        if (db > state.clip_db_l) state.clip_db_l = db;
        state.clip_hold_l = kClipHoldSeconds;
    } else if (state.clip_hold_l > 0.0f) {
        state.clip_hold_l = std::max(0.0f, state.clip_hold_l - dt);
        if (state.clip_hold_l <= 0.0f) state.clip_db_l = 0.0f;
    }

    if (meter_r > 1.0f) {
        const float db = linear_to_db(meter_r);
        if (db > state.clip_db_r) state.clip_db_r = db;
        state.clip_hold_r = kClipHoldSeconds;
    } else if (state.clip_hold_r > 0.0f) {
        state.clip_hold_r = std::max(0.0f, state.clip_hold_r - dt);
        if (state.clip_hold_r <= 0.0f) state.clip_db_r = 0.0f;
    }
}

} // namespace

Rect transport_clock_rect(const Renderer &renderer, const Layout &layout) {
    const float text_w = renderer.text_width("00:00.000", FontId::MonoClock);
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
    update_meter_state(state, meter_l, meter_r, dt);

    draw_clock(renderer, transport_clock_rect(renderer, layout),
               loop_time, playing);

    renderer.scissor(layout.arrange);
    draw_selection(renderer, state);
    renderer.clear_scissor();

    draw_needle(renderer, layout, arrangement, loop_time);
    draw_master_meters(renderer, layout, state);
}

} // namespace nw
