# Neowave MIDI implementation

This document records the MIDI design and the public helpers that expose it. It
is intentionally compact and should be updated whenever MIDI editing, preview
or bouncing changes.

## Status

Implemented:

1. **Model** — audio/MIDI clip kinds, stable note IDs, tempo-based tick timing
   and stereo audio clips.
2. **Audio** — MIDI notes become LV2 atom events on the owning track's FX chain.
3. **Snapshots** — the UI owns the editable project; the audio thread reads an
   immutable snapshot published through `AudioBridge`. Superseded snapshots are
   reclaimed on the UI side; the callback performs no allocation or locking.
4. **Arrangement** — MIDI clip drawing, bar-snapped addition, double-click to
   edit and context-menu bounce.
5. **Editor** — C2–C7 piano roll, Select/Pencil/Snap tools, rubber band, note
   create/move/resize, shared-delta multi-resize, velocity, editor-local
   undo/redo and clipboard.
6. **Preview** — editor-local play/stop and ruler seek that loop only the open
   clip through its owning track FX chain, independent of the transport.

## Design decisions

- Tracks are hybrid: there is no instrument slot. Audio clips play normally;
  MIDI clips emit note events into the normal per-track FX chain. Tracks start
  silent until the user adds a MIDI-capable LV2 plugin.
- Notes use quarter-note ticks (`NW_MIDI_PPQ = 960`). Clip length in ticks is
  derived from duration and tempo, so tempo changes stay meaningful.
- Every `MidiNote` has a `StableId`. Serialization assigns IDs to older notes,
  and editor open also repairs invalid IDs. Duplicated, pasted and split notes
  get fresh IDs. Selection, gesture anchors, undo snapshots and the editor
  clipboard store IDs, never array indices or raw pointers.
- The audio protocol addresses preview by `track_id` and `clip_id`; no UI
  object pointer crosses into the callback.
- Note edits republish audio with `kEditStaticDirty | kEditPublishAudio`. They
  deliberately do not issue a global voice flush, which would also cut
  transport voices. While preview is active, the owner issues preview-only
  seek/reset commands instead.
- The editor window keeps the original 12 px application padding. Snap only
  affects tick conversion; the grid remains visible with Snap off. Dragging a
  note's right 6 px resizes it, and resizing a multi-note selection applies one
  shared delta with a one-grid-step minimum.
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
- Mono FX on the master run as a dual-mono pair (one instance per channel), so
  processing does not fold the stereo bus to mono and erase track panning.

## File map

- `include/model/project.h`, `src/model/project.cpp` — clips, notes, IDs and
  musical time conversions.
- `include/editor/editor.h`, `src/editor/editor.cpp` — arrangement edits,
  clip duplication/splitting and the bounce action.
- `include/editor/midi_editor.h`, `src/editor/midi_editor.cpp` — editor
  lifecycle, gestures, history, clipboard and canvas drawing.
- `src/midi_app.cpp` — editor context menu, preview control, bounce and
  frame-loop integration.
- `include/audio/engine.h`, `src/audio/engine.c` — real-time/manual engine,
  immutable snapshot rendering and preview commands.
- `include/audio/protocol.h` — command payloads and audio→UI status fields.
- `include/audio/project_bridge.h`, `src/audio/project_bridge.cpp` — model to
  RT snapshot publication and reclamation.
- `include/audio/midi_core.h`, `src/audio/midi_core.c` — note collection and
  MIDI batches.
- `include/audio/midi_bounce.h`, `src/audio/midi_bounce.cpp` — offline bounce.
- `include/io/project_io.h`, `src/io/project_io.cpp` — versioned save/load with
  note-ID assignment.
- `include/ui/ui.h`, `src/ui/ui.cpp` — retained widgets and popups.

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
