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
```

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
src/audio/engine.c         atomics-based simulated clock and meters
include/render/            renderer and FBO cache headers
src/render/                batched GL_QUADS renderer and bitmap font
include/ui/                retained UI, layout, and overlay headers
src/ui/                    UI widgets, layout, and dynamic overlay
include/model/             arrangement model
src/model/                 static arrangement scene renderer
src/main.cpp               GLFW loop and composition
```

This is deliberately not the complete Neowave application. It is a testbed for
the rendering and UI architecture only.
