#include "render/assets.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits.h>
#include <unistd.h>

#ifndef NW_ASSET_DIR
#define NW_ASSET_DIR ""
#endif

namespace nw {

std::string join_asset(const std::string &root, const char *relative);

namespace {

std::string g_asset_root;

std::string trim_trailing_slash(std::string path) {
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) {
        path.pop_back();
    }
    return path;
}

std::string executable_dir() {
    char buffer[PATH_MAX];
    const ssize_t count = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (count <= 0) return std::string();
    buffer[count] = '\0';
    std::string path(buffer);
    const std::size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return std::string();
    return path.substr(0, slash);
}

bool is_file(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    return file.good();
}

std::string find_root() {
    std::vector<std::string> candidates;
    const char *env_root = std::getenv("NW_ASSET_DIR");
    if (env_root && *env_root) candidates.push_back(env_root);
    if (NW_ASSET_DIR[0] != '\0') candidates.push_back(NW_ASSET_DIR);

    const std::string exe = executable_dir();
    if (!exe.empty()) {
        candidates.push_back(exe + "/assets");
        candidates.push_back(exe + "/../assets");
        candidates.push_back(exe + "/../../assets");
    }
    candidates.push_back("assets");
    candidates.push_back(".");

    for (const std::string &candidate : candidates) {
        const std::string root = trim_trailing_slash(candidate);
        if (is_file(join_asset(root, "icon_atlas.rgba"))) return root;
    }
    return candidates.empty() ? std::string()
                              : trim_trailing_slash(candidates.front());
}

} // namespace

std::string join_asset(const std::string &root, const char *relative) {
    if (!relative || !*relative) return root;
    if (relative[0] == '/') return relative;
    if (root.empty()) return relative;
    return root + "/" + relative;
}

void set_asset_root(const std::string &root) {
    g_asset_root = trim_trailing_slash(root);
}

const std::string &asset_root() {
    if (g_asset_root.empty()) g_asset_root = find_root();
    return g_asset_root;
}

std::string asset_path(const char *relative) {
    return join_asset(asset_root(), relative);
}

bool asset_exists(const char *relative) {
    return is_file(asset_path(relative));
}

bool read_asset(const char *relative, std::vector<unsigned char> *out,
                std::string *error) {
    const std::string path = asset_path(relative);
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (error) *error = "could not open " + path;
        return false;
    }
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    if (size < 0) {
        if (error) *error = "could not size " + path;
        return false;
    }
    file.seekg(0, std::ios::beg);
    out->resize(static_cast<std::size_t>(size));
    if (size > 0 && !file.read(reinterpret_cast<char *>(out->data()), size)) {
        if (error) *error = "short read on " + path;
        out->clear();
        return false;
    }
    return true;
}

} // namespace nw
