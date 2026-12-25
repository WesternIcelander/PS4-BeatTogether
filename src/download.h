#pragma once
// Downloads the song picked in a lobby if this console doesn't have it, through the plugin BeatSaverDownloader, and
// tells the server once it can be played. Does nothing without that plugin.

#include <stdbool.h>

bool download_install(void);
// The lobby picked this custom level, which isn't in the library. rpc: MenuRpcManager. Main thread.
void download_start(void *rpc, const char *level_id, const char *characteristic, int difficulty);
