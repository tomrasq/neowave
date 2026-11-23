#ifndef NW_IO_PROJECT_IO_H
#define NW_IO_PROJECT_IO_H

#include <ctime>
#include <string>

#include "model/project.h"

namespace nw {

struct SaveOptions {
    /* 0 means "use the current time". Tests pass a fixed value so clip WAV
     * names and the saved JSON stay deterministic. */
    std::time_t timestamp = 0;
    bool write_audio = true;
};

std::string resolve_project_folder(const std::string &name_or_path,
                                   bool require_exists,
                                   std::string *error = nullptr);

bool load_project(const std::string &name_or_path, ProjectModel *out,
                  std::string *error = nullptr);

bool save_project(const ProjectModel &project,
                  const std::string &name_or_path,
                  const SaveOptions &options = SaveOptions(),
                  std::string *error = nullptr);

} // namespace nw

#endif
