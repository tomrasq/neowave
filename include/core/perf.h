#ifndef NW_CORE_PERF_H
#define NW_CORE_PERF_H

namespace nw {

/* Tiny UI-thread profiler.
 *
 * Set NW_PROFILE=1 to enable it; the environment is read once, on the first
 * call from the UI thread. When disabled, every function below is a no-op and
 * no state is touched. There are no locks, maps, strings or heap allocations
 * anywhere in this API, so an accidental call from the audio callback cannot
 * allocate. Sampling is a single start timestamp plus one fixed-size table
 * update; nesting and cross-thread use are intentionally not supported.
 *
 * Typical use in main.cpp:
 *
 *   nw::perf_begin_sample();
 *   draw_frame();
 *   nw::perf_end_sample("frame");
 *   ...
 *   nw::perf_dump();  // once at shutdown
 *
 * Names longer than 63 characters are truncated. Set NW_PROFILE_LOG=path to
 * send the summary to that file instead of stderr. Each sample writes one
 * machine-readable line:
 *
 *   perf key=NAME samples=N total_us=T avg_us=A min_us=MIN max_us=MAX
 */
bool perf_enabled();
void perf_begin_sample();
void perf_end_sample(const char *name);
void perf_dump();

} // namespace nw

#endif
