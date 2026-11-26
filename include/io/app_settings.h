#ifndef NW_IO_APP_SETTINGS_H
#define NW_IO_APP_SETTINGS_H

#include <string>
#include <vector>

namespace nw {
namespace app {

/* Persistent user settings live in ~/.config/neowave/settings.ini. The file is
 * created on the first bookmark change and is optional at startup. */
std::vector<std::string> load_file_bookmarks();
void save_file_bookmarks(const std::vector<std::string> &paths);

} // namespace app
} // namespace nw

#endif
