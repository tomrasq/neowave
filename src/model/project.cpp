#include "model/project.h"

#include <algorithm>
#include <cmath>

namespace nw {

std::int64_t ClipModel::start_samples(int sample_rate) const {
    if (sample_rate <= 0) return 0;
    return static_cast<std::int64_t>(start_time * static_cast<double>(sample_rate) + 0.5);
}

std::int64_t ClipModel::end_samples(int sample_rate) const {
    return start_samples(sample_rate) + active_length;
}

ClipSource *ProjectModel::add_clip_source(const ClipSource &source) {
    ClipSource stored = source;
    if (stored.id == kInvalidStableId) {
        stored.id = allocate_id();
    } else if (stored.id >= next_stable_id) {
        /* Loaded sources keep their file ids, so keep fresh allocations from
         * colliding with any id already present in the pool. */
        next_stable_id = stored.id + 1;
    }
    clip_sources.push_back(std::move(stored));
    return &clip_sources.back();
}

ClipSource *ProjectModel::find_source_by_id(StableId id) {
    if (id == kInvalidStableId) return nullptr;
    for (ClipSource &source : clip_sources) {
        if (source.id == id) return &source;
    }
    return nullptr;
}

const ClipSource *ProjectModel::find_source_by_id(StableId id) const {
    if (id == kInvalidStableId) return nullptr;
    for (const ClipSource &source : clip_sources) {
        if (source.id == id) return &source;
    }
    return nullptr;
}

ClipSource *ProjectModel::source_for(const ClipModel &clip) {
    return find_source_by_id(clip.source_id);
}

const ClipSource *ProjectModel::source_for(const ClipModel &clip) const {
    return find_source_by_id(clip.source_id);
}

void ProjectModel::prune_unused_sources() {
    std::vector<bool> used(clip_sources.size(), false);
    for (const TrackModel &track : tracks) {
        for (const ClipModel &clip : track.clips) {
            if (const ClipSource *source = find_source_by_id(clip.source_id)) {
                for (std::size_t i = 0; i < clip_sources.size(); ++i) {
                    if (&clip_sources[i] == source) {
                        used[i] = true;
                        break;
                    }
                }
            }
        }
    }
    std::vector<ClipSource> kept;
    kept.reserve(clip_sources.size());
    for (std::size_t i = 0; i < clip_sources.size(); ++i) {
        if (used[i]) kept.push_back(std::move(clip_sources[i]));
    }
    clip_sources = std::move(kept);
}

TrackModel *ProjectModel::find_track_by_index(int idx) {
    if (idx < 0 || static_cast<std::size_t>(idx) >= tracks.size()) return nullptr;
    return &tracks[static_cast<std::size_t>(idx)];
}

const TrackModel *ProjectModel::find_track_by_index(int idx) const {
    if (idx < 0 || static_cast<std::size_t>(idx) >= tracks.size()) return nullptr;
    return &tracks[static_cast<std::size_t>(idx)];
}

ClipModel *ProjectModel::find_clip_by_legacy_id(int track_idx, int clip_id) {
    TrackModel *track = find_track_by_index(track_idx);
    if (!track || clip_id < 0 || static_cast<std::size_t>(clip_id) >= track->clips.size()) {
        return nullptr;
    }
    return &track->clips[static_cast<std::size_t>(clip_id)];
}

const ClipModel *ProjectModel::find_clip_by_legacy_id(int track_idx, int clip_id) const {
    const TrackModel *track = find_track_by_index(track_idx);
    if (!track || clip_id < 0 || static_cast<std::size_t>(clip_id) >= track->clips.size()) {
        return nullptr;
    }
    return &track->clips[static_cast<std::size_t>(clip_id)];
}

TrackModel *ProjectModel::ensure_track_index(int idx) {
    if (idx < 0 || idx >= MAX_TRACKS) return nullptr;
    if (tracks.size() <= static_cast<std::size_t>(idx)) {
        tracks.resize(static_cast<std::size_t>(idx) + 1);
    }
    TrackModel *track = &tracks[static_cast<std::size_t>(idx)];
    if (track->id == kInvalidStableId) {
        track->id = allocate_id();
    }
    track->idx = idx;
    return track;
}

void ProjectModel::normalize_indices() {
    for (std::size_t t = 0; t < tracks.size(); ++t) {
        TrackModel &track = tracks[t];
        track.idx = static_cast<int>(t);
        if (track.id == kInvalidStableId) {
            track.id = allocate_id();
        }
        for (std::size_t c = 0; c < track.clips.size(); ++c) {
            ClipModel &clip = track.clips[c];
            clip.legacy_id = static_cast<int>(c);
            if (clip.id == kInvalidStableId) {
                clip.id = allocate_id();
            }
        }
        for (FxEntry &fx : track.fx_chain) {
            if (fx.id == kInvalidStableId) fx.id = allocate_id();
        }
    }
    for (FxEntry &fx : master.fx_chain) {
        if (fx.id == kInvalidStableId) fx.id = allocate_id();
    }
}

void ProjectModel::clear() {
    *this = ProjectModel();
}

int bar_ticks(int numerator) {
    if (numerator <= 0) return NW_MIDI_PPQ * 4;
    return numerator * NW_MIDI_PPQ;
}

double bar_seconds(int numerator, double tempo) {
    return ticks_to_seconds(bar_ticks(numerator), tempo);
}

int seconds_to_ticks(double seconds, double tempo) {
    if (tempo <= 0.0) return 0;
    return static_cast<int>(seconds * tempo / 60.0 * static_cast<double>(NW_MIDI_PPQ) + 0.5);
}

double ticks_to_seconds(int ticks, double tempo) {
    if (tempo <= 0.0) return 0.0;
    return static_cast<double>(ticks) * 60.0 /
           (static_cast<double>(NW_MIDI_PPQ) * tempo);
}

std::int64_t ticks_to_samples(int ticks, double tempo, int sample_rate) {
    if (sample_rate <= 0) return 0;
    return static_cast<std::int64_t>(ticks_to_seconds(ticks, tempo) *
                                     static_cast<double>(sample_rate) + 0.5);
}

std::int64_t seconds_to_samples(double seconds, int sample_rate) {
    if (sample_rate <= 0) return 0;
    return static_cast<std::int64_t>(seconds * static_cast<double>(sample_rate) + 0.5);
}

std::string uri_encode_path(const std::string &path) {
    std::string result;
    result.reserve(path.size());
    for (const char c : path) {
        if (c == ' ') {
            result += "%20";
        } else {
            result.push_back(c);
        }
    }
    return result;
}

std::string uri_decode_path(const std::string &path) {
    std::string result;
    result.reserve(path.size());
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i + 2 < path.size() && path[i] == '%' && path[i + 1] == '2' &&
            path[i + 2] == '0') {
            result.push_back(' ');
            i += 2;
        } else {
            result.push_back(path[i]);
        }
    }
    return result;
}

void generate_peaks(const std::vector<float> &samples, PeakBuffer *out) {
    if (!out) return;
    out->clear();

    const std::size_t capacity = samples.size() / PEAK_BLOCK_SIZE + 1;
    out->max_data.assign(capacity, 0.0f);
    out->min_data.assign(capacity, 0.0f);

    for (std::size_t block = 0; block < capacity; ++block) {
        float block_max = 0.0f;
        float block_min = 0.0f;
        const std::size_t begin = block * PEAK_BLOCK_SIZE;
        const std::size_t end = std::min(begin + PEAK_BLOCK_SIZE, samples.size());
        for (std::size_t i = begin; i < end; ++i) {
            const float value = samples[i];
            if (value > block_max) block_max = value;
            if (value < block_min) block_min = value;
        }
        out->max_data[block] = block_max;
        out->min_data[block] = block_min;
    }
}

} // namespace nw
