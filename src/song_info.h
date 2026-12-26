#pragma once
// Names of custom songs in a lobby, exchanged with MultiplayerCore on PC: shows songs this console doesn't have, and
// tells the others about our own picks.

#include <stdbool.h>
#include <stdint.h>

bool song_info_install(void);
// A lobby connection starts. session_manager: MultiplayerSessionManager.
void song_info_session(void *session_manager);
// A short text after the artist of a missing song on display ("" for none), e.g. how far its download is.
void song_info_note(const char *level_id, const char *note);
// The song was added to the library: shows it properly. False if the game doesn't have it yet.
bool song_info_refresh(const char *level_id);
// The other players said this difficulty needs a mod for notes off the grid, which crash the PS4 game.
bool song_info_needs_unsupported(const char *level_id, const char *characteristic, int difficulty);
// The level that starts is shown by a built-in stand-in, because this console doesn't have it: the results name the
// real one. NULL: no stand-in.
void song_info_stand_in(const char *level_id, void *characteristic, int difficulty);
bool song_info_connected(void);
// This player suggests a custom level: tell the others what it is, before the game sends the suggestion itself.
// players_model: LobbyPlayersDataModel.
void song_info_send(void *players_model, const char *level_id, const char *characteristic, int difficulty);
