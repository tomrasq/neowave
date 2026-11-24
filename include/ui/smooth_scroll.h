#ifndef NW_SMOOTH_SCROLL_H
#define NW_SMOOTH_SCROLL_H

#include <algorithm>
#include <cmath>

namespace nw {

/* Legacy-style scroll easing: wheel events move a target and each frame the
 * visible value closes a fixed fraction of the remaining distance. The rate
 * never accelerates with wheel speed, matching the old Neowave scrollers. */
struct SmoothScroll {
    float value = 0.0f;
    float target = 0.0f;
    float min_value = 0.0f;
    float max_value = 0.0f;

    void set_bounds(float lo, float hi) {
        min_value = lo;
        max_value = std::max(lo, hi);
        value = clamp(value);
        target = clamp(target);
    }

    /* Immediate positioning, used for programmatic seeks and scrollbar drags. */
    void set(float v) {
        value = clamp(v);
        target = value;
    }

    /* Queue a new resting position; update() eases the visible value toward it. */
    void glide(float v) { target = clamp(v); }
    void add(float delta) { glide(target + delta); }

    float update() {
        const float delta = target - value;
        if (std::fabs(delta) < 0.05f) value = target;
        else value += delta * 0.25f;
        return value;
    }

    bool settling() const { return std::fabs(target - value) >= 0.05f; }

private:
    float clamp(float v) const {
        return std::max(min_value, std::min(max_value, v));
    }
};

} // namespace nw

#endif
