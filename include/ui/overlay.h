#ifndef NW_OVERLAY_H
#define NW_OVERLAY_H

#include "model/arrangement.h"
#include "ui/layout.h"

namespace nw {

Rect transport_clock_rect(const Renderer &renderer, const Layout &layout);

struct OverlayState {
    float meter_l = 0.0f;
    float meter_r = 0.0f;
    float peak_l = 0.0f;
    float peak_r = 0.0f;
    float clip_hold_l = 0.0f;
    float clip_hold_r = 0.0f;
    float clip_db_l = 0.0f;
    float clip_db_r = 0.0f;
    bool selecting = false;
    Rect selection_rect{};
};

void draw_overlay(Renderer &renderer, const Layout &layout,
                  const Arrangement &arrangement, OverlayState &state,
                  double loop_time, float meter_l, float meter_r,
                  float dt, bool playing);

} // namespace nw

#endif
