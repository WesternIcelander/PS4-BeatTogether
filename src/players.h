#pragma once
// Lobbies and levels with more than the game's five players.

#include <stdbool.h>

#include "config.h"

// Main thread, after server_install. `config` must stay valid.
bool players_install(const BtConfig *config);
