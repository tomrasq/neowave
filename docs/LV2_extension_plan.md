# LV2 UI Extension / Neowave Presentation Layer — Working Plan

Status: **design agreed in conversation; not implemented yet**.

Scope: keep LV2 as Neowave’s only plugin ABI for now. Add a host-owned presentation layer on top of it. Do not depend on GTK, Qt, Cairo, or any external plugin UI toolkit.

---

## 1. Problem definition

### 1.1 Constraints

Neowave currently supports LV2 only, without embedded plugin GUIs, for simplicity while polishing the UI and audio engine. This is deliberate:

- The user’s Linux is a custom, minimal compiled system.
- Supporting GTK, Qt, Cairo, and every future UI toolkit means dependency explosion, ABI/version mismatches, focus/resize/DPI issues, and bugs that are hard to reproduce.
- Supporting “all” plugin UIs is not realistic.

So the goal is **not** to embed plugin UIs. The goal is to make LV2 plugins feel usable through Neowave’s own renderer and widget system.

### 1.2 What LV2 gives us

LV2 already provides most of the semantic metadata we need:

- audio / MIDI / atom ports
- control ports with `min`, `max`, `default`
- flags such as `toggled`, `trigger`, `logarithmic`, `integer`
- `scalePoint` labels
- port groups, designations, units, documentation

Neowave already normalizes much of this in `NwFxControlInfo`:

```c
min_value / max_value / default_value
is_trigger
is_toggled
is_logarithmic
step_value
scale_points[]
```

### 1.3 What LV2 deliberately does not give us

LV2 does not say:

- “this parameter should be a knob”
- “this parameter belongs on page 2”
- “this plugin’s UI should look like a rack”
- “this output port is a gain-reduction meter”
- “draw this compressor transfer curve”

That is a **presentation** problem, not an audio/plugin ABI problem.

### 1.4 Knob vs fader is semantic, not cosmetic

Initial instinct was to treat knob vs slider as a cosmetic widget choice. The user corrected this, and that correction is important:

- A **vertical fader** is the visual standard for equalizers. It is a reading instrument: long travel, tick marks, shared scale, value box.
- A **knob** is a density tool. It is what makes a polysynth’s many parameters fit on a screen without turning the panel into an unusable list.
- Grouping is mandatory for complex plugins; widget type alone is not enough.

Therefore `widget` is a **control archetype**, not merely a style flag.

### 1.5 Visual indicators are a separate problem

Meters and graphics are not controls:

- level meters
- gain-reduction meters
- compressor transfer curves
- EQ response curves
- spectrum analyzers
- oscilloscopes / scopes
- labeled axes and units

They should be modeled as **read-only views**, not as writable control ports and not as `patch:Set` messages.

---

## 2. Design options

### Option A — embed every plugin UI toolkit — rejected

Support LV2 UIs that use GTK, Qt, Cairo, X11, etc.

Rejected because:

- too many dependencies
- toolkit version conflicts
- foreign event loops and focus handling
- DPI/resize inconsistencies
- contradicting the minimal-system goal

### Option B — pure metadata heuristics — insufficient

Infer everything from LV2 metadata with no overrides.

Useful as a fallback, but insufficient because:

- many plugins are poorly annotated
- LV2 does not encode knob/fader/layout intent
- complex plugins need grouping and pages
- visual indicators cannot be inferred reliably

### Option C — new Neowave plugin ABI — rejected

Create a “Neowave protocol” that replaces LV2.

Rejected because:

- LV2 already solves the audio/MIDI/state/control ABI problem
- reinventing a plugin format is unnecessary
- plugin authors are unlikely to adopt it
- other DAWs would ignore it anyway

### Option D — presentation layer on top of LV2 — chosen

Keep LV2 as the only plugin ABI. Add a Neowave UI/presentation layer that:

1. normalizes LV2 control metadata
2. infers conservative control archetypes
3. allows explicit `nw:` annotations for widget/page/group/layout
4. allows user overrides in JSON
5. renders everything with Neowave’s own widgets
6. treats meters/graphs as read-only indicator views

This is a “Neowave UI protocol”, **not** a new plugin format.

---

## 2.1 Control archetypes

Use archetypes rather than generic styles:

| Archetype | Meaning | Typical use |
|---|---|---|
| `fader` | vertical, long travel, ticks, value box, coarse/fine drag | EQ bands, mixing-style controls |
| `knob` | compact, arc indicator, vertical-drag/wheel, Shift for fine, double-click reset | dense synth panels |
| `hslider` | horizontal general-purpose parameter | generic continuous controls |
| `radio` / `select` | discrete choices from scale points | modes, types, enum params |
| `toggle` / `button` | `toggled` / `trigger` | switches and one-shot actions |
| `meter` / `graph` | read-only visual indicator | levels, curves, spectra |

Auto-inference selects an archetype. Explicit `nw:widget` is authoritative. The user can override per plugin or per project.

### Conservative inference rules

| Metadata | Default widget |
|---|---|
| `is_trigger` | momentary button |
| `is_toggled` | toggle / checkbox |
| `scale_points` with 2–8 entries | radio or combo |
| `is_logarithmic` | log-scale slider/knob |
| `step_value > 0` | snapped discrete slider |
| plain numeric min/max | slider + numeric readout |
| atom/MIDI/path/sample-rate/latency ports | hidden |

Unknown or untagged parameters should default to a safe slider with a numeric readout rather than guessing something exotic.

---

## 2.2 Organization / layout hints

For complex plugins, grouping and placement matter more than widget beauty.

Example annotation:

```turtle
<cutoff>
    nw:widget nw:knob ;
    nw:page "Filter" ;
    nw:group "Filter 1" ;
    nw:column 2 ; nw:row 1 .

<band1_gain>
    nw:widget nw:fader ;
    nw:page "EQ" ;
    nw:group "Band 1" ;
    nw:row 0 .
```

This enables:

- EQ pages as banks of vertical faders sharing a dB scale
- synth pages as compact knob grids inside collapsible groups
- a sensible auto-grid when no hints exist

Planned UI organization:

- **Main / Essentials page** — promoted controls, designations, first N useful params
- **All page** — full control list with collapsible groups
- **Search/filter** — by name or symbol
- **Per-control context menu** — move to Main, hide, change widget archetype, show docs

---

## 2.3 Visual indicators

Indicators are read-only views. Two sources are planned.

### Host-derived indicators

No plugin cooperation required:

- input/output level meters by tapping audio before/after FX
- RMS/peak hold via existing peak/metering path
- CPU/latency readouts from the host

Gain reduction can often come from an annotated control output:

```turtle
<gr>
    nw:indicator nw:meter ;
    nw:meterKind nw:gainReduction ;
    nw:unit "dB" ;
    nw:range -24 0 .
```

### Plugin-fed display data

For real compressor curves, EQ response, spectra and scopes, define small fixed-size Atom payloads the plugin may emit:

```c
typedef struct NwDisplayCurve {
    uint32_t id;
    uint32_t count;        /* <= 64 */
    float x[64];
    float y[64];
    char x_label[16];
    char y_label[16];
} NwDisplayCurve;

typedef struct NwDisplayMeter {
    uint32_t id;
    float value;
    float peak;
    float hold;
    float min_value;
    float max_value;
    uint8_t unit;
} NwDisplayMeter;
```

Rules:

- fixed arrays, no allocation
- double-buffered snapshot, similar in spirit to the existing `status_seq`
- UI thread copies latest and draws with Neowave’s renderer
- no GTK/Qt, no embedded window, no foreign event loop

This gives us:

- compressor transfer curves from plugin-provided points
- EQ response curves
- spectrum/scope if the plugin publishes data
- labeled axes and units without guessing

---

## 2.4 Annotation vocabulary and user overrides

Unknown RDF predicates are ignored by other hosts, so adding `nw:` annotations to existing LV2 bundles is non-invasive. Neowave already parses bundles with Lilv/Serd, so the added cost is small.

Example predicates:

- `nw:widget`
- `nw:page`
- `nw:group`
- `nw:column` / `nw:row`
- `nw:unit`
- `nw:indicator`
- `nw:meterKind`
- `nw:hidden`

User overrides in JSON handle plugins we cannot or do not want to edit:

```json
{
  "uri": "http://example.org/plug",
  "overrides": {
    "cutoff": { "widget": "knob", "page": "Main" },
    "latency": { "hidden": true }
  }
}
```

Important boundary:

> **Layout/UI metadata must never change audio behavior.**

It only tells Neowave how to present and label things. LV2 remains the plugin ABI.

---

## 2.5 Future plugin formats

If CLAP or VST3 support is ever added, map their parameter metadata into the same normalized descriptor. The UI layer should never need to know which plugin API supplied a parameter.

That is the main architectural payoff of this design.

---

## 3. REAPER as a design example / future reference

REAPER is a useful precedent because it proves that a host-provided drawing surface plus small data snapshots is enough for serious visualizers.

### JSFX

REAPER has its own native plugin format called **JSFX**:

- text files written in **EEL2**, not JavaScript
- “JS” is historical — “Jesusonic”
- lives directly in the FX chain alongside VST/LV2/CLAP
- code sections include `@init`, `@slider`, `@block`, `@sample`, `@serialize`, and `@gfx`

The `@gfx` section:

- runs on the UI thread, roughly 30 Hz
- draws custom UI and analysis displays
- provides `gfx_*` primitives:
  - `gfx_rect`, `gfx_line`, `gfx_lineto`
  - `gfx_arc`, `gfx_circle`, `gfx_roundrect`
  - `gfx_drawstr`, `gfx_drawnumber`, `gfx_printf`
  - `gfx_blit`, `gfx_loadimg`
  - gradients, fonts, alpha/blend modes

This is what JSFX authors use for:

- meters
- spectrum analyzers
- oscilloscopes
- compressor curves
- EQ curves
- custom control layouts

Reference: `https://www.reaper.fm/sdk/js/gfx.php`

### ReaScript distinction

ReaScript is different:

- Lua / EEL2 / Python scripting for controlling REAPER
- actions, projects, items, automation, files
- **not** a real-time plugin format
- does not sit in the audio signal path

### Concurrency lesson

REAPER’s `@gfx` runs separately from audio processing. JSFX authors are advised to pass only bare essentials between contexts and avoid shared mutable state races. That matches our planned approach: fixed-size, double-buffered display snapshots consumed by the UI thread.

### Takeaway

REAPER validates the idea of:

> host-provided drawing API + minimal cross-thread data = useful plugin visualizers

But we should **not** copy its proprietary plugin format or scripting VM. We take the architectural lesson, not the format.

---

## 4. Conclusion / decisions up to here

### Decisions

1. Keep LV2 as Neowave’s plugin ABI.
2. Do not embed external plugin UIs.
3. Do not create a new plugin ABI.
4. Add a Neowave presentation layer on top of LV2 metadata.
5. Treat `widget` as an archetype:
   - faders for EQ-style layouts
   - knobs for dense synth panels
   - sliders/radios/toggles for generic controls
6. Use conservative auto-inference, but allow explicit `nw:` annotations and user overrides.
7. Treat meters and graphs as read-only indicators.
8. Derive simple meters host-side; use optional fixed-size display atoms for real curves/spectra.
9. Keep UI metadata strictly separate from audio behavior.
10. Normalize other plugin formats into the same descriptor if they are added later.

### Implementation order

1. Extend `NwFxControlInfo` with:
   - `widget`
   - `page`
   - `group`
   - `unit`
   - `indicator`
   - `row` / `column`
   - `hidden`
2. Parse `lv2:PortGroup`, units, documentation, and optional `nw:` predicates in `fx_plugins.cpp`.
3. Render archetypes in `ui_fx.cpp` using existing Neowave widgets.
4. Add Main/All pages, grouping, search, and per-control context menus.
5. Add host-derived input/output meters.
6. Add annotated gain-reduction readout support.
7. Add optional fixed-size display atoms for curves/spectra/scopes.
8. Add user JSON overrides.

### Open items

- Final vocabulary names and URI scheme, e.g. `urn:neowave:ui:`.
- Maximum display point count: currently proposed as 64.
- Whether curve shapes should be plugin-fed only or also host-derived from known parameter sets.
- How much layout state belongs in the project file versus global plugin overrides.
