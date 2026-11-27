#include "editor/midi_editor.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <limits>
#include <utility>

namespace nw {

namespace {

/* Note edits republish the clip snapshot. Preview-only voice resets are
 * issued by the owner while preview is running; a global voice flush would
 * also cut the transport, which the editor must never do. */
constexpr EditFlags kNoteEditFlags = kEditStaticDirty | kEditPublishAudio;

int clamp_int(int value, int low, int high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

float clamp_float(float value, float low, float high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

int snap_tick(float raw, int step) {
    if (step <= 0) return static_cast<int>(raw);
    const int snapped = static_cast<int>(std::floor(raw / step + 0.5f));
    return snapped * step;
}

bool is_black_key(int pitch) {
    const int pc = ((pitch % 12) + 12) % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

void draw_centered_label(Renderer &renderer, const Rect &r, const char *text) {
    const float width = renderer.text_width(text, FontId::Small);
    if (width > r.w - 4.0f) return;
    renderer.text(r.x + (r.w - width) * 0.5f,
                  r.y + (r.h - renderer.text_height(FontId::Small)) * 0.5f,
                  text, kThemeTextLight, FontId::Small);
}

} // namespace

void midi_note_name(int pitch, char *out, std::size_t size) {
    static const char *names[] = {"C", "C#", "D", "D#", "E", "F",
                                  "F#", "G", "G#", "A", "A#", "B"};
    if (!out || size == 0) return;
    const int pc = ((pitch % 12) + 12) % 12;
    const int octave = pitch / 12 - 1;
    std::snprintf(out, size, "%s%d", names[pc], octave);
}

MidiEditor::MidiEditor(ProjectModel *project) : project_(project) {}

bool MidiEditor::open(StableId track_id, StableId clip_id) {
    if (open_) close();
    if (!project_) return false;

    TrackModel *track = nullptr;
    for (TrackModel &candidate : project_->tracks) {
        if (candidate.id == track_id) {
            track = &candidate;
            break;
        }
    }
    if (!track) return false;

    ClipModel *found = nullptr;
    for (ClipModel &candidate : track->clips) {
        if (candidate.id == clip_id) {
            found = &candidate;
            break;
        }
    }
    if (!found || found->kind != ClipKind::Midi) return false;

    open_ = true;
    track_id_ = track_id;
    clip_id_ = clip_id;
    preview_on_ = false;
    tool_ = MidiTool::Select;
    snap_ = true;
    grid_div_ = 4;
    velocity_text_ = "100";
    scroll_x_ = 0.0f;
    scroll_y_ = 0.0f;
    scroll_target_x_ = 0.0f;
    scroll_target_y_ = 0.0f;
    cursor_tick_ = 0;
    playhead_tick_ = 0;
    hover_note_id_ = kInvalidStableId;
    hover_pitch_ = -1;
    selection_.clear();
    clipboard_.clear();
    clipboard_tick_ = -1;
    undo_.clear();
    redo_.clear();
    clear_gesture();

    /* Notes loaded from older sessions can predate stable ids. Identity is
     * assigned here without changing any serialized note data. */
    for (MidiNote &note : found->notes) {
        if (note.id == kInvalidStableId) note.id = project_->allocate_id();
    }

    layout(viewport_width_, viewport_height_);
    return true;
}

void MidiEditor::close() {
    open_ = false;
    track_id_ = kInvalidStableId;
    clip_id_ = kInvalidStableId;
    preview_on_ = false;
    selection_.clear();
    clipboard_.clear();
    clipboard_tick_ = -1;
    undo_.clear();
    redo_.clear();
    hover_note_id_ = kInvalidStableId;
    hover_pitch_ = -1;
    cursor_tick_ = 0;
    playhead_tick_ = 0;
    velocity_text_ = "100";
    clear_gesture();
}

ClipModel *MidiEditor::editable_clip() {
    if (!open_ || !project_) return nullptr;
    for (TrackModel &track : project_->tracks) {
        if (track.id != track_id_) continue;
        for (ClipModel &clip : track.clips) {
            if (clip.id == clip_id_ && clip.kind == ClipKind::Midi) return &clip;
        }
    }
    return nullptr;
}

const ClipModel *MidiEditor::clip() const {
    if (!open_ || !project_) return nullptr;
    for (const TrackModel &track : project_->tracks) {
        if (track.id != track_id_) continue;
        for (const ClipModel &clip : track.clips) {
            if (clip.id == clip_id_ && clip.kind == ClipKind::Midi) return &clip;
        }
    }
    return nullptr;
}

const std::vector<MidiNote> *MidiEditor::notes() const {
    const ClipModel *source = clip();
    return source ? &source->notes : nullptr;
}

MidiNote *MidiEditor::editable_note_by_id(StableId id) {
    ClipModel *target = editable_clip();
    if (!target || id == kInvalidStableId) return nullptr;
    for (MidiNote &note : target->notes) {
        if (note.id == id) return &note;
    }
    return nullptr;
}

const MidiNote *MidiEditor::note_by_id(StableId id) const {
    const std::vector<MidiNote> *source = notes();
    if (!source || id == kInvalidStableId) return nullptr;
    for (const MidiNote &note : *source) {
        if (note.id == id) return &note;
    }
    return nullptr;
}

bool MidiEditor::is_selected(StableId id) const {
    return std::find(selection_.begin(), selection_.end(), id) != selection_.end();
}

int MidiEditor::index_of(StableId id) const {
    const std::vector<MidiNote> *source = notes();
    if (!source) return -1;
    for (std::size_t i = 0; i < source->size(); ++i) {
        if ((*source)[i].id == id) return static_cast<int>(i);
    }
    return -1;
}

int MidiEditor::clip_tick_count() const {
    const ClipModel *source = clip();
    if (!source || !project_) return 0;
    const int ticks = seconds_to_ticks(source->duration, project_->tempo);
    return ticks > 0 ? ticks : 0;
}

int MidiEditor::beats_per_bar() const {
    if (!project_) return 4;
    const int beats = project_->time_signature_numerator;
    return beats > 0 ? beats : 4;
}

void MidiEditor::layout(int width, int height) {
    viewport_width_ = width;
    viewport_height_ = height;

    const float w = std::max(1.0f, static_cast<float>(width) - 24.0f);
    const float h = std::max(1.0f, static_cast<float>(height) - 24.0f);
    window_ = rect(12.0f, 12.0f, w, h);

    const float grid_w = std::max(1.0f, w - kMidiKeyWidth - 12.0f);
    const float grid_h = std::max(
        1.0f, h - kMidiTopHeight - kMidiRulerHeight - 12.0f);
    grid_ = rect(window_.x + kMidiKeyWidth,
                 window_.y + kMidiTopHeight + kMidiRulerHeight,
                 grid_w, grid_h);
    ruler_ = rect(grid_.x, grid_.y - kMidiRulerHeight,
                  grid_.w, kMidiRulerHeight);
    update_scroll_bounds();
}

void MidiEditor::update_scroll_bounds() {
    const float content_w =
        static_cast<float>(clip_tick_count()) / NW_MIDI_PPQ * px_per_beat_ + 32.0f;
    const float content_h =
        static_cast<float>(kMidiMaxPitch - kMidiMinPitch + 1) * kMidiRowHeight;
    scroll_max_x_ = std::max(0.0f, content_w - grid_.w);
    scroll_max_y_ = std::max(0.0f, content_h - grid_.h);
    scroll_target_x_ = clamp_float(scroll_target_x_, 0.0f, scroll_max_x_);
    scroll_target_y_ = clamp_float(scroll_target_y_, 0.0f, scroll_max_y_);
    scroll_x_ = clamp_float(scroll_x_, 0.0f, scroll_max_x_);
    scroll_y_ = clamp_float(scroll_y_, 0.0f, scroll_max_y_);
}

void MidiEditor::ease_scroll() {
    if (!open_) return;
    update_scroll_bounds();
    auto ease = [](float value, float target) {
        const float next = value + 0.25f * (target - value);
        return std::fabs(next - target) < 0.05f ? target : next;
    };
    scroll_x_ = clamp_float(ease(scroll_x_, scroll_target_x_), 0.0f,
                            scroll_max_x_);
    scroll_y_ = clamp_float(ease(scroll_y_, scroll_target_y_), 0.0f,
                            scroll_max_y_);
}

void MidiEditor::wheel(double yoffset, bool shift) {
    if (!open_) return;
    if (shift) {
        scroll_target_x_ -= static_cast<float>(yoffset) * 40.0f;
    } else {
        scroll_target_y_ -= static_cast<float>(yoffset) *
                            kMidiRowHeight * 2.0f;
    }
    update_scroll_bounds();
}

float MidiEditor::x_of_tick(int tick) const {
    return grid_.x - scroll_x_ +
           static_cast<float>(tick) / NW_MIDI_PPQ * px_per_beat_;
}

int MidiEditor::tick_at_x(float x) const {
    const float raw = (x - grid_.x + scroll_x_) * NW_MIDI_PPQ / px_per_beat_;
    if (raw <= 0.0f) return 0;
    if (snap_) return snap_tick(raw, grid_ticks());
    return static_cast<int>(raw);
}

float MidiEditor::y_of_pitch(int pitch) const {
    return grid_.y - scroll_y_ +
           static_cast<float>(kMidiMaxPitch - pitch) * kMidiRowHeight;
}

int MidiEditor::pitch_at_y(float y) const {
    const float rows = (y - grid_.y + scroll_y_) / kMidiRowHeight;
    const int pitch = kMidiMaxPitch - static_cast<int>(std::floor(rows));
    return clamp_int(pitch, kMidiMinPitch, kMidiMaxPitch);
}

void MidiEditor::set_playhead_tick(int tick) {
    playhead_tick_ = clamp_int(tick, 0, clip_tick_count());
}

const MidiNote *MidiEditor::note_at(float x, float y, bool *resize) const {
    const std::vector<MidiNote> *source = notes();
    if (!source) return nullptr;
    for (auto it = source->rbegin(); it != source->rend(); ++it) {
        const MidiNote &note = *it;
        const float nx = x_of_tick(note.start_tick);
        const float nw = std::max(
            1.0f, static_cast<float>(note.length_tick) / NW_MIDI_PPQ *
                      px_per_beat_);
        const float ny = y_of_pitch(note.pitch);
        if (x < nx || x > nx + nw) continue;
        if (y < ny || y > ny + kMidiRowHeight) continue;
        if (resize) *resize = x >= nx + nw - 6.0f || nw < 6.0f;
        return &note;
    }
    return nullptr;
}

bool MidiEditor::drawing_band() const {
    if (gesture_ != MidiGesture::Band) return false;
    const Rect r = band_rect();
    return r.w > 0.0f && r.h > 0.0f;
}

Rect MidiEditor::band_rect() const {
    const float x0 = std::min(band_x0_, band_x1_);
    const float x1 = std::max(band_x0_, band_x1_);
    const float y0 = std::min(band_y0_, band_y1_);
    const float y1 = std::max(band_y0_, band_y1_);
    return rect(x0, y0, x1 - x0, y1 - y0);
}

void MidiEditor::clear_selection() { selection_.clear(); }

void MidiEditor::select_note_only(StableId id) {
    selection_.clear();
    if (id != kInvalidStableId) selection_.push_back(id);
}

void MidiEditor::toggle_note_selection(StableId id) {
    auto found = std::find(selection_.begin(), selection_.end(), id);
    if (found == selection_.end()) selection_.push_back(id);
    else selection_.erase(found);
}

void MidiEditor::clear_gesture() {
    gesture_ = MidiGesture::None;
    gesture_note_id_ = kInvalidStableId;
    gesture_tick_ = 0;
    gesture_pitch_ = 0;
    resize_lengths_.clear();
}

MidiEditSnapshot MidiEditor::capture_snapshot() const {
    MidiEditSnapshot snapshot;
    const std::vector<MidiNote> *source = notes();
    if (source) snapshot.notes = *source;
    snapshot.selection = selection_;
    return snapshot;
}

EditFlags MidiEditor::push_undo() {
    undo_.push_back(capture_snapshot());
    while (undo_.size() > kMidiUndoLimit) undo_.erase(undo_.begin());
    redo_.clear();
    return kEditNone;
}

EditFlags MidiEditor::apply_snapshot(MidiEditSnapshot &snapshot) {
    ClipModel *target = editable_clip();
    if (!target) return kEditNone;
    target->notes = std::move(snapshot.notes);
    selection_ = std::move(snapshot.selection);
    hover_note_id_ = kInvalidStableId;
    clear_gesture();
    return kNoteEditFlags;
}

void MidiEditor::toggle_tool() {
    tool_ = tool_ == MidiTool::Select ? MidiTool::Pencil : MidiTool::Select;
}

void MidiEditor::toggle_grid() { grid_div_ = grid_div_ == 4 ? 8 : 4; }

void MidiEditor::update_seek(float x) {
    const int tick = clamp_int(tick_at_x(x), 0, clip_tick_count());
    playhead_tick_ = tick;
    cursor_tick_ = tick;
}

void MidiEditor::update_band_selection() {
    const std::vector<MidiNote> *source = notes();
    if (!source) return;
    const Rect band = band_rect();
    selection_.clear();
    for (const MidiNote &note : *source) {
        const float nx = x_of_tick(note.start_tick);
        const float nw = static_cast<float>(note.length_tick) / NW_MIDI_PPQ *
                         px_per_beat_;
        const float ny = y_of_pitch(note.pitch);
        if (nx < band.x + band.w && nx + nw > band.x &&
            ny < band.y + band.h && ny + kMidiRowHeight > band.y) {
            selection_.push_back(note.id);
        }
    }
}

MidiInputResult MidiEditor::mouse_down(float x, float y) {
    MidiInputResult result;
    if (!open_) return result;
    result.consumed = true;
    update_scroll_bounds();
    cursor_tick_ = tick_at_x(x);

    if (x >= ruler_.x && x < ruler_.x + ruler_.w &&
        y >= ruler_.y && y < ruler_.y + ruler_.h) {
        gesture_ = MidiGesture::Seek;
        update_seek(x);
        result.seek_preview = true;
        result.seek_tick = playhead_tick_;
        return result;
    }

    /* Piano keys audition a single pitch; they are not part of the note grid. */
    if (x >= window_.x && x < window_.x + kMidiKeyWidth &&
        y >= grid_.y && y < grid_.y + grid_.h) {
        hover_pitch_ = pitch_at_y(y);
        result.audition = true;
        result.audition_pitch = hover_pitch_;
        return result;
    }

    if (x < grid_.x || x >= grid_.x + grid_.w ||
        y < grid_.y || y >= grid_.y + grid_.h) {
        result.consumed = false;
        return result;
    }

    ClipModel *target = editable_clip();
    if (!target) {
        result.consumed = false;
        return result;
    }

    const int tick = tick_at_x(x);
    const int pitch = pitch_at_y(y);

    if (tool_ == MidiTool::Pencil) {
        if (target->notes.size() >= MAX_MIDI_NOTES) return result;
        MidiNote note;
        note.id = project_->allocate_id();
        note.start_tick = tick;
        note.length_tick = grid_ticks();
        note.pitch = pitch;
        note.velocity = 100;
        push_undo();
        target->notes.push_back(note);
        select_note_only(note.id);
        gesture_ = MidiGesture::Pencil;
        gesture_note_id_ = note.id;
        gesture_tick_ = tick;
        gesture_pitch_ = pitch;
        result.flags = kNoteEditFlags;
        return result;
    }

    bool resize = false;
    const MidiNote *hit = note_at(x, y, &resize);
    if (!hit) {
        clear_selection();
        gesture_ = MidiGesture::Band;
        band_x0_ = band_x1_ = x;
        band_y0_ = band_y1_ = y;
        return result;
    }

    const StableId hit_id = hit->id;
    if (!is_selected(hit_id)) select_note_only(hit_id);

    resize_lengths_.clear();
    if (resize) {
        for (StableId id : selection_) {
            const MidiNote *note = note_by_id(id);
            if (note) resize_lengths_.push_back({id, note->length_tick});
        }
    }

    push_undo();
    gesture_ = resize ? MidiGesture::Resize : MidiGesture::Note;
    gesture_note_id_ = hit_id;
    gesture_tick_ = tick;
    gesture_pitch_ = pitch;
    return result;
}

MidiInputResult MidiEditor::mouse_move(float x, float y) {
    MidiInputResult result;
    if (!open_) return result;
    result.consumed = true;

    if (gesture_ == MidiGesture::Seek) {
        update_seek(x);
        result.seek_preview = true;
        result.seek_tick = playhead_tick_;
        return result;
    }

    cursor_tick_ = tick_at_x(x);
    const bool inside_grid =
        x >= grid_.x && x < grid_.x + grid_.w &&
        y >= grid_.y && y < grid_.y + grid_.h;
    const bool over_keys =
        x >= window_.x && x < window_.x + kMidiKeyWidth &&
        y >= grid_.y && y < grid_.y + grid_.h;
    /* Track the pitch under the cursor over both the piano keys and the note
     * grid: the highlighted row and its note-name label are useful even when
     * the cursor is not directly on a key. */
    hover_pitch_ = (over_keys || inside_grid) ? pitch_at_y(y) : -1;
    bool resize = false;
    const MidiNote *hovered = note_at(x, y, &resize);
    hover_note_id_ = hovered ? hovered->id : kInvalidStableId;

    ClipModel *target = editable_clip();
    if (!target) return result;

    switch (gesture_) {
    case MidiGesture::Note: {
        if (!inside_grid) break;
        const int tick = tick_at_x(x);
        const int pitch = pitch_at_y(y);
        const int dtick = tick - gesture_tick_;
        const int dpitch = pitch - gesture_pitch_;
        if (dtick == 0 && dpitch == 0) break;
        bool changed = false;
        for (MidiNote &note : target->notes) {
            if (!is_selected(note.id)) continue;
            note.start_tick = std::max(0, note.start_tick + dtick);
            note.pitch = clamp_int(note.pitch + dpitch,
                                   kMidiMinPitch, kMidiMaxPitch);
            changed = true;
        }
        gesture_tick_ = tick;
        gesture_pitch_ = pitch;
        if (changed) result.flags = kNoteEditFlags;
        break;
    }
    case MidiGesture::Resize: {
        if (!inside_grid) break;
        const int delta = tick_at_x(x) - gesture_tick_;
        if (delta == 0) break;
        for (const ResizeLengths &stored : resize_lengths_) {
            MidiNote *note = editable_note_by_id(stored.note_id);
            if (!note) continue;
            note->length_tick = std::max(
                grid_ticks(), stored.length + delta);
        }
        result.flags = kNoteEditFlags;
        break;
    }
    case MidiGesture::Pencil: {
        if (!inside_grid) break;
        MidiNote *note = editable_note_by_id(gesture_note_id_);
        if (!note) break;
        const int length = std::max(grid_ticks(),
                                    tick_at_x(x) - note->start_tick);
        if (length == note->length_tick) break;
        note->length_tick = length;
        result.flags = kNoteEditFlags;
        break;
    }
    case MidiGesture::Band:
        band_x1_ = x;
        band_y1_ = y;
        update_band_selection();
        break;
    case MidiGesture::Seek:
    case MidiGesture::None:
        break;
    }
    return result;
}

MidiInputResult MidiEditor::mouse_up(float x, float y) {
    MidiInputResult result;
    if (!open_) return result;
    result.consumed = true;
    if (gesture_ == MidiGesture::Band) {
        band_x1_ = x;
        band_y1_ = y;
        update_band_selection();
    }
    clear_gesture();
    return result;
}

MidiKeyResult MidiEditor::key(UiKey key, int mods, bool text_focused) {
    MidiKeyResult result;
    if (!open_) return result;

    if (key == UiKey::Escape) {
        result.consumed = true;
        result.close = true;
        result.stop_preview = true;
        return result;
    }
    if (text_focused) return result;

    const bool ctrl = (mods & kUiModCtrl) != 0;
    if (ctrl) {
        switch (key) {
        case UiKey::Z:
            result.consumed = true;
            result.flags = undo();
            return result;
        case UiKey::Y:
            result.consumed = true;
            result.flags = redo();
            return result;
        case UiKey::C:
            result.consumed = true;
            result.flags = copy_selection();
            return result;
        case UiKey::V:
            result.consumed = true;
            result.flags = paste_at_cursor();
            return result;
        case UiKey::A:
            result.consumed = true;
            result.flags = select_all();
            return result;
        default:
            return result;
        }
    }

    if (key == UiKey::Delete || key == UiKey::Backspace) {
        result.consumed = true;
        result.flags = delete_selection();
    }
    return result;
}

EditFlags MidiEditor::copy_selection() {
    clipboard_.clear();
    clipboard_tick_ = -1;
    const std::vector<MidiNote> *source = notes();
    if (!source || selection_.empty()) return kEditNone;

    int anchor = std::numeric_limits<int>::max();
    for (const MidiNote &note : *source) {
        if (!is_selected(note.id)) continue;
        if (clipboard_.size() >= MAX_MIDI_NOTES) break;
        clipboard_.push_back(note);
        anchor = std::min(anchor, note.start_tick);
    }
    clipboard_tick_ = anchor == std::numeric_limits<int>::max() ? 0 : anchor;
    return kEditNone;
}

EditFlags MidiEditor::cut_selection() {
    copy_selection();
    return delete_selection();
}

EditFlags MidiEditor::paste_at_cursor() {
    ClipModel *target = editable_clip();
    if (!target || clipboard_.empty()) return kEditNone;

    const int anchor = clipboard_tick_ >= 0 ? clipboard_tick_ : 0;
    const int delta = cursor_tick_ - anchor;
    std::size_t room = MAX_MIDI_NOTES - target->notes.size();
    if (room == 0) return kEditNone;
    const std::size_t count = std::min(room, clipboard_.size());

    push_undo();
    for (std::size_t i = 0; i < count; ++i) {
        MidiNote note = clipboard_[i];
        note.id = project_->allocate_id();
        note.start_tick = std::max(0, note.start_tick + delta);
        target->notes.push_back(note);
    }
    return kNoteEditFlags;
}

EditFlags MidiEditor::select_all() {
    const std::vector<MidiNote> *source = notes();
    clear_selection();
    if (!source) return kEditNone;
    for (const MidiNote &note : *source) selection_.push_back(note.id);
    return kEditNone;
}

EditFlags MidiEditor::delete_selection() {
    ClipModel *target = editable_clip();
    if (!target || selection_.empty()) return kEditNone;

    push_undo();
    std::vector<MidiNote> kept;
    kept.reserve(target->notes.size());
    for (const MidiNote &note : target->notes) {
        if (!is_selected(note.id)) kept.push_back(note);
    }
    target->notes = std::move(kept);
    clear_selection();
    hover_note_id_ = kInvalidStableId;
    clear_gesture();
    return kNoteEditFlags;
}

EditFlags MidiEditor::undo() {
    if (undo_.empty()) return kEditNone;
    MidiEditSnapshot snapshot = std::move(undo_.back());
    undo_.pop_back();
    redo_.push_back(capture_snapshot());
    return apply_snapshot(snapshot);
}

EditFlags MidiEditor::redo() {
    if (redo_.empty()) return kEditNone;
    MidiEditSnapshot snapshot = std::move(redo_.back());
    redo_.pop_back();
    undo_.push_back(capture_snapshot());
    return apply_snapshot(snapshot);
}

EditFlags MidiEditor::commit_velocity() {
    if (selection_.empty()) return kEditNone;
    const long raw = std::strtol(velocity_text_.c_str(), nullptr, 10);
    const int value = clamp_int(static_cast<int>(raw), 1, 127);
    velocity_text_ = std::to_string(value);

    ClipModel *target = editable_clip();
    if (!target) return kEditNone;
    bool changed = false;
    for (const MidiNote &note : target->notes) {
        if (is_selected(note.id) && note.velocity != value) {
            changed = true;
            break;
        }
    }
    if (!changed) return kEditNone;

    push_undo();
    for (MidiNote &note : target->notes) {
        if (is_selected(note.id)) note.velocity = value;
    }
    return kNoteEditFlags;
}

MidiToolbarRects midi_toolbar_layout(const Rect &window) {
    MidiToolbarRects r;
    const float y = window.y + 10.0f;
    constexpr float kSize = 32.0f;
    constexpr float kGap = 4.0f;
    float x = window.x + 60.0f;

    r.select = rect(x, y, kSize, kSize);
    x += kSize + kGap;
    r.pencil = rect(x, y, kSize, kSize);
    x += kSize + kGap;
    r.snap = rect(x, y, kSize, kSize);
    x += kSize + kGap;
    r.play = rect(x, y, kSize, kSize);
    x += kSize + kGap;
    r.stop = rect(x, y, kSize, kSize);

    r.velocity = rect(window.x + 300.0f, y, 84.0f, kSize);
    r.grid = rect(window.x + 392.0f, y, 104.0f, kSize);
    r.close = rect(window.x + window.w - 92.0f, y, 80.0f, kSize);
    return r;
}

void draw_midi_editor(Renderer &renderer, const MidiEditor &editor,
                      const Rect &bounds) {
    if (!editor.is_open()) return;
    renderer.rectf(bounds, kThemeBackdrop);

    const Rect &window = editor.window_rect();
    renderer.rectf(window, kThemeBgBase);
    renderer.rectf(rect(window.x, window.y, window.w, kMidiTopHeight),
                   kThemeBgLight);

    const MidiToolbarRects toolbar = midi_toolbar_layout(window);
    const float label_y = toolbar.select.y +
        (toolbar.select.h - renderer.text_height(FontId::Small)) * 0.5f;
    renderer.text(window.x + 12.0f, label_y, "MIDI",
                  kThemeText, FontId::Small);
    renderer.text(window.x + 244.0f, label_y, "Velocity",
                  kThemeText, FontId::Small);

    const Rect &ruler = editor.ruler_rect();
    const Rect &grid = editor.grid_rect();

    renderer.rectf(ruler, kThemeBgLight);

    const int bar_ticks = editor.beats_per_bar() * NW_MIDI_PPQ;
    const float ticks_per_px = NW_MIDI_PPQ / kMidiPxPerBeat;
    const int first_bar = static_cast<int>(
        std::floor(editor.scroll_x() * ticks_per_px / bar_ticks)) * bar_ticks;
    const int last_tick = first_bar + static_cast<int>(
        (grid.w + editor.scroll_x()) * ticks_per_px + bar_ticks);
    for (int tick = first_bar; tick <= last_tick; tick += NW_MIDI_PPQ) {
        const float x = editor.x_of_tick(tick);
        if (x < ruler.x || x > ruler.x + ruler.w) continue;
        const bool measure = (tick % bar_ticks) == 0;
        const float line_h = measure ? ruler.h : 8.0f;
        renderer.rectf(rect(x, ruler.y + ruler.h - line_h, 1.0f, line_h),
                       measure ? kThemeBgBorder : kThemeGridBeat);
        if (measure) {
            char label[32];
            std::snprintf(label, sizeof(label), "%d.%d",
                          tick / bar_ticks + 1,
                          (tick % bar_ticks) / NW_MIDI_PPQ + 1);
            renderer.text(x + 3.0f, ruler.y, label,
                          kThemeTextDim, FontId::Small);
        }
    }

    const int playhead = editor.playhead_tick();
    const float head_x = editor.x_of_tick(playhead);
    if (head_x >= ruler.x && head_x < ruler.x + ruler.w) {
        renderer.rectf(rect(head_x - 1.0f, ruler.y, 3.0f, 3.0f),
                       kThemeBgDark);
        renderer.rectf(rect(head_x, ruler.y + 3.0f, 1.0f, ruler.h - 3.0f),
                       kThemeBgDark);
    }

    /* Piano keys cover C0..C7; black keys use the darker lane color. Clip to
     * the grid so rows scrolled above the visible lane area cannot paint over
     * the ruler or the top toolbar. */
    renderer.scissor(rect(window.x, grid.y, kMidiKeyWidth, grid.h));
    for (int pitch = kMidiMaxPitch; pitch >= kMidiMinPitch; --pitch) {
        const float y = editor.y_of_pitch(pitch);
        if (y + kMidiRowHeight < grid.y || y > grid.y + grid.h) continue;
        const Rect key = rect(window.x, y, kMidiKeyWidth, kMidiRowHeight - 1.0f);
        const bool hovered_key = pitch == editor.hover_pitch();
        renderer.rectf(key, hovered_key ? kThemeAccentBlue :
                       (is_black_key(pitch) ? kThemeBgMedium : kThemeBgLight));
        if (hovered_key || pitch % 12 == 0) {
            char label[16];
            midi_note_name(pitch, label, sizeof(label));
            renderer.text(key.x + 4.0f,
                          key.y + (key.h - renderer.text_height(FontId::Small)) * 0.5f,
                          label, hovered_key ? kThemeBgDark : kThemeText,
                          FontId::Small);
        }
    }

    renderer.scissor(grid);
    if (editor.hover_pitch() >= 0) {
        const float hy = editor.y_of_pitch(editor.hover_pitch());
        renderer.rectf(rect(grid.x, hy, grid.w, kMidiRowHeight - 1.0f),
                       kThemeSelectionFill);
    }

    for (int pitch = kMidiMinPitch; pitch <= kMidiMaxPitch; ++pitch) {
        const float y = editor.y_of_pitch(pitch);
        renderer.rectf(rect(grid.x, y, grid.w, 1.0f), kThemeLane);
    }

    const int step = editor.grid_ticks();
    const int first_tick = static_cast<int>(
        std::floor(editor.scroll_x() * ticks_per_px / step)) * step;
    const int last_grid_tick = first_tick + static_cast<int>(
        (grid.w + editor.scroll_x()) * ticks_per_px + step);
    for (int tick = first_tick; tick <= last_grid_tick; tick += step) {
        const float x = editor.x_of_tick(tick);
        if (x < grid.x || x > grid.x + grid.w) continue;
        const bool measure = (tick % NW_MIDI_PPQ) == 0;
        renderer.rectf(rect(x, grid.y, 1.0f, grid.h),
                       measure ? kThemeGridMeasure : kThemeLane);
    }

    const std::vector<MidiNote> *notes = editor.notes();
    StableId label_id = editor.gesture_note_id();
    if (editor.gesture() == MidiGesture::None ||
        editor.gesture() == MidiGesture::Band ||
        editor.gesture() == MidiGesture::Seek) {
        label_id = editor.hover_note_id();
    }

    if (notes) {
        for (const MidiNote &note : *notes) {
            const float x = editor.x_of_tick(note.start_tick);
            const float w = static_cast<float>(note.length_tick) /
                            NW_MIDI_PPQ * kMidiPxPerBeat;
            const float y = editor.y_of_pitch(note.pitch);
            if (x + w < grid.x || x > grid.x + grid.w) continue;
            if (y + kMidiRowHeight < grid.y || y > grid.y + grid.h) continue;
            const Rect note_rect = rect(x, y, w, kMidiRowHeight - 2.0f);
            const bool selected = editor.is_selected(note.id);
            renderer.rectf(note_rect,
                           selected ? kThemeAccent : kThemeClip);
            if (note.id == label_id) {
                char label[32];
                char name[16];
                midi_note_name(note.pitch, name, sizeof(name));
                std::snprintf(label, sizeof(label), "%s %d", name,
                              note.velocity);
                draw_centered_label(renderer, note_rect, label);
            }
        }
    }

    if (editor.drawing_band()) {
        const Rect band = editor.band_rect();
        renderer.rectf(band, kThemeSelectionFill);
        renderer.rectf(rect(band.x, band.y, band.w, 1.0f),
                       kThemeSelectionLine);
        renderer.rectf(rect(band.x, band.y + band.h - 1.0f, band.w, 1.0f),
                       kThemeSelectionLine);
        renderer.rectf(rect(band.x, band.y, 1.0f, band.h),
                       kThemeSelectionLine);
        renderer.rectf(rect(band.x + band.w - 1.0f, band.y, 1.0f, band.h),
                       kThemeSelectionLine);
    }

    if (head_x >= grid.x && head_x <= grid.x + grid.w) {
        renderer.rectf(rect(head_x, grid.y, 1.0f, grid.h),
                       c255(54, 60, 80, 160));
    }

    renderer.clear_scissor();
}

} // namespace nw
