#include "app_internal.h"

namespace nw {
namespace app {

void refresh_recent_projects(App &app) {
    app.recents = recent_projects(6);
}

void republish_after_load(App &app) {
    close_midi_editor(app);
    nw_audio_reset(app.audio);
    publish_project(app);
    apply_track_inputs(app);
    if (app.bridge) app.bridge->clear_fx_cache();
    app.ui.close_all_popups();
    app.overlay.selecting = false;
    app.overlay.selection_rect = rect(0.0f, 0.0f, 0.0f, 0.0f);
    app.files.status.clear();
    app.fx.open = false;
    refresh_recent_projects(app);
}

void save_project_now(App &app, const std::string &path) {
    std::string error;
    if (!save_project(app.project, path, SaveOptions(), &error)) {
        set_status(app, "Save failed: " + error);
        return;
    }
    app.project.folder_path = resolve_project_folder(path, true);
    app.project.name = fs::path(app.project.folder_path).filename().string();
    if (has_suffix(app.project.name, ".nw")) {
        app.project.name.resize(app.project.name.size() - 3);
    }
    app.project.has_unsaved_changes = false;
    remember_project(app.project.folder_path);
    refresh_recent_projects(app);
    set_status(app, "Project saved: " + app.project.name);
}

void load_project_now(App &app, const std::string &path) {
    if (app.recording) finish_recording(app);
    ProjectModel loaded;
    std::string error;
    if (!load_project(path, &loaded, &error)) {
        set_status(app, "Open failed: " + error);
        return;
    }
    app.project = std::move(loaded);
    app.editor = std::make_unique<Editor>(&app.project);
    app.editor->clear_history();
    republish_after_load(app);
    remember_project(app.project.folder_path);
    set_status(app, "Project opened: " + app.project.name);
}

void export_mixdown_now(App &app, const std::string &path) {
    std::string error;
    if (!export_mixdown(app.project, path, &error)) {
        set_status(app, "Export failed: " + error);
        return;
    }
    set_status(app, "Mixdown exported: " + path);
}

void open_project_popup(App &app, ProjectPopupMode mode) {
    app.project_popup = mode;
    app.project_popup_buffer.clear();
    app.project_popup_focus_pending = true;
    app.ui.close_all_popups();
    if (mode == ProjectPopupMode::Open) refresh_recent_projects(app);
}

void submit_project_popup(App &app) {
    const std::string path = app.project_popup_buffer;
    const ProjectPopupMode mode = app.project_popup;
    app.project_popup = ProjectPopupMode::None;
    app.ui.close_popup("project.popup");
    if (path.empty()) return;

    switch (mode) {
    case ProjectPopupMode::Save:
        save_project_now(app, path);
        break;
    case ProjectPopupMode::Open:
        load_project_now(app, path);
        break;
    case ProjectPopupMode::Export:
        export_mixdown_now(app, path);
        break;
    default:
        break;
    }
}

void save_current_project(App &app) {
    if (!app.project.folder_path.empty()) {
        save_project_now(app, app.project.folder_path);
    } else {
        open_project_popup(app, ProjectPopupMode::Save);
    }
}

void add_track_now(App &app) {
    if (app.project.tracks.size() >= static_cast<std::size_t>(MAX_TRACKS)) {
        set_status(app, "Maximum track count reached");
        return;
    }
    TrackModel track;
    track.id = app.project.allocate_id();
    track.idx = static_cast<int>(app.project.tracks.size());
    track.name = "TRACK " + std::to_string(app.project.tracks.size() + 1);
    apply_edit_flags(app, app.editor->add_track(track));
    /* Legacy add_new_track() makes the new strip the primary selection. */
    EditorSelection &selection = app.editor->selection();
    selection.clear();
    selection.primary_track_id = track.id;
    app.static_dirty = true;
}

void delete_track_now(App &app, StableId track_id) {
    TrackModel *track = find_track_model(app, track_id);
    const std::string name = track ? track->name : "track";
    std::string error;
    apply_edit_flags(app, app.editor->remove_track(track_id, &error));
    app.ui.close_popup("delete.track");
    if (!error.empty()) set_status(app, "Delete failed: " + error);
    else set_status(app, "Deleted " + name);
}

} // namespace app
} // namespace nw
