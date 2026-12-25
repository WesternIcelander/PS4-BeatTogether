#pragma once
// Custom songs in lobbies on the community server, from CustomMaps' library.
// Without CustomMaps the lobby offers no custom songs, and other players' picks count as "not owned".

#include <stdbool.h>

enum { ENTITLEMENT_NOT_OWNED = 1, ENTITLEMENT_OK = 3 }; // EntitlementsStatus

bool songs_install(void);
// The 40-digit hash in a custom level's id, or NULL (other levels, local duplicates).
const char *songs_hash(const char *level_id);
bool songs_in_library(const char *level_id);
// Whether this console can play a custom level. With a characteristic: that difficulty; with "": any of it.
bool songs_can_play(const char *level_id, const char *characteristic, int difficulty);
