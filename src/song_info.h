#pragma once
// Names of custom songs in a lobby, exchanged with MultiplayerCore on PC: shows songs this console doesn't have, and
// tells the others about our own picks.

#include <stdbool.h>
#include <stdint.h>

bool song_info_install(void);
// A lobby connection starts. session_manager: MultiplayerSessionManager.
void song_info_session(void *session_manager);
// This player suggests a custom level: tell the others what it is, before the game sends the suggestion itself.
// players_model: LobbyPlayersDataModel.
void song_info_send(void *players_model, const char *level_id, const char *characteristic, int difficulty);
