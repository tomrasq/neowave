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

namespace {

std::string normalized_bookmark_path(const std::string &path) {
    if (path.empty()) return path;
    std::error_code ec;
    fs::path candidate = fs::absolute(fs::path(path), ec);
    if (ec) return path;
    candidate = fs::weakly_canonical(candidate, ec);
    if (ec) candidate = candidate.lexically_normal();
    return candidate.string();
}

void persist_bookmarks(const FileBrowserState &fb) {
    std::vector<std::string> paths;
    paths.reserve(fb.bookmarks.size());
    for (const FileEntry &entry : fb.bookmarks) paths.push_back(entry.path);
    save_file_bookmarks(paths);
}

void rebuild_bookmark_index(FileBrowserState &fb) {
    fb.bookmark_paths.clear();
    fb.bookmark_paths.reserve(fb.bookmarks.size());
    for (const FileEntry &entry : fb.bookmarks) {
        fb.bookmark_paths.insert(entry.path);
    }
}

} // namespace

void load_file_bookmarks(App &app) {
    FileBrowserState &fb = app.files;
    fb.bookmarks.clear();
    for (const std::string &stored : load_file_bookmarks()) {
        if (fb.bookmarks.size() >= 64) break;
        const std::string path = normalized_bookmark_path(stored);
        if (path.empty()) continue;
        bool duplicate = false;
        for (const FileEntry &entry : fb.bookmarks) {
            if (entry.path == path) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;
        std::error_code ec;
        const bool is_dir = fs::is_directory(fs::path(path), ec);
        std::string name = fs::path(path).filename().string();
        if (name.empty()) name = path;
        fb.bookmarks.push_back({name, path, is_dir});
    }
    rebuild_bookmark_index(fb);
}

FileBrowserLayout file_browser_layout(const Rect &panel,
                                      std::size_t bookmark_count) {
    constexpr float kRowH = 22.0f;
    constexpr float kPad = 12.0f;
    constexpr std::size_t kMaxVisible = 6;

    const std::size_t rows = bookmark_count == 0
        ? 1
        : std::min(bookmark_count, kMaxVisible);
    FileBrowserLayout layout;
    layout.bookmarks = rect(panel.x + 4.0f, panel.y + 36.0f,
                            panel.w - 8.0f,
                            static_cast<float>(rows) * kRowH);
    layout.separator = rect(panel.x + 4.0f,
                            layout.bookmarks.y + layout.bookmarks.h + kPad,
                            panel.w - 8.0f, 1.0f);
    const float files_y = layout.separator.y + 1.0f + kPad;
    layout.footer = rect(panel.x + 4.0f, panel.y + panel.h - 22.0f,
                         panel.w - 8.0f, 18.0f);
    layout.files = rect(panel.x + 4.0f, files_y, panel.w - 8.0f,
                        std::max(40.0f, layout.footer.y - files_y - 4.0f));
    return layout;
}

bool is_file_bookmarked(const App &app, const std::string &path) {
    return app.files.bookmark_paths.count(path) != 0;
}

void toggle_file_bookmark(App &app, const FileEntry &entry) {
    FileBrowserState &fb = app.files;
    const std::string path = normalized_bookmark_path(entry.path);
    if (path.empty()) return;
    for (std::size_t i = 0; i < fb.bookmarks.size(); ++i) {
        if (fb.bookmarks[i].path != path) continue;
        fb.bookmarks.erase(fb.bookmarks.begin() +
                           static_cast<std::ptrdiff_t>(i));
        rebuild_bookmark_index(fb);
        fb.status = "Removed bookmark: " + entry.name;
        persist_bookmarks(fb);
        return;
    }
    if (fb.bookmarks.size() >= 64) {
        fb.status = "Bookmark limit reached";
        return;
    }
    fb.bookmarks.push_back({entry.name, path, entry.is_dir});
    rebuild_bookmark_index(fb);
    fb.status = "Bookmarked " + entry.name;
    persist_bookmarks(fb);
}

void remove_file_bookmark(App &app, std::size_t index) {
    FileBrowserState &fb = app.files;
    if (index >= fb.bookmarks.size()) return;
    const std::string name = fb.bookmarks[index].name;
    fb.bookmarks.erase(fb.bookmarks.begin() +
                        static_cast<std::ptrdiff_t>(index));
    rebuild_bookmark_index(fb);
    fb.status = "Removed bookmark: " + name;
    persist_bookmarks(fb);
}

void activate_file_bookmark(App &app, const FileEntry &entry) {
    FileEntry target = entry;
    std::error_code ec;
    target.is_dir = fs::is_directory(fs::path(entry.path), ec);
    activate_file_entry(app, target);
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

    const FileBrowserLayout layout =
        file_browser_layout(app.layout.file_browser, app.files.bookmarks.size());
    if (point_in(layout.bookmarks, x, y)) {
        const int trailing = app.ui.list_trailing_at(
            "file.browser.bookmarks", x, y);
        if (trailing >= 0) {
            remove_file_bookmark(app, static_cast<std::size_t>(trailing));
            return;
        }
        const int bookmark = app.ui.list_row_at(
            "file.browser.bookmarks", x, y);
        if (bookmark >= 0 &&
            static_cast<std::size_t>(bookmark) < app.files.bookmarks.size()) {
            activate_file_bookmark(
                app, app.files.bookmarks[static_cast<std::size_t>(bookmark)]);
            return;
        }
    }

    if (point_in(layout.files, x, y)) {
        const int trailing = app.ui.list_trailing_at("file.browser.list", x, y);
        if (trailing >= 0 &&
            static_cast<std::size_t>(trailing) < app.files.entries.size()) {
            toggle_file_bookmark(
                app, app.files.entries[static_cast<std::size_t>(trailing)]);
            return;
        }
    }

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
