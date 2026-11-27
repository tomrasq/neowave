#ifndef NW_SCROLL_VALUE_H
#define NW_SCROLL_VALUE_H

#include <algorithm>

namespace nw {

/* A plain scroll position. Wheel deltas apply immediately and linearly: there
 * is no target, easing, or inertia to settle on a later frame. */
struct ScrollValue {
    float value = 0.0f;
    float min_value = 0.0f;
    float max_value = 0.0f;

    void set_bounds(float lo, float hi) {
        min_value = lo;
        max_value = std::max(lo, hi);
        value = clamp(value);
    }

    void set(float v) { value = clamp(v); }
    void add(float delta) { set(value + delta); }

private:
    float clamp(float v) const {
        return std::max(min_value, std::min(max_value, v));
    }
};

} // namespace nw

#endif
