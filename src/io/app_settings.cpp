#include "io/app_settings.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace nw {
namespace app {

namespace {

fs::path settings_path() {
    const char *home = std::getenv("HOME");
    if (!home || !*home) return {};
    return fs::path(home) / ".config" / "neowave" / "settings.ini";
}

std::string trim(const std::string &value) {
    std::size_t begin = 0;
    while (begin < value.size() &&
           (value[begin] == ' ' || value[begin] == '\t' ||
            value[begin] == '\r')) {
        ++begin;
    }
    std::size_t end = value.size();
    while (end > begin &&
           (value[end - 1] == ' ' || value[end - 1] == '\t' ||
            value[end - 1] == '\r')) {
        --end;
    }
    return value.substr(begin, end - begin);
}

} // namespace

std::vector<std::string> load_file_bookmarks() {
    std::vector<std::string> paths;
    const fs::path path = settings_path();
    if (path.empty()) return paths;

    std::ifstream in(path);
    if (!in) return paths;

    bool in_bookmarks = false;
    std::string line;
    while (std::getline(in, line)) {
        const std::string text = trim(line);
        if (text.empty() || text[0] == '#' || text[0] == ';') continue;
        if (text[0] == '[') {
            in_bookmarks = text == "[bookmarks]";
            continue;
        }
        if (!in_bookmarks) continue;

        const std::size_t equals = text.find('=');
        if (equals == std::string::npos) continue;
        const std::string key = trim(text.substr(0, equals));
        const std::string value = trim(text.substr(equals + 1));
        if (key.empty() || value.empty()) continue;
        /* Only numbered path keys are owned here. Other applications may add
         * their own keys to the same section later. */
        if (key.compare(0, 4, "path") != 0) continue;
        bool digits = true;
        for (std::size_t i = 4; i < key.size(); ++i) {
            if (key[i] < '0' || key[i] > '9') {
                digits = false;
                break;
            }
        }
        if (digits) paths.push_back(value);
    }
    return paths;
}

void save_file_bookmarks(const std::vector<std::string> &paths) {
    const fs::path path = settings_path();
    if (path.empty()) return;

    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return;

    const fs::path temporary = path.string() + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        if (!out) return;
        out << "[bookmarks]\n";
        for (std::size_t i = 0; i < paths.size(); ++i) {
            out << "path" << i << "=" << paths[i] << '\n';
        }
        if (!out) return;
    }
    fs::rename(temporary, path, ec);
    if (ec) fs::remove(temporary, ec);
}

} // namespace app
} // namespace nw
