# Testing Neowave

This document covers the automated suites, fixture environment variables,
application debug hooks, profiling logs, and visual comparison tools.

The test binaries are headless and deterministic: they do not need an X server,
JACK, or a plugin host GUI. Phase 9 writes its temporary projects under
`/tmp/opencode/neowave-phase9-<pid>` and removes that directory on exit. No test
writes into the legacy repository.

## Build and run

```sh
make
make test
```

`make test` builds and runs every target in order:

| Target | Coverage |
| --- | --- |
| `phase1-tests` | Typed model, JSON v1/v2 loading, save/reload round trip |
| `phase2-tests` | Real-time engine, transport, mixing, MIDI timing |
| `phase3-tests` | Retained editor commands, stable IDs, history, clipboard |
| `phase4-tests` | MIDI collection, LV2 playback, panic, offline bounce |
| `phase5-tests` | Production UI shell, retained widgets, assets, layout |
| `phase6-tests` | Arrangement gestures, static-layer dirty flags, edit flags |
| `phase7-tests` | Dialogs, browser, file workflows, FX UI |
| `phase8-tests` | MIDI editor gestures, history, velocity, preview isolation |
| `phase9-tests` | Round trips, JSON edge cases, WAV export, MIDI timing, undo sequences |

Individual suites can be built and run directly, for example:

```sh
make phase9-tests
./phase9-tests
```

`project-dump` is a separate deterministic, headless inspector:

```sh
./project-dump /path/to/project.nw
```

## Fixture environment variables

| Variable | Meaning |
| --- | --- |
| `NW_OLD_PROJECTS` | Root containing the frozen legacy `.nw` project folders used by compatibility tests. Defaults to `/home/tomrasq/dev/neowave.old`. The repository is read-only from the tests' point of view. |
| `NW_MIDI_TEST_PROJECT` | Path to the `polysynth` MIDI fixture used by `phase4-tests`. Defaults to `/home/tomrasq/dev/neowave.old/midi-test.nw`. |
| `NW_ASSET_DIR` | Override the asset root used for fonts, icons, and theme data. Useful when launching from a different working directory. |

Asset lookup order is: explicit `nw::set_asset_root()`, `NW_ASSET_DIR`, the
compiled-in `NW_ASSET_DIR` from the Makefile, `assets/` beside the executable or
one directory above it, `assets/` relative to the current directory, then the
current directory. See `include/render/assets.h`.

Phase 9 enumerates legacy folders below `NW_OLD_PROJECTS`, round-trips small
projects, and prints a skip note for oversized folders (over 128 MiB, such as
`better-days.nw`) so the suite stays fast. Point `NW_OLD_PROJECTS` at a trimmed
copy to include those fixtures.

```sh
NW_OLD_PROJECTS=/home/tomrasq/dev/neowave.old make test
NW_MIDI_TEST_PROJECT=/tmp/opencode/midi-test.nw ./phase4-tests
NW_ASSET_DIR=/home/tomrasq/dev/neowave/assets ./neowave-poc
```

## Application debug hooks

These are application-shell hooks consumed by `src/main.cpp`, not by the test
binaries. They mirror the old `NEOWAVE_TEST_*` flags and are optional; with none
set, the app starts with an empty project like the legacy binary. The app still
needs a GL context, so use Xvfb or a real display when combining hooks with
screenshots.

| Variable | Meaning |
| --- | --- |
| `NEOWAVE_TEST_DEMO=1` | Populate the empty default project with the four-track demo (clips, MIDI clip, loop region). |
| `NEOWAVE_TEST_TRACKS=N` | Create `N` tracks at startup. |
| `NEOWAVE_TEST_FX=polysynth` | Add and open the test plugin in the FX rack. Any non-empty value enables the hook. |
| `NEOWAVE_TEST_MIDI=editor\|menu\|bounce` | Create a synthetic MIDI clip, then open the editor, open its context menu, or run the bounce action. |
| `NEOWAVE_TEST_PREVIEW=1` | In `editor` mode, start independent MIDI editor preview. |
| `NEOWAVE_TEST_SEEK=x,y` | In `editor` mode, click/seek at the given editor coordinates. |
| `NEOWAVE_TEST_HOVER=x,y` | In `editor` mode, move the cursor over the given editor coordinates. |
| `NEOWAVE_TEST_CLICK="x1,y1[,x2,y2...]"` | Inject synthetic left clicks at frames ~8/10, ~20/22, and so on. Up to eight pairs are supported. |
| `NEOWAVE_TEST_FILES=1` | Open the file browser at startup. |
| `NEOWAVE_SCREENSHOT=/path/frame.ppm` | Write a binary P6 PPM screenshot of one frame. |
| `NEOWAVE_SCREENSHOT_FRAME=N` | Frame number to capture for `NEOWAVE_SCREENSHOT` (default: `3`). |

Example MIDI editor capture:

```sh
DISPLAY=:67 \
  NEOWAVE_TEST_MIDI=editor NEOWAVE_TEST_PREVIEW=1 \
  NEOWAVE_TEST_HOVER=170,610 \
  NEOWAVE_SCREENSHOT=/tmp/opencode/midi-editor.ppm \
  NEOWAVE_SCREENSHOT_FRAME=3 \
  timeout 8 ./neowave-poc </dev/null >/dev/null 2>&1
```

The screenshot is 8-bit RGB PPM, top-down, with the same layout produced by the
legacy capture hook so golden images can be compared across revisions. Screenshot
runs reset the GLFW cursor to `(0,0)` at startup, keeping widget hover state
deterministic regardless of where the desktop pointer was left.

## Profiling

`include/core/perf.h` exposes a tiny UI-thread profiler:

```cpp
nw::perf_begin_sample();
draw_frame();
nw::perf_end_sample("frame");
// ...
nw::perf_dump(); // once at shutdown
```

It has a fixed 64-entry table, 63-character keys, and no locks, strings, maps,
or heap allocations. Nested samples and cross-thread use are not supported. The
environment is read once on first use, so set the variables before launching.

| Variable | Meaning |
| --- | --- |
| `NW_PROFILE=1` | Enable sampling. Unset or `NW_PROFILE=0` leaves the API as a no-op. |
| `NW_PROFILE_LOG=path` | Write the summary to `path` instead of stderr. |

`perf_dump()` writes one machine-readable line per key:

```text
perf key=frame samples=1200 total_us=8400000 avg_us=7000 min_us=4200 max_us=21000
```

Use stable keys across runs. Recommended keys for the parity scenarios are
`frame` (whole UI frame), `static_rebuild` (FBO/arrangement rebuild after
scroll, zoom, or resize), `ui` (retained UI layout and draw), `midi_editor`, and
`publish` (snapshot publish/reclaim).

```sh
NW_PROFILE=1 NW_PROFILE_LOG=/tmp/opencode/perf-baseline.log \
  ./neowave-poc /path/to/project.nw
NW_PROFILE=1 NW_PROFILE_LOG=/tmp/opencode/perf-candidate.log \
  ./neowave-poc /path/to/project.nw

python3 tools/compare_perf.py \
  /tmp/opencode/perf-baseline.log /tmp/opencode/perf-candidate.log \
  --metric avg_us --fail-over-pct 10
```

`tools/compare_perf.py` is read-only and dependency-free. It prints baseline,
candidate, absolute delta, percentage delta, and sample counts per key. Missing
baseline keys count as regressions when a threshold is set; new candidate keys
are informational. Available metrics are `samples`, `total_us`, `avg_us`,
`min_us`, and `max_us`. Exit status is `0` for summary-only/no regression, `1`
for a regression above `--fail-over-pct`, and `2` for unreadable or invalid
input.

## Visual comparison

Capture golden and candidate frames with `NEOWAVE_SCREENSHOT`, then compare:

```sh
python3 tools/compare_screenshots.py \
  docs/golden/main.ppm /tmp/opencode/main.ppm \
  --tolerance 2 --max-diff-fraction 0
```

`tools/compare_screenshots.py` is read-only and dependency-free. It accepts P5
or P6 binary PPM with `maxval=255`, requires matching dimensions, and reports
bytes over tolerance, maximum delta, and mean absolute delta. Exit status is
`0` for a match, `1` for a mismatch, and `2` for unreadable or invalid input.

## Legacy reference repository

`/home/tomrasq/dev/neowave.old` is intentionally preserved. It is the frozen
compatibility reference and fixture source, not build output. Do not delete or
archive it; use `NW_OLD_PROJECTS` and `NW_MIDI_TEST_PROJECT` to point tools at a
copy when a write-isolated fixture tree is needed.
