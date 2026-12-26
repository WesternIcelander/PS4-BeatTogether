#pragma once
// Choosing the server in the game: a button in the Online menu, and one in the "can't connect" dialog, each of which
// goes to the next server in the config.

#include <stdbool.h>

// Installs the hooks. Main thread, after server_install. false: some are missing, and the server can only be changed in
// the config file.
bool server_menu_install(void);
