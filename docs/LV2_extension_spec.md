# Neowave LV2 UI Extension — Compact Specification

Status: **proposed**. This is a presentation layer only. LV2 remains the sole plugin ABI; no external UI toolkit is used.

## 1. Scope

- UI hints are **optional RDF annotations** in an existing LV2 bundle. Hosts that do not understand them ignore them.
- UI hints **must never change audio behavior**. They only choose widgets, grouping, labels, and read-only views.
- Every control has a defined default presentation, so unannotated plugins still work.

Namespace used in examples:

```turtle
@prefix nw: <urn:neowave:ui:> .
```

## 2. Annotation rules

Annotations are attached to port nodes (or `lv2:PortGroup` nodes) in `manifest.ttl` / `<plugin>.ttl`.

| Predicate | Object | Meaning |
|---|---|---|
| `nw:widget` | `nw:knob`, `nw:fader`, `nw:hslider`, `nw:radio`, `nw:select`, `nw:toggle`, `nw:button` | Authoritative control archetype. |
| `nw:page` | string | Page name; default `"Main"`. |
| `nw:group` | string | Group label; controls with the same label share a group. |
| `nw:order` | integer | Order inside a group (lower first). |
| `nw:column` / `nw:row` | integer | Optional fixed grid cell inside a group. |
| `nw:hidden` | boolean | Hide a port from the parameters area. |
| `nw:unit` | string | Display unit override (`"Hz"`, `"dB"`, `"s"`, `%`, …). |
| `nw:indicator` | `nw:meter`, `nw:graph` | Read-only view, not a writable control. |
| `nw:meterKind` | `nw:gainReduction`, `nw:inputLevel`, `nw:outputLevel` | Meter semantics for annotated outputs. |
| `nw:display` | integer | Index into the plugin's display atom stream (see section 5). |

Example:

```turtle
@prefix nw: <urn:neowave:ui:> .

<https://grumpydog.dev/plugins/neopoly#cutoff>
    nw:widget nw:knob ;
    nw:page "Filter" ;
    nw:group "Filter" ;
    nw:order 1 ;
    nw:unit "Hz" .

<https://grumpydog.dev/plugins/neopoly#band1_gain>
    nw:widget nw:fader ;
    nw:page "EQ" ;
    nw:group "Band 1" ;
    nw:order 0 ;
    nw:unit "dB" .
```

Rules:

1. Only **input control ports** are candidate controls.
2. An explicit `nw:widget` wins over any host inference.
3. `nw:hidden true` removes a port from the parameters area (audio still runs).
4. Unknown/malformed annotations are ignored; inference takes over.
5. `nw:indicator` ports are never written by the host.

## 3. Default control

When no `nw:widget` is present, infer conservatively from LV2 metadata:

| LV2 metadata | Default archetype |
|---|---|
| `lv2:trigger` | `nw:button` |
| `lv2:toggled` | `nw:toggle` |
| `lv2:enumeration` / 2–8 scale points | `nw:radio` (or `select` when too wide) |
| `lv2:integer` with scale points | `nw:radio` |
| plain numeric range | `nw:slider` / `hslider` |
| atom, MIDI, audio, path, sample-rate, latency ports | hidden |

A knob is **never** guessed automatically: it is a density/layout decision. It must be requested with `nw:widget nw:knob` (or a user override). Faders and horizontal sliders may be inferred from group context, e.g. an EQ band group.

Archetypes are distinct UI beasts, not cosmetic styles:

- `knob` — compact arc, vertical drag / wheel, Shift for fine, double-click reset. For dense synth panels.
- `fader` — long vertical travel, ticks, value readout, coarse/fine drag. For EQ banks.
- `hslider` — generic horizontal continuous control.
- `radio` / `select` — discrete scale-point choices.
- `toggle` / `button` — boolean and trigger ports.

## 4. Grouping and layout

- `nw:page` splits controls into tabs. Default page is `"Main"`.
- `nw:group` creates a labeled group. **Every group label is shown** in the FX parameters area.
- Within a kind, `nw:order` sets sequence and `nw:column`/`nw:row` pins a cell when present. Kinds are grouped before applying order.
- A group containing only continuous controls (knobs/faders) uses a compact grid of at most two columns; an unpaired final cell is centered so rows stay balanced.
- A group containing both continuous and discrete controls puts continuous controls in the first column and discrete controls in the second column. Continuous controls stack vertically; discrete controls start at the top of their column.
- Group width is measured from the widest column/region plus both paddings. Groups wrap like flex items with a wide, even inter-group gap so organized panels keep breathing room.
- A control occupies a fixed-width cell. Its label belongs to that cell: labels wrap into lines instead of being ellipsized, and their measured height participates in row/box sizing.
- A control label drops words already shown by its group heading (`"Osc 1 Wave"` becomes `"Wave"` inside `"Oscillator 1"`).
- Groups with `nw:widget nw:fader` use a shared scale when they represent EQ bands.

Example of a dense synth panel:

```turtle
<...#osc1_wave> nw:widget nw:radio ; nw:group "Oscillator 1" ; nw:order 0 .
<...#osc1_detune> nw:widget nw:knob ; nw:group "Oscillator 1" ; nw:order 1 .
<...#osc1_level> nw:widget nw:knob ; nw:group "Oscillator 1" ; nw:order 2 .
<...#cutoff> nw:widget nw:knob ; nw:group "Filter" ; nw:order 0 .
```

## 5. Visualization layers

Indicators are read-only views, separate from controls.

### 5.1 Host-derived

- input/output level, RMS, peak hold — tapped by Neowave.
- CPU / latency readouts — known to the host.
- annotated gain reduction from a control output (`nw:indicator nw:meter`, `nw:meterKind nw:gainReduction`).

### 5.2 Plugin-fed display atoms

For curves, spectra, and scopes, a plugin may emit a fixed-size atom sequence on a dedicated atom output port. Display data is **not** control data.

```c
typedef struct NwDisplayCurve {
    uint32_t id;            /* matches nw:display */
    uint32_t count;         /* <= 64 */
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
    uint8_t unit;           /* 0 = linear, 1 = dB */
} NwDisplayMeter;
```

Rules:

- Fixed arrays; no allocation in the audio thread.
- Double-buffered snapshot; UI thread reads the latest complete copy.
- A missing/stale display atom means “draw nothing”, never a stale curve.
- All drawing uses Neowave's own renderer; no embedded plugin window.

## 6. User overrides

Annotations can be refined locally without editing plugin bundles:

```json
{
  "uri": "https://grumpydog.dev/plugins/neopoly",
  "overrides": {
    "cutoff": { "widget": "knob", "group": "Filter", "page": "Main" },
    "latency": { "hidden": true }
  }
}
```

Precedence: `nw:` annotation → user override → LV2 inference. UI state (page, scroll, collapsed groups) is not part of audio state and may be saved in project/global UI settings.

## 7. Compatibility

- Unknown predicates and values are ignored by other hosts.
- Unannotated plugins keep the default control presentation.
- If CLAP/VST3 support is ever added, map their parameters into the same descriptor; the UI layer stays format-agnostic.
