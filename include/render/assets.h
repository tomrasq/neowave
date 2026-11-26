#ifndef NW_RENDER_ASSETS_H
#define NW_RENDER_ASSETS_H

#include <cstddef>
#include <string>
#include <vector>

namespace nw {

/* Asset lookup does not assume the process was launched from the repository
 * root. The search order is:
 *
 *   1. $NW_ASSET_DIR
 *   2. the compiled-in NW_ASSET_DIR (set by the Makefile)
 *   3. assets/ next to the executable, then one or two directories above it
 *   4. assets/ relative to the current directory
 *   5. the current directory (so "assets/foo" still works interactively)
 */
const std::string &asset_root();

std::string asset_path(const char *relative);
bool asset_exists(const char *relative);

bool read_asset(const char *relative, std::vector<unsigned char> *out,
                std::string *error = nullptr);

} // namespace nw

#endif
