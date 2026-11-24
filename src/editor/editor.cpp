#include "editor/editor.h"

#include "audio/midi_bounce.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace nw {

namespace {

constexpr std::size_t kHistoryLimit = 64;
constexpr double kMinClipDuration = 0.05;

void derive_pan(float pan, float *left, float *right) {
    pan = pan < -1.0f ? -1.0f : (pan > 1.0f ? 1.0f : pan);
    *left = pan > 0.0f ? 1.0f - pan : 1.0f;
    *right = pan < 0.0f ? 1.0f + pan : 1.0f;
}

int allocate_group_id(ProjectModel *project) {
    const StableId id = project->allocate_id();
    return id > static_cast<StableId>(INT32_MAX) ? 0 : static_cast<int>(id);
}

int remap_group_id(int group, ProjectModel *project,
                   std::unordered_map<int, int> *remap) {
    if (group == 0) return 0;
    auto found = remap->find(group);
    if (found != remap->end()) return found->second;
    const int next = allocate_group_id(project);
    remap->emplace(group, next);
    return next;
}

/* Copies of clips must not duplicate note ids: each note identity belongs to a
 * single clip instance, and MIDI editor history/clipboard depend on that. */
void reassign_note_ids(ClipModel *clip, ProjectModel *project) {
    if (!clip || !project) return;
    for (MidiNote &note : clip->notes) {
        note.id = project->allocate_id();
    }
}

double available_duration(const ClipModel &clip, const ProjectModel &project) {
    if (clip.kind == ClipKind::Audio) {
        const ClipSource *source = project.source_for(clip);
        if (source && source->has_audio_data()) {
            const int rate = source->audio_sample_rate > 0
                                 ? source->audio_sample_rate
                                 : DEFAULT_SAMPLE_RATE;
            return std::max(0.0, static_cast<double>(source->frame_count()) /
                                     static_cast<double>(rate) - clip.offset);
        }
    }
    /* MIDI has no source PCM to run out of. length_ticks follows the current
     * clip length, so using it as a cap would make a shrunken clip impossible
     * to stretch back out. */
    return std::numeric_limits<double>::infinity();
}

struct Ref {
    StableId track_id;
    std::size_t track_index;
    StableId clip_id;
    std::size_t clip_index;
};

std::vector<Ref> collect_refs(const ProjectModel &project,
                              const EditorSelection &selection,
                              bool anchor_first,
                              StableId anchor_clip_id = kInvalidStableId) {
    std::vector<Ref> refs;
    for (std::size_t t = 0; t < project.tracks.size(); ++t) {
        const TrackModel &track = project.tracks[t];
        for (std::size_t c = 0; c < track.clips.size(); ++c) {
            const ClipModel &clip = track.clips[c];
            if (selection.contains(clip.id)) {
                refs.push_back({track.id, t, clip.id, c});
            }
        }
    }

    if (anchor_first) {
        const StableId anchor = anchor_clip_id != kInvalidStableId
                                    ? anchor_clip_id
                                    : selection.primary_clip_id;
        auto it = std::find_if(refs.begin(), refs.end(), [&](const Ref &ref) {
            return ref.clip_id == anchor;
        });
        if (it != refs.end()) std::rotate(refs.begin(), it, it + 1);
    }
    return refs;
}

} // namespace

void EditorSelection::clear() {
    primary_track_id = kInvalidStableId;
    primary_clip_id = kInvalidStableId;
    clip_ids.clear();
}

bool EditorSelection::contains(StableId clip_id) const {
    if (clip_id == kInvalidStableId) return false;
    return std::find(clip_ids.begin(), clip_ids.end(), clip_id) != clip_ids.end();
}

void EditorSelection::add(StableId clip_id) {
    if (clip_id == kInvalidStableId || contains(clip_id)) return;
    clip_ids.push_back(clip_id);
}

Editor::Editor(ProjectModel *project) : project_(project) {}

void Editor::clear_history() {
    undo_stack_.clear();
    redo_stack_.clear();
}

void Editor::clear_selection() {
    if (project_) {
        for (TrackModel &track : project_->tracks) {
            for (ClipModel &clip : track.clips) clip.selected = false;
        }
    }
    selection_.clear();
}

void Editor::select_all() {
    if (!project_) return;
    clear_selection();
    for (TrackModel &track : project_->tracks) {
        for (ClipModel &clip : track.clips) {
            clip.selected = true;
            selection_.add(clip.id);
            if (selection_.primary_clip_id == kInvalidStableId) {
                selection_.primary_track_id = track.id;
                selection_.primary_clip_id = clip.id;
            }
        }
    }
}

bool Editor::select_clip(StableId track_id, StableId clip_id, bool additive) {
    TrackModel *track = nullptr;
    ClipModel *clip = find_clip(track_id, clip_id, &track);
    if (!clip || !track) return false;

    if (!additive) clear_selection();

    const int group = clip->group_id;
    for (TrackModel &candidate : project_->tracks) {
        for (ClipModel &other : candidate.clips) {
            if (other.selected || (group != 0 && other.group_id == group)) {
                other.selected = true;
                selection_.add(other.id);
            }
        }
    }

    clip->selected = true;
    selection_.add(clip_id);
    selection_.primary_track_id = track_id;
    selection_.primary_clip_id = clip_id;
    return true;
}

bool Editor::select_or_focus_clip(StableId track_id, StableId clip_id,
                                  bool additive) {
    if (!additive && selection_.contains(clip_id)) {
        if (!find_clip(track_id, clip_id)) return false;
        /* The clip is already part of the selection. Keep every selected clip
         * selected so a drag moves the whole group. */
        selection_.primary_track_id = track_id;
        selection_.primary_clip_id = clip_id;
        return true;
    }
    return select_clip(track_id, clip_id, additive);
}

TrackModel *Editor::find_track(StableId track_id) {
    if (!project_ || track_id == kInvalidStableId) return nullptr;
    for (TrackModel &track : project_->tracks) {
        if (track.id == track_id) return &track;
    }
    return nullptr;
}

ClipModel *Editor::find_clip(StableId track_id, StableId clip_id,
                             TrackModel **track_out) {
    if (track_out) *track_out = nullptr;
    TrackModel *track = find_track(track_id);
    if (!track || clip_id == kInvalidStableId) return nullptr;
    for (ClipModel &clip : track->clips) {
        if (clip.id == clip_id) {
            if (track_out) *track_out = track;
            return &clip;
        }
    }
    return nullptr;
}

const ClipModel *Editor::find_clip(StableId track_id, StableId clip_id,
                                   TrackModel const **track_out) const {
    if (!project_ || track_id == kInvalidStableId ||
        clip_id == kInvalidStableId) {
        if (track_out) *track_out = nullptr;
        return nullptr;
    }
    for (const TrackModel &track : project_->tracks) {
        if (track.id != track_id) continue;
        for (const ClipModel &clip : track.clips) {
            if (clip.id == clip_id) {
                if (track_out) *track_out = &track;
                return &clip;
            }
        }
    }
    if (track_out) *track_out = nullptr;
    return nullptr;
}

int Editor::track_index(StableId track_id) const {
    if (!project_) return -1;
    for (std::size_t i = 0; i < project_->tracks.size(); ++i) {
        if (project_->tracks[i].id == track_id) return static_cast<int>(i);
    }
    return -1;
}

int Editor::clip_index(StableId track_id, StableId clip_id) const {
    if (!project_) return -1;
    const TrackModel *track = nullptr;
    if (!find_clip(track_id, clip_id, &track) || !track) return -1;
    for (std::size_t i = 0; i < track->clips.size(); ++i) {
        if (track->clips[i].id == clip_id) return static_cast<int>(i);
    }
    return -1;
}

void Editor::sync_selection_flags() {
    if (!project_) return;
    for (TrackModel &track : project_->tracks) {
        for (ClipModel &clip : track.clips) {
            clip.selected = selection_.contains(clip.id);
        }
    }
}

void Editor::restore_selection(const EditorSelection &selection) {
    selection_ = selection;
    sync_selection_flags();
}

EditFlags Editor::push_batch(const char *label,
                             std::vector<EditCommand> commands,
                             const EditorSelection &before, EditFlags flags) {
    if (!project_ || commands.empty()) return kEditNone;

    EditBatch batch;
    batch.label = label ? label : "";
    batch.commands = std::move(commands);
    batch.selection_before = before;
    batch.selection_after = selection_;
    batch.flags = flags;

    undo_stack_.push_back(std::move(batch));
    if (undo_stack_.size() > kHistoryLimit) {
        undo_stack_.erase(undo_stack_.begin());
    }
    redo_stack_.clear();
    project_->has_unsaved_changes = true;
    return flags;
}

void Editor::apply_command(const EditCommand &command) {
    if (const auto *edit = std::get_if<SetClipGeometry>(&command)) {
        if (ClipModel *clip = find_clip(edit->track_id, edit->clip_id)) {
            set_geometry(clip, edit->after);
        }
    } else if (const auto *edit = std::get_if<SetClipNotes>(&command)) {
        if (ClipModel *clip = find_clip(edit->track_id, edit->clip_id)) {
            clip->notes = edit->after;
        }
    } else if (const auto *edit = std::get_if<InsertClip>(&command)) {
        insert_clip(*edit);
    } else if (const auto *edit = std::get_if<RemoveClip>(&command)) {
        erase_clip(*edit);
    } else if (const auto *edit = std::get_if<SetTrackMixEdit>(&command)) {
        if (TrackModel *track = find_track(edit->track_id)) {
            track->volume = edit->after.volume;
            track->pan = edit->after.pan;
            track->muted = edit->after.muted;
            track->solo = edit->after.solo;
            derive_pan(track->pan, &track->vol_l, &track->vol_r);
        }
    } else if (const auto *edit = std::get_if<SetMasterMixEdit>(&command)) {
        if (project_) {
            project_->master.volume = edit->after.volume;
            project_->master.pan = edit->after.pan;
            derive_pan(project_->master.pan, &project_->master.vol_l,
                       &project_->master.vol_r);
        }
    } else if (const auto *edit = std::get_if<SetLoopEdit>(&command)) {
        if (project_) project_->loop = edit->after;
    } else if (const auto *edit = std::get_if<SetTempoEdit>(&command)) {
        if (project_) project_->tempo = edit->after;
    } else if (const auto *edit = std::get_if<InsertTrack>(&command)) {
        insert_track(*edit);
    } else if (const auto *edit = std::get_if<RemoveTrack>(&command)) {
        erase_track(edit->track.id);
    }
}

void Editor::revert_command(const EditCommand &command) {
    if (const auto *edit = std::get_if<SetClipGeometry>(&command)) {
        if (ClipModel *clip = find_clip(edit->track_id, edit->clip_id)) {
            set_geometry(clip, edit->before);
        }
    } else if (const auto *edit = std::get_if<SetClipNotes>(&command)) {
        if (ClipModel *clip = find_clip(edit->track_id, edit->clip_id)) {
            clip->notes = edit->before;
        }
    } else if (const auto *edit = std::get_if<InsertClip>(&command)) {
        if (TrackModel *track = find_track(edit->track_id)) {
            track->clips.erase(
                std::remove_if(track->clips.begin(), track->clips.end(),
                               [&](const ClipModel &clip) {
                                   return clip.id == edit->clip.id;
                               }),
                track->clips.end());
        }
    } else if (const auto *edit = std::get_if<RemoveClip>(&command)) {
        insert_clip(InsertClip{edit->track_id, edit->index, edit->clip});
    } else if (const auto *edit = std::get_if<SetTrackMixEdit>(&command)) {
        if (TrackModel *track = find_track(edit->track_id)) {
            track->volume = edit->before.volume;
            track->pan = edit->before.pan;
            track->muted = edit->before.muted;
            track->solo = edit->before.solo;
            derive_pan(track->pan, &track->vol_l, &track->vol_r);
        }
    } else if (const auto *edit = std::get_if<SetMasterMixEdit>(&command)) {
        if (project_) {
            project_->master.volume = edit->before.volume;
            project_->master.pan = edit->before.pan;
            derive_pan(project_->master.pan, &project_->master.vol_l,
                       &project_->master.vol_r);
        }
    } else if (const auto *edit = std::get_if<SetLoopEdit>(&command)) {
        if (project_) project_->loop = edit->before;
    } else if (const auto *edit = std::get_if<SetTempoEdit>(&command)) {
        if (project_) project_->tempo = edit->before;
    } else if (const auto *edit = std::get_if<InsertTrack>(&command)) {
        erase_track(edit->track.id);
    } else if (const auto *edit = std::get_if<RemoveTrack>(&command)) {
        insert_track(InsertTrack{edit->index, edit->track});
    }
}

void Editor::insert_clip(const InsertClip &edit) {
    TrackModel *track = find_track(edit.track_id);
    if (!track) return;
    const std::size_t index = std::min(edit.index, track->clips.size());
    track->clips.insert(track->clips.begin() + static_cast<std::ptrdiff_t>(index),
                        edit.clip);
}

void Editor::erase_clip(const RemoveClip &edit) {
    TrackModel *track = find_track(edit.track_id);
    if (!track) return;
    track->clips.erase(
        std::remove_if(track->clips.begin(), track->clips.end(),
                       [&](const ClipModel &clip) { return clip.id == edit.clip_id; }),
        track->clips.end());
}

void Editor::insert_track(const InsertTrack &edit) {
    if (!project_) return;
    const std::size_t index = std::min(edit.index, project_->tracks.size());
    project_->tracks.insert(project_->tracks.begin() +
                                static_cast<std::ptrdiff_t>(index),
                            edit.track);
}

void Editor::erase_track(StableId track_id) {
    if (!project_) return;
    project_->tracks.erase(
        std::remove_if(project_->tracks.begin(), project_->tracks.end(),
                       [&](const TrackModel &track) {
                           return track.id == track_id;
                       }),
        project_->tracks.end());
}

double Editor::snap_time(double time, bool bypass) const {
    if (time < 0.0) time = 0.0;
    if (!project_ || !snap_.enabled || bypass || snap_.division_ticks <= 0) {
        return time;
    }
    const int ticks = seconds_to_ticks(time, project_->tempo);
    const int snapped =
        static_cast<int>(std::lround(static_cast<double>(ticks) /
                                     static_cast<double>(snap_.division_ticks))) *
        snap_.division_ticks;
    return ticks_to_seconds(snapped, project_->tempo);
}

bool Editor::begin_clip_drag(StableId track_id, StableId clip_id, DragMode mode,
                             double press_time, std::string *error) {
    drag_ = DragState{};
    if (!project_) {
        if (error) *error = "null project";
        return false;
    }

    TrackModel *track = nullptr;
    const ClipModel *clip = find_clip(track_id, clip_id, &track);
    if (!clip || !track) {
        if (error) *error = "clip not found";
        return false;
    }

    const Ref clicked{track_id,
                      static_cast<std::size_t>(track_index(track_id)),
                      clip_id,
                      static_cast<std::size_t>(clip_index(track_id, clip_id))};
    const bool trim = mode == DragMode::TrimLeft ||
                      mode == DragMode::TrimRight;

    std::vector<Ref> refs;
    if (trim) {
        refs.push_back(clicked);
    } else if (selection_.contains(clip_id)) {
        refs = collect_refs(*project_, selection_, true, clip_id);
    } else {
        refs.push_back(clicked);
    }
    if (refs.empty()) {
        if (error) *error = "no drag targets";
        return false;
    }

    drag_.mode = mode;
    drag_.primary_track_id = track_id;
    drag_.primary_clip_id = clip_id;
    drag_.press_time = press_time;
    drag_.before.reserve(refs.size());
    for (const Ref &ref : refs) {
        const ClipModel &source = project_->tracks[ref.track_index].clips[ref.clip_index];
        drag_.before.push_back(geometry_of(source, ref.track_id));
    }

    switch (mode) {
    case DragMode::TrimLeft:
        drag_.grab_time = press_time - clip->start_time;
        break;
    case DragMode::TrimRight:
        drag_.grab_time = press_time - (clip->start_time + clip->duration);
        break;
    case DragMode::Move:
    default:
        drag_.grab_time = press_time - clip->start_time;
        break;
    }
    return true;
}

EditFlags Editor::drag_clip_to(double mouse_time, bool bypass_snap) {
    if (!project_ || drag_.mode == DragMode::None || drag_.before.empty()) {
        return kEditNone;
    }

    if (drag_.mode == DragMode::Move) {
        const double raw_start = mouse_time - drag_.grab_time;
        /* On mouse-down the pointer is still at the grab point. Applying snap
         * there would teleport an off-grid clip on a simple click. */
        const bool stationary = std::fabs(mouse_time - drag_.press_time) < 1e-9;
        const double new_primary_start = stationary
                                             ? drag_.before.front().start_time
                                             : snap_time(raw_start, bypass_snap);
        const double delta = new_primary_start - drag_.before.front().start_time;
        double min_start = std::numeric_limits<double>::infinity();
        for (const ClipGeometry &geometry : drag_.before) {
            min_start = std::min(min_start, geometry.start_time);
        }
        const double safe_delta = std::max(delta, -min_start);

        for (const ClipGeometry &before : drag_.before) {
            ClipGeometry next = before;
            next.start_time = before.start_time + safe_delta;
            if (ClipModel *clip = find_clip(before.track_id, before.clip_id)) {
                set_geometry(clip, next);
            }
        }
    } else {
        const ClipGeometry &original = drag_.before.front();
        ClipModel *clip = find_clip(original.track_id, original.clip_id);
        if (!clip) return kEditNone;

        ClipGeometry next = original;
        if (drag_.mode == DragMode::TrimLeft) {
            double new_start = mouse_time - drag_.grab_time;
            const double min_start = std::max(0.0, original.start_time - original.offset);
            const double max_start =
                original.start_time + original.duration - kMinClipDuration;
            new_start = std::max(min_start, std::min(new_start, max_start));
            const double dt = new_start - original.start_time;
            next.start_time = new_start;
            next.offset = original.offset + dt;
            next.duration = original.duration - dt;
        } else {
            const double requested_end = mouse_time - drag_.grab_time;
            const double max_duration =
                std::max(kMinClipDuration, available_duration(*clip, *project_));
            next.duration = std::min(
                max_duration,
                std::max(kMinClipDuration, requested_end - original.start_time));
        }
        next.active_length =
            std::max<std::int64_t>(1, seconds_to_samples(next.duration, DEFAULT_SAMPLE_RATE));
        if (clip->kind == ClipKind::Midi) {
            next.length_ticks = seconds_to_ticks(next.duration, project_->tempo);
        }
        set_geometry(clip, next);
    }

    return kEditStaticDirty | kEditPublishAudio;
}

EditFlags Editor::end_clip_drag() {
    if (!project_ || drag_.mode == DragMode::None) return kEditNone;

    const EditorSelection before = selection_;
    std::vector<EditCommand> commands;
    for (const ClipGeometry &geometry : drag_.before) {
        ClipModel *clip = find_clip(geometry.track_id, geometry.clip_id);
        if (!clip) continue;
        const ClipGeometry after = geometry_of(*clip, geometry.track_id);
        bool changed = std::fabs(after.start_time - geometry.start_time) > 1e-9 ||
                       std::fabs(after.offset - geometry.offset) > 1e-9 ||
                       std::fabs(after.duration - geometry.duration) > 1e-9;
        if (!changed) continue;

        SetClipGeometry edit;
        edit.track_id = geometry.track_id;
        edit.clip_id = geometry.clip_id;
        edit.before = geometry;
        edit.after = after;
        commands.push_back(edit);
    }

    drag_ = DragState{};
    return push_batch("Move/Trim Clip", std::move(commands), before,
                      kEditStaticDirty | kEditPublishAudio);
}

EditFlags Editor::nudge_selected(double delta, bool bypass_snap) {
    if (!project_ || delta == 0.0) return kEditNone;
    const std::vector<Ref> refs = collect_refs(*project_, selection_, true);
    if (refs.empty()) return kEditNone;

    const EditorSelection before = selection_;
    const ClipGeometry &primary_before = geometry_of(
        project_->tracks[refs.front().track_index].clips[refs.front().clip_index],
        refs.front().track_id);
    const double snapped = snap_time(primary_before.start_time + delta, bypass_snap);
    double shift = snapped - primary_before.start_time;

    double min_start = std::numeric_limits<double>::infinity();
    for (const Ref &ref : refs) {
        min_start = std::min(
            min_start,
            project_->tracks[ref.track_index].clips[ref.clip_index].start_time);
    }
    shift = std::max(shift, -min_start);
    if (std::fabs(shift) < 1e-9) return kEditNone;

    std::vector<EditCommand> commands;
    for (const Ref &ref : refs) {
        ClipModel &clip = project_->tracks[ref.track_index].clips[ref.clip_index];
        ClipGeometry edit_geometry = geometry_of(clip, ref.track_id);
        edit_geometry.start_time += shift;
        SetClipGeometry edit;
        edit.track_id = ref.track_id;
        edit.clip_id = ref.clip_id;
        edit.before = geometry_of(clip, ref.track_id);
        edit.after = edit_geometry;
        commands.push_back(edit);
    }

    for (const EditCommand &command : commands) apply_command(command);
    return push_batch("Nudge Clips", std::move(commands), before,
                      kEditStaticDirty | kEditPublishAudio);
}

void Editor::cancel_clip_drag() {
    if (!project_ || drag_.mode == DragMode::None) return;
    for (const ClipGeometry &geometry : drag_.before) {
        if (ClipModel *clip = find_clip(geometry.track_id, geometry.clip_id)) {
            set_geometry(clip, geometry);
        }
    }
    drag_ = DragState{};
    sync_selection_flags();
}

EditFlags Editor::delete_selected() {
    if (!project_) return kEditNone;
    const EditorSelection before = selection_;
    const std::vector<Ref> refs = collect_refs(*project_, selection_, false);
    if (refs.empty()) return kEditNone;

    std::vector<EditCommand> commands;
    for (auto it = refs.rbegin(); it != refs.rend(); ++it) {
        RemoveClip edit;
        edit.track_id = it->track_id;
        edit.index = it->clip_index;
        edit.clip_id = it->clip_id;
        edit.clip = project_->tracks[it->track_index].clips[it->clip_index];
        commands.push_back(edit);
    }
    for (const EditCommand &command : commands) apply_command(command);
    clear_selection();

    return push_batch("Delete Clips", std::move(commands), before,
                      kEditStaticDirty | kEditPublishAudio | kEditFlushVoices);
}

EditFlags Editor::duplicate_selected() {
    if (!project_) return kEditNone;
    const EditorSelection before = selection_;
    std::vector<Ref> refs = collect_refs(*project_, selection_, false);
    if (refs.empty()) return kEditNone;

    std::sort(refs.begin(), refs.end(), [](const Ref &a, const Ref &b) {
        if (a.track_index != b.track_index) return a.track_index < b.track_index;
        return a.clip_index > b.clip_index;
    });

    EditorSelection after;
    std::unordered_map<int, int> group_remap;
    std::vector<EditCommand> commands;
    for (const Ref &ref : refs) {
        const ClipModel &source = project_->tracks[ref.track_index].clips[ref.clip_index];
        /* Duplicate shares the audio source; only the instance is new. */
        ClipModel copy = source;
        copy.id = project_->allocate_id();
        copy.legacy_id = 0;
        copy.selected = true;
        copy.group_id = remap_group_id(source.group_id, project_, &group_remap);
        reassign_note_ids(&copy, project_);
        InsertClip edit;
        edit.track_id = ref.track_id;
        edit.index = ref.clip_index + 1;
        edit.clip = copy;
        commands.push_back(edit);
        after.primary_track_id = ref.track_id;
        after.primary_clip_id = copy.id;
        after.add(copy.id);
    }

    for (const EditCommand &command : commands) apply_command(command);
    restore_selection(after);
    return push_batch("Duplicate Clips", std::move(commands), before,
                      kEditStaticDirty | kEditPublishAudio | kEditFlushVoices);
}

EditFlags Editor::split_selected_at(double time) {
    if (!project_) return kEditNone;
    const EditorSelection before = selection_;
    const std::vector<Ref> refs = collect_refs(*project_, selection_, false);
    if (refs.empty()) return kEditNone;

    EditorSelection after;
    std::vector<EditCommand> commands;
    for (const Ref &ref : refs) {
        ClipModel &source = project_->tracks[ref.track_index].clips[ref.clip_index];
        const double start = source.start_time;
        const double end = start + source.duration;
        if (time <= start + 0.01 || time >= end - 0.01) continue;

        const double delta = time - start;
        ClipGeometry left = geometry_of(source, ref.track_id);
        left.duration = delta;
        left.active_length = seconds_to_samples(delta, DEFAULT_SAMPLE_RATE);
        if (left.active_length < 1) left.active_length = 1;
        if (source.kind == ClipKind::Midi) {
            left.length_ticks = seconds_to_ticks(delta, project_->tempo);
        }

        ClipModel right = source;
        right.id = project_->allocate_id();
        right.legacy_id = 0;
        right.start_time = time;
        right.offset = source.offset + delta;
        right.duration = source.duration - delta;
        right.active_length =
            std::max<std::int64_t>(1, seconds_to_samples(right.duration, DEFAULT_SAMPLE_RATE));
        if (right.kind == ClipKind::Midi) {
            right.length_ticks = seconds_to_ticks(right.duration, project_->tempo);
        }
        right.selected = true;

        std::vector<MidiNote> left_notes;
        std::vector<MidiNote> right_notes;
        if (source.kind == ClipKind::Midi) {
            const int split_tick =
                seconds_to_ticks(delta + source.offset, project_->tempo);
            for (const MidiNote &note : source.notes) {
                const long long end_tick =
                    static_cast<long long>(note.start_tick) + note.length_tick;
                if (note.start_tick < split_tick) {
                    MidiNote leading = note;
                    if (end_tick > split_tick) {
                        leading.length_tick = split_tick - note.start_tick;
                        MidiNote continuation = note;
                        continuation.id = project_->allocate_id();
                        continuation.start_tick = split_tick;
                        continuation.length_tick = static_cast<int>(
                            std::min<long long>(end_tick - split_tick, INT_MAX));
                        right_notes.push_back(continuation);
                    }
                    left_notes.push_back(leading);
                } else {
                    right_notes.push_back(note);
                }
            }
            right.notes = right_notes;
        }

        SetClipGeometry left_edit;
        left_edit.track_id = ref.track_id;
        left_edit.clip_id = source.id;
        left_edit.before = geometry_of(source, ref.track_id);
        left_edit.after = left;
        commands.push_back(left_edit);

        if (source.kind == ClipKind::Midi) {
            SetClipNotes notes_edit;
            notes_edit.track_id = ref.track_id;
            notes_edit.clip_id = source.id;
            notes_edit.before = source.notes;
            notes_edit.after = left_notes;
            commands.push_back(notes_edit);
        }

        InsertClip right_edit;
        right_edit.track_id = ref.track_id;
        right_edit.index = ref.clip_index + 1;
        right_edit.clip = right;
        commands.push_back(right_edit);

        after.primary_track_id = ref.track_id;
        after.primary_clip_id = right.id;
        after.add(right.id);
    }

    for (const EditCommand &command : commands) apply_command(command);
    restore_selection(after);
    return push_batch("Split Clip", std::move(commands), before,
                      kEditStaticDirty | kEditPublishAudio | kEditFlushVoices);
}

EditFlags Editor::bounce_selected_midi_clip(uint32_t sample_rate,
                                             std::string *error) {
    auto fail = [error](const char *message) {
        if (error) *error = message;
        return kEditNone;
    };
    if (!project_) return fail("no project");

    TrackModel *track = nullptr;
    const ClipModel *source =
        find_clip(selection_.primary_track_id, selection_.primary_clip_id,
                  &track);
    if (!source || !track) return fail("no clip selected");
    if (source->kind != ClipKind::Midi) return fail("clip is not MIDI");
    if (track->clips.size() >= MAX_TRACK_CLIPS) {
        return fail("track is full");
    }

    const MidiBounceResult bounce =
        bounce_midi_clip(*project_, track->id, source->id, sample_rate);
    if (!bounce.ok) return fail(bounce.error.c_str());
    if (bounce.left.empty()) return fail("bounce produced no audio");

    const int source_index = clip_index(track->id, source->id);
    if (source_index < 0) return fail("clip not found");

    const double bounced_duration =
        static_cast<double>(bounce.left.size()) / static_cast<double>(sample_rate);
    const auto bounced_frames = static_cast<std::int64_t>(bounce.left.size());
    ClipSource source_data;
    source_data.stereo = true;
    source_data.audio_sample_rate = static_cast<int>(sample_rate);
    source_data.audio_channels = 2;
    source_data.audio_left = std::move(bounce.left);
    source_data.audio_right = std::move(bounce.right);
    generate_peaks(source_data.audio_left, &source_data.peaks);
    generate_peaks(source_data.audio_right, &source_data.peaks_r);

    ClipModel bounced;
    bounced.id = project_->allocate_id();
    bounced.kind = ClipKind::Audio;
    bounced.stereo = true;
    bounced.start_time = source->start_time + source->duration;
    bounced.offset = 0.0;
    bounced.duration = bounced_duration;
    bounced.active_length = bounced_frames;
    bounced.source_id = project_->add_clip_source(source_data)->id;

    const EditorSelection before = selection_;
    InsertClip edit;
    edit.track_id = track->id;
    edit.index = static_cast<std::size_t>(source_index + 1);
    edit.clip = bounced;
    apply_command(edit);

    selection_.primary_track_id = track->id;
    selection_.primary_clip_id = bounced.id;
    selection_.clip_ids.clear();
    selection_.clip_ids.push_back(bounced.id);
    sync_selection_flags();

    return push_batch("Bounce MIDI Clip", {edit}, before,
                      kEditStaticDirty | kEditPublishAudio | kEditFlushVoices);
}

EditFlags Editor::set_track_mix(StableId track_id, const TrackMix &after) {
    TrackModel *track = find_track(track_id);
    if (!track) return kEditNone;
    const EditorSelection before = selection_;
    SetTrackMixEdit edit;
    edit.track_id = track_id;
    edit.before = track_mix_of(*track);
    edit.after = after;
    apply_command(edit);
    return push_batch("Set Track Mix", {edit}, before,
                      kEditStaticDirty | kEditPublishAudio);
}

EditFlags Editor::add_clip(StableId track_id, const ClipModel &clip,
                           std::string *error) {
    TrackModel *track = find_track(track_id);
    if (!track) {
        if (error) *error = "track not found";
        return kEditNone;
    }
    if (track->clips.size() >= MAX_TRACK_CLIPS) {
        if (error) *error = "track is full";
        return kEditNone;
    }

    const EditorSelection before = selection_;
    InsertClip edit;
    edit.track_id = track_id;
    edit.index = track->clips.size();
    edit.clip = clip;
    if (edit.clip.id == kInvalidStableId) edit.clip.id = project_->allocate_id();

    apply_command(edit);
    select_clip(track_id, edit.clip.id, false);
    return push_batch("Import WAV", {edit}, before,
                      kEditStaticDirty | kEditPublishAudio | kEditFlushVoices);
}

EditFlags Editor::add_track(const TrackModel &track) {
    if (!project_) return kEditNone;
    const EditorSelection before = selection_;
    InsertTrack edit;
    edit.index = project_->tracks.size();
    edit.track = track;
    if (edit.track.id == kInvalidStableId) edit.track.id = project_->allocate_id();
    if (edit.track.name.empty()) {
        edit.track.name = "Track " +
                          std::to_string(project_->tracks.size() + 1);
    }
    apply_command(edit);
    return push_batch("Add Track", {edit}, before,
                      kEditStaticDirty | kEditPublishAudio | kEditFlushVoices);
}

EditFlags Editor::remove_track(StableId track_id, std::string *error) {
    if (!project_) {
        if (error) *error = "null project";
        return kEditNone;
    }
    const int index = track_index(track_id);
    if (index < 0) {
        if (error) *error = "track not found";
        return kEditNone;
    }

    const EditorSelection before = selection_;
    RemoveTrack edit;
    edit.index = static_cast<std::size_t>(index);
    edit.track = project_->tracks[static_cast<std::size_t>(index)];

    /* The removed TrackModel copy retains its clips, so one RemoveTrack
     * command is sufficient for both undo and redo. */
    std::vector<EditCommand> commands{edit};

    EditorSelection after = selection_;
    if (after.primary_track_id == track_id) {
        after.primary_track_id = kInvalidStableId;
        after.primary_clip_id = kInvalidStableId;
    }
    after.clip_ids.erase(
        std::remove_if(after.clip_ids.begin(), after.clip_ids.end(),
                       [&](StableId clip_id) {
                           for (const ClipModel &clip : edit.track.clips) {
                               if (clip.id == clip_id) return true;
                           }
                           return false;
                       }),
        after.clip_ids.end());
    restore_selection(after);
    apply_command(edit);
    const EditFlags result = push_batch("Remove Track", commands, before,
                                        kEditStaticDirty | kEditPublishAudio |
                                            kEditFlushVoices);
    restore_selection(after);
    return result;
}

EditFlags Editor::set_master_mix(const MasterMix &after) {
    if (!project_) return kEditNone;
    const EditorSelection before = selection_;
    SetMasterMixEdit edit;
    edit.before = master_mix_of(project_->master);
    edit.after = after;
    apply_command(edit);
    return push_batch("Set Master Mix", {edit}, before,
                      kEditStaticDirty | kEditPublishAudio);
}

EditFlags Editor::set_loop(const LoopRegion &after) {
    if (!project_) return kEditNone;
    const EditorSelection before = selection_;
    SetLoopEdit edit;
    edit.before = project_->loop;
    edit.after = after;
    apply_command(edit);
    return push_batch("Set Loop", {edit}, before,
                      kEditStaticDirty | kEditPublishAudio);
}

EditFlags Editor::set_tempo(double after) {
    if (!project_ || after <= 0.0) return kEditNone;
    const EditorSelection before = selection_;
    SetTempoEdit edit;
    edit.before = project_->tempo;
    edit.after = after;
    apply_command(edit);
    return push_batch("Set Tempo", {edit}, before,
                      kEditStaticDirty | kEditPublishAudio);
}

EditFlags Editor::copy_selected() {
    if (!project_) return kEditNone;
    const std::vector<Ref> refs = collect_refs(*project_, selection_, true);
    if (refs.empty()) return kEditNone;

    ClipboardData next;
    next.base_track_index = static_cast<int>(refs.front().track_index);
    next.min_start = std::numeric_limits<double>::infinity();
    for (const Ref &ref : refs) {
        const ClipModel &source = project_->tracks[ref.track_index].clips[ref.clip_index];
        ClipboardEntry entry;
        entry.clip = source;
        entry.clip.selected = false;
        entry.track_offset = static_cast<int>(ref.track_index) - next.base_track_index;
        entry.group_id = source.group_id;
        next.entries.push_back(entry);
        next.min_start = std::min(next.min_start, source.start_time);
    }
    clipboard_ = std::move(next);
    return kEditNone;
}

EditFlags Editor::cut_selected() {
    const EditFlags copy_flags = copy_selected();
    (void)copy_flags;
    return delete_selected();
}

EditFlags Editor::paste(double playhead_time) {
    return paste_at(playhead_time, -1);
}

EditFlags Editor::paste_at(double playhead_time, int anchor_track_index) {
    if (!project_ || clipboard_.empty()) return kEditNone;

    int distinct_offsets = 0;
    int previous_offset = 0;
    bool have_offset = false;
    for (const ClipboardEntry &entry : clipboard_.entries) {
        if (!have_offset || entry.track_offset != previous_offset) {
            ++distinct_offsets;
            previous_offset = entry.track_offset;
            have_offset = true;
        }
    }

    int anchor = anchor_track_index;
    if (anchor < 0) {
        if (distinct_offsets == 1) {
            anchor = track_index(selection_.primary_track_id);
            if (anchor < 0) anchor = clipboard_.base_track_index;
        } else {
            anchor = clipboard_.base_track_index;
        }
    }
    if (anchor < 0 || anchor >= static_cast<int>(project_->tracks.size())) {
        return kEditNone;
    }

    int min_offset = 0;
    int max_offset = 0;
    for (const ClipboardEntry &entry : clipboard_.entries) {
        min_offset = std::min(min_offset, entry.track_offset);
        max_offset = std::max(max_offset, entry.track_offset);
    }
    anchor = std::max(anchor, -min_offset);
    anchor = std::min(anchor, static_cast<int>(project_->tracks.size()) - 1 - max_offset);
    if (anchor < 0) return kEditNone;

    const EditorSelection before = selection_;
    EditorSelection after;
    /* Snap enabled: land the earliest pasted clip on the nearest grid mark.
     * Snap disabled: paste exactly at the playhead. */
    const double paste_time = snap_time(playhead_time);
    const double time_offset = paste_time - clipboard_.min_start;
    std::unordered_map<int, int> group_remap;
    std::unordered_map<int, std::size_t> insert_counters;

    std::vector<EditCommand> commands;
    for (const ClipboardEntry &entry : clipboard_.entries) {
        const int destination = anchor + entry.track_offset;
        if (destination < 0 || destination >= static_cast<int>(project_->tracks.size())) {
            return kEditNone;
        }

        /* Placement-only copy: source_id stays intact so pasted audio clips
         * share one pool entry instead of duplicating PCM and peak data. */
        ClipModel copy = entry.clip;
        copy.id = project_->allocate_id();
        copy.legacy_id = 0;
        copy.selected = true;
        copy.start_time = std::max(0.0, entry.clip.start_time + time_offset);
        copy.group_id = remap_group_id(entry.group_id, project_, &group_remap);
        reassign_note_ids(&copy, project_);

        InsertClip edit;
        edit.track_id = project_->tracks[static_cast<std::size_t>(destination)].id;
        edit.index = project_->tracks[static_cast<std::size_t>(destination)].clips.size() +
                     insert_counters[destination];
        ++insert_counters[destination];
        edit.clip = copy;
        commands.push_back(edit);

        after.primary_track_id = edit.track_id;
        after.primary_clip_id = copy.id;
        after.add(copy.id);
    }

    for (const EditCommand &command : commands) apply_command(command);
    restore_selection(after);
    return push_batch("Paste Clips", std::move(commands), before,
                      kEditStaticDirty | kEditPublishAudio | kEditFlushVoices);
}

EditFlags Editor::undo() {
    if (!project_ || undo_stack_.empty()) return kEditNone;
    EditBatch batch = std::move(undo_stack_.back());
    undo_stack_.pop_back();

    for (auto it = batch.commands.rbegin(); it != batch.commands.rend(); ++it) {
        revert_command(*it);
    }
    restore_selection(batch.selection_before);
    redo_stack_.push_back(std::move(batch));
    project_->has_unsaved_changes = true;
    return batch.flags;
}

EditFlags Editor::redo() {
    if (!project_ || redo_stack_.empty()) return kEditNone;
    EditBatch batch = std::move(redo_stack_.back());
    redo_stack_.pop_back();

    for (const EditCommand &command : batch.commands) apply_command(command);
    restore_selection(batch.selection_after);
    undo_stack_.push_back(std::move(batch));
    project_->has_unsaved_changes = true;
    return batch.flags;
}

ClipGeometry geometry_of(const ClipModel &clip, StableId track_id) {
    ClipGeometry geometry;
    geometry.track_id = track_id;
    geometry.clip_id = clip.id;
    geometry.start_time = clip.start_time;
    geometry.offset = clip.offset;
    geometry.duration = clip.duration;
    geometry.active_length = clip.active_length;
    geometry.length_ticks = clip.length_ticks;
    return geometry;
}

void set_geometry(ClipModel *clip, const ClipGeometry &geometry) {
    if (!clip) return;
    clip->start_time = geometry.start_time;
    if (clip->start_time < 0.0) clip->start_time = 0.0;
    clip->offset = geometry.offset;
    if (clip->offset < 0.0) clip->offset = 0.0;
    clip->duration = geometry.duration;
    if (clip->duration < kMinClipDuration) clip->duration = kMinClipDuration;
    clip->active_length = geometry.active_length;
    if (clip->active_length < 1) clip->active_length = 1;
    clip->length_ticks = geometry.length_ticks;
}

TrackMix track_mix_of(const TrackModel &track) {
    TrackMix mix;
    mix.volume = track.volume;
    mix.pan = track.pan;
    mix.muted = track.muted;
    mix.solo = track.solo;
    return mix;
}

MasterMix master_mix_of(const MasterModel &master) {
    MasterMix mix;
    mix.volume = master.volume;
    mix.pan = master.pan;
    return mix;
}

} // namespace nw
