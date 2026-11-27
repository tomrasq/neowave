# Neowave architecture

## Overview

Neowave has two sides that meet at a small, explicit boundary:

- The **UI process** owns the editable `ProjectModel`, the arrangement/editor
  state, the retained widget tree and the OpenGL renderer.
- The **audio thread** (JACK callback, or the manual render driver) reads an
  immutable real-time snapshot and writes a coherent status snapshot. It never
  touches UI objects, allocates memory or takes a lock.

`AudioBridge` converts project edits into `NwAudioCommand` messages and new
`NwRtProject` snapshots. The engine consumes commands and publishes in-generation
snapshots; retired snapshots are reclaimed by the bridge on the UI side once
the engine reports them complete. Status (playhead, meters, playing/recording
flags, preview state) flows back through `nw_audio_snapshot()`.

Pan is a track-mix value in the snapshot. Per-track clips are panned by applying
their gain to the left/right render buffers before summing into the master. A
mono plugin on the master is instantiated twice (dual mono), so it cannot fold
the stereo bus back to centre. See `MIDI.md` for note/preview details.

## Data flow

```text
GLFW input ──> callbacks ──> UI widgets ──> app actions ──> Editor / MidiEditor
                                              │                     │
                                              │ edits (EditFlags)    │
                                              v                     v
                                        ProjectModel (UI-owned) ──> AudioBridge
                                              │                     │
                                              │                     v
                                              │            commands + NwRtProject
                                              │                     │
                                              v                     v
                                    static scene (FBO)        audio thread
                                              │                     │
                                              v                     v
                                          renderer <──── status / meters
```

- **UI → audio:** `src/audio/project_bridge.cpp` publishes snapshots and
  enqueues commands through the lock-free ring in `src/audio/engine.c`.
  Continuous FX control moves use `NW_AUDIO_CMD_SET_FX_PORT`, which changes the
  live LV2 control port value without rebuilding the plugin instance (important
  for convolution IR loading and smooth slider grabs).
- **Audio → UI:** `NwAudioSnapshot` is read with a seqlock-style coherent read.
  The display clock extrapolates between publications so the playhead moves
  smoothly rather than stepping per JACK block.
- **Offline:** `nw_audio_create_offline()` plus `nw_audio_render()` drive the
  same engine from the UI thread for MIDI bounce and WAV export.

## Modules

| Module | Role | Talks to |
| --- | --- | --- |
| `src/main.cpp` | GLFW startup, frame loop, shutdown ordering | all app modules |
| `src/app_internal.h` | shared `App` state and application declarations | app modules |
| app state / project I/O / recording / MIDI / FX / browser / gesture / UI modules | see below | model, editor, audio, render, ui |
| `src/model/` | typed project, clips, notes, arrangement scene and time helpers | editor, UI |
| `src/editor/` | selection, commands, history, clipboard, notes and bounce | model, UI |
| `src/audio/` | C engine, MIDI batches, commands, snapshots, LV2 host, bounce | model, bridge |
| `src/io/` | JSON/WAV read and write, mixdown, recent projects | model |
| `src/render/` | batched GL primitive/text renderer, FBO cache, asset lookup | UI modules |
| `src/ui/` | retained widgets, layout, theme, overlay, accelerated linear scroll | render, app |
| `src/core/` | JSON parser/writer | io |

## Application layer

`src/main.cpp` contains only `main()`. Everything else in `src/*.cpp` shares
one `App` layout through `src/app_internal.h`:

| File | Responsibility |
| --- | --- |
| `app_state.cpp` | small helpers, edit flag application, status, time/format conversion |
| `project_io.cpp` | save/open/export, recents, add/delete track |
| `audio_recording.cpp` | metronome samples, transport/recording, capture draining |
| `midi_app.cpp` | MIDI editor context, preview, bounce action |
| `fx_plugins.cpp` | LV2 discovery, chain edits, FX ports, track/master mix |
| `file_browser.cpp` | browser state, activation, WAV import |
| `arrangement_gestures.cpp` | timeline pointer gestures, ruler and rubber band |
| `ui_fx.cpp` | FX rack geometry and control layout |
| `ui_declare.cpp` | per-frame widget declarations (`declare_ui`) |
| `ui_render.cpp` | projection setup and static arrangement layer rebuild |
| `input_callbacks.cpp` | GLFW callbacks and shortcut bindings |

## Frame loop

`main()` builds the `App`, publishes the initial snapshot, then each frame:

1. Poll GLFW events and handle resize (resize the FBO, recompute layout).
2. Advance the audio backend, reclaim retired snapshots, refresh JACK inputs
   and drain recording capture.
3. Read the audio status snapshot and compute the displayed playhead time.
4. Route raw pointer input to the open MIDI editor; wheel deltas are accelerated
   and applied immediately, without visual easing.
5. Declare the retained UI (`declare_ui`) and resolve click consumption.
6. Apply unconsumed arrangement gestures, autoscroll and static-layer rebuilds.
7. Draw: cached FBO or immediate static scene, then overlay widgets, then swap.

On shutdown, recording is finished, MIDI preview is stopped, the bridge is
unpublished before the engine is destroyed, and GL resources are released.

## Persistence and assets

Projects are `<name>.nw/` folders holding `project.json` (schema version 2;
older WAV-only projects still load) and one WAV per audio clip. Stable IDs keep
clip/note references valid across save/load.

Asset lookup is independent of the working directory: `NW_ASSET_DIR` overrides
the compiled-in path, then `assets/` next to (or above) the executable and the
current directory are tried. The renderer uploads the committed icon atlas and
bakes fonts from those assets at startup.
