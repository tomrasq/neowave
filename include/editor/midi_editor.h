#ifndef NW_EDITOR_MIDI_EDITOR_H
#define NW_EDITOR_MIDI_EDITOR_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "editor/editor.h"
#include "model/project.h"
#include "render/renderer.h"
#include "ui/ui.h"

namespace nw {

/* Editor-local MIDI note editor. All note identity is StableId based: the
 * selection, gesture anchors, undo snapshots and clipboard never refer to a
 * note by its position in ClipModel::notes. */
constexpr int kMidiMinPitch = 12;  /* C0 */
constexpr int kMidiMaxPitch = 96;  /* C7 */
constexpr float kMidiPxPerBeat = 120.0f;
constexpr float kMidiRowHeight = 16.0f;
constexpr float kMidiKeyWidth = 72.0f;
constexpr float kMidiTopHeight = 56.0f;
constexpr float kMidiRulerHeight = 24.0f;
constexpr std::size_t kMidiUndoLimit = 32;

enum class MidiTool {
    Select = 0,
    Pencil = 1,
};

enum class MidiGesture {
    None = 0,
    Note,
    Resize,
    Pencil,
    Band,
    Seek,
};

struct MidiEditSnapshot {
    std::vector<MidiNote> notes;
    std::vector<StableId> selection;
};

struct MidiInputResult {
    bool consumed = false;
    EditFlags flags = kEditNone;
    bool seek_preview = false;
    int seek_tick = 0;
    bool audition = false;
    int audition_pitch = 0;
};

struct MidiKeyResult {
    bool consumed = false;
    bool close = false;
    bool stop_preview = false;
    EditFlags flags = kEditNone;
};

/* Shared by the canvas painter, the retained toolbar widgets and raw pointer
 * routing. Keeping one geometry source avoids invisible dead zones. */
struct MidiToolbarRects {
    Rect select{};
    Rect pencil{};
    Rect snap{};
    Rect play{};
    Rect stop{};
    Rect velocity{};
    Rect grid{};
    Rect close{};
};

MidiToolbarRects midi_toolbar_layout(const Rect &window);

class MidiEditor {
public:
    explicit MidiEditor(ProjectModel *project);

    bool open(StableId track_id, StableId clip_id);
    void close();
    bool is_open() const { return open_; }
    StableId track_id() const { return track_id_; }
    StableId clip_id() const { return clip_id_; }

    void layout(int width, int height);
    const Rect &window_rect() const { return window_; }
    const Rect &grid_rect() const { return grid_; }
    const Rect &ruler_rect() const { return ruler_; }

    void ease_scroll();
    void wheel(double yoffset, bool shift);
    void update_scroll_bounds();

    float x_of_tick(int tick) const;
    int tick_at_x(float x) const;
    float y_of_pitch(int pitch) const;
    int pitch_at_y(float y) const;
    int clip_tick_count() const;
    int beats_per_bar() const;

    float scroll_x() const { return scroll_x_; }
    float scroll_y() const { return scroll_y_; }
    bool is_selected(StableId id) const;

    int playhead_tick() const { return playhead_tick_; }
    void set_playhead_tick(int tick);
    int cursor_tick() const { return cursor_tick_; }
    int grid_ticks() const { return NW_MIDI_PPQ / grid_div_; }
    MidiTool tool() const { return tool_; }
    bool snap() const { return snap_; }
    int grid_div() const { return grid_div_; }
    bool preview_on() const { return preview_on_; }
    void set_preview_on(bool on) { preview_on_ = on; }

    /* Raw pointer/keyboard routing. consumed=true means the editor handled
     * the event; flags must be applied by the owner once. */
    MidiInputResult mouse_down(float x, float y);
    MidiInputResult mouse_move(float x, float y);
    MidiInputResult mouse_up(float x, float y);
    MidiKeyResult key(UiKey key, int mods, bool text_focused);

    void set_tool(MidiTool tool) { tool_ = tool; }
    void toggle_tool();
    void toggle_snap() { snap_ = !snap_; }
    void toggle_grid();

    const std::vector<StableId> &selection() const { return selection_; }
    const std::string &velocity_text() const { return velocity_text_; }
    void set_velocity_text(const std::string &text) { velocity_text_ = text; }
    bool has_selection() const { return !selection_.empty(); }
    int hover_pitch() const { return hover_pitch_; }
    StableId hover_note_id() const { return hover_note_id_; }
    StableId gesture_note_id() const { return gesture_note_id_; }
    MidiGesture gesture() const { return gesture_; }
    bool drawing_band() const;
    Rect band_rect() const;

    const ClipModel *clip() const;
    const std::vector<MidiNote> *notes() const;
    const MidiNote *note_by_id(StableId id) const;

    EditFlags copy_selection();
    EditFlags cut_selection();
    EditFlags paste_at_cursor();
    EditFlags select_all();
    EditFlags delete_selection();
    EditFlags undo();
    EditFlags redo();
    EditFlags commit_velocity();

    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }

private:
    struct ResizeLengths {
        StableId note_id = kInvalidStableId;
        int length = 0;
    };

    ClipModel *editable_clip();
    int index_of(StableId id) const;
    MidiNote *editable_note_by_id(StableId id);
    const MidiNote *note_at(float x, float y, bool *resize) const;
    MidiEditSnapshot capture_snapshot() const;
    EditFlags push_undo();
    EditFlags apply_snapshot(MidiEditSnapshot &snapshot);
    void clear_gesture();
    void update_seek(float x);
    void update_band_selection();
    void toggle_note_selection(StableId id);
    void select_note_only(StableId id);
    void clear_selection();

    ProjectModel *project_ = nullptr;
    bool open_ = false;
    StableId track_id_ = kInvalidStableId;
    StableId clip_id_ = kInvalidStableId;
    bool preview_on_ = false;

    int viewport_width_ = 0;
    int viewport_height_ = 0;
    Rect window_{};
    Rect grid_{};
    Rect ruler_{};

    float px_per_beat_ = kMidiPxPerBeat;
    float scroll_x_ = 0.0f;
    float scroll_y_ = 0.0f;
    float scroll_target_x_ = 0.0f;
    float scroll_target_y_ = 0.0f;
    float scroll_max_x_ = 0.0f;
    float scroll_max_y_ = 0.0f;

    int grid_div_ = 4;
    MidiTool tool_ = MidiTool::Select;
    bool snap_ = true;

    std::string velocity_text_ = "100";

    std::vector<StableId> selection_;
    std::vector<MidiNote> clipboard_;
    int clipboard_tick_ = -1;
    std::vector<MidiEditSnapshot> undo_;
    std::vector<MidiEditSnapshot> redo_;

    MidiGesture gesture_ = MidiGesture::None;
    StableId gesture_note_id_ = kInvalidStableId;
    int gesture_tick_ = 0;
    int gesture_pitch_ = 0;
    std::vector<ResizeLengths> resize_lengths_;
    float band_x0_ = 0.0f;
    float band_y0_ = 0.0f;
    float band_x1_ = 0.0f;
    float band_y1_ = 0.0f;
    StableId hover_note_id_ = kInvalidStableId;
    int hover_pitch_ = -1;
    int cursor_tick_ = 0;
    int playhead_tick_ = 0;
};

/* Draws the editor canvas. Kept in the header-facing API so main.cpp can
 * install it as a custom retained-UI widget callback. */
void draw_midi_editor(Renderer &renderer, const MidiEditor &editor,
                      const Rect &bounds);

/* Converts a pitch to its note name, e.g. 60 -> "C4". */
void midi_note_name(int pitch, char *out, std::size_t size);

} // namespace nw

#endif
