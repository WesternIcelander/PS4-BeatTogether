#pragma once
// Fetches a Steam login ticket from the PC tool (tools/steam-login), on a thread of its own. One request at a time.
// A ticket is a credential: it is never logged, and only goes into the login to the configured community server.

#include <stdbool.h>
#include <stddef.h>

#include "config.h"

typedef enum { STEAM_IDLE, STEAM_BUSY, STEAM_DONE } SteamState;

// Starts a request. False if the thread can't start or a request is still running.
bool steam_login_start(const BtConfig *config);
SteamState steam_login_state(void);
// In STEAM_DONE: the ticket as hex, or NULL if there is none (the reason is logged). Valid until steam_login_clear.
const char *steam_login_ticket(void);
// Wipes the ticket; back to STEAM_IDLE.
void steam_login_clear(void);
