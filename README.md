# Neowave

Neowave is a C++/C DAW shell with a retained OpenGL UI, a lock-free real-time
audio core, a typed project model with legacy compatibility, and a headless
editor/MIDI editor behind the UI.

The earlier foundation work — typed JSON/WAV compatibility, immutable audio
snapshots, stable-ID commands and history, MIDI timing, LV2 instruments, and
offline bounce — is part of the application rather than a separate proof of
concept.

## Current application

### Production UI shell (Phases 5–6)

- Retained containers for canvas, sidebars, popups, and modal backdrops.
- Retained button, toggle, radio, slider, text field, list, menu, popup, and
  scrollbar widgets with mouse routing, focus, shortcuts, and drag capture.
- Static arrangement layer cached in an FBO and rebuilt only when something
  changes; playhead, meters, clock, buttons, and overlays draw every frame.
- Theme colors, icons, and fonts load from the original asset set without
  depending on the process CWD.
- Ruler, track lanes, waveforms, loop shading, scroll, zoom, clip selection,
  move, trim, split, duplicate, delete, grouping, clipboard, and undo/redo.

### Dialogs, browser, FX, and MIDI editor (Phases 7–8)

- Main menu, save/open/export flows, delete confirmation, recent projects,
  file browser, and WAV import.
- FX rack, chain panel, parameter panel, LV2 plugin picker, and path controls.
- Piano roll with C2–C7 range, select/pencil tools, snap, note creation, move,
  resize, multi-note resize, velocity editing, editor-local clipboard/history,
  context menu, bounce, and independent preview.

See `docs/MIDI.md` for MIDI semantics and validation cases.

### Parity, profiling, and cleanup (Phase 9)

- Nine headless test targets, including `phase9-tests` for project round trips,
  JSON v1/v2 and invalid-JSON handling, WAV export, MIDI chunk/rate timing, and
  undo/redo history with stable IDs and edit flags.
- Allocation-free, lock-free UI-thread profiler with file or stderr output.
- Read-only Python tools for performance-log and golden-screenshot comparison.
- Environment hooks equivalent to the old `NEOWAVE_TEST_*` debug flags.

## Build

GLFW headers and libraries are expected to be installed system-wide. This
project links directly with `-lglfw` because `pkg-config glfw3` is not available
in this environment.

```sh
make
./neowave-poc [project.nw]
make test
./project-dump /path/to/project.nw
```

The executable is still named `neowave-poc` for compatibility. It opens at
1680x940 with an empty project, matching the legacy application's startup view;
set `NEOWAVE_TEST_DEMO=1` to populate the demo arrangement. It can be resized
down to 640x360, and the static arrangement cache is rebuilt on resize. If FBO
extensions are unavailable, the app prints a warning and redraws the static
layer every frame.

## Testing

```sh
make test
./phase9-tests
```

`make test` runs `phase1-tests` through `phase9-tests`. The suites are
headless: they do not require a display, JACK, or a GUI plugin host. Phase 9
uses `/tmp/opencode/neowave-phase9-<pid>` for all fixture writes and removes it
on exit.

Useful fixture overrides:

- `NW_OLD_PROJECTS` — root of the frozen legacy project folders.
- `NW_MIDI_TEST_PROJECT` — path to the `polysynth` MIDI fixture.
- `NW_ASSET_DIR` — asset root for fonts, icons, and theme data.

See `docs/TESTING.md` for the full target list, application debug hooks,
profiling instructions, and screenshot comparison commands.

## Profiling and visual comparison

```sh
NW_PROFILE=1 NW_PROFILE_LOG=/tmp/opencode/perf.log ./neowave-poc
python3 tools/compare_perf.py baseline.log candidate.log \
  --metric avg_us --fail-over-pct 10

NEOWAVE_SCREENSHOT=/tmp/opencode/frame.ppm NEOWAVE_SCREENSHOT_FRAME=3 \
  ./neowave-poc
python3 tools/compare_screenshots.py golden.ppm /tmp/opencode/frame.ppm
```

The profiler is enabled only with `NW_PROFILE` set to a non-zero value; sampling
uses a fixed table with no locks or heap allocations and is intended for the UI
thread. `perf_dump()` writes one line per key to `NW_PROFILE_LOG`, or to stderr
when no log path is set. Screenshot runs reset the cursor to the origin so
captured frames do not depend on leftover hover state.

## Controls

- `Space` — play/pause
- `R` — reset transport clock
- `Left` / `Right` — scroll arrangement; `Alt` + arrows nudge selected clips
- `Shift` + click — add to clip selection
- drag a clip body — move selection; drag its left/right edge — trim
- drag on empty arrange space — rubber-band selection
- drag the ruler — seek transport
- `Ctrl/Cmd+Z` — undo; `Ctrl/Cmd+Shift+Z` or `Ctrl/Cmd+Y` — redo
- Main menu (`☰`) — Save, Save As, Open, Export, Undo, Redo, Exit
- `Ctrl/Cmd+A/C/X/V/D` — select all, copy, cut, paste, duplicate
- `Delete` / `Backspace` — delete selection
- `S` — split selection at the playhead
- `G` — toggle snapping
- `B` — bounce selected MIDI clip to a new stereo audio clip
- `GRID`, `SNAP`, `DUPLICATE` buttons — panel actions
- `ZOOM` slider — rebuild static layer at a new zoom level
- `WAVE` / `BLOCK` / `NOTES` radio group — switch clip rendering mode

Recording and live inputs remain outside the current scope.

## Layout

```text
include/audio/             real-time engine, protocol, snapshots, MIDI, LV2 APIs
src/audio/                 C engine, MIDI batches, project bridge, bounce, LV2 host
include/core/json.h        small C++ JSON parser/writer
include/core/perf.h        UI-thread profiler API
src/core/json.cpp          JSON parser/writer implementation
src/core/perf.cpp          fixed-table profiler implementation
include/model/             typed project and arrangement models
src/model/                 model helpers and static arrangement scene
include/editor/            retained editor and MIDI editor APIs
src/editor/                selection, commands, history, clipboard, note editing
include/io/                WAV and legacy project I/O headers
src/io/                    WAV reader/writer and project JSON loader/saver
include/render/            renderer, FBO cache, and asset headers
src/render/                batched renderer, bitmap font, FBO cache, asset lookup
include/ui/                retained UI, layout, theme, and overlay headers
src/ui/                    widgets, layout, theme, and dynamic overlay
tools/project_dump.cpp     deterministic headless project dump
tools/compare_perf.py      NW_PROFILE log comparison
tools/compare_screenshots.py binary PPM golden-image comparison
tests/phase1_tests.cpp     compatibility and round-trip checks
tests/phase2_tests.cpp     real-time core checks
tests/phase3_tests.cpp     retained editor core checks
tests/phase4_tests.cpp     MIDI, LV2, and bounce checks
tests/phase5_tests.cpp     UI shell and widget checks
tests/phase6_tests.cpp     arrangement UI checks
tests/phase7_tests.cpp     dialogs, browser, and FX UI checks
tests/phase8_tests.cpp     MIDI editor checks
tests/phase9_tests.cpp     parity, export, timing, and history checks
docs/MIDI.md               MIDI semantics and validation cases
docs/TESTING.md            tests, env hooks, profiling, screenshots
src/main.cpp               GLFW loop and composition
```

## Legacy repository

`/home/tomrasq/dev/neowave.old` is intentionally preserved as the frozen
reference implementation and fixture source. **Do not delete or archive it.**
The automated tests read its projects by default; it remains available for
compatibility validation and reference material. Use `NW_OLD_PROJECTS` or
`NW_MIDI_TEST_PROJECT` to point tests at a copy when an isolated fixture tree is
needed.
