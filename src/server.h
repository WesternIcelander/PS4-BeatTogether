#pragma once
// Points the game's multiplayer at the community server in the config, and logs in there as the player from the config.

#include <stdbool.h>

#include "config.h"

// Installs the hooks. Main thread, right after il2cpp_init. `config` must stay valid.
bool server_install(const BtConfig *config);
