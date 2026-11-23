#include "audio/project_bridge.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace nw {

struct AudioBridge::SnapshotOwner {
    uint64_t generation = 0;
    std::vector<NwRtTrack> tracks;
    std::vector<NwRtClip> clips;
    std::vector<NwRtMidiNote> notes;
    std::vector<float> pcm;
    NwRtProject project{};
};

AudioBridge::AudioBridge(NwAudioEngine *engine) : engine_(engine) {}

AudioBridge::~AudioBridge() {
    detach();
}

void AudioBridge::unpublish() {
    if (engine_) {
        nw_audio_publish_project_snapshot(engine_, nullptr);
        engine_ = nullptr;
    }
}

void AudioBridge::clear() {
    retired_.clear();
}

void AudioBridge::detach() {
    unpublish();
    clear();
}

bool AudioBridge::publish(const ProjectModel &project, std::string *error) {
    if (!engine_) {
        if (error) *error = "null audio engine";
        return false;
    }

    std::size_t clip_count = 0;
    std::size_t note_count = 0;
    std::size_t pcm_count = 0;
    for (const TrackModel &track : project.tracks) {
        clip_count += track.clips.size();
        for (const ClipModel &clip : track.clips) {
            note_count += clip.notes.size();
            if (clip.kind == ClipKind::Audio) {
                pcm_count += clip.audio_left.size();
                if (clip.stereo) pcm_count += clip.audio_right.size();
            }
        }
    }

    auto owner = std::make_unique<SnapshotOwner>();
    owner->generation = next_generation_;
    owner->tracks.reserve(project.tracks.size());
    owner->clips.reserve(clip_count);
    owner->notes.reserve(note_count);
    owner->pcm.reserve(pcm_count);

    std::size_t clip_base = 0;
    for (const TrackModel &track : project.tracks) {
        NwRtTrack rt_track{};
        rt_track.id = track.id;
        rt_track.volume = track.volume;
        rt_track.vol_l = track.pan > 0.0f ? 1.0f - track.pan : 1.0f;
        rt_track.vol_r = track.pan < 0.0f ? 1.0f + track.pan : 1.0f;
        rt_track.muted = track.muted;
        rt_track.solo = track.solo;
        rt_track.clip_count = static_cast<uint32_t>(track.clips.size());

        for (const ClipModel &clip : track.clips) {
            NwRtClip rt_clip{};
            rt_clip.id = clip.id;
            rt_clip.kind = clip.kind == ClipKind::Midi ? NW_RT_CLIP_MIDI
                                                       : NW_RT_CLIP_AUDIO;
            rt_clip.stereo = clip.stereo;
            rt_clip.start_sample = clip.start_samples(DEFAULT_SAMPLE_RATE);
            rt_clip.offset_samples = seconds_to_samples(clip.offset,
                                                        DEFAULT_SAMPLE_RATE);
            rt_clip.active_length = clip.active_length;
            rt_clip.frame_count = static_cast<uint32_t>(clip.frame_count());

            if (clip.kind == ClipKind::Midi) {
                const std::size_t note_base = owner->notes.size();
                for (const MidiNote &note : clip.notes) {
                    NwRtMidiNote rt_note{};
                    rt_note.start_tick = note.start_tick;
                    rt_note.length_tick = note.length_tick;
                    rt_note.pitch = note.pitch;
                    rt_note.velocity = note.velocity;
                    owner->notes.push_back(rt_note);
                }
                rt_clip.notes = owner->notes.data() + note_base;
                rt_clip.note_count = static_cast<uint32_t>(clip.notes.size());
            } else if (clip.has_audio_data()) {
                const std::size_t pcm_base = owner->pcm.size();
                owner->pcm.insert(owner->pcm.end(), clip.audio_left.begin(),
                                  clip.audio_left.end());
                rt_clip.left = owner->pcm.data() + pcm_base;

                if (clip.stereo && !clip.audio_right.empty()) {
                    const std::size_t right_base = owner->pcm.size();
                    owner->pcm.insert(owner->pcm.end(),
                                      clip.audio_right.begin(),
                                      clip.audio_right.end());
                    rt_clip.right = owner->pcm.data() + right_base;
                }
            }

            owner->clips.push_back(rt_clip);
        }

        rt_track.clips = owner->clips.data() + clip_base;
        clip_base += track.clips.size();
        owner->tracks.push_back(rt_track);
    }

    NwRtProject &snapshot = owner->project;
    snapshot.generation = owner->generation;
    snapshot.sample_rate = DEFAULT_SAMPLE_RATE;
    snapshot.tempo = project.tempo;
    snapshot.time_signature_numerator = project.time_signature_numerator;
    snapshot.time_signature_denominator = project.time_signature_denominator;
    snapshot.loop_enabled = project.loop.enabled && project.loop.valid();
    snapshot.loop_left_seconds = project.loop.left;
    snapshot.loop_right_seconds = project.loop.right;
    snapshot.master_volume = project.master.volume;
    snapshot.tracks = owner->tracks.data();
    snapshot.track_count = static_cast<uint32_t>(owner->tracks.size());

    if (!nw_audio_publish_project_snapshot(engine_, &snapshot)) {
        if (error) *error = "could not publish audio snapshot";
        return false;
    }

    retired_.push_back(std::move(owner));

    auto enqueue = [this](NwAudioCommandKind kind, uint64_t target_id,
                          const NwAudioCommand &command) {
        NwAudioCommand copy = command;
        copy.kind = kind;
        copy.sequence = command_sequence_++;
        copy.target_id = target_id;
        nw_audio_enqueue_command(engine_, &copy);
    };

    NwAudioCommand command{};
    command.payload.tempo.tempo = project.tempo;
    enqueue(NW_AUDIO_CMD_SET_TEMPO, 0, command);

    command = NwAudioCommand{};
    command.payload.time_signature.numerator = project.time_signature_numerator;
    command.payload.time_signature.denominator =
        project.time_signature_denominator;
    enqueue(NW_AUDIO_CMD_SET_TIME_SIGNATURE, 0, command);

    command = NwAudioCommand{};
    command.payload.master.volume = project.master.volume;
    enqueue(NW_AUDIO_CMD_SET_MASTER_VOLUME, 0, command);

    for (const TrackModel &track : project.tracks) {
        command = NwAudioCommand{};
        command.payload.track_mix.volume = track.volume;
        command.payload.track_mix.vol_l =
            track.pan > 0.0f ? 1.0f - track.pan : 1.0f;
        command.payload.track_mix.vol_r =
            track.pan < 0.0f ? 1.0f + track.pan : 1.0f;
        command.payload.track_mix.muted = track.muted;
        command.payload.track_mix.solo = track.solo;
        enqueue(NW_AUDIO_CMD_SET_TRACK_MIX, track.id, command);
    }

    ++next_generation_;
    return true;
}

void AudioBridge::reclaim() {
    if (!engine_) return;
    const uint64_t completed = nw_audio_completed_generation(engine_);
    retired_.erase(
        std::remove_if(retired_.begin(), retired_.end(),
                       [completed](const std::unique_ptr<SnapshotOwner> &owner) {
                           return owner->generation < completed;
                       }),
        retired_.end());
}

} // namespace nw
