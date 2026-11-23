# Neowave PoC

A fresh, small proof of concept for a future Neowave UI architecture.

The goal is to test the performance-oriented direction without porting the old
application:

- C++ for the application and retained UI layer
- C for the real-time audio state API
- GLFW + OpenGL 2.1 for windowing and rendering
- no UI toolkit, no microui, no Dear ImGui, no Nuklear
- custom batched 2D renderer with a tiny built-in bitmap font
- static arrangement layer cached in an FBO
- live needle, meters, and clock drawn every frame at display rate
- resizable main window with a 1680x940 default and a 640x360 minimum
- typed C++ project model with stable IDs and old-project JSON/WAV compatibility

## What this PoC demonstrates

The arrangement grid, clips, track headers, ruler, and panel chrome are built
once into an offscreen texture. They are rebuilt only when something actually
changes: resize, zoom, grid toggle, view mode, or horizontal scroll.

The playhead needle, meters, clock, buttons, toggle, slider, and radio group are
drawn as a small dynamic overlay every frame. The app does not skip frames; it
draws less static content instead.

The widgets are retained: their state lives in `nw::UI` across frames, and the
app re-declares their layout each frame. Hover, focus, press state, toggle
values, slider values, and radio selection are owned by the UI object rather
than reconstructed from scratch.

## Build

GLFW headers and libraries are expected to be installed system-wide. This
project links directly with `-lglfw` because `pkg-config glfw3` is not
available in this environment.

```sh
make
./neowave-poc
make test
./project-dump /path/to/project.nw
```

The main window opens at the old 1680x940 size, but it can now be resized down
to 640x360. The cached static layer is rebuilt on resize.

## Compatibility phase

Phase 1 adds a typed, UI-owned project model and headless compatibility tools.
It reads old v1/v2 `project.json` files, MIDI notes, clip WAVs, FX port values,
loop settings, master settings, and `%20` atom paths. Saving writes the old v2
format with newly timestamped clip WAV names.

The audio-real-time boundary is described in `include/audio/protocol.h`: the UI
owns the model, audio receives immutable snapshots and small value-type
commands, and neither side uses locks or allocates in the audio callback.

`make test` loads the three frozen reference projects, checks normalized
values, and verifies a save/reload round trip. Set `NW_OLD_PROJECTS` to point
the tests at a different copy of the reference projects.

## Controls

- `Space` — play/pause
- `R` — reset transport clock
- `Left` / `Right` — scroll arrangement
- `Play/Pause` button — play/pause
- `GRID` toggle — rebuild static layer with or without grid
- `ZOOM` slider — rebuild static layer at a new zoom level
- `WAVE` / `BLOCK` / `NOTES` radio group — switch clip rendering mode

If FBO extensions are unavailable, the app prints a warning and falls back to
redrawing the static layer every frame. The rest of the PoC still works.

## Layout

```text
include/audio/engine.h     C audio-state API
include/audio/protocol.h   UI/audio command and snapshot protocol
src/audio/engine.c         atomics-based simulated clock and meters
include/core/json.h        small C++ JSON parser/writer
src/core/json.cpp          JSON parser/writer implementation
include/render/            renderer and FBO cache headers
src/render/                batched GL_QUADS renderer and bitmap font
include/ui/                retained UI, layout, and overlay headers
src/ui/                    UI widgets, layout, and dynamic overlay
include/model/             typed project model and arrangement model
src/model/                 model helpers and static arrangement scene
include/io/                WAV and old-project I/O headers
src/io/                    WAV reader/writer and project JSON loader/saver
tools/project_dump.cpp     deterministic headless project dump
tests/phase1_tests.cpp     compatibility and round-trip checks
src/main.cpp               GLFW loop and composition
```

This is deliberately not the complete Neowave application yet. Phase 1 focuses
on compatibility and model structure; the full editor features and modernized
UX come in later phases.
