#include "audio/project_bridge.h"

#include "audio/engine.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <utility>

namespace nw {

struct AudioBridge::SnapshotOwner {
    uint64_t generation = 0;
    std::vector<NwRtTrack> tracks;
    std::vector<NwRtClip> clips;
    std::vector<NwRtMidiNote> notes;
    std::vector<float> pcm;
    std::vector<std::shared_ptr<NwFxRuntime>> fx_runtimes;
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
    fx_cache_.clear();
}

void AudioBridge::clear_fx_cache() { fx_cache_.clear(); }

void AudioBridge::detach() {
    unpublish();
    clear();
}

bool AudioBridge::publish(const ProjectModel &project, std::string *error) {
    if (!engine_) {
        if (error) *error = "null audio engine";
        return false;
    }

    const uint32_t rate = nw_audio_sample_rate(engine_);
    const int rate_i = static_cast<int>(rate);

    std::size_t clip_count = 0;
    std::size_t note_count = 0;
    std::size_t pcm_count = 0;
    /* Instances sharing a pool source also share one PCM block in the realtime
     * snapshot; only voices' placement data is duplicated. */
    std::unordered_map<StableId, std::size_t> pcm_offsets;
    for (const TrackModel &track : project.tracks) {
        clip_count += track.clips.size();
        for (const ClipModel &clip : track.clips) {
            note_count += clip.notes.size();
            if (clip.kind != ClipKind::Audio) continue;
            const ClipSource *source = project.find_source_by_id(clip.source_id);
            if (!source || !source->has_audio_data()) continue;
            if (!pcm_offsets.emplace(clip.source_id, pcm_count).second) continue;
            pcm_count += source->audio_left.size();
            if (source->stereo) pcm_count += source->audio_right.size();
        }
    }

    auto owner = std::make_unique<SnapshotOwner>();
    owner->generation = next_generation_;
    owner->tracks.reserve(project.tracks.size());
    owner->clips.reserve(clip_count);
    owner->notes.reserve(note_count);
    owner->pcm.reserve(pcm_count);

    auto build_fx_runtime = [&](const std::vector<FxEntry> &chain,
                                uint64_t cache_key, bool stereo_bus) {
        /* LV2 instances are stateful, so keep them alive across publishes whose
         * enabled chain is unchanged. Old owners retire them only after the
         * audio thread has completed a later generation. */
        std::string signature;
        for (const FxEntry &fx : chain) {
            if (!fx.enabled || fx.plugin_uri.empty()) continue;
            signature += std::to_string(fx.id) + ':' + fx.plugin_uri + ':' +
                         fx.atom_path;
            for (const FxPort &port : fx.ports) {
                signature += '|' + port.symbol + '=' +
                             std::to_string(port.value);
            }
            signature += ';';
        }

        std::vector<NwFxSpec> specs;
        std::vector<std::vector<std::string>> symbols;
        std::vector<std::vector<const char *>> symbol_ptrs;
        std::vector<std::vector<float>> values;
        specs.reserve(chain.size());
        symbols.reserve(chain.size());
        symbol_ptrs.reserve(chain.size());
        values.reserve(chain.size());
        for (const FxEntry &fx : chain) {
            if (!fx.enabled || fx.plugin_uri.empty()) continue;
            symbols.emplace_back();
            symbol_ptrs.emplace_back();
            values.emplace_back();
            for (const FxPort &port : fx.ports) {
                symbols.back().push_back(port.symbol);
                values.back().push_back(static_cast<float>(port.value));
            }
            for (const std::string &symbol : symbols.back()) {
                symbol_ptrs.back().push_back(symbol.c_str());
            }
            NwFxSpec spec{};
            spec.id = fx.id;
            spec.plugin_uri = fx.plugin_uri.c_str();
            spec.port_symbols = symbol_ptrs.back().data();
            spec.port_values = values.back().data();
            spec.port_count = static_cast<uint32_t>(fx.ports.size());
            spec.atom_path = fx.atom_path.c_str();
            specs.push_back(spec);
        }

        FxCacheEntry &cached = fx_cache_[cache_key];
        if (!cached.runtime || cached.signature != signature) {
            NwFxChainSpec fx_chain{specs.empty() ? nullptr : specs.data(),
                                   static_cast<uint32_t>(specs.size())};
            cached.runtime = std::shared_ptr<NwFxRuntime>(
                nw_fx_runtime_create(&fx_chain, rate, stereo_bus),
                nw_fx_runtime_destroy);
            cached.signature = signature;
        }
        if (cached.runtime) {
            owner->fx_runtimes.push_back(cached.runtime);
        }
        return cached.runtime;
    };

    std::size_t clip_base = 0;
    for (const TrackModel &track : project.tracks) {
        NwRtTrack rt_track{};
        rt_track.id = track.id;
        rt_track.volume = track.volume;
        rt_track.vol_l = track.pan > 0.0f ? 1.0f - track.pan : 1.0f;
        rt_track.vol_r = track.pan < 0.0f ? 1.0f + track.pan : 1.0f;
        rt_track.muted = track.muted;
        rt_track.solo = track.solo;
        rt_track.record_armed = track.record_armed;
        rt_track.input_source_name =
            track.input_source_name.empty()
                ? "<Select Input>"
                : track.input_source_name.c_str();
        rt_track.clip_count = static_cast<uint32_t>(track.clips.size());

        const std::shared_ptr<NwFxRuntime> fx_runtime =
            build_fx_runtime(track.fx_chain, track.id, false);
        if (fx_runtime) {
            rt_track.fx.runtime = fx_runtime.get();
            rt_track.fx.process = &nw_fx_runtime_process;
            rt_track.fx.handles_midi =
                nw_fx_runtime_handles_midi(fx_runtime.get()) != 0;
        }

        for (const ClipModel &clip : track.clips) {
            NwRtClip rt_clip{};
            rt_clip.id = clip.id;
            rt_clip.kind = clip.kind == ClipKind::Midi ? NW_RT_CLIP_MIDI
                                                       : NW_RT_CLIP_AUDIO;
            rt_clip.stereo = clip.stereo;
            rt_clip.start_sample = clip.start_samples(rate_i);
            rt_clip.offset_samples = seconds_to_samples(clip.offset, rate_i);
            rt_clip.active_length = clip.active_length;
            const ClipSource *source = clip.kind == ClipKind::Audio
                                           ? project.find_source_by_id(clip.source_id)
                                           : nullptr;
            rt_clip.frame_count = source
                                      ? static_cast<uint32_t>(source->frame_count())
                                      : 0U;

            if (clip.kind == ClipKind::Midi) {
                /* MIDI clip length is a time span, so derive its sample length
                 * at the engine's runtime rate rather than the stored default. */
                rt_clip.active_length =
                    seconds_to_samples(clip.duration, rate_i);

                const std::size_t note_base = owner->notes.size();
                for (const MidiNote &note : clip.notes) {
                    NwRtMidiNote rt_note{};
                    rt_note.start_tick = note.start_tick;
                    rt_note.length_tick = note.length_tick;
                    rt_note.pitch = note.pitch;
                    rt_note.velocity = note.velocity;
                    owner->notes.push_back(rt_note);
                }
                rt_clip.midi.notes = owner->notes.data() + note_base;
                rt_clip.midi.note_count =
                    static_cast<uint32_t>(clip.notes.size());
            } else if (source && source->has_audio_data()) {
                const auto found = pcm_offsets.find(clip.source_id);
                if (found != pcm_offsets.end()) {
                    const std::size_t pcm_base = found->second;
                    if (owner->pcm.size() == pcm_base) {
                        owner->pcm.insert(owner->pcm.end(),
                                          source->audio_left.begin(),
                                          source->audio_left.end());
                        if (source->stereo && !source->audio_right.empty()) {
                            owner->pcm.insert(owner->pcm.end(),
                                              source->audio_right.begin(),
                                              source->audio_right.end());
                        }
                    }
                    rt_clip.left = owner->pcm.data() + pcm_base;
                    if (clip.stereo && !source->audio_right.empty()) {
                        rt_clip.right = owner->pcm.data() + pcm_base +
                                        source->audio_left.size();
                    }
                }
            }

            owner->clips.push_back(rt_clip);
        }

        rt_track.clips = owner->clips.data() + clip_base;
        clip_base += track.clips.size();
        owner->tracks.push_back(rt_track);
    }

    const std::shared_ptr<NwFxRuntime> master_fx =
        build_fx_runtime(project.master.fx_chain, kInvalidStableId, true);
    if (master_fx) {
        owner->project.master_fx.runtime = master_fx.get();
        owner->project.master_fx.process = &nw_fx_runtime_process;
        owner->project.master_fx.handles_midi =
            nw_fx_runtime_handles_midi(master_fx.get()) != 0;
    }

    NwRtProject &snapshot = owner->project;
    snapshot.generation = owner->generation;
    snapshot.sample_rate = rate;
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

NwFxRuntime *AudioBridge::fx_runtime(uint64_t track_id) const {
    const auto it = fx_cache_.find(track_id);
    return it == fx_cache_.end() ? nullptr : it->second.runtime.get();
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
