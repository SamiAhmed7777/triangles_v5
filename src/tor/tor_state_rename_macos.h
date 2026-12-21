// macOS-only filesystem primitive for the Tor legacy-state migration.
#ifndef TRIANGLES_TOR_STATE_RENAME_MACOS_H
#define TRIANGLES_TOR_STATE_RENAME_MACOS_H

#include <cerrno>
#include <stdio.h>
#include <system_error>

namespace tor_state {
inline std::error_code RenameExclusive(const char* from, const char* to)
{
    if (::renamex_np(from, to, RENAME_EXCL) == 0)
        return {};
    return {errno, std::generic_category()};
}
} // namespace tor_state

#endif
