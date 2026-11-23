#include "audio/midi_bounce.h"

#include "audio/engine.h"
#include "audio/project_bridge.h"
#include "model/project.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace nw {

namespace {

constexpr uint32_t kBounceBlock = 512;
constexpr float kSilenceThreshold = 0.0000316f; /* about -90 dBFS */
constexpr double kSilenceSeconds = 0.1;
constexpr double kMaxTailSeconds = 30.0;

int64_t source_frames(const ClipModel &clip, uint32_t rate) {
    if (clip.active_length > 0 && clip.kind != ClipKind::Midi) {
        return clip.active_length;
    }
    return seconds_to_samples(clip.duration, static_cast<int>(rate));
}

} // namespace

MidiBounceResult bounce_midi_clip(const ProjectModel &project,
                                  StableId track_id, StableId clip_id,
                                  uint32_t sample_rate) {
    MidiBounceResult result;
    if (sample_rate == 0) {
        result.error = "invalid sample rate";
        return result;
    }
    result.sample_rate = sample_rate;

    const TrackModel *source_track = nullptr;
    const ClipModel *source_clip = nullptr;
    for (const TrackModel &track : project.tracks) {
        if (track.id != track_id) continue;
        source_track = &track;
        for (const ClipModel &clip : track.clips) {
            if (clip.id == clip_id) {
                source_clip = &clip;
                break;
            }
        }
        break;
    }
    if (!source_track || !source_clip) {
        result.error = "clip not found";
        return result;
    }
    if (source_clip->kind != ClipKind::Midi) {
        result.error = "clip is not MIDI";
        return result;
    }

    /* Isolate the source clip: one neutral track, no loop, no master gain.
     * This keeps a running transport, mute/solo, master FX and loop points out
     * of the rendered file while preserving the source track's FX chain. */
    ProjectModel render_project;
    render_project.version = project.version;
    render_project.tempo = project.tempo;
    render_project.time_signature_numerator =
        project.time_signature_numerator;
    render_project.time_signature_denominator =
        project.time_signature_denominator;

    TrackModel track = *source_track;
    track.name = "bounce";
    track.volume = 1.0f;
    track.vol_l = 1.0f;
    track.vol_r = 1.0f;
    track.pan = 0.0f;
    track.muted = false;
    track.solo = false;
    track.clips.clear();
    track.clips.push_back(*source_clip);
    render_project.tracks.push_back(track);

    const int64_t clip_frames = source_frames(*source_clip, sample_rate);
    if (clip_frames <= 0) {
        result.error = "clip has no length";
        return result;
    }
    const int64_t max_frames =
        clip_frames + static_cast<int64_t>(kMaxTailSeconds * sample_rate);
    result.left.reserve(static_cast<std::size_t>(max_frames));
    result.right.reserve(static_cast<std::size_t>(max_frames));

    NwAudioEngine *engine = nw_audio_create_offline();
    if (!engine) {
        result.error = "could not create offline engine";
        return result;
    }
    nw_audio_set_sample_rate(engine, sample_rate);
    float prime[1] = {0.0f};
    nw_audio_render(engine, prime, prime, 0); /* apply rate command */

    AudioBridge bridge(engine);
    std::string publish_error;
    if (!bridge.publish(render_project, &publish_error)) {
        result.error = publish_error.empty() ? "could not publish bounce project"
                                             : publish_error;
        nw_audio_destroy(engine);
        return result;
    }

    nw_audio_set_time(engine, 0.0);
    nw_audio_set_playing(engine, 1);
    nw_audio_render(engine, prime, prime, 0); /* apply transport commands */

    std::vector<float> block_l(kBounceBlock, 0.0f);
    std::vector<float> block_r(kBounceBlock, 0.0f);
    const int64_t silence_frames =
        static_cast<int64_t>(kSilenceSeconds * sample_rate);
    int64_t written = 0;
    int64_t silent_frames = 0;

    while (written < max_frames) {
        const uint32_t frames =
            static_cast<uint32_t>(std::min<int64_t>(
                kBounceBlock, max_frames - written));
        nw_audio_render(engine, block_l.data(), block_r.data(), frames);

        float peak = 0.0f;
        for (uint32_t f = 0; f < frames; ++f) {
            result.left.push_back(block_l[f]);
            result.right.push_back(block_r[f]);
            peak = std::max(peak, std::fabs(block_l[f]));
            peak = std::max(peak, std::fabs(block_r[f]));
        }
        written += frames;

        silent_frames = peak < kSilenceThreshold ? silent_frames + frames : 0;
        if (written >= clip_frames && silent_frames >= silence_frames) break;
    }

    bridge.unpublish();
    nw_audio_destroy(engine);

    result.ok = true;
    return result;
}

} // namespace nw
