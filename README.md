# Neowave

A multitrack audio editor / DAW for Linux (jack or pipewire-jack), successor to [Wavetown](../wavetown). The
retained OpenGL UI is written in C++17; the real-time audio core and MIDI batch helpers are C11.

It supports LV2 plugins and provide a custom protocol extension to support
exclusive features like choosing UI presentation for controls (knobs, sliders, etc.)

Visit [neowave-plugins](github.com/tomrasq/neowave-plugins) where you'll find a collection
of basic plugins I've created myself to improve Neowave's experience.

How it looks like:

![neowave screenshot](assets/neowave-screenshot-20261206.png)

## Features

- Multitrack playback and recording over JACK (PipeWire's JACK implementation
  works), with a manual render backend when no JACK server is available.
- Non-destructive clip editing: move, trim, split, duplicate, copy/paste,
  delete, loop region, grid snapping, grouping and undo/redo.
- Waveform display with min/max peak rendering and static-layer caching.
- LV2 plugin hosting per track and on the master bus, with an FX rack popup,
  parameter controls, audio-file/path controls and MIDI-capable instruments.
- Piano-roll MIDI editor with select/pencil tools, snapping, note gestures,
  velocity editing, local undo/clipboard, clip preview and offline bounce.
- Tempo-synced beat grid, accelerated linear scroll, zoom, metronome, stereo
  meters and stereo pan/volume per track. Mono master FX use a dual-mono
  instance pair so track panning survives them.
- Right-hand file browser with an editable path bar and persistent bookmarks;
  double-click a WAV file to insert it as a clip on the selected track.
- Project save/load (`<name>.nw/` folder: `project.json` plus one WAV per clip),
  recent projects and 24-bit stereo mixdown export.

See `docs/ARCHITECTURE.md` for the module layout and data flow,
`docs/API.md` for the public interfaces, and `docs/MIDI.md` for MIDI semantics.

## Building

Requires gcc/g++, GLFW 3, OpenGL, JACK headers (`pkg-config jack`), and the LV2
host stack (`lilv-0 serd-0 sord-0 sratom-0 zix-0`).

A JACK daemon must be running for live audio; otherwise the app falls back to the manual render
backend. The Makefile links directly with `-lglfw` because `pkg-config glfw3`
is not available in this environment.

```sh
make
./neowave [project.nw]
```

The executable opens at 1680x940 with an empty project. It resizes down to
640x360 and rebuilds the cached arrangement layer on resize. Fonts, icons and
metronome samples are found through `NW_ASSET_DIR`, the compiled-in asset path,
or an `assets/` directory next to the executable; the process working directory
does not matter.

File-browser bookmarks are stored in `~/.config/neowave/settings.ini` and are created on first use.

## Shortcuts

| Key | Action |
| --- | --- |
| Space | Play / pause |
| R | Reset transport clock |
| Left / Right | Scroll arrangement |
| Alt + Left / Right | Nudge selected clips |
| Shift + click | Add to clip selection |
| Ctrl/Cmd+A/C/X/V/D | Select all, copy, cut, paste, duplicate |
| Ctrl/Cmd+Z | Undo |
| Ctrl/Cmd+Shift+Z or Ctrl/Cmd+Y | Redo |
| Delete / Backspace | Delete selection |
| S | Split selection at the playhead |
| G | Toggle snapping |
| B | Bounce selected MIDI clip to a new stereo audio clip |
| Esc | Close the current popup |

Workspace interactions: drag a clip body to move it; drag its edges to trim;
drag empty arrangement space for a rubber-band selection; drag the ruler to
seek; scroll to pan time, Shift+scroll over track headers to scroll tracks, and
Ctrl+wheel to zoom at the pointer. The main menu (`☰`) holds Save, Save As,
Open, Export, Undo, Redo and Exit. The `GRID`, `SNAP` and `DUPLICATE` buttons
are panel actions, and `WAVE` / `BLOCK` / `NOTES` switch clip drawing.

## Structure

```text
include/audio/    engine, command protocol, RT snapshots, LV2 host, MIDI, bounce
src/audio/        C engine, MIDI batches, project bridge, bounce, LV2 host
include/model/    typed project and arrangement models
src/model/        model helpers and static arrangement scene
include/editor/   arrangement editor and piano-roll editor APIs
src/editor/       selection, commands, history, clipboard, note editing
include/io/       WAV, project and settings I/O
src/io/           WAV, project JSON and settings loader/saver
include/render/   renderer, FBO cache, asset lookup
src/render/       batched GL renderer, text, FBO cache, asset resolution
include/ui/       retained UI, layout, theme, overlay, scroll helpers
src/ui/           widgets, layout, theme, dynamic overlay
include/core/     JSON parser/writer
src/core/         JSON implementation
src/app_internal.h  shared App state and application-layer declarations
src/app_state.cpp   shared app helpers, edits and status
src/project_io.cpp  save/open/export and track actions
src/audio_recording.cpp  metronome samples, capture and recording
src/midi_app.cpp  editor context, preview and bounce actions
src/fx_plugins.cpp  LV2 discovery and FX/track mix edits
src/file_browser.cpp  browser state and WAV activation
src/arrangement_gestures.cpp  timeline pointer gestures
src/ui_fx.cpp     FX rack geometry and control layout
src/ui_declare.cpp  per-frame widget declarations
src/ui_render.cpp  projection and static layer rebuild
src/input_callbacks.cpp  GLFW callbacks and shortcut bindings
src/main.cpp      startup and frame loop
assets/           fonts, icon atlas, metronome samples
```

## Legacy repository

`../neowave.old` is preserved as the frozen reference implementation and
fixture source. It remains available for compatibility reference; do not delete
or archive it.
