#ifndef NW_WHEEL_ACCELERATION_H
#define NW_WHEEL_ACCELERATION_H

#include <cmath>

namespace nw {

constexpr double kWheelDecaySeconds = 0.25;
constexpr float kWheelGain = 9.0f;
constexpr float kWheelRamp = 3.5f;

/* Input-side acceleration only. It maps raw wheel/trackpad deltas to more
 * pixels while the user keeps scrolling, then returns to 1:1 after a pause.
 * There is no per-frame animation: the returned pixel delta is applied on the
 * same event, so motion stays direct and never coasts. */
struct WheelAcceleration {
    double last_time_s = 0.0;
    float recent = 0.0f;

    float step(float delta, double now_s) {
        if (delta == 0.0f) return 0.0f;

        double dt = 0.0;
        if (last_time_s > 0.0) {
            dt = now_s - last_time_s;
            if (dt < 0.0) dt = 0.0;
        }
        last_time_s = now_s;

        /* Decay the recent input history only when a new event arrives. This
         * prevents a fast gesture from carrying over after the user stops. */
        float value = dt > 0.0
            ? recent * static_cast<float>(
                  std::exp(-dt / kWheelDecaySeconds))
            : recent;
        if ((value > 0.0f && delta < 0.0f) ||
            (value < 0.0f && delta > 0.0f)) {
            value = 0.0f;
        }
        value += delta;
        recent = value;

        /* Smooth saturating curve: ~1x for fine motion, up to ~10x for fast
         * repeated motion. The scale changes gradually with accumulated input
         * instead of jumping to a fixed pixels-per-notch amount. */
        const float scale =
            1.0f + kWheelGain *
                       (1.0f - std::exp(-std::fabs(value) / kWheelRamp));
        return delta * scale;
    }
};

} // namespace nw

#endif
