#include "app_internal.h"

namespace nw {
namespace app {

void refresh_file_entries(App &app) {
    FileBrowserState &fb = app.files;
    fb.entries.clear();
    fb.selected.clear();
    fb.last_click_time = 0.0;
    fb.last_click_path.clear();
    fb.status.clear();
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(fb.path, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.empty() || name[0] == '.') continue;
        const bool is_dir = entry.is_directory(ec);
        if (!is_dir && !entry.is_regular_file(ec)) continue;
        fb.entries.push_back({name, entry.path().string(), is_dir});
    }
    std::sort(fb.entries.begin(), fb.entries.end(),
              [](const FileEntry &a, const FileEntry &b) {
                  if (a.is_dir != b.is_dir) return a.is_dir;
                  std::string la(a.name);
                  std::string lb(b.name);
                  std::transform(la.begin(), la.end(), la.begin(), ::tolower);
                  std::transform(lb.begin(), lb.end(), lb.begin(), ::tolower);
                  return la < lb;
              });
    if (ec) fb.status = "Cannot open folder";
    fb.typed_path = fb.path;
}

void toggle_file_browser(App &app, bool chooser, bool chooser_master,
                         StableId chooser_track, int chooser_fx_index) {
    FileBrowserState &fb = app.files;
    fb.open = !fb.open || (chooser != fb.chooser);
    fb.chooser = chooser;
    fb.chooser_master = chooser_master;
    fb.chooser_track = chooser_track;
    fb.chooser_fx_index = chooser_fx_index;
    if (fb.open) {
        if (fb.path.empty()) {
            fb.path = fs::current_path().string();
        }
        fb.selected.clear();
        fb.last_click_time = 0.0;
        fb.last_click_path.clear();
        fb.focus_path_pending = true;
        refresh_file_entries(app);
    }
}

void open_file_browser_chooser(App &app, bool master, StableId track_id,
                               int fx_index) {
    FileBrowserState &fb = app.files;
    fb.open = true;
    fb.chooser = true;
    fb.chooser_master = master;
    fb.chooser_track = track_id;
    fb.chooser_fx_index = fx_index;
    if (fb.path.empty()) fb.path = fs::current_path().string();
    fb.selected.clear();
    fb.last_click_time = 0.0;
    fb.last_click_path.clear();
    fb.focus_path_pending = true;
    refresh_file_entries(app);
}

void browse_to(App &app, const std::string &path) {
    std::error_code ec;
    fs::path candidate(path);
    if (!candidate.is_absolute()) candidate = fs::path(app.files.path) / candidate;
    candidate = fs::weakly_canonical(candidate, ec);
    if (ec || !fs::is_directory(candidate, ec)) {
        app.files.status = "Folder not found";
        return;
    }
    app.files.path = candidate.string();
    refresh_file_entries(app);
}

bool has_wav_extension(const std::string &name) {
    if (name.size() < 4) return false;
    const std::string suffix = name.substr(name.size() - 4);
    return suffix == ".wav" || suffix == ".WAV";
}

void activate_file_entry(App &app, const FileEntry &entry) {
    FileBrowserState &fb = app.files;
    if (entry.is_dir) {
        browse_to(app, entry.path);
        return;
    }

    if (fb.chooser) {
        set_fx_path_value(app, fb.chooser_track, fb.chooser_master,
                          fb.chooser_fx_index, entry.path);
        fb.status = "Selected " + entry.name;
        fb.open = false;
        fb.chooser = false;
        set_status(app, "File path selected: " + entry.name);
        return;
    }

    if (!has_wav_extension(entry.name)) {
        fb.status = "Only .wav files can be inserted";
        return;
    }
    if (app.project.tracks.empty()) {
        fb.status = "Add a track first";
        return;
    }
    const EditorSelection &selection = app.editor->selection();
    StableId track_id = selection.primary_track_id;
    TrackModel *track = find_track_model(app, track_id);
    if (!track) {
        track = &app.project.tracks.front();
        track_id = track->id;
    }

    WavBuffer wav;
    std::string error;
    if (!read_wav_file(entry.path, &wav, &error)) {
        fb.status = "Could not load " + entry.name;
        return;
    }
    ClipModel clip;
    if (!build_wav_import_clip(wav, static_cast<int>(nw_audio_sample_rate(app.audio)),
                               nw_audio_time(app.audio), entry.name,
                               &app.project, &clip, &error)) {
        fb.status = error.empty() ? "Could not import WAV" : error;
        return;
    }
    apply_edit_flags(app, app.editor->add_clip(track_id, clip, &error));
    if (!error.empty()) {
        fb.status = error;
        return;
    }
    fb.status = "Inserted " + entry.name;
    set_status(app, fb.status);
}

/* Double-click activation runs on the left-button press event rather than on
 * UI release. Polled press/release edges can collapse into one frame, which
 * makes a quick double-click look like a single click. */
void handle_file_browser_press(App &app, float x, float y, double now) {
    if (!app.files.open) return;
    if (point_in(app.layout.file_browser, x, y)) {
        app.ui_click_consumed = true;
    }
    if (app.midi && app.midi->is_open()) return;

    const int row = app.ui.list_row_at("file.browser.list", x, y);
    if (row < 0 || static_cast<std::size_t>(row) >= app.files.entries.size()) {
        return;
    }
    const FileEntry entry =
        app.files.entries[static_cast<std::size_t>(row)];
    const bool again =
        app.files.last_click_path == entry.path &&
        now - app.files.last_click_time <= 0.4;

    app.files.selected = entry.path;
    if (again) {
        app.files.last_click_time = 0.0;
        app.files.last_click_path.clear();
        activate_file_entry(app, entry);
        return;
    }
    app.files.last_click_time = now;
    app.files.last_click_path = entry.path;
}

} // namespace app
} // namespace nw
