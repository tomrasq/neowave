#ifndef NW_RENDER_ASSETS_H
#define NW_RENDER_ASSETS_H

#include <cstddef>
#include <string>
#include <vector>

namespace nw {

/* Phase 5 uses the original Neowave assets, but no longer assumes the process
 * was launched from the repository root. The search order is:
 *
 *   1. an explicit root set with set_asset_root()
 *   2. $NW_ASSET_DIR
 *   3. the compiled-in NW_ASSET_DIR (set by the Makefile)
 *   4. assets/ next to the executable, then one directory above it
 *   5. assets/ relative to the current directory
 *   6. the current directory (so "assets/foo" still works interactively)
 */
void set_asset_root(const std::string &root);
const std::string &asset_root();

std::string asset_path(const char *relative);
bool asset_exists(const char *relative);

bool read_asset(const char *relative, std::vector<unsigned char> *out,
                std::string *error = nullptr);

} // namespace nw

#endif
