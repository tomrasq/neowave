# Neowave MIDI implementation

This document records the MIDI design in the retained-UI PoC and the validation
cases for the piano-roll editor. It is intentionally compact and should be
updated whenever MIDI editing, preview or bouncing changes.

## Status

Implemented:

1. **Model** — audio/MIDI clip kinds, fixed-capacity note arrays, stable note
   IDs, tempo-based tick timing and stereo audio clips.
2. **Audio** — MIDI notes become LV2 atom events on the owning track's FX chain.
3. **Snapshots** — the UI owns the editable project; the audio thread reads an
   immutable snapshot published through `AudioBridge`. Superseded snapshots are
   reclaimed on the UI side; the callback performs no allocation or locking.
4. **Arrangement** — MIDI clip drawing, bar-snapped addition, double-click to
   edit and context-menu bounce.
5. **Editor** — C2–C7 piano roll, bar/beat ruler, Select/Pencil/Snap tools,
   rubber band, note create/move/resize, shared-delta multi-resize, velocity,
   editor-local undo/redo and clipboard.
6. **Preview** — editor-local play/stop and ruler seek that loop only the open
   clip through its owning track FX chain, independent of the transport.

## Design decisions

- Tracks are hybrid: there is no instrument slot. Audio clips play normally;
  MIDI clips emit note events into the normal per-track FX chain. Tracks start
  silent until the user adds a MIDI-capable LV2 plugin.
- Notes use quarter-note ticks (`NW_MIDI_PPQ = 960`). Clip length in ticks is
  derived from duration and tempo, so tempo changes stay meaningful.
- Every `MidiNote` has a `StableId`. Serialization assigns IDs to older notes,
  and editor open also repairs invalid IDs. Duplicated/pasted/split notes get
  fresh IDs. Selection, gesture anchors, undo snapshots and the editor
  clipboard store IDs, never array indices or raw pointers.
- The audio protocol addresses preview by `track_id` and `clip_id`. No UI
  object pointer crosses into the callback.
- Note edits republish audio with `kEditStaticDirty | kEditPublishAudio`. They
  deliberately do **not** issue a global voice flush, which would also cut
  transport voices. While preview is active, the owner issues preview-only
  seek/reset commands instead.
- The editor window keeps the original 12 px application padding. Geometry is
  `window = (12, 12, width - 24, height - 24)`, key width 72, toolbar 56, ruler
  24, row height 16, `px_per_beat = 120` and a default 1/16 grid. The toolbar
  uses shared geometry so controls and raw mouse routing cannot disagree, and
  it fits without overlap at the 640×360 minimum window size.
- Snap only affects tick conversion; the grid remains visible with Snap off.
  Dragging a note's right 6 px resizes it. Resizing a multi-note selection
  applies one shared delta, preserving relative lengths with a one-grid-step
  minimum.
- Velocity is committed on Enter or focus loss and clamped to `1..127`. Escape
  closes the editor even while the velocity field is focused; other shortcuts
  are suppressed while that field has focus.
- Editor undo/redo and clipboard are local to the open clip and never interact
  with arrangement undo/redo.
- Preview uses track volume/pan, ignores mute/solo, suppresses live input,
  transport playback and the metronome, and never writes `is_playing` or
  `current_time`. Start/seek/stop reset only the target track's held notes and
  FX state; stopping also emits a queued panic while stopped.
- Bounce keeps the source MIDI clip and inserts the rendered stereo audio clip
  immediately after it. The live engine and transport are untouched.
- The FX plugin list keeps the original column-major behavior: extra plugins
  flow into another column up to three columns, and scrolling appears only when
  the rows no longer fit. Its wheel direction is the deliberate exception to
  the app's inverted wheel rule: up moves toward the first row, down toward
  later rows.
- The master `ZOOM` slider was removed, and the main menu popup has an opaque
  bordered background.

## File map

- `include/model/project.h`, `src/model/project.cpp` — clips, notes, IDs and
  musical time conversions.
- `include/editor/editor.h`, `src/editor/editor.cpp` — arrangement edits,
  clip duplication/splitting, bounce action.
- `include/editor/midi_editor.h`, `src/editor/midi_editor.cpp` — editor
  lifecycle, gestures, history, clipboard, drawing and toolbar geometry.
- `src/main.cpp` — retained widget declarations, raw pointer routing, editor
  context menu, preview control and frame-loop integration.
- `include/audio/engine.h`, `src/audio/engine.c` — offline/realtime engine,
  immutable snapshot rendering and preview commands.
- `include/audio/protocol.h` — command payloads and audio→UI status fields.
- `include/audio/project_bridge.h`, `src/audio/project_bridge.cpp` — model to
  RT snapshot publication and reclamation.
- `include/audio/midi_core.h`, `src/audio/midi_core.c` — note collection and
  MIDI batches.
- `include/audio/midi_bounce.h`, `src/audio/midi_bounce.cpp` — offline bounce.
- `include/io/project_io.h`, `src/io/project_io.cpp` — versioned save/load with
  note-ID assignment.
- `include/ui/ui.h`, `src/ui/ui.cpp` — retained widgets, custom canvas widget,
  popups and shortcuts.
- `tests/phase8_tests.cpp` — headless editor, persistence and preview checks.

## Key APIs

- `MidiEditor::open/close/layout` — editor session and geometry.
- `MidiEditor::mouse_down/mouse_move/mouse_up/key` — local input returning
  consumed state, edit flags and optional preview seek.
- `MidiEditor::copy_selection/cut_selection/paste_at_cursor/select_all/
  delete_selection/undo/redo/commit_velocity` — editor-local operations.
- `draw_midi_editor()` and `midi_toolbar_layout()` — canvas painter and shared
  toolbar rectangles.
- `nw_audio_set_midi_preview()` / `nw_audio_seek_midi_preview()` — start, stop
  and seek editor preview by stable IDs.
- `nw_audio_preview_active()` / `nw_audio_preview_tick()` — UI-side preview
  state used to move the ruler needle.
- `bounce_midi_clip()` / `Editor::bounce_selected_midi_clip()` — offline
  rendering and insertion of the bounced clip.

## Validation

### Automated

```sh
make clean
make -j4
make test
git diff --check
```

The Phase 8 target runs the stable-ID/serialization, coordinate/toolbar, note
gesture, history, velocity, clipboard, keyboard and preview isolation checks.
`nw_audio_preview_tick()` must advance while `nw_audio_time()` and
`nw_audio_playing()` remain unchanged during preview; stopping preview must
still emit the queued panic to a MIDI sink while the transport is stopped.

### Manual editor cases

1. Launch with no arguments. The demo project contains a MIDI clip on `KEYS`
   from 8.0 s to 12.0 s. Double-click it; the editor opens as a modal fullscreen
   popup with 12 px padding, a C2–C7 keyboard and bar/beat ruler.
2. Resize the window down to 640×360. The toolbar icons, velocity field, Grid
   and Close buttons must stay inside the editor window without overlapping.
3. With Snap on, use Pencil to create a note on a 1/16 boundary. Drag its right
   edge to resize it, then switch to Select and drag the note to another pitch
   and beat. Undo/redo must restore the exact note IDs.
4. Select two notes and resize one; both lengths must change by the same tick
   delta and neither may become shorter than one grid step.
5. Rubber-band across several notes. Enter `200`, `-4` and `abc` in Velocity and
   commit with Enter and by clicking away; values must become `127`, `1` and
   `1`. Hovering or dragging a note shows its pitch name and velocity.
6. Use Ctrl+A, Ctrl+C, Delete, Ctrl+V, Ctrl+Z and Ctrl+Y. Paste must create new
   note IDs; arrangement undo must be unaffected. While the velocity field is
   focused, only Escape is handled locally — it closes the editor.
7. Click or drag the ruler while preview is stopped; the needle moves and stays
   there. Start preview; only the open clip loops, the needle follows the
   preview clock, and the transport clock and play button do not change.
   Seek with the ruler, edit a note, then Stop: held notes from that track must
   be released with no lingering voices.
8. Right-click empty arrangement space and choose **Add MIDI Clip**; the clip
   starts on a bar. Right-click a MIDI clip and choose **Bounce Clip**; the
   source MIDI clip remains and a stereo audio clip appears immediately after
   it.
9. Save, load and re-open the project. Notes retain their pitches, velocities
   and timing, and all loaded notes have unique stable IDs.

### Related UI regressions

- Open an FX rack with more plugins than fit: plugins fill columns first, and
  the list scrolls only after three columns are exhausted. Wheel up moves
  toward the first row and wheel down toward later rows in that list.
- The master section has no `ZOOM` control, and the application menu has an
  opaque background with a visible border.
