# Neowave public API

Headers are under `include/`. C interfaces are wrapped in `extern "C"` where
needed; C++ interfaces live in namespace `nw`. Optional `std::string *error`
arguments can be null. Editor/MidiEditor mutations return `EditFlags` that the
owner applies once (publish audio, mark the static layer dirty, etc.).

## Audio engine — `audio/engine.h`

```c
NwAudioEngine *nw_audio_create(void);              /* JACK, or manual backend */
NwAudioEngine *nw_audio_create_offline(void);      /* manual backend only */
void nw_audio_destroy(NwAudioEngine *engine);
bool nw_audio_using_jack(const NwAudioEngine *engine);
uint32_t nw_audio_sample_rate(const NwAudioEngine *engine);
void nw_audio_set_sample_rate(NwAudioEngine *engine, uint32_t rate);

bool nw_audio_enqueue_command(NwAudioEngine *engine, const NwAudioCommand *cmd);
bool nw_audio_publish_project_snapshot(NwAudioEngine *engine,
                                       const NwRtProject *project);
uint64_t nw_audio_completed_generation(const NwAudioEngine *engine);
bool nw_audio_snapshot(const NwAudioEngine *engine, NwAudioSnapshot *out);

void nw_audio_render(NwAudioEngine *engine, float *left, float *right,
                     uint32_t frames);
void nw_audio_update(NwAudioEngine *engine, double dt);
double nw_audio_time(const NwAudioEngine *engine);
void nw_audio_meters(NwAudioEngine *engine, float *left, float *right);

void nw_audio_set_playing(NwAudioEngine *engine, int playing);
int nw_audio_playing(const NwAudioEngine *engine);
void nw_audio_reset(NwAudioEngine *engine);
void nw_audio_set_time(NwAudioEngine *engine, double seconds);
void nw_audio_flush_voices(NwAudioEngine *engine);
```

Metronome samples are mono PCM copied into engine-owned storage:
`nw_audio_set_metronome_samples()`, `nw_audio_set_metronome()`,
`nw_audio_metronome()`.

MIDI editor preview addresses stable IDs, not UI pointers:
`nw_audio_set_midi_preview(engine, active, track_id, clip_id, start_tick)`,
`nw_audio_seek_midi_preview()`, `nw_audio_preview_active()`,
`nw_audio_preview_tick()`.

Recording uses UI-allocated capture rings: `nw_audio_prepare_capture()`,
`nw_audio_read_capture()`, `nw_audio_set_recording()`, `nw_audio_recording()`.
JACK input discovery/routing: `nw_audio_refresh_input_ports()`,
`nw_audio_input_port_count()`, `nw_audio_input_port_name()`,
`nw_audio_set_track_input()`.

## Project bridge — `audio/project_bridge.h`

`nw::AudioBridge` owns UI-side immutable snapshots and their cached FX runtimes:

```cpp
AudioBridge(NwAudioEngine *engine);
bool publish(const ProjectModel &project, std::string *error = nullptr);
void reclaim();                 /* free snapshots retired by the engine */
void unpublish();               /* detach before destroying the engine */
void clear();
void clear_fx_cache();          /* after opening a different project */
void detach();                  /* for engines with no concurrent callback */
```

## LV2 host — `audio/fx_runtime.h`

```c
uint32_t nw_fx_enumerate_plugins(NwFxPluginInfo **out,
                                 char *error, uint32_t error_size);
void nw_fx_plugin_info_clear(NwFxPluginInfo *info, uint32_t count);
NwFxRuntime *nw_fx_runtime_create(const NwFxChainSpec *spec,
                                  uint32_t sample_rate, bool stereo_bus);
void nw_fx_runtime_destroy(NwFxRuntime *runtime);
bool nw_fx_runtime_handles_midi(const NwFxRuntime *runtime);
bool nw_fx_runtime_set_port(NwFxRuntime *runtime, uint64_t fx_id,
                            uint32_t port_index, float value);  /* RT-safe */
void nw_fx_runtime_process(NwFxRuntime *runtime, float *left, float *right,
                           uint32_t frames, const NwMidiEvent *events,
                           uint32_t event_count);               /* RT-safe */
```

`stereo_bus = true` creates dual-mono instances for mono plugins so a master FX
does not collapse panning. `NwFxPluginInfo.controls` is heap-owned and must be
released with `nw_fx_plugin_info_clear()`.

## Model and time — `model/project.h`, `model/arrangement.h`

`ProjectModel`, `TrackModel`, `ClipModel`, `ClipSource`, `MidiNote`, `FxEntry`,
`MasterModel` and `LoopRegion` are plain data with stable IDs. Helpers:
`bar_ticks()`, `bar_seconds()`, `seconds_to_ticks()`, `ticks_to_seconds()`,
`ticks_to_samples()`, `seconds_to_samples()`, `generate_peaks()`,
`uri_encode_path()`, `uri_decode_path()`.

`nw::Arrangement` mirrors the project into drawable tracks/clips:
`sync_from_project()`, `pixels_per_beat()`, `scroll_beats()`,
`add_scroll_beats_smooth()`, `vertical_scroll()`, `add_vertical_scroll_smooth()`,
`update_smooth_scroll()`, `clamp_scroll()`, `grid_visible()`, `loop_start_beat()`,
`loop_end_beat()`, `view_mode()`. `draw_static_scene()` paints its cached scene.

## Editor — `editor/editor.h`

```cpp
Editor(ProjectModel *project);
bool select_clip(StableId track, StableId clip, bool additive);
bool begin_clip_drag(StableId track, StableId clip, DragMode mode,
                     double press_time, std::string *error = nullptr);
EditFlags drag_clip_to(double mouse_time, bool bypass_snap = false);
EditFlags end_clip_drag();
EditFlags delete_selected(), duplicate_selected();
EditFlags split_selected_at(double time);
EditFlags bounce_selected_midi_clip(uint32_t sample_rate,
                                    std::string *error = nullptr);
EditFlags set_track_mix(StableId track, const TrackMix &after);
EditFlags set_master_mix(const MasterMix &after);
EditFlags set_loop(const LoopRegion &after), set_tempo(double tempo);
EditFlags copy_selected(), cut_selected(), paste(double playhead_time);
EditFlags undo(), redo();
```

Selection/snap/clipboard/history are exposed through `selection()`, `snap()`,
`clipboard()`, `can_undo()`, `can_redo()`.

## MIDI editor — `editor/midi_editor.h`

```cpp
MidiEditor(ProjectModel *project);
bool open(StableId track_id, StableId clip_id);
void close();
void layout(int width, int height);
void wheel(double yoffset, bool shift);
MidiInputResult mouse_down(float x, float y);
MidiInputResult mouse_move(float x, float y);
MidiInputResult mouse_up(float x, float y);
MidiKeyResult key(UiKey key, int mods, bool text_focused);
EditFlags copy_selection(), cut_selection(), paste_at_cursor();
EditFlags select_all(), delete_selection(), undo(), redo();
EditFlags commit_velocity();
```

Coordinate helpers: `x_of_tick()`, `tick_at_x()`, `y_of_pitch()`,
`pitch_at_y()`. Free functions `draw_midi_editor()` and `midi_toolbar_layout()`
paint the popup and expose shared toolbar rectangles.

## I/O and bounce

```cpp
bool load_project(const std::string &name_or_path, ProjectModel *out,
                  std::string *error = nullptr);
bool save_project(const ProjectModel &project, const std::string &name_or_path,
                  const SaveOptions &options = SaveOptions(),
                  std::string *error = nullptr);
bool export_mixdown(const ProjectModel &project, const std::string &name_or_path,
                    std::string *error = nullptr);
std::vector<RecentProject> recent_projects(std::size_t limit = 6);

bool read_wav_file(const std::string &path, WavBuffer *out,
                   std::string *error = nullptr);
bool write_wav_float(/* interleaved samples, channels, sample_rate */);
bool build_wav_import_clip(const WavBuffer &source, int target_rate,
                           double start_time, const std::string &source_name,
                           ProjectModel *project, ClipModel *out,
                           std::string *error = nullptr);

MidiBounceResult bounce_midi_clip(const ProjectModel &project,
                                  StableId track_id, StableId clip_id,
                                  uint32_t sample_rate);
```

## Rendering and UI — `render/`, `ui/`

`Renderer` is a batched OpenGL primitive/text painter: `init_fonts()`,
`cleanup()`, `begin()`, `flush()`, `rectf()`, `rectf_rounded()`, `line()`,
`text()`, `text_width()`, `icon()`, `scissor()`. `FboCache` caches the static
arrangement layer; `nw::assets` resolves fonts/icons/samples through
`NW_ASSET_DIR` or the compiled-in asset root.

`nw::UI` is retained: declare widgets each frame between `begin()` and `end()`,
then call `draw()`. It provides `button()`, `custom()`, `icon_button()`,
`toggle()`, `slider()`, `vslider()`, `text_field()`, `list()`, `menu()`,
`scrollbar()`, `radio_group()`, popup open/close, pointer/keyboard routing,
`bind_shortcut()` and `find()`. `draw_midi_editor()`, `draw_overlay()` and
`compute_layout()` are the main higher-level painters.
