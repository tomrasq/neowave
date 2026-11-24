#ifndef NW_EDITOR_EDITOR_H
#define NW_EDITOR_EDITOR_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "io/project_io.h"
#include "model/project.h"

namespace nw {

enum EditFlagBits {
    kEditNone = 0,
    kEditStaticDirty = 1u << 0,
    kEditPublishAudio = 1u << 1,
    kEditFlushVoices = 1u << 2,
};

using EditFlags = unsigned;

struct EditorSelection {
    StableId primary_track_id = kInvalidStableId;
    StableId primary_clip_id = kInvalidStableId;
    std::vector<StableId> clip_ids;

    void clear();
    bool contains(StableId clip_id) const;
    void add(StableId clip_id);
};

struct SnapSettings {
    bool enabled = true;
    int division_ticks = NW_MIDI_PPQ / 4;
};

enum class DragMode {
    None,
    Move,
    TrimLeft,
    TrimRight,
};

struct ClipGeometry {
    StableId track_id = kInvalidStableId;
    StableId clip_id = kInvalidStableId;
    double start_time = 0.0;
    double offset = 0.0;
    double duration = 0.0;
    std::int64_t active_length = 0;
    int length_ticks = 0;
};

struct TrackMix {
    float volume = 1.0f;
    float pan = 0.0f;
    bool muted = false;
    bool solo = false;
};

struct MasterMix {
    float volume = 1.0f;
    float pan = 0.0f;
};

struct SetClipGeometry {
    StableId track_id = kInvalidStableId;
    StableId clip_id = kInvalidStableId;
    ClipGeometry before;
    ClipGeometry after;
};

struct InsertClip {
    StableId track_id = kInvalidStableId;
    std::size_t index = 0;
    ClipModel clip;
};

struct RemoveClip {
    StableId track_id = kInvalidStableId;
    StableId clip_id = kInvalidStableId;
    std::size_t index = 0;
    ClipModel clip;
};

struct SetTrackMixEdit {
    StableId track_id = kInvalidStableId;
    TrackMix before;
    TrackMix after;
};

struct SetMasterMixEdit {
    MasterMix before;
    MasterMix after;
};

struct SetClipNotes {
    StableId track_id = kInvalidStableId;
    StableId clip_id = kInvalidStableId;
    std::vector<MidiNote> before;
    std::vector<MidiNote> after;
};

struct SetLoopEdit {
    LoopRegion before;
    LoopRegion after;
};

struct SetTempoEdit {
    double before = DEFAULT_TEMPO;
    double after = DEFAULT_TEMPO;
};

struct InsertTrack {
    std::size_t index = 0;
    TrackModel track;
};

struct RemoveTrack {
    std::size_t index = 0;
    TrackModel track;
};

using EditCommand = std::variant<SetClipGeometry, SetClipNotes, InsertClip,
                                 RemoveClip, SetTrackMixEdit, SetMasterMixEdit,
                                 SetLoopEdit, SetTempoEdit, InsertTrack,
                                 RemoveTrack>;

struct EditBatch {
    std::string label;
    std::vector<EditCommand> commands;
    EditorSelection selection_before;
    EditorSelection selection_after;
    EditFlags flags = kEditNone;
};

struct ClipboardEntry {
    ClipModel clip;
    int track_offset = 0;
    int group_id = 0;
};

struct ClipboardData {
    std::vector<ClipboardEntry> entries;
    int base_track_index = 0;
    double min_start = 0.0;

    bool empty() const { return entries.empty(); }
    void clear() { entries.clear(); }
};

struct DragState {
    DragMode mode = DragMode::None;
    StableId primary_track_id = kInvalidStableId;
    StableId primary_clip_id = kInvalidStableId;
    double grab_time = 0.0;
    /* Pointer time at mouse-down. A click with no pointer movement must never
     * snap an off-grid clip into place. */
    double press_time = 0.0;
    std::vector<ClipGeometry> before;
};

class Editor {
public:
    explicit Editor(ProjectModel *project);

    ProjectModel &project() { return *project_; }
    const ProjectModel &project() const { return *project_; }
    EditorSelection &selection() { return selection_; }
    const EditorSelection &selection() const { return selection_; }
    SnapSettings &snap() { return snap_; }
    const SnapSettings &snap() const { return snap_; }
    const ClipboardData &clipboard() const { return clipboard_; }

    bool can_undo() const { return !undo_stack_.empty(); }
    bool can_redo() const { return !redo_stack_.empty(); }
    std::size_t undo_depth() const { return undo_stack_.size(); }
    std::size_t redo_depth() const { return redo_stack_.size(); }

    void clear_history();
    void clear_selection();
    void select_all();
    bool select_clip(StableId track_id, StableId clip_id, bool additive);
    /* Mouse-down selection: keeps an existing multi-selection intact when the
     * clicked clip is already selected, and only updates the primary anchor. */
    bool select_or_focus_clip(StableId track_id, StableId clip_id,
                              bool additive);

    bool begin_clip_drag(StableId track_id, StableId clip_id, DragMode mode,
                         double press_time, std::string *error = nullptr);
    EditFlags drag_clip_to(double mouse_time, bool bypass_snap = false);
    EditFlags end_clip_drag();
    EditFlags nudge_selected(double delta, bool bypass_snap = false);
    void cancel_clip_drag();
    bool dragging() const { return drag_.mode != DragMode::None; }

    EditFlags delete_selected();
    EditFlags duplicate_selected();
    EditFlags split_selected_at(double time);
    EditFlags bounce_selected_midi_clip(uint32_t sample_rate,
                                        std::string *error = nullptr);
    EditFlags set_track_mix(StableId track_id, const TrackMix &after);
    EditFlags add_clip(StableId track_id, const ClipModel &clip,
                       std::string *error = nullptr);
    EditFlags add_track(const TrackModel &track);
    EditFlags remove_track(StableId track_id, std::string *error = nullptr);
    EditFlags set_master_mix(const MasterMix &after);
    EditFlags set_loop(const LoopRegion &after);
    EditFlags set_tempo(double after);

    EditFlags copy_selected();
    EditFlags cut_selected();
    EditFlags paste(double playhead_time);
    EditFlags paste_at(double playhead_time, int anchor_track_index);

    EditFlags undo();
    EditFlags redo();

    double snap_time(double time, bool bypass = false) const;

private:
    TrackModel *find_track(StableId track_id);
    ClipModel *find_clip(StableId track_id, StableId clip_id,
                         TrackModel **track_out = nullptr);
    const ClipModel *find_clip(StableId track_id, StableId clip_id,
                               TrackModel const **track_out = nullptr) const;
    int track_index(StableId track_id) const;
    int clip_index(StableId track_id, StableId clip_id) const;

    void sync_selection_flags();
    void restore_selection(const EditorSelection &selection);
    EditFlags push_batch(const char *label, std::vector<EditCommand> commands,
                         const EditorSelection &before, EditFlags flags);
    void apply_command(const EditCommand &command);
    void revert_command(const EditCommand &command);
    void insert_clip(const InsertClip &edit);
    void erase_clip(const RemoveClip &edit);
    void insert_track(const InsertTrack &edit);
    void erase_track(StableId track_id);

    ProjectModel *project_ = nullptr;
    EditorSelection selection_;
    SnapSettings snap_;
    ClipboardData clipboard_;
    DragState drag_;
    std::vector<EditBatch> undo_stack_;
    std::vector<EditBatch> redo_stack_;
};

ClipGeometry geometry_of(const ClipModel &clip, StableId track_id);
void set_geometry(ClipModel *clip, const ClipGeometry &geometry);
TrackMix track_mix_of(const TrackModel &track);
MasterMix master_mix_of(const MasterModel &master);

} // namespace nw

#endif
