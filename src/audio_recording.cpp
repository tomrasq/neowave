#include "app_internal.h"

namespace nw {
namespace app {

void sync_metronome_samples(App &app) {
    const uint32_t rate = nw_audio_sample_rate(app.audio);
    if (rate == 0 || rate == app.metronome_sample_rate) return;

    std::vector<float> tick;
    std::vector<float> tock;
    std::string error;
    if (!load_metronome_click(asset_path("tick.wav"), rate, &tick, &error) ||
        !load_metronome_click(asset_path("tock.wav"), rate, &tock, &error)) {
        return;
    }
    if (!nw_audio_set_metronome_samples(app.audio, tick.data(),
                                        static_cast<uint32_t>(tick.size()),
                                        tock.data(),
                                        static_cast<uint32_t>(tock.size()),
                                        rate)) {
        return;
    }
    app.metronome_sample_rate = rate;
}

void apply_track_inputs(App &app) {
    nw_audio_refresh_input_ports(app.audio);
    for (const TrackModel &track : app.project.tracks) {
        const bool unselected = track.input_source_name.empty() ||
                                track.input_source_name == "<Select Input>";
        nw_audio_set_track_input(app.audio, track.id,
                                 unselected ? nullptr
                                            : track.input_source_name.c_str());
    }
}

bool start_recording(App &app) {
    if (app.recording) return false;

    std::vector<TrackModel *> targets;
    for (TrackModel &track : app.project.tracks) {
        if (track.record_armed) targets.push_back(&track);
    }
    if (targets.empty()) {
        TrackModel *fallback = nullptr;
        if (app.editor) {
            fallback = find_track_model(app,
                                        app.editor->selection().primary_track_id);
        }
        if (!fallback && !app.project.tracks.empty()) {
            fallback = &app.project.tracks.front();
        }
        if (fallback) {
            fallback->record_armed = true;
            targets.push_back(fallback);
        }
    }
    if (targets.empty()) return false;

    std::vector<uint64_t> ids;
    ids.reserve(targets.size());
    for (TrackModel *track : targets) ids.push_back(track->id);
    if (!nw_audio_prepare_capture(app.audio, ids.data(),
                                  static_cast<uint32_t>(ids.size()))) {
        return false;
    }

    const uint32_t rate = nw_audio_sample_rate(app.audio);
    const double start = nw_audio_time(app.audio);
    app.recording_clips.clear();
    for (TrackModel *track : targets) {
        ClipSource source;
        source.stereo = true;
        source.audio_sample_rate = static_cast<int>(rate);
        source.audio_channels = 2;

        ClipModel clip;
        clip.id = app.project.allocate_id();
        clip.kind = ClipKind::Audio;
        clip.stereo = true;
        clip.start_time = start;
        clip.offset = 0.0;
        clip.duration = 0.0;
        clip.active_length = 0;
        clip.source_id = app.project.add_clip_source(source)->id;
        track->clips.push_back(clip);
        if (app.editor) app.editor->select_clip(track->id, clip.id, false);
        app.recording_clips.push_back({track->id, clip.id, rate});
    }

    app.recording = true;
    app.last_record_publish = glfwGetTime();
    publish_project(app);
    nw_audio_set_recording(app.audio, 1);
    nw_audio_set_playing(app.audio, 1);
    set_status(app, "Recording");
    return true;
}

void drain_recordings(App &app, bool publish_now) {
    if (app.recording_clips.empty()) return;

    constexpr std::size_t kChunkFrames = 8192u;
    if (app.record_scratch_l.size() < kChunkFrames) {
        app.record_scratch_l.resize(kChunkFrames);
        app.record_scratch_r.resize(kChunkFrames);
    }

    bool changed = false;
    for (const RecordingClipRef &ref : app.recording_clips) {
        ClipModel *clip = find_clip_model(app, ref.track_id, ref.clip_id);
        if (!clip) continue;
        ClipSource *source = app.project.find_source_by_id(clip->source_id);
        if (!source) continue;
        bool clip_changed = false;
        for (;;) {
            const uint32_t frames = nw_audio_read_capture(
                app.audio, ref.track_id, app.record_scratch_l.data(),
                app.record_scratch_r.data(),
                static_cast<uint32_t>(kChunkFrames));
            if (frames == 0) break;
            source->audio_left.insert(source->audio_left.end(),
                                      app.record_scratch_l.begin(),
                                      app.record_scratch_l.begin() + frames);
            source->audio_right.insert(source->audio_right.end(),
                                       app.record_scratch_r.begin(),
                                       app.record_scratch_r.begin() + frames);
            clip_changed = true;
        }
        if (!clip_changed) continue;
        changed = true;
        const std::int64_t frames =
            static_cast<std::int64_t>(source->audio_left.size());
        const double rate = ref.sample_rate > 0
                                ? static_cast<double>(ref.sample_rate)
                                : static_cast<double>(DEFAULT_SAMPLE_RATE);
        clip->active_length = frames;
        clip->duration = static_cast<double>(frames) / rate;
        clip->stereo = true;
        source->stereo = true;
        source->audio_channels = 2;
        if (publish_now) {
            generate_peaks(source->audio_left, &source->peaks);
            generate_peaks(source->audio_right, &source->peaks_r);
        }
    }

    if (!changed) return;
    app.static_dirty = true;
    if (publish_now) {
        publish_project(app);
        app.last_record_publish = glfwGetTime();
    }
}

void finish_recording(App &app) {
    if (!app.recording && app.recording_clips.empty()) return;

    nw_audio_set_recording(app.audio, 0);
    /* Wait until the render callback has consumed the stop command before
     * draining, so the final tail is not captured after the last read. */
    for (int i = 0; i < 200 && nw_audio_recording(app.audio); ++i) {
        if (nw_audio_using_jack(app.audio)) {
            std::this_thread::yield();
        } else {
            nw_audio_update(app.audio, 0.0);
        }
    }

    app.recording = false;
    drain_recordings(app, true);
    app.recording_clips.clear();
    publish_project(app);
    set_status(app, "Recording stopped");
}

/* Stop rewinds the transport and brings the arrangement back to the start so
 * the needle stays visible instead of being left behind off-screen. */
void stop_transport(App &app) {
    if (app.recording) finish_recording(app);
    nw_audio_set_playing(app.audio, 0);
    nw_audio_reset(app.audio);
    app.arrangement.set_scroll_beats(0.0f);
    app.static_dirty = true;
}

} // namespace app
} // namespace nw
