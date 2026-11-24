#include "audio/fx_runtime.h"
#include "audio/project_bridge.h"
#include "editor/editor.h"
#include "io/project_io.h"
#include "io/wav.h"
#include "model/project.h"
#include "render/assets.h"
#include "render/renderer.h"
#include "ui/ui.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace nw;

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
int g_checks = 0;

void report_failure(const char *file, int line, const std::string &message) {
    std::cerr << "FAIL " << file << ':' << line << ": " << message << '\n';
    ++g_failures;
}

#define CHECK(condition)                                                            \
    do {                                                                            \
        ++g_checks;                                                                 \
        if (!(condition)) {                                                         \
            report_failure(__FILE__, __LINE__, #condition);                         \
        }                                                                           \
    } while (0)

#define CHECK_EQ(actual, expected)                                                  \
    do {                                                                            \
        ++g_checks;                                                                 \
        const long long a_ = static_cast<long long>(actual);                        \
        const long long e_ = static_cast<long long>(expected);                      \
        if (a_ != e_) {                                                             \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " == " + #expected +              \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

#define CHECK_NEAR(actual, expected, tolerance)                                      \
    do {                                                                            \
        ++g_checks;                                                                 \
        const double a_ = static_cast<double>(actual);                               \
        const double e_ = static_cast<double>(expected);                             \
        const double t_ = static_cast<double>(tolerance);                            \
        if (std::fabs(a_ - e_) > t_) {                                               \
            report_failure(__FILE__, __LINE__,                                     \
                           std::string(#actual) + " ~= " + #expected +              \
                               " (got " + std::to_string(a_) + ")");               \
        }                                                                           \
    } while (0)

const ClipModel *find_clip(const ProjectModel &project, StableId id) {
    for (const TrackModel &track : project.tracks) {
        for (const ClipModel &clip : track.clips) {
            if (clip.id == id) return &clip;
        }
    }
    return nullptr;
}

void test_track_commands_are_undoable() {
    ProjectModel project;
    Editor editor(&project);

    TrackModel track;
    track.id = project.allocate_id();
    track.name = "TRACK 1";
    CHECK(editor.add_track(track) != kEditNone);
    CHECK_EQ(project.tracks.size(), 1);
    CHECK_EQ(project.tracks.front().id, track.id);

    CHECK(editor.undo() != kEditNone);
    CHECK(project.tracks.empty());
    CHECK(editor.redo() != kEditNone);
    CHECK_EQ(project.tracks.size(), 1);
    CHECK_EQ(project.tracks.front().id, track.id);

    ClipModel clip;
    clip.id = project.allocate_id();
    clip.duration = 1.0;

    ClipSource source;
    source.wav_file = "track.wav";
    source.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    source.audio_channels = 1;
    source.audio_left.assign(DEFAULT_SAMPLE_RATE, 0.25f);
    generate_peaks(source.audio_left, &source.peaks);
    clip.source_id = project.add_clip_source(source)->id;
    CHECK(editor.add_clip(track.id, clip) != kEditNone);
    CHECK_EQ(project.tracks.front().clips.size(), 1);

    CHECK(editor.remove_track(track.id) != kEditNone);
    CHECK(project.tracks.empty());
    CHECK(editor.undo() != kEditNone);
    CHECK_EQ(project.tracks.size(), 1);
    CHECK_EQ(project.tracks.front().clips.size(), 1);
    CHECK_EQ(project.tracks.front().clips.front().id, clip.id);
    CHECK(editor.redo() != kEditNone);
    CHECK(project.tracks.empty());
}

void test_wav_import_clip() {
    WavBuffer wav;
    wav.channels = 2;
    wav.sample_rate = 8000;
    wav.bits_per_sample = 16;
    wav.samples.assign(16, 0.0f);
    for (std::size_t frame = 0; frame < 8; ++frame) {
        wav.samples[frame * 2] = 1.0f;
        wav.samples[frame * 2 + 1] = 0.0f;
    }

    ProjectModel project;
    ClipModel clip;
    std::string error;
    CHECK(build_wav_import_clip(wav, 16000, 2.0, "tone.wav", &project, &clip,
                                &error));
    CHECK(error.empty());
    const ClipSource *source = project.find_source_by_id(clip.source_id);
    CHECK(source != nullptr);
    if (source) {
        CHECK_EQ(source->audio_left.size(), 16);
        CHECK_EQ(source->audio_sample_rate, 16000);
        CHECK_EQ(source->audio_channels, 1);
        for (float sample : source->audio_left) CHECK_NEAR(sample, 0.5f, 1e-6);
        CHECK(!source->peaks.empty());
    }
    CHECK(!clip.stereo);
    CHECK_NEAR(clip.start_time, 2.0, 1e-9);
    CHECK_NEAR(clip.duration, 16.0 / 16000.0, 1e-9);

    TrackModel track;
    track.id = project.allocate_id();
    project.tracks.push_back(track);
    Editor editor(&project);
    const StableId clip_id = clip.id;
    CHECK(editor.add_clip(track.id, clip) != kEditNone);
    CHECK(find_clip(project, clip_id) != nullptr);
    CHECK(editor.undo() != kEditNone);
    CHECK(find_clip(project, clip_id) == nullptr);
    CHECK(editor.redo() != kEditNone);
    CHECK(find_clip(project, clip_id) != nullptr);
}

ProjectModel make_phase7_project() {
    ProjectModel project;
    project.tempo = 128.0;

    /* Sources are loaded before tracks, so allocate the source id first to
     * keep every later stable id identical after a save/reload. */
    ClipSource source;
    source.wav_file = "clip.wav";
    source.audio_sample_rate = DEFAULT_SAMPLE_RATE;
    source.audio_channels = 1;
    source.audio_left.assign(480, 0.2f);
    source.peaks.max_data.assign(2, 0.2f);
    source.peaks.min_data.assign(2, -0.2f);
    const StableId source_id = project.add_clip_source(source)->id;

    TrackModel track;
    track.id = project.allocate_id();
    track.name = "LEAD";

    ClipModel clip;
    clip.id = project.allocate_id();
    clip.duration = 0.01;
    clip.active_length = 480;
    clip.source_id = source_id;
    track.clips.push_back(clip);

    FxEntry fx;
    fx.id = project.allocate_id();
    fx.plugin_uri = "http://example.org/phase7-plugin";
    fx.enabled = true;
    fx.ports.push_back({"gain", 0.75});
    fx.atom_path = "/tmp/example-ir.wav";
    track.fx_chain.push_back(fx);
    track.selected_fx_index = 0;
    project.tracks.push_back(track);

    project.master.fx_chain.push_back(fx);
    project.master.fx_chain.front().id = project.allocate_id();
    project.master.selected_fx_index = 0;
    return project;
}

void test_project_io_recents_and_export() {
    const fs::path root = fs::path("/tmp/opencode") / "neowave-phase7-tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    CHECK(!ec);

    const ProjectModel project = make_phase7_project();
    const fs::path folder = root / "phase7.nw";
    std::string error;
    SaveOptions options;
    options.timestamp = 123456;
    options.write_audio = true;
    CHECK(save_project(project, folder.string(), options, &error));
    CHECK(error.empty());
    CHECK(fs::exists(folder / "project.json", ec));

    ProjectModel loaded;
    CHECK(load_project(folder.string(), &loaded, &error));
    CHECK(error.empty());
    CHECK_EQ(loaded.tracks.size(), 1);
    CHECK_EQ(loaded.tracks.front().id, project.tracks.front().id);
    CHECK_EQ(loaded.tracks.front().fx_chain.size(), 1);
    CHECK(loaded.tracks.front().fx_chain.front().enabled);
    CHECK(loaded.tracks.front().fx_chain.front().atom_path == "/tmp/example-ir.wav");
    CHECK_EQ(loaded.tracks.front().fx_chain.front().ports.size(), 1);
    CHECK_NEAR(loaded.tracks.front().fx_chain.front().ports.front().value, 0.75, 1e-6);
    CHECK_EQ(loaded.master.fx_chain.size(), 1);

    remember_project(loaded.folder_path);
    const std::vector<RecentProject> recents = recent_projects(6);
    bool found = false;
    for (const RecentProject &recent : recents) {
        if (recent.path == loaded.folder_path) found = true;
    }
    CHECK(found);

    const fs::path export_path = root / "mixdown.wav";
    CHECK(export_mixdown(project, export_path.string(), &error));
    CHECK(error.empty());
    WavBuffer mixdown;
    CHECK(read_wav_file(export_path.string(), &mixdown, &error));
    CHECK_EQ(mixdown.channels, 2);
    CHECK(mixdown.frame_count() > 0);

    fs::remove_all(root, ec);
}

void test_fx_discovery_api() {
    NwFxPluginInfo *infos = nullptr;
    char error[256] = {};
    const uint32_t count = nw_fx_enumerate_plugins(&infos, error, sizeof(error));
    CHECK(count == 0 || infos != nullptr);
    for (uint32_t i = 0; i < count; ++i) {
        CHECK(infos[i].uri[0] != '\0');
        CHECK(infos[i].name[0] != '\0');
        CHECK(infos[i].control_count == 0 || infos[i].controls != nullptr);
        for (uint32_t c = 0; c < infos[i].control_count; ++c) {
            CHECK(infos[i].controls[c].symbol[0] != '\0');
            CHECK(infos[i].controls[c].min_value <=
                  infos[i].controls[c].max_value);
        }
    }
    nw_fx_plugin_info_clear(infos, count);

    NwFxPluginInfo info{};
    CHECK(nw_fx_library_path(&info, "/tmp"));
    CHECK(std::string(info.path) == "/tmp");
    CHECK(!nw_fx_library_path(&info, "/tmp/definitely-missing-phase7"));
}

void declare_phase7_ui(UI &ui, std::string &path, int *activations) {
    ui.set_screen_rect(rect(0.0f, 0.0f, 800.0f, 600.0f));
    ui.begin(50.0f, 20.0f, false, false, false);
    std::vector<std::string> items;
    for (int i = 0; i < 12; ++i) items.push_back("ITEM " + std::to_string(i));
    ui.list("browser.list", items, 0, rect(20.0f, 20.0f, 160.0f, 80.0f));
    ui.text_field("browser.path", path.c_str(), rect(220.0f, 20.0f, 200.0f, 30.0f),
                  [&path, activations](Widget &widget) {
                      path = widget.text;
                      if (widget.activation == 1) ++*activations;
                  });
    ui.end();
}

void test_ui_wheel_and_text_activation() {
    UI ui;
    std::string path;
    int activations = 0;
    declare_phase7_ui(ui, path, &activations);

    CHECK_EQ(ui.list_scroll("browser.list"), 0);
    ui.wheel(0.0f, -1.0f);
    CHECK_EQ(ui.list_scroll("browser.list"), 1);
    ui.wheel(0.0f, -10.0f);
    CHECK(ui.list_scroll("browser.list") > 1);
    for (int i = 0; i < 12; ++i) ui.wheel(0.0f, 1.0f);
    CHECK_EQ(ui.list_scroll("browser.list"), 0);

    ui.focus("browser.path");
    CHECK(std::string(ui.focused_id()) == "browser.path");
    CHECK(ui.inject_text("/tmp/demo.wav"));
    CHECK_EQ(activations, 0);
    CHECK(ui.inject_key(UiKey::Enter));
    CHECK_EQ(activations, 1);
    CHECK(path == "/tmp/demo.wav");
}

} // namespace

int main() {
    test_track_commands_are_undoable();
    test_wav_import_clip();
    test_project_io_recents_and_export();
    test_fx_discovery_api();
    test_ui_wheel_and_text_activation();

    std::cout << "phase7: " << g_checks << " checks, " << g_failures
              << " failures\n";
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
