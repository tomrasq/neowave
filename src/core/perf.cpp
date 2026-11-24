#include "core/perf.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nw {
namespace {

constexpr std::size_t kPerfSlots = 64;
constexpr std::size_t kPerfNameSize = 64;

struct PerfEntry {
    char name[kPerfNameSize];
    std::uint64_t samples = 0;
    std::uint64_t total_ns = 0;
    std::uint64_t min_ns = 0;
    std::uint64_t max_ns = 0;
};

struct PerfConfig {
    bool enabled = false;
    const char *log_path = nullptr;
};

PerfConfig read_config() {
    PerfConfig config;
    const char *profile = std::getenv("NW_PROFILE");
    config.enabled = profile && profile[0] != '\0' &&
                     std::strcmp(profile, "0") != 0;
    const char *log = std::getenv("NW_PROFILE_LOG");
    config.log_path = log && log[0] != '\0' ? log : nullptr;
    return config;
}

const PerfConfig &config() {
    /* Function-local static: the environment is inspected exactly once, on the
     * first UI-thread call. */
    static const PerfConfig value = read_config();
    return value;
}

PerfEntry g_entries[kPerfSlots];
std::size_t g_entry_count = 0;
std::uint64_t g_start_ns = 0;
bool g_sample_active = false;

std::uint64_t now_ns() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto value =
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    return value > 0 ? static_cast<std::uint64_t>(value) : 0;
}

void copy_name(char *dst, const char *src) {
    std::size_t i = 0;
    for (; i + 1 < kPerfNameSize && src[i] != '\0'; ++i) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

PerfEntry *find_entry(const char *name) {
    for (std::size_t i = 0; i < g_entry_count; ++i) {
        if (std::strcmp(g_entries[i].name, name) == 0) return &g_entries[i];
    }
    if (g_entry_count >= kPerfSlots) return nullptr;
    PerfEntry *entry = &g_entries[g_entry_count++];
    copy_name(entry->name, name);
    entry->samples = 0;
    entry->total_ns = 0;
    entry->min_ns = 0;
    entry->max_ns = 0;
    return entry;
}

void write_line(std::FILE *out, const PerfEntry &entry) {
    const std::uint64_t samples = entry.samples ? entry.samples : 1;
    const std::uint64_t avg = entry.total_ns / samples;
    const std::uint64_t to_us = 1000;
    std::fprintf(out,
                 "perf key=%s samples=%llu total_us=%llu avg_us=%llu "
                 "min_us=%llu max_us=%llu\n",
                 entry.name, static_cast<unsigned long long>(entry.samples),
                 static_cast<unsigned long long>(entry.total_ns / to_us),
                 static_cast<unsigned long long>(avg / to_us),
                 static_cast<unsigned long long>(entry.min_ns / to_us),
                 static_cast<unsigned long long>(entry.max_ns / to_us));
}

} // namespace

bool perf_enabled() { return config().enabled; }

void perf_begin_sample() {
    if (!perf_enabled()) return;
    g_start_ns = now_ns();
    g_sample_active = true;
}

void perf_end_sample(const char *name) {
    if (!perf_enabled() || !g_sample_active) return;
    g_sample_active = false;
    if (!name || name[0] == '\0') name = "<unnamed>";

    char key[kPerfNameSize];
    copy_name(key, name);
    const std::uint64_t end = now_ns();
    const std::uint64_t elapsed = end > g_start_ns ? end - g_start_ns : 0;

    PerfEntry *entry = find_entry(key);
    if (!entry) entry = find_entry("<other>");
    if (!entry) return;

    if (entry->samples == 0 || elapsed < entry->min_ns) entry->min_ns = elapsed;
    if (elapsed > entry->max_ns) entry->max_ns = elapsed;
    entry->total_ns += elapsed;
    ++entry->samples;
}

void perf_dump() {
    if (!perf_enabled()) return;

    std::FILE *out = stderr;
    std::FILE *file = nullptr;
    if (config().log_path) {
        file = std::fopen(config().log_path, "w");
        if (file) {
            out = file;
        } else {
            std::fprintf(stderr, "NW_PROFILE: cannot open log %s; using stderr\n",
                         config().log_path);
        }
    }

    if (g_entry_count == 0) {
        std::fputs("# NW_PROFILE enabled but no samples recorded\n", out);
    }
    for (std::size_t i = 0; i < g_entry_count; ++i) {
        write_line(out, g_entries[i]);
    }
    if (file) std::fclose(file);
}

} // namespace nw
