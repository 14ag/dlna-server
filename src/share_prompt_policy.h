#ifndef SHARE_PROMPT_POLICY_H
#define SHARE_PROMPT_POLICY_H

#include <cstddef>

// pure decision extracted so it can be exercised by a print flag test
// no windows types and no gtk types so it compiles on both platforms
// true means ask the user to share the folder the app lives in
inline bool ShouldOfferShareOwnFolder(size_t effectiveSourceCount, bool defaultPlaylistEnabled, bool windowVisibleToUser) {
    return effectiveSourceCount == 0 && !defaultPlaylistEnabled && windowVisibleToUser;
}

#endif // SHARE_PROMPT_POLICY_H
